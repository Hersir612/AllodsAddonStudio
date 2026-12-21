#pragma once

namespace aoui::emu {

class LuaVm;

// remortCreation.*, remort.* and soulProgressLib.* -- the character-creation
// scene, the alternate characters it makes, and the soul talent graph they
// share. Installed after the item libraries, whose ITEM_QUALITY_* family the
// soul graph reports node quality with.
void installChargenLibraries(LuaVm& vm);

} // namespace aoui::emu
