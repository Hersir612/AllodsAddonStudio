#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/buff_access.h"
#include "emu/client_hud.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr std::array kSubjects{"Avatar", "Target", "TargetsTarget"};
constexpr std::array kSuffixes{"", "Positive", "Negative"};
constexpr float kHandleWidth = 14.0F;
constexpr float kIconSize = 32.0F;
constexpr float kCompactIconSize = 24.0F;
constexpr float kGap = 2.0F;
constexpr auto kUnknownIcon = "/Interface/Icons/Context/ContextUnknown.(UITexture).xdb";

[[nodiscard]] int priority(const FixtureBuff& effect) {
    constexpr std::array ranks{u"Low", u"Normal", u"Medium", u"High", u"Absolute"};
    const auto rank = std::ranges::find(ranks, QStringView{effect.interfacePriority});
    return rank == ranks.end() ? 1 : static_cast<int>(rank - ranks.begin());
}

[[nodiscard]] std::int64_t secondsLeft(const FixtureBuff& effect) {
    return effect.remainingMs / 1000 + (effect.remainingMs % 1000 > 0 ? 1 : 0);
}

} // namespace

int ClientHud::registerBuffIcon(Widget& root) {
    const auto id = static_cast<int>(buffIcons_.size());
    buffIcons_.push_back({.root = &root,
                          .icon = at(&root, {"Frame", "Icon"}),
                          .count = at(&root, {"Frame", "Count"}),
                          .countdown = at(&root, {"Countdown"})});
    const auto& cell = buffIcons_.back();
    // TextView's stock format uses internal text sizing; reserve space in the scaled icon.
    if (cell.count) {
        cell.count->Placement.Y.Size = 16.0F;
        cell.count->TransparentInput = true;
    }
    if (cell.countdown) {
        cell.countdown->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        cell.countdown->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = 16.0F};
        cell.countdown->TransparentInput = true;
    }
    show(at(&root, {"Frame", "CountHidden"}), false);
    action(&root, Control::BuffSlot, id);
    show(&root, false);
    return id;
}

void ClientHud::setupBuffs(Widget& form) {
    if (popupBuffPanel_)
        closePopup();
    if (pendingDialog_ == MenuDialog::RemoveBuff) {
        pendingDialog_.reset();
        pendingRemoval_.reset();
        show(dialog_, false);
    }
    if (frameDrag_ && frameDrag_->buffPanel)
        frameDrag_.reset();
    buffs_ = &form;
    buffIcons_.clear();
    importantIcon_ = -1;
    buffTemplate_ = at(&form, {"Buff"});
    for (auto* child : WidgetRegistry::childrenOf(form))
        show(child, false);
    if (auto* important = at(&form, {"ImportantBuff"}))
        importantIcon_ = registerBuffIcon(*important);
    buffParty_ = at(&form, {"Party"});
    buffPartyVisible_.reset();
    if (buffParty_)
        buffParty_->PickChildrenOnly = true;
    for (auto&& [ordinal, panel] : std::views::enumerate(buffPanels_)) {
        const auto i = static_cast<std::size_t>(ordinal);
        constexpr auto firstParty = kBuffSubjects * kBuffViews;
        const bool partner = i >= firstParty;
        const auto subject = partner ? kBuffSubjects + i - firstParty : i / kBuffViews;
        const auto view = partner ? BuffView::Combined : static_cast<BuffView>(i % kBuffViews);
        const auto name =
            partner ? std::format("Partner{:02}", i - firstParty + 1)
                    : std::format("{}{}", kSubjects.at(subject), kSuffixes.at(i % kBuffViews));
        auto* root = at(partner ? buffParty_ : &form, {name});
        panel = {.root = root, .placement = panel.placement, .subject = subject, .view = view};
        if (!root)
            continue;
        root->PickChildrenOnly = true;
        panel.originalX = root->Placement.X;
        panel.originalY = root->Placement.Y;
        if (const auto pos = panel.placement.position) {
            root->Placement.X.Pos = pos->x;
            root->Placement.Y.Pos = pos->y;
        }
        show(at(root, {"Hidden"}), false);
        if (auto* control = at(root, {"Control"})) {
            control->PickChildrenOnly = true;
            control->Priority = 100;
            action(at(control, {"Move"}), Control::BuffMove, static_cast<int>(i));
            action(at(control, {"Lock"}), Control::BuffExpand, static_cast<int>(i));
        }
        for (auto&& [sign, list] : std::views::enumerate(panel.lists)) {
            if (view == BuffView::Combined)
                list.root = at(root, {sign == 0 ? "Positive" : "Negative"});
            else if ((sign == 0) == (view == BuffView::Positive))
                list.root = at(root, {"List"});
            if (list.root) {
                list.root->PickChildrenOnly = true;
                list.more = at(list.root, {"More"});
                action(list.more, Control::BuffExpand, static_cast<int>(i));
            }
        }
    }
    updateBuffs();
}

void ClientHud::paintBuffIcon(int index, std::optional<BuffRef> ref, const FixtureBuff* buff) {
    auto* cell = atOrNull(buffIcons_, index);
    if (!cell || !live(cell->root))
        return;
    if (std::exchange(cell->effect, ref) != ref) {
        show(cell->root, ref.has_value());
        if (buff && live(cell->icon) && resolveTexture_) {
            const auto* image =
                buff->imageRef.isEmpty() ? nullptr : resolveTexture_(buff->imageRef.toStdString());
            run_->binding().textures().set(*cell->icon,
                                           image ? image : resolveTexture_(kUnknownIcon));
        }
    }
    if (buff) {
        textValue(cell->count,
                  buff->stackCount > 1 ? QString::number(buff->stackCount) : QString{});
        textValue(cell->countdown, buff->showsDuration() && buff->remainingMs > 0
                                       ? QString::number(secondsLeft(*buff))
                                       : QString{});
    }
}

void ClientHud::fillBuffList(BuffList& list, const WorldRoster::UnitSlot& unit,
                             std::span<const WorldRoster::BuffSlot* const> effects,
                             const BuffPanel& panel) {
    if (!live(list.root) || !live(buffTemplate_))
        return;
    const bool party = panel.subject >= kBuffSubjects;
    const float inset = party ? 0.0F : kHandleWidth;
    const float size = panel.subject >= 2 ? kCompactIconSize : kIconSize;
    const float pitch = size + kGap;
    const auto* parent = party ? buffParty_ : panel.root;
    const auto& axis = list.root->Placement.X;
    const float width = axis.Align == WIDGET_ALIGN_BOTH
                            ? parent->Placement.X.Size.value_or(0.0F) - axis.Pos.value_or(0.0F) -
                                  axis.HighPos.value_or(0.0F)
                            : axis.Size.value_or(0.0F);
    const auto columns = std::max<std::size_t>(
        1, base::saturateToInteger<std::size_t>(static_cast<double>((width - inset) / pitch)));
    const auto count =
        panel.placement.expanded ? effects.size() : std::min(effects.size(), columns);
    const auto rows = count == 0 ? 0 : 1 + (count - 1) / columns;
    const float height = static_cast<float>(rows) * pitch;
    if (list.root->Placement.Y.Size != height) {
        list.root->Placement.Y.Size = height;
        run_->binding().registry().touch();
    }
    const auto placeCell = [&](Widget& slot, std::size_t i) {
        const std::size_t row = i / columns;
        slot.Placement.X = {.Align = WIDGET_ALIGN_LOW,
                            .Pos = inset + static_cast<float>(i % columns) * pitch,
                            .Size = size};
        slot.Placement.Y = {
            .Align = WIDGET_ALIGN_LOW, .Pos = static_cast<float>(row) * pitch, .Size = size};
    };
    if (std::exchange(list.columns, columns) != columns && !list.cells.empty()) {
        for (auto [i, cell] : std::views::enumerate(list.cells))
            placeCell(*buffIcons_.at(static_cast<std::size_t>(cell)).root,
                      static_cast<std::size_t>(i));
        run_->binding().registry().touch();
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (i == list.cells.size()) {
            auto* slot = copy(*list.root, *buffTemplate_, std::format("Buff{:02}", i + 1));
            if (!slot)
                break;
            placeCell(*slot, i);
            list.cells.push_back(registerBuffIcon(*slot));
        }
        const auto& effect = *effects.at(i);
        paintBuffIcon(list.cells.at(i), BuffRef{.unit = unit.id, .buff = effect.id}, &effect.buff);
    }
    for (const int extra : list.cells | std::views::drop(count))
        paintBuffIcon(extra, {}, nullptr);
    const bool overflow = effects.size() > columns;
    if (list.more && overflow) {
        list.more->Placement.X = {.Align = WIDGET_ALIGN_HIGH};
        list.more->Placement.X.Size = 12.0F;
        list.more->Priority = 100;
    }
    show(list.more, overflow && (party || !panel.placement.expanded));
}

void ClientHud::updateBuffs() {
    const auto& world = *run_->world();
    const auto& roster = world.roster();
    if (pendingDialog_ == MenuDialog::RemoveBuff &&
        (!live(buffs_) || !pendingRemoval_ || !canDetachPlayerBuff(roster, *pendingRemoval_))) {
        pendingDialog_.reset();
        pendingRemoval_.reset();
        show(dialog_, false);
    }
    if (!live(buffs_)) {
        if (popupBuffPanel_)
            closePopup();
        return;
    }
    std::array<std::optional<SlotId>, kBuffSubjects + 5> owners{
        roster.avatarId(), world.targetSlot(), displayedTargetOfTarget_};
    if (optionEnabled(QStringLiteral("InterfaceShowPartyBuffs"), true))
        for (auto&& [i, member] : std::views::enumerate(partyMembers_))
            owners.at(kBuffSubjects + static_cast<std::size_t>(i)) = member.id;

    const bool partyVisible = owners.at(kBuffSubjects).has_value();
    if (std::exchange(buffPartyVisible_, partyVisible) != partyVisible)
        show(buffParty_, partyVisible);
    std::optional<BuffRef> important;
    for (auto& panel : buffPanels_) {
        if (!live(panel.root))
            continue;
        const auto id = owners.at(panel.subject);
        const auto* unit = id ? roster.find(*id) : nullptr;
        const bool split = panel.subject < kBuffSubjects && splitBuffs_.at(panel.subject);
        const bool active = unit != nullptr && split == (panel.view != BuffView::Combined);
        if (std::exchange(panel.visible, active) != active)
            show(panel.root, active);
        if (!active)
            continue;
        std::array<std::vector<const WorldRoster::BuffSlot*>, 2> lists;
        for (const auto& effect : unit->buffs) {
            if (!effect.buff.needVisualize)
                continue;
            const BuffRef ref{.unit = unit->id, .buff = effect.id};
            if (effect.buff.interfacePriority == u"Absolute" && (!important || important == ref)) {
                important = ref;
                continue;
            }
            lists.at(effect.buff.positive ? 0 : 1).push_back(&effect);
        }
        float height = 0.0F;
        for (auto&& [list, effects] : std::views::zip(panel.lists, lists)) {
            if (!list.root)
                continue;
            std::ranges::stable_sort(effects, std::greater{},
                                     [](const auto* e) { return priority(e->buff); });
            fillBuffList(list, *unit, effects, panel);
            height += list.root->Placement.Y.Size.value_or(0.0F);
        }
        const float minimum =
            panel.subject >= kBuffSubjects ? panel.originalY.Size.value_or(0.0F) : kIconSize + kGap;
        height = std::max(height, minimum);
        if (panel.root->Placement.Y.Size != height) {
            panel.root->Placement.Y.Size = height;
            run_->binding().registry().touch();
        }
    }
    paintBuffIcon(importantIcon_, important, important ? findBuff(roster, *important) : nullptr);
    if (popupBuffPanel_ && !shown(buffPanels_.at(static_cast<std::size_t>(*popupBuffPanel_)).root))
        closePopup();
}

TooltipRequest ClientHud::buffTooltip(Button button) const {
    if (button.control == Control::BuffSlot) {
        const auto* slot = atOrNull(buffIcons_, button.index);
        const auto* buff =
            slot && slot->effect ? findBuff(run_->world()->roster(), *slot->effect) : nullptr;
        if (!buff)
            return {};
        QStringList details;
        if (buff->stackCount > 1)
            details.append(caption("Stacks %1").arg(buff->stackCount));
        if (buff->showsDuration() && buff->remainingMs > 0)
            details.append(caption("%1 s").arg(secondsLeft(*buff)));
        return {.active = true,
                .name = buff->name.isEmpty() ? buff->sysName : buff->name,
                .description = details.join(u'\n'),
                .rect = run_->layout().rectOf(*slot->root)};
    }
    const auto& panel = buffPanels_.at(static_cast<std::size_t>(button.index));
    const auto name =
        button.control == Control::BuffExpand
            ? stockText("Buffs",
                        panel.placement.expanded ? "BuffLockDisableTooltip"
                                                 : "BuffLockEnableTooltip",
                        panel.placement.expanded ? "Collapse effects" : "Expand effects")
            : stockText("Buffs", "BuffMoved" + panel.root->Name + "Tooltip", "Effects");
    const auto* anchor = panel.subject < kBuffSubjects ? at(panel.root, {"Control"}) : panel.root;
    return {.active = true,
            .name = name,
            .description = stockText("Buffs", "Menu", "Menu"),
            .rect = live(anchor) ? run_->layout().rectOf(*anchor) : std::nullopt};
}

bool ClientHud::buffClick(Button button, bool right, float x, float y) {
    if (button.control == Control::BuffSlot) {
        const auto* cell = atOrNull(buffIcons_, button.index);
        if (right && cell && cell->effect &&
            canDetachPlayerBuff(run_->world()->roster(), *cell->effect)) {
            pendingRemoval_ = cell->effect;
            openMenuDialog(MenuDialog::RemoveBuff);
            if (pendingDialog_ != MenuDialog::RemoveBuff)
                pendingRemoval_.reset();
        }
    } else {
        auto& panel = buffPanels_.at(static_cast<std::size_t>(button.index));
        if (right) {
            if (panel.subject < kBuffSubjects)
                openPopup(false, x, y, button.index);
        } else if (button.control == Control::BuffExpand) {
            panel.placement.expanded = !panel.placement.expanded;
            updateBuffs();
        } else if (!panel.placement.locked) {
            if (const auto rect = run_->layout().rectOf(*panel.root))
                frameDrag_ = FrameDrag{.widget = panel.root,
                                       .offset = {.x = x - rect->x, .y = y - rect->y},
                                       .buffPanel = button.index};
        }
    }
    flushVisibility();
    return true;
}

void ClientHud::applyBuffChoice(int index, PopupChoice choice) {
    auto& panel = buffPanels_.at(static_cast<std::size_t>(index));
    if (!shown(panel.root))
        return;
    switch (choice) {
    case PopupChoice::BuffSplit:
        splitBuffs_.at(panel.subject) = !splitBuffs_.at(panel.subject);
        break;
    case PopupChoice::BuffLock:
        panel.placement.locked = !panel.placement.locked;
        break;
    case PopupChoice::BuffReset:
        panel.placement = {};
        panel.root->Placement.X = panel.originalX;
        panel.root->Placement.Y = panel.originalY;
        run_->binding().registry().touch();
        break;
    default:
        return;
    }
    updateBuffs();
}

} // namespace aoui::emu
