#pragma once

namespace aoui::emu {

class LuaVm;

// The five libraries that describe where a queue has SENT the avatar:
// battleground.* (the control points), dominationLib.* (the objectives),
// proceduralDungeonLib.* (the scenarios and their goals), dungeonChoice.* (the
// personal adventure being picked) and mwar.* (the Dominion ladder).
//
// One installer because they are one moment of the game under five names, and
// because they share the teams: a battleground mark is what a control point is
// captured by and what a Dominion round is scored for.
void installBattleLibraries(LuaVm& vm);

} // namespace aoui::emu
