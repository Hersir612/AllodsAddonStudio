#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <string_view>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/world_roster.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr std::int64_t kGold = 10'000;
constexpr std::int64_t kSilver = 100;
constexpr std::array kCoinFields{"GoldEditLine", "SilverEditLine", "CopperEditLine"};
constexpr std::array kValues{kGold, kSilver, std::int64_t{1}};
constexpr int kGoldDigits = 6;
constexpr int kChangeDigits = 2;

void setCoin(const WidgetBinding& binding, Widget* field, std::int64_t amount) {
    if (!field)
        return;
    const auto value = amount != 0 ? QString::number(amount) : QString{};
    if (binding.textValues().value(*field, {}).value_or(QString{}) == value)
        return;
    binding.textValues().set(*field, {}, value);
    binding.registry().setCursorPos(*field, static_cast<int>(value.size()));
    binding.registry().touch();
}
} // namespace

void ClientHud::setupTrade(Widget& form) {
    trade_ = {.form = &form, .main = at(&form, {"ParentForm"})};
    form.Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 45.0F, .Size = 475.0F};
    form.Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 485.0F};
    show(&form, false);
    auto* main = trade_.main;
    action(at(main, {"GoldenCorner", "CornerCross"}), Control::TradeClose);
    action(at(main, {"UserFrame", "ButtonAgree"}), Control::TradePrimary);
    action(at(main, {"TradeConfirmation", "ButtonFinalAgree"}), Control::TradeFinal);
    show(at(main, {"TradeConfirmation", "FinalCountdown"}), false);
    show(at(main, {"UserFrame", "FinalConfirm"}), false);
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(caption("Trade")));
    markup(at(main, {"TradeConfirmation", "FinalTradeConfirmationText"}),
           clientHeading(caption("Confirm the exchange")));
    for (const auto* side : {"UserFrame", "CustomerFrame"}) {
        const bool mine = std::string_view(side) == "UserFrame";
        auto* frame = at(main, {side});
        // The client's animated AcceptMark renders as an opaque rectangle
        // without its effect. Keep the terms visible and mark the name instead.
        show(at(frame, {"AcceptMark"}), false);
        for (auto [i, field] : std::views::enumerate(kCoinFields)) {
            if (auto* edit = dynamic_cast<model::WidgetEditLine*>(at(frame, {field}))) {
                edit->maxSymbolsCount = i == 0 ? kGoldDigits : kChangeDigits;
                edit->TransparentInput = !mine;
                if (mine)
                    action(edit, Control::TradeMoney);
            }
        }
        for (auto&& [i, cell] : std::views::enumerate(mine ? trade_.mine : trade_.theirs)) {
            auto* plate = at(frame, {std::format("Plate{:02}", i + 1)});
            auto* icon = at(plate, {"ItemIcon"});
            if (!icon)
                continue;
            cell = slotWidget(*icon);
            cell.count->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .Size = 17.0F};
            show(at(icon, {"Frame", "Cooldown"}), false);
            show(at(icon, {"Frame", "Countdown"}), false);
            show(at(icon, {"TopLeftIcon"}), false);
            show(at(icon, {"StatIcon"}), false);
            if (mine)
                action(plate, Control::TradeSlot, static_cast<int>(i));
        }
    }
}

bool ClientHud::editingTrade() const {
    const auto* focus = run_->focusedWidget();
    if (!live(focus) || !live(trade_.main))
        return false;
    const auto button = buttonAt(focus);
    return button && button->control == Control::TradeMoney;
}

std::optional<std::int64_t> ClientHud::tradeMoney() const {
    const auto& binding = run_->binding();
    std::int64_t total = 0;
    for (const auto [i, name] : std::views::enumerate(kCoinFields)) {
        const auto* field = at(trade_.main, {"UserFrame", name});
        if (!live(field))
            return {};
        const auto value = binding.textValues().value(*field, {}).value_or(QString{});
        if (value.isEmpty())
            continue;
        bool ok = false;
        const auto amount = value.toInt(&ok);
        if (!ok || amount < 0 || (i != 0 && amount >= kSilver))
            return {};
        total += amount * kValues.at(static_cast<std::size_t>(i));
    }
    return total <= std::numeric_limits<int>::max() ? std::optional{total} : std::nullopt;
}

void ClientHud::tradeMoneyChanged() {
    auto& world = *run_->world();
    const auto& deal = world.exchange();
    if (!deal || deal->serial != trade_.serial || deal->invited || !shown(trade_.main))
        return;
    if (const auto amount = tradeMoney(); amount && *amount != deal->mine.money)
        world.setExchangeMoney(*amount);
    update();
}

void ClientHud::tradeClick(Button button) {
    auto& world = *run_->world();
    const auto& deal = world.exchange();
    if (!deal || deal->serial != trade_.serial || !shown(trade_.main))
        return;
    if (button.control == Control::TradeClose)
        world.cancelExchange();
    else if (button.control == Control::TradeSlot) {
        const auto* cell = atOrNull(trade_.mine, button.index);
        const auto* id = atOrNull(deal->mine.items, button.index);
        if (cell && id && cell->item == *id)
            world.removeExchangeItem(button.index);
    } else if (button.control == Control::TradePrimary || button.control == Control::TradeFinal) {
        if (tradeMoney() != deal->mine.money)
            return;
        // Confirm only the proposal the player saw. Losing focus can invoke Lua.
        const auto* main = trade_.main;
        const auto before = *deal;
        if (editingTrade())
            run_->binding().setFocused(nullptr);
        if (!deal || deal->serial != before.serial || trade_.main != main || !shown(main) ||
            deal->mine.items != before.mine.items || deal->mine.money != before.mine.money ||
            tradeMoney() != deal->mine.money)
            return;
        world.confirmExchange(button.control == Control::TradePrimary
                                  ? WorldHost::ExchangeConfirmation::Primary
                                  : WorldHost::ExchangeConfirmation::Final);
    }
    update();
}

void ClientHud::updateTrade() {
    const auto& world = *run_->world();
    const auto& deal = world.exchange();
    const bool fresh = deal && deal->serial != trade_.serial;
    const bool incoming = deal && deal->invited && deal->incoming && live(trade_.main);
    if (pendingDialog_ == MenuDialog::TradeInvite && (!incoming || fresh || !live(dialog_))) {
        pendingDialog_.reset();
        show(dialog_, false);
    }
    if (!live(trade_.main))
        return;
    const auto* partner = deal ? world.roster().find(deal->partner) : nullptr;
    const bool active = partner != nullptr && !deal->invited;
    auto* main = trade_.main;
    show(trade_.form, active);
    show(main, active);
    if (!active || fresh) {
        trade_.money.reset();
        if (editingTrade()) {
            run_->binding().setFocused(nullptr);
            return; // A focus callback can replace the form or the exchange.
        }
    }
    if (!deal || !partner)
        return;
    trade_.serial = deal->serial;
    if (incoming && !pendingDialog_ && !quantityOpen()) {
        closePopup();
        openMenuDialog(MenuDialog::TradeInvite);
    }
    if (!active)
        return;
    if (!trade_.money && live(bag_))
        show(bag_, true);
    const bool final = deal->mine.primaryConfirmed && deal->theirs.primaryConfirmed;
    show(at(main, {"TradeConfirmation"}), final);
    for (const auto* side : {"UserFrame", "CustomerFrame"}) {
        const bool mine = std::string_view(side) == "UserFrame";
        const auto& offer = mine ? deal->mine : deal->theirs;
        auto* frame = at(main, {side});
        auto playerName = mine ? world.avatar().name : partner->unit.name;
        if (offer.primaryConfirmed)
            playerName += QStringLiteral(" (") + caption("Agreed") + QStringLiteral(")");
        markup(at(frame, {"UserInfo"}), clientHeading(playerName));
        show(at(frame, {"ButtonAgree"}), !final && (mine || offer.primaryConfirmed));
        if (!mine || trade_.money != offer.money) {
            for (const auto [i, name] : std::views::enumerate(kCoinFields)) {
                const auto amount = offer.money / kValues.at(static_cast<std::size_t>(i));
                setCoin(run_->binding(), at(frame, {name}), i == 0 ? amount : amount % kSilver);
            }
        }
        for (auto&& [i, cell] : std::views::enumerate(mine ? trade_.mine : trade_.theirs)) {
            const auto id = offer.items.at(static_cast<std::size_t>(i));
            updateSlot(cell, id);
            show(cell.count, cell.stack > 1);
            const auto* item = id ? world.items().find(*id) : nullptr;
            markup(at(frame, {std::format("Plate{:02}", i + 1), "ItemName"}),
                   item ? lootLabel(*item) : QString{});
        }
    }
    trade_.money = deal->mine.money;
}
} // namespace aoui::emu
