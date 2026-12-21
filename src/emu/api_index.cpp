#include "emu/api_index.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <lua.hpp>

namespace aoui::emu {

void ApiIndex::build(lua_State* state) {
    built_ = true;
    // Raw traversal throughout: the read guards sit on __index, and an indexed
    // read here would be reported as the addon asking for a name it never
    // asked for -- an instrument that changes what it measures.
    // One C function can be reachable by more than one path, and which path a
    // raw traversal reaches first depends on the string hash seed -- which is
    // per process. The smallest name wins, so both instruments name it the same
    // way in every run whatever the order was.
    const auto note = [this](const void* address, std::string name) {
        const auto [entry, fresh] = names_.emplace(address, name);
        if (!fresh && name < entry->second)
            entry->second = std::move(name);
    };

    lua_pushvalue(state, LUA_GLOBALSINDEX);
    const int globals = lua_gettop(state);
    lua_pushnil(state);
    while (lua_next(state, globals) != 0) {
        // The key is only read when it IS a string: lua_tostring on a number
        // key would convert it in place and break the traversal.
        if (lua_type(state, -2) != LUA_TSTRING) {
            lua_pop(state, 1);
            continue;
        }
        const std::string outer = lua_tostring(state, -2);
        if (lua_rawequal(state, -1, globals) != 0) {
            // _G holds itself, and descending into it would name every global
            // function twice ("type" and "_G.type").
            lua_pop(state, 1);
            continue;
        }
        if (lua_iscfunction(state, -1) != 0) {
            note(lua_topointer(state, -1), outer);
        } else if (lua_istable(state, -1) != 0) {
            lua_pushnil(state);
            while (lua_next(state, -2) != 0) {
                if (lua_type(state, -2) == LUA_TSTRING && lua_iscfunction(state, -1) != 0)
                    note(lua_topointer(state, -1), outer + "." + lua_tostring(state, -2));
                lua_pop(state, 1);
            }
        }
        lua_pop(state, 1);
    }
    lua_pop(state, 1);
}

std::string_view ApiIndex::nameOf(const void* address) const {
    const auto entry = names_.find(address);
    return entry == names_.end() ? std::string_view{} : std::string_view{entry->second};
}

std::vector<const void*> ApiIndex::addressesOf(std::string_view name) const {
    std::vector<const void*> out;
    for (const auto& [address, installed] : names_)
        if (installed == name)
            out.push_back(address);
    return out;
}

} // namespace aoui::emu
