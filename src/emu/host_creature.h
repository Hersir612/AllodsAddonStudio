#pragma once

namespace aoui::emu {

class LuaVm;

// The rest of unit.*: what a creature IS beside its bars and its class.
//
// Split from host_world.cpp, which owns the questions a frame asks every tick --
// name, health, level, distance. These are the ones a panel asks once and then
// draws around: which guild the player is in, what their patron is worth, which
// form they are in, which quest wants this mob dead, and which of their dress
// slots the account has unlocked.
void installCreatureLibraries(LuaVm& vm);

} // namespace aoui::emu
