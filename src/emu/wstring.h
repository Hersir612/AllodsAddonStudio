#pragma once

#include <optional>

#include <QString>

struct lua_State;

namespace aoui::emu {

class LuaVm;

// WString -- the client's localizable string. Text never crosses the script
// boundary as a plain Lua string: userMods.ToWString boxes it, FromWString
// unboxes it, and apitype() reports "WString", which addons branch on. It is
// userdata rather than a table so that branch stays honest.
void installWStringType(LuaVm& vm);

void pushWString(lua_State* L, const QString& text);

// The text at `index` if it is a WString, else nullopt.
[[nodiscard]] std::optional<QString> asWString(lua_State* L, int index);

// The text at `index` whether it arrives boxed or as a plain string, which is
// what the forgiving client functions accept.
[[nodiscard]] std::optional<QString> asText(lua_State* L, int index);

// An argument that may arrive boxed (WString / ValuedText) or as a plain Lua
// string; empty when it is neither. One copy: widget methods and ValuedText
// methods read their text arguments identically, and two copies of that rule
// once drifted apart in comments alone.
[[nodiscard]] QString textArgument(lua_State* L, int index);

} // namespace aoui::emu
