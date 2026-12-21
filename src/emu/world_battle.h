#pragma once

// What happens INSIDE a battle, and the three other places the client sends a
// group: the battleground's control points, the Domination objectives, the
// procedural dungeon's scenarios, the personal adventure being picked, and the
// guild ladder the Dominion is fought on.
//
// One domain because they are one moment of the game seen through five library
// names: the queue (world_queue.h) puts the avatar somewhere, and these describe
// the somewhere. They share the teams -- a battleground mark is what a control
// point is captured by, what a Domination side is, and what a Dominion round is
// scored for -- and sharing a world is what keeps those from disagreeing.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

struct WorldFixture; // world_fixture.h, which includes this header

// "ENUM_RecapturablePlayerSpawnPlaceState_..." -- what a control point is doing.
enum class CheckpointState : std::uint8_t { Free, UnderAssault, AssaultFrozen, Captured, Void };

inline constexpr std::array<const char*, 5> kCheckpointStateNames{
    "ENUM_RecapturablePlayerSpawnPlaceState_Free",
    "ENUM_RecapturablePlayerSpawnPlaceState_UnderAssault",
    "ENUM_RecapturablePlayerSpawnPlaceState_AssaultFrozen",
    "ENUM_RecapturablePlayerSpawnPlaceState_Captured",
    "ENUM_RecapturablePlayerSpawnPlaceState_Void"};
static_assert(reflect::namesCoverEnum<CheckpointState>(kCheckpointStateNames), "one name per enumerator");

// The same five states again, under Domination's own names -- the client keeps
// two families for one idea, and an addon compares against whichever its screen
// belongs to.
enum class DominationState : std::uint8_t { Free, UnderAssault, Captured, AssaultFrozen, Void };

inline constexpr std::array<const char*, 5> kDominationStateNames{
    "ENUM_DominationAreaState_Free", "ENUM_DominationAreaState_UnderAssault",
    "ENUM_DominationAreaState_Captured", "ENUM_DominationAreaState_AssaultFrozen",
    "ENUM_DominationAreaState_Void"};
static_assert(reflect::namesCoverEnum<DominationState>(kDominationStateNames), "one name per enumerator");

enum class DominationTeam : std::uint8_t { First, Second, Null };

inline constexpr std::array<const char*, 3> kDominationTeamNames{
    "ENUM_DominationFightTeam_First", "ENUM_DominationFightTeam_Second",
    "ENUM_DominationFightTeam_Null"};
static_assert(reflect::namesCoverEnum<DominationTeam>(kDominationTeamNames), "one name per enumerator");

// "ENUM_EventGoalState" / "ENUM_EventGoalType" -- a procedural dungeon's goals.
enum class GoalState : std::uint8_t { Active, Success, Failed };

inline constexpr std::array<const char*, 3> kGoalStateNames{
    "ENUM_EventGoalState_Active", "ENUM_EventGoalState_Success", "ENUM_EventGoalState_Failed"};
static_assert(reflect::namesCoverEnum<GoalState>(kGoalStateNames), "one name per enumerator");

enum class GoalType : std::uint8_t { KillMobs, DefenceMobs, Survive, ElementProgress };

inline constexpr std::array<const char*, 4> kGoalTypeNames{
    "ENUM_EventGoalType_KillMobs", "ENUM_EventGoalType_DefenceMobs",
    "ENUM_EventGoalType_Survive", "ENUM_EventGoalType_ElementProgress"};
static_assert(reflect::namesCoverEnum<GoalType>(kGoalTypeNames), "one name per enumerator");

// One control point of a battleground.
struct FixtureCheckpoint {
    QString sysName;
    QString name;
    std::string icon;
    CheckpointState state = CheckpointState::Free;
    CheckpointState previousState = CheckpointState::Free;
    QString owner;         // sysName of the BattlegroundMarkId holding it
    QString previousOwner; // "nil, если точка ранее была свободна"
    // "если контрольная в данный момент не захватывается ... то nil".
    std::optional<int> capturedTimeMs;
    std::optional<int> captureDurationMs;
    std::optional<int> gain;
    std::optional<int> defendersCount;
    std::optional<int> attackersCount;
    bool oldMechanics = false;
    bool enabled = true;
    double radius = 0.0;
    // The point this one is joined to, by sysName. "Если есть соединенные
    // контрольные точки, то в списке присутствует лишь ОДНА из них", so the
    // linked one is reachable only through its partner.
    QString linked;
};

// One objective of a Domination fight.
struct FixtureDominationObjective {
    QString sysName;
    bool disabled = false;
    double radius = 0.0;
    DominationTeam owner = DominationTeam::Null;
    DominationTeam actualOwner = DominationTeam::Null;
    DominationState state = DominationState::Free;
    int progress = 0;
    int progressToCapture = 100;
    std::int64_t timeSwitchedMs = 0;
    std::int64_t timeToCaptureMs = 0;
    // Who is standing near it, by name, split by side.
    QStringList firstTeam;
    QStringList secondTeam;
};

// One goal of a procedural dungeon, and the scenario it belongs to.
struct FixtureDungeonGoal {
    QString sysName;
    QString scenario; // sysName of the scenario it belongs to
    QString objective;
    QString description;
    bool hasTimer = false;
    std::int64_t durationMs = 0;
    std::int64_t startTimeMs = 0;
    GoalState state = GoalState::Active;
    std::optional<GoalType> type;
    std::optional<int> count;
    std::optional<int> total;
    std::optional<bool> escort;
    // The places the goal is done at, in world coordinates.
    std::vector<std::array<double, 3>> points;
};

struct FixtureDungeonScenario {
    QString sysName;
    QString name;
    QString description;
    GoalState state = GoalState::Active;
};

// One personal adventure on offer, and the rewards it can be finished for.
struct FixtureAdventureReward {
    QString name;
    int count = 1;
};

struct FixtureAdventure {
    QString categoryName;
    bool hasRooms = true;
    std::optional<int> level;
    std::vector<FixtureAdventureReward> rewards;
};

// One guild on the Dominion ladder, and one fight it took part in.
struct FixtureWarGuild {
    QString sysName;
    QString name;
    int rating = 0;
};

struct FixtureWarCombat {
    std::int64_t timeMs = 0;
    QString winner;      // sysName of the guild
    QString winLeadName;
    int winnerScore = 0;
    QString loser;
    QString lossLeadName;
    int loserScore = 0;
    bool ratingBattle = false;
};

// A bid on attacking somebody, as the Dominion's auction records it.
struct FixtureWarStake {
    QString target; // the guild being bid on
    QString owner;  // the guild bidding
    int value = 0;
    std::int64_t timeMs = 0;
};

class BattleWorld {
public:
    BattleWorld() = default;
    // From the fixture itself: the world picks out the fields that are its
    // own, instead of sixteen positional arguments the caller could misorder.
    explicit BattleWorld(const WorldFixture& fixture);

    [[nodiscard]] const std::vector<FixtureCheckpoint>& checkpoints() const {
        return checkpoints_;
    }
    [[nodiscard]] const std::vector<FixtureDominationObjective>& objectives() const {
        return objectives_;
    }
    [[nodiscard]] const std::vector<FixtureDungeonScenario>& scenarios() const {
        return scenarios_;
    }
    [[nodiscard]] const std::vector<FixtureDungeonGoal>& goals() const { return goals_; }
    [[nodiscard]] const std::vector<FixtureAdventure>& adventures() const { return adventures_; }
    [[nodiscard]] const std::vector<FixtureWarGuild>& guilds() const { return guilds_; }
    [[nodiscard]] const std::vector<FixtureWarCombat>& combats() const { return combats_; }
    [[nodiscard]] const std::vector<FixtureWarStake>& stakes() const { return stakes_; }

    [[nodiscard]] const FixtureCheckpoint* checkpoint(std::size_t index) const {
        return atOrNull(checkpoints_, index);
    }
    [[nodiscard]] const FixtureDominationObjective* objective(std::size_t index) const {
        return atOrNull(objectives_, index);
    }
    [[nodiscard]] const FixtureDungeonScenario* scenario(std::size_t index) const {
        return atOrNull(scenarios_, index);
    }
    [[nodiscard]] const FixtureDungeonGoal* goal(std::size_t index) const {
        return atOrNull(goals_, index);
    }
    [[nodiscard]] const FixtureAdventure* adventure(std::size_t index) const {
        return atOrNull(adventures_, index);
    }
    [[nodiscard]] const FixtureWarGuild* guild(std::size_t index) const {
        return atOrNull(guilds_, index);
    }
    [[nodiscard]] std::optional<std::size_t> changeCheckpoint(const FixtureCheckpoint& change);
    [[nodiscard]] std::int64_t captureInterval(std::int64_t limit) const;
    [[nodiscard]] std::vector<std::size_t> tickCaptures(std::int64_t deltaMs);
    [[nodiscard]] std::optional<std::size_t> checkpointNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> scenarioNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> guildNamed(const QString& sysName) const;
    // The checkpoints a caller is shown: one of each linked pair, as the card
    // says ("в списке присутствует лишь одна из них").
    [[nodiscard]] std::vector<std::size_t> listedCheckpoints() const;
    [[nodiscard]] std::vector<std::size_t> goalsOfScenario(const QString& scenario) const;

    [[nodiscard]] const QString& avatarMark() const { return avatarMark_; }
    [[nodiscard]] const QString& warQueueEvent() const { return warQueueEvent_; }
    [[nodiscard]] const QString& warQueueTarget() const { return warQueueTarget_; }
    [[nodiscard]] bool warQueueIsRaid() const { return warQueueRaid_; }
    [[nodiscard]] int adventureTimeoutMs() const { return adventureTimeoutMs_; }
    [[nodiscard]] int adventureRemainingMs() const { return adventureRemainingMs_; }
    [[nodiscard]] bool adventureActive() const { return adventureActive_; }
    [[nodiscard]] bool inProceduralDungeon() const { return inDungeon_; }
    [[nodiscard]] bool replicatingLadder() const { return replicating_; }
    [[nodiscard]] std::optional<std::size_t> chosenAdventure() const { return chosen_; }
    [[nodiscard]] std::optional<std::size_t> chosenReward() const { return chosenReward_; }

    // "Выбрать личное приключение для атаки ... по индексу. Также надо выбрать
    // награду по индексу." Refused outside the list, outside its rewards, or
    // when nothing is being chosen -- a choice made when the client is not
    // asking is a choice nothing would act on.
    [[nodiscard]] bool chooseAdventure(int adventure, int reward);
    void replicateLadder(bool wanted) { replicating_ = wanted; }
    // A bid on attacking a guild. Replaces this guild's previous bid, which is
    // what "переставлять ставки" means.
    [[nodiscard]] bool stake(const QString& target, const QString& owner, int value,
                             std::int64_t timeMs);

private:
    std::vector<FixtureCheckpoint> checkpoints_;
    std::vector<FixtureDominationObjective> objectives_;
    std::vector<FixtureDungeonScenario> scenarios_;
    std::vector<FixtureDungeonGoal> goals_;
    std::vector<FixtureAdventure> adventures_;
    std::vector<FixtureWarGuild> guilds_;
    std::vector<FixtureWarCombat> combats_;
    std::vector<FixtureWarStake> stakes_;
    QString avatarMark_;
    QString warQueueEvent_;
    QString warQueueTarget_;
    std::optional<std::size_t> chosen_;
    std::optional<std::size_t> chosenReward_;
    int adventureTimeoutMs_ = 0;
    int adventureRemainingMs_ = 0;
    bool warQueueRaid_ = false;
    bool adventureActive_ = false;
    bool inDungeon_ = false;
    bool replicating_ = false;
};

} // namespace aoui::emu
