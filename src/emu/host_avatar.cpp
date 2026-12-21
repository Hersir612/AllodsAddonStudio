#include "emu/host_avatar.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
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
#include "emu/valued_text.h"
#include "emu/world_astral.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_progress.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// ---- the purse --------------------------------------------------------------
// Alternative currencies: crystals, marks, tokens. Each is a resource, so two
// characters holding the same currency hold the same CurrencyId -- which is what
// lets an addon key a table by it.

const ResourceInfo& currencyResource(lua_State* L, const FixtureCurrency& currency) {
    return worldOf(L).resources().intern(ResourceKind::Currency, currency.sysName,
                                         ResourceInfo{.name = currency.name,
                                                      .sysName = currency.sysName,
                                                      .description = currency.description});
}

int avatarGetCurrencies(lua_State* L) {
    const std::vector<FixtureCurrency>& purse = worldOf(L).settings().currencies;
    lua_newtable(L);
    for (const auto& [at, currency] : std::views::enumerate(purse)) {
        pushResourceId(L, ResourceKind::Currency, currencyResource(L, currency));
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная с 1"
    }
    return 1;
}

int avatarGetCurrencyValue(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Currency);
    if (info == nullptr)
        return 0;
    for (const FixtureCurrency& currency : worldOf(L).settings().currencies) {
        if (currency.sysName != info->sysName)
            continue;
        lua_newtable(L);
        // The two talent currencies spend the budget of the viewed build.
        const auto& tree = worldOf(L).talents();
        const int value = currency.sysName == u"TalentPoint" ? tree.freeTalentPoints()
                          : currency.sysName == u"Ruby"      ? tree.freeRubyPoints()
                                                             : currency.value;
        lua_pushinteger(L, value);
        lua_setfield(L, -2, "value");
        // "maxValue: number or nil" -- a currency with no ceiling has none.
        if (currency.maxValue > 0) {
            lua_pushinteger(L, currency.maxValue);
            lua_setfield(L, -2, "maxValue");
        }
        return 1;
    }
    return 0;
}

int avatarGetCurrencyDescription(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Currency);
    if (info == nullptr)
        return 0;
    pushPlainValuedText(L, info->description);
    return 1;
}

// ---- standing with the factions ---------------------------------------------

int avatarGetReputationInfo(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Faction);
    if (info == nullptr)
        return 0;
    for (const FixtureReputation& standing : worldOf(L).settings().reputations) {
        if (standing.factionId != info->sysName)
            continue;
        lua_newtable(L);
        pushResourceId(L, ResourceKind::Faction, *info);
        lua_setfield(L, -2, "factionId");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"rep", standing.rep},
                 {"level", standing.level},
                 {"nextLevel", standing.nextLevel}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        return 1;
    }
    // "nil в случае, если репутация с данной фракцией не открыта" -- a faction
    // the character has never met is a real state, not an error.
    return 0;
}

int avatarGetReputationValue(lua_State* L) {
    if (lua_type(L, 1) != LUA_TNUMBER)
        return 0;
    for (const auto& [level, threshold] : worldOf(L).settings().reputationThresholds) {
        lua_getglobal(L, level.toUtf8().constData());
        const bool matches = lua_rawequal(L, 1, -1) != 0;
        lua_pop(L, 1);
        if (matches) {
            lua_pushinteger(L, threshold);
            return 1;
        }
    }
    return 0;
}

// ---- experience and the tally -----------------------------------------------

// "уровень, для которого нужно вернуть опыт" -- how much total experience that
// level costs. The fixture states this level's and the next one's, so anything
// between them is interpolated and anything past is extrapolated from the step.
int avatarGetExpToLevel(lua_State* L) {
    const int level = indexArgument(L, 1);
    const WorldFixture& settings = worldOf(L).settings();
    if (level <= 0)
        return 0;
    const std::int64_t step = settings.nextLevelExp - settings.currentLevelExp;
    const int here = worldOf(L).avatar().level;
    lua_pushnumber(L, static_cast<lua_Number>(settings.currentLevelExp + (level - here) * step));
    return 1;
}

int avatarGetKills(lua_State* L) {
    lua_pushinteger(L, worldOf(L).settings().pvpKills);
    return 1;
}

int avatarSwitchPvPFlag(lua_State* L) {
    auto& world = worldOf(L);
    const bool requested = lua_toboolean(L, 1) != 0;
    if (world.avatar().pvpFlag != requested) {
        world.switchPvPFlag();
        const auto me = world.roster().avatarId();
        world.fireEvent("EVENT_UNIT_PVP_FLAG_CHANGED",
                        EventPayload{}.about(me).set("unitId", ObjectRef{.unit = me}));
    }
    return 0;
}

// ---- death ------------------------------------------------------------------

int avatarIsInRespawn(lua_State* L) {
    lua_pushboolean(L, worldOf(L).death().waiting() ? 1 : 0);
    return 1;
}

int avatarIsReadyForFinallyRespawn(lua_State* L) {
    lua_pushboolean(L, worldOf(L).death().ready() ? 1 : 0);
    return 1;
}

int avatarRespawn(lua_State* L) {
    worldOf(L).respawn();
    return 0;
}

int avatarFinallyRespawn(lua_State* L) {
    worldOf(L).finallyRespawn();
    return 0;
}

// ---- the inventory's pockets ------------------------------------------------
// The bag is one flat array of slots that the client divides into pockets. An
// addon that draws bag pages needs the division, and it comes from the size the
// container already reports.

int avatarInventoryGetPocketsCount(lua_State* L) {
    const int size = worldOf(L).items().sizeOf(ItemContainer::Inventory);
    lua_pushinteger(L, std::max(0, inventoryPocketCount(size) - 1));
    return 1;
}

int avatarInventoryGetPocketInfo(lua_State* L) {
    const int pocket = indexArgument(L, 1);
    const int size = worldOf(L).items().sizeOf(ItemContainer::Inventory);
    const int pockets = inventoryPocketCount(size) - 1;
    if (pocket < 0 || pocket >= pockets)
        return 0;
    const int first = (pocket + 1) * kInventoryPocketSize;
    const int count = std::min(kInventoryPocketSize, size - first);
    lua_newtable(L);
    lua_pushinteger(L, first);
    lua_setfield(L, -2, "firstIndex");
    // The last pocket is short whenever the bag does not divide evenly.
    lua_pushinteger(L, count);
    lua_setfield(L, -2, "size");
    const auto category = worldOf(L).settings().pocketItemClasses.value(pocket);
    pushWString(L, category.isEmpty() ? QStringLiteral("Карман %1").arg(pocket + 1) : category);
    lua_setfield(L, -2, "name");
    pushWString(L, QStringLiteral("Слоты с %1 по %2").arg(first).arg(first + count - 1));
    lua_setfield(L, -2, "description");
    return 1;
}

int avatarInventoryGetPocketIndexBySlot(lua_State* L) {
    const int slot = indexArgument(L, 1);
    if (slot < 0 || slot >= worldOf(L).items().sizeOf(ItemContainer::Inventory))
        return 0;
    lua_pushinteger(L, slot / kInventoryPocketSize - 1);
    return 1;
}

int avatarInventoryGetBaseBagSlotCount(lua_State* L) {
    lua_pushinteger(
        L, std::min(kInventoryPocketSize, worldOf(L).items().sizeOf(ItemContainer::Inventory)));
    return 1;
}


// ---- what a player does to an item -----------------------------------------
//
// Every writer here is refused rather than silently accepted when the client
// would refuse it: an item that cannot be used is not used, a slot that is
// taken does not take a second thing, and a container the client does not let
// the player arrange is not arranged. A no-op that announced success would let
// an addon draw a state the game never reaches.

[[nodiscard]] std::optional<ItemId> itemArgument(lua_State* L, int at) {
    return objectIdItemAt(L, at);
}

// "Попытка использовать предмет в контейнере игрока" -- and the four longer
// spellings of the same act, which differ only in what they are used ON.
enum class UseTarget : std::uint8_t { Nothing, Point, Item, Mount };

enum class TakesActions : std::uint8_t { No, Yes };

[[nodiscard]] bool itemPosition(lua_State* L) {
    if (!lua_istable(L, 2))
        return false;
    for (const char* axis : {"posX", "posY", "posZ"}) {
        lua_getfield(L, 2, axis);
        const bool valid = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
        lua_pop(L, 1);
        if (!valid)
            return false;
    }
    return true;
}

template <UseTarget Target, TakesActions Actions>
int avatarUseItem(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    if (!item.has_value())
        return 0;
    // The target is checked before the use, so a call aimed at nothing does
    // nothing -- the client has no "use on a missing thing" either.
    if constexpr (Target == UseTarget::Point)
        if (!itemPosition(L))
            return 0;
    if constexpr (Target == UseTarget::Item) {
        const auto target = itemArgument(L, 2);
        const auto* held = target ? worldOf(L).items().find(*target) : nullptr;
        if (!held || !held->enabled)
            return 0;
    }
    if constexpr (Target == UseTarget::Mount)
        if (!objectIdMountAt(L, 2).has_value())
            return 0;
    if constexpr (Target == UseTarget::Nothing && Actions == TakesActions::Yes) {
        // A selected usage is the zero-based sysIndex returned by
        // itemLib.GetUsagesItemInfo. Only -1 means no explicit selection.
        if (!lua_isnoneornil(L, 3)) {
            const auto* held = worldOf(L).items().find(*item);
            const auto index = intArgument(L, 3);
            if (!held || lua_tonumber(L, 3) != index ||
                (index != -1 && !atOrNull(held->usages, index)))
                return 0;
        }
    }
    // "count: number - количество используемых предметов из стека (по
    // умолчанию - 1)" -- only the *AndTakeActions spellings carry one, and it
    // sits AFTER the target: second argument when there is no target, third
    // when there is one. The mount spelling has no count at all.
    constexpr int kCountAt = Target == UseTarget::Nothing ? 2 : 3;
    const int count = Actions == TakesActions::Yes && Target != UseTarget::Mount &&
                              lua_isnumber(L, kCountAt) != 0
                          ? indexArgument(L, kCountAt)
                          : 1;
    worldOf(L).requestItemUse(*item, count);
    return 0;
}

// "Проверка, можно ли использовать предмет" -- the same question the use asks
// itself, so it is one predicate and both callers read it.
template <UseTarget Target>
int avatarCheckCanUseItem(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    const FixtureItem* const held =
        item.has_value() ? worldOf(L).items().find(*item) : nullptr;
    // A point use additionally needs the target table; the other form does not
    // look at argument 2 at all, so the test is short-circuited away for it.
    const bool usable = held != nullptr && held->canUse() &&
                        worldOf(L).items().placementOf(*item).has_value() &&
                        (Target != UseTarget::Point || itemPosition(L));
    lua_pushboolean(L, usable ? 1 : 0);
    return 1;
}

// "Активировать предмет" and the alternative-currency spelling of it. The
// activator differs -- an instrument in one, a currency in the other -- and
// both are checked, because activating with nothing is not activating.
enum class Activator : std::uint8_t { Instrument, Currency };

// Whether argument 2 is an activator THIS item accepts.
//
// Not merely an id of the right type: the instrument has to BE one ("этот
// предмет - инструмент для активации других предметов", which is what
// itemLib.GetActivationInfo reports of it), and the currency has to be one of
// the ones this item's activation takes, which is the whole content of
// itemLib.GetActivatorsAlternative. Anything looser accepts any item as the
// activator for any other, and then avatar.ActivateItem tells the player
// nothing.
template <Activator With>
[[nodiscard]] bool activatorSuits(lua_State* L, const FixtureItem& item) {
    if constexpr (With == Activator::Instrument) {
        const std::optional<ItemId> instrument = objectIdItemAt(L, 2);
        const FixtureItem* const tool =
            instrument.has_value() ? worldOf(L).items().find(*instrument) : nullptr;
        return tool != nullptr && tool->enabled && tool->activation.isActivator;
    } else {
        const ResourceInfo* const currency = resourceIdAt(L, 2, ResourceKind::Currency);
        return currency != nullptr &&
               item.activation.alternativeCurrencies.contains(currency->sysName);
    }
}

// Whether this item is waiting to be activated at all, and by this activator.
template <Activator With>
[[nodiscard]] bool canActivate(lua_State* L, ItemId id) {
    const FixtureItem* const held = worldOf(L).items().find(id);
    return held != nullptr && held->enabled && held->activation.required &&
           !worldOf(L).items().isActivated(id) && activatorSuits<With>(L, *held);
}

template <Activator With>
int avatarActivateItem(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    auto& world = worldOf(L);
    if (!item || !world.items().placementOf(*item))
        return 0;
    if constexpr (With == Activator::Instrument) {
        if (!canActivate<With>(L, *item) || !world.items().activate(*item))
            return 0;
    } else {
        const auto* held = world.items().find(*item);
        if (!held || !held->enabled || !held->activation.required ||
            held->activation.alternativeCurrencies.isEmpty() || world.items().isActivated(*item))
            return 0;
        // The command takes only the item. Split its cost between all
        // accepted currencies, and publish changes only after full payment.
        int remaining = std::max(0, held->activation.cost);
        std::vector<std::pair<FixtureCurrency*, int>> charges;
        for (auto& currency : world.roster().settings().currencies) {
            if (currency.value <= 0 ||
                !held->activation.alternativeCurrencies.contains(currency.sysName))
                continue;
            const int amount = std::min(remaining, currency.value);
            if (amount > 0)
                charges.emplace_back(&currency, amount);
            remaining -= amount;
        }
        if (remaining > 0 || !world.items().activate(*item))
            return 0;
        for (const auto& [currency, amount] : charges)
            currency->value -= amount;
        for (const auto& [currency, amount] : charges)
            world.fireEvent("EVENT_CURRENCY_VALUE_CHANGED",
                            EventPayload{}
                                .set("id", ResourceRef{.kind = ResourceKind::Currency,
                                                       .info = &currencyResource(L, *currency)})
                                .set("delta", -std::int64_t{amount})
                                .set("sysName", Ascii{.text = currency->sysName}));
    }
    worldOf(L).announceItems("EVENT_INVENTORY_CHANGED");
    return 0;
}

// "Показывает, можно ли активировать данный предмет данным активатором."
//
// The card types the RETURN as "нет" on the first of the pair and as nothing at
// all on the second, but both are named Can* and both are used as predicates in
// their own examples ("local canActivate = ..."). A predicate that answers
// nothing is a predicate every caller reads as false, so it answers the
// question its name asks.
template <Activator With>
int avatarCanActivateItem(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    lua_pushboolean(L, item.has_value() && canActivate<With>(L, *item) ? 1 : 0);
    return 1;
}

// "Есть ли возможность разломать указанный предмет указанным инструментом" --
// and NB the argument order: the instrument comes FIRST here, unlike every
// other pair in this library.
int avatarCanDisassembleItem(lua_State* L) {
    const std::optional<ItemId> instrument = itemArgument(L, 1);
    const std::optional<ItemId> item = itemArgument(L, 2);
    const ItemWorld& items = worldOf(L).items();
    const FixtureItem* const target = item.has_value() ? items.find(*item) : nullptr;
    const auto* tool = instrument ? items.find(*instrument) : nullptr;
    const bool valid =
        tool != nullptr && target != nullptr && instrument != item && tool->craft.disassembler &&
        tool->enabled && target->enabled && items.placementOf(*instrument) &&
        items.placementOf(*item) &&
        (tool->craft.disassembleClasses.isEmpty() ||
         tool->craft.disassembleClasses.contains(target->itemClassName)) &&
        (tool->craft.disassembleSlots.isEmpty() ||
         (target->dressSlot && tool->craft.disassembleSlots.contains(QString::fromLatin1(
                                   enumName(kDressSlotNames, *target->dressSlot)))));
    lua_pushboolean(L, valid ? 1 : 0);
    return 1;
}

int avatarEquipItemById(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    const ItemWorld& items = worldOf(L).items();
    const FixtureItem* const held = item.has_value() ? items.find(*item) : nullptr;
    // "Предмет должен находиться в одном из контейнеров" -- and it has to have
    // a slot to go in, which is the item's own property.
    if (held == nullptr || !held->dressSlot.has_value() || !items.placementOf(*item))
        return 0;
    worldOf(L).equipItem(*item, *held->dressSlot);
    return 0;
}

// "Попытка снять указанный предмет" and the spelling that names where it lands.
enum class UnequipForm : std::uint8_t { Anywhere, ToSlot };

template <UnequipForm Form>
int avatarUnequipItem(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    if (!item.has_value())
        return 0;
    auto& world = worldOf(L);
    if constexpr (Form == UnequipForm::ToSlot) {
        // The Lua call returns no value. WorldHost reports the outcome as an event.
        const int slot = indexArgument(L, 2);
        if (slot >= 0)
            static_cast<void>(world.unequipItemToSlot(*item, slot));
    } else if (const auto empty = world.items().firstFreeSlot(ItemContainer::Inventory)) {
        static_cast<void>(world.unequipItemToSlot(*item, *empty));
    }
    return 0;
}

// "индексом является номер слота В который надо поместить итем, а значением --
// номер слота ИЗ которого" -- a destination-to-source map, indexed from 0.
int avatarArrangeContainerItems(lua_State* L) {
    if (lua_istable(L, 1) == 0)
        return 0;
    std::map<int, int> moves;
    for (int at = 0;; ++at) {
        lua_rawgeti(L, 1, at);
        const bool present = lua_isnumber(L, -1) != 0;
        if (present)
            moves[at] = intFromStack(L, -1);
        lua_pop(L, 1);
        if (!present)
            break;
    }
    // By number, and only a number that names a container: a cast would fold
    // 261 onto ITEM_CONT_INVENTORY (the enum is a byte wide).
    const std::optional<ItemContainer> container =
        enumAt(luaL_checknumber(L, 3), ItemContainer::Gems);
    auto& world = worldOf(L);
    if (!container || (container == ItemContainer::Deposite && !world.containerOpen(*container)))
        return 0;
    if (!world.items().arrange(*container, moves,
                               lua_toboolean(L, 2) != 0 ? Packing::Compact : Packing::AsGiven))
        return 0;
    world.announceItems("EVENT_INVENTORY_CHANGED");
    return 0;
}

// "В определенный карман можно класть только определенные предметы. Эти
// предметы НЕ КЛАДУТСЯ в базовую сумку." -- so a pocket item goes only in its
// pocket and an ordinary one goes only in the base bag.
//
[[nodiscard]] int pocketOf(lua_State* L, ItemId item) {
    const FixtureItem* const held = worldOf(L).items().find(item);
    if (held == nullptr)
        return -1;
    const QStringList& classes = worldOf(L).settings().pocketItemClasses;
    const auto found = std::ranges::find(classes, held->itemClassSysName);
    if (found == classes.end() ||
        std::ranges::distance(classes.begin(), found) >=
            inventoryPocketCount(worldOf(L).items().sizeOf(ItemContainer::Inventory)) - 1)
        return -1;
    return static_cast<int>(std::ranges::distance(classes.begin(), found));
}

int avatarInventoryGetItemPocket(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    lua_pushinteger(L, item.has_value() ? pocketOf(L, *item) : -1);
    return 1;
}

int avatarInventoryCanPlaceItemToSlot(lua_State* L) {
    const std::optional<ItemId> item = itemArgument(L, 1);
    const int slot = indexArgument(L, 2);
    const int size = worldOf(L).items().sizeOf(ItemContainer::Inventory);
    if (!item.has_value() || slot < 0 || slot >= size) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const int wanted = pocketOf(L, *item);
    // The base bag is the first pocket-sized run of slots; everything after it
    // is pocket 0, 1, 2 ... in GetItemPocket's numbering.
    const int slotPocket = slot / kInventoryPocketSize - 1;
    lua_pushboolean(L, wanted == slotPocket ? 1 : 0);
    return 1;
}

// ---- the loot bag -----------------------------------------------------------

int avatarIsLootBagOpen(lua_State* L) {
    lua_pushboolean(L, worldOf(L).items().lootBagOpen() ? 1 : 0);
    return 1;
}

int avatarGetLootBagSlotCount(lua_State* L) {
    lua_pushinteger(L, worldOf(L).items().lootSlotCount());
    return 1;
}

// "money ... items: table of ObjectIds ... для пустых слотов возвращается nil".
// One record with two fields and not two calls, because that is what the card
// answers -- and the holes are real: a bag with three things in ten slots is
// what the client hands back.
int avatarGetLootBagSlots(lua_State* L) {
    const ItemWorld& items = worldOf(L).items();
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(items.lootMoney()));
    lua_setfield(L, -2, "money");
    lua_newtable(L);
    for (const auto& [slot, item] : items.lootContents()) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = item}});
        lua_rawseti(L, -2, slot);
    }
    lua_setfield(L, -2, "items");
    return 1;
}

int avatarCloseLootBag(lua_State* L) {
    worldOf(L).closeLootBag();
    return 0;
}

// "Попытка открыть сундуки ... quantity ... по умолчанию 1". The answer is an
// event and never a return value.
int avatarOpenBox(lua_State* L) {
    const std::optional<ItemId> box = itemArgument(L, 1);
    if (!box.has_value())
        return 0;
    const int quantity = lua_isnumber(L, 2) != 0 ? indexArgument(L, 2) : 1;
    const auto* held = worldOf(L).items().find(*box);
    if (!held || (!held->boxUsesStack && !held->kinds.userChoice)) {
        worldOf(L).announceBoxOpened(false);
        return 0;
    }
    if (quantity < 1 || quantity > held->count) {
        worldOf(L).fireEvent(
            "EVENT_BOX_OPERATION_RESULT",
            EventPayload{}.set("sysResult", Ascii{.text = QStringLiteral(
                                                      "ENUM_BoxOperationResult_WrongStackCount")}));
        return 0;
    }
    const int opened = worldOf(L).items().useItem(*box, quantity);
    worldOf(L).announceBoxOpened(opened > 0);
    return 0;
}

// "минимальный уровень, с которого слот экипировки доступен".
int avatarGetDressSlotInfo(lua_State* L) {
    const int slot = indexArgument(L, 1);
    if (slot < 0 || std::cmp_greater_equal(slot, kDressSlotNames.size()))
        return 0;
    lua_newtable(L);
    const std::vector<int>& levels = worldOf(L).settings().dressSlotLevels;
    const int* const level = atOrNull(levels, slot);
    lua_pushinteger(L, level == nullptr ? 0 : *level);
    lua_setfield(L, -2, "minLevel");
    return 1;
}

// The pre-containerLib spelling of "what is in bag slot N", which a published
// addon still calls. Undocumented but real -- see api_names_extra.txt.
int avatarGetInventoryItemId(lua_State* L) {
    const std::optional<ItemId> item =
        worldOf(L).items().at(ItemContainer::Inventory, indexArgument(L, 1));
    if (!item.has_value())
        return 0;
    pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    return 1;
}


// ---- how the avatar moves ---------------------------------------------------
//
// A handful of small client states an addon writes and reads back. Each writer
// changes exactly one of them and none of them is derivable from another,
// which is why they are separate fields rather than a mode.

template <bool WorldHost::Motion::* Field>
int avatarSetMotionFlag(lua_State* L) {
    auto& world = worldOf(L);
    const bool enabled = lua_toboolean(L, 1) != 0;
    if constexpr (Field == &WorldHost::Motion::following) {
        const auto target = world.targetSlot();
        if ((enabled && !target) || world.motion().following == enabled)
            return 0;
        world.motion().following = enabled;
        EventPayload change;
        if (enabled)
            change.set("followObjectId", ObjectRef{.unit = *target});
        world.fireEvent("EVENT_FOLLOW_MODE_CHANGED", change);
    } else if (world.motion().*Field != enabled) {
        world.motion().*Field = enabled;
        if constexpr (Field == &WorldHost::Motion::walking)
            world.fireEvent("EVENT_AVATAR_WALK_MODE_CHANGED");
    }
    return 0;
}

int avatarIsAbleToMove(lua_State* L) {
    // "false - управление клиентским перемещением аватара блокировано (как,
    // например, при charge)" -- and a dead avatar is not moving either.
    const WorldRoster::UnitSlot* const avatar =
        worldOf(L).roster().find(worldOf(L).roster().avatarId());
    lua_pushboolean(L, avatar != nullptr && !avatar->unit.dead ? 1 : 0);
    return 1;
}

// "isMoving ... для режима движения в точку доступны дополнительные поля" --
// so the position is there only while it is moving, and its absence is not an
// omission.
int avatarGetMoveToPointState(lua_State* L) {
    const WorldHost::Motion& motion = worldOf(L).motion();
    lua_newtable(L);
    lua_pushboolean(L, motion.movingTo.has_value() ? 1 : 0);
    lua_setfield(L, -2, "isMoving");
    if (!motion.movingTo.has_value())
        return 1;
    lua_newtable(L);
    static constexpr std::array<const char*, 3> kAxes{"posX", "posY", "posZ"};
    for (const auto& [axis, value] : std::views::zip(kAxes, *motion.movingTo)) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, axis);
    }
    lua_setfield(L, -2, "position");
    return 1;
}

int avatarIsNavigateToPoint(lua_State* L) {
    lua_pushboolean(L, worldOf(L).motion().navigating ? 1 : 0);
    return 1;
}

int avatarStopMoveToPoint(lua_State* L) {
    WorldHost::Motion& motion = worldOf(L).motion();
    motion.movingTo.reset();
    motion.navigating = false;
    return 0;
}

// "Циклически переключаются: показать ближнее / показать дальнее / убрать" --
// three states and one call, so the state is a counter and not a flag.
int avatarSheathNext(lua_State* L) {
    WorldHost::Motion& motion = worldOf(L).motion();
    motion.sheath = (motion.sheath + 1) % WorldHost::kSheathStates;
    return 0;
}

int avatarClearMood(lua_State* L) {
    worldOf(L).setMood({});
    return 0;
}

int avatarSetFatalityPhrase(lua_State* L) {
    worldOf(L).motion().fatalityPhrase = asText(L, 1).value_or(QString());
    return 0;
}

// "если находится в радиусе MeleeRange - true, иначе false (в том числе, если
// юнит не выбран)" -- so no target is a false and not an absence.
int avatarIsTargetInMeleeRange(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const std::optional<SlotId> target = world.targetSlot();
    const WorldRoster::UnitSlot* const unit =
        target.has_value() ? world.roster().find(*target) : nullptr;
    const WorldRoster::UnitSlot* const avatar = world.roster().find(world.roster().avatarId());
    if (unit == nullptr || avatar == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    // The distance is COMPUTED from where the two stand. The roster's positions
    // are the only real arithmetic this world does, and a fixture field beside
    // them could disagree with them.
    const double dx = unit->unit.posX - avatar->unit.posX;
    const double dy = unit->unit.posY - avatar->unit.posY;
    const double dz = unit->unit.posZ - avatar->unit.posZ;
    const double range = world.settings().meleeRange;
    lua_pushboolean(L, dx * dx + dy * dy + dz * dz <= range * range ? 1 : 0);
    return 1;
}

int avatarIsPassangerState(lua_State* L) {
    lua_pushboolean(L, worldOf(L).settings().passenger ? 1 : 0);
    return 1;
}

// "Если игрок не в состоянии воскрешения, то nil" -- a living avatar has no
// clock since it stood up.
int avatarGetTimeAfterRespawn(lua_State* L) {
    const auto& world = worldOf(L);
    if (!world.death().waiting())
        return 0;
    lua_pushinteger(L, world.timeAfterRespawn());
    return 1;
}

// The two questions the server asks and the client answers once.
int avatarResurrectReply(lua_State* L) {
    static_cast<void>(worldOf(L).answerResurrect(lua_toboolean(L, 1) != 0));
    return 0;
}

int avatarMapVarsSaveResponse(lua_State* L) {
    static_cast<void>(worldOf(L).answerMapVars(lua_toboolean(L, 1) != 0));
    return 0;
}

// ---- the client-side detectors ----------------------------------------------

int avatarEnableClientDetector(lua_State* L) {
    worldOf(L).enableDetector(indexArgument(L, 1), lua_toboolean(L, 2) != 0);
    return 0;
}

int avatarIsClientDetectorEnabled(lua_State* L) {
    lua_pushboolean(L, worldOf(L).detectorEnabled(indexArgument(L, 1)) ? 1 : 0);
    return 1;
}

// "список идентификаторов ОТСЛЕЖИВАЕМЫХ объектов" -- what the detectors have
// actually found, which the fixture names.
int avatarGetDetectedObjects(lua_State* L) {
    lua_newtable(L);
    int at = 1; // "индексирован с 1"
    for (const QString& name : worldOf(L).settings().detectedObjects)
        if (const WorldRoster::UnitSlot* const slot = unitNamed(L, name)) {
            pushObjectId(L, slot->id);
            lua_rawseti(L, -2, at++);
        }
    return 1;
}

// ---- what the shard and the instance say ------------------------------------

int avatarGetBarriersDelay(lua_State* L) {
    lua_pushinteger(L, worldOf(L).settings().barriersDelayMs);
    return 1;
}

// "выполняется ли некоторое условие, заданное дизайнером" -- by ALIAS, which is
// why the fixture writes them as names and not as numbers.
int avatarIsConditionValid(lua_State* L) {
    const char* const alias = luaL_optstring(L, 1, nullptr);
    bool valid = false;
    if (alias != nullptr) {
        const QString wanted = QString::fromUtf8(alias);
        for (const auto& [name, holds] : worldOf(L).settings().conditions)
            if (name == wanted)
                valid = holds;
    }
    lua_pushboolean(L, valid ? 1 : 0);
    return 1;
}

// "Если счетчика нет, возвращает nil" -- an instance nobody is being thrown out
// of has no clock.
int avatarGetMapInstanceKick(lua_State* L) {
    const WorldFixture& settings = worldOf(L).settings();
    if (settings.instanceKickCause.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"durationMs", settings.instanceKickDurationMs},
             {"remainingMs", settings.instanceKickRemainingMs}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, settings.instanceKickCause);
    lua_setfield(L, -2, "sysCause");
    return 1;
}

// ---- the transports and the devices in reach --------------------------------

// The ship the avatar summoned, and the ones it can see. Both come out of the
// hangar, which is where a ship lives whether it is flying or parked.
int avatarGetBindedTransport(lua_State* L) {
    const std::optional<std::size_t> active = worldOf(L).ships().active();
    if (!active.has_value())
        return 0;
    pushShipId(L, *active);
    return 1;
}

int avatarGetTransportList(lua_State* L) {
    const ShipWorld& ships = worldOf(L).ships();
    lua_newtable(L);
    int at = 1; // "индексирован с 1"
    for (std::size_t ship = 0; ship < ships.count(); ++ship) {
        if (!ships.at(ship)->summoned)
            continue;
        pushShipId(L, ship);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "список всех устройств в зоне действия аватара" -- which is what the ship in
// the sky carries: nothing else in this world has devices on it.
int avatarGetDeviceList(lua_State* L) {
    const ShipWorld& ships = worldOf(L).ships();
    pushMountedDeviceList(L, ships, ships.active());
    return 1;
}

// "Возвращает id ИСПОЛЬЗУЕМОГО устройства" -- the one the avatar is at right
// now, not any of the ones it could use.
int avatarGetActiveUsableDevice(lua_State* L) {
    const auto mounted = worldOf(L).activeUsableDevice();
    if (!mounted)
        return 0;
    pushShipDeviceId(L, *mounted);
    return 1;
}

int avatarDeactivateUsableDevice(lua_State* L) {
    // Leaving the controls does not remove a device from the avatar's range.
    static_cast<void>(worldOf(L).stopUsingDevice());
    return 0;
}

// "Попытка выполнить одно из действий устройства" -- and the point form differs
// only in what it is aimed at, which is checked before the act.
enum class DeviceAction : std::uint8_t { Plain, AtPoint };

template <DeviceAction Which>
int avatarRunUsableDeviceAction(lua_State* L) {
    if (indexArgument(L, 1) < 0)
        return 0;
    if constexpr (Which == DeviceAction::AtPoint)
        if (!itemPosition(L))
            return 0;
    const auto device = worldOf(L).activeUsableDevice();
    if (!device)
        return 0;
    worldOf(L).fireEvent("EVENT_DEVICE_ACTIVE_ACTION_CHANGED",
                         EventPayload{}.set("id", SubjectRef{.subject = *device}));
    return 0;
}

// What the ship's navigator is zoomed in on. Two calls and one answer between
// them: the card's own example branches on which of the two is there.
int avatarGetObservedTransport(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const QString& name = world.navigatorZoom().transport;
    for (std::size_t ship = 0; ship < world.ships().count(); ++ship)
        if (world.ships().at(ship)->name == name) {
            pushShipId(L, ship);
            return 1;
        }
    return 0;
}

int avatarGetObservedAstralUnit(lua_State* L) {
    const WorldHost& world = worldOf(L);
    // A legacy fixture may seed both fields. Match device.NavigatorGetZoomedObject,
    // which resolves a valid ship before trying the astral unit.
    const auto& zoom = world.navigatorZoom();
    for (std::size_t ship = 0; ship < world.ships().count(); ++ship)
        if (world.ships().at(ship)->name == zoom.transport)
            return 0;
    const QString& name = zoom.astral;
    const std::vector<FixtureAstralUnit>& units = world.ships().astral().units;
    for (const auto& [at, unit] : std::views::enumerate(units))
        if (unit.name == name) {
            pushAstralId(L, AstralList::Unit, static_cast<std::size_t>(at));
            return 1;
        }
    return 0;
}

// ---- the hearth stone -------------------------------------------------------

// "Использовать HearthStone" and the spelling that names where it goes. The
// second is refused for a point the avatar does not know: "должен быть взят из
// списка точек телепортации, ИМЕЮЩИХСЯ У АВАТАРА".
enum class HearthStone : std::uint8_t { Home, ToLocation };

template <HearthStone Which>
int avatarUseHearthStone(lua_State* L) {
    const WorldFixture& settings = worldOf(L).settings();
    if (settings.hearthStoneSpell.isEmpty())
        return 0;
    if constexpr (Which == HearthStone::ToLocation) {
        const std::optional<std::size_t> location = objectIdNpcAt(L, 1, NpcList::Location);
        const NpcWorld& npc = worldOf(L).npc();
        const FixtureTeleportLocation* const where =
            location.has_value() ? atOrNull(npc.locations(), *location) : nullptr;
        if (where == nullptr || !npc.knownLocations().contains(where->sysName))
            return 0;
    }
    worldOf(L).announceTalk("EVENT_AVATAR_ZONE_CHANGED");
    return 0;
}

// "true, если предметы можно сложить в один стек" -- two stacks of one resource
// can, and nothing else can, which is exactly what the resource id answers.
int avatarIsItemsStackable(lua_State* L) {
    const std::optional<ItemId> first = objectIdItemAt(L, 1);
    const std::optional<ItemId> second = objectIdItemAt(L, 2);
    const ItemWorld& items = worldOf(L).items();
    const FixtureItem* const one = first.has_value() ? items.find(*first) : nullptr;
    const FixtureItem* const two = second.has_value() ? items.find(*second) : nullptr;
    const auto to = second ? items.placementOf(*second) : std::nullopt;
    const bool stacks = one != nullptr && two != nullptr && first != second &&
                        items.placementOf(*first) && to && to->slot &&
                        one->resourceId == two->resourceId && one->enabled && one->count > 0 &&
                        two->count < two->stackLimit && two->enabled && !two->locked &&
                        (to->container != ItemContainer::Inventory ||
                         !allocateInventory(items, *one, 1, to->slot, {}).empty());
    lua_pushboolean(L, stacks ? 1 : 0);
    return 1;
}

int avatarIsWalkMode(lua_State* L) {
    lua_pushboolean(L, worldOf(L).motion().walking ? 1 : 0);
    return 1;
}

} // namespace

void WorldHost::requestItemUse(ItemId id, int count) {
    auto* item = items_.find(id);
    const auto placement = items_.placementOf(id);
    if (!item || !item->canUse() || !placement || count <= 0)
        return;
    const PendingItemUse use{
        .id = id, .count = count, .previousCount = item->count, .origin = *placement};
    const auto deadline = base::addSaturating(nowMs(), item->useDelayMs);
    if (deadline <= nowMs()) {
        completeItemUse(use);
        return;
    }
    pendingItemUses_.emplace(deadline, use);
    item->enabled = false;
    refreshContextActions();
}

void WorldHost::setInventoryItemEnabled(const QString& name, bool enabled) {
    // A name alone cannot identify one of two stacks in the same bag.
    std::optional<ItemId> selected;
    for (const auto& [slot, id] : items_.contentsOf(ItemContainer::Inventory)) {
        if (const auto* item = items_.find(id); item && item->sysName == name) {
            if (selected)
                return;
            selected = id;
        }
    }
    if (!selected || std::ranges::any_of(pendingItemUses_, [&](const auto& entry) {
            return entry.second.id == *selected;
        }))
        return;
    items_.find(*selected)->enabled = enabled;
    refreshContextActions();
}

void WorldHost::completeNextItemUse() {
    // Remove the pending action before any handler can start a new one.
    const auto entry = pendingItemUses_.extract(pendingItemUses_.begin());
    const auto& use = entry.mapped();
    if (auto* item = items_.find(use.id)) {
        item->enabled = true;
        completeItemUse(use);
    }
}

void WorldHost::completeItemUse(const PendingItemUse& use) {
    const auto* item = items_.find(use.id);
    const auto current = items_.placementOf(use.id);
    if (!item || item->count != use.previousCount || !current ||
        current->container != use.origin.container || current->slot != use.origin.slot ||
        current->dress != use.origin.dress)
        return;
    const auto used = items_.useItem(use.id, use.count);
    if (used == 0)
        return;
    if (current->slot) {
        const auto type = std::to_underlying(current->container);
        EventPayload change;
        change.set("ownerId", ObjectRef{.unit = roster_.avatarId()})
            .set("slotType", type)
            .set("slot", std::int64_t{*current->slot})
            .set("itemId", ItemObjectRef{.item = use.id});
        if (used == use.previousCount) {
            change.set("sysName", Ascii{.text = item->sysName}).set("isRemovedItem", true);
            fireEvent("EVENT_CONTAINER_ITEM_REMOVED", change);
        } else {
            fireEvent("EVENT_CONTAINER_ITEM_CHANGED", change);
        }
        fireEvent("EVENT_CONTAINER_CHANGED", EventPayload{}.set("slotType", type));
    }
    announceItems("EVENT_INVENTORY_CHANGED");
}

void installAvatarLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // A currency may first be requested by name, by category or as a price.
    // Seed its localized data before any of those routes interns a bare key.
    for (const auto& currency : worldOf(L).settings().currencies)
        static_cast<void>(currencyResource(L, currency));

    installLibrary(
        L, "avatar",
        {{"GetCurrencies", avatarGetCurrencies},
         {"GetCurrencyValue", avatarGetCurrencyValue},
         {"GetCurrencyDescription", avatarGetCurrencyDescription},
         {"GetReputationInfo", avatarGetReputationInfo},
         {"GetReputationValue", avatarGetReputationValue},
         {"GetExpToLevel", avatarGetExpToLevel},
         {"GetKills", avatarGetKills},
         {"SwitchPvPFlag", avatarSwitchPvPFlag},
         {"IsInRespawn", avatarIsInRespawn},
         {"IsReadyForFinallyRespawn", avatarIsReadyForFinallyRespawn},
         {"Respawn", avatarRespawn},
         {"FinallyRespawn", avatarFinallyRespawn},
         {"InventoryGetPocketsCount", avatarInventoryGetPocketsCount},
         {"InventoryGetPocketInfo", avatarInventoryGetPocketInfo},
         {"InventoryGetItemPocket", avatarInventoryGetItemPocket},
         {"InventoryCanPlaceItemToSlot", avatarInventoryCanPlaceItemToSlot},
         {"UseItem", avatarUseItem<UseTarget::Nothing, TakesActions::No>},
         {"UseItemOnPoint", avatarUseItem<UseTarget::Point, TakesActions::No>},
         {"UseItemAndTakeActions", avatarUseItem<UseTarget::Nothing, TakesActions::Yes>},
         {"UseItemOnItemAndTakeActions", avatarUseItem<UseTarget::Item, TakesActions::Yes>},
         {"UseItemOnMountAndTakeActions", avatarUseItem<UseTarget::Mount, TakesActions::Yes>},
         {"CheckCanUseItem", avatarCheckCanUseItem<UseTarget::Nothing>},
         {"CheckCanUseItemOnPoint", avatarCheckCanUseItem<UseTarget::Point>},
         {"ActivateItem", avatarActivateItem<Activator::Instrument>},
         {"ActivateItemAlternative", avatarActivateItem<Activator::Currency>},
         {"CanActivateItem", avatarCanActivateItem<Activator::Instrument>},
         {"CanActivateItemAlternative", avatarCanActivateItem<Activator::Currency>},
         {"CanDisassembleItem", avatarCanDisassembleItem},
         {"EquipItemById", avatarEquipItemById},
         {"UnequipItem", avatarUnequipItem<UnequipForm::Anywhere>},
         {"UnequipItemToSlot", avatarUnequipItem<UnequipForm::ToSlot>},
         {"ArrangeContainerItems", avatarArrangeContainerItems},
         {"IsLootBagOpen", avatarIsLootBagOpen},
         {"GetLootBagSlotCount", avatarGetLootBagSlotCount},
         {"GetLootBagSlots", avatarGetLootBagSlots},
         {"CloseLootBag", avatarCloseLootBag},
         {"OpenBox", avatarOpenBox},
         {"GetDressSlotInfo", avatarGetDressSlotInfo},
         {"GetInventoryItemId", avatarGetInventoryItemId},
         {"IsAbleToMove", avatarIsAbleToMove},
         {"SetWalkMode", avatarSetMotionFlag<&WorldHost::Motion::walking>},
         {"SetFollowTarget", avatarSetMotionFlag<&WorldHost::Motion::following>},
         {"EnableFreeKeys", avatarSetMotionFlag<&WorldHost::Motion::freeKeys>},
         {"GetMoveToPointState", avatarGetMoveToPointState},
         {"IsNavigateToPoint", avatarIsNavigateToPoint},
         {"StopMoveToPoint", avatarStopMoveToPoint},
         {"SheathNext", avatarSheathNext},
         {"ClearMood", avatarClearMood},
         {"SetFatalityPhrase", avatarSetFatalityPhrase},
         {"IsTargetInMeleeRange", avatarIsTargetInMeleeRange},
         {"IsPassangerState", avatarIsPassangerState},
         {"GetTimeAfterRespawn", avatarGetTimeAfterRespawn},
         {"ResurrectReply", avatarResurrectReply},
         {"MapVarsSaveResponse", avatarMapVarsSaveResponse},
         {"EnableClientDetector", avatarEnableClientDetector},
         {"IsClientDetectorEnabled", avatarIsClientDetectorEnabled},
         {"GetDetectedObjects", avatarGetDetectedObjects},
         {"GetBarriersDelay", avatarGetBarriersDelay},
         {"IsConditionValid", avatarIsConditionValid},
         {"GetMapInstanceKick", avatarGetMapInstanceKick},
         {"GetBindedTransport", avatarGetBindedTransport},
         {"GetTransportList", avatarGetTransportList},
         {"GetDeviceList", avatarGetDeviceList},
         {"GetActiveUsableDevice", avatarGetActiveUsableDevice},
         {"DeactivateUsableDevice", avatarDeactivateUsableDevice},
         {"RunUsableDeviceAction", avatarRunUsableDeviceAction<DeviceAction::Plain>},
         {"RunUsableDeviceActionPoint", avatarRunUsableDeviceAction<DeviceAction::AtPoint>},
         {"GetObservedTransport", avatarGetObservedTransport},
         {"GetObservedAstralUnit", avatarGetObservedAstralUnit},
         {"UseHearthStone", avatarUseHearthStone<HearthStone::Home>},
         {"UseHearthStoneToLocation", avatarUseHearthStone<HearthStone::ToLocation>},
         {"InventoryGetPocketIndexBySlot", avatarInventoryGetPocketIndexBySlot},
         {"InventoryGetBaseBagSlotCount", avatarInventoryGetBaseBagSlotCount},
         {"IsItemsStackable", avatarIsItemsStackable},
         {"IsWalkMode", avatarIsWalkMode},
         // Everything below is a part of the interface a run never opens, and
         // each answers what the client answers when it is shut. What is left
         // here is one name: a skills panel the docs describe and no card in
         // the database gives a shape for.
         {"GetSkillsInfo", answerNothing}});
}

} // namespace aoui::emu
