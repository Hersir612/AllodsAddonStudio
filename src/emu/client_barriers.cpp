#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string_view>

#include <QString>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/layer_textures.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_sheet.h"
#include "io/client_interface.h"
#include "model/widget.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;

constexpr std::int64_t kUrgentMs = 2'000;

[[nodiscard]] float fraction(std::int64_t value, std::int64_t maximum) {
    if (maximum <= 0)
        return 0.0F;
    return std::clamp(static_cast<float>(value) / static_cast<float>(maximum), 0.0F, 1.0F);
}

[[nodiscard]] float fill(const FixtureVariable& variable) {
    const auto minimum = std::int64_t{variable.minValue};
    return fraction(variable.value - minimum, variable.maxValue - minimum);
}

[[nodiscard]] QString secondsLeft(std::int64_t ms) {
    return QString::number(ms > 0 ? 1 + (ms - 1) / 1000 : 0);
}

void resizeGauge(const AddonRuntime& run, model::Widget* gauge, float width) {
    if (gauge && gauge->Placement.X.Size != width) {
        gauge->Placement.X.Size = width;
        run.binding().registry().touch();
    }
}

struct WoundGroup {
    std::size_t count{};
    std::int64_t firstMs{};
};

// Five equal divisions are engraved on the client's 210 px timeline. Keep
// individual wound IDs in the world and combine them only for display.
[[nodiscard]] auto groupWounds(const WorldFixture& world) {
    std::array<WoundGroup, 5> groups{};
    const auto duration = std::max(1, world.stalkerDamagePoolMs);
    for (const auto& wound : world.stalkerBarriers) {
        if (wound.resolveTimeMs <= 0)
            continue;
        const auto ms = std::min<std::int64_t>(wound.resolveTimeMs, duration);
        auto& group = groups.at(static_cast<std::size_t>((ms - 1) * 5 / duration));
        if (group.count == 0 || wound.resolveTimeMs < group.firstMs)
            group.firstMs = wound.resolveTimeMs;
        ++group.count;
    }
    return groups;
}
} // namespace

void ClientHud::updateBarriers() {
    const auto& klass = run_->world()->avatar().className;
    if (klass == QStringLiteral("STALKER"))
        updateStalker();
    else if (live(classForm_)) {
        if (klass == QStringLiteral("WARRIOR"))
            updateWarrior();
        else if (klass == QStringLiteral("PALADIN"))
            updatePaladin();
    }
}

void ClientHud::updateWarrior() {
    const auto& world = *run_->world();
    auto* const panel = at(classForm_, {"MainPanel"});
    auto* const advantage = at(panel, {"Advantage"});
    const auto* points = world.sheet().variableNamed(QStringLiteral("WarriorCombatAdvantage"));
    show(advantage, points != nullptr);
    if (points) {
        auto* const gauge = at(advantage, {"Gauge"});
        if (gauge)
            gauge->clipContent = true;
        resizeGauge(*run_, gauge, 175.0F * fill(*points));
        textValue(at(advantage, {"Value"}), QString::number(points->value));
        show(at(advantage, {"Fire"}),
             points->maxValue > points->minValue && points->value >= points->maxValue);
    }
    const auto& data = world.settings();
    auto* const pool = at(panel, {"DamagePool"});
    show(pool, data.warriorDamagePoolLimit > 0);
    if (data.warriorDamagePoolLimit <= 0)
        return;
    auto* const label = at(pool, {"Value"});
    show(label, true);
    textValue(label, QString::number(data.warriorDamagePool), QStringLiteral("valueCur"));
    textValue(label, QString::number(data.warriorDamagePoolLimit), QStringLiteral("valueMax"));
    // Reveal the original full-size shield from the bottom without stretching it.
    if (auto* mask = at(pool, {"Mask"})) {
        mask->clipContent = true;
        const float height = 120.0F * fraction(data.warriorDamagePool, data.warriorDamagePoolLimit);
        if (mask->Placement.Y.Size != height) {
            mask->Placement.Y.Size = height;
            run_->binding().registry().touch();
        }
    }
}

void ClientHud::updatePaladin() {
    const auto& world = *run_->world();
    auto* const panel = at(classForm_, {"PaladinPanel"});
    const auto canons = [&](std::string_view name, std::string_view alias) {
        auto* const row = at(panel, {name});
        const auto* points = world.sheet().variableNamed(QString::fromLatin1(alias));
        const auto* texture = source_->relatedTexture("ClassAddonPaladin", alias);
        for (int i = 1; i <= 3; ++i) {
            auto* const canon = at(row, {std::format("Canon{:02}", i)});
            show(canon, points && points->value >= i);
            if (canon && texture && run_->binding().textures().value(*canon) != texture) {
                canon->Placement.X.Pos = static_cast<float>(i - 2) * 23.0F;
                run_->binding().textures().set(*canon, texture);
                run_->binding().registry().touch();
            }
        }
    };
    canons("LightCanons", "LightCanon");
    canons("PurityCanons", "PurityCanon");
    const auto& slotsHeld = world.settings().paladinBarriers;
    auto* const barriers = at(panel, {"Barriers"});
    for (std::size_t i = 0; i < 4; ++i) {
        auto* const slot = at(barriers, {std::format("Barrier{:02}", i + 1)});
        show(slot, i < slotsHeld.size());
        if (i >= slotsHeld.size())
            continue;
        const auto& barrier = slotsHeld.at(i);
        const bool active = barrier.resolveTimeMs > 0;
        const bool urgent = active && barrier.resolveTimeMs <= kUrgentMs;
        show(at(slot, {"Red"}), urgent);
        show(at(slot, {"Flicker"}), urgent && (barrier.resolveTimeMs / 250) % 2 == 0);
        auto* const value = at(slot, {"Value"});
        auto* const timer = at(slot, {"Timer"});
        show(value, active);
        show(timer, active);
        if (active) {
            textValue(value, QString::number(barrier.damage));
            textValue(timer, secondsLeft(barrier.resolveTimeMs), QStringLiteral("timer"));
        }
    }
}

void ClientHud::updateStalker() {
    const auto& world = *run_->world();
    if (live(avatar_.root)) {
        auto* const bar = at(avatar_.root, {"StalkerMateriel"});
        const auto* points = world.sheet().variableNamed(QStringLiteral("MaterielEnergyType"));
        show(bar, points != nullptr);
        if (points && bar) {
            bar->PickChildrenOnly = true;
            for (auto* child : WidgetRegistry::childrenOf(*bar))
                child->TransparentInput = true;
            resizeGauge(*run_, at(bar, {"Gauge"}), 173.0F * fill(*points));
            auto* const label = at(bar, {"Text"});
            if (label) {
                label->Placement.X.Size = 173.0F;
                label->Placement.Y.Size = 16.0F;
            }
            textValue(label, QString::number(points->value), QStringLiteral("current"));
            textValue(label, QString::number(points->maxValue), QStringLiteral("limit"));
        }
    }
    if (!live(classForm_))
        return;
    auto* const panel = at(classForm_, {"MainPanel", "BattleWounds"});
    const auto& data = world.settings();
    show(panel, data.stalkerDamagePoolMs > 0 || !data.stalkerBarriers.empty());
    if (!panel)
        return;
    const auto groups = groupWounds(data);
    auto* const gold = at(panel, {"GoldPanel"});
    if (gold)
        gold->clipContent = true;
    const auto nearest =
        std::ranges::find_if(groups, [](const auto& group) { return group.count > 0; });
    const auto remaining = nearest == groups.end() ? 0 : nearest->firstMs;
    const auto width = 210.0F * fraction(remaining, data.stalkerDamagePoolMs);
    if (auto* progress = at(gold, {"ProgressGold"});
        progress && progress->Placement.X.Pos != width) {
        progress->Placement.X.Pos = width;
        run_->binding().registry().touch();
    }
    show(at(panel, {"Glow"}), remaining > 0 && remaining <= kUrgentMs);
    for (const auto& [index, group] : std::views::enumerate(groups)) {
        for (const bool multiple : {false, true}) {
            const auto name = std::format("Wound{}{}", index + 1, multiple ? "Group" : "");
            auto* item = at(panel, {name});
            if (group.count == 0 || (group.count > 1) != multiple) {
                show(item, false);
                continue;
            }
            if (!item) {
                const auto* pattern =
                    at(classForm_, {multiple ? "BattleWoundItems" : "BattleWoundItem"});
                if (!pattern)
                    continue;
                item = copy(*panel, *pattern, name);
                if (!item)
                    continue;
                item->Priority = 20;
                if (auto* count = at(item, {"Text"})) {
                    count->Placement.X.Size = 40.0F;
                    count->Placement.Y.Size = 18.0F;
                }
                item->Placement.X.Align = WIDGET_ALIGN_CENTER;
                item->Placement.X.Pos = 19.0F + static_cast<float>(index - 2) * 42.0F;
                const auto* art = source_->relatedTexture("StalkerCartridgeBelt2",
                                                          multiple ? "ManyFrame" : "AloneFrame");
                if (const auto* icon = at(item, {"Icon"}); art && icon)
                    run_->binding().textures().set(*icon, art);
            }
            show(item, true);
            const bool red = group.firstMs <= kUrgentMs;
            const bool yellow = !red && group.firstMs <= 2 * kUrgentMs;
            const bool blink = (group.firstMs / 250) % 2 == 0;
            show(at(item, {"IconRed"}), red);
            show(at(item, {"IconYellow"}), yellow);
            show(at(item, {"BlinkRed"}), red && blink);
            show(at(item, {"BlinkYellow"}), yellow && blink);
            const auto time = secondsLeft(group.firstMs);
            textValue(at(item, {"Text"}),
                      multiple ? QStringLiteral("%1×%2").arg(group.count).arg(time) : time,
                      QStringLiteral("count"));
        }
    }
}
} // namespace aoui::emu
