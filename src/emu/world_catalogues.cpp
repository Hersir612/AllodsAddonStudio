#include "emu/world_catalogues.h"
#include <cstddef>
#include <cstdint>
#include <utility>

#include <QScopeGuard>

#include "base/contracts.h"
#include "base/narrow_number.h"
#include "emu/indexing.h"

namespace aoui::emu {

void CatalogueWorld::requestAuction(AuctionRequestKey key, AuctionResponse response) {
    const auto [pending, inserted] = pendingAuctions_.insert(key);
    if (!inserted)
        return;
    auto rollback = qScopeGuard([this, pending] { pendingAuctions_.erase(pending); });
    auctionRequests_.push_back(AuctionRequest{.key = key, .response = std::move(response)});
    rollback.dismiss();
}

void CatalogueWorld::finishAuctionRequests(WorldHost& world, std::size_t count) {
    // A handler may submit another request. Leave it queued for the next step.
    for (std::size_t i = 0; i < count; ++i) {
        AOUI_EXPECTS(!auctionRequests_.empty());
        auto request = std::move(auctionRequests_.front());
        auctionRequests_.pop_front();
        pendingAuctions_.erase(request.key);
        request.response(world);
    }
}

void CatalogueWorld::completeAuctionProperties(std::int64_t nowMs, int failures) {
    constexpr std::int64_t kRetryDelayMs = 10'000;
    if (auctionPropertiesAttempts_ < failures) {
        ++auctionPropertiesAttempts_;
        auctionPropertiesRetryAt_ = base::addSaturating(nowMs, kRetryDelayMs);
    } else {
        auctionPropertiesReady_ = true;
    }
}

std::size_t CatalogueWorld::auctionHouseIndex(const QString& name) {
    const auto at = auctionHouses_.indexOf(name);
    if (at >= 0)
        return static_cast<std::size_t>(at);
    auctionHouses_.append(name);
    return static_cast<std::size_t>(auctionHouses_.size() - 1);
}

bool CatalogueWorld::holds(const QString& sysName) const { return locate(sysName).item != nullptr; }

CatalogueWorld::WardrobePlace CatalogueWorld::locate(const QString& sysName) const {
    for (const FixtureCheckroomCategory& category : wardrobe_)
        for (const FixtureCheckroomCollection& collection : category.collections)
            for (const FixtureCheckroomItem& item : collection.items)
                if (item.sysName == sysName)
                    return {.category = &category, .collection = &collection, .item = &item};
    return {};
}

const FixtureCheckroomCollection* CatalogueWorld::collection(const QString& sysName) const {
    for (const FixtureCheckroomCategory& category : wardrobe_)
        for (const FixtureCheckroomCollection& one : category.collections)
            if (one.sysName == sysName)
                return &one;
    return nullptr;
}

const FixtureCheckroomSpell* CatalogueWorld::spell(const QString& sysName) const {
    for (const FixtureCheckroomCategory& category : wardrobe_)
        for (const FixtureCheckroomCollection& one : category.collections)
            for (const FixtureCheckroomSpell& each : one.spells)
                if (each.sysName == sysName)
                    return &each;
    return nullptr;
}

// Wearing one piece takes off whatever else occupies the same DRESS SLOT -- not
// the rest of its collection. The distinction is the card's own example, which
// equips a head and a shoulder in one call: those share a collection (they are
// one outfit) and must both end up worn. Exclusivity by collection would have
// made the second argument undress the first.
//
// A piece with no dress slot excludes nothing; it is decoration the character
// wears alongside everything else.
bool CatalogueWorld::equip(const QString& sysName) {
    const WardrobePlace place = locate(sysName);
    if (place.item == nullptr || place.item->equipped)
        return false;
    const QString slot = place.item->dressSlot;
    for (FixtureCheckroomCategory& category : wardrobe_)
        for (FixtureCheckroomCollection& collection : category.collections)
            for (FixtureCheckroomItem& item : collection.items) {
                if (item.sysName == sysName)
                    item.equipped = true;
                else if (!slot.isEmpty() && item.dressSlot == slot)
                    item.equipped = false;
            }
    return true;
}


bool CatalogueWorld::discardLot(std::size_t index) {
    if (index >= lots_.size() || discarded_.contains(index))
        return false;
    discarded_.insert(index);
    return true;
}

bool CatalogueWorld::bidOnLot(std::size_t index, std::int64_t price, const QString& bidder) {
    FixtureAuctionLot* const lot = discarded_.contains(index) ? nullptr : atOrNull(lots_, index);
    if (lot == nullptr)
        return false;
    // A bid has to beat what is standing, and the FIRST bid has to reach the
    // starting price -- "стартовая цена" is what the seller is asking, not a
    // suggestion.
    const std::int64_t floor = lot->currentBid > 0 ? lot->currentBid : lot->startPrice;
    if (price < floor)
        return false;
    lot->currentBid = price;
    lot->bidderName = bidder;
    lot->participationStatus = QStringLiteral("ENUM_AuctionDescriptorParticipationStatus_WINNER");
    return true;
}

std::size_t CatalogueWorld::addLot(FixtureAuctionLot lot) {
    lots_.push_back(std::move(lot));
    return lots_.size() - 1;
}

} // namespace aoui::emu
