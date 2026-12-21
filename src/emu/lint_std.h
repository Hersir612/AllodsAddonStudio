#pragma once

// The client's global surface, written as a luacheck standard.
//
// The addons' lint gate (the allods-lua-guidelines repository) vendors the
// result as luacheck/allods_runtime.lua and builds its profiles on top of it.
// Generated here because the emulator is the one place that knows the surface
// as a running whole: a hand-kept list in each addon's .luacheckrc is what let
// `std = "luajit"` wave os, io and coroutine through, none of which the client
// has.

#include <span>
#include <string>
#include <vector>

#include <QByteArray>

namespace aoui::io {
struct ApiSymbolDoc;
}

namespace aoui::emu {

struct GlobalSurface;

// The numeric constants the enum cards list, sorted and unique.
//
// Read from the cards, and this is also what completes the emulator's own API
// list: its patterns only took ALL-CAPS names, and a card lists
// ENUM_InterfaceToggle_Target_All the same way it lists ADDON_STATE_LOADED, so
// the mixed-case half of the enums never reached the wall until
// emu/api_names_gen.cpp appended what this finds. A line is a constant when it is an
// identifier, optionally bulleted or wrapped in list markup, followed by
// nothing, a comma or a description; quoted lines are TEXT enum values --
// strings, not globals -- and `_XXX` names are the docs' placeholders.
[[nodiscard]] std::vector<std::string>
documentedEnumConstants(const std::vector<io::ApiSymbolDoc>& cards);

// One enum card's constants in the order its lines list them, each once. The
// order is information: ENUM_UIBuffPriority "гарантирует строгий порядок (можно
// сравнивать как числа)", Low to Absolute, and an emulator that numbers the
// names alphabetically would rank Absolute below Low.
[[nodiscard]] std::vector<std::string> enumConstantsInCardOrder(const io::ApiSymbolDoc& card);

// Renders `surface` as a Lua chunk that returns a luacheck std table: plain
// globals as read-only names, library tables with their members as fields, so
// that a misspelt API call is a W143 at lint time rather than a call on nil in
// the game. `documentedConstants` joins the plain globals. What the client's
// documentation says it removes is left out even where this emulator's LuaJIT
// still carries it.
//
// Deterministic: the same input renders the same bytes, so a regenerated file
// differs from the committed one only where the surface did.
[[nodiscard]] QByteArray renderLuacheckStd(const GlobalSurface& surface,
                                           std::span<const std::string> documentedConstants = {});

} // namespace aoui::emu
