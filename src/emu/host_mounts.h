#pragma once

namespace aoui::emu {

class LuaVm;

// mount.* -- the stable, its animals and their skins.
//
// Installed after the world's own libraries for the reason every host file is:
// installLibrary overwrites what the API wall left, and the order of the
// installers is the order the overwrites happen in. Nothing here shares a name
// with another library, so this one has no ordering constraint of its own.
void installMountLibraries(LuaVm& vm);

} // namespace aoui::emu
