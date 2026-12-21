#pragma once

#include <optional>

#include <QStringList>

#include "emu/world_items.h"

namespace aoui::emu {

class LuaVm;
class WorldHost;

// An omitted slot asks for the item's own destination. The explicit form also
// accepts any of the compatible slots advertised by itemLib.
[[nodiscard]] QStringList dressFailures(const WorldHost& world, const FixtureItem& item,
                                        std::optional<DressSlot> slot);
void installConditionLibraries(LuaVm& vm);

} // namespace aoui::emu
