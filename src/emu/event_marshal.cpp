#include "emu/event_marshal.h"

#include <cstddef>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/peer_widgets.h"
#include "emu/resource_ids.h"
#include "emu/world_ids.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// The tables currently being walked, by address. Only ANCESTORS: the same table
// reached twice from two branches is a copy made twice, which is what the
// client's own copy does; a table that contains itself is the cycle the card
// forbids.
using Ancestors = std::vector<const void*>;

struct Budget {
    int keysLeft = kMaxPayloadKeys;
};

// Lua 5.1 (and so LuaJIT) has no lua_absindex; event_bus.cpp carries the same
// three lines for the same reason.
[[nodiscard]] int absIndex(lua_State* L, int index) {
    return index > 0 || index <= LUA_REGISTRYINDEX ? index : lua_gettop(L) + index + 1;
}

[[nodiscard]] QString typeNameAt(lua_State* L, int index) {
    return QString::fromUtf8(lua_typename(L, lua_type(L, index)));
}

[[nodiscard]] MarshalRefusal copyValue(lua_State* from, int index, lua_State* to, int depth,
                                       Ancestors& ancestors, Budget& budget);

[[nodiscard]] MarshalRefusal copyTable(lua_State* from, int index, lua_State* to, int depth,
                                       Ancestors& ancestors, Budget& budget) {
    if (depth > kMaxPayloadDepth)
        return {QStringLiteral("tables nested deeper than %1").arg(kMaxPayloadDepth)};
    // Room to work in, on both stacks, ASKED FOR rather than assumed.
    //
    // A C function is only guaranteed LUA_MINSTACK free slots, and this walk
    // holds a key and a value per level on the source and uses extra slots on
    // the destination when it creates userdata and a new metatable.
    // The payload is an ADDON's table -- untrusted input --
    // so "eight levels will fit" is exactly the kind of assumption an addon
    // gets to disprove. Refused as a value, never as a crash.
    constexpr int kSlotsPerLevel = 8;
    if (lua_checkstack(from, kSlotsPerLevel) == 0 || lua_checkstack(to, kSlotsPerLevel) == 0)
        return {QStringLiteral("more nesting than the Lua stack can hold")};
    const void* const identity = lua_topointer(from, index);
    for (const void* seen : ancestors)
        if (seen == identity)
            return {QStringLiteral("a table that contains itself")};
    ancestors.push_back(identity);
    lua_newtable(to);
    const int destination = lua_gettop(to);
    lua_pushnil(from);
    while (lua_next(from, index) != 0) {
        // key at -2, value at -1, both on `from`.
        if (budget.keysLeft-- <= 0) {
            lua_pop(from, 2);
            ancestors.pop_back();
            lua_pop(to, 1);
            return {QStringLiteral("more than %1 keys in all").arg(kMaxPayloadKeys)};
        }
        // The sender and destination can be one stack. Keep positive indices
        // before pushing the copy of the key above the original value.
        const int valueIndex = lua_gettop(from);
        const int keyType = lua_type(from, -2);
        const auto fail = [&](const QString& why) {
            lua_pop(from, 2);
            ancestors.pop_back();
            lua_pop(to, 1);
            return MarshalRefusal{why};
        };
        if (keyType == LUA_TSTRING) {
            std::size_t length = 0;
            const char* const text = lua_tolstring(from, -2, &length);
            if (length == 0 || length > static_cast<std::size_t>(kMaxPayloadKeyLength))
                return fail(QStringLiteral("a string key of %1 character(s)").arg(length));
            lua_pushlstring(to, text, length);
        } else if (keyType == LUA_TNUMBER) {
            const int key = intFromStack(from, -2);
            if (lua_tonumber(from, -2) != key)
                return fail(QStringLiteral("a numeric key outside the int32 range"));
            lua_pushinteger(to, key);
        } else {
            return fail(QStringLiteral("a key of type %1").arg(typeNameAt(from, -2)));
        }
        // The value goes on top of the key, so a refusal has to unwind both.
        if (const MarshalRefusal refused =
                copyValue(from, valueIndex, to, depth + 1, ancestors, budget);
            !refused.ok()) {
            lua_pop(to, 1); // the key
            return fail(refused.why);
        }
        lua_rawset(to, destination);
        lua_pop(from, 1); // the value; the key stays for lua_next
    }
    ancestors.pop_back();
    return {};
}

MarshalRefusal copyValue(lua_State* from, int index, lua_State* to, int depth,
                         Ancestors& ancestors, Budget& budget) {
    switch (lua_type(from, index)) {
        case LUA_TNIL: lua_pushnil(to); return {};
        case LUA_TBOOLEAN: lua_pushboolean(to, lua_toboolean(from, index)); return {};
        case LUA_TNUMBER: lua_pushnumber(to, lua_tonumber(from, index)); return {};
        case LUA_TSTRING: {
            std::size_t length = 0;
            const char* const text = lua_tolstring(from, index, &length);
            lua_pushlstring(to, text, length);
            return {};
        }
        case LUA_TTABLE: return copyTable(from, index, to, depth, ancestors, budget);
        case LUA_TUSERDATA:
            // A local event can retain a registered handle from its own VM,
            // even when a foreign VM has no way to bind that object.
            if (from == to && lua_getmetatable(from, index) != 0) {
                lua_getfield(from, -1, "apitype");
                const bool registered = lua_type(from, -1) == LUA_TSTRING;
                lua_pop(from, 2);
                if (registered) {
                    lua_pushvalue(from, index);
                    return {};
                }
            }
            if (const auto text = asWString(from, index)) {
                pushWString(to, *text);
                return {};
            }
            if (const auto id = uniqueIdValueAt(from, index)) {
                pushUniqueIdValue(to, *id);
                return {};
            }
            if (copyResourceId(from, index, to) || copyPeerWidget(from, index, to))
                return {};
            break;
        default: break;
    }
    return {QStringLiteral("a value of type %1").arg(typeNameAt(from, index))};
}

} // namespace

MarshalRefusal copyEventPayload(lua_State* from, int index, lua_State* to) {
    const int absolute = absIndex(from, index);
    if (lua_type(from, absolute) != LUA_TTABLE) {
        lua_newtable(to); // the same empty table the sender's own bus gets
        return {};
    }
    Ancestors ancestors;
    Budget budget;
    return copyTable(from, absolute, to, 1, ancestors, budget);
}

} // namespace aoui::emu
