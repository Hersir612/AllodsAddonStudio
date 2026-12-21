#include "emu/host_trade.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <utility>

#include <QDate>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"
#include "reflect/enum_count.h"

namespace aoui::emu {
namespace {

[[nodiscard]] const FixtureItem* itemArgument(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    return id.has_value() ? worldOf(L).items().find(*id) : nullptr;
}

// ---- what an item is worth --------------------------------------------------

// Buyback and second-hand rates do not set a resource's normal price.
[[nodiscard]] const FixtureVendorItem* stockPrice(WorldHost& world, const FixtureItem& item) {
    const auto* stock = world.npc().shelf(NpcWorld::Shelf::Stock);
    if (stock == nullptr)
        return nullptr;
    for (const auto& entry : *stock) {
        const auto* ware = world.items().find(entry.item);
        if (ware != nullptr && ware->resourceId == item.resourceId)
            return &entry;
    }
    return nullptr;
}

void pushAlternativePrices(lua_State* L, const FixtureItem& item, const FixtureVendorItem* ware) {
    if ((ware == nullptr || ware->alternativePrices.empty()) && item.alternativePrices.empty()) {
        lua_pushnil(L);
        return;
    }
    lua_newtable(L);
    int index = 0;
    const auto append = [&](const QString& name, int amount) {
        lua_newtable(L);
        pushResourceId(L, ResourceKind::Currency,
                       worldOf(L).resources().intern(ResourceKind::Currency, name,
                                                     ResourceInfo{.name = name, .sysName = name}));
        lua_setfield(L, -2, "currencyId");
        lua_pushinteger(L, amount);
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, ++index);
    };
    if (ware != nullptr && !ware->alternativePrices.empty()) {
        for (const auto& [currency, value] : ware->alternativePrices)
            append(currency, value);
    } else {
        for (const auto& price : item.alternativePrices)
            append(price.currency, price.value);
    }
}

int itemGetAlternativePriceInfo(lua_State* L) {
    const auto* item = itemArgument(L, 1);
    if (item == nullptr)
        return 0;
    pushAlternativePrices(L, *item, stockPrice(worldOf(L), *item));
    return 1;
}

int itemGetPriceInfo(lua_State* L) {
    const FixtureItem* const item = itemArgument(L, 1);
    if (item == nullptr)
        return 0;
    const auto* ware = stockPrice(worldOf(L), *item);
    // Existing fixtures carry one unit price when no vendor quote is available.
    const int basePrice = item->sellPrice;
    lua_newtable(L);
    const bool sellable = item->tradable && !item->bound && !item->cursed && item->sellPrice > 0;
    lua_pushinteger(L, sellable ? item->sellPrice : -1);
    lua_setfield(L, -2, "sellPrice");
    lua_pushinteger(L, item->kinds.canCreateAuction && !item->bound && item->tradable ? basePrice
                                                                                      : -1);
    lua_setfield(L, -2, "auctionPrice");
    lua_pushinteger(L, basePrice);
    lua_setfield(L, -2, "basePrice");
    lua_pushinteger(L, ware == nullptr ? basePrice : ware->price);
    lua_setfield(L, -2, "buyPrice");
    pushAlternativePrices(L, *item, ware);
    lua_setfield(L, -2, "altPrices");
    return 1;
}

int itemGetDestroyValue(lua_State* L) {
    // Fixtures contain no season of destruction. A sale price is unrelated.
    lua_pushnil(L);
    return 1;
}

// "int (enum DRESS_SLOT_...)". An item that is worn nowhere answers the
// boundary value, which is what DRESS_SLOT_UNDRESSABLE names.
int itemGetDressSlot(lua_State* L) {
    const FixtureItem* const item = itemArgument(L, 1);
    if (item == nullptr)
        return 0;
    lua_pushinteger(L, item->dressSlot.has_value()
                           ? static_cast<lua_Integer>(std::to_underlying(*item->dressSlot))
                           : static_cast<lua_Integer>(DressSlot::Undressable));
    return 1;
}

int itemGetGearScore(lua_State* L) {
    const FixtureItem* const item = itemArgument(L, 1);
    if (item == nullptr)
        return 0;
    lua_pushnumber(L, static_cast<lua_Number>(item->gearScore));
    return 1;
}

// "количество зарядов в предмете" -- charges, which is what a stack of one
// consumable carries. Not the same question as GetStackInfo, which counts the
// stack; the docs keep them apart and so does this.
int itemGetCountInfo(lua_State* L) {
    const FixtureItem* const item = itemArgument(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, item->count);
    lua_setfield(L, -2, "count");
    lua_pushinteger(L, item->stackLimit);
    lua_setfield(L, -2, "limit");
    return 1;
}

// "количество всех подобных предметов, имеющихся у игрока" -- across every
// container, because that is what the question means: an addon showing "you
// have 17 of these" counts the bank and the bag together.
enum class CountKind : std::uint8_t { Stacks, Charges };

template <CountKind Which>
int itemOverallCount(lua_State* L) {
    const FixtureItem* const sample = itemArgument(L, 1);
    if (sample == nullptr) {
        lua_pushinteger(L, 0);
        return 1;
    }
    const ItemWorld& items = worldOf(L).items();
    int total = 0;
    for (std::size_t which = 0; which < kItemContainerNames.size(); ++which)
        for (const auto& [slot, id] : items.contentsOf(static_cast<ItemContainer>(which)))
            if (const FixtureItem* const held = items.find(id);
                held != nullptr && held->resourceId == sample->resourceId)
                // Counts come from the fixture: their sum saturates, an
                // overflowing signed one is undefined (and lands negative).
                total = base::addSaturating(total, Which == CountKind::Stacks ? 1 : held->count);
    lua_pushinteger(L, total);
    return 1;
}

// ---- the exchange table -----------------------------------------------------

constexpr std::array kExchangeStateNames{
    "ItemsExchangeState_INVITATION", "ItemsExchangeState_INPROGRESS",
    "ItemsExchangeState_COMPLETED",  "ItemsExchangeState_CANCELED",
    "ItemsExchangeState_FAILED",     "ItemsExchangeState_NOBAGSPACE",
    "ItemsExchangeState_LOST"};
static_assert(reflect::namesCoverEnum<WorldHost::ExchangeState>(kExchangeStateNames));

int interactionHasExchange(lua_State* L) {
    lua_pushboolean(L, worldOf(L).exchange().has_value() ? 1 : 0);
    return 1;
}

int interactionIsExchangeInProgress(lua_State* L) {
    const auto& trade = worldOf(L).exchange();
    lua_pushboolean(L, trade && !trade->invited ? 1 : 0);
    return 1;
}

int interactionIsExchangeInInvitation(lua_State* L) {
    const auto& trade = worldOf(L).exchange();
    lua_pushboolean(L, trade && trade->invited ? 1 : 0);
    return 1;
}

int interactionIsAvatarExchangeInviter(lua_State* L) {
    const auto& trade = worldOf(L).exchange();
    lua_pushboolean(L, trade && !trade->incoming ? 1 : 0);
    return 1;
}

int interactionInviteToExchange(lua_State* L) {
    if (const auto name = asWString(L, 1))
        worldOf(L).inviteToExchange(*name);
    return 0;
}

int interactionCancelExchange(lua_State* L) {
    worldOf(L).cancelExchange();
    return 0;
}

enum class ExchangeSide : std::uint8_t { Inviter, Invited };

template <ExchangeSide Which>
int interactionExchangeSide(lua_State* L) {
    const auto& world = worldOf(L);
    const auto& trade = world.exchange();
    if (!trade || trade->invited) {
        lua_pushnil(L);
        return 1;
    }
    const bool mine = trade->incoming == (Which == ExchangeSide::Invited);
    const auto& offer = mine ? trade->mine : trade->theirs;
    lua_newtable(L);
    pushObjectId(L, mine ? world.roster().avatarId() : trade->partner);
    lua_setfield(L, -2, "playerId");
    lua_pushnumber(L, static_cast<lua_Number>(offer.money));
    lua_setfield(L, -2, "money");
    lua_pushboolean(L, offer.primaryConfirmed ? 1 : 0);
    lua_setfield(L, -2, "primaryConfirmed");
    lua_pushboolean(L, offer.finalConfirmed ? 1 : 0);
    lua_setfield(L, -2, "finalConfirmed");
    lua_newtable(L);
    for (const auto& [slot, id] : std::views::enumerate(offer.items)) {
        if (!id)
            continue;
        pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
        lua_rawseti(L, -2, static_cast<int>(slot));
    }
    lua_setfield(L, -2, "items");
    lua_pushboolean(L, mine ? 1 : 0);
    lua_setfield(L, -2, "isMine");
    return 1;
}

int interactionRemoveExchangeItem(lua_State* L) {
    if (lua_type(L, 1) == LUA_TNUMBER) {
        const int slot = indexArgument(L, 1);
        if (lua_tonumber(L, 1) == static_cast<lua_Number>(slot))
            worldOf(L).removeExchangeItem(slot);
    }
    return 0;
}

int interactionGetExchangeSlotCount(lua_State* L) {
    lua_pushinteger(L, WorldFixture::kExchangeSlots);
    return 1;
}

// ---- the crystal shop -------------------------------------------------------
// Real arithmetic over one rate, because that is the whole subsystem: an addon
// that converts gold to crystals shows the sum, and a constant would show the
// same sum for every amount.

constexpr double kCrystalBuyRate = 1250.0;  // gold per crystal
constexpr double kCrystalSellRate = 1100.0; // and back, worse, as a shop is

template <double Rate>
int exchangeRate(lua_State* L) {
    lua_pushnumber(L, Rate);
    return 1;
}

template <double Rate>
int exchangeCost(lua_State* L) {
    const int amount = indexArgument(L, 1);
    lua_pushnumber(L, amount < 0 ? 0.0 : amount * Rate);
    return 1;
}

int exchangeCanBuy(lua_State* L) {
    const int crystals = indexArgument(L, 1);
    const int money = indexArgument(L, 2);
    lua_pushboolean(L, worldOf(L).settings().currencyExchangeActive && crystals > 0 && money >= 0 &&
                               static_cast<double>(money) >= crystals * kCrystalBuyRate
                           ? 1
                           : 0);
    return 1;
}

int exchangeCanSell(lua_State* L) {
    const int crystals = indexArgument(L, 1);
    const int minimum = indexArgument(L, 2);
    lua_pushboolean(L, worldOf(L).settings().currencyExchangeActive && crystals > 0 &&
                               minimum >= 0 && minimum <= crystals * kCrystalSellRate
                           ? 1
                           : 0);
    return 1;
}

// ---- the calendar and the clock --------------------------------------------

// Real arithmetic: an addon that draws a month grid asks this for every month
// it shows, and a constant 30 would misdraw February every year.
int missionGetMonthDaysCount(lua_State* L) {
    const int month = indexArgument(L, 1);
    const int year = indexArgument(L, 2);
    if (month < 1 || month > 12 || year <= 0)
        return 0;
    lua_pushinteger(L, QDate(year, month, 1).daysInMonth());
    return 1;
}

// "количество миллисекунд, прошедших с начала игры" -- the run's own clock,
// which is what "since the game started" means here.
int missionGetPlayTimeMs(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(worldOf(L).nowMs()));
    return 1;
}

int missionGetWorldTimeMs(lua_State* L) {
    const WorldHost& world = worldOf(L);
    lua_pushnumber(L, static_cast<lua_Number>(world.settings().epochMs + world.nowMs()));
    return 1;
}

// ---- dividing what dropped ------------------------------------------------
//
// Two unrelated things share the name `loot`: the astral islands' loot
// VARIANT (which of several tables an island rolls on) and the group's
// rolls for one item. The first is a catalogue and a choice; the second is
// an offer with a clock on it.

// "table - таблица с полями: allLoot: ... (индексируемый от 0 массив)".
// A table with no nil in the card, so an island nobody has visited answers
// an empty list rather than nothing.
int lootGetCommonInfo(lua_State* L) {
    lua_newtable(L);
    lua_newtable(L);
    int at = 0;
    for (const QString& sysName : worldOf(L).items().lootGroups()) {
        pushResourceId(L, ResourceKind::LootGroup,
                       worldOf(L).resources().intern(
                           ResourceKind::LootGroup, sysName,
                           ResourceInfo{.name = sysName, .sysName = sysName}));
        lua_rawseti(L, -2, at++);
    }
    lua_setfield(L, -2, "allLoot");
    return 1;
}

// "информацию о текущем варианте". The table always comes back; the field
// is absent when no variant is chosen, which is the honest reading of a
// ship that has not picked one.
int lootGetLootGroupPartInfo(lua_State* L) {
    const QString& sysName = worldOf(L).items().lootGroup();
    lua_newtable(L);
    if (!sysName.isEmpty()) {
        pushResourceId(L, ResourceKind::LootGroup,
                       worldOf(L).resources().intern(
                           ResourceKind::LootGroup, sysName,
                           ResourceInfo{.name = sysName, .sysName = sysName}));
        lua_setfield(L, -2, "lootGroup");
    }
    return 1;
}

int lootSelectLootGroup(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::LootGroup);
    if (asked != nullptr && worldOf(L).items().selectLootGroup(asked->sysName))
        worldOf(L).fireEvent("EVENT_LOOTSELECTOR_CHANGED");
    return 0;
}

// "время в миллисекундах, через которое будет произведен автоматический
// Greed/Need ролл" -- one number the client holds, not a per-roll one.
int lootGetGreedNeedForLootTimeMs(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(worldOf(L).items().greedNeedTimeMs()));
    return 1;
}

[[nodiscard]] std::optional<std::size_t> rollArgument(lua_State* L, int at) {
    const std::optional<LootRollRef> ref = objectIdLootRollAt(L, at);
    if (!ref.has_value() || worldOf(L).items().rollAt(ref->roll) == nullptr)
        return std::nullopt;
    return ref->roll;
}

// "number (int)" with no nil: a roll that is over, or was never one, has no
// time left rather than an unknown amount of it.
int lootGetGreedNeedTimeRemainingMs(lua_State* L) {
    const std::optional<std::size_t> roll = rollArgument(L, 1);
    const ItemWorld::LootRoll* const entry =
        roll.has_value() ? worldOf(L).items().rollAt(*roll) : nullptr;
    lua_pushnumber(L, entry != nullptr && !entry->resolved
                          ? static_cast<lua_Number>(entry->remainingMs)
                          : 0.0);
    return 1;
}

int lootSelectGreedNeedForLoot(lua_State* L) {
    if (const auto roll = rollArgument(L, 1); roll && lua_type(L, 2) == LUA_TNUMBER) {
        const int choice = indexArgument(L, 2);
        if (lua_tonumber(L, 2) == choice)
            worldOf(L).selectGreedNeed(*roll, choice);
    }
    return 0;
}

int lootSwitchToGreedNeed(lua_State* L) {
    if (const auto roll = rollArgument(L, 1))
        worldOf(L).switchToGreedNeed(*roll);
    return 0;
}

int lootSelectWinnerForLoot(lua_State* L) {
    const auto roll = rollArgument(L, 1);
    const auto winner = lua_type(L, 2) == LUA_TNUMBER ? objectIdUnitAt(L, 2)
                                                     : uniqueIdSlotAt(L, 2);
    if (roll && winner)
        worldOf(L).selectLootWinner(*roll, *winner);
    return 0;
}

} // namespace

void installTradeLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();

    installLibrary(L, "itemLib",
                   {{"GetPriceInfo", itemGetPriceInfo},
                    {"GetAlternativePriceInfo", itemGetAlternativePriceInfo},
                    {"GetDestroyValue", itemGetDestroyValue},
                    {"GetDressSlot", itemGetDressSlot},
                    {"GetGearScore", itemGetGearScore},
                    {"GetCountInfo", itemGetCountInfo},
                    {"GetOverallStackCount", itemOverallCount<CountKind::Stacks>},
                    {"GetOverallCount", itemOverallCount<CountKind::Charges>}});

    for (const auto& [state, name] : std::views::enumerate(kExchangeStateNames))
        vm.declareGlobal(name, [state](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(state));
        });
    installLibrary(L, "interaction",
                   {{"HasExchange", interactionHasExchange},
                    {"IsExchangeInProgress", interactionIsExchangeInProgress},
                    {"IsExchangeInInvitation", interactionIsExchangeInInvitation},
                    {"IsAvatarExchangeInviter", interactionIsAvatarExchangeInviter},
                    {"InviteToExchange", interactionInviteToExchange},
                    {"CancelExchange", interactionCancelExchange},
                    {"GetExchangeInviter", interactionExchangeSide<ExchangeSide::Inviter>},
                    {"GetExchangeInvited", interactionExchangeSide<ExchangeSide::Invited>},
                    {"GetExchangeSlotCount", interactionGetExchangeSlotCount},
                    {"RemoveExchangeItem", interactionRemoveExchangeItem}});

    installLibrary(L, "currencyExchange",
                   {{"CalcBuyRate", exchangeRate<kCrystalBuyRate>},
                    {"CalcSellRate", exchangeRate<kCrystalSellRate>},
                    {"CalcBuyCost", exchangeCost<kCrystalBuyRate>},
                    {"CalcSellCost", exchangeCost<kCrystalSellRate>},
                    {"CanBuy", exchangeCanBuy},
                    {"CanSell", exchangeCanSell}});

    // The lottery half of mission.* lives in host_account.cpp: it is an account
    // service rather than a world one, and it shares its shape with the premium
    // track and the wheels of loot.
    installLibrary(L, "mission",
                   {{"GetMonthDaysCount", missionGetMonthDaysCount},
                    {"GetPlayTimeMs", missionGetPlayTimeMs},
                    {"GetWorldTimeMs", missionGetWorldTimeMs}});

    // Whoever reports a constant declares it: SelectGreedNeedForLoot is handed
    // one of these and EVENT_GREED_NEED_SELECTED sends it back.
    for (const auto& [at, choice] : std::views::enumerate(greedNeedChoiceNames()))
        vm.declareGlobal(choice.toUtf8().constData(), [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });

    installLibrary(L, "loot",
                   {{"GetCommonInfo", lootGetCommonInfo},
                    {"GetLootGroupPartInfo", lootGetLootGroupPartInfo},
                    {"GetGreedNeedForLootTimeMs", lootGetGreedNeedForLootTimeMs},
                    {"GetGreedNeedTimeRemainingMs", lootGetGreedNeedTimeRemainingMs},
                    {"SelectGreedNeedForLoot", lootSelectGreedNeedForLoot},
                    {"SelectLootGroup", lootSelectLootGroup},
                    {"SelectWinnerForLoot", lootSelectWinnerForLoot},
                    {"SwitchToGreedNeed", lootSwitchToGreedNeed}});
}

} // namespace aoui::emu
