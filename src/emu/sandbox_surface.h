#pragma once

#include <array>

namespace aoui::emu {

// Globals the client's sandbox does not provide. Reading any of them in-game
// throws and aborts the surrounding chunk, so the emulator must not offer a
// softer environment than the real one -- an addon that works here and dies
// in the client is worse than no emulator.
//
// In a header of its own because two readers need the one list: the VM that
// closes these names, and the check that the luacheck std written from the
// VM's surface (emu/lint_std.h) never lets one of them back in.
inline constexpr std::array kBannedGlobals{
    "dofile",  "loadfile", "loadstring", "load", "module", "newproxy", "print",
    "require", "package",  "io",         "os",   "debug",  "getfenv",  "setfenv"};

} // namespace aoui::emu
