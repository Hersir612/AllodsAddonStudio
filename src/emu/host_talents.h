#pragma once

namespace aoui::emu {

class LuaVm;

// The talent half of avatar.*: the two tables, their cells, the store/apply
// pair and which build the interface is looking at.
//
// Its own file for the same reason host_items.cpp is: talents are a subsystem
// with their own coordinates and their own two-step write, and host_world.cpp
// is already the biggest file in the emulator. Called from WorldHost::install()
// once the host pointer is in the registry, which is how these find the world.
void installTalentLibraries(LuaVm& vm);

} // namespace aoui::emu
