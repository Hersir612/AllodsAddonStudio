#pragma once

namespace aoui::emu {

class LuaVm;

// mentor.* -- who is teaching whom, what the teaching pays, and the cooldowns
// that stop a player from churning through mentors.
//
// Installed after the honest-empty registrations it replaces, so installLibrary's
// duplicate check reports any left behind rather than letting the later
// registration quietly win.
void installMentorLibraries(LuaVm& vm);

} // namespace aoui::emu
