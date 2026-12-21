#pragma once

#include <optional>
#include <span>

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

#include "io/lua_text.h"

struct lua_State;

// Text crossing the Lua boundary as a PLAIN string, in the addon's encoding.
//
// The client hands a script's bytes to Lua untouched, so a literal in a cp1251
// script is cp1251 bytes, and the client's own conversions (userMods.ToWString,
// FromWString, every text argument of a widget) read and write that same ANSI
// encoding. Half the corpus is written that way; the other half is UTF-8, which
// the emulator always assumed -- and a cp1251 literal then decoded to U+FFFD
// ("◆?" on screen: TetraMeter's «Урон», «—», «Рейд»), while FromWString handed
// back UTF-8 that never equalled the addon's own cp1251 keys.
//
// The encoding is the ADDON's, decided once before its first script runs
// (detectScriptEncoding) and kept in the VM's registry, so both directions
// agree for the whole run: a string FromWString gives out and a literal typed
// next to it concatenate into one valid cp1251 string, which a per-string
// guess could not promise (a short cp1251 word can be valid UTF-8 by chance --
// «Ри» is D0 B8, which UTF-8 reads as «и»).
//
// Everything that turns a Lua string into text for the addon's eyes, or text
// into a Lua string, goes through here; WStrings are text already and do not.
namespace aoui::emu {

// The encoding of this VM's plain strings; UTF-8 until a run sets it.
void setScriptEncoding(lua_State* L, io::LuaEncoding encoding);
[[nodiscard]] io::LuaEncoding scriptEncoding(lua_State* L);

// cp1251 as soon as one of the addon's SOURCE scripts is not valid UTF-8 (the
// rule io::decodeLuaBytes applies to a single file); UTF-8 otherwise. Compiled
// chunks do not vote: bytecode is binary and never valid UTF-8, so an addon
// shipped as .luac alone keeps the UTF-8 the emulator always gave it.
[[nodiscard]] io::LuaEncoding detectScriptEncoding(std::span<const QByteArray> sources);

// Bytes of a plain Lua string <-> text, in the VM's encoding. A character
// cp1251 has no byte for becomes '?', as the Windows ANSI conversion does.
[[nodiscard]] QString textFromLuaBytes(lua_State* L, QByteArrayView bytes);
[[nodiscard]] QByteArray luaBytesFromText(lua_State* L, QStringView text);

// The string at `index` as text, or nullopt when it is not a string. Numbers
// count, as lua_tolstring converts them -- the forgiving reading the client's
// text arguments give.
[[nodiscard]] std::optional<QString> luaTextAt(lua_State* L, int index);

// luaL_checklstring / luaL_optlstring, decoded.
[[nodiscard]] QString checkLuaText(lua_State* L, int index);
[[nodiscard]] QString optLuaText(lua_State* L, int index, QStringView fallback = {});

// Push `text` as a plain Lua string in the VM's encoding.
void pushLuaText(lua_State* L, QStringView text);

} // namespace aoui::emu
