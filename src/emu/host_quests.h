#pragma once

#include <cstddef>
#include <optional>

struct lua_State;

namespace aoui::emu {

class LuaVm;
struct FixtureQuestLocation;
struct FixtureQuest;
struct ResourceInfo;
class WorldHost;

// The QuestId of the quest at `which` in the book, and the quest an argument's
// QuestId names.
//
// Exported because the map library reports quests too -- GetZonesMapQuests
// hands back the ids of the quests attached to an interface map, and
// GetQuestGeodata takes one back -- and two files minting QuestIds their own
// way would mint two identities for one quest.
[[nodiscard]] const ResourceInfo& questResource(WorldHost& world, const FixtureQuest& quest);
void pushQuestId(lua_State* L, std::size_t which);

// One QuestLocation record: which interface map shows the point, where it is,
// whether it is indoors and how big it is. Exported because a calendar event has
// a start point of exactly this shape ("location: QuestLocation"), and two files
// writing the record their own way would be two records.
void pushQuestLocation(lua_State* L, const FixtureQuestLocation& location);
[[nodiscard]] std::optional<std::size_t> questArgument(lua_State* L, int at);

// The quest record and its reward, as avatar.GetQuestInfo and GetQuestReward
// answer them. Exported because the guild's boss and hall report their own
// quests "аналогично avatar.GetQuestInfo( questId )" -- one record, described
// once.
void pushQuestInfo(lua_State* L, std::size_t which);
void pushQuestReward(lua_State* L, std::size_t which);

// avatar.*Quest* -- the quest book, its objectives and what is being tracked.
//
// It overwrites avatar.GetQuestBook, which host_world answered with an empty
// list before there was a book. installLibrary's duplicate check reports the
// overlap, which is how that stale answer gets noticed rather than quietly won.
void installQuestLibraries(LuaVm& vm);

} // namespace aoui::emu
