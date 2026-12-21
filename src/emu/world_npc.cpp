#include "emu/world_npc.h"

#include <cstddef>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

#include "emu/indexing.h"
#include "emu/world_items.h"

namespace aoui::emu {

// Keep the original shelves and item identities through a round trip.
void NpcWorld::enterDeathRealm(const QString& master) {
    homeInteractors_.swap(interactors_);
    auto& speaker = interactors_.emplace_back();
    speaker.name = master;
    speaker.extended.append(QStringLiteral("INTERACTION_SOUL_MASTER"));
}

void NpcWorld::leaveDeathRealm() {
    interactors_.clear();
    homeInteractors_.swap(interactors_);
}

void NpcWorld::load(ItemWorld& items, const FixtureNpc& npc) {
    interactors_ = npc.interactors;
    locations_ = npc.locations;
    knownLocations_ = npc.knownLocations;
    sales_ = npc.sales;
    talking_ = interactorNamed(npc.talkingTo);
    ++conversation_;
    service_ = NpcService::Dialogue;
    // A conversation starts at the root line, and the run's own state about it
    // starts empty: nothing has been asked for yet.
    cue_ = 0;
    // Every ware on every shelf becomes an item of the world that nobody owns.
    // Done here rather than in the parser because minting an id is the item
    // world's business and the parser has no item world to ask.
    for (FixtureInteractor& seller : interactors_)
        for (std::vector<FixtureVendorItem>* const shelved :
             {&seller.stock, &seller.secondhand, &seller.buyback})
            for (FixtureVendorItem& ware : *shelved)
                ware.item = items.addLoose(ware.description);
    // The lines of dialogue want ids too: a line can ask for an ITEM, and the
    // client answers that with an ObjectId the addon feeds to GetItemInfo.
    for (FixtureInteractor& speaker : interactors_)
        for (FixtureCue& line : speaker.cues)
            for (FixtureCueData& element : line.data)
                if (auto* const wanted = std::get_if<CueItemWanted>(&element.wants))
                    wanted->item = items.addLoose(wanted->description);
}

std::optional<std::size_t> NpcWorld::interactorNamed(const QString& name) const {
    if (name.isEmpty())
        return std::nullopt;
    for (const auto& [at, interactor] : std::views::enumerate(interactors_))
        if (interactor.name == name)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> NpcWorld::locationNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, location] : std::views::enumerate(locations_))
        if (location.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

const FixtureInteractor* NpcWorld::interlocutor() const {
    return talking_.has_value() ? atOrNull(interactors_, *talking_) : nullptr;
}

const FixtureCue* NpcWorld::cue() const {
    const FixtureInteractor* const npc = interlocutor();
    // Only a conversation that was ASKED for has a line: "необходимо вызывать
    // после EVENT_INTERACTION_STARTED".
    if (npc == nullptr || !interactionsKnown_)
        return nullptr;
    return atOrNull(npc->cues, cue_);
}

bool NpcWorld::startInteract(const QString& name) {
    const std::optional<std::size_t> which = interactorNamed(name);
    if (!which.has_value())
        return false;
    talking_ = which;
    ++conversation_;
    service_ = NpcService::Dialogue;
    activeAuction_.clear();
    ++auctionSession_;
    cue_ = 0;
    // Every question is asked afresh of a new interlocutor.
    interactionsKnown_ = false;
    vendorKnown_ = false;
    return true;
}

bool NpcWorld::selectService(NpcService service, const QString& auction) {
    const auto* npc = interlocutor();
    if (!npc)
        return false;
    switch (service) {
    case NpcService::Dialogue:
        break;
    case NpcService::Vendor:
        if (!npc->isVendor)
            return false;
        vendorKnown_ = true;
        break;
    case NpcService::Deposit:
        if (!npc->isDepositeBoxAccessor)
            return false;
        break;
    case NpcService::Mail:
        if (!npc->isMailBox)
            return false;
        break;
    case NpcService::Auction:
        if (!npc->isAuction || auction.isEmpty() || !npc->auctions.contains(auction))
            return false;
        break;
    }
    const auto selected = service == NpcService::Auction ? auction : QString{};
    if (activeAuction_ != selected) {
        activeAuction_ = selected;
        ++auctionSession_;
    }
    service_ = service;
    return true;
}

bool NpcWorld::stopInteract() {
    if (!talking_.has_value())
        return false;
    talking_.reset();
    ++conversation_;
    service_ = NpcService::Dialogue;
    activeAuction_.clear();
    ++auctionSession_;
    cue_ = 0;
    interactionsKnown_ = false;
    vendorKnown_ = false;
    return true;
}

bool NpcWorld::requestInteractions() {
    if (!talking_.has_value() || interactionsKnown_)
        return false;
    interactionsKnown_ = true;
    return true;
}

bool NpcWorld::selectCue(int answer) {
    const FixtureInteractor* const npc = interlocutor();
    const FixtureCue* const line = cue();
    if (npc == nullptr || line == nullptr)
        return false;
    // GetInteractorNextCues skips broken graph edges and numbers the remaining
    // answers consecutively. A click and a Lua index refer to that same list.
    for (const auto next : line->answers) {
        if (next >= npc->cues.size())
            continue;
        if (answer == 0) {
            cue_ = next;
            return true;
        }
        if (answer < 0)
            return false;
        --answer;
    }
    return false;
}

bool NpcWorld::returnToStartCue() {
    if (!talking_.has_value() || !interactionsKnown_ || cue_ == 0)
        return false;
    cue_ = 0;
    return true;
}

const std::vector<FixtureVendorItem>* NpcWorld::shelf(Shelf which) const {
    const FixtureInteractor* const npc = interlocutor();
    if (npc == nullptr || !vendorKnown_)
        return nullptr;
    switch (which) {
        case Shelf::Stock:      return &npc->stock;
        case Shelf::Secondhand: return &npc->secondhand;
        case Shelf::Buyback:    return &npc->buyback;
    }
    return nullptr;
}

bool NpcWorld::buy(Shelf which, std::size_t entry, int quantity) {
    // A cached shelf remains readable after leaving the shop. Only
    // the currently selected vendor accepts a purchase.
    FixtureInteractor* const npc =
        talking_.has_value() ? atOrNull(interactors_, *talking_) : nullptr;
    if (npc == nullptr || service_ != NpcService::Vendor || quantity <= 0)
        return false;
    // The same switch as `shelf`, so an enumerator neither of them names is
    // refused by both rather than folded onto the last shelf.
    std::vector<FixtureVendorItem>* shelved = nullptr;
    switch (which) {
        case Shelf::Stock:      shelved = &npc->stock; break;
        case Shelf::Secondhand: shelved = &npc->secondhand; break;
        case Shelf::Buyback:    shelved = &npc->buyback; break;
    }
    if (shelved == nullptr)
        return false;
    FixtureVendorItem* const sold = atOrNull(*shelved, entry);
    if (sold == nullptr)
        return false;
    // "Если -1, то количество не ограничено" -- an endless shelf never runs out
    // and never counts down.
    if (sold->quantity == -1)
        return true;
    if (sold->quantity < quantity)
        return false;
    sold->quantity -= quantity;
    if (which == Shelf::Buyback && sold->quantity == 0)
        shelved->erase(shelved->begin() + static_cast<std::ptrdiff_t>(entry));
    return true;
}

void NpcWorld::offerBuyback(ItemId id, const FixtureItem& item) {
    if (!talking_ || service_ != NpcService::Vendor)
        return;
    auto& buyback = interactors_.at(*talking_).buyback;
    FixtureVendorItem ware;
    ware.description = item;
    ware.item = id;
    ware.quantity = item.count;
    ware.bound = item.bound;
    ware.price = item.sellPrice;
    buyback.insert(buyback.begin(), std::move(ware));
}

bool NpcWorld::rejectSale(std::size_t entry) {
    FixtureTargetSale* const sale = atOrNull(sales_, entry);
    if (sale == nullptr || sale->rejected)
        return false;
    sale->rejected = true;
    return true;
}

bool NpcWorld::teleportTo(std::size_t location) {
    const FixtureInteractor* const npc = interlocutor();
    const FixtureTeleportLocation* const point = atOrNull(locations_, location);
    if (npc == nullptr || !npc->isTeleportMaster || point == nullptr)
        return false;
    // "Идентификатор точки телепортации должен быть взят из списка точек
    // телепортации, ИМЕЮЩИХСЯ У МАСТЕРА" -- one this master does not offer is
    // not somewhere it can send anybody.
    if (!npc->teleportLocations.contains(point->sysName))
        return false;
    teleportedTo_ = point->sysName;
    return true;
}

bool NpcWorld::replyToTeleportOffer(bool accept) {
    if (offerAnswer_.has_value())
        return false;
    offerAnswer_ = accept;
    return true;
}

} // namespace aoui::emu
