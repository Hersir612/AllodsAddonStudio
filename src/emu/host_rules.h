#pragma once

#include <cstddef>

struct lua_State;

namespace aoui::emu {

class LuaVm;
struct FixtureRuleEvent;

// rules.* -- the calendar of game events, the magic lamp and the account's
// billing bonuses.
//
// Installed after the honest-empty registrations it replaces, so installLibrary's
// duplicate check reports any left behind rather than letting the later
// registration quietly win.
void installRuleLibraries(LuaVm& vm);

// One event of the calendar, as rules.GetEventInfo describes it. Exported
// because the Order reports the same events under its own names --
// order.GetBattleEvents hands back ids the addon feeds straight to
// matchMaking.GetEventInfo -- and two files describing one event their own way
// would be two descriptions of it.
void pushRuleEventInfo(lua_State* L, std::size_t which);

} // namespace aoui::emu
