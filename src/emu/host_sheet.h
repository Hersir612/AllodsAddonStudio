#pragma once

struct lua_State;

namespace aoui::emu {

class LuaVm;
struct FixtureStat;

// The character sheet half of avatar.*: the stats, the skills, the
// proficiencies, the class mechanic's variables, the account's unlocks and the
// rates the shard is running.
//
// Split from host_avatar.cpp, which keeps what the avatar DOES. These are what
// it IS, and they share one record: "возвращаемые значения как в
// avatar.GetInnateStats()" appears on six of these cards, so the stat entry is
// written once here and every one of them answers it.
void installSheetLibraries(LuaVm& vm);

// The stat record itself, for a caller outside the sheet.
//
// Exported rather than copied, and that is the point of the record existing at
// all: "возвращаемые значения как в avatar.GetInnateStats()" is now on SEVEN
// cards, and itemLib.GetBonus is one of them. A second pusher would be a second
// answer to one documented shape, free to drift a field at a time.
void pushInnateStat(lua_State* L, const FixtureStat& stat);

} // namespace aoui::emu
