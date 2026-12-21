#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>

#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_npc.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;
using enum NpcWorld::Shelf;
constexpr std::array kShelves{Stock, Buyback, Secondhand};
constexpr std::array kTabs{"TabTrade", "TabBuyback", "TabPlayerTrade"};
constexpr int kCopperPerGold = 10'000;
constexpr int kCopperPerSilver = 100;

[[nodiscard]] int purchaseQuantity(NpcWorld::Shelf shelf, const FixtureVendorItem& ware) {
    return shelf == Buyback && ware.quantity > 0 ? ware.quantity : 1;
}

[[nodiscard]] std::int64_t priceOf(NpcWorld::Shelf shelf, const FixtureVendorItem& ware) {
    return static_cast<std::int64_t>(ware.price) * purchaseQuantity(shelf, ware);
}
} // namespace

void ClientHud::setupVendor() {
    vendor_ = {};
    auto* main = window(Window::Vendor);
    auto* frame = at(main, {"BackFrame"});
    if (!frame)
        return;
    if (auto* form = run_->binding().stockForm("ContextVendorTrade")) {
        // Keep the bag accessible to the right of the shop on narrow screens.
        form->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 35.0F, .Size = 468.0F};
        form->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 673.0F};
    }
    for (auto* child : WidgetRegistry::childrenOf(*frame)) {
        if (child->Name.empty() && dynamic_cast<model::WidgetButton*>(child)) {
            child->Name = "Close";
            action(child, Control::WindowClose, static_cast<int>(Window::Vendor));
        }
    }
    const std::array titles{caption("Trade"), caption("Buyback"), caption("Second-hand")};
    for (const auto& [i, name] : std::views::enumerate(kTabs)) {
        auto* tab = at(main, {"TabPanel", name});
        action(tab, Control::VendorTab, static_cast<int>(i));
        markup(tab, clientHeading(titles.at(static_cast<std::size_t>(i))));
    }
    action(at(frame, {"ActionLeft"}), Control::VendorPage, -1);
    action(at(frame, {"ActionRight"}), Control::VendorPage, 1);
    show(at(frame, {"VendorReputationTitle"}), false);
    if (auto* copper = at(frame, {"Money", "Value01"}))
        copper->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 23.0F, .Size = 24.0F};
    if (auto* silver = at(frame, {"Money", "Value02"}))
        silver->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 69.0F, .Size = 24.0F};
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(caption("Trade")));
    markup(at(frame, {"VendorTitle"}),
           clientHeading(caption("Right-click a bag item to sell its stack")));
    for (auto&& [i, cell] : std::views::enumerate(vendor_.cells)) {
        auto* plate = at(frame, {std::format("Plate{:02}", i + 1)});
        auto* icon = at(plate, {"ItemIcon"});
        if (!icon)
            continue;
        cell = slotWidget(*icon);
        show(at(icon, {"Frame", "Cooldown"}), false);
        show(at(icon, {"Frame", "Countdown"}), false);
        show(at(icon, {"TopLeftIcon"}), false);
        show(at(icon, {"StatIcon"}), false);
        if (cell.count)
            cell.count->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .Size = 18.0F};
        action(plate, Control::VendorCell, static_cast<int>(i));
        auto* money = at(plate, {"Money"});
        show(at(money, {"CurrencyPanel02"}), false);
        show(at(money, {"CurrencyPanel03"}), false);
        auto* price = at(money, {"CurrencyPanel01"});
        show(at(price, {"Image"}), false);
        if (price)
            price->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        if (auto* value = at(price, {"Value"}))
            value->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 5.0F, .HighPos = 5.0F};
    }
}

void ClientHud::updateVendor() {
    auto* main = window(Window::Vendor);
    if (!live(main))
        return;
    const auto& world = *run_->world();
    const auto& npc = world.npc();
    if (npc.service() != NpcService::Vendor || !npc.interlocutor()) {
        show(main, false);
        return;
    }
    if (!main->Visible.value_or(true) || vendor_.conversation != npc.conversation()) {
        vendor_.conversation = npc.conversation();
        vendor_.shelf = Stock;
        vendor_.page = 0;
        show(main, true);
        show(bag_, true);
        noteWindow(Window::Vendor);
    }
    const auto* stock = npc.shelf(vendor_.shelf);
    if (!stock)
        return;
    auto* frame = at(main, {"BackFrame"});
    markup(at(frame, {"VendorInfo"}), clientHeading(npc.interlocutor()->name));
    const auto money = world.settings().money;
    text(at(frame, {"Money", "Value01"}), QString::number(money % kCopperPerSilver));
    text(at(frame, {"Money", "Value02"}),
         QString::number(money / kCopperPerSilver % kCopperPerSilver));
    text(at(frame, {"Money", "Value03"}), QString::number(money / kCopperPerGold));
    auto* tabs = at(main, {"TabPanel"});
    const auto current = std::ranges::find(kShelves, vendor_.shelf);
    selectTabs(
        std::array{at(tabs, {"TabTrade"}), at(tabs, {"TabBuyback"}), at(tabs, {"TabPlayerTrade"})},
        static_cast<std::size_t>(current - kShelves.begin()));
    const auto size = vendor_.cells.size();
    const auto last = stock->empty() ? 0 : (stock->size() - 1) / size;
    vendor_.page = std::min(vendor_.page, last);
    show(at(frame, {"ActionLeft"}), vendor_.page > 0);
    show(at(frame, {"ActionRight"}), vendor_.page < last);
    markup(at(frame, {"CurrentPage"}),
           clientHeading(QStringLiteral("%1 / %2").arg(vendor_.page + 1).arg(last + 1)));
    for (auto&& [i, cell] : std::views::enumerate(vendor_.cells)) {
        const auto* ware = atOrNull(*stock, vendor_.page * size + static_cast<std::size_t>(i));
        auto* plate = at(frame, {std::format("Plate{:02}", i + 1)});
        show(plate, ware != nullptr);
        if (!ware)
            continue;
        updateSlot(cell, ware->item);
        markup(cell.count, clientHeading(ware->quantity < 0 ? QStringLiteral("∞")
                                                            : QString::number(ware->quantity)));
        const auto quantity = purchaseQuantity(vendor_.shelf, *ware);
        const bool available = world.canBuy(*ware, quantity);
        show(at(cell.widget, {"Frame", "Locked"}), !available);
        text(at(plate, {"ItemName"}), ware->description.name);
        auto* value = at(plate, {"Money", "CurrencyPanel01", "Value"});
        markup(value, clientHeading(ware->quantity == 0
                                        ? caption("Sold out")
                                        : caption("%1 copper").arg(priceOf(vendor_.shelf, *ware))));
    }
}

TooltipRequest ClientHud::vendorTooltip(int cell) const {
    const auto* slot = atOrNull(vendor_.cells, cell);
    if (!slot || !shown(slot->widget))
        return {};
    const auto& world = *run_->world();
    const auto* stock = world.npc().shelf(vendor_.shelf);
    const auto index = vendor_.page * vendor_.cells.size() + static_cast<std::size_t>(cell);
    const auto* ware = stock ? atOrNull(*stock, index) : nullptr;
    if (!ware || ware->item != slot->item)
        return {};
    QStringList details{ware->description.description,
                        caption("%1 copper").arg(priceOf(vendor_.shelf, *ware))};
    if (ware->quantity >= 0)
        details.append(caption("In stock — %1").arg(ware->quantity));
    if (live(buyControls_.panel) && ware->quantity != 0)
        details.append(caption("Shift+right-click to buy multiple items"));
    if (!world.canBuy(*ware, purchaseQuantity(vendor_.shelf, *ware)))
        details.append(caption("Purchase unavailable"));
    details.removeAll(QString{});
    return {.active = true,
            .name = ware->description.name,
            .description = details.join(u'\n'),
            .rect = run_->layout().rectOf(*slot->widget)};
}

void ClientHud::openPurchase(int cell) {
    const auto& world = *run_->world();
    const auto& npc = world.npc();
    const auto* row = atOrNull(vendor_.cells, cell);
    const auto* stock = npc.shelf(vendor_.shelf);
    if (!row || !shown(row->widget) || !stock || npc.service() != NpcService::Vendor ||
        vendor_.conversation != npc.conversation())
        return;
    const auto entry = vendor_.page * vendor_.cells.size() + static_cast<std::size_t>(cell);
    const auto* ware = atOrNull(*stock, entry);
    if (!ware || ware->item != row->item || ware->quantity == 0 || ware->quantity < -1 ||
        ware->price < 0)
        return;
    // ClassBuyItemsStack uses this limit only for unbounded vendor stock.
    constexpr int kUnlimitedPurchaseLimit = 10'000;
    openQuantity({.operation = PurchaseRequest{.shelf = vendor_.shelf,
                                               .entry = entry,
                                               .conversation = vendor_.conversation,
                                               .item = ware->item,
                                               .price = ware->price},
                  .origin = window(Window::Vendor),
                  .limit = ware->quantity == -1 ? kUnlimitedPurchaseLimit : ware->quantity},
                 0, ware->description);
}

void ClientHud::vendorClick(Button button) {
    auto& world = *run_->world();
    if (world.npc().service() != NpcService::Vendor ||
        vendor_.conversation != world.npc().conversation())
        return;
    if (button.control == Control::VendorTab) {
        if (const auto* tab = atOrNull(kShelves, button.index)) {
            vendor_.shelf = *tab;
            vendor_.page = 0;
        }
    } else if (button.control == Control::VendorPage) {
        if (button.index > 0)
            ++vendor_.page;
        else if (vendor_.page > 0)
            --vendor_.page;
    } else if (const auto* cell = atOrNull(vendor_.cells, button.index)) {
        const auto* stock = world.npc().shelf(vendor_.shelf);
        const auto index =
            vendor_.page * vendor_.cells.size() + static_cast<std::size_t>(button.index);
        const auto* ware = stock ? atOrNull(*stock, index) : nullptr;
        if (ware && ware->item == cell->item)
            // Refused transactions keep this page and all its prices intact.
            static_cast<void>(
                world.buyFromVendor(vendor_.shelf, index, purchaseQuantity(vendor_.shelf, *ware)));
    }
    update();
}

} // namespace aoui::emu
