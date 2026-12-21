#pragma once

namespace aoui::emu {

class LuaVm;

// guildHallLib.* and guildBossLib.* -- the guild's stronghold and the boss that
// lives in it.
//
// One installer because they are two halves of one screen: the hall is built
// with a boss, both grow on the same quests, and both report those quests
// "аналогично avatar.GetQuestInfo( questId )".
void installGuildHallLibraries(LuaVm& vm);

} // namespace aoui::emu
