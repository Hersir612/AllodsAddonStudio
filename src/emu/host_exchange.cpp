#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QScopedValueRollback>
#include <QString>

#include "emu/event_payload.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"

namespace aoui::emu {
namespace {
using enum ItemContainer;
using Offer = WorldHost::ExchangeOffer;
using State = WorldHost::ExchangeState;

constexpr auto kPrimary = "EVENT_ITEMS_EXCHANGE_OFFER_PRIMARY_CONFIRMED_CHANGED";
constexpr auto kFinal = "EVENT_ITEMS_EXCHANGE_OFFER_FINAL_CONFIRMED_CHANGED";
constexpr auto kItems = "EVENT_ITEMS_EXCHANGE_OFFER_ITEMS_CHANGED";
constexpr auto kMoney = "EVENT_ITEMS_EXCHANGE_OFFER_MONEY_CHANGED";
constexpr auto kState = "EVENT_ITEMS_EXCHANGE_STATE_CHANGED";

[[nodiscard]] bool tradable(const FixtureItem& item) {
    return item.enabled && !item.locked && item.tradable && !item.bound && item.count > 0;
}

[[nodiscard]] bool inBag(const ItemWorld& items, ItemId id) {
    const auto place = items.placementOf(id);
    return place && place->container == Inventory && place->slot && *place->slot >= 0 &&
           *place->slot < items.sizeOf(Inventory);
}

void offerEvent(WorldHost& world, const char* event, SlotId player) {
    world.fireEvent(event, EventPayload{}.set("offerId", ObjectRef{.unit = player}));
}

void put(Offer& offer, int slot, ItemId id, int count) {
    const auto index = static_cast<std::size_t>(slot);
    offer.items.at(index) = id;
    offer.counts.at(index) = count;
}

[[nodiscard]] bool validOffer(const ItemWorld& items, const Offer& offer) {
    for (const auto& [slot, id] : std::views::enumerate(offer.items)) {
        if (!id)
            continue;
        const auto* item = items.find(*id);
        if (!item || !tradable(*item) ||
            item->count != offer.counts.at(static_cast<std::size_t>(slot)))
            return false;
    }
    return true;
}
} // namespace

void WorldHost::loadExchange() {
    // The partner's stacks are loose like mail attachments until one successful
    // settlement. Declining and reopening reuse their original identities.
    partnerOffer_.money = std::clamp<std::int64_t>(settings().exchangePartnerMoney, 0,
                                                   std::numeric_limits<int>::max());
    for (const auto& [slot, item] : settings().exchangePartnerItems) {
        if (atOrNull(partnerOffer_.items, slot) && !item.sysName.isEmpty() && tradable(item))
            put(partnerOffer_, slot, items_.addLoose(item), item.count);
    }
    if (!settings().inExchange && !settings().exchangeIncoming)
        return;
    auto partner = roster_.uniqueUnitNamed(settings().exchangePartner);
    if (settings().exchangePartner.isEmpty()) {
        for (const auto* unit : roster_.live()) {
            if (exchangeParticipant(unit->id)) {
                partner = unit->id;
                break;
            }
        }
    }
    if (!partner || !exchangeParticipant(*partner))
        return;
    if (settings().inExchange) {
        exchange_ = Exchange{.serial = ++exchangeSerial_, .partner = *partner};
        openExchangeTable();
    } else {
        initialExchangeInvite_ = partner;
    }
}

bool WorldHost::exchangeParticipant(SlotId partner) const {
    const auto* unit = roster_.find(partner);
    return unit != nullptr && partner != roster_.avatarId() && unit->unit.player &&
           !unit->unit.aggressive && !unit->unit.dead && !avatar().dead;
}

bool WorldHost::canReceiveExchange(SlotId partner) const {
    return !exchange_ && !dispatchingExchange_ && exchangeParticipant(partner);
}

// Both VMs must see the same offer during one notification. Lua can cancel or
// withdraw a stack while handling it. Collapse duplicate requests and drain
// them only once all listeners have returned. Each pass removes a real stack
// or ends the exchange, so even a callback repeating itself is bounded.
void WorldHost::announceExchange(std::function_ref<void()> notify) {
    {
        const QScopedValueRollback distributing(dispatchingExchange_, true);
        notify();
    }
    const auto pending = std::exchange(removeExchangePending_, {});
    const bool canceled = std::exchange(cancelExchangePending_, false);
    // A listener can kick the partner (or leave the party) synchronously.
    // Finish after the entire fan-out, before honoring queued UI changes.
    if (exchange_ && !exchangeParticipant(exchange_->partner)) {
        finishExchange(State::Lost);
        return;
    }
    if (canceled) {
        cancelExchange();
        return;
    }
    for (const auto [slot, remove] : std::views::enumerate(pending))
        if (remove)
            removeExchangeItem(static_cast<int>(slot));
}

void WorldHost::reportExchangeError(const QString& partner, const QString& error) {
    const bool incoming = exchange_ && exchange_->incoming;
    const auto payload = EventPayload{}
                             .set("inviter", Wide{.text = incoming ? partner : avatar().name})
                             .set("invited", Wide{.text = incoming ? avatar().name : partner})
                             .set("error", Ascii{.text = error});
    announceExchange([&] { fireEvent("EVENT_ITEMS_EXCHANGE_ERROR", payload); });
}

void WorldHost::receiveExchange(SlotId partner) {
    if (!canReceiveExchange(partner))
        return;
    exchange_ = Exchange{.serial = ++exchangeSerial_, .partner = partner, .incoming = true};
    announceExchange([&] {
        fireEvent("EVENT_ITEMS_EXCHANGE_INVITED");
        fireEvent(kState);
    });
}

void WorldHost::inviteToExchange(const QString& name) {
    if (exchange_ || dispatchingExchange_)
        return;
    if (const auto partner = roster_.uniqueUnitNamed(name))
        inviteToExchange(*partner);
    else
        reportExchangeError(
            name, QStringLiteral("ENUM_MsgStartExchangeResultResult_INVITEDAVATARNOTFOUND"));
}

void WorldHost::inviteToExchange(SlotId partner) {
    if (exchange_ || dispatchingExchange_)
        return;
    if (!exchangeParticipant(partner)) {
        const auto* unit = roster_.find(partner);
        auto error = QStringLiteral("ENUM_MsgStartExchangeResultResult_ERROR");
        if (avatar().dead)
            error = QStringLiteral("ENUM_MsgStartExchangeResultResult_INVITERAVATARISDEAD");
        else if (unit && unit->unit.dead)
            error = QStringLiteral("ENUM_MsgStartExchangeResultResult_INVITEDAVATARISDEAD");
        reportExchangeError(unit ? unit->unit.name : QString{}, error);
        return;
    }
    exchange_ = Exchange{.serial = ++exchangeSerial_, .partner = partner};
    announceExchange([&] {
        fireEvent("EVENT_ITEMS_EXCHANGE_STARTED");
        fireEvent(kState);
    });
}

void WorldHost::answerExchange(ExchangeReply answer) {
    if (!exchange_ || !exchange_->invited || !exchange_->incoming || dispatchingExchange_)
        return;
    if (answer == ExchangeReply::Decline)
        cancelExchange();
    else if (!exchangeParticipant(exchange_->partner))
        finishExchange(State::Lost);
    else
        openExchangeTable();
}

void WorldHost::openExchangeTable() {
    exchange_->invited = false;
    exchange_->theirs = partnerOffer_;
    auto& offer = exchange_->mine;
    for (const auto& [slot, sysName] : settings().exchangeItems) {
        if (!atOrNull(offer.items, slot) || sysName.isEmpty())
            continue;
        for (const auto& [bagSlot, id] : items_.contentsOf(Inventory)) {
            const auto* item = items_.find(id);
            if (bagSlot >= 0 && bagSlot < items_.sizeOf(Inventory) && item && tradable(*item) &&
                item->sysName == sysName && !std::ranges::contains(offer.items, id)) {
                put(offer, slot, id, item->count);
                break;
            }
        }
    }
    announceExchange([&] { fireEvent(kState); });
}

void WorldHost::cancelExchange() {
    if (!exchange_)
        return;
    if (dispatchingExchange_)
        cancelExchangePending_ = true;
    else
        finishExchange(State::Canceled);
}

void WorldHost::finishExchange(ExchangeState state) {
    exchange_.reset();
    announceExchange([&] {
        fireEvent(kState);
        fireEvent("EVENT_ITEMS_EXCHANGE_FINISHED",
                  EventPayload{}.set("state", std::int64_t{std::to_underlying(state)}));
    });
}

void WorldHost::addExchangeItem(int slot, ItemId item) {
    if (!exchange_ || exchange_->invited || dispatchingExchange_)
        return;
    auto& offer = exchange_->mine;
    const auto* cell = atOrNull(offer.items, slot);
    const auto* entry = items_.find(item);
    if (!cell || !entry || !inBag(items_, item))
        return;
    if (*cell) {
        announceExchange([&] { fireEvent("EVENT_ITEMS_EXCHANGE_SLOT_IS_BUSY"); });
        return;
    }
    if (!tradable(*entry) || std::ranges::contains(offer.items, item)) {
        if (const auto* partner = roster_.find(exchange_->partner))
            reportExchangeError(partner->unit.name,
                                entry->bound
                                    ? QStringLiteral("ENUM_MsgExchangeErrorErrorType_ITEMISBOUND")
                                    : QStringLiteral("ENUM_MsgExchangeErrorErrorType_ITEMISUSED"));
        return;
    }
    put(offer, slot, item, entry->count);
    reviseExchange(kItems);
}

void WorldHost::removeExchangeItem(int slot) {
    if (!exchange_ || exchange_->invited)
        return;
    auto& offer = exchange_->mine;
    auto* entry = atOrNull(offer.items, slot);
    if (!entry || !*entry)
        return;
    const auto index = static_cast<std::size_t>(slot);
    if (dispatchingExchange_) {
        removeExchangePending_.at(index) = true;
        return;
    }
    entry->reset();
    offer.counts.at(index) = 0;
    reviseExchange(kItems);
}

void WorldHost::setExchangeMoney(std::int64_t amount) {
    if (!exchange_ || exchange_->invited || dispatchingExchange_ || amount < 0 ||
        amount > std::numeric_limits<int>::max() || amount == exchange_->mine.money)
        return;
    if (amount > settings().money) {
        if (const auto* partner = roster_.find(exchange_->partner))
            reportExchangeError(partner->unit.name,
                                QStringLiteral("ENUM_MsgExchangeErrorErrorType_MONEYNOTENOUGH"));
        return;
    }
    exchange_->mine.money = amount;
    reviseExchange(kMoney);
}

void WorldHost::reviseExchange(const char* event) {
    auto& trade = *exchange_;
    const auto previous = trade;
    trade.mine.primaryConfirmed = false;
    trade.theirs.primaryConfirmed = false;
    trade.mine.finalConfirmed = false;
    trade.theirs.finalConfirmed = false;
    const auto self = roster_.avatarId();
    announceExchange([&] {
        offerEvent(*this, event, self);
        const auto reset = [&](const Offer& offer, SlotId player) {
            if (offer.finalConfirmed)
                offerEvent(*this, kFinal, player);
            if (offer.primaryConfirmed)
                offerEvent(*this, kPrimary, player);
        };
        reset(previous.mine, self);
        reset(previous.theirs, previous.partner);
    });
}

bool WorldHost::exchangeTermsValid() const {
    const auto& trade = *exchange_;
    if (!exchangeParticipant(trade.partner) || trade.mine.money > settings().money ||
        !validOffer(items_, trade.mine) || !validOffer(items_, trade.theirs))
        return false;
    for (const auto id : trade.mine.items)
        if (id && !inBag(items_, *id))
            return false;
    for (const auto id : trade.theirs.items)
        if (id && items_.placementOf(*id))
            return false;
    return true;
}

void WorldHost::confirmExchange(ExchangeConfirmation phase) {
    if (!exchange_ || exchange_->invited || dispatchingExchange_)
        return;
    if (!exchangeTermsValid()) {
        finishExchange(State::Failed);
        return;
    }
    auto& trade = *exchange_;
    const bool primary = phase == ExchangeConfirmation::Primary;
    if (primary ? trade.mine.primaryConfirmed
                : (!trade.mine.primaryConfirmed || !trade.theirs.primaryConfirmed ||
                   trade.mine.finalConfirmed))
        return;
    if (primary)
        trade.mine.primaryConfirmed = true;
    else
        trade.mine.finalConfirmed = true;
    announceExchange([&] { offerEvent(*this, primary ? kPrimary : kFinal, roster_.avatarId()); });
}

void WorldHost::advanceExchange() {
    if (const auto first = std::exchange(initialExchangeInvite_, std::nullopt);
        first && !exchange_) {
        receiveExchange(*first);
        return;
    }
    if (!exchange_ || dispatchingExchange_)
        return;
    auto& trade = *exchange_;
    if (!exchangeParticipant(trade.partner)) {
        finishExchange(State::Lost);
    } else if (trade.invited) {
        if (trade.incoming)
            return;
        if (settings().exchangeAutoAccept)
            openExchangeTable();
        else
            cancelExchange();
    } else if (!exchangeTermsValid()) {
        finishExchange(State::Failed);
    } else if (trade.mine.primaryConfirmed && !trade.theirs.primaryConfirmed) {
        trade.theirs.primaryConfirmed = true;
        announceExchange([&] { offerEvent(*this, kPrimary, trade.partner); });
    } else if (trade.mine.finalConfirmed && !trade.theirs.finalConfirmed) {
        trade.theirs.finalConfirmed = true;
        announceExchange([&] { offerEvent(*this, kFinal, trade.partner); });
        // A final callback may withdraw an item or cancel the entire exchange.
        if (exchange_ && exchange_->mine.finalConfirmed && exchange_->theirs.finalConfirmed)
            settleExchange();
    }
}

void WorldHost::settleExchange() {
    if (!exchangeTermsValid()) {
        finishExchange(State::Failed);
        return;
    }
    const auto& mine = exchange_->mine;
    const auto& theirs = exchange_->theirs;
    // Plan against the bag after the outgoing stacks leave. No stack merges:
    // each incoming ObjectId must still identify the same item after settlement.
    std::map<QString, std::int64_t> incoming;
    std::vector<std::pair<int, ItemId>> placements;
    for (const auto id : mine.items) {
        if (id) {
            const auto& item = *items_.find(*id);
            incoming[item.resourceId] -= item.count;
        }
    }
    int next = 0;
    for (const auto id : theirs.items) {
        if (!id)
            continue;
        while (next < items_.sizeOf(Inventory)) {
            const auto held = items_.at(Inventory, next);
            if (!held || std::ranges::contains(mine.items, *held))
                break;
            ++next;
        }
        if (next >= items_.sizeOf(Inventory)) {
            finishExchange(State::NoBagSpace);
            return;
        }
        const auto& item = *items_.find(*id);
        incoming[item.resourceId] += item.count;
        placements.emplace_back(next++, *id);
    }
    for (const auto& [slot, id] : placements) {
        const auto& item = *items_.find(id);
        if (!withinOwnershipLimit(items_, item, incoming.at(item.resourceId))) {
            finishExchange(State::Failed);
            return;
        }
    }
    const auto delta = theirs.money - mine.money;
    if (!changeMoney(delta)) {
        finishExchange(State::Failed);
        return;
    }
    bool inventoryChanged = !placements.empty();
    for (const auto id : mine.items) {
        if (id) {
            items_.detach(*id);
            inventoryChanged = true;
        }
    }
    for (const auto& [slot, id] : placements)
        items_.place(Inventory, slot, id);
    partnerOffer_ = {};
    finishExchange(State::Completed);
    if (inventoryChanged)
        announceItems("EVENT_INVENTORY_CHANGED");
    if (delta != 0)
        announceMoney();
}

} // namespace aoui::emu
