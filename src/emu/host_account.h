#pragma once

namespace aoui::emu {

class LuaVm;

// premiumLib.*, questionLib.*, wheelOfLoot.* and the lottery half of mission.*.
//
// Four libraries in one installer because they are four faces of the same
// thing: none of them is part of the world an avatar walks around in, all four
// are answered by the ACCOUNT, and they share the shape of everything a shop
// screen shows -- a list of steps, what has been collected, and what is still
// on offer.
void installAccountLibraries(LuaVm& vm);

} // namespace aoui::emu
