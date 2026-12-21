#pragma once

#include <lua.hpp>

namespace aoui::emu {

// The flag belongs to the addon. A callback in a coroutine still runs
// inside the original frame handler and observes the same restrictions.
inline constexpr const char* kInFrameKey = "aoui.inframe";

[[nodiscard]] inline bool insideFrameHandler(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kInFrameKey);
    const bool inside = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return inside;
}

} // namespace aoui::emu
