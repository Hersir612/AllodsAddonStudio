#pragma once

namespace aoui::emu {

class LuaVm;

// The rest of avatar.* -- the character sheet, the purse, reputations, death,
// the inventory's pockets, and the many corners of the interface that a run
// simply does not have open.
//
// The biggest library in the API by a wide margin, and it is not one subsystem
// but two dozen. What is answered for real here is what the world already
// models: the numbers on the sheet, the money in the bag, standing with the
// factions the fixture names, and whether the character is dead.
void installAvatarLibraries(LuaVm& vm);

} // namespace aoui::emu
