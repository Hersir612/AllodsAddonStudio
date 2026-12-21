#include <format>
#include <iterator>
#include <ranges>
#include <string>

#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/world_items.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;
// Non-negative indices identify cells on the current page.
constexpr int kClose = -1;
constexpr int kPrevious = -2;
constexpr int kNext = -3;
constexpr int kMoney = -4;

[[nodiscard]] std::string plateName(int cell) {
    return std::format("Plate{:02}", cell + 1);
}
} // namespace

QString ClientHud::lootLabel(const FixtureItem& item) {
    auto name = item.name.isEmpty() ? item.sysName : item.name;
    if (item.count > 1)
        name += QStringLiteral(" ×%1").arg(item.count);
    return QStringLiteral("<body aligny='middle' color='0x%1'>%2</body>")
        .arg(QString::number(equipmentColor(item.quality).rgba(), 16), name.toHtmlEscaped());
}

void ClientHud::setupLoot(model::Widget& form) {
    lootBag_ = at(&form, {"LootBag"});
    lootCells_ = {};
    auto* selector = at(lootBag_, {"Selector"});
    if (!selector)
        return;
    form.PickChildrenOnly = true;
    form.Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 315.0F};
    form.Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 430.0F};
    markup(at(lootBag_, {"Label"}), clientHeading(caption("Loot")));
    action(at(lootBag_, {"Close"}), Control::Loot, kClose);
    action(at(selector, {"Previous"}), Control::Loot, kPrevious);
    action(at(selector, {"Next"}), Control::Loot, kNext);
    auto* page = label(*selector, "CurrentPage");
    page->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 34.0F, .HighPos = 34.0F};
    page->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};

    // Money is independent of the four item cells, including on a money-only page.
    auto* money = label(*lootBag_, "Money");
    money->TransparentInput = false;
    money->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 37.0F, .HighPos = 37.0F};
    money->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 57.0F, .Size = 30.0F};
    action(money, Control::Loot, kMoney);

    for (auto&& [i, cell] : std::views::enumerate(lootCells_)) {
        const auto index = static_cast<int>(i);
        auto* plate = at(lootBag_, {"Page", plateName(index)});
        auto* slot = at(plate, {"Slot"});
        if (!slot)
            continue;
        cell = slotWidget(*slot);
        show(at(slot, {"TopLeftIcon"}), false);
        show(at(slot, {"StatIcon"}), false);
        show(cell.count, false);
        if (auto* name = at(plate, {"Name"}))
            name->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
        action(plate, Control::Loot, index);
    }
}

void ClientHud::updateLoot() {
    if (!live(lootBag_))
        return;
    const auto& items = run_->world()->items();
    show(lootBag_, items.lootBagOpen());
    if (!items.lootBagOpen()) {
        lootPage_ = 0;
        return;
    }
    const auto& entries = items.lootContents();
    // Keep the Lua slot numbers. Skip wholly empty pages with a map lookup,
    // even for sparse fixtures declaring billions of slots.
    const auto current = entries.lower_bound(lootPage_ * kLootPageSize);
    if (current != entries.end())
        lootPage_ = current->first / kLootPageSize;
    else
        lootPage_ = entries.empty() ? 0 : entries.rbegin()->first / kLootPageSize;

    const auto first = entries.empty() ? 0 : entries.begin()->first / kLootPageSize;
    const auto last = entries.empty() ? 0 : entries.rbegin()->first / kLootPageSize;
    auto* selector = at(lootBag_, {"Selector"});
    show(selector, first != last);
    show(at(selector, {"Previous"}), lootPage_ > first);
    show(at(selector, {"Next"}), lootPage_ < last);
    markup(at(selector, {"CurrentPage"}),
           clientHeading(QStringLiteral("%1 / %2").arg(lootPage_ + 1).arg(last + 1)));
    auto* money = at(lootBag_, {"Money"});
    show(money, items.lootMoney() > 0);
    markup(money, clientHeading(caption("%1 copper").arg(items.lootMoney())));
    for (auto&& [i, cell] : std::views::enumerate(lootCells_)) {
        const auto index = static_cast<int>(i);
        auto* plate = at(lootBag_, {"Page", plateName(index)});
        const auto entry = entries.find(lootPage_ * kLootPageSize + index);
        show(plate, entry != entries.end());
        if (entry == entries.end())
            continue;
        updateSlot(cell, entry->second);
        if (const auto* item = items.find(entry->second))
            markup(at(plate, {"Name"}), lootLabel(*item));
    }
}

void ClientHud::lootClick(const Button& button) {
    auto& world = *run_->world();
    const auto& entries = world.items().lootContents();
    if (!shown(lootBag_) || !world.items().lootBagOpen())
        return;
    if (button.index == kClose) {
        world.closeLootBag();
    } else if (button.index == kNext) {
        const auto end = entries.upper_bound(lootPage_ * kLootPageSize + (kLootPageSize - 1));
        if (end != entries.end())
            lootPage_ = end->first / kLootPageSize;
    } else if (button.index == kPrevious) {
        const auto first = entries.lower_bound(lootPage_ * kLootPageSize);
        if (first != entries.begin())
            lootPage_ = std::prev(first)->first / kLootPageSize;
    } else if (button.index == kMoney) {
        // A refused transfer leaves the amount available.
        static_cast<void>(world.takeLootMoney());
    } else if (const auto* cell = atOrNull(lootCells_, button.index)) {
        const int slot = lootPage_ * kLootPageSize + button.index;
        const auto entry = entries.find(slot);
        if (entry != entries.end() && entry->second == cell->item)
            // Refusal preserves the cell, so it can be tried again.
            static_cast<void>(world.takeLootItem(slot));
    }
    update();
}

TooltipRequest ClientHud::lootTooltip(const Button& button) const {
    const auto& items = run_->world()->items();
    if (!items.lootBagOpen() || !shown(lootBag_))
        return {};
    if (button.index == kMoney) {
        const auto* money = at(lootBag_, {"Money"});
        if (items.lootMoney() > 0 && shown(money))
            return {.active = true,
                    .name = caption("%1 copper").arg(items.lootMoney()),
                    .rect = run_->layout().rectOf(*money)};
        return {};
    }
    const auto* cell = atOrNull(lootCells_, button.index);
    if (!cell || !cell->item || !shown(cell->widget))
        return {};
    const auto* item = items.find(*cell->item);
    if (!item)
        return {};
    QStringList details{item->itemClassName, item->description};
    details.removeAll(QString{});
    return {.active = true,
            .name = item->name.isEmpty() ? item->sysName : item->name,
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*cell->widget)};
}

} // namespace aoui::emu
