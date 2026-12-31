#include "emu/lua_string.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <utility>

#include <lua.hpp>

#include "io/cp1251.h"
#include "io/lua_text.h"

namespace aoui::emu {
namespace {

constexpr const char* kEncodingKey = "aoui.script_encoding";

// Where a plain string's bytes are, as a view; empty when it is not one.
[[nodiscard]] QByteArrayView bytesAt(lua_State* L, int index) {
    std::size_t length = 0;
    const char* const data = lua_tolstring(L, index, &length);
    if (data == nullptr)
        return {};
    return {data, static_cast<qsizetype>(length)};
}

} // namespace

// Stored as the enumerator's value, not as a flag: a third encoding would
// otherwise read back as one of these two.
void setScriptEncoding(lua_State* L, io::LuaEncoding encoding) {
    lua_pushinteger(L, std::to_underlying(encoding));
    lua_setfield(L, LUA_REGISTRYINDEX, kEncodingKey);
}

// Anything but the Cp1251 value -- nothing stored yet included -- is UTF-8.
io::LuaEncoding scriptEncoding(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kEncodingKey);
    const bool cp1251 = lua_type(L, -1) == LUA_TNUMBER &&
                        lua_tonumber(L, -1) == static_cast<lua_Number>(std::to_underlying(io::LuaEncoding::Cp1251));
    lua_pop(L, 1);
    return cp1251 ? io::LuaEncoding::Cp1251 : io::LuaEncoding::Utf8;
}

QString textFromLuaBytes(lua_State* L, QByteArrayView bytes) {
    return io::decodeLuaBytesAs(bytes, scriptEncoding(L));
}

QByteArray luaBytesFromText(lua_State* L, QStringView text) {
    return scriptEncoding(L) == io::LuaEncoding::Cp1251 ? io::encodeCp1251Lossy(text)
                                                        : text.toUtf8();
}

std::expected<QByteArray, QString> encodeLuaSource(lua_State* L, QStringView source) {
    if (!source.isValidUtf16())
        return std::unexpected(QStringLiteral("Invalid Unicode in Lua source"));
    if (scriptEncoding(L) == io::LuaEncoding::Utf8)
        return source.toUtf8();
    if (auto bytes = io::encodeCp1251(source))
        return std::move(*bytes);
    return std::unexpected(QStringLiteral("Lua source contains characters outside Windows-1251"));
}

std::optional<QString> luaTextAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING && lua_type(L, index) != LUA_TNUMBER)
        return std::nullopt;
    return textFromLuaBytes(L, bytesAt(L, index));
}

QString checkLuaText(lua_State* L, int index) {
    std::size_t length = 0;
    const char* const data = luaL_checklstring(L, index, &length);
    return textFromLuaBytes(L, QByteArrayView(data, static_cast<qsizetype>(length)));
}

QString optLuaText(lua_State* L, int index, QStringView fallback) {
    if (lua_isnoneornil(L, index))
        return fallback.toString();
    return checkLuaText(L, index);
}

void pushLuaText(lua_State* L, QStringView text) {
    const QByteArray bytes = luaBytesFromText(L, text);
    lua_pushlstring(L, bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

} // namespace aoui::emu
