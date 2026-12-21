#pragma once

// craft.* -- the forge catalogue, the reforge sequence and the dice mini-game.
// Installed after the item libraries, because a recipe reports its components
// as items and reads the ITEM_QUALITY_* family they declare.

namespace aoui::emu {

class LuaVm;

void installCraftLibraries(LuaVm& vm);

} // namespace aoui::emu
