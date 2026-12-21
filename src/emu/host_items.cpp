#include "emu/host_items.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_sheet.h"
#include "emu/host_world.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/valued_text.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_sheet.h"
#include "emu/wstring.h"

namespace aoui::emu {

bool withinOwnershipLimit(const ItemWorld& items, const FixtureItem& item, std::int64_t incoming) {
    if (item.ownershipLimit <= 0)
        return true;
    const auto same = [&item](const FixtureItem& held) {
        return held.resourceId == item.resourceId;
    };
    using enum ItemContainer;
    std::int64_t remaining = item.ownershipLimit;
    for (const auto container : {Inventory, Equipment, Deposite})
        remaining -= items.countMatching(container, same);
    return incoming <= remaining;
}

bool stackable(const FixtureItem& held, const FixtureItem& incoming, int remaining) {
    return held.enabled && !held.locked && remaining > 0 && remaining < held.stackLimit &&
           held.resourceId == incoming.resourceId && held.sysName == incoming.sysName &&
           held.binding == incoming.binding && held.bound == incoming.bound &&
           held.cursed == incoming.cursed && held.tradable == incoming.tradable &&
           held.quality == incoming.quality && held.level == incoming.level &&
           held.metaConverted == incoming.metaConverted &&
           held.kinds.copied == incoming.kinds.copied && held.stackLimit == incoming.stackLimit &&
           held.sellPrice == incoming.sellPrice && held.chargesCount == incoming.chargesCount &&
           held.ownershipLimit == incoming.ownershipLimit &&
           held.temporaryRemainingMs == incoming.temporaryRemainingMs;
}

// Check every destination before debiting anything. An explicit slot must
// accept the entire request, whereas Buy may fill several incomplete stacks.
std::vector<InventoryAllocation> allocateInventory(const ItemWorld& items,
                                                   const FixtureItem& incoming, int count,
                                                   std::optional<int> destination,
                                                   const std::map<ItemId, int>& costs) {
    using enum ItemContainer;
    if (count <= 0 || incoming.stackLimit <= 0)
        return {};
    const auto remainder = [&](ItemId id, const FixtureItem& item) {
        const auto cost = costs.find(id);
        return cost == costs.end() ? item.count : item.count - cost->second;
    };
    const auto size = items.sizeOf(Inventory);
    if (destination && (*destination < 0 || *destination >= size))
        return {};
    std::vector<InventoryAllocation> plan;
    const auto allocate = [&](int slot, int space) {
        const int portion = std::min(count, space);
        plan.push_back({.slot = slot, .count = portion});
        count -= portion;
    };
    for (const auto& [slot, id] : items.contentsOf(Inventory)) {
        if (slot < 0 || slot >= size || (destination && *destination != slot))
            continue;
        if (const auto* item = items.find(id)) {
            const int left = remainder(id, *item);
            if (stackable(*item, incoming, left))
                allocate(slot, item->stackLimit - left);
        }
        if (count == 0)
            return plan;
    }
    // A forged container size and quantity must not materialize billions of
    // item objects in a single Lua call, even when the price is zero.
    constexpr int kMaxNewStacks = 4096;
    if (count > static_cast<std::int64_t>(incoming.stackLimit) * kMaxNewStacks)
        return {};
    const int end = destination ? *destination + 1 : size;
    for (int slot = destination.value_or(0); slot < end; ++slot) {
        const auto id = items.at(Inventory, slot);
        if (!id || (costs.contains(*id) && remainder(*id, *items.find(*id)) == 0))
            allocate(slot, incoming.stackLimit);
        if (count == 0)
            return plan;
    }
    return {};
}

bool availableForCraft(const ItemWorld& items, ItemId id, int quantity) {
    const auto placement = items.placementOf(id);
    const auto* item = items.find(id);
    return placement && placement->container == ItemContainer::Inventory && placement->slot &&
           *placement->slot >= 0 && *placement->slot < items.sizeOf(ItemContainer::Inventory) &&
           item != nullptr && item->enabled && !item->locked && quantity > 0 &&
           item->count >= quantity;
}

std::optional<ItemId> WorldHost::craftSample(const QString& sysName) const {
    const auto sample = craftSamples_.find(sysName);
    if (sample == craftSamples_.end())
        return std::nullopt;
    return sample->second;
}

std::optional<ItemId> WorldHost::inventoryItem(const QString& sysName) const {
    if (!sysName.isEmpty()) {
        for (const auto& [slot, id] : items_.contentsOf(ItemContainer::Inventory)) {
            const auto* item = items_.find(id);
            if (item && item->sysName == sysName && availableForCraft(items_, id, 1))
                return id;
        }
    }
    return std::nullopt;
}

// Recheck identities at collection time. An addon may have moved, split or sold
// a stack since it was selected. Neither the catalogue nor the journal owns it.
std::vector<InventoryAllocation> planCraftDelivery(const WorldHost& world,
                                                   const std::map<ItemId, int>& costs,
                                                   ItemId product, int quantity) {
    const auto& items = world.items();
    const auto* sample = items.find(product);
    if (!sample || world.craftSample(sample->sysName) != product || costs.empty() || quantity <= 0)
        return {};
    std::int64_t delta = quantity;
    for (const auto& [id, count] : costs) {
        if (!availableForCraft(items, id, count))
            return {};
        if (items.find(id)->resourceId == sample->resourceId)
            delta -= count;
    }
    if (!withinOwnershipLimit(items, *sample, delta))
        return {};
    return allocateInventory(items, *sample, quantity, std::nullopt, costs);
}

void applyInventoryPlan(ItemWorld& items, const std::map<ItemId, int>& costs, FixtureItem output,
                        std::span<const InventoryAllocation> plan) {
    using enum ItemContainer;
    // No calls to Lua until the caller has also committed the profession state.
    for (const auto& [id, count] : costs) {
        auto* held = items.find(id);
        held->count -= count;
        if (held->count == 0)
            items.detach(id);
    }
    for (const auto& part : plan) {
        if (const auto existing = items.at(Inventory, part.slot)) {
            items.find(*existing)->count += part.count;
        } else {
            output.count = part.count;
            items.place(Inventory, part.slot, items.addLoose(output));
        }
    }
}

bool WorldHost::completeCraft(const std::map<ItemId, int>& costs, ItemId product, int quantity) {
    const auto plan = planCraftDelivery(*this, costs, product, quantity);
    if (plan.empty())
        return false;

    applyInventoryPlan(items_, costs, *items_.find(product), plan);
    return true;
}

namespace {

// The item an ObjectId argument names, or null when the value is not an item id
// or names an item this world does not have. Everything in itemLib starts here.
[[nodiscard]] const FixtureItem* itemAt(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    return id.has_value() ? worldOf(L).items().find(*id) : nullptr;
}

// A container argument, checked against the family this file declares. Anything
// outside it is not a container, which the client answers by having nothing
// there rather than by raising.
[[nodiscard]] std::optional<ItemContainer> containerAt(lua_State* L, int at) {
    const int value = indexArgument(L, at);
    if (value < 0 || std::cmp_greater_equal(value, kItemContainerNames.size()))
        return std::nullopt;
    return static_cast<ItemContainer>(value);
}

[[nodiscard]] std::optional<DressSlot> dressSlotAt(lua_State* L, int at) {
    const int value = indexArgument(L, at);
    // "0..DRESS_SLOT_UNDRESSABLE - 1": the boundary is the count, so it is not
    // itself a place anything is worn.
    if (value < 0 || value >= static_cast<int>(DressSlot::Undressable))
        return std::nullopt;
    return static_cast<DressSlot>(value);
}

// ---- itemLib.* --------------------------------------------------------------

// The thirty "is it / can it" questions, bound one line each.
//
// A template over a pointer-to-member rather than a runtime table of {name,
// offset}: each instantiation gets its own address, so the coverage counter can
// still tell thirty real bindings from thirty no-ops, a breakpoint lands on the
// one that is wrong, and a traceback names it. A shared dispatcher would answer
// all thirty from one function and cost all three.
//
// CanActivateForUse* returns nil for a missing item. Other predicates return false.
enum class MissingItem : std::uint8_t { False, Nil };
template <bool FixtureItemKinds::* Flag, MissingItem Missing = MissingItem::False>
int itemKind(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (Missing == MissingItem::Nil && item == nullptr)
        lua_pushnil(L);
    else
        lua_pushboolean(L, item != nullptr && item->kinds.*Flag ? 1 : 0);
    return 1;
}

// "Проверяет, есть ли предмет с таким itemId."
int itemIsItem(lua_State* L) {
    lua_pushboolean(L, itemAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// "Возвращает название предмета."
int itemGetName(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    pushWString(L, item->name);
    return 1;
}

// "В случае ошибки не возвращает ничего. В случае успеха возвращает два
// значения" -- the level and the forceShowLevel flag, in that order.
int itemGetLevel(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_pushinteger(L, item->level);
    lua_pushboolean(L, item->forceShowLevel ? 1 : 0);
    return 2;
}

int itemIsCursed(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_pushboolean(L, item != nullptr && item->cursed ? 1 : 0);
    return 1;
}

int itemCanTrade(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    // An item that does not exist cannot be handed over either, so false rather
    // than nil: the caller's question has an answer.
    lua_pushboolean(L, item != nullptr && item->tradable && !item->bound ? 1 : 0);
    return 1;
}

int itemGetQuality(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(item->quality)));
    lua_setfield(L, -2, "quality");
    lua_pushboolean(L, item->needVisualizeQuality ? 1 : 0);
    lua_setfield(L, -2, "isNeedVisualize");
    lua_pushboolean(L, item->cursed ? 1 : 0);
    lua_setfield(L, -2, "isCursed");
    lua_pushboolean(L, item->hasSetBonus ? 1 : 0);
    lua_setfield(L, -2, "hasSetBonus");
    return 1;
}

int itemGetStackInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, item->count);
    lua_setfield(L, -2, "count");
    lua_pushinteger(L, item->stackLimit);
    lua_setfield(L, -2, "limit");
    return 1;
}

int itemGetBindingInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, item->bound ? 1 : 0);
    lua_setfield(L, -2, "isBound");
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(item->binding)));
    lua_setfield(L, -2, "binding");
    // "guildBound: ... or nil" and "bindDescription: WString or nil": nothing in
    // this world is bound to a guild, and "or nil" means the key is absent.
    return 1;
}

// "если предмет временный... то таблица" -- and nothing at all when it is not,
// which is what the addons branch on.
int itemGetTemporaryInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->temporaryDurationMs <= 0)
        return 0;
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(item->temporaryDurationMs));
    lua_setfield(L, -2, "durationMs");
    lua_pushnumber(L, static_cast<lua_Number>(item->temporaryRemainingMs));
    lua_setfield(L, -2, "remainingMs");
    // "expireItem: ObjectId or nil" -- nothing here turns into anything else.
    return 1;
}

// "Возвращает ItemId (ResourceId) ресурса предмета... можно сравнивать с
// другими ItemId". Two stacks of one thing therefore answer with the SAME
// resource, which is the whole point of the call.
void pushItemResourceId(lua_State* L, const FixtureItem& item) {
    pushResourceId(L, ResourceKind::Item,
                   worldOf(L).resources().intern(ResourceKind::Item, item.resourceId,
                                                 ResourceInfo{.name = item.name,
                                                              .sysName = item.sysName,
                                                              .description = item.description,
                                                              .intId = item.resourceIntId}));
}

int itemGetResourceId(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    pushItemResourceId(L, *item);
    return 1;
}

// "ItemClassId или nil" -- an item whose fixture says nothing about its class
// has none, rather than one called "".
int itemGetClass(lua_State* L) {
    WorldHost& world = worldOf(L);
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->itemClassSysName.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::ItemClass,
                   world.resources().intern(ResourceKind::ItemClass, item->itemClassSysName,
                                            ResourceInfo{.name = item->itemClassName,
                                                         .sysName = item->itemClassSysName}));
    return 1;
}

// "Получить информацию о классе предмета по идентификатору класса предмета" --
// name, sysName and a debug path. It is a separate call from ResourceId:GetInfo
// because the docs make it one, and the two answer different shapes.
int itemGetClassInfo(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::ItemClass);
    if (info == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, info->name);
    lua_setfield(L, -2, "name");
    if (!info->sysName.isEmpty()) {
        pushLuaText(L, info->sysName);
        lua_setfield(L, -2, "sysName");
    }
    return 1;
}

// The whole card. Every key the docs name that this world has an answer for;
// the ones it does not (the glossary source, the debug path) are absent rather
// than empty, which is what "or nil" asks for. The icon -- "icon: TextureId,
// доступно только в UI" -- is there when the fixture says where the picture
// lives: it is a game resource, never the addon's.
int itemGetItemInfo(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    const FixtureItem* const item = id.has_value() ? worldOf(L).items().find(*id) : nullptr;
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
    lua_setfield(L, -2, "id");
    pushWString(L, item->name);
    lua_setfield(L, -2, "name");
    pushLuaText(L, item->sysName);
    lua_setfield(L, -2, "sysName");
    if (!item->imageRef.isEmpty()) {
        pushGameTextureId(L, item->sysName.toStdString(), item->imageRef.toStdString());
        lua_setfield(L, -2, "icon");
    }
    lua_pushinteger(L, static_cast<lua_Integer>(
                           std::to_underlying(item->dressSlot.value_or(DressSlot::Undressable))));
    lua_setfield(L, -2, "dressSlot");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"level", item->level}, {"requiredLevel", item->requiredLevel}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"forceShowLevel", item->forceShowLevel},
             {"isRitual", item->kinds.ritual},
             {"isDoubleHands", false}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    // "description: ValuedText or nil - описание с подставленными текущими
    // значениями параметров".
    //
    // Two things about this field cost a published bag list a run each. It is a
    // ValuedText and not a WString -- a caller does
    // `info.description:ToWString()`, which a WString has no method for -- and
    // it is ALWAYS THERE: every item resource in the game carries a description,
    // so "or nil" describes a state the client does not actually produce, and an
    // absent key here would invent a failure that cannot happen in the game. An
    // item the fixture says nothing about gets an empty one.
    pushPlainValuedText(L, item->description);
    lua_setfield(L, -2, "description");
    return 1;
}

int itemGetRequiredLevel(lua_State* L) {
    const auto* item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_pushinteger(L, item->requiredLevel);
    return 1;
}

int itemGetDescription(lua_State* L) {
    const auto* item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    pushPlainValuedText(L, item->description);
    lua_setfield(L, -2, "description");
    if (!item->shortDescription.isEmpty()) {
        pushPlainValuedText(L, item->shortDescription);
        lua_setfield(L, -2, "shortDescription");
    }
    return 1;
}

int itemGetSysName(lua_State* L) {
    const auto* item = itemAt(L, 1);
    if (item == nullptr || item->sysName.isEmpty())
        return 0;
    pushLuaText(L, item->sysName);
    return 1;
}

int itemGetIcon(lua_State* L) {
    const auto* item = itemAt(L, 1);
    if (item == nullptr || item->imageRef.isEmpty())
        return 0;
    pushGameTextureId(L, item->sysName.toStdString(), item->imageRef.toStdString());
    return 1;
}

int itemGetSlotFullInfo(lua_State* L) {
    const auto* item = itemAt(L, 1);
    lua_newtable(L);
    lua_pushboolean(L, item == nullptr || item->enabled ? 1 : 0);
    lua_setfield(L, -2, "enabled");
    if (item == nullptr) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "isEmpty");
        return 1;
    }
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "id");
    pushItemResourceId(L, *item);
    lua_setfield(L, -2, "resourceId");
    if (itemGetIcon(L) != 0)
        lua_setfield(L, -2, "texture");
    if (item->needVisualizeQuality && itemGetQuality(L) != 0)
        lua_setfield(L, -2, "quality");
    for (const auto& [key, text] :
         {std::pair{"sysName", &item->sysName}, {"categorySysName", &item->category},
          {"sysTLIcon", &item->sysTLIcon}, {"sysBRIcon", &item->sysBRIcon}}) {
        if (!text->isEmpty()) {
            pushLuaText(L, *text);
            lua_setfield(L, -2, key);
        }
    }
    if (item->forceShowLevel) {
        lua_pushinteger(L, item->level);
        lua_setfield(L, -2, "level");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
         {"stackCount", item->count > 1 ? item->count : 0}, {"chargesCount", item->chargesCount},
         {"cooldown", item->stateCooldownMs > 0 ? item->stateCooldownMs : item->cooldownMs},
         {"duration", item->stateCooldownMs > 0 ? 0 : item->durationMs}}) {
        if (value > 0) {
            lua_pushnumber(L, static_cast<lua_Number>(value));
            lua_setfield(L, -2, key);
        }
    }
    for (const auto& [key, flag] :
         {std::pair{"prepared", item->prepared}, {"autocast", item->autocast},
          {"autocastEffect", item->autocastEffect},
          {"locked", item->kinds.needCheckPredicates && item->locked}}) {
        if (flag) {
            lua_pushboolean(L, 1);
            lua_setfield(L, -2, key);
        }
    }
    return 1;
}

// ---- the catalogue an item is filed under -----------------------------------

// The category `sysName` names, or null when the fixture never wrote one.
[[nodiscard]] const FixtureItemCategory* categoryNamed(lua_State* L, const QString& sysName) {
    if (sysName.isEmpty())
        return nullptr;
    for (const FixtureItemCategory& one : worldOf(L).settings().itemCategories)
        if (one.sysName == sysName)
            return &one;
    return nullptr;
}

// A category's id. Interned like every other resource, so that the id handed
// out by GetCategory is the SAME userdata a caller uses as a table key.
void pushCategoryId(lua_State* L, const FixtureItemCategory& category) {
    pushResourceId(L, ResourceKind::ItemCategory,
                   worldOf(L).resources().intern(
                       ResourceKind::ItemCategory, category.sysName,
                       ResourceInfo{.name = category.name, .sysName = category.sysName}));
}

[[nodiscard]] const FixtureZodiacSign* zodiacNamed(lua_State* L, const QString& sysName) {
    if (sysName.isEmpty())
        return nullptr;
    for (const FixtureZodiacSign& one : worldOf(L).settings().zodiacSigns)
        if (one.sysName == sysName)
            return &one;
    return nullptr;
}

void pushZodiacId(lua_State* L, const FixtureZodiacSign& sign) {
    pushResourceId(L, ResourceKind::ZodiacSign,
                   worldOf(L).resources().intern(
                       ResourceKind::ZodiacSign, sign.sysName,
                       ResourceInfo{.name = sign.name, .sysName = sign.sysName,
                                    .description = sign.description}));
}

// "Возвращает id категории, к которой относится предмет."
int itemGetCategory(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    const FixtureItemCategory* const category = categoryNamed(L, item->category);
    if (category == nullptr)
        return 0; // "ItemCategoryId или nil" -- most of a bag is filed nowhere
    pushCategoryId(L, *category);
    return 1;
}

int itemGetCategoryInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::ItemCategory);
    const FixtureItemCategory* const category =
        asked == nullptr ? nullptr : categoryNamed(L, asked->sysName);
    if (category == nullptr)
        return 0;
    lua_newtable(L);
    // "sysName ... nil если отсутствует" -- and it never is here: a category the
    // fixture could not name is not in the catalogue at all.
    pushLuaText(L, category->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, category->name);
    lua_setfield(L, -2, "name");
    // "root: boolean - true, если у подкатегории есть дочерние категории" --
    // derived from the catalogue rather than stored, so a category cannot claim
    // children the fixture never gave it.
    const std::vector<FixtureItemCategory>& all = worldOf(L).settings().itemCategories;
    lua_pushboolean(L, std::ranges::any_of(all,
                                           [category](const FixtureItemCategory& one) {
                                               return one.parent == category->sysName;
                                           })
                           ? 1
                           : 0);
    lua_setfield(L, -2, "root");
    if (const FixtureItemCategory* const parent = categoryNamed(L, category->parent);
        parent != nullptr) {
        pushCategoryId(L, *parent);
        lua_setfield(L, -2, "rootId");
    }
    lua_pushboolean(L, category->showAuction ? 1 : 0);
    lua_setfield(L, -2, "showAuction");
    return 1;
}

// The two walks of the tree. One template, because they differ only in which
// categories they take: the roots have no parent, and a root's children name it.
enum class CategoryLevel : std::uint8_t { Roots, Children };

template <CategoryLevel Level>
int itemCategories(lua_State* L) {
    // A child list is asked for the category named by argument 1; the root
    // list is under nothing and never asks. An id that names no category is
    // answered with the empty table, which is what the client answers.
    const ResourceInfo* const asked = Level == CategoryLevel::Children
                                          ? resourceIdAt(L, 1, ResourceKind::ItemCategory)
                                          : nullptr;
    if (Level == CategoryLevel::Children && asked == nullptr) {
        lua_newtable(L);
        return 1;
    }
    const QString parent = asked != nullptr ? asked->sysName : QString();
    lua_newtable(L);
    int at = 0;
    for (const FixtureItemCategory& one : worldOf(L).settings().itemCategories) {
        // A category whose parent is not in the catalogue is a root, which is
        // what the client reports for one whose parent it was never told about.
        const bool root = categoryNamed(L, one.parent) == nullptr;
        if constexpr (Level == CategoryLevel::Roots) {
            if (!root)
                continue;
        } else {
            if (root || one.parent != parent)
                continue;
        }
        pushCategoryId(L, one);
        lua_rawseti(L, -2, at++); // "индексированная с 0"
    }
    return 1;
}

// ---- what one item gives ----------------------------------------------------

// The enum global selects the numeric index, while sysName is its text
// representation (RESISTANCE_ELEMENTAL maps to ENUM_EELEMENTAL).
void pushStatsByConstant(lua_State* L, const std::vector<std::pair<QString, FixtureStat>>& stats,
                         std::span<const char* const> names, std::span<const char* const> labels) {
    lua_newtable(L);
    for (const auto& [key, stat] : stats) {
        for (const auto& [name, label] : std::views::zip(names, labels)) {
            if (key != QString::fromLatin1(name))
                continue;
            lua_getglobal(L, name);
            if (lua_isnumber(L, -1) == 0) {
                lua_pop(L, 1);
                break;
            }
            auto entry = stat;
            entry.sysName = QString::fromLatin1(label);
            pushInnateStat(L, entry);
            lua_rawset(L, -3);
            break;
        }
    }
}

void pushSpecialBonus(lua_State* L, const QString& name, const FixtureStat& stat) {
    const auto& sheet = worldOf(L).sheet().sheet().special;
    const auto match = std::ranges::find(sheet, name, &FixtureStat::sysName);
    const auto& info = match == sheet.end() ? stat : *match;
    lua_newtable(L);
    pushResourceId(L, ResourceKind::SpecialStat,
                   worldOf(L).resources().intern(ResourceKind::SpecialStat, name,
                                                 ResourceInfo{.name = name, .sysName = name}));
    lua_setfield(L, -2, "id");
    const auto& label = info.name.isEmpty() ? name : info.name;
    pushWString(L, label);
    lua_setfield(L, -2, "name");
    pushWString(L, info.tooltipName.isEmpty() ? label : info.tooltipName);
    lua_setfield(L, -2, "tooltipName");
    pushWString(L, stat.description.isEmpty() ? info.description : stat.description);
    lua_setfield(L, -2, "shortDescription");
    lua_pushnumber(L, stat.base + stat.enchants);
    lua_setfield(L, -2, "value");
    // Old item-only fixtures omit metadata. Match the first enumerator
    // when neither source specifies a class, and never resolve an arbitrary global.
    const auto& type = info.type.isEmpty() ? stat.type : info.type;
    const auto kind = std::ranges::find_if(kSpecialStatTypeNames, [&](const char* entry) {
        return type == QString::fromLatin1(entry);
    });
    lua_getglobal(L, kind == kSpecialStatTypeNames.end() ? kSpecialStatTypeNames.front() : *kind);
    lua_setfield(L, -2, "type");
}

using ItemStats = std::vector<std::pair<QString, FixtureStat>>;

void addStats(ItemStats& target, const ItemStats& source) {
    for (const auto& entry : source) {
        const auto existing = std::ranges::find(target, entry.first, &ItemStats::value_type::first);
        if (existing == target.end()) {
            target.push_back(entry);
            continue;
        }
        existing->second.base += entry.second.base;
        existing->second.enchants += entry.second.enchants;
        existing->second.cursed |= entry.second.cursed;
    }
}

} // namespace

void addItemBonus(FixtureItemBonus& total, const FixtureItemBonus& bonus) {
    addStats(total.innate, bonus.innate);
    addStats(total.resistances, bonus.resistances);
    addStats(total.special, bonus.special);
    for (const auto field :
         {&FixtureItemBonus::power, &FixtureItemBonus::stamina, &FixtureItemBonus::wisdom,
          &FixtureItemBonus::minDamage, &FixtureItemBonus::maxDamage, &FixtureItemBonus::spellPower,
          &FixtureItemBonus::minSpellPower, &FixtureItemBonus::maxSpellPower}) {
        (total.*field).base += (bonus.*field).base;
        (total.*field).enchants += (bonus.*field).enchants;
        (total.*field).cursed |= (bonus.*field).cursed;
    }
    total.weaponSpeed += bonus.weaponSpeed;
    total.summonedDps |= bonus.summonedDps;
    total.hideDps |= bonus.hideDps;
}

void pushItemBonus(lua_State* L, const FixtureItemBonus& bonus) {
    lua_newtable(L);
    pushStatsByConstant(L, bonus.innate, kInnateStatNames, kInnateStatNames);
    lua_setfield(L, -2, "innateStats");
    pushStatsByConstant(L, bonus.resistances, kResistanceNames, kResistanceSysNames);
    lua_setfield(L, -2, "resistances");
    lua_newtable(L);
    int index = 0;
    for (const auto& [name, stat] : bonus.special) {
        pushSpecialBonus(L, name, stat);
        lua_rawseti(L, -2, ++index);
    }
    lua_setfield(L, -2, "specStats");
    lua_newtable(L);
    for (const auto& [key, field] :
         std::initializer_list<std::pair<const char*, const FixtureStat FixtureItemBonus::*>>{
             {"power", &FixtureItemBonus::power},
             {"stamina", &FixtureItemBonus::stamina},
             {"wisdom", &FixtureItemBonus::wisdom},
             {"minDamage", &FixtureItemBonus::minDamage},
             {"maxDamage", &FixtureItemBonus::maxDamage},
             {"spellPower", &FixtureItemBonus::spellPower},
             {"minSpellPower", &FixtureItemBonus::minSpellPower},
             {"maxSpellPower", &FixtureItemBonus::maxSpellPower}}) {
        pushInnateStat(L, bonus.*field);
        lua_setfield(L, -2, key);
    }
    // The three that are not records, in the same table beside them. The two
    // misspellings are the CONTRACT and not typos of ours: the card writes
    // `summondDps` and `hideDPS`, and a caller reads what the client sends.
    lua_pushnumber(L, bonus.weaponSpeed);
    lua_setfield(L, -2, "weaponSpeed");
    lua_pushboolean(L, bonus.summonedDps ? 1 : 0);
    lua_setfield(L, -2, "summondDps");
    lua_pushboolean(L, bonus.hideDps ? 1 : 0);
    lua_setfield(L, -2, "hideDPS");
    lua_setfield(L, -2, "miscStats");
}

std::optional<ItemId> equipmentItem(WorldHost& world, SlotId wearer, ItemContainer container,
                                    DressSlot slot) {
    if (wearer == world.roster().avatarId())
        return world.items().worn(container, slot);
    const auto* target = world.roster().find(wearer);
    if (world.inspecting() != wearer || target == nullptr || target->unit.name.isEmpty())
        return std::nullopt;
    return world.items().worn(container, slot, target->unit.name);
}

namespace {

int itemGetBonus(lua_State* L) {
    if (const auto* item = itemAt(L, 1))
        pushItemBonus(L, item->bonus);
    else
        lua_pushnil(L);
    return 1;
}

// "информация о бонусе к определённой группе заклинаний" -- and to NO group,
// which is the relic bonus the stock GetRelicItemBonus looks for by finding the
// entry whose actionGroupId is nil.
int itemGetActionGroupsInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->actionGroups.empty())
        return 0; // "nil в случае отсутствия информации"
    lua_newtable(L);
    int at = 0;
    for (const FixtureItemActionGroup& group : item->actionGroups) {
        lua_newtable(L);
        if (!group.actionGroup.isEmpty()) {
            pushResourceId(L, ResourceKind::ActionGroup,
                           worldOf(L).resources().intern(
                               ResourceKind::ActionGroup, group.actionGroup,
                               ResourceInfo{.name = group.actionGroup,
                                            .sysName = group.actionGroup}));
            lua_setfield(L, -2, "actionGroupId");
        }
        lua_newtable(L);
        for (const auto& [stat, value] : group.statBonuses) {
            lua_getglobal(L, stat.toUtf8().constData());
            if (lua_isnumber(L, -1) == 0) {
                lua_pop(L, 1);
                continue;
            }
            lua_pushnumber(L, value);
            lua_rawset(L, -3);
        }
        lua_setfield(L, -2, "statBonuses");
        lua_rawseti(L, -2, at++); // "индексирован от 0"
    }
    return 1;
}

// "список бюджетов, ключом является ENUM_FloatingBudgetType".
int itemGetBudgets(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->budgets.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [name, value] : item->budgets) {
        lua_getglobal(L, name.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushnumber(L, value);
        lua_rawset(L, -3);
    }
    return 1;
}

// "Возвращает список слотов в которые можно одеть предмет."
int itemGetCompatibleSlots(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_newtable(L);
    if (item == nullptr)
        return 1; // "Если предмет одеть нельзя - список пуст"
    int at = 0;
    for (const QString& slot : item->compatibleSlots) {
        const std::optional<DressSlot> which = memberFromName<DressSlot>(kDressSlotNames, slot);
        if (!which.has_value())
            continue;
        lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*which)));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- the set bonuses --------------------------------------------------------

[[nodiscard]] const FixtureSetBonus* setBonusNamed(lua_State* L, const QString& sysName) {
    if (sysName.isEmpty())
        return nullptr;
    for (const FixtureSetBonus& one : worldOf(L).settings().setBonuses)
        if (one.sysName == sysName)
            return &one;
    return nullptr;
}

// The four fields a set bonus is described by, written into the table on the
// stack. Shared, because GetSetBonusInfo and GetSetBonusRoot describe the same
// bonus and the card for each lists the same four.
void pushSetBonusFields(lua_State* L, const FixtureSetBonus& bonus) {
    pushWString(L, bonus.name);
    lua_setfield(L, -2, "name");
    pushPlainValuedText(L, bonus.description);
    lua_setfield(L, -2, "description");
    pushWString(L, bonus.loreDescription);
    lua_setfield(L, -2, "loreDescription");
    if (!bonus.sourceGlossary.isEmpty()) {
        pushResourceId(L, ResourceKind::Glossary,
                       worldOf(L).resources().intern(
                           ResourceKind::Glossary, bonus.sourceGlossary,
                           ResourceInfo{.name = bonus.sourceGlossary,
                                        .sysName = bonus.sourceGlossary}));
        lua_setfield(L, -2, "sourceDescription");
    }
}

int itemGetSetBonusInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0; // "nil: если неверный itemId"
    lua_newtable(L);
    const FixtureSetBonus* const bonus = setBonusNamed(L, item->setBonus);
    // "hasSetBonus" is the answer whether or not there is a bonus behind it,
    // and the other four are absent when there is none -- "или nil если у
    // предмета нету сетового бонуса", four times over.
    lua_pushboolean(L, bonus != nullptr ? 1 : 0);
    lua_setfield(L, -2, "hasSetBonus");
    if (bonus != nullptr)
        pushSetBonusFields(L, *bonus);
    return 1;
}

// "Возвращает информацию о всех доступных в игре сетовых бонусах."
int itemGetSetBonusRoot(lua_State* L) {
    const std::vector<FixtureSetBonus>& all = worldOf(L).settings().setBonuses;
    if (all.empty())
        return 0;
    lua_newtable(L);
    // "список индексированный с 1" -- one of the few in this API that is, and
    // the card's own example walks it with ipairs, which would see nothing of a
    // list that started at zero.
    int at = 1;
    for (const FixtureSetBonus& bonus : all) {
        lua_newtable(L);
        pushSetBonusFields(L, bonus);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- what an item says beyond its own card ----------------------------------

int itemGetExtraDescs(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_newtable(L);
    if (item == nullptr)
        return 1;
    int at = 0;
    for (const FixtureItemExtraDesc& desc : item->extraDescs) {
        pushPlainValuedText(L, desc.text);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// The ratings that go WITH those lines, entry for entry.
//
// The two lists are paired by position -- "список рейтингов, соответствующих
// дополнительным строкам" -- so this one is as long as that one even where a
// line quotes no numbers: an empty table at index i still says "line i has
// none", where a shorter list would silently renumber every line after it.
int itemGetExtraDescsRatings(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->extraDescs.empty())
        return 0; // "nil or table of tables"
    lua_newtable(L);
    int at = 0;
    for (const FixtureItemExtraDesc& desc : item->extraDescs) {
        lua_newtable(L);
        int rating = 0;
        for (const FixtureItemRating& one : desc.ratings) {
            lua_newtable(L);
            // "имя переменной ... не для показа игроку" -- a WString all the
            // same, because it is what a ValuedText substitutes ON.
            pushWString(L, one.name);
            lua_setfield(L, -2, "name");
            lua_pushnumber(L, one.value);
            lua_setfield(L, -2, "numberValue");
            if (!one.textValue.isEmpty()) {
                pushPlainValuedText(L, one.textValue);
                lua_setfield(L, -2, "textValue");
            }
            lua_rawseti(L, -2, rating++);
        }
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Возвращает новый экземпляр ValuedObject по Id предмета."
int itemGetValuedObject(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    if (!id.has_value() || worldOf(L).items().find(*id) == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectContents{.type = ValuedObjectType::Item,
                                             .subject = ObjectSubject{ItemRef{.item = *id}}});
    return 1;
}

// ---- activation and the meta-upgrade machinery ------------------------------

// "предмет неактивирован, требует активации".
//
// ONE derivation for two cards: GetActivationInfo and GetMetaInfo both report
// `isInactive`, and one item cannot be unactivated for one caller and activated
// for the other. avatar.ActivateItem is what flips it.
[[nodiscard]] bool itemIsInactive(lua_State* L, const FixtureItem& item, ItemId id) {
    return item.activation.required && !worldOf(L).items().isActivated(id);
}

// The (item, id) pair, since half of this file needs both.
struct HeldItem {
    const FixtureItem* item = nullptr;
    ItemId id{};
};

[[nodiscard]] HeldItem heldAt(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    if (!id.has_value())
        return {};
    return {.item = worldOf(L).items().find(*id), .id = *id};
}

int itemGetActivationInfo(lua_State* L) {
    const HeldItem held = heldAt(L, 1);
    if (held.item == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, itemIsInactive(L, *held.item, held.id) ? 1 : 0);
    lua_setfield(L, -2, "isInactive");
    // "nil если предмет не требует активации ИЛИ активация бесплатна" -- two
    // different reasons for the same absence, and neither is a zero cost.
    if (held.item->activation.required && held.item->activation.cost > 0) {
        lua_pushinteger(L, held.item->activation.cost);
        lua_setfield(L, -2, "cost");
    }
    lua_pushboolean(L, held.item->activation.isActivator ? 1 : 0);
    lua_setfield(L, -2, "isItemActivator");
    return 1;
}

// "описания активаторов, которыми В ПРИНЦИПЕ можно активировать данный предмет".
int itemGetActivators(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->activation.activators.empty())
        return 0; // "nil если нет информации"
    lua_newtable(L);
    int at = 0;
    for (const FixtureItemActivator& one : item->activation.activators) {
        lua_newtable(L);
        pushWString(L, one.name);
        lua_setfield(L, -2, "name");
        pushWString(L, one.description);
        lua_setfield(L, -2, "description");
        pushTextureId(L, nullptr, one.imageSysName.toStdString());
        lua_setfield(L, -2, "image");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "альтернативные валюты, которыми можно заплатить за активацию".
int itemGetActivatorsAlternative(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->activation.alternativeCurrencies.isEmpty())
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const QString& currency : item->activation.alternativeCurrencies) {
        pushResourceId(L, ResourceKind::Currency,
                       worldOf(L).resources().intern(
                           ResourceKind::Currency, currency,
                           ResourceInfo{.name = currency, .sysName = currency}));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// Which universal enhancer this item is, if it is one.
[[nodiscard]] const FixtureUniversalEnhancer* universalEnhancer(lua_State* L,
                                                                const FixtureItem& item) {
    if (item.metaConverted)
        return nullptr;
    for (const FixtureUniversalEnhancer& one : worldOf(L).settings().metaUpgrade.universalEnhancers)
        if (one.item == item.sysName)
            return &one;
    return nullptr;
}

// "информация о мета-свойствах предмета".
//
// Five of the seven fields ask which side of the workbench this item is on, and
// they are answered FROM the workbench -- the same five lists
// avatar.CanPlaceMetaUpgradeSource and its neighbours read. A per-item copy
// would be free to say an item is an agent that the bench refuses to place.
int itemGetMetaInfo(lua_State* L) {
    const HeldItem held = heldAt(L, 1);
    if (held.item == nullptr)
        return 0;
    const FixtureMetaUpgrade& bench = worldOf(L).settings().metaUpgrade;
    const QString& sysName = held.item->sysName;
    lua_newtable(L);
    lua_pushboolean(L, itemIsInactive(L, *held.item, held.id) ? 1 : 0);
    lua_setfield(L, -2, "isInactive");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"hasMetaState", !held.item->metaConverted && bench.sources.contains(sysName)},
             {"isMetaEnchancer", !held.item->metaConverted && bench.enhancers.contains(sysName)},
             {"isUniversalMetaEnchancer", universalEnhancer(L, *held.item) != nullptr},
             {"isUpgradeAgent", !held.item->metaConverted && bench.agents.contains(sysName)},
             {"isSingleUpgradeAgent",
              !held.item->metaConverted && bench.singleAgents.contains(sysName)}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, held.item->metaImprovement);
    lua_setfield(L, -2, "improvement");
    return 1;
}

// "список идентификаторов предметов, которые может улучшить этот улучшитель".
//
// Item ids and not resources, and only for things the world actually holds: an
// enhancer naming something nobody owns has nothing to hand back, which is what
// the stock highlight helper walks (`next(items)` and then enchant.IsEnchant).
int itemGetUniversalMetaEnchancerItems(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    const FixtureUniversalEnhancer* const enhancer =
        item == nullptr ? nullptr : universalEnhancer(L, *item);
    if (enhancer == nullptr)
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const QString& target : enhancer->targets) {
        const std::optional<ItemId> id = worldOf(L).items().idBySysName(target);
        if (!id.has_value())
            continue;
        pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- runes ------------------------------------------------------------------

int itemGetRuneInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !item->rune.has_value())
        return 0; // "иначе nil"
    const FixtureItemRune& rune = *item->rune;
    lua_newtable(L);
    lua_pushinteger(L, rune.level);
    lua_setfield(L, -2, "level");
    if (const FixtureZodiacSign* const sign = zodiacNamed(L, rune.zodiacSign); sign != nullptr) {
        pushZodiacId(L, *sign);
        lua_setfield(L, -2, "zodiacSignId");
    }
    lua_pushnumber(L, rune.offensiveBonus);
    lua_setfield(L, -2, "offensiveBonus");
    lua_pushnumber(L, rune.defensiveBonus);
    lua_setfield(L, -2, "defensiveBonus");
    // "идентификатор предмета руны следующего уровня, ЕСЛИ такая есть" -- and
    // only when the world holds one: the field is an item id, not a resource.
    if (const std::optional<ItemId> next = worldOf(L).items().idBySysName(rune.upgradedItem);
        next.has_value()) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *next}});
        lua_setfield(L, -2, "upgradedRuneItem");
    }
    return 1;
}

int itemGetRuneInstrumentInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !item->runeCombiner.has_value())
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, *item->runeCombiner ? 1 : 0);
    lua_setfield(L, -2, "isCombiner");
    return 1;
}

int itemGetZodiacSignInfo(lua_State* L) {
    const ResourceInfo* const asked = resourceIdAt(L, 1, ResourceKind::ZodiacSign);
    const FixtureZodiacSign* const sign =
        asked == nullptr ? nullptr : zodiacNamed(L, asked->sysName);
    if (sign == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, sign->name);
    lua_setfield(L, -2, "name");
    pushWString(L, sign->description);
    lua_setfield(L, -2, "description");
    pushTextureId(L, nullptr, sign->imageSysName.toStdString());
    lua_setfield(L, -2, "image");
    pushLuaText(L, sign->sysName);
    lua_setfield(L, -2, "sysName");
    return 1;
}

// ---- what the workshop makes of an item -------------------------------------

void pushSkillId(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::Skill,
                   worldOf(L).resources().intern(
                       ResourceKind::Skill, sysName,
                       ResourceInfo{.name = sysName, .sysName = sysName}));
}

int itemGetCraftInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    const FixtureItemCraft& craft = item->craft;
    lua_newtable(L);
    if (!craft.skills.empty()) {
        // "craftingSkillIds ... УСТАРЕЛО!" -- deprecated and still answered,
        // because a published addon written against the old card still reads
        // it. Derived from the same list as craftingSkillsInfo rather than
        // stored twice, so the two cannot come apart.
        lua_newtable(L);
        int at = 0;
        for (const FixtureCraftSkillUse& use : craft.skills) {
            pushSkillId(L, use.skill);
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "craftingSkillIds");
        lua_newtable(L);
        at = 0;
        for (const FixtureCraftSkillUse& use : craft.skills) {
            lua_newtable(L);
            pushSkillId(L, use.skill);
            lua_setfield(L, -2, "skillId");
            lua_pushboolean(L, use.learned ? 1 : 0);
            lua_setfield(L, -2, "isLearned");
            if (use.minLevel.has_value()) {
                lua_pushinteger(L, *use.minLevel);
                lua_setfield(L, -2, "minLevel");
            }
            if (use.maxLevel.has_value()) {
                lua_pushinteger(L, *use.maxLevel);
                lua_setfield(L, -2, "maxLevel");
            }
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "craftingSkillsInfo");
    }
    if (!craft.components.isEmpty()) {
        lua_newtable(L);
        int at = 0;
        for (const QString& component : craft.components) {
            pushResourceId(L, ResourceKind::ComponentProperty,
                           worldOf(L).resources().intern(
                               ResourceKind::ComponentProperty, component,
                               ResourceInfo{.name = component, .sysName = component}));
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "craftingComponents");
    }
    if (craft.foraging) {
        lua_newtable(L);
        lua_pushboolean(L, craft.foragingInstrument ? 1 : 0);
        lua_setfield(L, -2, "isInstrument");
        lua_newtable(L);
        int at = 0;
        for (const QString& skill : craft.foragingSkills) {
            pushSkillId(L, skill);
            lua_rawseti(L, -2, ++at);
        }
        lua_setfield(L, -2, "skills");
        lua_setfield(L, -2, "foragingInfo");
    }
    if (craft.disassembler) {
        lua_newtable(L);
        lua_newtable(L);
        int at = 0;
        for (const QString& named : craft.disassembleSlots) {
            const std::optional<DressSlot> slot =
                memberFromName<DressSlot>(kDressSlotNames, named);
            if (!slot.has_value())
                continue;
            lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*slot)));
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "slots");
        lua_newtable(L);
        at = 0;
        for (const QString& named : craft.disassembleClasses) {
            pushWString(L, named);
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, "classes");
        lua_setfield(L, -2, "disassemblerInfo");
    }
    // "isAlchemyJoker: boolean OR NIL" -- absent rather than false for
    // everything that is not one.
    if (craft.alchemyJoker) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "isAlchemyJoker");
    }
    return 1;
}

int itemGetCraftToolInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !item->craftTool.has_value())
        return 0;
    const FixtureItemCraftTool& tool = *item->craftTool;
    const auto pushProperties = [L](const QStringList& properties) {
        lua_newtable(L);
        int at = 0;
        for (const QString& one : properties) {
            pushLuaText(L, one);
            lua_rawseti(L, -2, at++);
        }
    };
    lua_newtable(L);
    pushProperties(tool.properties);
    lua_setfield(L, -2, "properties");
    lua_newtable(L);
    int at = 0;
    for (const FixtureToolImprover& improver : tool.improvers) {
        const std::optional<ItemId> id = worldOf(L).items().idBySysName(improver.item);
        if (!id.has_value())
            continue; // an improver nobody owns is one the client cannot name
        lua_newtable(L);
        pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
        lua_setfield(L, -2, "item");
        pushProperties(improver.properties);
        lua_setfield(L, -2, "properties");
        lua_rawseti(L, -2, at++);
    }
    lua_setfield(L, -2, "toolImprovers");
    return 1;
}

// ---- what using an item does ------------------------------------------------

// Which of the three usage lists a call is about.
//
// The kind decides which fields the answer carries: `consumeTargetItem` is
// meaningless without a target item, and only a mount usage carries a service
// name and a warning. One record, three readings.
enum class UsageKind : std::uint8_t { Plain, OnItem, OnMount };

template <UsageKind Kind>
[[nodiscard]] const std::vector<FixtureItemUsage>& usagesOf(const FixtureItem& item) {
    if constexpr (Kind == UsageKind::Plain)
        return item.usages;
    else if constexpr (Kind == UsageKind::OnItem)
        return item.usagesOnItem;
    else
        return item.usagesOnMount;
}

// The fields of one usage, written into the table on the stack. `sysIndex` is
// the caller's business: the singular calls do not report one.
template <UsageKind Kind>
void pushUsageFields(lua_State* L, const FixtureItemUsage& usage) {
    if constexpr (Kind == UsageKind::Plain) {
        lua_pushinteger(L, usage.consumeItems);
        lua_setfield(L, -2, "consumeItems");
    } else {
        lua_pushinteger(L, usage.consumeItems);
        lua_setfield(L, -2, "consumeUsedItem");
    }
    if constexpr (Kind == UsageKind::OnItem) {
        lua_pushinteger(L, usage.consumeTargetItem);
        lua_setfield(L, -2, "consumeTargetItem");
    }
    if constexpr (Kind == UsageKind::OnMount) {
        if (!usage.sysName.isEmpty()) {
            pushLuaText(L, usage.sysName);
            lua_setfield(L, -2, "sysName");
        }
        if (!usage.warning.isEmpty()) {
            pushWString(L, usage.warning);
            lua_setfield(L, -2, "warningUseText");
        }
    }
}

// The rest of the record, which only the PLURAL calls report: what the usage is
// called, what it looks like and what it hands over.
void pushUsageDetails(lua_State* L, const FixtureItemUsage& usage, WorldHost& world) {
    if (!usage.description.isEmpty()) {
        pushWString(L, usage.description);
        lua_setfield(L, -2, "usageDesc");
    }
    if (!usage.imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, usage.imageSysName.toStdString());
        lua_setfield(L, -2, "usageImage");
    }
    if (!usage.givenCurrency.isEmpty()) {
        pushResourceId(L, ResourceKind::Currency,
                       world.resources().intern(
                           ResourceKind::Currency, usage.givenCurrency,
                           ResourceInfo{.name = usage.givenCurrency,
                                        .sysName = usage.givenCurrency}));
        lua_setfield(L, -2, "givenAltCurrency");
    }
    if (const std::optional<ItemId> given = world.items().idBySysName(usage.givenItem);
        given.has_value()) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *given}});
        lua_setfield(L, -2, "givenItem");
    }
    if (!usage.givenUnlock.isEmpty()) {
        pushResourceId(L, ResourceKind::Unlock,
                       world.resources().intern(
                           ResourceKind::Unlock, usage.givenUnlock,
                           ResourceInfo{.name = usage.givenUnlock, .sysName = usage.givenUnlock}));
        lua_setfield(L, -2, "givenUnlock");
    }
    if (usage.givenCount != 0) {
        lua_pushinteger(L, usage.givenCount);
        lua_setfield(L, -2, "givenCount");
    }
    if (usage.maxStack.has_value()) {
        lua_pushinteger(L, *usage.maxStack);
        lua_setfield(L, -2, "maxStack");
    }
}

// Whether the TARGET argument of a use-on call names something of the right
// kind. The pair is the question -- "информация об использовании предмета на
// предмет" -- so a call naming no target answers nothing.
template <UsageKind Kind>
[[nodiscard]] bool usageTargetIsThere(lua_State* L) {
    if constexpr (Kind == UsageKind::Plain)
        return true;
    else if constexpr (Kind == UsageKind::OnItem)
        return itemAt(L, 2) != nullptr;
    else
        return objectIdMountAt(L, 2).has_value();
}

template <UsageKind Kind>
int itemCanUseOn(lua_State* L) {
    const auto* source = itemAt(L, 1);
    if (source == nullptr || !usageTargetIsThere<Kind>(L)) {
        lua_pushnil(L);
    } else if constexpr (Kind == UsageKind::OnMount) {
        lua_pushboolean(L, source->kinds.useOnMount ? 1 : 0);
    } else if (!source->kinds.useOnItem && !source->kinds.useOnItemTakesActions &&
               source->usagesOnItem.empty()) {
        // With no item predicates the client reports an indeterminate answer.
        lua_pushnil(L);
    } else {
        lua_pushboolean(L, source->kinds.useOnItem ? 1 : 0);
    }
    return 1;
}

// The singular form: the FIRST usage, which is what the client answered before
// an item could have several.
template <UsageKind Kind>
int itemUsageInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !usageTargetIsThere<Kind>(L))
        return 0;
    const std::vector<FixtureItemUsage>& usages = usagesOf<Kind>(*item);
    if (usages.empty())
        return 0;
    lua_newtable(L);
    pushUsageFields<Kind>(L, usages.front());
    return 1;
}

// And the plural form: all of them, each with its own index, so that a caller
// can name the one it means back to avatar.UseItem.
template <UsageKind Kind>
int itemUsagesInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !usageTargetIsThere<Kind>(L))
        return 0;
    const std::vector<FixtureItemUsage>& usages = usagesOf<Kind>(*item);
    if (usages.empty())
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const FixtureItemUsage& usage : usages) {
        lua_newtable(L);
        // "индекс (zero-based) конкретного использования" -- the position IS
        // the index, so the two cannot come apart.
        lua_pushinteger(L, at);
        lua_setfield(L, -2, "sysIndex");
        pushUsageFields<Kind>(L, usage);
        pushUsageDetails(L, usage, worldOf(L));
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Информация связанная с использованием данного предмета."
//
// The three flags are the SAME three itemLib.IsUseItemAndTakeActions and its
// neighbours answer -- read from the same place, so a card and a predicate
// cannot disagree about one item.
int itemGetUsageInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isUseItemAndTakeAction", item->kinds.useItemTakesActions},
             {"isUseOnItemAndTakeAction", item->kinds.useOnItemTakesActions},
             {"isUseOnMountAndTakeAction", item->kinds.useOnMountTakesActions}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if (!item->warningUseText.isEmpty()) {
        pushWString(L, item->warningUseText);
        lua_setfield(L, -2, "warningUseText");
    }
    lua_pushboolean(L, item->useStack ? 1 : 0);
    lua_setfield(L, -2, "useStack");
    lua_pushinteger(L, item->useAmount);
    lua_setfield(L, -2, "useAmount");
    return 1;
}

// "алиас курсора" for each of the two use-on modes. A plain string, and absent
// for an item that cannot be used that way at all.
template <QString FixtureItem::* Field>
int itemUseCursor(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || (item->*Field).isEmpty())
        return 0;
    pushLuaText(L, (item->*Field));
    return 1;
}

// ---- what an item does ------------------------------------------------------

int itemGetSpell(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->spell.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Spell,
                   worldOf(L).resources().intern(
                       ResourceKind::Spell, item->spell,
                       ResourceInfo{.name = item->spell, .sysName = item->spell}));
    return 1;
}

// "сколько миллисекунд осталось до окончания кулдауна, ЕСЛИ ОН ЕСТЬ" -- so an
// item with none answers nothing, and the stock slot script relies on exactly
// that: `local remaining = GetStateCooldownMs(id) or spellCooldown.remainingMs`.
int itemGetStateCooldownMs(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->stateCooldownMs <= 0)
        return 0;
    lua_pushnumber(L, static_cast<lua_Number>(item->stateCooldownMs));
    return 1;
}

// "Если предикат не выполнился, то вернет причину невыполнения."
int itemGetBlockingPredicateCause(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->blockingCause.isEmpty())
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, item->blockingInNotPredicate ? 1 : 0);
    lua_setfield(L, -2, "isInNotPredicate");
    // A plain string and not a WString: the caller's own example hands it
    // straight to GetTextFrom as a key.
    pushLuaText(L, item->blockingCause);
    lua_setfield(L, -2, "sysCause");
    return 1;
}

// ---- what it is worth, and where it came from -------------------------------

int itemGetExchangeInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0; // "nil: если неверный itemId"
    lua_newtable(L);
    lua_pushboolean(L, item->onRewardsExchange ? 1 : 0);
    lua_setfield(L, -2, "isRewardsExchange");
    // Selling into the exchange needs the item to be tradable at all, so the
    // fixture's flag is the permission and the item's own state is the veto.
    lua_pushboolean(L, item->canExchange && item->tradable && !item->bound ? 1 : 0);
    lua_setfield(L, -2, "canExchange");
    return 1;
}

int itemGetSource(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->source.isEmpty())
        return 0;
    pushLuaText(L, item->source);
    return 1;
}

// "специальный вопрос, задаваемый перед выбрасыванием предмета, ЕСЛИ ЕСТЬ."
int itemGetDropInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->dropWarning.isEmpty())
        return 0;
    pushWString(L, item->dropWarning);
    return 1;
}

// "значение предела, по умолчанию 0 (нет ограничения)" -- a NUMBER always, so
// an item with no limit answers zero rather than nothing.
int itemGetOwnershipLimit(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_pushinteger(L, item == nullptr ? 0 : item->ownershipLimit);
    return 1;
}

int itemGetCouponInfo(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Item);
    if (resource == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    const FixtureItem* const item = world.items().findByResourceId(resource->key);
    const bool isCoupon = item != nullptr && item->coupon;
    lua_newtable(L);
    lua_pushboolean(L, isCoupon ? 1 : 0);
    lua_setfield(L, -2, "isCoupon");
    if (!isCoupon)
        return 1;
    // "список id ПРЕДМЕТОВ, которые можно купить" -- ItemIds, which are
    // resources here and not objects: the coupon buys a KIND of thing.
    lua_newtable(L);
    int at = 0;
    for (const QString& sysName : item->couponItems) {
        pushNamedItemResourceId(L, {.sysName = sysName});
        lua_rawseti(L, -2, ++at);
    }
    lua_setfield(L, -2, "items");
    return 1;
}

// ---- what is inside it ------------------------------------------------------

int itemGetBundle(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->bundle.isEmpty())
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const QString& sysName : item->bundle) {
        const std::optional<ItemId> inside = worldOf(L).items().idBySysName(sysName);
        if (!inside.has_value())
            continue;
        pushObjectId(L, ObjectSubject{ItemRef{.item = *inside}});
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

int itemGetBoxInfo(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !item->boxUsesStack.has_value())
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, *item->boxUsesStack ? 1 : 0);
    lua_setfield(L, -2, "canUseStack");
    return 1;
}

// "информация о мобе, который даёт этот предмет при использовании из бестиария".
int itemGetIncludedMob(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || !item->includedMob.has_value())
        return 0; // "nil если не даёт"
    const FixtureIncludedMob& mob = *item->includedMob;
    lua_newtable(L);
    if (const std::optional<BeastType> type =
            memberFromName<BeastType>(kBeastTypeNames, mob.beastType);
        type.has_value()) {
        lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(*type)));
        lua_setfield(L, -2, "type");
        pushLuaText(L, mob.beastType);
        lua_setfield(L, -2, "sysType");
    }
    lua_newtable(L);
    pushWString(L, mob.name);
    lua_setfield(L, -2, "name");
    pushWString(L, mob.title);
    lua_setfield(L, -2, "title");
    pushWString(L, mob.description);
    lua_setfield(L, -2, "description");
    lua_newtable(L);
    // Only the string half, and the same reason unit.GetInfo gives: the
    // ENUM_CreatureRace_ family is a TEXT enum with no numbers published, so a
    // reported `race` number would equal nothing a script can compare it with.
    //
    // `sysRrace` is the docs' own spelling. It is a typo and it is the
    // contract: a caller reads the key the client sends.
    pushLuaText(L, mob.race);
    lua_setfield(L, -2, "sysRrace");
    lua_setfield(L, -2, "kind");
    lua_setfield(L, -2, "mob");
    return 1;
}

// "id скина маунта, который даёт этот предмет при использовании".
//
// By sysName, and only for a skin the stable actually knows: the id is an
// ObjectId of a skin the run holds, so an item promising a look nobody has
// would be handing over an id that answers nothing.
int itemGetIncludedMountSkin(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr || item->includedMountSkin.isEmpty())
        return 0;
    const MountWorld& stable = worldOf(L).mounts();
    for (std::size_t mount = 0; mount < stable.count(); ++mount) {
        const std::vector<FixtureMountSkin>& skins = stable.at(mount)->skins;
        for (const auto& [skin, look] : std::views::enumerate(skins))
            if (look.sysName == item->includedMountSkin) {
                pushMountSkinId(L, mount, static_cast<std::size_t>(skin));
                return 1;
            }
    }
    return 0;
}

// ---- what a quest wants it for ----------------------------------------------

// Every objective of the book that names this item, as (quest, objective).
//
// Walked rather than stored, and the book's own filter applies: a quest an NPC
// is only OFFERING is not one the player has, so its objectives are not
// "задания, для которых нужен предмет" either.
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> objectivesWanting(
    lua_State* L, const FixtureItem& item) {
    std::vector<std::pair<std::size_t, std::size_t>> found;
    const QuestWorld& quests = worldOf(L).quests();
    for (std::size_t which = 0; which < quests.count(); ++which) {
        const FixtureQuest& quest = *quests.at(which);
        if (quest.offered || quest.completed)
            continue;
        for (const auto& [at, objective] : std::views::enumerate(quest.objectives))
            if (objective.item == item.sysName)
                found.emplace_back(which, static_cast<std::size_t>(at));
    }
    return found;
}

int itemHasRelatedQuestObjectives(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    lua_pushboolean(L, item != nullptr && !objectivesWanting(L, *item).empty() ? 1 : 0);
    return 1;
}

int itemGetRelatedQuestObjectives(lua_State* L) {
    const FixtureItem* const item = itemAt(L, 1);
    if (item == nullptr)
        return 0;
    const std::vector<std::pair<std::size_t, std::size_t>> found = objectivesWanting(L, *item);
    if (found.empty())
        return 0; // "Иначе nil"
    lua_newtable(L);
    // "индексированный с 1", unlike almost everything else here -- and the
    // card's own example reads objectives[1].
    int at = 1;
    for (const auto& [quest, objective] : found) {
        pushQuestObjectiveId(L, quest, objective);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- containerLib.* ---------------------------------------------------------

[[nodiscard]] std::optional<ItemContainer> readableContainerAt(lua_State* L) {
    const auto container = containerAt(L, 1);
    if (container && !worldOf(L).containerOpen(*container))
        return std::nullopt;
    return container;
}

// The client reports zero slots until the banker makes the bank data available.
int containerGetSize(lua_State* L) {
    const auto container = readableContainerAt(L);
    lua_pushinteger(L, container.has_value() ? worldOf(L).items().sizeOf(*container) : 0);
    return 1;
}

// "Ключи - номера слотов... Соответственно таблица может содержать 'дыры' и ее
// обход через ipairs/zpairs гарантированно приведет к ошибкам."
//
// The holes are real here, deliberately: a bag with a gap is the normal case,
// and an addon that walks it the forbidden way has to break here exactly as it
// breaks in the client. A fresh table every call, with no metatable -- callers
// write their own bookkeeping into what they get back.
int containerGetItems(lua_State* L) {
    const auto container = readableContainerAt(L);
    lua_newtable(L);
    if (!container.has_value())
        return 1;
    const auto& items = worldOf(L).items();
    const auto append = [L](int slot, ItemId item) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = item}});
        lua_rawseti(L, -2, slot);
    };
    const int size = items.sizeOf(*container);
    if (*container <= ItemContainer::EquipmentRitual3) {
        for (int slot = 0; slot < size; ++slot)
            if (const auto item = items.at(*container, slot))
                append(slot, *item);
    } else {
        for (const auto& [slot, item] : items.contentsOf(*container))
            if (slot >= 0 && slot < size)
                append(slot, item);
    }
    return 1;
}

// "Слот должен быть валидным. Если такого слота в контейнере не существует -
// будет выдана ошибка." An empty slot is not the same thing: that answers nil.
int containerGetItem(lua_State* L) {
    const auto container = readableContainerAt(L);
    const int slot = indexArgument(L, 2);
    WorldHost& world = worldOf(L);
    if (!container.has_value() || slot < 0 || slot >= world.items().sizeOf(*container))
        return luaL_error(L, "no such slot in this container");
    const std::optional<ItemId> item = world.items().at(*container, slot);
    if (item)
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    else
        lua_pushnil(L);
    return 1;
}

// ---- the item half of unit.* / avatar.* -------------------------------------

// unit.GetEquipmentItemId( unitId, slot, slotType ) -- "Юнит может быть или
// главным игроком или игроком, инспектируемым в данный момент".
int unitGetEquipmentItemId(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    const std::optional<DressSlot> slot = dressSlotAt(L, 2);
    const std::optional<ItemContainer> container = containerAt(L, 3);
    WorldHost& world = worldOf(L);
    if (!unit.has_value() || !slot.has_value() || !container.has_value())
        return 0;
    const std::optional<ItemId> item = equipmentItem(world, *unit, *container, *slot);
    if (!item.has_value())
        return 0;
    pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    return 1;
}

// unit.GetEquipmentItemIds( unitId, slotType ) -- the same, all slots at once,
// keyed by dress slot.
int unitGetEquipmentItemIds(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    const std::optional<ItemContainer> container = containerAt(L, 2);
    WorldHost& world = worldOf(L);
    lua_newtable(L);
    if (!unit.has_value() || !container.has_value())
        return 1;
    for (int at = 0; at < static_cast<int>(DressSlot::Undressable); ++at) {
        const std::optional<ItemId> item =
            equipmentItem(world, *unit, *container, static_cast<DressSlot>(at));
        if (!item.has_value())
            continue;
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
        lua_rawseti(L, -2, at);
    }
    return 1;
}

// avatar.EquipItemByIdToSlot( itemId, equipSlot ) -- a WRITER, and one that
// cannot be left on the wall: an addon that asks for a swap waits for the event
// that says it happened. So it either moves the item and announces it, or
// refuses and announces THAT -- silence is the one answer that hangs the caller.
int avatarEquipItemByIdToSlot(lua_State* L) {
    const std::optional<ItemId> id = objectIdItemAt(L, 1);
    const std::optional<DressSlot> slot = dressSlotAt(L, 2);
    WorldHost& world = worldOf(L);
    if (!id || !slot || !world.items().placementOf(*id)) {
        world.reportEquipFailed();
        return 0;
    }
    world.equipItem(*id, *slot);
    return 0;
}

// Only the bank and bestiary require an open session.
int containerIsOpen(lua_State* L) {
    const auto container = containerAt(L, 1);
    lua_pushboolean(L, container && worldOf(L).containerOpen(*container) ? 1 : 0);
    return 1;
}

enum class OpenState : std::uint8_t { Open, Closed };

template <OpenState Which>
int containerSetOpen(lua_State* L) {
    if (const auto container = containerAt(L, 1))
        worldOf(L).setContainerOpen(*container, Which == OpenState::Open);
    return 0;
}

// ---- poweredLSWeaponsLib.* --------------------------------------------------
//
// The powered-weapon container, which is not a container: nothing in it is
// owned. It is the CATALOGUE of what could land in one, and the whole library
// answers nil while the avatar is outside a mission -- which is what an event
// nobody named means here.

[[nodiscard]] const FixturePoweredWeapons& poweredOf(lua_State* L) {
    return worldOf(L).items().powered();
}

// The item of this KIND the world holds, as an ObjectId. A catalogue entry
// names a kind rather than a thing, so the id is whichever item of that kind
// the run has -- and nothing at all when it has none.
int pushPoweredItem(lua_State* L, const QString& sysName) {
    const std::optional<ItemId> item = worldOf(L).items().idBySysName(sysName);
    if (!item.has_value())
        return 0;
    pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    return 1;
}

[[nodiscard]] QString poweredNameAt(lua_State* L, int at) {
    const std::optional<ItemId> id = objectIdItemAt(L, at);
    const FixtureItem* const item = id.has_value() ? worldOf(L).items().find(*id) : nullptr;
    return item == nullptr ? QString() : item->sysName;
}

int poweredGetEvent(lua_State* L) {
    const QString& event = poweredOf(L).event;
    if (event.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Rule,
                   worldOf(L).resources().intern(
                       ResourceKind::Rule, event,
                       ResourceInfo{.name = event, .sysName = event}));
    return 1;
}

// "table of ObjectId or nil - если есть рул (эвент) ... то список" -- so the
// list is absent outside a mission rather than empty.
int poweredGetEventItemsList(lua_State* L) {
    const FixturePoweredWeapons& powered = poweredOf(L);
    if (powered.event.isEmpty())
        return 0;
    lua_newtable(L);
    int at = 1;
    for (const FixturePoweredWeapon& entry : powered.items)
        if (pushPoweredItem(L, entry.item) == 1)
            lua_rawseti(L, -2, at++);
    return 1;
}

// "каждый элемент таблица с полями item, inactiveItem" -- the catalogue itself,
// which is a plain table and present whether or not there is an event.
int poweredGetItems(lua_State* L) {
    lua_newtable(L);
    int at = 1;
    for (const FixturePoweredWeapon& entry : poweredOf(L).items) {
        lua_newtable(L);
        if (pushPoweredItem(L, entry.item) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_setfield(L, -2, "item");
        if (pushPoweredItem(L, entry.inactiveItem) == 1)
            lua_setfield(L, -2, "inactiveItem");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "предмет на замену для павер-итема по классу заменяемого итема" -- both
// arguments matter, and the pair is the question.
int poweredGetItemToReplace(lua_State* L) {
    const QString powerItem = poweredNameAt(L, 1);
    const ResourceInfo* const itemClass = resourceIdAt(L, 2, ResourceKind::ItemClass);
    if (powerItem.isEmpty() || itemClass == nullptr)
        return 0;
    for (const FixturePoweredReplacement& one : poweredOf(L).replacements)
        if (one.powerItem == powerItem && one.itemClass == itemClass->sysName)
            return pushPoweredItem(L, one.replacement);
    return 0;
}

// "true, если ЭТОТ ИЛИ ТАКОЙ ЖЕ предмет надет" -- by kind, so two stacks of one
// thing answer alike.
int poweredIsItemEquipped(lua_State* L) {
    const QString sysName = poweredNameAt(L, 1);
    lua_pushboolean(L, !sysName.isEmpty() && poweredOf(L).equipped.contains(sysName) ? 1 : 0);
    return 1;
}

// "true, если предмет есть в прокаченом оружии ИЛИ экипирован на аватара".
int poweredIsItemInPoweredContainer(lua_State* L) {
    const QString sysName = poweredNameAt(L, 1);
    const FixturePoweredWeapons& powered = poweredOf(L);
    const bool held =
        !sysName.isEmpty() &&
        (powered.equipped.contains(sysName) ||
         std::ranges::any_of(powered.items, [&sysName](const FixturePoweredWeapon& entry) {
             return entry.item == sysName || entry.inactiveItem == sysName;
         }));
    lua_pushboolean(L, held ? 1 : 0);
    return 1;
}

enum class Wearing : std::uint8_t { Equip, Unequip };

template <Wearing Which>
int poweredWear(lua_State* L) {
    const QString sysName = poweredNameAt(L, 1);
    if (!worldOf(L).items().wearPowered(sysName, Which == Wearing::Equip))
        return 0;
    worldOf(L).announceHangar("EVENT_POWEREDLSWEAPONS_CHANGED");
    return 0;
}

} // namespace

void pushNamedItemResourceId(lua_State* L, const NamedItemResource& ref) {
    WorldHost& world = worldOf(L);
    const FixtureItem* const known = ref.resourceId.isEmpty()
                                         ? world.items().uniqueResourceBySysName(ref.sysName)
                                         : world.items().findByResourceId(ref.resourceId);
    if (known != nullptr) {
        pushItemResourceId(L, *known);
        return;
    }
    // An unowned kind may still be offered for sale. With only an ambiguous
    // name, keep the named key rather than guessing one of the distinct stacks.
    const QString& key = ref.resourceId.isEmpty() ? ref.sysName : ref.resourceId;
    pushResourceId(
        L, ResourceKind::Item,
        world.resources().intern(ResourceKind::Item, key,
                                 ResourceInfo{.name = ref.name.isEmpty() ? ref.sysName : ref.name,
                                              .sysName = ref.sysName}));
}

namespace {

void installSlotItemLibrary(lua_State* L) {
    installLibrary(L, "itemLib",
                   {
                    {"IsGuildItem", itemKind<&FixtureItemKinds::guildItem>},
                    {"IsRitual", itemKind<&FixtureItemKinds::ritual>},
                    {"IsNeedCheckPredicates", itemKind<&FixtureItemKinds::needCheckPredicates>},
                    {"IsShowOnlyIconInLink", itemKind<&FixtureItemKinds::iconOnlyInLink>},
                    {"GetRequiredLevel", itemGetRequiredLevel},
                    {"GetDescription", itemGetDescription},
                    {"GetIcon", itemGetIcon},
                    {"GetSysName", itemGetSysName},
                    {"GetSlotFullInfo", itemGetSlotFullInfo}});
}

} // namespace

void installItemLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installSlotItemLibrary(L);

    // The four families this file answers with. Declared here, beside the enums
    // they must agree with, because the API wall would otherwise mint its own
    // numbers for the same names -- and then itemLib.GetQuality would report a
    // number that does not equal the ITEM_QUALITY_EPIC an addon compares it
    // against. Same rule the drag-and-drop constants paid for.
    const auto declareFamily = [&vm](const auto& names, int firstValue) {
        int value = firstValue;
        for (const char* const name : names) {
            vm.declareGlobal(name, [value](lua_State* state) {
                lua_pushinteger(state, value);
            });
            ++value;
        }
    };
    declareFamily(kItemContainerNames, 0);
    declareFamily(kDressSlotNames, 0);
    // The boundary and the aggregates sit above every real slot, so that a loop
    // over 0..UNDRESSABLE-1 never reaches one.
    vm.declareGlobal("DRESS_SLOT_UNDRESSABLE", [](lua_State* state) {
        lua_pushinteger(state, static_cast<lua_Integer>(DressSlot::Undressable));
    });
    declareFamily(kDressSlotAggregateNames, static_cast<int>(DressSlot::Undressable) + 1);
    declareFamily(kItemQualityNames, 0);
    declareFamily(kItemBindingNames, 0);
    declareFamily(kFloatingBudgetNames, 0);
    declareFamily(kBeastTypeNames, 0);

    installLibrary(
        L, "itemLib",
        {{"IsWeapon", itemKind<&FixtureItemKinds::weapon>},
         {"IsGem", itemKind<&FixtureItemKinds::gem>},
         {"IsBeast", itemKind<&FixtureItemKinds::beast>},
         {"IsProbe", itemKind<&FixtureItemKinds::probe>},
         {"IsCopied", itemKind<&FixtureItemKinds::copied>},
         {"IsConvertible", itemKind<&FixtureItemKinds::convertible>},
         {"IsPointed", itemKind<&FixtureItemKinds::pointed>},
         {"IsUserChoice", itemKind<&FixtureItemKinds::userChoice>},
         {"IsMultipleUse", itemKind<&FixtureItemKinds::multipleUse>},
         {"IsUnpackOnPickup", itemKind<&FixtureItemKinds::unpackOnPickup>},
         {"IsQuestRelated", itemKind<&FixtureItemKinds::questRelated>},
         {"IsQuestOperator", itemKind<&FixtureItemKinds::questOperator>},
         {"IsGuildCreator", itemKind<&FixtureItemKinds::guildCreator>},
         {"HasGuildComponent", itemKind<&FixtureItemKinds::guildComponent>},
         {"IsSOSMessageSender", itemKind<&FixtureItemKinds::sosMessageSender>},
         {"IsMetaEnhancerConvertor", itemKind<&FixtureItemKinds::metaEnhancerConvertor>},
         {"IsHideLifestyleWhileNotEquipped",
          itemKind<&FixtureItemKinds::hideLifestyleWhileNotEquipped>},
         {"IsUsable", itemKind<&FixtureItemKinds::usable>},
         {"CanUseOnItem", itemCanUseOn<UsageKind::OnItem>},
         {"CanUseOnMount", itemCanUseOn<UsageKind::OnMount>},
         {"IsUseItemAndTakeActions", itemKind<&FixtureItemKinds::useItemTakesActions>},
         {"IsUseOnItemAndTakeActions", itemKind<&FixtureItemKinds::useOnItemTakesActions>},
         {"IsUseOnMountAndTakeActions", itemKind<&FixtureItemKinds::useOnMountTakesActions>},
         {"CanActivateForUseItem",
          itemKind<&FixtureItemKinds::canActivateForUse, MissingItem::Nil>},
         {"CanActivateForUseOnItem",
          itemKind<&FixtureItemKinds::canActivateForUseOnItem, MissingItem::Nil>},
         {"CanActivateForUseOnMount",
          itemKind<&FixtureItemKinds::canActivateForUseOnMount, MissingItem::Nil>},
         {"CanDrop", itemKind<&FixtureItemKinds::canDrop>},
         {"CanSendByMail", itemKind<&FixtureItemKinds::canSendByMail>},
         {"CanCreateAuction", itemKind<&FixtureItemKinds::canCreateAuction>}});
    installLibrary(L, "itemLib",
                   {{"IsItem", itemIsItem},
                    {"GetName", itemGetName},
                    {"GetLevel", itemGetLevel},
                    {"IsCursed", itemIsCursed},
                    {"CanTrade", itemCanTrade},
                    {"GetQuality", itemGetQuality},
                    {"GetStackInfo", itemGetStackInfo},
                    {"GetBindingInfo", itemGetBindingInfo},
                    {"GetTemporaryInfo", itemGetTemporaryInfo},
                    {"GetResourceId", itemGetResourceId},
                    {"GetClass", itemGetClass},
                    {"GetClassInfo", itemGetClassInfo},
                    {"GetItemInfo", itemGetItemInfo},
                    {"GetCategory", itemGetCategory},
                    {"GetCategoryInfo", itemGetCategoryInfo},
                    {"GetRootCategories", itemCategories<CategoryLevel::Roots>},
                    {"GetChildCategories", itemCategories<CategoryLevel::Children>},
                    {"GetCompatibleSlots", itemGetCompatibleSlots},
                    {"GetBonus", itemGetBonus},
                    {"GetActionGroupsInfo", itemGetActionGroupsInfo},
                    {"GetBudgets", itemGetBudgets},
                    {"GetSetBonusInfo", itemGetSetBonusInfo},
                    {"GetSetBonusRoot", itemGetSetBonusRoot},
                    {"GetExtraDescs", itemGetExtraDescs},
                    {"GetExtraDescsRatings", itemGetExtraDescsRatings},
                    {"GetValuedObject", itemGetValuedObject},
                    {"GetActivationInfo", itemGetActivationInfo},
                    {"GetActivators", itemGetActivators},
                    {"GetActivatorsAlternative", itemGetActivatorsAlternative},
                    {"GetMetaInfo", itemGetMetaInfo},
                    {"GetUniversalMetaEnchancerItems", itemGetUniversalMetaEnchancerItems},
                    {"GetRuneInfo", itemGetRuneInfo},
                    {"GetRuneInstrumentInfo", itemGetRuneInstrumentInfo},
                    {"GetZodiacSignInfo", itemGetZodiacSignInfo},
                    {"GetCraftInfo", itemGetCraftInfo},
                    {"GetCraftToolInfo", itemGetCraftToolInfo},
                    {"GetUsageInfo", itemGetUsageInfo},
                    {"GetUsageItemInfo", itemUsageInfo<UsageKind::Plain>},
                    {"GetUsagesItemInfo", itemUsagesInfo<UsageKind::Plain>},
                    {"GetUsageOnItemInfo", itemUsageInfo<UsageKind::OnItem>},
                    {"GetUsagesOnItemInfo", itemUsagesInfo<UsageKind::OnItem>},
                    {"GetUsageOnMountInfo", itemUsageInfo<UsageKind::OnMount>},
                    {"GetUsagesOnMountInfo", itemUsagesInfo<UsageKind::OnMount>},
                    {"GetUseOnItemCursor", itemUseCursor<&FixtureItem::useOnItemCursor>},
                    {"GetUseOnMountCursor", itemUseCursor<&FixtureItem::useOnMountCursor>},
                    {"GetSpell", itemGetSpell},
                    {"GetStateCooldownMs", itemGetStateCooldownMs},
                    {"GetBlockingPredicateCause", itemGetBlockingPredicateCause},
                    {"GetExchangeInfo", itemGetExchangeInfo},
                    {"GetSource", itemGetSource},
                    {"GetDropInfo", itemGetDropInfo},
                    {"GetOwnershipLimit", itemGetOwnershipLimit},
                    {"GetCouponInfo", itemGetCouponInfo},
                    {"GetBundle", itemGetBundle},
                    {"GetBoxInfo", itemGetBoxInfo},
                    {"GetIncludedMob", itemGetIncludedMob},
                    {"GetIncludedMountSkin", itemGetIncludedMountSkin},
                    {"HasRelatedQuestObjectives", itemHasRelatedQuestObjectives},
                    {"GetRelatedQuestObjectives", itemGetRelatedQuestObjectives}});
    installLibrary(L, "containerLib", {{"GetSize", containerGetSize},
                                       {"GetItems", containerGetItems},
                                       {"GetItem", containerGetItem},
                                       {"IsOpen", containerIsOpen},
                                       {"Open", containerSetOpen<OpenState::Open>},
                                       {"Close", containerSetOpen<OpenState::Closed>}});
    installLibrary(L, "unit", {{"GetEquipmentItemId", unitGetEquipmentItemId},
                               {"GetEquipmentItemIds", unitGetEquipmentItemIds}});
    // "avatar.GetItemInfo" is the pre-itemLib spelling of the SAME record: a
    // published addon and the vendor cards both call it, and the client answers
    // both. One function under two names rather than two records that could
    // drift apart. See api_names_extra.txt for why it is in the API at all.
    installLibrary(L, "avatar", {{"EquipItemByIdToSlot", avatarEquipItemByIdToSlot},
                                 {"GetItemInfo", itemGetItemInfo}});
    installLibrary(L, "poweredLSWeaponsLib",
                   {{"GetEvent", poweredGetEvent},
                    {"GetEventItemsList", poweredGetEventItemsList},
                    {"GetItems", poweredGetItems},
                    {"GetItemToReplace", poweredGetItemToReplace},
                    {"IsItemEquipped", poweredIsItemEquipped},
                    {"IsItemInPoweredContainer", poweredIsItemInPoweredContainer},
                    {"EquipItem", poweredWear<Wearing::Equip>},
                    {"UnequipItem", poweredWear<Wearing::Unequip>}});
}

} // namespace aoui::emu
