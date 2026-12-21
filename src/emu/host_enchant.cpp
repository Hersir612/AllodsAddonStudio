#include "emu/host_enchant.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <utility>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_vm.h"
#include "emu/world_enchant.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"

namespace aoui::emu {
namespace {

[[nodiscard]] EnchantWorld& benchOf(lua_State* L) { return worldOf(L).bench(); }

[[nodiscard]] const FixtureItem* itemAt(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    return id.has_value() ? worldOf(L).items().find(*id) : nullptr;
}

// ---- enchant.* ---------------------------------------------------------------

// "true, если предмет является энчантом" -- an item is an enchant when it FITS
// a slot, which is a different question from whether it HAS slots. Nothing
// stops a thing from being neither, and one flag could not have said so.
int enchantIsEnchant(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_pushboolean(L, item != nullptr && !item->enchantSlot.isEmpty() ? 1 : 0);
    return 1;
}

int enchantCanInsertEnchants(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_pushboolean(L, item != nullptr && !item->enchantSlots.isEmpty() ? 1 : 0);
    return 1;
}

// "number (enum ENUM_EnchantSlot_...)" -- the numeric form, so the global this
// file declares is what an addon compares against.
int enchantGetEnchantSlot(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->enchantSlot.isEmpty())
        return 0;
    lua_getglobal(L, item->enchantSlot.toUtf8().constData());
    return 1;
}

// "table of Enum(ITEM_QUALITY) or nil ... индексация с 1".
int enchantGetCompatibleQualities(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->enchantSlot.isEmpty())
        return 0;
    lua_newtable(L);
    for (qsizetype at = 0; at < item->enchantQualities.size(); ++at) {
        lua_getglobal(L, item->enchantQualities.at(at).toUtf8().constData());
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "nil если нет информации" -- which is what a thing that carries no enchants at
// all is. A CARRIER with nothing in it has information: it has none, and that is
// an empty table rather than an absent one.
int enchantGetEnchants(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    const FixtureItem* const item = id.has_value() ? worldOf(L).items().find(*id) : nullptr;
    if (item == nullptr || item->enchantSlots.isEmpty())
        return 0;
    lua_newtable(L);
    int at = 0;
    if (const std::map<EnchantSlot, ItemId>* const holes = benchOf(L).inserted(*id))
        for (const auto& [slot, enchant] : *holes) {
            pushObjectId(L, ObjectSubject{ItemRef{.item = enchant}});
            lua_rawseti(L, -2, at++); // "индексированная целыми начиная с 0"
        }
    return 1;
}

// "таблица, проиндексированная элементами числового энама ENUM_EnchantSlot_...,
// значения - boolean" -- every slot kind is a key, so an addon reading
// availableSlots[ENUM_EnchantSlot_Defence] gets false rather than nil for one
// the item does not have.
int enchantGetItemSlots(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->enchantSlots.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(kEnchantSlotNames)) {
        lua_pushboolean(L, item->enchantSlots.contains(QLatin1StringView(name)) ? 1 : 0);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "nil если у предмета нет статов для данного слота" -- so a slot with no stats
// is an ABSENT key rather than an empty list, and the two are different answers.
int enchantGetItemSlotsInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->enchantSlots.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(kEnchantSlotNames)) {
        const auto stats = item->slotStats.find(QString::fromUtf8(name));
        if (stats == item->slotStats.end() || stats->second.empty())
            continue;
        lua_newtable(L);
        for (const auto& [which, stat] : std::views::enumerate(stats->second)) {
            lua_pushinteger(L, stat);
            lua_rawseti(L, -2, static_cast<int>(which)); // "индексируется от 0"
        }
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int enchantCanInsertEnchant(lua_State* L) {
    const FixtureItem* const enchant = itemAt(L, 1);
    const FixtureItem* const carrier = itemAt(L, 2);
    if (enchant == nullptr || carrier == nullptr)
        return 0; // "nil если нет информации"
    const EnchantWorld::Verdict verdict = benchOf(L).canInsert(*enchant, *carrier);
    lua_newtable(L);
    lua_pushboolean(L, verdict.success ? 1 : 0);
    lua_setfield(L, -2, "success");
    // A pure STRING enum: the docs quote every member and none is ever a number,
    // so the name is the whole answer and there is no global to declare.
    lua_pushstring(L, verdict.cause);
    lua_setfield(L, -2, "cause");
    return 1;
}

enum class EnchantResult : std::uint8_t { Failed, Applied };

// The server reply releases the command. The new contents are visible
// before GAME_ITEM_CHANGED, so a handler may safely request extraction.
int finishEnchant(WorldHost& world, ItemId carrier, EnchantResult result) {
    const bool success = result == EnchantResult::Applied;
    const auto ref = ItemObjectRef{.item = carrier};
    world.fireEvent("EVENT_ITEM_SERVER_CMD_FINISHED",
                    EventPayload{}.set("itemId", ref).set("isSuccess", success));
    if (success)
        world.fireEvent("EVENT_GAME_ITEM_CHANGED", EventPayload{}.set("itemId", ref));
    return 0;
}

int enchantInsert(lua_State* L) {
    const std::optional<ItemId> enchantId = objectIdItemAt(L, 1);
    const std::optional<ItemId> carrierId = objectIdItemAt(L, 2);
    const FixtureItem* const enchant = itemAt(L, 1);
    const FixtureItem* const carrier = itemAt(L, 2);
    if (enchant == nullptr || carrier == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    if (!world.items().placementOf(*enchantId) || !world.items().placementOf(*carrierId) ||
        !world.bench().canInsert(*enchant, *carrier).success)
        return finishEnchant(world, *carrierId, EnchantResult::Failed);
    const std::optional<EnchantSlot> slot =
        memberFromName<EnchantSlot>(kEnchantSlotNames, enchant->enchantSlot);
    if (!slot.has_value())
        return 0;
    const EnchantWorld::Insertion done = world.bench().insert(*enchantId, *slot, *carrierId);
    // The enchant leaves the bag, and whatever it replaced takes its place there.
    if (done.done) {
        const std::optional<ItemWorld::Placement> from = world.items().placementOf(*enchantId);
        world.items().detach(*enchantId);
        if (done.displaced.has_value() && from.has_value() && from->slot.has_value())
            world.items().place(from->container, *from->slot, *done.displaced);
    }
    return finishEnchant(world, *carrierId,
                         done.done ? EnchantResult::Applied : EnchantResult::Failed);
}

int enchantExtract(lua_State* L) {
    const std::optional<ItemId> carrierId = objectIdItemAt(L, 1);
    if (!carrierId.has_value())
        return 0;
    const auto* carrier = itemAt(L, 1);
    if (!carrier || !carrier->enabled)
        return finishEnchant(worldOf(L), *carrierId, EnchantResult::Failed);
    // "slot: number (enum ENUM_EnchantSlot_...)" -- our own numbering, so an
    // index outside it names no slot rather than the first one.
    const auto which = static_cast<std::size_t>(indexArgument(L, 2));
    if (which >= kEnchantSlotNames.size())
        return 0;
    WorldHost& world = worldOf(L);
    // Back into the first free bag slot, because an extracted enchant is an item
    // the player is holding again -- so the slot is found BEFORE the enchant
    // comes out: with a full bag the extraction is refused and the enchant
    // stays where it was, rather than leaving the carrier for nowhere.
    const std::optional<int> into = world.items().firstFreeSlot(ItemContainer::Inventory);
    if (!into.has_value())
        return finishEnchant(world, *carrierId, EnchantResult::Failed);
    const std::optional<ItemId> out =
        world.bench().extract(*carrierId, static_cast<EnchantSlot>(which));
    if (!out.has_value())
        return finishEnchant(world, *carrierId, EnchantResult::Failed);
    world.items().place(ItemContainer::Inventory, *into, *out);
    return finishEnchant(world, *carrierId, EnchantResult::Applied);
}

// ---- runeLib.* ---------------------------------------------------------------

// The six rune slots, which is what makes GetSlotInfo answer at all: any other
// dress slot is not a rune slot, and the card's "nil в случае ошибок" is what
// asking about one gets.
[[nodiscard]] bool isRuneSlot(DressSlot slot) {
    switch (slot) {
        case DressSlot::OffensiveRune1:
        case DressSlot::OffensiveRune2:
        case DressSlot::OffensiveRune3:
        case DressSlot::DefensiveRune1:
        case DressSlot::DefensiveRune2:
        case DressSlot::DefensiveRune3:
            return true;
        default:
            return false;
    }
}

// The three slots of a kind open at different levels -- that is the whole point
// of the field, and giving them all one level would make an addon that greys out
// the locked ones grey out none. Spelled out per slot rather than looked up in a
// table by (slot - the first of its kind): that ordinal arithmetic was a claim
// about the ENUM's declaration order, and nothing here could check it.
[[nodiscard]] int runeUnlockLevel(DressSlot slot) {
    switch (slot) {
        case DressSlot::OffensiveRune1:
        case DressSlot::DefensiveRune1:
            return 1;
        case DressSlot::OffensiveRune2:
        case DressSlot::DefensiveRune2:
            return 30;
        case DressSlot::OffensiveRune3:
        case DressSlot::DefensiveRune3:
            return 60;
        default:
            return 0; // not a rune slot, and the reader below never asks for one
    }
}

int runeGetSlotInfo(lua_State* L) {
    const auto which = static_cast<std::size_t>(indexArgument(L, 1));
    if (which >= static_cast<std::size_t>(std::to_underlying(DressSlot::Undressable)))
        return 0;
    const auto slot = static_cast<DressSlot>(which);
    if (!isRuneSlot(slot))
        return 0;
    const bool offensive = slot == DressSlot::OffensiveRune1 ||
                           slot == DressSlot::OffensiveRune2 || slot == DressSlot::OffensiveRune3;
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(which));
    lua_setfield(L, -2, "dressSlot");
    lua_pushinteger(L, runeUnlockLevel(slot));
    lua_setfield(L, -2, "requiredLevel");
    lua_pushboolean(L, offensive ? 1 : 0);
    lua_setfield(L, -2, "isOffensive");
    return 1;
}

// "идентификатор предмета-образца" -- a SAMPLE, so an addon can ask itemLib for
// the name and icon of the two currencies rune-work is paid in. Samples are
// looked up by sysName, and a world holding neither answers nothing rather than
// an id for a thing that is not there.
int runeGetCommonInfo(lua_State* L) {
    const ItemWorld& items = worldOf(L).items();
    const std::optional<ItemId> dustId = items.idBySysName(QStringLiteral("Item_GoldDust"));
    const std::optional<ItemId> crumbId = items.idBySysName(QStringLiteral("Item_CrystalCrumb"));
    if (!dustId.has_value() || !crumbId.has_value())
        return 0;
    lua_newtable(L);
    pushObjectId(L, ObjectSubject{ItemRef{.item = *dustId}});
    lua_setfield(L, -2, "goldDust");
    pushObjectId(L, ObjectSubject{ItemRef{.item = *crumbId}});
    lua_setfield(L, -2, "crystalCrumb");
    return 1;
}

// "crystalCrumbBonus" shifts the split between the two currencies rather than
// the total: the example passes -5 and 3, so it is a dial the player turns, and
// a price that ignored it would make the whole panel inert.
struct RuneCost {
    std::int64_t dust{};
    std::int64_t crumb{};
};

[[nodiscard]] RuneCost runePrice(int bonus, int count) {
    constexpr int kDustPerRune = 250;
    constexpr int kCrumbPerRune = 10;
    const auto quantity = static_cast<std::int64_t>(std::max(1, count));
    const auto adjustment = std::clamp(bonus, -7, 7);
    return {.dust = (kDustPerRune - adjustment) * quantity,
            .crumb = (kCrumbPerRune + adjustment) * quantity};
}

int runeGetCombinePrice(lua_State* L) {
    const auto cost = runePrice(intArgumentOr(L, 2, 0), indexArgument(L, 3));
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(cost.dust));
    lua_setfield(L, -2, "goldDust");
    lua_pushnumber(L, static_cast<lua_Number>(cost.crumb));
    lua_setfield(L, -2, "crystalCrumb");
    return 1;
}

// Reserve all inputs and space for the result before changing any stack.
// The upgraded item is a template from the fixture, never the object itself.
[[nodiscard]] QString combineRunes(ItemWorld& items, ItemId runeId, ItemId toolId, int bonus,
                                   int count) {
    const auto* rune = items.find(runeId);
    const auto* tool = items.find(toolId);
    if (!rune || !rune->rune || !availableForCraft(items, runeId, 1))
        return QStringLiteral("ENUM_RuneOperationResult_ItemIsNotRune");
    if (!tool || !tool->runeCombiner.value_or(false) || !availableForCraft(items, toolId, 1))
        return QStringLiteral("ENUM_RuneOperationResult_ItemIsNotCombiner");
    if (rune->rune->upgradedItem.isEmpty())
        return QStringLiteral("ENUM_RuneOperationResult_NoHigherLevelRune");
    if (count < 1 || bonus < -7 || bonus > 7)
        return QStringLiteral("ENUM_RuneOperationResult_OperationFailed");

    constexpr auto bag = ItemContainer::Inventory;
    std::map<ItemId, int> consumed;
    const auto reserve = [&](const QString& name, std::int64_t needed) {
        for (const auto& [slot, id] : items.contentsOf(bag)) {
            const auto* stack = items.find(id);
            if (!stack || stack->sysName != name || !stack->enabled || stack->locked || slot < 0 ||
                slot >= items.sizeOf(bag) || stack->count <= 0 ||
                (name == rune->sysName && (stack->resourceId != rune->resourceId || !stack->rune ||
                                           stack->rune->level != rune->rune->level)))
                continue;
            const auto take =
                static_cast<int>(std::min<std::int64_t>(stack->count - consumed[id], needed));
            consumed[id] += take;
            needed -= take;
            if (needed == 0)
                return true;
        }
        return false;
    };
    if (!reserve(rune->sysName, 2LL * count))
        return QStringLiteral("ENUM_RuneOperationResult_NotEnoughRunes");
    const auto cost = runePrice(bonus, count);
    const auto* next = items.findBySysName(rune->rune->upgradedItem);
    if (!next || !next->rune || next->rune->level != 1LL + rune->rune->level ||
        !reserve(QStringLiteral("Item_GoldDust"), cost.dust) ||
        !reserve(QStringLiteral("Item_CrystalCrumb"), cost.crumb))
        return QStringLiteral("ENUM_RuneOperationResult_OperationFailed");

    if (!withinOwnershipLimit(items, *next, count))
        return QStringLiteral("ENUM_RuneOperationResult_OperationFailed");
    // Prefer the slot freed by the source runes. Otherwise the ordinary
    // inventory planner can top up compatible stacks, even in a full bag.
    std::optional<int> destination;
    if (consumed.contains(runeId) && consumed.at(runeId) == rune->count &&
        count <= next->stackLimit)
        destination = items.placementOf(runeId)->slot;
    const auto plan = allocateInventory(items, *next, count, destination, consumed);
    if (plan.empty())
        return QStringLiteral("ENUM_RuneOperationResult_NoFreeSpace");
    applyInventoryPlan(items, consumed, *next, plan);
    return QStringLiteral("ENUM_RuneOperationResult_OperationSuccess");
}

int runeCombine(lua_State* L) {
    const auto rune = objectIdItemAt(L, 1);
    const auto tool = objectIdItemAt(L, 2);
    auto& world = worldOf(L);
    const auto result = !rune   ? QStringLiteral("ENUM_RuneOperationResult_ItemIsNotRune")
                        : !tool ? QStringLiteral("ENUM_RuneOperationResult_ItemIsNotCombiner")
                                : combineRunes(world.items(), *rune, *tool, intArgumentOr(L, 3, 0),
                                               intArgumentOr(L, 4, 1));
    if (result == u"ENUM_RuneOperationResult_OperationSuccess")
        world.announceItems("EVENT_INVENTORY_CHANGED");
    world.fireEvent("EVENT_RUNE_OPERATION_RESULT",
                    EventPayload{}.set("sysResult", Ascii{.text = result}));
    return 0;
}

// ---- customizationLib.* ------------------------------------------------------

int customizationIsActive(lua_State* L) {
    lua_pushboolean(L, benchOf(L).customizing() ? 1 : 0);
    return 1;
}

// "если сейчас главный игрок настраивает слот" -- so the whole record is absent
// when nobody is, rather than a record full of nils.
int customizationGetActiveSlotInfo(lua_State* L) {
    const EnchantWorld& bench = benchOf(L);
    const std::optional<DressSlot> slot = bench.activeSlot();
    if (!slot.has_value())
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*slot)));
    lua_setfield(L, -2, "slot");
    lua_pushstring(L, enumName(kDressSlotNames, *slot));
    lua_setfield(L, -2, "sysSlot");
    // "itemId: ObjectId or nil - идентификатор предмета, если он есть в слоте".
    if (const std::optional<ItemId> item = bench.activeItem()) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
        lua_setfield(L, -2, "itemId");
    }
    // beastType/sysBeastType are for a personal adventure's slot, and this world
    // has no adventure to be in one -- the card makes them conditional, not
    // optional, so absent is the answer rather than a zero.
    return 1;
}

int customizationInstallItem(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    if (id.has_value() && worldOf(L).bench().install(*id))
        worldOf(L).fireEvent("EVENT_CUSTOMIZATION_ACTIVE_SLOT_CONTENT_CHANGED");
    return 0;
}

int customizationUninstallItem(lua_State* L) {
    if (worldOf(L).bench().uninstall())
        worldOf(L).fireEvent("EVENT_CUSTOMIZATION_ACTIVE_SLOT_CONTENT_CHANGED");
    return 0;
}

} // namespace

void installEnchantLibraries(LuaVm& vm) {
    // The numeric form of ENUM_EnchantSlot_*, declared because this file reports
    // it: GetEnchantSlot hands one back and GetItemSlots keys a table by it.
    for (const auto& [at, name] : std::views::enumerate(kEnchantSlotNames))
        vm.declareGlobal(name, [at](lua_State* state) {
            lua_pushinteger(state, static_cast<lua_Integer>(at));
        });

    installLibrary(vm.state(), "enchant",
                   {{"IsEnchant", enchantIsEnchant},
                    {"CanInsertEnchants", enchantCanInsertEnchants},
                    {"CanInsertEnchant", enchantCanInsertEnchant},
                    {"GetEnchantSlot", enchantGetEnchantSlot},
                    {"GetCompatibleQualities", enchantGetCompatibleQualities},
                    {"GetEnchants", enchantGetEnchants},
                    {"GetItemSlots", enchantGetItemSlots},
                    {"GetItemSlotsInfo", enchantGetItemSlotsInfo},
                    {"EnchantInsert", enchantInsert},
                    {"EnchantExtract", enchantExtract}});

    installLibrary(vm.state(), "runeLib",
                   {{"GetSlotInfo", runeGetSlotInfo},
                    {"GetCommonInfo", runeGetCommonInfo},
                    {"GetCombinePrice", runeGetCombinePrice},
                    {"Combine", runeCombine}});

    installLibrary(vm.state(), "customizationLib",
                   {{"IsActive", customizationIsActive},
                    {"GetActiveSlotInfo", customizationGetActiveSlotInfo},
                    {"InstallItem", customizationInstallItem},
                    {"UninstallItem", customizationUninstallItem}});
}

} // namespace aoui::emu
