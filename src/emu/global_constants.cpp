#include "emu/global_constants.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <lua.hpp>

#include "emu/api_stubs.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"

namespace aoui::emu {
namespace {
constexpr const char* kScope = "aoui.globalConstants";

[[nodiscard]] GlobalConstants* scopeOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kScope);
    auto* const scope = static_cast<GlobalConstants*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return scope;
}

[[nodiscard]] std::string_view nameAt(lua_State* L, int key) {
    std::size_t length = 0;
    const char* const name = lua_tolstring(L, key, &length);
    return {name, length};
}

int hasConstant(lua_State* L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    const auto occupied = scopeOf(L)->occupied(nameAt(L, 1));
    if (!occupied.has_value())
        return luaL_error(L, "could not check the global name in another addon");
    lua_pushboolean(L, *occupied ? 1 : 0);
    return 1;
}

int defineConstant(lua_State* L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    luaL_checktype(L, 2, LUA_TNUMBER);
    const int value = intFromStack(L, 2);
    if (static_cast<double>(value) != lua_tonumber(L, 2))
        return luaL_argerror(L, 2, "an exact int is required");
    const auto name = nameAt(L, 1);
    if (name.empty() || name.contains('\0'))
        return luaL_argerror(L, 1, "a nonempty global name without NUL is required");
    const auto result = scopeOf(L)->define(name, value);
    if (result == GlobalConstants::Definition::Occupied)
        return luaL_error(L, "global name '%s' is already occupied", lua_tostring(L, 1));
    if (result == GlobalConstants::Definition::Unavailable)
        return luaL_error(L, "could not check the global name in another addon");
    return 0;
}

int readConstant(lua_State* L) {
    if (const auto value = userGlobalConstant(L, 2))
        lua_pushinteger(L, *value);
    else
        lua_pushnil(L);
    return 1;
}

struct NameProbe {
    std::string_view key{};
    bool occupied = false;
};

int checkMemberName(lua_State* L) {
    auto& probe = *static_cast<NameProbe*>(lua_touserdata(L, 1));
    lua_pushlstring(L, probe.key.data(), probe.key.size());
    lua_rawget(L, LUA_GLOBALSINDEX);
    probe.occupied = !lua_isnil(L, -1) || isGlobalDeclared(L, probe.key);
    return 0;
}
} // namespace

std::optional<int> GlobalConstants::find(std::string_view name) const {
    const auto it = values_.find(name);
    return it == values_.end() ? std::nullopt : std::optional{it->second};
}

std::optional<bool> GlobalConstants::occupied(std::string_view name) const {
    // A raw variable/function in any member would hide the new constant in
    // that VM. A declared nil is reserved too. Protect the other VM's stack:
    // even interning the key can allocate in it.
    if (name == kMainFormGlobal || values_.contains(name) ||
        std::ranges::contains(ApiNames::builtin().constants, name))
        return true;
    NameProbe probe{.key = name};
    for (lua_State* member : members_) {
        if (lua_cpcall(member, checkMemberName, &probe) != 0) {
            lua_pop(member, 1); // the failed probe's error in that VM
            return std::nullopt;
        }
        if (probe.occupied)
            return true;
    }
    return false;
}

GlobalConstants::Definition GlobalConstants::define(std::string_view name, int value) {
    const auto taken = occupied(name);
    if (!taken.has_value())
        return Definition::Unavailable;
    if (*taken)
        return Definition::Occupied;
    return values_.try_emplace(std::string(name), value).second ? Definition::Added
                                                                : Definition::Occupied;
}

std::optional<int> userGlobalConstant(lua_State* L, int key) {
    if (lua_type(L, key) == LUA_TSTRING)
        if (const auto* scope = scopeOf(L))
            return scope->find(nameAt(L, key));
    return std::nullopt;
}

void LuaVm::installGlobalConstants(std::shared_ptr<GlobalConstants> scope) {
    constants_ = std::move(scope);
    constants_->members_.push_back(state_);
    lua_pushlightuserdata(state_, constants_.get());
    lua_setfield(state_, LUA_REGISTRYINDEX, kScope);
    // The client VM's __newindex already guards assignments. Reads need to
    // work before installReadGuards as well; that guard uses the same lookup.
    lua_getmetatable(state_, LUA_GLOBALSINDEX);
    lua_pushcfunction(state_, readConstant);
    lua_setfield(state_, -2, "__index");
    lua_pop(state_, 1);
    declareGlobal("HasGlobalConst", [](lua_State* L) { lua_pushcfunction(L, hasConstant); });
    declareGlobal("GlobalConst", [](lua_State* L) { lua_pushcfunction(L, defineConstant); });
}

} // namespace aoui::emu
