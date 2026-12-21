#pragma once

namespace aoui::emu {

class LuaVm;

// enchant.*, runeLib.* and customizationLib.* -- the workbench. Installed after
// the item libraries, whose ITEM_QUALITY_* and DRESS_SLOT_* families all three
// of them report with.
void installEnchantLibraries(LuaVm& vm);

} // namespace aoui::emu
