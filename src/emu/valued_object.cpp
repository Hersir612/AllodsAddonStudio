#include "emu/valued_object.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>

#include <lua.hpp>

#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// The marker on our metatable, exactly as ValuedText carries one: a userdata is
// ours only when its metatable says so.
constexpr const char* kMarkerField = "__aouiValuedObject";
constexpr const char* kRegistryKey = "aoui.valuedObject.metatable";

[[nodiscard]] ValuedObjectContents* boxAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, -1, kMarkerField);
    const bool ours = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return ours ? static_cast<ValuedObjectContents*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] ValuedObjectContents& checkBox(lua_State* L, int index) {
    ValuedObjectContents* const box = boxAt(L, index);
    if (box == nullptr) {
        luaL_argerror(L, index, "ValuedObject expected");
        std::unreachable();
    }
    return *box;
}

// The creature a wrapped subject names, when it names one at all.
[[nodiscard]] const WorldRoster::UnitSlot* wrappedUnit(lua_State* L,
                                                       const ValuedObjectContents& box) {
    if (!box.subject.has_value())
        return nullptr;
    const auto* const creature = std::get_if<CreatureRef>(&*box.subject);
    return creature == nullptr ? nullptr : worldOf(L).roster().find(creature->unit);
}

// The environment table an addon-made wrapper carries its text and its table
// in, left on the stack. Player wrappers also snapshot the fields they
// received: the sender need not be nearby when the chat line is displayed.
[[nodiscard]] bool pushCustomFields(lua_State* L, int index) {
    // NB rawget and not getfield. A userdata with no environment of its own
    // answers the GLOBAL table here, and a plain read of a missing key on that
    // one goes through the undeclared-global guard -- which reported
    // "aoui.custom" as an addon's mistake the first time this ran.
    lua_getfenv(L, index);
    if (lua_istable(L, -1) != 0) {
        lua_pushstring(L, "aoui.custom");
        lua_rawget(L, -2);
        const bool ours = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (ours)
            return true;
    }
    lua_pop(L, 1);
    return false;
}

int voGetType(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(checkBox(L, 1).type)));
    return 1;
}

// "тип / значение идентификатора" -- and the TYPE decides which of the three
// shapes it is. A wrapper around something with no id at all (a table, a zone)
// answers nothing, which is the honest reading of a blank cell in that table.
[[nodiscard]] const FixtureMount* wrappedMount(lua_State* L, const ValuedObjectContents& box) {
    const auto* ref = box.subject ? std::get_if<MountRef>(&*box.subject) : nullptr;
    return ref ? worldOf(L).mounts().at(ref->mount) : nullptr;
}

int voGetId(lua_State* L) {
    const ValuedObjectContents& box = checkBox(L, 1);
    // "table ... впоследствии может быть получено из ValuedObject методом
    // GetId()" -- an addon's own wrapper answers with the table it was made
    // from, whatever the table holds.
    if (pushCustomFields(L, 1)) {
        lua_pushstring(L, "id");
        lua_rawget(L, -2);
        lua_remove(L, -2);
        return lua_isnil(L, -1) != 0 ? (lua_pop(L, 1), 0) : 1;
    }
    switch (box.type) {
    case ValuedObjectType::Mount:
        if (const auto* mount = wrappedMount(L, box)) {
            pushWString(L, mount->name);
            return 1;
        }
        return 0;
    case ValuedObjectType::Creature:
        // "WString / имя существа".
        if (const WorldRoster::UnitSlot* const unit = wrappedUnit(L, box)) {
            pushWString(L, unit->unit.name);
            return 1;
        }
        return 0;
    default:
        break;
    }
    if (box.subject.has_value()) {
        pushObjectId(L, *box.subject);
        return 1;
    }
    if (box.resource != nullptr) {
        pushResourceId(L, box.resourceKind, *box.resource);
        return 1;
    }
    return 0;
}

[[nodiscard]] const FixtureItem* wrappedItem(lua_State* L, const ValuedObjectContents& box) {
    const auto* ref = box.subject ? std::get_if<ItemRef>(&*box.subject) : nullptr;
    return ref ? worldOf(L).items().find(ref->item) : nullptr;
}

// "ValuedObject возвращает текст и изображение, которыми обёртываемый объект
// может быть представлен в виджете" -- the label the client would draw.
int voGetText(lua_State* L) {
    const ValuedObjectContents& box = checkBox(L, 1);
    if (pushCustomFields(L, 1)) {
        lua_pushstring(L, "text");
        lua_rawget(L, -2);
        lua_remove(L, -2);
        if (const auto text = resolvedValuedTextAt(L, -1))
            pushWString(L, *text);
        return lua_isnil(L, -1) != 0 ? (lua_pop(L, 1), 0) : 1;
    }
    if (const auto* mount = wrappedMount(L, box)) {
        pushWString(L, mount->name);
        return 1;
    }
    if (const auto* item = wrappedItem(L, box)) {
        pushWString(L, item->name);
        return 1;
    }
    if (const WorldRoster::UnitSlot* const unit = wrappedUnit(L, box)) {
        pushWString(L, unit->unit.name);
        return 1;
    }
    if (box.resource == nullptr)
        return 0;
    pushWString(L, box.resource->name);
    return 1;
}

int voGetImage(lua_State* L) {
    const ValuedObjectContents& box = checkBox(L, 1);
    if (const auto* mount = wrappedMount(L, box); mount && !mount->imageRef.isEmpty()) {
        pushGameTextureId(L, mount->sysName.toStdString(), mount->imageRef.toStdString());
        return 1;
    }
    if (const auto* item = wrappedItem(L, box)) {
        pushGameTextureId(L, item->sysName.toStdString(), item->imageRef.toStdString());
        return 1;
    }
    if (box.resource && box.resourceKind == ResourceKind::Spell) {
        const auto& spells = worldOf(L).settings().spells;
        const auto it = std::ranges::find(spells, box.resource->sysName, &FixtureSpell::sysName);
        if (it != spells.end() && (!it->imageSysName.isEmpty() || !it->imageRef.isEmpty())) {
            const auto& key = it->imageSysName.isEmpty() ? it->sysName : it->imageSysName;
            pushGameTextureId(L, key.toStdString(), it->imageRef.toStdString());
            return 1;
        }
    }
    if (box.resource == nullptr || box.resource->imageSysName.empty())
        return 0;
    pushTextureId(L, box.resource->image, box.resource->imageSysName);
    return 1;
}

// "GetShardName" -- which shard the wrapped thing is on. Only a PLAYER is on
// one; everything else is a resource of the database and belongs to no shard.
int voGetShardName(lua_State* L) {
    const ValuedObjectContents& box = checkBox(L, 1);
    if (box.type != ValuedObjectType::Player) {
        lua_pushnil(L);
        return 1;
    }
    if (pushCustomFields(L, 1)) {
        lua_getfield(L, -1, "shard");
        lua_remove(L, -2);
        return 1;
    }
    pushWString(L, worldOf(L).settings().shardName);
    return 1;
}

void pushMetatable(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kRegistryKey);
    if (lua_istable(L, -1) != 0)
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, kMarkerField);
    // "Название типа и метатаблицы совпадают" for the resource family, and the
    // same holds here: apitype() reads this name.
    //
    // The name is NOT the page title. It used to be spelled "ValuedObject" by
    // analogy with the text and resource handles; the docs name the runtime
    // string outright in common.IsValuedObject ("следует использовать apitype(
    // value ) == ValuedObjectLua"), and the sibling card for ValuedText names
    // the plain "ValuedText" just as plainly. Two spellings in two cards is the
    // client's own inconsistency, and the emulator copies the client rather
    // than tidying it: an addon writes the documented comparison and it has to
    // hold. Same family as Sound2DLua and RelatedTextsLua, which the docs also
    // suffix.
    lua_pushstring(L, kValuedObjectApiType);
    lua_setfield(L, -2, "apitype");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"GetType", voGetType},
             {"GetId", voGetId},
             {"GetText", voGetText},
             {"GetImage", voGetImage},
             {"GetShardName", voGetShardName}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kRegistryKey);
}

} // namespace

void installValuedObjectType(LuaVm& vm) {
    lua_State* const L = vm.state();
    pushMetatable(L);
    lua_pop(L, 1);
    // Whoever reports a constant declares it: GetType answers one of these and
    // every caller compares against the name.
    for (const auto& [at, name] : std::views::enumerate(kValuedObjectTypeNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
}

void pushValuedObject(lua_State* L, ValuedObjectContents contents) {
    auto* const storage =
        static_cast<ValuedObjectContents*>(lua_newuserdata(L, sizeof(ValuedObjectContents)));
    std::construct_at(storage, contents);
    pushMetatable(L);
    lua_setmetatable(L, -2);
}

void pushValuedObject(lua_State* L, ValuedObjectType type, ResourceKind kind,
                      const ResourceInfo& resource) {
    pushValuedObject(L, ValuedObjectContents{.type = type, .resourceKind = kind,
                                             .resource = &resource});
}

void pushPlayerValuedObject(lua_State* L, const QString& name, const QString& shard,
                            std::optional<std::int64_t> uniqueId) {
    // Keep the identity on the Lua side; it outlives a locally visible creature.
    pushValuedObject(L, ValuedObjectContents{.type = ValuedObjectType::Player});
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "aoui.custom");
    if (uniqueId) {
        pushUniqueIdValue(L, *uniqueId);
        lua_setfield(L, -2, "id");
    }
    pushWString(L, name);
    lua_setfield(L, -2, "text");
    pushWString(L, shard);
    lua_setfield(L, -2, "shard");
    lua_setfenv(L, -2);
}

void pushCustomValuedObject(lua_State* L, int textIndex, int tableIndex) {
    // The positions are taken as they are: pushing the wrapper moves the top,
    // so a RELATIVE index would point at somebody else's value by the time it
    // is read. Both callers hand in positive indices, and this asserts that by
    // refusing anything else.
    const int text = textIndex > 0 ? textIndex : 0;
    const int table = tableIndex > 0 ? tableIndex : 0;
    const int top = lua_gettop(L);
    pushValuedObject(L, ValuedObjectContents{.type = ValuedObjectType::Table});
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "aoui.custom");
    if (text > 0 && text <= top && lua_isnoneornil(L, text) == 0) {
        lua_pushvalue(L, text);
        lua_setfield(L, -2, "text");
    }
    if (table > 0 && table <= top && lua_isnoneornil(L, table) == 0) {
        lua_pushvalue(L, table);
        lua_setfield(L, -2, "id");
    }
    lua_setfenv(L, -2);
}

std::optional<ValuedObjectContents> valuedObjectAt(lua_State* L, int index) {
    const ValuedObjectContents* const box = boxAt(L, index);
    return box == nullptr ? std::nullopt : std::optional{*box};
}

} // namespace aoui::emu
