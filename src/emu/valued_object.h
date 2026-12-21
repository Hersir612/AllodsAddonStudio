#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <QString>

#include "emu/resource_ids.h"
#include "emu/world_ids.h"
#include "reflect/enum_count.h"

struct lua_State;

namespace aoui::emu {

class LuaVm;

// ValuedObject -- "обёртка игрового объекта для подстановки в ValuedText".
//
// A small userdata with five methods, and the client hands one out through a
// family of Get...ValuedObject calls: an ability, a buff, a map modifier, or
// anything an addon boxes itself with common.CreateValuedObject. What it
// answers is what the WIDGET would draw for the thing it wraps -- a line of
// text and a picture -- plus the type and the id it was made from, so that an
// addon can tell an item from a spell without unwrapping it.
//
// The id is not one type: "типы идентификаторов могут быть разными для
// различных типов объектов", and the table in the docs gives an ObjectId for an
// item, a SpellId for a spell, a WString for a creature and a UniqueId for a
// player. The TYPE decides which, which is why one handle carries both an
// object subject and a resource and the type chooses between them.

// "VAL_OBJ_TYPE_...", in the order the docs' value list gives them. A NUMERIC
// enum: GetType answers the number and an addon switches on the constant.
enum class ValuedObjectType : std::uint8_t {
    Unknown, Item, Spell, Buff, Ability, Creature, Player, Mount, Currency, Medal, PostType,
    Wishmaster, Quest, Zone, Unlock, MapModifier, Skill, Table, Device, ActionGroup,
    CharacterClass, AstralSector, InstancedEvent, LfgDestination, StrongholdCategory,
    StrongholdProductionSettings,
};

inline constexpr std::array<const char*, 26> kValuedObjectTypeNames{
    "VAL_OBJ_TYPE_UNKNOWN",     "VAL_OBJ_TYPE_ITEM",
    "VAL_OBJ_TYPE_SPELL",       "VAL_OBJ_TYPE_BUFF",
    "VAL_OBJ_TYPE_ABILITY",     "VAL_OBJ_TYPE_CREATURE",
    "VAL_OBJ_TYPE_PLAYER",      "VAL_OBJ_TYPE_MOUNT",
    "VAL_OBJ_TYPE_CURRENCY",    "VAL_OBJ_TYPE_MEDAL",
    "VAL_OBJ_TYPE_POST_TYPE",   "VAL_OBJ_TYPE_WISHMASTER",
    "VAL_OBJ_TYPE_QUEST",       "VAL_OBJ_TYPE_ZONE",
    "VAL_OBJ_TYPE_UNLOCK",      "VAL_OBJ_TYPE_MAP_MODIFIER",
    "VAL_OBJ_TYPE_SKILL",       "VAL_OBJ_TYPE_TABLE",
    "VAL_OBJ_TYPE_DEVICE",      "VAL_OBJ_TYPE_ACTION_GROUP",
    "VAL_OBJ_TYPE_CHARACTER_CLASS", "VAL_OBJ_TYPE_ASTRAL_SECTOR",
    "VAL_OBJ_TYPE_INSTANCED_EVENT", "VAL_OBJ_TYPE_LFG_DESTINATION",
    "VAL_OBJ_TYPE_STRONGHOLD_CATEGORY",
    "VAL_OBJ_TYPE_STRONGHOLD_PRODUCTION_SETTINGS"};
static_assert(reflect::namesCoverEnum<ValuedObjectType>(kValuedObjectTypeNames), "one name per enumerator");

// What one ValuedObject wraps.
//
// Trivially destructible on purpose, like every other handle here: Lua owns the
// storage and runs no destructor over it. The resource pointer is BORROWED from
// the run's ResourceTable, which outlives the Lua state.
struct ValuedObjectContents {
    ValuedObjectType type = ValuedObjectType::Unknown;
    // The object half: an item, a mount, a creature. Absent for the kinds whose
    // id is a resource or nothing at all.
    std::optional<ObjectSubject> subject{};
    // The resource half. Null for the object kinds.
    ResourceKind resourceKind = ResourceKind::Item;
    const ResourceInfo* resource = nullptr;
};

// The string apitype() answers for one of these. Named here because
// common.IsValuedObject is documented as the same question ("apitype( value )
// == ValuedObjectLua"), and two spellings of one name is how the two answers
// would drift apart.
inline constexpr const char* kValuedObjectApiType = "ValuedObjectLua";

void installValuedObjectType(LuaVm& vm);

// A ValuedObject wrapping `contents`.
void pushValuedObject(lua_State* L, ValuedObjectContents contents);
void pushPlayerValuedObject(lua_State* L, const QString& name, const QString& shard,
                            std::optional<std::int64_t> uniqueId);

// The shorthand for the common case: a resource of a known kind.
void pushValuedObject(lua_State* L, ValuedObjectType type, ResourceKind kind,
                      const ResourceInfo& resource);

// "common.CreateValuedObject( text, table, ... )" -- the one an ADDON makes,
// which wraps neither a resource nor a creature but a line of text and a table
// of its own. Both are kept in the userdata's environment rather than in the
// handle, so the wrapper stays trivially destructible and Lua collects what it
// holds: a C++ member would need a destructor Lua never runs.
//
// `textIndex` and `tableIndex` are stack positions, and either may be absent.
void pushCustomValuedObject(lua_State* L, int textIndex, int tableIndex);

// What the ValuedObject at `index` wraps, or nothing when the value is not one.
[[nodiscard]] std::optional<ValuedObjectContents> valuedObjectAt(lua_State* L, int index);

} // namespace aoui::emu
