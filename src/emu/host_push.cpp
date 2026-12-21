#include "emu/host_push.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>

#include <QDate>
#include <QDateTime>
#include <QTime>
#include <QTimeZone>

#include <lua.hpp>

#include "emu/world_rules.h" // kMonthNames: sysMonth is the month by name

namespace aoui::emu {

void pushFullDateTime(lua_State* L, std::int64_t unixMs) {
    // Explicit UTC: pure arithmetic on the input, no host clock and no host
    // zone. Qt's dayOfWeek() is Monday=1..Sunday=7 — the ENUM_DayOfWeek base
    // (EnumDayOfWeek.html lists Monday first, "начиная с 1"); the hand-rolled
    // Sunday-first formula this replaces reported every wday one day off.
    const QDateTime stamp = QDateTime::fromMSecsSinceEpoch(unixMs, QTimeZone::UTC);
    const QDate date = stamp.date();
    const QTime time = stamp.time();

    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"y", date.year()},
             {"m", date.month()},
             {"d", date.day()},
             {"h", time.hour()},
             {"min", time.minute()},
             {"s", time.second()},
             {"ms", time.msec()},
             {"wday", date.dayOfWeek()},
             {"month", date.month() - 1}}) { // "месяц начала события с 0"
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(unixMs));
    lua_setfield(L, -2, "overallMs");
    lua_pushstring(L, kMonthNames.at(static_cast<std::size_t>(date.month() - 1)));
    lua_setfield(L, -2, "sysMonth");
}

void pushGamePosition(lua_State* L, double posX, double posY, double posZ) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"posX", posX}, {"posY", posY}, {"posZ", posZ}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
}

void pushOptionalInt(lua_State* L, const std::optional<int>& value, const char* key) {
    if (!value.has_value())
        return; // "или nil" means the key is absent, not nil-valued
    lua_pushinteger(L, *value);
    lua_setfield(L, -2, key);
}

} // namespace aoui::emu
