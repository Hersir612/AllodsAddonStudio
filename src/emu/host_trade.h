#pragma once

namespace aoui::emu {

class LuaVm;

// The rest of the world an addon touches while standing in a city: what an item
// is worth, the exchange table, the currency shop, enchanting, loot rolls, and
// the calendar half of mission.*.
//
// Grouped because none of them is big enough to be a domain and all of them
// hang off state that already exists -- the bag, the roster, the clock. Nothing
// here owns a new identity.
void installTradeLibraries(LuaVm& vm);

} // namespace aoui::emu
