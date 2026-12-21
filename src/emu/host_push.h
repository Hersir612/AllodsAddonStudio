#pragma once

#include <cstdint>
#include <optional>

struct lua_State;

namespace aoui::emu {

// Push helpers for record shapes that more than one host domain reports.
// One builder per documented shape: a second copy is a second chance to leave
// a field out, or to disagree with the first about an enum's base — which is
// exactly how two pushFullDateTime copies came to report a different wday for
// the same timestamp.

// "LuaFullDateTime" (LuaApi/LuaFullDateTime.html), built from Unix
// milliseconds without consulting a host clock or zone — a run's time is its
// own. Fields: y / m (1-based) / d / h / min / s / ms;
// wday: ENUM_DayOfWeek, Monday = 1 .. Sunday = 7; month: ENUM_Month, 0-based;
// sysMonth: the string spelling of ENUM_Month; overallMs: the input.
void pushFullDateTime(lua_State* L, std::int64_t unixMs);

// "GamePosition" (LuaApi/GamePosition.html): posX / posY / posZ.
void pushGamePosition(lua_State* L, double posX, double posY, double posZ);

// Sets `key` only when there is a value: "или nil" in the cards means the key
// is absent, not nil-valued.
void pushOptionalInt(lua_State* L, const std::optional<int>& value, const char* key);

} // namespace aoui::emu
