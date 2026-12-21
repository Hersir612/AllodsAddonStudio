#pragma once

namespace aoui::emu {

class LuaVm;

// options.* -- the client's settings screen: pages of groups of blocks of
// options, the values each option holds, and the six writers that move them.
//
// Installed after the honest-empty registrations it replaces, so installLibrary's
// duplicate check reports any left behind rather than letting the later
// registration quietly win.
void installOptionLibraries(LuaVm& vm);

} // namespace aoui::emu
