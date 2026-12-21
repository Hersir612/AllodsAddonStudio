#pragma once

namespace aoui::emu {

class LuaVm;

// The tail of the API: the parts of object.*, unit.*, containerLib.* and
// group.* the world can still answer from what it already holds, and the
// workshops, boards and services it genuinely has none of.
//
// Last installer in WorldHost::install, so anything it registers wins -- which
// is why it registers nothing another file already answers. installLibrary's
// duplicate check is what keeps that true.
void installRemainingLibraries(LuaVm& vm);

} // namespace aoui::emu
