#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <numbers>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>

#include <QString>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/layer_textures.h"
#include "emu/transforms.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "emu/world_sheet.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "render/turn.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using namespace Qt::StringLiterals;

constexpr int kMaxSegments = 16;
constexpr std::int64_t kFlashMs = 350;
constexpr int kSecond = 1000;
constexpr std::array kCounterPositions{"CounterSingle", "CounterTenth", "CounterHundredth"};

[[nodiscard]] std::int64_t extent(const FixtureVariable& variable) {
    return std::int64_t{variable.maxValue} - variable.minValue;
}

[[nodiscard]] int fillSteps(const FixtureVariable& variable, int steps) {
    const auto range = extent(variable);
    if (range <= 0)
        return 0;
    const auto value = std::int64_t{variable.value} - variable.minValue;
    return static_cast<int>(std::clamp<std::int64_t>(value, 0, range) * steps / range);
}

void setArt(const WidgetBinding& binding, const Widget* widget, const model::UITexture* texture) {
    if (widget == nullptr || binding.textures().value(*widget) == texture)
        return;
    binding.textures().set(*widget, texture);
    binding.registry().touch();
}

[[nodiscard]] QString digits(std::int64_t value, int size) {
    return QStringLiteral("<body alignx='center' aligny='middle' fontsize='%1' color='0xffffffff' "
                          "outline='1' bold='1'>%2</body>")
        .arg(size)
        .arg(value);
}
} // namespace

void ClientHud::setupCasters(std::string_view addon, Widget& form) {
    if (addon != "Plates") {
        if (addon == "ClassAddonMage")
            show(at(&form, {"MainPanel"}), true);
        if (addon == "ClassAddonPsionic") {
            if (auto* psi = at(&form, {"MainPanel", "PsiPanel"})) {
                if (auto* button = at(psi, {"Button"})) {
                    button->PickChildrenOnly = false;
                    button->TransparentInput = false;
                    action(button, Control::PsiTarget);
                }
                auto* contact = label(*psi, "Contact");
                contact->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 3.0F, .HighPos = 3.0F};
                contact->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 8.0F, .HighPos = 8.0F};
                contact->Priority = 150;
            }
        }
        if (addon == "ClassAddonEngineer") {
            auto* const counter = at(&form, {"MainPanel", "OverheatingCounter"});
            for (const auto* position : kCounterPositions) {
                show(at(counter, {std::format("{}2", position)}), false);
                if (auto* digit = at(counter, {std::format("{}1", position)})) {
                    digit->Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_DEFAULT;
                    digit->Placement.X.Size = 11.0F;
                }
            }
        }
        if (addon == "ClassAddonEngineer" || addon == "ClassAddonPsionic" ||
            addon == "ClassAddonWarlock") {
            for (int i = 0; i < 4; ++i) {
                auto* const item = find(&form, std::format("Spell{:02}", i + 1));
                if (!item)
                    break;
                action(at(item, {"Button"}), Control::ClassAction, i);
                auto* const frame = at(item, {"Frame"});
                for (const auto* part : {"Prepared", "Cooldown", "Count"})
                    show(at(frame, {part}), false);
                if (auto* shortcut = at(frame, {"Level"}))
                    shortcut->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 1.0F, .Size = 12.0F};
                if (auto* countdown = at(frame, {"Countdown"}))
                    countdown->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            }
        }
        return;
    }
    const auto& name = run_->world()->avatar().className;
    auto* const avatar = at(&form, {"Avatar"});
    casterPlate_ = nullptr;
    casterBar_ = {};
    casterSegments_.clear();
    lastFaith_.reset();
    faithFlashUntil_ = 0;
    for (const auto* group : {"BardDissonance", "PriestVars", "PsionicStress"})
        show(at(avatar, {group}), false);
    show(at(&form, {"DissonanceItem"}), false);
    show(at(&form, {"FanaticismItem"}), false);
    if (name == "WARLOCK"_L1 || name == "PSIONIC"_L1) {
        casterBar_ = setupBar(name == "WARLOCK"_L1 ? at(avatar, {"Bars", "WarlockRage"})
                                                   : at(avatar, {"PsionicStress"}));
        if (casterBar_.root)
            decoration(*casterBar_.root);
        return;
    }
    const bool bard = name == "BARD"_L1;
    if (!bard && name != "PRIEST"_L1)
        return;
    casterPlate_ = at(avatar, {bard ? "BardDissonance" : "PriestVars"});
    auto* const parent = bard ? casterPlate_ : at(casterPlate_, {"FanaticismPanel"});
    const auto* const source = at(&form, {bard ? "DissonanceItem" : "FanaticismItem"});
    const auto* const resource = run_->world()->sheet().variableNamed(
        bard ? QStringLiteral("Drive") : QStringLiteral("PriestFaith"));
    if (!parent || !source || !resource)
        return;
    // The client embeds the two item prototypes in Plates. Bound the number
    // of copies even for a user sheet with an arbitrarily high resource cap.
    const int count =
        static_cast<int>(std::clamp<std::int64_t>(extent(*resource), 0, kMaxSegments));
    const float pitch =
        std::min(bard ? 21.0F : 25.0F, 150.0F / static_cast<float>(std::max(count, 1)));
    for (int i = 0; i < count; ++i) {
        auto* const item = copy(*parent, *source, std::format("{}{:02}", source->Name, i + 1));
        if (!item)
            break;
        item->Placement.X.Align = WIDGET_ALIGN_CENTER;
        item->Placement.X.Pos = static_cast<float>(2 * i + 1 - count) * pitch * 0.5F;
        item->Priority = 1;
        show(item, true);
        // Keep the empty segment's full artwork. Clip it from below to
        // reveal one or two thirds of the illuminated layer underneath.
        if (auto* empty = at(item, {"FanaticismEmpty"})) {
            auto* const clip = panel(*item, "EmptyClip");
            clip->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            clip->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = 36.0F};
            clip->Priority = empty->Priority;
            clip->clipContent = true;
            static_cast<void>(run_->binding().registry().reparent(*empty, *clip));
        }
        casterSegments_.push_back(item);
    }
    decoration(*casterPlate_);
    show(casterPlate_, !casterSegments_.empty());
}

void ClientHud::updateCasterPlate() {
    const auto& world = *run_->world();
    const auto& sheet = world.sheet();
    if (live(casterBar_.root)) {
        const bool warlock = world.avatar().className == "WARLOCK"_L1;
        const auto* value = sheet.variableNamed(warlock ? QStringLiteral("DemonRage")
                                                        : QStringLiteral("StressManaType"));
        if (warlock && value)
            show(avatar_.mana.root, false);
        const int percent = value ? fillSteps(*value, 100) : -1;
        updateBar(casterBar_, percent, value ? QString::number(value->value) : QString{});
        if (value) {
            textValue(casterBar_.label, QString::number(value->value), QStringLiteral("current"));
            textValue(casterBar_.label, QString::number(value->maxValue), QStringLiteral("limit"));
        }
        show(at(casterBar_.gauge, {"Flare"}), percent > 0);
        return;
    }
    if (!live(casterPlate_))
        return;
    const bool bard = world.avatar().className == "BARD"_L1;
    const auto* value =
        sheet.variableNamed(bard ? QStringLiteral("Drive") : QStringLiteral("PriestFaith"));
    if (!value)
        return;
    const int filled = fillSteps(*value, static_cast<int>(casterSegments_.size()));
    const auto* zeal = bard ? nullptr : sheet.variableNamed(QStringLiteral("PriestZeal"));
    const int partial = zeal ? fillSteps(*zeal, 2) : 0;
    if (!bard) {
        if (lastFaith_ && filled != *lastFaith_)
            faithFlashUntil_ =
                filled > *lastFaith_ ? base::addSaturating(world.nowMs(), kFlashMs) : 0;
        lastFaith_ = filled;
    }
    for (const auto& [index, item] : std::views::enumerate(casterSegments_)) {
        if (!live(item))
            continue;
        const bool full = index < filled;
        if (bard) {
            show(at(item, {"Note"}), full);
            show(at(item, {"NoteEmpty"}), !full);
            continue;
        }
        const int thirds = full ? 3 : index == filled ? partial : 0;
        show(at(item, {"FanaticismFill"}), thirds > 0);
        if (auto* clip = at(item, {"EmptyClip"})) {
            const float height = static_cast<float>(3 - thirds) * 12.0F;
            if (clip->Placement.Y.Size != height) {
                clip->Placement.Y.Size = height;
                run_->binding().registry().touch();
            }
            show(clip, !full);
        }
        auto* const flare = at(item, {"Flare"});
        const bool flashing = index + 1 == filled && world.nowMs() < faithFlashUntil_;
        show(flare, flashing);
        if (flashing && live(flare)) {
            const float alpha =
                static_cast<float>(faithFlashUntil_ - world.nowMs()) / static_cast<float>(kFlashMs);
            if (flare->fade != alpha) {
                flare->fade = alpha;
                run_->binding().registry().touch();
            }
        }
    }
}

void ClientHud::updateEngineer(Widget* panel) {
    const auto* heat = run_->world()->sheet().variableNamed(QStringLiteral("EngineerOverheating"));
    const int value = heat ? heat->value : 0;
    show(at(panel, {"IndicatorFlame"}), value > 0);
    show(at(panel, {"IndicatorIce"}), value < 0);
    if (const auto* arrow = at(panel, {"Arrow"})) {
        // The imported needle points right. Zero is upright, with cooling
        // to the left and heating to the right, each on its own scale.
        const int limit = heat ? (value < 0 ? heat->minValue : heat->maxValue) : 0;
        const float fraction =
            limit != 0
                ? std::clamp(static_cast<float>(value) / static_cast<float>(limit), 0.0F, 1.0F)
                : 0.0F;
        const float angle =
            (1.0F + (value < 0 ? fraction : -fraction)) * std::numbers::pi_v<float> / 2.0F;
        auto& transforms = run_->binding().transforms();
        if (transforms.rotation(*arrow) != angle) {
            transforms.setRotation(*arrow, angle);
            transforms.setReach(*arrow, render::TurnReach::Subtree, {});
            run_->binding().registry().touch();
        }
    }
    auto* const counter = at(panel, {"OverheatingCounter"});
    int number = std::abs(std::clamp(value, -999, 999));
    for (const auto* position : kCounterPositions) {
        markup(at(counter, {std::format("{}1", position)}), digits(number % 10, 14));
        number /= 10;
    }
    updateCasterCommands(at(panel, {"EngineerCommands"}), 3);
}

void ClientHud::updateCasterCommands(Widget* panel, int count) {
    auto& world = *run_->world();
    for (int i = 0; i < count; ++i) {
        auto* const item = at(panel, {std::format("Spell{:02}", i + 1)});
        auto* const button = at(item, {"Button"});
        const auto* const spell = classSpell(i);
        show(item, spell != nullptr);
        if (!spell || !live(button))
            continue;
        updateClassButton(button, i);
        auto* const frame = at(item, {"Frame"});
        const auto* const icon = at(frame, {"Icon"});
        const auto* texture = resolveTexture_ && !spell->imageRef.isEmpty()
                                  ? resolveTexture_(spell->imageRef.toStdString())
                                  : nullptr;
        if (texture)
            setArt(run_->binding(), icon, texture);
        show(at(item, {"Pressed"}), world.casting().casting == spell->sysName);
        show(at(item, {"Blink"}),
             !spell->changeForm.isEmpty() && world.avatar().characterForm == spell->changeForm);
        auto* const shortcut = at(frame, {"Level"});
        const auto key = classKey(i).replace("Shift+"_L1, "S+"_L1);
        markup(shortcut, QStringLiteral("<body alignx='right' fontsize='10' color='0xffffffff' "
                                        "outline='1'>%1</body>")
                             .arg(key.toHtmlEscaped()));
        show(shortcut, !key.isEmpty());
        auto* const countdown = at(frame, {"Countdown"});
        auto remaining = world.spellCooldownRemaining(*spell);
        if (!spell->ignoreGlobalCooldown)
            remaining = std::max(remaining, world.globalCooldownRemaining());
        show(countdown, remaining > 0);
        if (remaining > 0)
            markup(countdown, digits(1 + (remaining - 1) / kSecond, 18));
    }
}

void ClientHud::updatePsionic(Widget* panel) {
    const auto& world = *run_->world();
    const auto& contacts = world.settings().psionicContacts;
    const auto& roster = world.roster();
    const WorldRoster::UnitSlot* subject = nullptr;
    const FixturePsionicContact* current = nullptr;
    for (const auto& contact : contacts) {
        const auto id = roster.uniqueUnitNamed(contact.subject);
        if (!id)
            continue;
        subject = roster.find(*id);
        current = &contact;
        break;
    }
    show(at(panel, {"Eye"}), world.settings().hasPsionicChannel);
    updateCasterCommands(at(panel, {"SpellsPanel"}), 2);
    auto* const psi = at(panel, {"PsiPanel"});
    show(psi, subject != nullptr);
    if (!subject || !current || !live(psi))
        return;
    const auto& ref = subject->unit.portrait;
    const auto* texture =
        resolveTexture_ && !ref.isEmpty() ? resolveTexture_(ref.toStdString()) : nullptr;
    if (!texture)
        texture = source_->relatedTexture("ClassAddonPsionic", "PortraitDefault");
    setArt(run_->binding(), at(psi, {"Portrait"}), texture);
    const bool timed = current->durationMs > 0;
    show(at(psi, {"Blink"}), timed && current->remainingMs <= 3 * kSecond);
    const auto seconds = current->remainingMs > 0 ? 1 + (current->remainingMs - 1) / kSecond : 0;
    const auto line = timed ? QStringLiteral("<br/>%1").arg(seconds) : QString{};
    markup(at(psi, {"Contact"}),
           QStringLiteral("<body alignx='center' aligny='middle' fontsize='11' "
                          "outline='1' color='0xffffffff'>%1%2</body>")
               .arg(subject->unit.name.toHtmlEscaped(), line));
}

void ClientHud::updateCasters() {
    updateCasterPlate();
    if (!live(classForm_))
        return;
    auto* const main = at(classForm_, {"MainPanel"});
    const auto& world = *run_->world();
    const auto& name = world.avatar().className;
    if (name == "MAGE"_L1) {
        struct Element {
            std::string_view group;
            QStringView alias;
        };
        constexpr std::array elements{
            Element{.group = "Fire", .alias = u"MageFireInstability"},
            Element{.group = "Ice", .alias = u"MageIceInstability"},
            Element{.group = "Lightning", .alias = u"MageEnergyInstability"}};
        for (const auto& element : elements) {
            auto* const cell = at(main, {element.group});
            const auto* const force = world.sheet().variableNamed(element.alias.toString());
            const int value = force ? force->value : 0;
            const auto* texture = source_->relatedTexture(
                "ClassAddonMage", std::format("ForceState{}", std::clamp(value, 0, 5)),
                element.group);
            setArt(run_->binding(), at(cell, {"Orb"}), texture);
            show(at(cell, {"Glow"}), force != nullptr && value > 0 && value == force->maxValue);
            markup(at(cell, {"Value"}), digits(value, 22));
        }
    } else if (name == "ENGINEER"_L1)
        updateEngineer(main);
    else if (name == "PSIONIC"_L1)
        updatePsionic(main);
    else if (name == "WARLOCK"_L1) {
        auto* const stance = at(classForm_, {"Stance"});
        const auto& form = world.avatar().characterForm;
        const auto* rune = source_->relatedTexture("ClassAddonWarlock", form.toStdString());
        if (!rune)
            rune = source_->relatedTexture("ClassAddonWarlock", "Placeholder");
        setArt(run_->binding(), at(stance, {"Rune"}), rune);
        show(at(stance, {"Flame"}), !form.isEmpty() && form != "HumanForm"_L1);
        updateCasterCommands(stance, 4);
    }
}
} // namespace aoui::emu
