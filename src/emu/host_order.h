#pragma once

namespace aoui::emu {

class LuaVm;

// order.* -- the Order the avatar belongs to, the daily bonuses its members vote
// for, and the ladders it is ranked on.
//
// Installed after the honest-empty registrations it replaces, so installLibrary's
// duplicate check reports any left behind rather than letting the later
// registration quietly win.
void installOrderLibraries(LuaVm& vm);

} // namespace aoui::emu
