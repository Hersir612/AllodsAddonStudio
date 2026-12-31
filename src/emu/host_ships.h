#pragma once

struct lua_State;

namespace aoui::emu {

class LuaVm;
struct FixtureShip;

[[nodiscard]] const FixtureShip* shipAt(lua_State* L, int at);

// hangar.* / transport.* / device.* / astral.* -- four views of one ship.
//
// Installed together because they answer about the same state: a device asked
// for its transport must name the ship the hangar listed, and the ship in
// flight is the one transport.* reports speeds for. Four installers over four
// models would make each of those a lookup across a seam.
void installShipLibraries(LuaVm& vm);

} // namespace aoui::emu
