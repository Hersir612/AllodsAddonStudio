#pragma once

#include <QString>

struct lua_State;

namespace aoui::emu {

class LuaVm;
class WorldHost;
struct FixtureSpell;
struct FixtureContextAction;

// A progress handler can observe a cast before its context-change notification.
[[nodiscard]] FixtureContextAction
spellContextInfo(const WorldHost& world, const FixtureSpell& spell, FixtureContextAction info);

// The spell book: what the avatar has learned, what each costs, how long it
// takes and whether it is on cooldown.
//
// A SpellId is a RESOURCE, like a QuestId: two characters who know the same
// spell hold the same id, which is what lets a rotation addon compare them and
// what makes the book a list of ids rather than of records.
void installSpellLibraries(LuaVm& vm);
// A resource from the book when known, or from its name alone otherwise.
void pushNamedSpell(lua_State* L, const QString& sysName);

} // namespace aoui::emu
