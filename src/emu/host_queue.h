#pragma once

namespace aoui::emu {

class LuaVm;

// matchMaking.* and lfgLib.* -- the queues an avatar stands in, the battle one
// of them turns into, and the group a destination is assembled for.
//
// One installer for both because they are one subsystem: the reward record and
// the requirement list are shared verbatim, and both end in the avatar being
// sent somewhere.
void installQueueLibraries(LuaVm& vm);

} // namespace aoui::emu
