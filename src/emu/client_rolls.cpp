#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_items.h"
#include "io/client_interface.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;

enum class RollButton : std::uint8_t {
    Pass = std::to_underlying(LootChoice::Pass),
    Greed = std::to_underlying(LootChoice::Greed),
    Need = std::to_underlying(LootChoice::Need),
    GreedItem,
    MasterItem,
    List,
    Award,
    Switch,
    Recipient,
    Previous,
    Next
};

constexpr float kColumnHeight = 490.0F;
constexpr float kColumnOffset = 325.0F;
constexpr float kRowHeight = 31.0F;
constexpr float kListWidth = 278.0F;
constexpr float kTimebarWidth = 196.0F;
constexpr std::int64_t kSecondMs = 1000;

} // namespace

void ClientHud::setupRolls(std::string_view addon, model::Widget& form) {
    const bool master = addon == "LootMaster";
    auto* main = at(&form, {"MainPanel"});
    if (!main)
        return;
    // The two native forms otherwise occupy the same column at 720p. Leave
    // room in the centre for the 315-unit loot bag and let empty slots pass input.
    form.PickChildrenOnly = true;
    main->PickChildrenOnly = true;
    form.Placement.X = {.Align = WIDGET_ALIGN_CENTER,
                        .Pos = master ? kColumnOffset : -kColumnOffset,
                        .Size = 320.0F};
    form.Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = kColumnHeight};
    // Build 630 bakes the pictograms into the roll buttons. Use the plain
    // client button layers behind translated labels and recipient names.
    const auto* plain = dynamic_cast<const model::WidgetButton*>(
        at(source_->form("Options"), {"MainPanel", "ButtonAccept"}));
    const auto styleButton = [plain](model::Widget* control) {
        auto* target = dynamic_cast<model::WidgetButton*>(control);
        if (plain && target && !plain->Variants.empty() && !target->Variants.empty()) {
            auto& style = target->Variants.front();
            const auto& sample = plain->Variants.front();
            style.StateNormal = sample.StateNormal;
            style.StatePushed = sample.StatePushed;
            style.StateHighlighted = sample.StateHighlighted;
            style.StatePushedHighlighted = sample.StatePushedHighlighted;
            style.StateDisabled = sample.StateDisabled;
            style.LayerHighlight = sample.LayerHighlight;
        }
    };
    auto& panels = master ? masterPanels_ : greedPanels_;
    for (auto&& [i, view] : std::views::enumerate(panels)) {
        // Keep only the stable ids across a managed addon reload.
        view = {.roll = view.roll, .winner = view.winner};
        const auto suffix = std::format("{:02}", i + 1);
        auto* root = at(main, {(master ? "MLPanel" : "RGNPanel") + suffix});
        if (!root)
            continue;
        view.root = root;
        const auto field = [&](const std::string& name) {
            return at(root, {master ? name : name + suffix});
        };
        const auto bind = [&](model::Widget* widget, RollButton command) {
            action(widget, Control::Roll, std::to_underlying(command), static_cast<std::size_t>(i));
        };
        const auto button = [&](const std::string& name, RollButton command, const char* title) {
            auto* control = field(name);
            styleButton(control);
            bind(control, command);
            markup(control, clientHeading(caption(title)));
        };
        if (auto* icon = field("ItemSlot")) {
            view.slot = slotWidget(*icon);
            bind(icon, master ? RollButton::MasterItem : RollButton::GreedItem);
            show(at(icon, {"TopLeftIcon"}), false);
            show(at(icon, {"StatIcon"}), false);
            show(view.slot.count, false);
        }
        view.name = field("ItemName");
        auto* timer = label(*root, "TimeRemaining");
        view.timer = timer;
        timer->Priority = 300;
        if (master) {
            bind(field("DropdownWinner"), RollButton::List);
            button("ButtonAward", RollButton::Award, "Award");
            button("ButtonNgp", RollButton::Switch, "Roll");
            timer->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 76.0F};
            timer->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 115.0F, .Size = 38.0F};
        } else {
            button("ButtonNeed", RollButton::Need, "Need");
            button("ButtonGreed", RollButton::Greed, "Greed");
            button("ButtonPass", RollButton::Pass, "Pass");
            view.bar = field("Timebar");
            timer->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 98.0F, .Size = kTimebarWidth};
            timer->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 65.0F, .Size = 20.0F};
        }
    }

    if (!master)
        return;
    recipients_ = {.roll = recipients_.roll, .page = recipients_.page};
    auto* source = at(main, {"MLPanel01", "ButtonAward"});
    if (!source)
        return;
    auto* list = panel(*main, "Recipients");
    recipients_.root = list;
    list->Priority = 400;
    list->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 24.0F, .Size = kListWidth};
    show(list, false);
    const auto row = [&](std::string name, std::size_t i, RollButton command) {
        auto* control = copy(*list, *source, std::move(name));
        if (control) {
            styleButton(control);
            control->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
            control->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                                    .Pos = static_cast<float>(i) * kRowHeight,
                                    .Size = kRowHeight};
            action(control, Control::Roll, std::to_underlying(command), i);
        }
        return control;
    };
    for (auto&& [i, widget] : std::views::enumerate(recipients_.rows))
        widget = row(std::format("Recipient{:02}", i + 1), static_cast<std::size_t>(i),
                     RollButton::Recipient);
    recipients_.previous = row("Previous", recipients_.rows.size(), RollButton::Previous);
    recipients_.next = row("Next", recipients_.rows.size(), RollButton::Next);
    if (recipients_.previous && recipients_.next) {
        recipients_.previous->Placement.X.HighPos = kListWidth / 2;
        recipients_.next->Placement.X.Pos = kListWidth / 2;
        markup(recipients_.previous, clientHeading(QStringLiteral("◀")));
        markup(recipients_.next, clientHeading(QStringLiteral("▶")));
    }
}

void ClientHud::updateRolls() {
    const auto& world = *run_->world();
    const auto& items = world.items();
    const bool master = world.isLootMaster();
    std::size_t commonCount = 0;
    std::size_t masterCount = 0;
    for (const auto& [i, roll] : std::views::enumerate(items.rolls())) {
        if (roll.resolved || roll.remainingMs <= 0 ||
            (roll.greedNeed ? !world.canChooseLoot(roll) : !master))
            continue;
        auto& panels = roll.greedNeed ? greedPanels_ : masterPanels_;
        auto& used = roll.greedNeed ? commonCount : masterCount;
        if (used == panels.size())
            continue;
        auto& view = panels.at(used++);
        if (!live(view.root))
            continue;
        const auto index = static_cast<std::size_t>(i);
        if (view.roll != index) {
            // A panel can slide up the queue. Keep a selection with its roll.
            const auto prior = std::ranges::find(panels, index, &RollPanel::roll);
            view.winner = prior != panels.end() ? prior->winner : std::nullopt;
            view.roll = index;
        }
        show(view.root, true);
        updateSlot(view.slot, roll.item);
        if (const auto* item = items.find(roll.item))
            markup(view.name, lootLabel(*item));
        const auto seconds = 1 + (roll.remainingMs - 1) / kSecondMs;
        markup(view.timer, clientHeading(caption("%1 s").arg(seconds)));
        if (roll.greedNeed) {
            const auto duration = std::max(items.greedNeedTimeMs(), roll.remainingMs);
            const float width =
                kTimebarWidth * static_cast<float>(roll.remainingMs) / static_cast<float>(duration);
            if (live(view.bar) && view.bar->Placement.X.Size != width) {
                view.bar->Placement.X.Size = width;
                run_->binding().registry().touch();
            }
        } else {
            if (view.winner && !std::ranges::contains(world.lootCandidates(roll), *view.winner))
                view.winner.reset();
            const auto* chosen = view.winner ? world.roster().find(*view.winner) : nullptr;
            markup(at(view.root, {"DropdownWinner", "TextLine"}),
                   clientHeading(chosen ? chosen->unit.name : caption("Choose recipient")));
            if (auto* award = at(view.root, {"ButtonAward"}))
                award->Enabled = chosen != nullptr;
        }
    }
    const auto hideUnused = [this](std::span<RollPanel> panels) {
        for (auto& view : panels) {
            view.roll.reset();
            view.winner.reset();
            show(view.root, false);
        }
    };
    hideUnused(std::span(greedPanels_).subspan(commonCount));
    hideUnused(std::span(masterPanels_).subspan(masterCount));
    updateRecipients();
}

void ClientHud::updateRecipients() {
    auto& list = recipients_;
    if (!list.roll || !live(list.root))
        return;
    const auto& world = *run_->world();
    const auto view = std::ranges::find(masterPanels_, list.roll, &RollPanel::roll);
    const auto* roll = world.items().rollAt(*list.roll);
    if (view == masterPanels_.end() || !roll || !live(view->root) || !world.isLootMaster()) {
        list.roll.reset();
        show(list.root, false);
        return;
    }
    list.candidates = world.lootCandidates(*roll);
    const auto size = list.rows.size();
    const auto last = list.candidates.empty() ? 0 : (list.candidates.size() - 1) / size;
    list.page = std::min(list.page, last);
    const auto start = list.page * size;
    const auto rows = std::min(size, list.candidates.size() - start);
    const float height = static_cast<float>(rows + (last > 0 ? 1 : 0)) * kRowHeight;
    const float top = view->root->Placement.Y.Pos.value_or(0.0F);
    const float y = top + 114.0F + height > kColumnHeight ? top + 84.0F - height : top + 114.0F;
    list.root->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = y, .Size = height};
    show(list.root, rows > 0);
    for (auto&& [i, widget] : std::views::enumerate(list.rows)) {
        const auto* id = atOrNull(list.candidates, start + static_cast<std::size_t>(i));
        const auto* member = id ? world.roster().find(*id) : nullptr;
        show(widget, member != nullptr);
        if (member)
            markup(widget, clientHeading(member->unit.name));
    }
    for (auto* pager : {list.previous, list.next})
        if (live(pager))
            pager->Placement.Y.Pos = static_cast<float>(rows) * kRowHeight;
    show(list.previous, list.page > 0);
    show(list.next, list.page < last);
}

void ClientHud::rollClick(const Button& button) {
    const auto command = enumAt(button.index, RollButton::Next);
    if (!command || !button.objective)
        return;
    auto& world = *run_->world();
    auto& list = recipients_;
    const auto i = *button.objective;
    if (*command == RollButton::Previous || *command == RollButton::Next) {
        if (*command == RollButton::Previous && list.page > 0)
            --list.page;
        else if (*command == RollButton::Next)
            ++list.page;
        updateRecipients();
        return;
    }
    if (*command == RollButton::Recipient) {
        const auto* id = atOrNull(list.candidates, list.page * list.rows.size() + i);
        const auto panel = std::ranges::find(masterPanels_, list.roll, &RollPanel::roll);
        if (list.roll && panel != masterPanels_.end() && id && world.isLootMaster())
            panel->winner = *id;
    } else if (*command == RollButton::List) {
        if (const auto* view = atOrNull(masterPanels_, i)) {
            const auto open = list.roll != view->roll;
            list.roll = open ? view->roll : std::nullopt;
            list.page = 0;
            show(list.root, false);
            updateRecipients();
        }
        return;
    } else if (*command == RollButton::Award || *command == RollButton::Switch) {
        if (const auto* view = atOrNull(masterPanels_, i); view && view->roll) {
            if (*command == RollButton::Switch)
                world.switchToGreedNeed(*view->roll);
            else if (view->winner)
                world.selectLootWinner(*view->roll, *view->winner);
        }
    } else if (*command <= RollButton::Need) {
        if (const auto* view = atOrNull(greedPanels_, i); view && view->roll)
            world.selectGreedNeed(*view->roll, button.index);
    }
    list.roll.reset();
    show(list.root, false);
    update();
}

TooltipRequest ClientHud::rollTooltip(const Button& button) const {
    const auto command = enumAt(button.index, RollButton::Next);
    if (!button.objective ||
        (command != RollButton::MasterItem && command != RollButton::GreedItem))
        return {};
    const auto& panels = command == RollButton::MasterItem ? masterPanels_ : greedPanels_;
    const auto* view = atOrNull(panels, *button.objective);
    if (!view || !shown(view->slot.widget) || !view->slot.item)
        return {};
    const auto* item = run_->world()->items().find(*view->slot.item);
    if (!item)
        return {};
    return {.active = true,
            .name = item->name,
            .description = item->description,
            .rect = run_->layout().rectOf(*view->slot.widget)};
}

} // namespace aoui::emu
