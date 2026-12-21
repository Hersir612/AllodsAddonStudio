#include "emu/wstring.h"

#include "emu/host_common.h"

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>

#include <lua.hpp>

#include "emu/lua_string.h"
#include "emu/lua_vm.h"

namespace aoui::emu {
namespace {

constexpr const char* kMetaKey = "aoui.wstring.meta";

[[nodiscard]] QString* boxAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_objlen(L, index) != sizeof(QString) ||
        lua_getmetatable(L, index) == 0)
        return nullptr;
    lua_getfield(L, LUA_REGISTRYINDEX, kMetaKey);
    const bool ours = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return ours ? static_cast<QString*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] QString& checkBox(lua_State* L, int index) {
    QString* const text = boxAt(L, index);
    if (text == nullptr) {
        luaL_argerror(L, index, "WString expected");
        std::unreachable();
    }
    return *text;
}

int wsIsEmpty(lua_State* L) {
    lua_pushboolean(L, checkBox(L, 1).isEmpty() ? 1 : 0);
    return 1;
}

int wsToLower(lua_State* L) {
    pushWString(L, checkBox(L, 1).toLower());
    return 1;
}

int wsToUpper(lua_State* L) {
    pushWString(L, checkBox(L, 1).toUpper());
    return 1;
}

// ToAbbr() -- "конвертирует строку в аббревиатуру (сумма первых букв каждого
// слова)". A shard called "Тенсес Прайм" abbreviates to "ТП", which is what a
// cross-shard roster puts in front of a name where the full one would not fit.
int wsToAbbr(lua_State* L) {
    QString out;
    bool afterSpace = true;
    for (const QChar ch : checkBox(L, 1)) {
        if (ch.isSpace()) {
            afterSpace = true;
            continue;
        }
        if (afterSpace)
            out.append(ch);
        afterSpace = false;
    }
    pushWString(L, out);
    return 1;
}

int wsToInt(lua_State* L) {
    bool ok = false;
    const int value = checkBox(L, 1).toInt(&ok);
    if (ok)
        lua_pushinteger(L, value);
    else
        lua_pushnil(L);
    return 1;
}

int wsCompare(lua_State* L) {
    const QString& self = checkBox(L, 1);
    const auto other = asText(L, 2);
    if (!other || !(lua_isnoneornil(L, 3) || lua_isboolean(L, 3))) {
        lua_pushnil(L);
        return 1;
    }
    const bool ignoreCase = lua_toboolean(L, 3) != 0;
    lua_pushinteger(L, QString::compare(self, *other,
                                        ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive));
    return 1;
}

// Ordering, so a WString can be sorted. For example, UniverseMeter
// sorts its damage list with `TCombatant.GetName(A) < TCombatant.GetName(B)`
// and the client answers it -- stock Lua raises "attempt to compare two
// userdata values" without a metamethod. Case-sensitive, like Compare's
// default, and only between two WStrings: Lua only consults __lt when both
// operands share it, so a comparison against a plain string never arrives here.
int wsLess(lua_State* L) {
    lua_pushboolean(L, QString::compare(checkBox(L, 1), checkBox(L, 2)) < 0 ? 1 : 0);
    return 1;
}

int wsLessEqual(lua_State* L) {
    lua_pushboolean(L, QString::compare(checkBox(L, 1), checkBox(L, 2)) <= 0 ? 1 : 0);
    return 1;
}

int wsIsContain(lua_State* L) {
    const QString& self = checkBox(L, 1);
    const auto part = asText(L, 2);
    if (!part || !(lua_isnoneornil(L, 3) || lua_isboolean(L, 3))) {
        lua_pushnil(L);
        return 1;
    }
    const bool ignoreCase = lua_toboolean(L, 3) != 0;
    lua_pushboolean(
        L, self.contains(*part, ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive) ? 1 : 0);
    return 1;
}

int wsTruncate(lua_State* L) {
    const QString& self = checkBox(L, 1);
    // Both come from the script and one of them becomes a string's LENGTH:
    // bounded before any arithmetic, so that `math.huge` asks for no 2^63
    // dots and a negative count subtracts nothing. The dots are part of the
    // limit, never more than it.
    const qsizetype limit = std::max<qsizetype>(0, int64Argument(L, 2));
    constexpr qsizetype kDefaultDots = 3;
    const qsizetype dots = std::clamp<qsizetype>(int64ArgumentOr(L, 3, kDefaultDots), 0, limit);
    if (self.size() <= limit) {
        pushWString(L, self);
        return 1;
    }
    const qsizetype keep = limit > dots ? limit - dots : 0;
    auto prefix = QStringView(self).first(keep);
    if (lua_isnoneornil(L, 4) || lua_toboolean(L, 4) != 0) {
        const auto blank = [](QChar ch) { return ch == u' ' || ch == u'\t'; };
        while (!prefix.isEmpty() && blank(prefix.front()))
            prefix = prefix.sliced(1);
        while (!prefix.isEmpty() && blank(prefix.back()))
            prefix.chop(1);
    }
    pushWString(L, prefix.toString() + QString(dots, u'.'));
    return 1;
}

int wsLength(lua_State* L) {
    lua_pushinteger(L, checkBox(L, 1).size());
    return 1;
}

int wsToString(lua_State* L) {
    pushLuaText(L, checkBox(L, 1));
    return 1;
}

int wsEquals(lua_State* L) {
    const QString* const self = boxAt(L, 1);
    const QString* const other = boxAt(L, 2);
    lua_pushboolean(L, (self != nullptr && other != nullptr && *self == *other) ? 1 : 0);
    return 1;
}

int wsConcat(lua_State* L) {
    const auto left = asText(L, 1);
    const auto right = asText(L, 2);
    if (!left || !right)
        return luaL_error(L, "cannot concatenate a WString with that value");
    pushWString(L, *left + *right);
    return 1;
}

int wsCollect(lua_State* L) {
    if (auto* const text = boxAt(L, 1))
        std::destroy_at(text);
    return 0;
}

void pushMetatable(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kMetaKey);
    if (!lua_isnil(L, -1))
        return;
    lua_pop(L, 1);

    lua_newtable(L);
    lua_pushstring(L, "WString");
    lua_setfield(L, -2, "apitype");
    lua_pushliteral(L, "WString");
    lua_setfield(L, -2, "__metatable");
    lua_pushcfunction(L, wsToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, wsEquals);
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, wsLess);
    lua_setfield(L, -2, "__lt");
    lua_pushcfunction(L, wsLessEqual);
    lua_setfield(L, -2, "__le");
    lua_pushcfunction(L, wsLength);
    lua_setfield(L, -2, "__len");
    lua_pushcfunction(L, wsConcat);
    lua_setfield(L, -2, "__concat");
    lua_pushcfunction(L, wsCollect);
    lua_setfield(L, -2, "__gc");

    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"IsEmpty", wsIsEmpty}, {"ToLower", wsToLower},   {"ToUpper", wsToUpper},
             {"ToInt", wsToInt},     {"Compare", wsCompare},   {"IsContain", wsIsContain},
             {"Truncate", wsTruncate}, {"ToAbbr", wsToAbbr}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");

    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kMetaKey);
}

} // namespace

void installWStringType(LuaVm& vm) { pushMetatable(vm.state()); lua_pop(vm.state(), 1); }

void pushWString(lua_State* L, const QString& text) {
    auto* const storage = static_cast<QString*>(lua_newuserdata(L, sizeof(QString)));
    std::construct_at(storage, text);
    pushMetatable(L);
    lua_setmetatable(L, -2);
}

std::optional<QString> asWString(lua_State* L, int index) {
    const QString* const text = boxAt(L, index);
    return text != nullptr ? std::optional<QString>(*text) : std::nullopt;
}

// A plain string is read in the addon's own encoding (emu/lua_string.h): a
// cp1251 literal reaching ToWString or SetVal is Cyrillic, not U+FFFD.
std::optional<QString> asText(lua_State* L, int index) {
    if (const auto boxed = asWString(L, index))
        return boxed;
    if (lua_type(L, index) == LUA_TSTRING)
        return luaTextAt(L, index);
    return std::nullopt;
}

QString textArgument(lua_State* L, int index) {
    if (const auto text = asText(L, index))
        return *text;
    return luaTextAt(L, index).value_or(QString());
}

} // namespace aoui::emu
