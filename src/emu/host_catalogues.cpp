#include "emu/host_catalogues.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_catalogues.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"
#include "reflect/enum_count.h"

namespace aoui::emu {
namespace {

[[nodiscard]] CatalogueWorld& cataloguesOf(lua_State* L) { return worldOf(L).catalogues(); }

// ---- the auction house ------------------------------------------------------

void pushLotId(lua_State* L, std::size_t which) {
    pushObjectId(L, ObjectSubject{CatalogueEntryRef{.kind = CatalogueList::Lot, .entry = which}});
}

// The hall's own rules. The same for every character on a shard, so a fixture
// that could disagree would be describing another game -- the bargain
// social.GetFriendshipInfo already makes about the best-friend limits.
constexpr int kPawnFactorPercent = 10;
constexpr int kDiscardingFinePercent = 25;
constexpr int kTaxPercent = 5;
constexpr int kBidIncreaseTimeSec = 300;
using AuctionOperation = CatalogueWorld::AuctionOperation;

[[nodiscard]] SubjectRef auctionId(CatalogueList kind, std::size_t index) {
    return SubjectRef{.subject = CatalogueEntryRef{.kind = kind, .entry = index}};
}

[[nodiscard]] bool visibleLot(const WorldHost& world, const FixtureAuctionLot& lot) {
    return lot.auction.isEmpty() || lot.auction == world.npc().activeAuction();
}

[[nodiscard]] bool openLot(const WorldHost& world, const FixtureAuctionLot& lot,
                           std::size_t index) {
    return visibleLot(world, lot) && !world.catalogues().lotDiscarded(index) &&
           (!lot.expiresAtMs || *lot.expiresAtMs > world.nowMs());
}

void finishAuctionLot(WorldHost& world, const char* event, std::size_t index, QString result) {
    world.fireEvent(event, EventPayload()
                               .set("id", auctionId(CatalogueList::Lot, index))
                               .set("sysResult", Ascii{.text = std::move(result)}));
}

// "Возвращает список аукционов НА УКАЗАННОЙ СТРАНИЦЕ, найденных запросом
// auction.Search. Если запрос не был произведён, вернёт ПУСТУЮ таблицу."
//
// The catalogue of every lot in the world is not the answer, and it used to be:
// an addon that drew whatever GetAuctions returned showed a full hall before
// anybody had typed anything into the search box.
int auctionGetAuctions(lua_State* L) {
    const CatalogueWorld& hall = cataloguesOf(L);
    lua_newtable(L);
    if (hall.searchPage() <= 0)
        return 1;
    const std::vector<std::size_t>& matches = hall.searchMatches();
    const std::size_t first = static_cast<std::size_t>(hall.searchPage() - 1) * kSearchPageSize;
    int at = 0;
    for (const std::size_t which : matches | std::views::drop(static_cast<std::ptrdiff_t>(first)) |
                                       std::views::take(kSearchPageSize)) {
        pushLotId(L, which);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Количество аукционов, НАЙДЕННЫХ ЗАПРОСОМ" -- every match, not this page's
// worth, which is what makes it a different number from the list above.
int auctionGetAuctionsCount(lua_State* L) {
    const CatalogueWorld& hall = cataloguesOf(L);
    lua_pushinteger(L, hall.searchPage() <= 0
                           ? 0
                           : static_cast<lua_Integer>(hall.searchMatches().size()));
    return 1;
}

// The lot an ObjectId names, and its index -- half the hall needs both.
struct HeldLot {
    const FixtureAuctionLot* lot = nullptr;
    std::size_t index = 0;
};

[[nodiscard]] HeldLot lotAt(lua_State* L, int at) {
    const std::optional<CatalogueEntryRef> ref = objectIdCatalogueAt(L, at);
    if (!ref.has_value() || ref->kind != CatalogueList::Lot)
        return {};
    return {.lot = cataloguesOf(L).lot(ref->entry), .index = ref->entry};
}

int auctionOpen(lua_State* L) {
    const auto* resource = resourceIdAt(L, 1, ResourceKind::Auction);
    if (resource)
        openAuctionHouse(worldOf(L), resource->sysName);
    return 0;
}

} // namespace

void openAuctionHouse(WorldHost& world, const QString& name) {
    // Refusal leaves the previous service untouched.
    static_cast<void>(world.selectService(NpcService::Auction, name));
}

void requestAuctionProperties(WorldHost& world) {
    auto& hall = world.catalogues();
    if (!hall.auctionPropertiesReady()) {
        if (world.nowMs() >= hall.auctionPropertiesRetryAt()) {
            const auto house = hall.auctionHouseIndex(world.npc().activeAuction());
            hall.requestAuction(
                {AuctionOperation::Properties, 0},
                [house, session = world.npc().auctionSession(),
                 scoped = !world.npc().activeAuction().isEmpty()](WorldHost& host) {
                    if (scoped && session != host.npc().auctionSession())
                        return;
                    auto& market = host.catalogues();
                    market.completeAuctionProperties(host.nowMs(),
                                                     host.settings().auctionPropertiesFailures);
                    const auto result =
                        market.auctionPropertiesReady()
                            ? QStringLiteral("ENUM_AuctionGetParamsResultMsgStatus_SUCCESS")
                            : QStringLiteral("ENUM_AuctionGetParamsResultMsgStatus_ERROR");
                    host.fireEvent("EVENT_AUCTION_PROPERTIES",
                                   EventPayload()
                                       .set("id", auctionId(CatalogueList::AuctionHouse, house))
                                       .set("sysResult", Ascii{.text = result}));
                });
        }
    }
}

namespace {
int auctionGetProperties(lua_State* L) {
    WorldHost& world = worldOf(L);
    auto& hall = world.catalogues();
    if (!hall.auctionPropertiesReady()) {
        requestAuctionProperties(world);
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"pawnFactorPercent", kPawnFactorPercent},
             {"bidStepInPercent", kBidStepPercent},
             {"discardingFineInPercent", kDiscardingFinePercent},
             {"taxInPercent", kTaxPercent},
             {"searchPageSize", kSearchPageSize},
             {"bidIncreaseTimeSec", kBidIncreaseTimeSec}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int auctionGetAuctionState(lua_State* L) {
    const HeldLot held = lotAt(L, 1);
    const WorldHost& world = worldOf(L);
    if (held.lot == nullptr || !visibleLot(world, *held.lot))
        return 0;
    const auto& hall = world.catalogues();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"bidInProgress", hall.auctionPending({AuctionOperation::Bid, held.index})},
             {"discardInProgress", hall.auctionPending({AuctionOperation::Discard, held.index})},
             {"discarded", hall.lotDiscarded(held.index)}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

[[nodiscard]] std::optional<std::int64_t> auctionPriceAt(lua_State* L, int at) {
    if (lua_isnumber(L, at) == 0 || !base::representsExactInteger(lua_tonumber(L, at)))
        return std::nullopt;
    return int64Argument(L, at);
}

[[nodiscard]] QString applyAuctionBid(WorldHost& world, std::size_t index, std::int64_t price,
                                      BidKind kind) {
    auto& hall = world.catalogues();
    const auto* lot = hall.lot(index);
    if (lot == nullptr || !openLot(world, *lot, index))
        return QStringLiteral("ENUM_AuctionBidResultMsgResult_NOTFOUND");
    if (lot->sellerName == world.avatar().name)
        return QStringLiteral("ENUM_AuctionBidResultMsgResult_SAMEUSER");
    const auto standing = lot->currentBid;
    const auto step = base::mulSaturating<std::int64_t>(standing, kBidStepPercent) / 100;
    if (price <= 0 ||
        (kind == BidKind::Offer && standing > 0 &&
         price < base::addSaturating(standing, std::max<std::int64_t>(1, step))))
        return QStringLiteral("ENUM_AuctionBidResultMsgResult_ERROR");
    if (price > world.settings().money)
        return QStringLiteral("ENUM_AuctionBidResultMsgResult_NOMONEY");
    if (!hall.bidOnLot(index, price, world.avatar().name))
        return QStringLiteral("ENUM_AuctionBidResultMsgResult_ERROR");
    if (kind == BidKind::Buyout)
        static_cast<void>(hall.discardLot(index)); // the lot was open when the bid succeeded
    return QStringLiteral("ENUM_AuctionBidResultMsgResult_SUCCESS");
}

template <BidKind Kind>
int auctionBid(lua_State* L) {
    const HeldLot held = lotAt(L, 1);
    WorldHost& world = worldOf(L);
    if (held.lot == nullptr || !visibleLot(world, *held.lot))
        return 0;
    const std::int64_t price =
        Kind == BidKind::Buyout ? held.lot->buyoutPrice : auctionPriceAt(L, 2).value_or(0);
    bidAtAuction(world, held.index, price, Kind);
    return 0;
}

int auctionDiscard(lua_State* L) {
    const HeldLot held = lotAt(L, 1);
    WorldHost& world = worldOf(L);
    if (held.lot == nullptr || !visibleLot(world, *held.lot))
        return 0;
    discardAuction(world, held.index);
    return 0;
}

[[nodiscard]] std::optional<const FixtureItem&> auctionableItem(const WorldHost& world, ItemId id) {
    const auto& items = world.items();
    const auto* item = items.find(id);
    if (item == nullptr || !item->enabled || !item->kinds.canCreateAuction || item->bound ||
        !items.placementOf(id))
        return std::nullopt;
    return *item;
}

} // namespace

void bidAtAuction(WorldHost& world, std::size_t index, std::int64_t price, BidKind kind) {
    world.catalogues().requestAuction(
        {AuctionOperation::Bid, index},
        [index, price, kind, session = world.npc().auctionSession()](WorldHost& host) {
            if (session == host.npc().auctionSession())
                finishAuctionLot(host, "EVENT_AUCTION_BID_RESULT", index,
                                 applyAuctionBid(host, index, price, kind));
        });
}

void discardAuction(WorldHost& world, std::size_t index) {
    world.catalogues().requestAuction(
        {AuctionOperation::Discard, index},
        [index, session = world.npc().auctionSession()](WorldHost& host) {
            if (session != host.npc().auctionSession())
                return;
            auto& hall = host.catalogues();
            const auto* lot = hall.lot(index);
            const bool discarded = lot != nullptr && openLot(host, *lot, index) &&
                                   lot->sellerName == host.avatar().name && hall.discardLot(index);
            finishAuctionLot(host, "EVENT_AUCTION_DISCARD_RESULT", index,
                             discarded
                                 ? QStringLiteral("ENUM_AuctionDiscardResultMsgResult_SUCCESS")
                                 : QStringLiteral("ENUM_AuctionDiscardResultMsgResult_ERROR"));
        });
}

bool canAuction(const WorldHost& world, ItemId id) {
    return auctionableItem(world, id).has_value();
}

namespace {
int auctionCanCreateForItem(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    lua_pushboolean(L, id && canAuction(worldOf(L), *id) ? 1 : 0);
    return 1;
}

[[nodiscard]] std::optional<std::chrono::hours> auctionDuration(lua_State* L) {
    constexpr std::array durations{
        std::pair{"AUCTION_CREATETIME_HOURS12", std::chrono::hours{12}},
        std::pair{"AUCTION_CREATETIME_HOURS24", std::chrono::hours{24}},
        std::pair{"AUCTION_CREATETIME_HOURS36", std::chrono::hours{36}},
        std::pair{"AUCTION_CREATETIME_HOURS48", std::chrono::hours{48}},
    };
    const int wanted = indexArgument(L, 4);
    for (const auto& [name, hours] : durations) {
        lua_getglobal(L, name);
        const bool matches = wanted >= 0 && wanted == indexArgument(L, -1);
        lua_pop(L, 1);
        if (matches)
            return hours;
    }
    return std::nullopt;
}

int auctionCreateForItem(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    if (!id)
        return 0;
    const auto start = auctionPriceAt(L, 2);
    const auto buyout =
        lua_isnoneornil(L, 3) ? std::optional<std::int64_t>{-1} : auctionPriceAt(L, 3);
    const auto duration = auctionDuration(L);
    if (start && buyout && duration)
        createAuction(worldOf(L), *id, *start, *buyout, *duration);
    return 0;
}

} // namespace

void createAuction(WorldHost& world, ItemId id, std::int64_t start, std::int64_t buyout,
                   std::chrono::hours duration) {
    if (start < 1 || start > kMaxAuctionPrice ||
        (buyout != -1 && (buyout < 1 || buyout > kMaxAuctionPrice)))
        return;
    const auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
    world.catalogues().requestAuction(
        {AuctionOperation::Create, 0},
        [id, start, buyout, durationMs, session = world.npc().auctionSession(),
         auction = world.npc().activeAuction()](WorldHost& host) {
            if (session != host.npc().auctionSession())
                return;
            const auto item = auctionableItem(host, id);
            if (item) {
                static_cast<void>(host.catalogues().addLot(
                    FixtureAuctionLot{.itemSysName = item->sysName,
                                      .itemResourceId = item->resourceId,
                                      .itemName = item->name,
                                      .sellerName = host.avatar().name,
                                      .bidderName = {},
                                      .startPrice = start,
                                      .buyoutPrice = std::max<std::int64_t>(0, buyout),
                                      .participationStatus = QStringLiteral(
                                          "ENUM_AuctionDescriptorParticipationStatus_OWNER"),
                                      .auction = auction,
                                      .expiresAtMs = base::addSaturating(host.nowMs(), durationMs)}));
            }
            const auto result = item
                                    ? QStringLiteral("ENUM_AuctionCreateResultMsgResult_SUCCESS")
                                    : QStringLiteral("ENUM_AuctionCreateResultMsgResult_NOITEM");
            host.fireEvent("EVENT_AUCTION_CREATION_RESULT",
                           EventPayload().set("sysResult", Ascii{.text = result}));
        });
}

namespace {

template <AuctionOperation Operation>
int auctionInProgress(lua_State* L) {
    lua_pushboolean(L, cataloguesOf(L).auctionPending({Operation, 0}) ? 1 : 0);
    return 1;
}

// "приоритетный уровень предмета при продаже" -- what the hall sorts a listing
// by, which is the item's own level unless the fixture says otherwise.
int auctionGetItemForegroundLevel(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    const FixtureItem* const item = id.has_value() ? worldOf(L).items().find(*id) : nullptr;
    if (item == nullptr)
        return 0;
    lua_pushinteger(L, item->foregroundLevel > 0 ? item->foregroundLevel : item->level);
    return 1;
}

// "Является ли допустимой маска для поиска по имени."
//
// "nil означает, что имя не используется, пустое" -- so no mask at all is a
// valid filter. The one rule a mask can fail on that a run can check is length:
// the hall refuses to walk every lot in the world for one letter.
int auctionIsSearchNameValid(lua_State* L) {
    const std::optional<QString> name = asText(L, 1);
    constexpr qsizetype kMinSearchName = 2;
    const bool valid = !name.has_value() || name->trimmed().isEmpty() ||
                       name->trimmed().size() >= kMinSearchName;
    lua_pushboolean(L, valid ? 1 : 0);
    return 1;
}

// One field of the search filter, when the caller set it. Every one is "or
// nil", so a filter that mentions nothing matches everything.
[[nodiscard]] std::optional<QString> filterText(lua_State* L, const char* key) {
    lua_getfield(L, -1, key);
    const std::optional<QString> text = asText(L, -1);
    lua_pop(L, 1);
    return text.has_value() && !text->isEmpty() ? text : std::nullopt;
}

[[nodiscard]] std::optional<std::int64_t> filterNumber(lua_State* L, const char* key) {
    lua_getfield(L, -1, key);
    const bool there = lua_isnumber(L, -1) != 0;
    const std::int64_t value = int64FromStack(L, -1);
    lua_pop(L, 1);
    return there ? std::optional<std::int64_t>(value) : std::nullopt;
}

[[nodiscard]] bool filterFlag(lua_State* L, const char* key) {
    lua_getfield(L, -1, key);
    const bool set = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return set;
}

constexpr std::array kAuctionOrderNames{
    "AUCTION_ORDERFIELD_NAME", "AUCTION_ORDERFIELD_CLASS", "AUCTION_ORDERFIELD_SLOT",
    "AUCTION_ORDERFIELD_RARETY", "AUCTION_ORDERFIELD_LEVEL", "AUCTION_ORDERFIELD_TYPE",
    "AUCTION_ORDERFIELD_BID", "AUCTION_ORDERFIELD_BUYOUT", "AUCTION_ORDERFIELD_LEFTTIME",
    "AUCTION_ORDERFIELD_NONE",
};
static_assert(reflect::namesCoverEnum<AuctionOrder>(kAuctionOrderNames));

[[nodiscard]] QString filterCategory(lua_State* L, const char* field) {
    lua_getfield(L, -1, field);
    const auto* info = resourceIdAt(L, -1, ResourceKind::ItemCategory);
    const QString name = info != nullptr ? info->sysName : QString{};
    lua_pop(L, 1);
    return name;
}

[[nodiscard]] std::optional<ItemQuality> filterQuality(lua_State* L, const char* field) {
    const auto text = filterText(L, field);
    if (!text)
        return std::nullopt;
    const auto exact = memberFromName<ItemQuality>(kItemQualityNames, *text);
    if (exact)
        return exact;
    return memberFromName<ItemQuality>(kItemQualityNames, QStringLiteral("ITEM_QUALITY_") + text->toUpper());
}

[[nodiscard]] QString auctionRootCategory(const WorldHost& world, QString category) {
    const auto& categories = world.settings().itemCategories;
    // Bound the walk so a cyclic fixture cannot stall a search.
    for (std::size_t depth = 0; depth < categories.size(); ++depth) {
        const auto found = std::ranges::find(categories, category, &FixtureItemCategory::sysName);
        if (found == categories.end() || found->parent.isEmpty())
            break;
        category = found->parent;
    }
    return category;
}

[[nodiscard]] bool matchesAuctionItem(const WorldHost& world, const FixtureItem* item,
                                      const AuctionFilter& filter) {
    if (item == nullptr)
        return !filter.itemClass && !filter.dressSlot && !filter.rarityMin && !filter.rarityMax &&
               !filter.levelMin && !filter.levelMax && filter.rootCategory.isEmpty() &&
               filter.childCategory.isEmpty();
    return (!filter.itemClass || item->itemClassSysName == *filter.itemClass) &&
           (!filter.dressSlot || item->dressSlot.value_or(DressSlot::Undressable) == *filter.dressSlot) &&
           (!filter.rarityMin || item->quality >= *filter.rarityMin) &&
           (!filter.rarityMax || item->quality <= *filter.rarityMax) &&
           (!filter.levelMin || item->level >= *filter.levelMin) &&
           (!filter.levelMax || item->level <= *filter.levelMax) &&
           (filter.childCategory.isEmpty() || item->category == filter.childCategory) &&
           (filter.rootCategory.isEmpty() ||
            auctionRootCategory(world, item->category) == filter.rootCategory);
}

struct AuctionSortKey {
    std::int64_t number = 0;
    QString text{};

    [[nodiscard]] auto operator<=>(const AuctionSortKey&) const = default;
};

[[nodiscard]] AuctionSortKey auctionSortKey(AuctionOrder order, const FixtureAuctionLot& lot,
                                            const FixtureItem* item) {
    switch (order) {
    case AuctionOrder::Name: return {.text = lot.itemName};
    case AuctionOrder::Class: return {.text = item != nullptr ? item->itemClassSysName : QString{}};
    case AuctionOrder::Slot:
        return {.number = std::to_underlying(
                    item != nullptr ? item->dressSlot.value_or(DressSlot::Undressable)
                                    : DressSlot::Undressable)};
    case AuctionOrder::Quality:
        return {.number = std::to_underlying(item != nullptr ? item->quality : ItemQuality::System)};
    case AuctionOrder::Level: return {.number = item != nullptr ? item->level : 0};
    case AuctionOrder::Type: return {.text = lot.itemType};
    case AuctionOrder::Bid: return {.number = lot.currentBid};
    case AuctionOrder::Buyout: return {.number = lot.buyoutPrice};
    case AuctionOrder::Time: return {.number = lot.expiresAtMs.value_or(0)};
    case AuctionOrder::None: return {};
    }
    return {};
}

void finishAuctionSearch(WorldHost& world, const AuctionFilter& filter, AuctionOrder order,
                         bool ascending, int page) {
    struct Match {
        std::size_t index = 0;
        AuctionSortKey key{};
    };
    auto& hall = world.catalogues();
    const auto& me = world.avatar().name;
    std::vector<Match> matches;
    for (const auto& [at, lot] : std::views::enumerate(hall.lots())) {
        const auto index = static_cast<std::size_t>(at);
        if (!openLot(world, lot, index) ||
            (filter.name && !lot.itemName.contains(*filter.name, Qt::CaseInsensitive)) ||
            (filter.bidMin && lot.currentBid < *filter.bidMin) ||
            (filter.bidMax && lot.currentBid > *filter.bidMax) ||
            (filter.buyoutMin && lot.buyoutPrice < *filter.buyoutMin) ||
            (filter.buyoutMax && lot.buyoutPrice > *filter.buyoutMax) ||
            (filter.onlyMine && lot.sellerName != me) || (filter.onlyMyBids && lot.bidderName != me))
            continue;
        const auto& items = world.items();
        const auto* item = lot.itemResourceId.isEmpty() ? items.uniqueResourceBySysName(lot.itemSysName)
                                                        : items.findByResourceId(lot.itemResourceId);
        if (matchesAuctionItem(world, item, filter))
            matches.push_back(Match{.index = index, .key = auctionSortKey(order, lot, item)});
    }
    if (order != AuctionOrder::None)
        std::ranges::stable_sort(matches, [ascending](const Match& a, const Match& b) {
            return ascending ? a.key < b.key : b.key < a.key;
        });
    hall.setSearch(matches | std::views::transform(&Match::index) |
                       std::ranges::to<std::vector<std::size_t>>(), page);
    const auto pages = (matches.size() + kSearchPageSize - 1) / kSearchPageSize;
    world.fireEvent("EVENT_AUCTION_SEARCH_RESULT",
                    EventPayload()
                        .set("sysResult", Ascii{.text = QStringLiteral(
                                              "ENUM_AuctionSearchResultMsgResult_SUCCESS")})
                        .set("totalPagesCount", static_cast<std::int64_t>(pages)));
}

int auctionSearch(lua_State* L) {
    if (!lua_istable(L, 1))
        return 0;
    const int wantedOrder = indexArgument(L, 2);
    auto order = AuctionOrder::None;
    for (const auto& [at, name] : std::views::enumerate(kAuctionOrderNames)) {
        lua_getglobal(L, name);
        const bool matches = wantedOrder >= 0 && wantedOrder == indexArgument(L, -1);
        lua_pop(L, 1);
        if (matches) {
            order = static_cast<AuctionOrder>(at);
            break;
        }
    }
    const bool ascending = lua_toboolean(L, 3) != 0;
    const int page = std::max(1, indexArgument(L, 4));
    lua_pushvalue(L, 1);
    const auto slot = filterNumber(L, "dressSlot");
    const AuctionFilter filter{
        .name = filterText(L, "name"),
        .itemClass = filterText(L, "itemClass"),
        .dressSlot = slot ? enumAt(static_cast<double>(*slot), DressSlot::Undressable) : std::nullopt,
        .rarityMin = filterQuality(L, "rarityMin"),
        .rarityMax = filterQuality(L, "rarityMax"),
        .levelMin = filterNumber(L, "levelMin"),
        .levelMax = filterNumber(L, "levelMax"),
        .bidMin = filterNumber(L, "bidMin"),
        .bidMax = filterNumber(L, "bidMax"),
        .buyoutMin = filterNumber(L, "buyoutMin"),
        .buyoutMax = filterNumber(L, "buyoutMax"),
        .onlyMine = filterFlag(L, "onlyMyAuctions"),
        .onlyMyBids = filterFlag(L, "onlyAuctionsWithMyBids"),
        .rootCategory = filterCategory(L, "rootCategory"),
        .childCategory = filterCategory(L, "childCategory"),
    };
    lua_pop(L, 1);
    searchAuctions(worldOf(L), filter, order,
                   ascending ? AuctionDirection::Ascending : AuctionDirection::Descending, page);
    return 0;
}

} // namespace

void searchAuctions(WorldHost& world, const AuctionFilter& filter, AuctionOrder order,
                    AuctionDirection direction, int page) {
    world.catalogues().requestAuction(
        {AuctionOperation::Search, 0},
        [filter, order, direction, page, session = world.npc().auctionSession()](WorldHost& host) {
            if (session == host.npc().auctionSession())
                finishAuctionSearch(host, filter, order, direction == AuctionDirection::Ascending,
                                    page);
        });
}

namespace {
int auctionGetAuctionsPage(lua_State* L) {
    lua_pushinteger(L, cataloguesOf(L).searchPage());
    return 1;
}

int auctionGetAuctionsPageCount(lua_State* L) {
    const CatalogueWorld& hall = cataloguesOf(L);
    const std::size_t found = hall.searchPage() <= 0 ? 0 : hall.searchMatches().size();
    lua_pushinteger(L,
                    static_cast<lua_Integer>((found + kSearchPageSize - 1) / kSearchPageSize));
    return 1;
}

int auctionGetAuctionInfo(lua_State* L) {
    const std::optional<CatalogueEntryRef> ref = objectIdCatalogueAt(L, 1);
    if (!ref.has_value() || ref->kind != CatalogueList::Lot)
        return 0;
    const FixtureAuctionLot* const lot = cataloguesOf(L).lot(ref->entry);
    const auto& world = worldOf(L);
    if (lot == nullptr || !visibleLot(world, *lot))
        return 0;
    lua_newtable(L);
    pushLotId(L, ref->entry);
    lua_setfield(L, -2, "id");
    pushNamedItemResourceId(
        L, {.sysName = lot->itemSysName, .resourceId = lot->itemResourceId, .name = lot->itemName});
    lua_setfield(L, -2, "itemId");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"sellerName", &lot->sellerName}, {"bidderName", &lot->bidderName}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"currentBid", lot->currentBid},
             {"startPrice", lot->startPrice},
             {"buyoutPrice", lot->buyoutPrice}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, lot->participationStatus);
    lua_setfield(L, -2, "participationStatus");
    using std::chrono::hours;
    using std::chrono::milliseconds;
    using std::chrono::seconds;
    constexpr auto day = hours{24};
    const auto now = std::max<std::int64_t>(0, world.nowMs());
    const auto end = lot->expiresAtMs.value_or(now);
    const auto remaining =
        std::chrono::duration_cast<seconds>(milliseconds{std::max(now, end) - now});
    const std::chrono::hh_mm_ss clock{remaining % day};
    lua_pushinteger(L, remaining.count());
    lua_setfield(L, -2, "timeLeftSeconds");
    lua_newtable(L);
    for (const auto& [field, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"d", remaining / day}, {"h", clock.hours().count()},
             {"m", clock.minutes().count()}, {"s", clock.seconds().count()}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, field);
    }
    lua_setfield(L, -2, "timeLeft");
    return 1;
}

// ---- the wardrobe -----------------------------------------------------------
// Three levels: categories hold collections hold pieces. Each level is a
// resource, because the docs type them CheckRoomCategoryId and
// CheckRoomCollectionId -- ids two characters would share, not objects.

void pushWardrobeId(lua_State* L, ResourceKind kind, const QString& sysName, const QString& name,
                    const QString& icon = QString()) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(kind, sysName,
                                                 ResourceInfo{.name = name,
                                                              .sysName = sysName,
                                                              .imageSysName = icon.toStdString()}));
}

int checkroomGetCategories(lua_State* L) {
    const std::vector<FixtureCheckroomCategory>& tree = cataloguesOf(L).wardrobe();
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(tree)) {
        pushWardrobeId(L, ResourceKind::CheckroomCategory, category.sysName, category.name);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный с 1"
    }
    return 1;
}

[[nodiscard]] const FixtureCheckroomCategory* categoryAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::CheckroomCategory);
    if (info == nullptr)
        return nullptr;
    for (const FixtureCheckroomCategory& category : cataloguesOf(L).wardrobe())
        if (category.sysName == info->sysName)
            return &category;
    return nullptr;
}

int checkroomGetCollections(lua_State* L) {
    const FixtureCheckroomCategory* const category = categoryAt(L, 1);
    lua_newtable(L);
    if (category == nullptr)
        return 1;
    for (const auto& [at, one] : std::views::enumerate(category->collections)) {
        pushWardrobeId(L, ResourceKind::CheckroomCollection, one.sysName, one.name);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// The collection a wardrobe id names, or null. Shared by everything that takes
// a CheckRoomCollectionId, so handing one of them a CATEGORY id fails the same
// way everywhere: an empty answer rather than a level of the tree slipping.
[[nodiscard]] const FixtureCheckroomCollection* collectionAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::CheckroomCollection);
    return info == nullptr ? nullptr : cataloguesOf(L).collection(info->sysName);
}

[[nodiscard]] QString wardrobeName(lua_State* L, int at) {
    if (const auto id = objectIdItemAt(L, at)) {
        if (const auto* item = worldOf(L).items().find(*id); item != nullptr)
            return item->sysName;
    }
    // Older emulator releases passed the resource rather than its instance.
    const auto* info = resourceIdAt(L, at, ResourceKind::Item);
    return info ? info->sysName : QString();
}

[[nodiscard]] std::optional<ItemId> wardrobeItem(lua_State* L, const QString& name) {
    const auto& items = worldOf(L).items();
    for (const auto& [slot, id] : items.contentsOf(ItemContainer::Checkroom))
        if (const auto* item = items.find(id); item != nullptr && item->sysName == name)
            return id;
    return std::nullopt;
}

void pushWardrobePiece(lua_State* L, const QString& name) {
    if (const auto id = wardrobeItem(L, name))
        pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
    else
        lua_pushnil(L);
}

int checkroomGetItems(lua_State* L) {
    const FixtureCheckroomCollection* const collection = collectionAt(L, 1);
    lua_newtable(L);
    if (collection == nullptr)
        return 1;
    for (const auto& [at, piece] : std::views::enumerate(collection->items)) {
        pushWardrobePiece(L, piece.sysName);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "table of SpellId" -- the auras and summons kept in the same tree the cloaks
// are. HelpAura walks exactly this path to find which aura the character has on.
int checkroomGetSpells(lua_State* L) {
    const FixtureCheckroomCollection* const collection = collectionAt(L, 1);
    lua_newtable(L);
    if (collection == nullptr)
        return 1;
    for (const auto& [at, spell] : std::views::enumerate(collection->spells)) {
        pushWardrobeId(L, ResourceKind::Spell, spell.sysName, spell.name);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int checkroomIsHideSpellWhileNotLearned(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Spell);
    const FixtureCheckroomSpell* const spell =
        info == nullptr ? nullptr : cataloguesOf(L).spell(info->sysName);
    lua_pushboolean(L, spell != nullptr && spell->hideWhileNotLearned ? 1 : 0);
    return 1;
}

// Everything a wardrobe panel needs to draw one row, so it does not have to ask
// itemLib about every piece. Each row exposes both the instance and its resource.
int checkroomGetSortedItemsInfo(lua_State* L) {
    const FixtureCheckroomCollection* const collection = collectionAt(L, 1);
    lua_newtable(L);
    if (collection == nullptr)
        return 1;
    for (const auto& [at, piece] : std::views::enumerate(collection->items)) {
        lua_newtable(L);
        pushWardrobeId(L, ResourceKind::Item, piece.sysName, piece.name, piece.icon);
        pushWardrobePiece(L, piece.sysName);
        lua_setfield(L, -3, "id");
        lua_setfield(L, -2, "resourceId");
        pushWString(L, piece.name);
        lua_setfield(L, -2, "name");
        pushTextureId(L, nullptr, piece.icon.toStdString());
        lua_setfield(L, -2, "icon");
        // The ITEM_QUALITY_* and DRESS_SLOT_* families are declared by the item
        // installer, so reading the global is what keeps the reporter and the
        // addon that compares against the same name in agreement. Minting a
        // number here instead is the mistake unit.GetSex made with SEX_*.
        lua_getglobal(L, piece.quality.toUtf8().constData());
        lua_setfield(L, -2, "quality");
        // "dressSlot: ... если предмет надевается" -- absent for one that is not
        // worn, which is the documented answer rather than a zero standing in.
        if (!piece.dressSlot.isEmpty()) {
            lua_getglobal(L, piece.dressSlot.toUtf8().constData());
            lua_setfield(L, -2, "dressSlot");
        }
        lua_pushboolean(L, piece.hideNotLearned ? 1 : 0);
        lua_setfield(L, -2, "hideNotLearned");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "если предмет действительно гардеробный, то таблица" -- both levels or none.
int checkroomGetItemCategories(lua_State* L) {
    const auto place = cataloguesOf(L).locate(wardrobeName(L, 1));
    if (place.item == nullptr)
        return 0;
    lua_newtable(L);
    pushWardrobeId(L, ResourceKind::CheckroomCategory, place.category->sysName,
                   place.category->name);
    lua_setfield(L, -2, "categoryId");
    pushWardrobeId(L, ResourceKind::CheckroomCollection, place.collection->sysName,
                   place.collection->name);
    lua_setfield(L, -2, "collectionId");
    return 1;
}

// The bridge the other way round from IsItemInCheckroom: given a BAG item, the
// wardrobe id that stands for the same thing. Same shared sysName, so the two
// agree by construction rather than by a second table kept in step by hand.
int checkroomFindCheckroomItem(lua_State* L) {
    pushWardrobePiece(L, wardrobeName(L, 1));
    return 1;
}

int checkroomIsCheckroomItem(lua_State* L) {
    lua_pushboolean(L, cataloguesOf(L).holds(wardrobeName(L, 1)) ? 1 : 0);
    return 1;
}

// "таблица ..., индексация по itemIds" -- the ANSWER is keyed by the id that was
// asked about, not by position. An addon reads it back as answer[itemId], which
// a positional list would silently break.
int checkroomAskOfEach(lua_State* L, bool (*predicate)(lua_State*, const QString&)) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_newtable(L);
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        const auto name = wardrobeName(L, lua_gettop(L));
        if (!name.isEmpty()) {
            lua_pushvalue(L, -1);
            lua_pushboolean(L, predicate(L, name) ? 1 : 0);
            lua_rawset(L, -5);
        }
        lua_pop(L, 1);
    }
    return 1;
}

int checkroomIsItemsInCheckroom(lua_State* L) {
    return checkroomAskOfEach(
        L, [](lua_State* state, const QString& sysName) { return cataloguesOf(state).holds(sysName); });
}

int checkroomIsItemsEquipped(lua_State* L) {
    return checkroomAskOfEach(L, [](lua_State* state, const QString& sysName) {
        const CatalogueWorld::WardrobePlace place = cataloguesOf(state).locate(sysName);
        return place.item != nullptr && place.item->equipped;
    });
}

// "true, если предмет есть в гардеробе" -- asked of a BAG item, so the bridge
// between the two is the resource name they share.
int checkroomIsItemInCheckroom(lua_State* L) {
    return checkroomIsCheckroomItem(L);
}

int checkroomIsItemEquipped(lua_State* L) {
    const auto place = cataloguesOf(L).locate(wardrobeName(L, 1));
    lua_pushboolean(L, place.item != nullptr && place.item->equipped ? 1 : 0);
    return 1;
}

// The wardrobe window. Its CONTENTS are readable whether or not it is open,
// exactly as a bag's are without standing anywhere -- but whether it is open is
// state Open/Close own, so that the pair are writers that do something rather
// than no-ops wearing a writer's name.
int checkroomIsOpened(lua_State* L) {
    lua_pushboolean(L, cataloguesOf(L).window() == CatalogueWorld::Window::Open ? 1 : 0);
    return 1;
}

template <CatalogueWorld::Window To>
int checkroomSetWindow(lua_State* L) {
    if (cataloguesOf(L).window() != To) {
        cataloguesOf(L).setWindow(To);
        worldOf(L).fireEvent("EVENT_CHECKROOM_CHANGED");
    }
    return 0;
}

// A slot replacement changes both the old and the new item. Publish after
// committing the whole outfit so the handler can query the final state.
void equipOutfit(lua_State* L, const QStringList& names) {
    const auto& categories = cataloguesOf(L).wardrobe();
    std::vector<std::pair<const FixtureCheckroomItem*, bool>> before;
    for (const auto& category : categories)
        for (const auto& collection : category.collections)
            for (const auto& piece : collection.items)
                before.emplace_back(&piece, piece.equipped);
    // Unknown pieces do not prevent equipping the rest of the outfit.
    for (const auto& name : names)
        static_cast<void>(cataloguesOf(L).equip(name));
    std::vector<ItemId> changes;
    for (const auto& [piece, worn] : before)
        if (worn != piece->equipped)
            if (const auto id = wardrobeItem(L, piece->sysName))
                changes.push_back(*id);
    for (const auto id : changes)
        worldOf(L).fireEvent(
            "EVENT_CHECKROOM_ITEM_CHANGED",
            EventPayload{}.set("itemId", SubjectRef{.subject = ItemRef{.item = id}}));
    if (!changes.empty())
        worldOf(L).fireEvent("EVENT_CHECKROOM_CHANGED");
}

int checkroomEquipItem(lua_State* L) {
    equipOutfit(L, {wardrobeName(L, 1)});
    return 0;
}

int checkroomEquipItems(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    QStringList names;
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        names.append(wardrobeName(L, lua_gettop(L)));
        lua_pop(L, 1);
    }
    equipOutfit(L, names);
    return 0;
}

// ---- the medal case ---------------------------------------------------------

void pushMedalId(lua_State* L, std::size_t which) {
    pushObjectId(L,
                 ObjectSubject{CatalogueEntryRef{.kind = CatalogueList::Medal, .entry = which}});
}

// "table of ObjectId OR NIL - список ... либо nil если список пустой".
int medalsGetMedals(lua_State* L) {
    const std::vector<FixtureMedal>& medals = cataloguesOf(L).medals();
    if (medals.empty())
        return 0;
    lua_newtable(L);
    for (std::size_t at = 0; at < medals.size(); ++at) {
        pushMedalId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексация с 0"
    }
    return 1;
}

int medalsGetMedalInfo(lua_State* L) {
    const std::optional<CatalogueEntryRef> ref = objectIdCatalogueAt(L, 1);
    if (!ref.has_value() || ref->kind != CatalogueList::Medal)
        return 0;
    const FixtureMedal* const medal = cataloguesOf(L).medal(ref->entry);
    if (medal == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    lua_newtable(L);
    pushMedalId(L, ref->entry);
    lua_setfield(L, -2, "id");
    pushResourceId(L, ResourceKind::Medal,
                   world.resources().intern(ResourceKind::Medal, medal->sysName,
                                            ResourceInfo{.name = medal->name,
                                                         .sysName = medal->sysName,
                                                         .description = medal->description}));
    lua_setfield(L, -2, "medalId");
    pushWString(L, medal->name);
    lua_setfield(L, -2, "name");
    pushWString(L, medal->description);
    lua_setfield(L, -2, "description");
    lua_pushnumber(L, static_cast<lua_Number>(medal->finishDate));
    lua_setfield(L, -2, "finishDate");
    lua_pushinteger(L, medal->categoryIndex);
    lua_setfield(L, -2, "categoryIndex");
    lua_pushboolean(L, medal->canLink ? 1 : 0);
    lua_setfield(L, -2, "canLink");
    pushTextureId(L, nullptr, medal->sysName.toStdString());
    lua_setfield(L, -2, "image");
    QStringList subCategories;
    for (const auto& entry : cataloguesOf(L).medals()) {
        if (entry.category == medal->category && !subCategories.contains(entry.subCategory))
            subCategories.push_back(entry.subCategory);
    }
    lua_pushinteger(L, static_cast<int>(subCategories.indexOf(medal->subCategory)));
    lua_setfield(L, -2, "subCategoryIndex");

    // A snapshot records the attained rank, not progress towards the next one.
    // Report the guaranteed threshold for an earned rank and zero before it.
    int progress = 0;
    for (const auto& rank : medal->ranks) {
        if (rank.sysName != medal->rankSysName)
            continue;
        const auto& info = world.resources().intern(ResourceKind::MedalRank, rank.sysName,
                                                    ResourceInfo{.name = rank.name,
                                                                 .sysName = rank.sysName,
                                                                 .description = rank.description});
        pushResourceId(L, ResourceKind::MedalRank, info);
        lua_setfield(L, -2, "medalRankId");
        if (medal->finishDate > 0)
            progress = rank.completeProgress;
        break;
    }
    lua_newtable(L);
    lua_pushinteger(L, progress);
    lua_setfield(L, -2, "value");
    lua_setfield(L, -2, "progress");
    return 1;
}

// ---- the tutorial index -----------------------------------------------------

int tutorialGetCategories(lua_State* L) {
    QStringList seen;
    for (const FixtureTutorial& tutorial : cataloguesOf(L).tutorials())
        if (!tutorial.categorySysName.isEmpty() && !seen.contains(tutorial.categorySysName))
            seen.append(tutorial.categorySysName);
    if (seen.isEmpty())
        return 0; // "table ... or nil"
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(seen)) {
        pushWardrobeId(L, ResourceKind::TutorialCategory, category, category);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int tutorialGetCategoryContent(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::TutorialCategory);
    lua_newtable(L);
    if (info == nullptr)
        return 1;
    int at = 0;
    for (const FixtureTutorial& tutorial : cataloguesOf(L).tutorials())
        if (tutorial.categorySysName == info->sysName) {
            pushWardrobeId(L, ResourceKind::Tutorial, tutorial.sysName, tutorial.name);
            lua_rawseti(L, -2, ++at);
        }
    return 1;
}

[[nodiscard]] const FixtureTutorial* tutorialAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::Tutorial);
    if (info == nullptr)
        return nullptr;
    for (const FixtureTutorial& tutorial : cataloguesOf(L).tutorials())
        if (tutorial.sysName == info->sysName)
            return &tutorial;
    return nullptr;
}

// SEVEN separate returns, not a table: the card lists them one per line with no
// containing record, and a caller writes `local sys, view, run = ...`.
int tutorialGetTutorialInfo(lua_State* L) {
    const FixtureTutorial* const tutorial = tutorialAt(L, 1);
    if (tutorial == nullptr)
        return 0;
    pushLuaText(L, tutorial->sysName);
    lua_pushinteger(L, 0); // viewType: this world shows tutorials in no way at all
    lua_pushinteger(L, 0); // runType: and starts them by no trigger
    lua_pushboolean(L, tutorial->forced ? 1 : 0);
    lua_pushboolean(L, tutorial->unlearnable ? 1 : 0);
    lua_pushinteger(L, tutorial->minLevel);
    lua_pushinteger(L, tutorial->maxLevel);
    return 7;
}

int tutorialGetTutorialName(lua_State* L) {
    const FixtureTutorial* const tutorial = tutorialAt(L, 1);
    if (tutorial == nullptr)
        return 0;
    pushWString(L, tutorial->name);
    return 1;
}

int tutorialGetBySysName(lua_State* L) {
    const QString wanted = checkLuaText(L, 1);
    for (const FixtureTutorial& tutorial : cataloguesOf(L).tutorials())
        if (tutorial.sysName == wanted) {
            pushWardrobeId(L, ResourceKind::Tutorial, tutorial.sysName, tutorial.name);
            return 1;
        }
    return 0;
}

// ---- the bulletin board -----------------------------------------------------

int boardGetSectionInfos(lua_State* L) {
    const std::vector<FixtureBulletinSection>& sections = cataloguesOf(L).sections();
    lua_newtable(L);
    for (const auto& [at, section] : std::views::enumerate(sections)) {
        lua_newtable(L);
        pushWardrobeId(L, ResourceKind::PostType, section.sysName, section.name);
        lua_setfield(L, -2, "postTypeId");
        pushLuaText(L, section.sysName);
        lua_setfield(L, -2, "sysName");
        pushWString(L, section.name);
        lua_setfield(L, -2, "name");
        pushWString(L, section.description);
        lua_setfield(L, -2, "description");
        lua_pushinteger(L, section.lengthLimit);
        lua_setfield(L, -2, "lengthLimit");
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексирована [0..]"
    }
    return 1;
}

// The board numbers its posts itself, so a post id is a plain integer here --
// which is what the card types it.
int boardGetPost(lua_State* L) {
    const int wanted = indexArgument(L, 1);
    const std::vector<FixtureBulletinPost>& posts = cataloguesOf(L).posts();
    const FixtureBulletinPost* const found = atOrNull(posts, wanted);
    if (found == nullptr)
        return 0;
    const FixtureBulletinPost& post = *found;
    lua_newtable(L);
    lua_pushinteger(L, wanted);
    lua_setfield(L, -2, "postId");
    pushWString(L, post.name);
    lua_setfield(L, -2, "name");
    // "guild: ... (если есть)" -- absent for somebody in none.
    if (!post.guildName.isEmpty()) {
        pushWString(L, post.guildName);
        lua_setfield(L, -2, "guild");
    }
    pushWString(L, post.text);
    lua_setfield(L, -2, "text");
    lua_pushboolean(L, post.premium ? 1 : 0);
    lua_setfield(L, -2, "isPremium");
    lua_pushboolean(L, post.online ? 1 : 0);
    lua_setfield(L, -2, "isOnline");
    lua_pushinteger(L, post.level);
    lua_setfield(L, -2, "level");
    pushWString(L, post.zoneName);
    lua_setfield(L, -2, "zoneName");
    return 1;
}

// ---- the achievement window's own tree --------------------------------------
//
// Two levels, both by name, both built out of what the medals say they belong
// to: a category derived from its members cannot disagree with them.

// "table or nil - список категорий; индексация с 0; каждая ячейка ... name,
// subCategories". The card documents only `name` on a subcategory -- but its
// own example reads `subCategories[0].medals[0]`, so the medals are there too
// and the example is the contract the card's prose left out.
int medalsGetCategories(lua_State* L) {
    const std::vector<FixtureMedal>& medals = cataloguesOf(L).medals();
    // Ordered by first appearance, so a fixture's order is what an addon draws.
    QStringList categories;
    for (const FixtureMedal& medal : medals)
        if (!medal.category.isEmpty() && !categories.contains(medal.category))
            categories.append(medal.category);
    if (categories.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, category] : std::views::enumerate(categories)) {
        QStringList subs;
        for (const FixtureMedal& medal : medals)
            if (medal.category == category && !medal.subCategory.isEmpty() &&
                !subs.contains(medal.subCategory))
                subs.append(medal.subCategory);
        lua_newtable(L);
        pushWString(L, category);
        lua_setfield(L, -2, "name");
        lua_newtable(L);
        for (const auto& [sub, subCategory] : std::views::enumerate(subs)) {
            lua_newtable(L);
            pushWString(L, subCategory);
            lua_setfield(L, -2, "name");
            lua_newtable(L);
            int filed = 0;
            for (const auto& [which, medal] : std::views::enumerate(medals))
                if (medal.category == category && medal.subCategory == subCategory) {
                    pushMedalId(L, static_cast<std::size_t>(which));
                    lua_rawseti(L, -2, filed++);
                }
            lua_setfield(L, -2, "medals");
            lua_rawseti(L, -2, static_cast<int>(sub)); // "индексация с 0"
        }
        lua_setfield(L, -2, "subCategories");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "ranks: table or nil - список рангов, индексация с 1".
int medalsGetMedalRanks(lua_State* L) {
    const std::optional<CatalogueEntryRef> ref = objectIdCatalogueAt(L, 1);
    if (!ref.has_value() || ref->kind != CatalogueList::Medal)
        return 0;
    const FixtureMedal* const medal = cataloguesOf(L).medal(ref->entry);
    if (medal == nullptr || medal->ranks.empty())
        return 0;
    lua_newtable(L);
    int at = 1;
    for (const FixtureMedalRank& rank : medal->ranks) {
        lua_newtable(L);
        lua_pushinteger(L, rank.completeProgress);
        lua_setfield(L, -2, "completeProgress");
        pushWString(L, rank.name);
        lua_setfield(L, -2, "name");
        pushWString(L, rank.description);
        lua_setfield(L, -2, "description");
        lua_pushinteger(L, rank.score);
        lua_setfield(L, -2, "score");
        // "image: TextureId - картинка ранга": a NULL picture rather than an
        // absent field, because the card makes it unconditional and an addon
        // branches on the texture rather than on the key (texture_ids.h allows
        // exactly this).
        pushTextureId(L, nullptr, rank.sysName.toStdString());
        lua_setfield(L, -2, "image");
        lua_newtable(L);
        pushWString(L, rank.rewardDescription);
        lua_setfield(L, -2, "description");
        lua_setfield(L, -2, "reward");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Результатом вызова функции является эвент": the request IS the answer, and
// the run delivers it at once because there is no server to wait for.
int medalsInspectAvatarMedals(lua_State* L) {
    const std::optional<SlotId> id = objectIdUnitAt(L, 1);
    if (!id.has_value() || worldOf(L).roster().find(*id) == nullptr)
        return 0;
    // Another player's medals are not something a fixture describes -- it holds
    // ONE character's case -- so the answer is an empty list, which is what the
    // client sends for somebody who has earned none.
    worldOf(L).fireInspectedMedals(*id);
    return 0;
}

// "Поиск осуществляет на основе строки, в которой через пробел перечислены
// ключевые слова. Слова длина которых менее трех символов не учитываются".
int medalsSearchMedals(lua_State* L) {
    const QString request = asText(L, 1).value_or(QString());
    // "при значения nil и менее 1 будут найдены все достижения"
    const int limit = lua_isnoneornil(L, 2) ? 0 : indexArgument(L, 2);
    QStringList words;
    for (const QString& word : request.split(QLatin1Char(' '), Qt::SkipEmptyParts))
        if (word.size() >= 3)
            words << word;
    std::vector<const ResourceInfo*> found;
    for (const FixtureMedal& medal : cataloguesOf(L).medals())
        for (const FixtureMedalRank& rank : medal.ranks) {
            if (limit > 0 && std::cmp_greater_equal(found.size(), limit))
                break;
            // Every word has to be somewhere in the medal or the rank: a search
            // for two words is narrower than a search for one, not wider.
            const auto matches = [&](const QString& word) {
                return medal.name.contains(word, Qt::CaseInsensitive) ||
                       rank.name.contains(word, Qt::CaseInsensitive) ||
                       rank.description.contains(word, Qt::CaseInsensitive);
            };
            if (!std::ranges::all_of(words, matches))
                continue;
            found.push_back(&worldOf(L).resources().intern(
                ResourceKind::MedalRank, rank.sysName,
                ResourceInfo{.name = rank.name.isEmpty() ? rank.sysName : rank.name,
                             .sysName = rank.sysName,
                             .description = rank.description}));
        }
    worldOf(L).fireFoundMedalRanks(found);
    return 0;
}

// ---- the tutorial book's categories and content ----------------------------

[[nodiscard]] const FixtureTutorialCategory* tutorialCategoryAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::TutorialCategory);
    if (info == nullptr)
        return nullptr;
    for (const FixtureTutorialCategory& category : cataloguesOf(L).tutorialCategories())
        if (category.sysName == info->sysName)
            return &category;
    return nullptr;
}

// Three values and not a table: the card lists them as bare returns, exactly as
// GetTutorialInfo's seven are.
int tutorialGetCategoryInfo(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::TutorialCategory);
    if (info == nullptr)
        return 0;
    const FixtureTutorialCategory* const category = tutorialCategoryAt(L, 1);
    // A category the fixture only implied (a tutorial names it and nothing
    // describes it) still has a name and is not hidden: it is in the book.
    pushWString(L, category != nullptr && !category->name.isEmpty() ? category->name
                                                                    : info->sysName);
    pushLuaText(L, info->sysName);
    lua_pushboolean(L, category != nullptr && category->hidden ? 1 : 0);
    return 3;
}

// Seven values, every one of them "or nil". A tutorial the fixture wrote no
// prose for answers a name and six nils, which is what the client answers for
// one whose resource carries nothing.
int tutorialGetTutorialContent(lua_State* L) {
    const FixtureTutorial* const tutorial = tutorialAt(L, 1);
    if (tutorial == nullptr)
        return 0;
    pushWString(L, tutorial->name);
    for (const QString* const text : {&tutorial->text, &tutorial->shortText, &tutorial->link}) {
        if (text->isEmpty()) {
            lua_pushnil(L);
            continue;
        }
        // "text: ValuedText" -- the client's substitutable text, not a WString.
        pushPlainValuedText(L, *text);
    }
    // The illustration: absent rather than a picture nothing can draw.
    lua_pushnil(L);
    // "bind: table or nil - ЕСЛИ БИНД ЗАДАН В РЕСУРСЕ".
    if (tutorial->bindName.isEmpty()) {
        lua_pushnil(L);
    } else {
        lua_newtable(L);
        pushLuaText(L, tutorial->bindSection);
        lua_setfield(L, -2, "section");
        pushLuaText(L, tutorial->bindName);
        lua_setfield(L, -2, "name");
    }
    if (tutorial->popUps.empty()) {
        lua_pushnil(L);
        return 7;
    }
    lua_newtable(L);
    int at = 1; // "индексирован с 1"
    for (const FixtureTutorialPopUp& popUp : tutorial->popUps) {
        lua_newtable(L);
        pushPlainValuedText(L, popUp.text);
        lua_setfield(L, -2, "text");
        pushLuaText(L, popUp.target);
        lua_setfield(L, -2, "target");
        lua_rawseti(L, -2, at++);
    }
    return 7;
}

int tutorialSearchTutorial(lua_State* L) {
    const QString request = asText(L, 1).value_or(QString());
    std::vector<const ResourceInfo*> tutorials;
    std::vector<const ResourceInfo*> categories;
    QStringList seenCategories;
    WorldHost& world = worldOf(L);
    for (const FixtureTutorial& tutorial : cataloguesOf(L).tutorials()) {
        if (!request.isEmpty() && !tutorial.name.contains(request, Qt::CaseInsensitive) &&
            !tutorial.text.contains(request, Qt::CaseInsensitive))
            continue;
        tutorials.push_back(&world.resources().intern(
            ResourceKind::Tutorial, tutorial.sysName,
            ResourceInfo{.name = tutorial.name, .sysName = tutorial.sysName}));
        if (tutorial.categorySysName.isEmpty() ||
            seenCategories.contains(tutorial.categorySysName))
            continue;
        seenCategories << tutorial.categorySysName;
        categories.push_back(&world.resources().intern(
            ResourceKind::TutorialCategory, tutorial.categorySysName,
            ResourceInfo{.name = tutorial.categorySysName,
                         .sysName = tutorial.categorySysName}));
    }
    world.fireFoundTutorials(request, std::move(tutorials), std::move(categories));
    return 0;
}

// ---- what the board will let a character do ---------------------------------

[[nodiscard]] const FixtureBulletinSection* sectionAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::PostType);
    if (info == nullptr)
        return nullptr;
    for (const FixtureBulletinSection& section : cataloguesOf(L).sections())
        if (section.sysName == info->sysName)
            return &section;
    return nullptr;
}

// "если нельзя, то причина уточняется в последующих полях". A table always, and
// the four fields always: the card's own example uses the record as a boolean,
// which only works because it is never nil.
int boardCanAddText(lua_State* L) {
    const FixtureBulletinSection* const section = sectionAt(L, 1);
    const CatalogueWorld& catalogues = cataloguesOf(L);
    const WorldRoster::UnitSlot* const self =
        worldOf(L).roster().find(worldOf(L).roster().avatarId());
    int mine = 0;
    if (section != nullptr && self != nullptr)
        for (const FixtureBulletinPost& post : catalogues.posts())
            if (post.sectionSysName == section->sysName && post.name == self->unit.name)
                ++mine;
    const int limit = catalogues.boardRules().postLimit;
    const bool reached = section != nullptr && limit > 0 && mine >= limit;
    const bool canAdd = section != nullptr && !reached &&
                        !catalogues.boardRules().operationInProgress;
    lua_newtable(L);
    lua_pushboolean(L, canAdd ? 1 : 0);
    lua_setfield(L, -2, "isCanAdd");
    lua_pushboolean(L, reached ? 1 : 0);
    lua_setfield(L, -2, "isMsgLimitReached");
    // A busy operation and a local post limit have no ActionFailCause.
    // The client uses NoFail for refusal outside the documented causes.
    lua_pushliteral(L, "ENUM_ActionFailCause_NoFail");
    lua_setfield(L, -2, "sysCause");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "isInNotPredicate");
    return 1;
}

// "table or nil": a board that charges nothing has no price to report.
int boardGetPostPriceInfo(lua_State* L) {
    const CatalogueWorld::BoardRules& rules = cataloguesOf(L).boardRules();
    if (rules.postCurrency.isEmpty())
        return 0;
    lua_newtable(L);
    pushResourceId(L, ResourceKind::Currency,
                   worldOf(L).resources().intern(
                       ResourceKind::Currency, rules.postCurrency,
                       ResourceInfo{.name = rules.postCurrency, .sysName = rules.postCurrency}));
    lua_setfield(L, -2, "currencyId");
    lua_pushinteger(L, rules.postPrice);
    lua_setfield(L, -2, "currencyValue");
    return 1;
}

int boardIsOperationInProgress(lua_State* L) {
    lua_pushboolean(L, cataloguesOf(L).boardRules().operationInProgress ? 1 : 0);
    return 1;
}

// "Если информации еще нет на клиенте, то отправляется запрос на сервер и
// возвращается nil. При получении информации приходит событие об изменении
// доски объявлений." Both halves are here: the first read of a section asks and
// answers nothing, and the event that arrives is what makes the second read
// worth making.
int boardReadSection(lua_State* L) {
    const FixtureBulletinSection* const section = sectionAt(L, 1);
    if (section == nullptr)
        return 0;
    if (cataloguesOf(L).requestSection(section->sysName)) {
        worldOf(L).fireEvent("EVENT_BULLETIN_BOARD_CHANGED");
        return 0;
    }
    const std::vector<FixtureBulletinPost>& posts = cataloguesOf(L).posts();
    lua_newtable(L);
    int at = 0; // "таблица индексирована [0..]"
    for (const auto& [which, post] : std::views::enumerate(posts))
        if (post.sectionSysName == section->sysName) {
            // "number (int) - идентификатор объявления" -- the same plain
            // integer boardGetPost is handed.
            lua_pushinteger(L, static_cast<lua_Integer>(which));
            lua_rawseti(L, -2, at++);
        }
    return 1;
}

int boardGetText(lua_State* L) {
    const int wanted = indexArgument(L, 1);
    const std::vector<FixtureBulletinPost>& posts = cataloguesOf(L).posts();
    const FixtureBulletinPost* const post = atOrNull(posts, wanted);
    if (post == nullptr)
        return 0;
    pushWString(L, post->text);
    return 1;
}

} // namespace

void installCatalogueLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    installLibrary(L, "auction",
                   {{"GetAuctions", auctionGetAuctions},
                    {"GetAuctionsCount", auctionGetAuctionsCount},
                    {"GetAuctionInfo", auctionGetAuctionInfo},
                    {"GetAuctionState", auctionGetAuctionState},
                    {"Open", auctionOpen},
                    {"GetProperties", auctionGetProperties},
                    {"GetAuctionsPage", auctionGetAuctionsPage},
                    {"GetAuctionsPageCount", auctionGetAuctionsPageCount},
                    {"GetItemForegroundLevel", auctionGetItemForegroundLevel},
                    {"IsSearchNameValid", auctionIsSearchNameValid},
                    {"IsCreationInProgress", auctionInProgress<AuctionOperation::Create>},
                    {"IsSearchInProgress", auctionInProgress<AuctionOperation::Search>},
                    {"Search", auctionSearch},
                    {"Bid", auctionBid<BidKind::Offer>},
                    {"Buyout", auctionBid<BidKind::Buyout>},
                    {"Discard", auctionDiscard},
                    {"CanCreateForItem", auctionCanCreateForItem},
                    {"CreateForItem", auctionCreateForItem}});

    installLibrary(L, "checkroomLib",
                   {{"GetCategories", checkroomGetCategories},
                    {"GetCollections", checkroomGetCollections},
                    {"GetItems", checkroomGetItems},
                    {"GetSpells", checkroomGetSpells},
                    {"GetSortedItemsInfo", checkroomGetSortedItemsInfo},
                    {"GetItemCategories", checkroomGetItemCategories},
                    {"FindCheckroomItem", checkroomFindCheckroomItem},
                    {"IsCheckroomItem", checkroomIsCheckroomItem},
                    {"IsHideSpellWhileNotLearned", checkroomIsHideSpellWhileNotLearned},
                    {"IsItemInCheckroom", checkroomIsItemInCheckroom},
                    {"IsItemsInCheckroom", checkroomIsItemsInCheckroom},
                    {"IsItemEquipped", checkroomIsItemEquipped},
                    {"IsItemsEquipped", checkroomIsItemsEquipped},
                    {"EquipItem", checkroomEquipItem},
                    {"EquipItems", checkroomEquipItems},
                    {"Open", checkroomSetWindow<CatalogueWorld::Window::Open>},
                    {"Close", checkroomSetWindow<CatalogueWorld::Window::Closed>},
                    {"IsOpened", checkroomIsOpened}});

    installLibrary(L, "medalsLib",
                   {{"GetMedals", medalsGetMedals},
                    {"GetMedalInfo", medalsGetMedalInfo},
                    {"GetCategories", medalsGetCategories},
                    {"GetMedalRanks", medalsGetMedalRanks},
                    {"InspectAvatarMedals", medalsInspectAvatarMedals},
                    {"SearchMedals", medalsSearchMedals}});

    installLibrary(L, "tutorialLib",
                   {{"GetCategories", tutorialGetCategories},
                    {"GetCategoryContent", tutorialGetCategoryContent},
                    {"GetCategoryInfo", tutorialGetCategoryInfo},
                    {"GetTutorialInfo", tutorialGetTutorialInfo},
                    {"GetTutorialContent", tutorialGetTutorialContent},
                    {"GetTutorialName", tutorialGetTutorialName},
                    {"SearchTutorial", tutorialSearchTutorial},
                    {"GetTutorialBySysName", tutorialGetBySysName}});

    installLibrary(L, "bulletinBoard",
                   {{"GetSectionInfos", boardGetSectionInfos},
                    {"GetPost", boardGetPost},
                    {"GetText", boardGetText},
                    {"CanAddText", boardCanAddText},
                    {"GetPostPriceInfo", boardGetPostPriceInfo},
                    {"IsOperationInProgress", boardIsOperationInProgress},
                    {"ReadSection", boardReadSection}});
}

} // namespace aoui::emu
