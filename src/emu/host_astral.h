#pragma once

namespace aoui::emu {

class LuaVm;

// astral.* and astralUnit.*: the map a ship flies through.
//
// Split from installShipLibraries, which keeps the hangar, the transport and
// the devices bolted to it. The split is by SIZE and not by domain -- the
// astral is still where the ship is -- and the two installers share one world,
// so a sector the map lists is the sector the hangar's ship is standing in.
void installAstralLibraries(LuaVm& vm);

} // namespace aoui::emu
