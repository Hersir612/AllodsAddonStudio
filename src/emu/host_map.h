#pragma once

namespace aoui::emu {

class LuaVm;

// cartographer.* whole, plus the two map-shaped calls that live in other
// libraries: objects.GetTracks/GetTrackInfo (what is being followed in the zone
// around the avatar) and rules.GetZonesMaps (which maps the calendar offers).
//
// Installed after the honest-empty registrations it replaces, so installLibrary's
// duplicate check reports any that were left behind rather than letting the
// later registration quietly win.
void installMapLibraries(LuaVm& vm);

} // namespace aoui::emu
