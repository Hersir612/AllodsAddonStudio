#include "emu/host_battle.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/world_battle.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_rules.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] BattleWorld& battlesOf(lua_State* L) { return worldOf(L).battles(); }

void pushMarkId(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::BattlegroundMark,
                   worldOf(L).resources().intern(
                       ResourceKind::BattlegroundMark, sysName,
                       ResourceInfo{.name = sysName, .sysName = sysName}));
}

// The spells these libraries hand out: a run has no spell book behind them, but
// the id an addon puts on a button is a resource like any other.
void pushSpellId(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::Spell,
                   worldOf(L).resources().intern(ResourceKind::Spell, sysName,
                                                 ResourceInfo{.name = sysName,
                                                              .sysName = sysName}));
}

void pushPosition(lua_State* L, const std::array<double, 3>& point) {
    pushGamePosition(L, std::get<0>(point), std::get<1>(point), std::get<2>(point));
}

// ---- battleground.* ---------------------------------------------------------

int battlegroundGetCheckpoints(lua_State* L) {
    const std::vector<std::size_t> shown = battlesOf(L).listedCheckpoints();
    lua_newtable(L);
    for (const auto& [at, checkpoint] : std::views::enumerate(shown)) {
        pushBattleId(L, BattleList::Checkpoint, checkpoint);
        lua_rawseti(L, -2, static_cast<int>(at)); // "начиная с 0"
    }
    return 1;
}

int battlegroundGetCheckpointInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Checkpoint);
    const FixtureCheckpoint* const point =
        which.has_value() ? battlesOf(L).checkpoint(*which) : nullptr;
    if (point == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, point->name);
    lua_setfield(L, -2, "name");
    if (!point->icon.empty()) {
        pushTextureId(L, nullptr, point->icon);
        lua_setfield(L, -2, "textureId");
    }
    for (const auto& [key, state] :
         std::initializer_list<std::pair<const char*, CheckpointState>>{
             {"state", point->state}, {"prevState", point->previousState}}) {
        lua_pushstring(L, enumName(kCheckpointStateNames, state));
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, owner] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"ownerMarkId", &point->owner}, {"prevOwnerMarkId", &point->previousOwner}}) {
        if (owner->isEmpty())
            continue; // "или nil"
        pushMarkId(L, *owner);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, const std::optional<int>*>>{
             {"capturedTime", &point->capturedTimeMs},
             {"captureDuration", &point->captureDurationMs},
             {"gain", &point->gain},
             {"defendersCount", &point->defendersCount},
             {"attackersCount", &point->attackersCount}})
        pushOptionalInt(L, *value, key);
    lua_pushboolean(L, point->oldMechanics ? 1 : 0);
    lua_setfield(L, -2, "oldMechanics");
    lua_pushboolean(L, point->enabled ? 1 : 0);
    lua_setfield(L, -2, "isEnable");
    lua_pushnumber(L, point->radius);
    lua_setfield(L, -2, "radius");
    return 1;
}

int battlegroundGetCheckpointTeam(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Checkpoint);
    const FixtureCheckpoint* const point =
        which.has_value() ? battlesOf(L).checkpoint(*which) : nullptr;
    if (point == nullptr || point->owner.isEmpty())
        return 0;
    pushMarkId(L, point->owner);
    return 1;
}

int battlegroundGetLinkedCheckpoint(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Checkpoint);
    const FixtureCheckpoint* const point =
        which.has_value() ? battlesOf(L).checkpoint(*which) : nullptr;
    if (point == nullptr)
        return 0;
    const std::optional<std::size_t> linked = battlesOf(L).checkpointNamed(point->linked);
    if (!linked.has_value() || linked == which)
        return 0; // "(если есть)"
    pushBattleId(L, BattleList::Checkpoint, *linked);
    return 1;
}

int battlegroundIsCheckpoint(lua_State* L) {
    lua_pushboolean(L, objectIdBattleAt(L, 1, BattleList::Checkpoint).has_value() ? 1 : 0);
    return 1;
}

// "если аватар в данный момент не участвует в баттлграунде, ИЛИ участвует, но
// команда определяется фракцией, то nil" -- one nil for two different worlds,
// and a fixture that names no mark is in both of them.
int battlegroundGetAvatarMark(lua_State* L) {
    const QString& mark = battlesOf(L).avatarMark();
    if (mark.isEmpty())
        return 0;
    pushMarkId(L, mark);
    return 1;
}

int battlegroundGetPlayerMark(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    if (!unit.has_value() || worldOf(L).roster().find(*unit) == nullptr)
        return 0;
    const auto& world = worldOf(L);
    for (const auto& member : world.queues().progress().members) {
        if (world.roster().uniqueUnitNamed(member.unitName) != unit)
            continue;
        if (!member.present || member.mark.isEmpty())
            return 0;
        pushMarkId(L, member.mark);
        return 1;
    }
    return *unit == world.roster().avatarId() ? battlegroundGetAvatarMark(L) : 0;
}

// The two arena spells, named by the fixture's events: a run has no spell book,
// but the ID is what an addon binds to a button.
enum class ArenaSpell : std::uint8_t { StartStage, Quit };

template <ArenaSpell Which>
int battlegroundArenaSpell(lua_State* L) {
    pushSpellId(L, Which == ArenaSpell::Quit ? QStringLiteral("Spell_HeroesArenaQuit")
                                             : QStringLiteral("Spell_HeroesArenaStartStage"));
    return 1;
}

// ---- dominationLib.* --------------------------------------------------------

int dominationGetObjectives(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    if (battles.objectives().empty())
        return 0; // "либо nil если список пустой"
    lua_newtable(L);
    for (std::size_t at = 0; at < battles.objectives().size(); ++at) {
        pushBattleId(L, BattleList::Objective, at);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

void pushTeamList(lua_State* L, const QStringList& names, const char* key) {
    lua_newtable(L);
    int at = 0;
    for (const QString& name : names) {
        const WorldRoster::UnitSlot* const slot = unitNamed(L, name);
        if (slot == nullptr)
            continue;
        pushObjectId(L, slot->id);
        lua_rawseti(L, -2, at++); // "индексация с 0"
    }
    lua_setfield(L, -2, key);
}

int dominationGetObjectiveInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Objective);
    const FixtureDominationObjective* const objective =
        which.has_value() ? battlesOf(L).objective(*which) : nullptr;
    if (objective == nullptr)
        return 0;
    lua_newtable(L);
    pushBattleId(L, BattleList::Objective, *which);
    lua_setfield(L, -2, "id");
    pushTeamList(L, objective->firstTeam, "firstTeam");
    pushTeamList(L, objective->secondTeam, "secondTeam");
    lua_pushboolean(L, objective->disabled ? 1 : 0);
    lua_setfield(L, -2, "disabled");
    lua_pushnumber(L, objective->radius);
    lua_setfield(L, -2, "radius");
    for (const auto& [key, team] : std::initializer_list<std::pair<const char*, DominationTeam>>{
             {"owner", objective->owner}, {"actualOwner", objective->actualOwner}}) {
        lua_getglobal(L, enumName(kDominationTeamNames, team));
        lua_setfield(L, -2, key);
    }
    lua_getglobal(L, enumName(kDominationStateNames, objective->state));
    lua_setfield(L, -2, "state");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"progress", objective->progress},
             {"progressToCapture", objective->progressToCapture}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"timeSwitched", objective->timeSwitchedMs},
             {"timeToCapture", objective->timeToCaptureMs}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- proceduralDungeonLib.* -------------------------------------------------

int dungeonIsExist(lua_State* L) {
    lua_pushboolean(L, battlesOf(L).inProceduralDungeon() ? 1 : 0);
    return 1;
}

template <BattleList Which>
int dungeonGetList(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    const std::size_t count = Which == BattleList::Scenario ? battles.scenarios().size()
                                                            : battles.goals().size();
    if (count == 0)
        return 0;
    lua_newtable(L);
    for (std::size_t at = 0; at < count; ++at) {
        pushBattleId(L, Which, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексация начиная с 1"
    }
    return 1;
}

int dungeonGetScenarioInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Scenario);
    const BattleWorld& battles = battlesOf(L);
    const FixtureDungeonScenario* const scenario =
        which.has_value() ? battles.scenario(*which) : nullptr;
    if (scenario == nullptr)
        return 0;
    lua_newtable(L);
    pushBattleId(L, BattleList::Scenario, *which);
    lua_setfield(L, -2, "scenarioId");
    lua_getglobal(L, enumName(kGoalStateNames, scenario->state));
    lua_setfield(L, -2, "state");
    pushWString(L, scenario->name);
    lua_setfield(L, -2, "name");
    pushWString(L, scenario->description);
    lua_setfield(L, -2, "description");
    lua_newtable(L);
    const std::vector<std::size_t> goals = battles.goalsOfScenario(scenario->sysName);
    for (const auto& [at, goal] : std::views::enumerate(goals)) {
        pushBattleId(L, BattleList::Goal, goal);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "table[1,..]"
    }
    lua_setfield(L, -2, "goals");
    return 1;
}

int dungeonGetGoalInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Goal);
    const BattleWorld& battles = battlesOf(L);
    const FixtureDungeonGoal* const goal = which.has_value() ? battles.goal(*which) : nullptr;
    if (goal == nullptr)
        return 0;
    lua_newtable(L);
    pushBattleId(L, BattleList::Goal, *which);
    lua_setfield(L, -2, "goalId");
    if (const std::optional<std::size_t> scenario = battles.scenarioNamed(goal->scenario)) {
        pushBattleId(L, BattleList::Scenario, *scenario);
        lua_setfield(L, -2, "scenarioId");
    }
    pushWString(L, goal->objective);
    lua_setfield(L, -2, "objective");
    pushWString(L, goal->description);
    lua_setfield(L, -2, "description");
    lua_pushboolean(L, goal->hasTimer ? 1 : 0);
    lua_setfield(L, -2, "hasTimer");
    lua_pushnumber(L, static_cast<lua_Number>(goal->durationMs));
    lua_setfield(L, -2, "duration");
    pushFullDateTime(L, goal->startTimeMs);
    lua_setfield(L, -2, "startTime");
    lua_getglobal(L, enumName(kGoalStateNames, goal->state));
    lua_setfield(L, -2, "state");
    if (goal->type.has_value()) {
        lua_getglobal(L, enumName(kGoalTypeNames, *goal->type));
        lua_setfield(L, -2, "type"); // "nil если неизвестный тип"
    }
    // "доп. поля в зависимости от типа задания" -- present only for the types
    // whose cards name them.
    pushOptionalInt(L, goal->count, "count");
    pushOptionalInt(L, goal->total, "total");
    if (goal->escort.has_value()) {
        lua_pushboolean(L, *goal->escort ? 1 : 0);
        lua_setfield(L, -2, "isEscort");
    }
    return 1;
}

// "Возвращает все точки если идентификатор задания не задан."
int dungeonGetPoints(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Goal);
    lua_newtable(L);
    int at = 0;
    for (const auto& [goal, one] : std::views::enumerate(battles.goals())) {
        if (which.has_value() && std::cmp_not_equal(*which, goal))
            continue;
        for (const std::array<double, 3>& point : one.points) {
            pushPosition(L, point);
            lua_rawseti(L, -2, ++at); // "индексируется начиная с 1"
        }
    }
    if (at == 0)
        return 0; // no points at all is the documented nil
    return 1;
}

enum class DungeonSpell : std::uint8_t { Escape, Run, Stop };

template <DungeonSpell Which>
int dungeonSpell(lua_State* L) {
    pushSpellId(L, Which == DungeonSpell::Escape ? QStringLiteral("Spell_DungeonEscape")
                : Which == DungeonSpell::Run     ? QStringLiteral("Spell_DungeonRunScenario")
                                                 : QStringLiteral("Spell_DungeonStopScenario"));
    return 1;
}

// ---- dungeonChoice.* --------------------------------------------------------

int adventureIsActive(lua_State* L) {
    lua_pushboolean(L, battlesOf(L).adventureActive() ? 1 : 0);
    return 1;
}

int adventureGetCategories(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    QStringList seen;
    lua_newtable(L);
    int at = 0;
    for (const FixtureAdventure& adventure : battles.adventures()) {
        if (adventure.categoryName.isEmpty() || seen.contains(adventure.categoryName))
            continue;
        seen << adventure.categoryName;
        pushWString(L, adventure.categoryName);
        lua_rawseti(L, -2, at++); // "индексированный с 0 список названий"
    }
    return 1;
}

int adventureGetList(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    lua_newtable(L);
    for (const auto& [at, adventure] : std::views::enumerate(battles.adventures())) {
        lua_newtable(L);
        lua_pushinteger(L, static_cast<lua_Integer>(at));
        lua_setfield(L, -2, "index");
        pushWString(L, adventure.categoryName);
        lua_setfield(L, -2, "categoryName");
        lua_pushboolean(L, adventure.hasRooms ? 1 : 0);
        lua_setfield(L, -2, "hasRooms");
        pushOptionalInt(L, adventure.level, "level");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int adventureGetReward(lua_State* L) {
    const FixtureAdventure* const adventure =
        battlesOf(L).adventure(static_cast<std::size_t>(indexArgument(L, 1)));
    if (adventure == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [at, reward] : std::views::enumerate(adventure->rewards)) {
        lua_newtable(L);
        lua_pushinteger(L, static_cast<lua_Integer>(at));
        lua_setfield(L, -2, "index");
        pushWString(L, reward.name);
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, reward.count);
        lua_setfield(L, -2, "count");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int adventureGetTimeout(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"durationMs", battles.adventureTimeoutMs()},
             {"remainingMs", battles.adventureRemainingMs()}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int adventureChoose(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.battles().chooseAdventure(indexArgument(L, 1), indexArgument(L, 2)))
        world.fireEvent("EVENT_DUNGEON_CHOICE_CHANGED");
    return 0;
}

// ---- mwar.* : the Dominion --------------------------------------------------

int warGetCommonInfo(lua_State* L) {
    const WorldFixture& fixture = worldOf(L).settings();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"serviceResourceIncreaseMax", fixture.warServiceIncreaseMax},
             {"serviceResourceExchangeCost", fixture.warServiceExchangeCost},
             {"regionProgressIncome", fixture.warRegionProgressIncome},
             {"mapProgressCounterCap", fixture.warMapProgressCap},
             {"maxInitialAttackSectorsCount", fixture.warMaxInitialSectors}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"serviceResourceIncomeIncrease", fixture.warServiceIncomeIncrease},
             {"serviceResourceCostIncrease", fixture.warServiceCostIncrease},
             {"serviceResourceExchangeFactor", fixture.warServiceExchangeFactor},
             {"minResourceEffectivnessFactor", fixture.warMinEffectiveness}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, sysName] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"serviceResource", &fixture.warServiceResource},
             {"pvpResource", &fixture.warPvpResource},
             {"pveResource", &fixture.warPveResource}}) {
        if (sysName->isEmpty())
            continue; // "CurrencyId или nil"
        pushResourceId(L, ResourceKind::Currency,
                       worldOf(L).resources().intern(
                           ResourceKind::Currency, *sysName,
                           ResourceInfo{.name = *sysName, .sysName = *sysName}));
        lua_setfield(L, -2, key);
    }
    return 1;
}

// "raidEventResource" and "groupEventResource" -- the two instanced events the
// Dominion is fought through, which the queue world already describes.
int warGetMatchMakingInfo(lua_State* L) {
    const WorldFixture& fixture = worldOf(L).settings();
    if (fixture.warRaidEvent.isEmpty() && fixture.warGroupEvent.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [key, sysName] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"raidEventResource", &fixture.warRaidEvent},
             {"groupEventResource", &fixture.warGroupEvent}}) {
        if (sysName->isEmpty())
            continue;
        pushResourceId(L, ResourceKind::InstancedEvent,
                       worldOf(L).resources().intern(
                           ResourceKind::InstancedEvent, *sysName,
                           ResourceInfo{.name = *sysName, .sysName = *sysName}));
        lua_setfield(L, -2, key);
    }
    return 1;
}

int warGetStartTimeEntries(lua_State* L) {
    // "table of TimeEntry" -- the start times of the event the resource names,
    // which the queue world holds. An event nobody named has none.
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::InstancedEvent);
    const QueueWorld& queues = worldOf(L).queues();
    const std::optional<std::size_t> which =
        info == nullptr ? std::nullopt : queues.eventByResource(info->sysName);
    lua_newtable(L);
    if (!which.has_value())
        return 1;
    const FixtureInstancedEvent* const event = queues.event(*which);
    for (const auto& [at, entry] : std::views::enumerate(event->startTimes)) {
        lua_newtable(L);
        const auto kind = entry.kind;
        const auto* key = enumName(kIntervalKindNames, kind);
        lua_newtable(L);
        lua_pushstring(L, key);
        lua_setfield(L, -2, "type");
        if (kind != IntervalKind::Never && kind != IntervalKind::Now) {
            if (kind == IntervalKind::Yearly) {
                const auto month = static_cast<std::size_t>(entry.start.month) % kMonthNames.size();
                lua_getglobal(L, nameAt(kMonthNames, month));
                lua_setfield(L, -2, "month");
                lua_pushstring(L, nameAt(kMonthNames, month));
                lua_setfield(L, -2, "sysMonth");
            }
            if (kind != IntervalKind::Hourly && kind != IntervalKind::Daily) {
                // In TimeEntry Monday is 1. The event schedule starts at zero.
                lua_pushinteger(L, static_cast<lua_Integer>(entry.start.day) +
                                       (kind == IntervalKind::Weekly ? 1 : 0));
                lua_setfield(L, -2, "day");
            }
            if (kind != IntervalKind::Hourly) {
                lua_pushinteger(L, entry.start.hour);
                lua_setfield(L, -2, "hour");
            }
            lua_pushinteger(L, entry.start.minute);
            lua_setfield(L, -2, "minute");
        }
        lua_setfield(L, -2, key);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "Становится доступной только после применения mwar.ReplicateLadder" -- the
// ladder and the history both answer nothing until a script asks for them.
int warGetLadderInfo(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    if (!battles.replicatingLadder())
        return 0;
    lua_newtable(L);
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"stakeAllowed", true}, {"recentStakeBeatingAllowed", true}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_newtable(L);
    for (const auto& [at, bid] : std::views::enumerate(battles.stakes())) {
        const std::optional<std::size_t> target = battles.guildNamed(bid.target);
        const std::optional<std::size_t> owner = battles.guildNamed(bid.owner);
        if (!target.has_value() || !owner.has_value())
            continue;
        lua_newtable(L);
        pushBattleId(L, BattleList::Guild, *target);
        lua_setfield(L, -2, "key");
        lua_newtable(L);
        pushBattleId(L, BattleList::Guild, *owner);
        lua_setfield(L, -2, "stakeOwner");
        pushBattleId(L, BattleList::Guild, *target);
        lua_setfield(L, -2, "targetGuild");
        lua_pushinteger(L, bid.value);
        lua_setfield(L, -2, "stakeValue");
        pushFullDateTime(L, bid.timeMs);
        lua_setfield(L, -2, "time");
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "targetsToStakes");
    lua_newtable(L);
    lua_setfield(L, -2, "targetToResult"); // no pillage has been settled here
    lua_setfield(L, -2, "auction");
    lua_newtable(L);
    for (std::size_t at = 0; at < battles.guilds().size(); ++at) {
        pushBattleId(L, BattleList::Guild, at);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "guilds");
    return 1;
}

int warGetGuildHistory(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    if (!battles.replicatingLadder() || battles.combats().empty())
        return 0;
    lua_newtable(L);
    lua_newtable(L);
    for (const auto& [at, fight] : std::views::enumerate(battles.combats())) {
        lua_newtable(L);
        pushFullDateTime(L, fight.timeMs);
        lua_setfield(L, -2, "time");
        for (const auto& [key, sysName] :
             std::initializer_list<std::pair<const char*, const QString*>>{
                 {"winnerId", &fight.winner}, {"loserId", &fight.loser}}) {
            if (const std::optional<std::size_t> guild = battles.guildNamed(*sysName)) {
                pushBattleId(L, BattleList::Guild, *guild);
                lua_setfield(L, -2, key);
            }
        }
        for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
                 {"winLeadName", &fight.winLeadName}, {"lossLeadName", &fight.lossLeadName}}) {
            pushWString(L, *text);
            lua_setfield(L, -2, key);
        }
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"winnerScore", fight.winnerScore}, {"loserScore", fight.loserScore}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_pushboolean(L, fight.ratingBattle ? 1 : 0);
        lua_setfield(L, -2, "isRatingBattle");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "combats");
    return 1;
}

int warGetGuildInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdBattleAt(L, 1, BattleList::Guild);
    const FixtureWarGuild* const guild = which.has_value() ? battlesOf(L).guild(*which) : nullptr;
    if (guild == nullptr)
        return 0;
    lua_newtable(L);
    pushBattleId(L, BattleList::Guild, *which);
    lua_setfield(L, -2, "guildId");
    pushWString(L, guild->name);
    lua_setfield(L, -2, "guildName");
    lua_pushinteger(L, guild->rating);
    lua_setfield(L, -2, "rating");
    lua_newtable(L);
    lua_setfield(L, -2, "symbolics"); // a tabard the run has no picture of
    return 1;
}

int warGetQueueInfo(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    const auto& queue = worldOf(L).settings();
    if (queue.warQueueEvent.isEmpty())
        return 0; // "nil если аватар не стоит в очереди"
    lua_newtable(L);
    pushResourceId(L, ResourceKind::InstancedEvent,
                   worldOf(L).resources().intern(
                       ResourceKind::InstancedEvent, queue.warQueueEvent,
                       ResourceInfo{.name = queue.warQueueEvent, .sysName = queue.warQueueEvent}));
    lua_setfield(L, -2, "event");
    lua_pushboolean(L, queue.warQueueRaid ? 1 : 0);
    lua_setfield(L, -2, "isRaid");
    // "если сражение групповое, то nil, если рейдовое, то идентификатор гильдии".
    if (!queue.warQueueRaid)
        return 1;
    if (const std::optional<std::size_t> target = battles.guildNamed(queue.warQueueTarget)) {
        pushBattleId(L, BattleList::Guild, *target);
        lua_setfield(L, -2, "targetGuildId");
        pushWString(L, battles.guild(*target)->name);
        lua_setfield(L, -2, "targetGuildName");
    }
    return 1;
}

// "Доступна только во время сражения" -- and the battle is the queue world's.
int warGetRatingProgress(lua_State* L) {
    const BattleWorld& battles = battlesOf(L);
    const QueueWorld& queues = worldOf(L).queues();
    const auto current = queues.currentBattle();
    const auto* event = current ? queues.event(*current) : nullptr;
    if (!event || event->mechanics != MatchMechanics::Domination || battles.guilds().empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, guild] : std::views::enumerate(battles.guilds())) {
        lua_newtable(L);
        pushMarkId(L, guild.sysName);
        lua_setfield(L, -2, "key");
        lua_newtable(L);
        pushBattleId(L, BattleList::Guild, static_cast<std::size_t>(at));
        lua_setfield(L, -2, "guildId");
        lua_pushboolean(L, worldOf(L).settings().warQueueRaid ? 1 : 0);
        lua_setfield(L, -2, "isRaid");
        lua_pushinteger(L, guild.rating);
        lua_setfield(L, -2, "leaderRating");
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int warReplicateLadder(lua_State* L) {
    WorldHost& world = worldOf(L);
    const bool wanted = lua_toboolean(L, 1) != 0;
    if (world.battles().replicatingLadder() == wanted)
        return 0;
    world.battles().replicateLadder(wanted);
    world.fireEvent("EVENT_MWAR_LADDER_CHANGED");
    return 0;
}

int warStake(lua_State* L) {
    const std::optional<std::size_t> target = objectIdBattleAt(L, 1, BattleList::Guild);
    WorldHost& world = worldOf(L);
    const BattleWorld& battles = world.battles();
    if (!target.has_value() || battles.guilds().empty())
        return 0;
    // The bidder is the avatar's own guild, which is the first one the ladder
    // lists here: a run has one guild and the fixture puts it there.
    const QString& bidder = battles.guilds().front().sysName;
    const auto* guild = battles.guild(*target);
    if (guild == nullptr || guild->sysName == bidder)
        return 0;
    // The client takes only a target. In the local auction one unit beats
    // the highest bid. Keep the explicit amount accepted by older fixtures.
    int value = 1;
    if (lua_isnoneornil(L, 2)) {
        for (const auto& stake : battles.stakes()) {
            if (stake.target != guild->sysName || stake.value < value)
                continue;
            if (stake.value == std::numeric_limits<int>::max())
                return 0;
            value = stake.value + 1;
        }
    } else {
        value = indexArgument(L, 2);
    }
    if (world.battles().stake(guild->sysName, bidder, value, world.nowMs()))
        world.fireEvent("EVENT_MWAR_LADDER_CHANGED");
    return 0;
}

int warJoinRequestRaid(lua_State* L) {
    auto& world = worldOf(L);
    const auto target = objectIdBattleAt(L, 1, BattleList::Guild);
    const auto* guild = target ? world.battles().guild(*target) : nullptr;
    auto& queue = world.roster().settings();
    if (guild == nullptr || *target == 0 || queue.warRaidEvent.isEmpty())
        return 0;
    if (queue.warQueueRaid && queue.warQueueEvent == queue.warRaidEvent &&
        queue.warQueueTarget == guild->sysName)
        return 0;
    queue.warQueueEvent = queue.warRaidEvent;
    queue.warQueueTarget = guild->sysName;
    queue.warQueueRaid = true;
    world.fireEvent("EVENT_MWAR_QUEUE_CHANGED");
    return 0;
}

} // namespace

void installBattleLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    for (const auto& family : {std::span<const char* const>(kCheckpointStateNames),
                               std::span<const char* const>(kDominationStateNames),
                               std::span<const char* const>(kDominationTeamNames),
                               std::span<const char* const>(kGoalStateNames),
                               std::span<const char* const>(kGoalTypeNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(L, "battleground",
                   {{"GetCheckpoints", battlegroundGetCheckpoints},
                    {"GetCheckpointInfo", battlegroundGetCheckpointInfo},
                    {"GetCheckpointTeam", battlegroundGetCheckpointTeam},
                    {"GetLinkedCheckpoint", battlegroundGetLinkedCheckpoint},
                    {"IsCheckpoint", battlegroundIsCheckpoint},
                    {"GetAvatarMark", battlegroundGetAvatarMark},
                    {"GetPlayerMark", battlegroundGetPlayerMark},
                    {"GetHeroesArenaQuitSpell", battlegroundArenaSpell<ArenaSpell::Quit>},
                    {"GetHeroesArenaStartStageSpell", battlegroundArenaSpell<ArenaSpell::StartStage>}});

    installLibrary(L, "dominationLib",
                   {{"GetObjectives", dominationGetObjectives},
                    {"GetObjectiveInfo", dominationGetObjectiveInfo}});

    installLibrary(L, "proceduralDungeonLib",
                   {{"IsExist", dungeonIsExist},
                    {"GetScenarios", dungeonGetList<BattleList::Scenario>},
                    {"GetGoals", dungeonGetList<BattleList::Goal>},
                    {"GetScenarioInfo", dungeonGetScenarioInfo},
                    {"GetGoalInfo", dungeonGetGoalInfo},
                    {"GetPoints", dungeonGetPoints},
                    {"GetEscapeSpell", dungeonSpell<DungeonSpell::Escape>},
                    {"GetRunScenarioSpell", dungeonSpell<DungeonSpell::Run>},
                    {"GetStopScenarioSpell", dungeonSpell<DungeonSpell::Stop>}});

    installLibrary(L, "dungeonChoice",
                   {{"IsActive", adventureIsActive},
                    {"GetCategories", adventureGetCategories},
                    {"GetList", adventureGetList},
                    {"GetDungeonReward", adventureGetReward},
                    {"GetTimeout", adventureGetTimeout},
                    {"ChooseDungeon", adventureChoose}});

    installLibrary(L, "mwar",
                   {{"GetCommonInfo", warGetCommonInfo},
                    {"GetCommonMatchMakingInfo", warGetMatchMakingInfo},
                    {"GetEventStartTimeEntries", warGetStartTimeEntries},
                    {"GetLadderInfo", warGetLadderInfo},
                    {"GetGuildHistory", warGetGuildHistory},
                    {"GetGuildInfo", warGetGuildInfo},
                    {"GetQueueInfo", warGetQueueInfo},
                    {"GetRatingProgressInfo", warGetRatingProgress},
                    {"ReplicateLadder", warReplicateLadder},
                    {"Stake", warStake},
                    {"JoinRequestRaid", warJoinRequestRaid}});
}

} // namespace aoui::emu
