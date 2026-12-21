#pragma once

#include <optional>

#include <QString>
#include <lua.hpp>

// The small change given at the C++/Lua border of the PLUGIN host.
//
// The emulator's border helpers (emu/host_common.h) narrow numbers coming from
// an addon and are used here for exactly that; what they do not have is the
// other direction -- reading a named field out of a table the plugin returned,
// which is what a spec, a hook table and an options table all are. One place
// for it, because every "rawget, check the type, convert, pop" is four steps
// and the third copy is where the pop goes missing.
//
// Everything here reads with lua_rawget: a plugin's table is data, and a
// metatable that answers for missing keys would let a spec claim fields it does
// not have.
namespace aoui::plugin {

// Restores the stack to where it was, whatever the function did with it.
// Every reader below leaves the stack balanced on its own; this is for the
// callers that push a table, read several fields and return early.
class StackKeeper {
public:
    explicit StackKeeper(lua_State* state) : state_(state), top_(lua_gettop(state)) {}
    ~StackKeeper() { lua_settop(state_, top_); }

    StackKeeper(const StackKeeper&) = delete("a scope guard ends once, where it was made");
    StackKeeper& operator=(const StackKeeper&) = delete("a scope guard ends once, where it was made");
    StackKeeper(StackKeeper&&) = delete("a scope guard ends once, where it was made");
    StackKeeper& operator=(StackKeeper&&) = delete("a scope guard ends once, where it was made");

    [[nodiscard]] int top() const noexcept { return top_; }

private:
    lua_State* state_;
    int top_;
};

// Lua 5.1 -- and therefore LuaJIT -- has no lua_absindex. Pushing a key shifts
// every negative index by one, and the third hand-written
// `table < 0 ? table - 1 : table` is where that shift goes missing. The three
// pseudo-indices pass through untouched: they are not positions on the stack.
[[nodiscard]] inline int absIndex(lua_State* state, int index) {
    if (index > 0 || index <= LUA_REGISTRYINDEX)
        return index;
    return lua_gettop(state) + index + 1;
}

// A Lua string as a QString. Lua strings carry bytes, not a text encoding; the
// editor's own Lua is written by the editor's user in a UTF-8 file, so UTF-8 is
// the reading -- unlike an ADDON's sources, which may be cp1251 and are read
// through io::readLuaText before they ever reach a state.
[[nodiscard]] inline QString toQString(lua_State* state, int index) {
    std::size_t length = 0;
    const char* const text = lua_tolstring(state, index, &length);
    if (text == nullptr)
        return {};
    return QString::fromUtf8(text, static_cast<qsizetype>(length));
}

inline void pushQString(lua_State* state, const QString& text) {
    const QByteArray utf8 = text.toUtf8();
    lua_pushlstring(state, utf8.constData(), static_cast<std::size_t>(utf8.size()));
}

// `table[name]`, when it is a string. Absent and wrong-typed are the same
// answer on purpose: the caller says what a missing field means (a default, or
// a refusal naming the field), and it would say the same thing for a number
// where a name belongs.
[[nodiscard]] inline std::optional<QString> fieldString(lua_State* state, int table,
                                                        const char* name) {
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, at);
    if (lua_type(state, -1) != LUA_TSTRING)
        return std::nullopt;
    return toQString(state, -1);
}

[[nodiscard]] inline std::optional<bool> fieldBool(lua_State* state, int table, const char* name) {
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, at);
    if (lua_type(state, -1) != LUA_TBOOLEAN)
        return std::nullopt;
    return lua_toboolean(state, -1) != 0;
}

// Whether `table[name]` is a value of `wanted`. Asking the type without
// converting is what the hook walker needs: a table recurses, a function
// connects, anything else is the error that names the path.
[[nodiscard]] inline bool fieldIs(lua_State* state, int table, const char* name, int wanted) {
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, at);
    return lua_type(state, -1) == wanted;
}

// The type name Lua itself would print, for error messages that say what was
// found instead of only what was wanted.
[[nodiscard]] inline QString typeNameAt(lua_State* state, int index) {
    return QString::fromLatin1(lua_typename(state, lua_type(state, index)));
}

} // namespace aoui::plugin
