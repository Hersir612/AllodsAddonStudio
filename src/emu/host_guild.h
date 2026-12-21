#pragma once

namespace aoui::emu {

class LuaVm;

// guild.* -- the guild, its members and their ranks.
//
// Installed after the world's own libraries, like every other host file. It
// overwrites the three entries host_world already answered (IsExist, GetName,
// GetTexture), which is deliberate: those were the whole guild before there was
// one, and installLibrary's duplicate check is what makes the overlap visible
// rather than silent.
void installGuildLibraries(LuaVm& vm);

} // namespace aoui::emu
