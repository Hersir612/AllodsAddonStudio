#pragma once


#include "emu/world_ids.h"

struct lua_State;

namespace aoui::emu {

class LuaVm;
class WorldHost;

// The private seam of the host_world.cpp split. host_world.cpp kept the
// WorldHost engine, the identity-handle machinery and the install() skeleton;
// the Lua boundary functions moved out along the file's own section markers
// into host_world_units.cpp (object.* / unit.* / avatar.* readers),
// host_world_party.cpp (group.* / raid.* / loot.* actions) and
// host_world_mission.cpp (mission.* scenes and dates, common.* clock).
// Everything here is shared by at least two of those TUs and nothing else:
// it is not part of the emulator's public surface, so no other file may
// include it.

// "гнев ... 0..100" -- the client's rage gauge bounds. Named once so the
// reader and the dock's knob cannot clamp to two different ranges.
inline constexpr int kMaxRage = 100;

// The world host a Lua state answers for -- the registry lookup behind the
// public worldOf(). Defined in host_world.cpp beside the key it reads.
[[nodiscard]] WorldHost& hostOf(lua_State* L);

// The handle at `index`, or null when the value there is not one of ours.
[[nodiscard]] const ObjectSubject* objectIdAt(lua_State* L, int index);

// The three halves of WorldHost::install() that moved out with their
// functions. Called by install() in the exact spots the inline registration
// blocks used to occupy -- installLibrary overwrites, so the call order IS
// the behaviour and none of the three may move relative to the other
// installers.
void installWorldUnitLibraries(LuaVm& vm);
void installWorldPartyLibraries(LuaVm& vm);
void installWorldMissionLibraries(LuaVm& vm);

} // namespace aoui::emu
