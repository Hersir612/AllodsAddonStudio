#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <variant>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/global_constants.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/layer_textures.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

void setQuantity(const WidgetBinding& binding, Widget& field, int count) {
    const auto text = QString::number(count);
    binding.textValues().set(field, {}, text);
    binding.registry().setCursorPos(field, static_cast<int>(text.size()));
    binding.registry().touch();
}
} // namespace

void ClientHud::setupQuantity(std::string_view addon, Widget& form) {
    // In build 630 ContextSplitstack belongs to the vendor. Inventory moves
    // use the split panel of ContextDragNDrop.
    const bool split = addon == "ContextDragNDrop";
    auto& controls = split ? splitControls_ : buyControls_;
    if (quantity_ && quantityPanel() == controls.panel)
        closeQuantity();
    controls = {};
    auto* panel = at(&form, {split ? "Split" : "BuyItemsStack"});
    if (!panel)
        return;
    controls.panel = panel;
    show(panel, false);
    controls.icon = at(panel, {"Icon"});
    if (controls.icon)
        addTextureLayer(*controls.icon);
    auto* cancel = at(panel, {split ? "BtnCancel" : "Cancel"});
    if (split) {
        // The script normally sizes the panel to its message at run time.
        panel->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 160.0F};
        controls.accept = at(panel, {"BtnAssept"});
        controls.edit = at(panel, {"Spinner", "Edit"});
        controls.less = at(panel, {"Spinner", "BtnLeft"});
        controls.more = at(panel, {"Spinner", "BtnRight"});
        controls.title = at(panel, {"Message"});
        controls.value = at(controls.icon, {"Count"});
        if (controls.value)
            controls.value->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .Size = 18.0F};
        auto* header = at(panel, {"Header", "Label"});
        if (header)
            header->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        markup(header, clientHeading(caption("Split stack")));
        action(at(panel, {"Close"}), Control::QuantityCancel);
        show(at(&form, {"DragNDropCursor"}), false);
    } else {
        controls.accept = at(panel, {"Accept"});
        controls.edit = at(panel, {"Edit", "EditLineBack", "EditLine"});
        controls.less = at(panel, {"Edit", "Decrement"});
        controls.more = at(panel, {"Edit", "Increment"});
        controls.title = at(panel, {"Name"});
        if (controls.title)
            controls.title->Placement.X = {
                .Align = WIDGET_ALIGN_BOTH, .Pos = 15.0F, .HighPos = 15.0F};
        auto* price = at(panel, {"Price"});
        show(at(price, {"CurrencyPanel02"}), false);
        show(at(price, {"CurrencyPanel03"}), false);
        auto* currency = at(price, {"CurrencyPanel01"});
        show(at(currency, {"Image"}), false);
        if (currency)
            currency->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        controls.value = at(currency, {"Value"});
        if (controls.value)
            controls.value->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    }
    if (auto* edit = dynamic_cast<model::WidgetEditLine*>(controls.edit))
        edit->maxSymbolsCount = std::numeric_limits<int>::digits10 + 1;
    markup(controls.accept, clientHeading(split ? caption("Split") : caption("Buy")));
    markup(cancel, clientHeading(caption("Cancel")));
    action(cancel, Control::QuantityCancel);
    action(controls.accept, Control::QuantityAccept);
    action(controls.less, Control::QuantityStep, -1);
    action(controls.more, Control::QuantityStep, 1);
    action(controls.edit, Control::QuantityEdit);
}

const ClientHud::QuantityControls& ClientHud::quantityControls() const {
    return quantity_ && std::holds_alternative<SplitRequest>(quantity_->operation) ? splitControls_
                                                                                   : buyControls_;
}

Widget* ClientHud::quantityPanel() const {
    return quantity_ ? quantityControls().panel : nullptr;
}

bool ClientHud::quantityOpen() const {
    return shown(quantityPanel());
}

void ClientHud::openQuantity(QuantityRequest request, int initial, const FixtureItem& item) {
    if (quantity_ || !currentQuantity(request))
        return;
    quantity_ = request;
    const auto& controls = quantityControls();
    if (!live(controls.panel) || !live(controls.edit) || !live(controls.accept)) {
        quantity_.reset();
        return;
    }
    auto& binding = run_->binding();
    markup(controls.title, clientHeading(item.name));
    if (live(controls.icon)) {
        const auto* picture = resolveTexture_ && !item.imageRef.isEmpty()
                                  ? resolveTexture_(item.imageRef.toStdString())
                                  : nullptr;
        binding.textures().set(*controls.icon, picture);
    }
    setQuantity(binding, *controls.edit, initial);
    show(controls.panel, true);
    updateQuantity();
    if (quantityOpen())
        binding.setFocused(controls.edit);
    flushVisibility();
}

void ClientHud::closeQuantity() {
    if (!quantity_)
        return;
    const auto& controls = quantityControls();
    quantity_.reset();
    show(controls.panel, false);
    auto& binding = run_->binding();
    if (binding.focused() == controls.edit)
        binding.setFocused(nullptr);
}

void ClientHud::dropStack(const ItemDrag& item, ItemContainer to, int destination, int modifiers) {
    auto& world = *run_->world();
    std::optional<int> count;
    // The client has SplitFrom handlers only within one container.
    if (item.container == to && item.count > 1 && modifiers != 0) {
        const auto* source = world.items().find(item.item);
        if (!source || source->locked)
            return;
        if (!live(splitControls_.panel))
            return;
        if (modifiers == static_cast<int>(KeyboardFlag::Shift))
            count = 1;
        else if (modifiers == static_cast<int>(KeyboardFlag::Ctrl))
            count = item.count / 2;
        else {
            openQuantity({.operation = SplitRequest{.source = item, .destination = destination},
                          .origin = to == ItemContainer::Inventory ? bag_ : deposit_,
                          .limit = item.count},
                         item.count / 2, *source);
            return;
        }
    }
    if (world.moveContainerSlot(item.container, item.slot, to, destination, count))
        update();
}

bool ClientHud::currentQuantity(const QuantityRequest& request) const {
    if (!shown(request.origin))
        return false;
    const auto& world = *run_->world();
    if (const auto* split = std::get_if<SplitRequest>(&request.operation)) {
        const auto& source = split->source;
        const auto& items = world.items();
        const auto* held = items.find(source.item);
        return held != nullptr && !held->locked && held->enabled && held->count == source.count &&
               world.containerOpen(source.container) &&
               items.at(source.container, source.slot) == source.item && split->destination >= 0 &&
               split->destination < items.sizeOf(source.container) &&
               !items.at(source.container, split->destination);
    }
    const auto& buy = std::get<PurchaseRequest>(request.operation);
    const auto& npc = world.npc();
    const auto* stock = npc.shelf(buy.shelf);
    const auto* ware = stock ? atOrNull(*stock, buy.entry) : nullptr;
    return npc.service() == NpcService::Vendor && buy.conversation == npc.conversation() &&
           vendor_.shelf == buy.shelf && ware != nullptr && buy.item == ware->item &&
           buy.price == ware->price && (ware->quantity == -1 || ware->quantity == request.limit);
}

int ClientHud::quantityValue() const {
    const auto* edit = quantityControls().edit;
    if (!live(edit))
        return 0;
    const auto text = run_->binding().textValues().value(*edit, {});
    if (!text || !std::ranges::all_of(*text, [](QChar c) { return c >= u'0' && c <= u'9'; }))
        return 0;
    return text->toInt(); // Overflow and empty input both give zero, never a valid order.
}

bool ClientHud::canSubmitQuantity(const QuantityRequest& request, int count) const {
    if (count < 1 || count > request.limit || !currentQuantity(request))
        return false;
    if (const auto* buy = std::get_if<PurchaseRequest>(&request.operation)) {
        const auto& world = *run_->world();
        const auto* stock = world.npc().shelf(buy->shelf);
        const auto* ware = stock ? atOrNull(*stock, buy->entry) : nullptr;
        return ware != nullptr && world.canBuy(*ware, count);
    }
    return true;
}

void ClientHud::updateQuantity() {
    if (!quantity_)
        return;
    const auto& controls = quantityControls();
    if (!quantityOpen() || shown(dialog_) || !shown(controls.edit) || !live(controls.accept) ||
        !currentQuantity(*quantity_)) {
        closeQuantity();
        return;
    }
    const auto count = quantityValue();
    const auto* buy = std::get_if<PurchaseRequest>(&quantity_->operation);
    const auto enable = [this](Widget* widget, bool value) {
        if (live(widget) && widget->Enabled.value_or(true) != value) {
            widget->Enabled = value;
            run_->binding().registry().touch();
        }
    };
    enable(controls.accept, canSubmitQuantity(*quantity_, count));
    enable(controls.less, count > (buy ? 0 : 1));
    enable(controls.more, count < quantity_->limit);
    const auto total = buy ? caption("%1 copper").arg(static_cast<std::int64_t>(count) * buy->price)
                           : QString::number(count);
    markup(controls.value, clientHeading(total));
}

void ClientHud::stepQuantity(int direction, int modifiers) {
    if (!quantityOpen() || !live(quantityControls().edit))
        return;
    // Vendor and inventory scripts assign different shortcuts to the two large steps.
    constexpr int kSmallStep = 5;
    constexpr int kShiftStep = 10;
    constexpr int kLargeStep = 50;
    const bool purchase = std::holds_alternative<PurchaseRequest>(quantity_->operation);
    int step = 1;
    if (modifiers == static_cast<int>(KeyboardFlag::Shift))
        step = kShiftStep;
    else if (modifiers == static_cast<int>(KeyboardFlag::Ctrl))
        step = purchase ? kSmallStep : kLargeStep;
    else if (modifiers == static_cast<int>(KeyboardFlag::Alt))
        step = purchase ? kLargeStep : kSmallStep;
    const auto next = base::addSaturating(quantityValue(), direction * step);
    setQuantity(run_->binding(), *quantityControls().edit,
                std::clamp(next, purchase ? 0 : 1, quantity_->limit));
    updateQuantity();
}

void ClientHud::submitQuantity() {
    const auto* panel = quantityPanel();
    if (!shown(panel) || shown(dialog_))
        return;
    const int count = quantityValue();
    const auto request = *quantity_;
    if (!canSubmitQuantity(request, count)) {
        updateQuantity();
        flushVisibility();
        return;
    }
    // Focus and inventory notifications may run Lua, including another purchase.
    // Detach the pending choice first and recheck its source after losing focus.
    closeQuantity();
    if (live(panel) && canSubmitQuantity(request, count)) {
        auto& world = *run_->world();
        if (const auto* split = std::get_if<SplitRequest>(&request.operation)) {
            const auto& source = split->source;
            // A refused move has no effect, and update() refreshes the source in either case.
            static_cast<void>(world.moveContainerSlot(source.container, source.slot,
                                                      source.container, split->destination, count));
        } else {
            const auto& buy = std::get<PurchaseRequest>(request.operation);
            // The vendor validates inventory space atomically at purchase time.
            static_cast<void>(world.buyFromVendor(buy.shelf, buy.entry, count));
        }
    }
    update();
}

} // namespace aoui::emu
