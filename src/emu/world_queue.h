#pragma once

// The queues: the instanced events a character stands in line for, the LFG
// destinations a group is assembled for, and the battle one of them turns into.
//
// One domain because they are one thing seen twice. matchMaking lists the events
// and reports the battle; lfgLib lists the destinations and assembles the group;
// both hand back the SAME reward record and the same requirement list, and both
// end in the avatar being sent somewhere. Two worlds would have to agree with
// each other about where the avatar is.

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
#include "emu/world_rules.h" // FixtureTimeInterval: a start time is one of those

namespace aoui::emu {

struct WorldFixture; // world_fixture.h, which includes this header

// "ENUM_MatchMakingMechanicsType..." -- what game an instanced event is.
enum class MatchMechanics : std::uint8_t {
    Unknown, Battleground, Football, SummerBoss, LastStand, CapturePoints, RatingArena,
    AnniversaryEvent, GladiatorArena, Domination,
};

inline constexpr std::array<const char*, 10> kMatchMechanicsNames{
    "ENUM_MatchMakingMechanicsType_UNKNOWN",       "ENUM_MatchMakingMechanicsType_BATTLEGROUND",
    "ENUM_MatchMakingMechanicsType_FOOTBALL",      "ENUM_MatchMakingMechanicsType_SUMMERBOSS",
    "ENUM_MatchMakingMechanicsType_LASTSTAND",     "ENUM_MatchMakingMechanicsType_CAPTURE_POINTS",
    "ENUM_MatchMakingMechanicsType_RATING_ARENA",
    "ENUM_MatchMakingMechanicsType_ANNIVERSARY_EVENT",
    "ENUM_MatchMakingMechanicsType_GLADIATOR_ARENA", "ENUM_MatchMakingMechanicsType_DOMINATION"};
static_assert(reflect::namesCoverEnum<MatchMechanics>(kMatchMechanicsNames), "one name per enumerator");

// "Так как тип может быть только один (либо solo, либо group, но не оба сразу)".
// Twelve names, one filled field -- the same shape the schedule has, and the
// same reason for an enum: a record of twelve optional tables could hold two.
enum class EventTypeKind : std::uint8_t {
    Solo, Group, Premade, Mwar, Pillage, LastStand, MwarRaid, MwarLadder, RatingPvP, RandomBg,
    LfgRaid, Lfg,
};

inline constexpr std::array<const char*, 12> kEventTypeNames{
    "solo",      "group",      "premade",   "mwar",    "pillage", "lastStand",
    "mwarRaid",  "mwarLadder", "ratingPvP", "randomBG", "lfgRaid", "lfg"};

// "ENUM_LFGRole" -- what a character signs up as.
enum class LfgRole : std::uint8_t { Tank, Healer, DamageDealer, Support, Any };

inline constexpr std::array<const char*, 5> kLfgRoleNames{
    "ENUM_LFGRole_Tank", "ENUM_LFGRole_Healer", "ENUM_LFGRole_DamageDealer", "ENUM_LFGRole_Support",
    "ENUM_LFGRole_Any"};
static_assert(reflect::namesCoverEnum<LfgRole>(kLfgRoleNames), "one name per enumerator");

enum class LfgActionFail : std::uint8_t { InvalidRole, InvalidDestination, LeaderRequire };
inline constexpr std::array<const char*, 3> kLfgActionFailNames{
    "ENUM_LfgActionFail_InvalidRole", "ENUM_LfgActionFail_InvalidDestination",
    "ENUM_LfgActionFail_LeaderRequire"};
static_assert(reflect::namesCoverEnum<LfgActionFail>(kLfgActionFailNames));

enum class LfgDifficulty : std::uint8_t { Easy, Normal, Hard };

inline constexpr std::array<const char*, 3> kLfgDifficultyNames{
    "ENUM_LFGEventDifficulty_Easy", "ENUM_LFGEventDifficulty_Normal",
    "ENUM_LFGEventDifficulty_Hard"};
static_assert(reflect::namesCoverEnum<LfgDifficulty>(kLfgDifficultyNames), "one name per enumerator");

// Keep the first three indices stable for the positional queues.ratings fixture.
enum class RatingArena : std::uint8_t { Arena3x3, Arena6x6, HeroicAdventure, Shuffle3x3, Astral };

inline constexpr std::array<const char*, 5> kRatingArenaNames{
    "ENUM_RatingArenaType_3x3", "ENUM_RatingArenaType_6x6", "ENUM_RatingArenaType_HPI",
    "ENUM_RatingArenaType_3x3_Shuffle", "ENUM_RatingArenaType_Astral_HPI"};
static_assert(reflect::namesCoverEnum<RatingArena>(kRatingArenaNames), "one name per enumerator");

// "ENUM_LFGVoteType..." -- what a group is being asked.
inline constexpr std::array<const char*, 2> kLfgVoteTypeNames{"ENUM_LFGVoteType_Join",
                                                              "ENUM_LFGVoteType_Invite"};

// What finishing one of these pays. matchMaking.GetEventReward and
// lfgLib.GetDestinationReward document the same nine fields, so they share the
// record rather than each growing their own copy of it.
struct FixtureQueueReward {
    std::int64_t money = 0;
    std::int64_t experience = 0;
    int loyalty = 0;
    int authority = 0;
    QStringList mandatoryItems;  // sysNames of the item resources
    QStringList alternativeItems;
    // "может быть больше, чем mandatoryItems, если некоторые награды не
    // известны" -- so the count is its own number rather than the list's size.
    int mandatoryItemsCount = 0;
    std::vector<std::pair<QString, int>> reputations; // faction name, how much
    std::vector<std::pair<QString, int>> currencies;  // currency sysName, how much
    QStringList unlocks;
};

// One condition on going somewhere, as RequirementsTable describes a SIMPLE
// requirement. Compound ones (a tree with AFCT_ nodes) are not written by a
// fixture: what a panel draws is the leaf that failed and why.
struct FixtureRequirement {
    bool success = true;
    int cause = 0;
    QString sysCause; // "ENUM_ActionFailCause_..."
    QString text;
};

// One achievement scored inside a battle.
struct FixtureBattleAchievement {
    QString sysName;
    QString name;
    QString description;
    int weight = 0;
    int finalWeight = 0;
    int value = 0;
    bool showInTable = true;
};

// Legacy fixtures identify an achievement by its localized name alone.
struct BattleScore {
    QString name{};
    int amount = 0;
    QString sysName{};
    QString description{};
};

enum class ScoreRecipient : std::uint8_t { Team, Member };

// One participant of the battle, and what they have scored.
struct FixtureBattleMember {
    QString name;
    QString shardName;
    QString unitName; // the creature in the roster, when there is one
    QString faction;  // sysName of the FactionId
    QString raceClass;
    QString mark; // sysName of the BattlegroundMarkId, i.e. which team
    bool present = true;
    std::vector<BattleScore> achievements;
};

// The battle as a whole: what the client reports while it runs and just after.
struct FixtureBattleProgress {
    bool exists = false;
    bool completed = false;
    bool waitForScenario = false;
    std::int64_t durationMs = 0;
    std::int64_t elapsedMs = 0;
    int round = 0;
    QString winnerMark;
    QString winnerFaction;
    std::vector<FixtureBattleMember> members;
    // Per-team totals, as GetEventScore reports them: team mark, then the
    // achievements that team has scored.
    std::vector<std::pair<QString, std::vector<BattleScore>>> teamScores;
};

// One instanced event: a queue to stand in, and a battle to be sent to.
struct FixtureInstancedEvent {
    QString sysName;
    std::optional<std::vector<LfgRole>> roles{};
    QString resource; // InstancedEventResourceId; the sysName by default
    QString category; // InstancedEventCategoryId
    QString name;
    QString rawName; // "nil если совпадает с name"
    QString description;
    bool available = true;
    bool pve = false;
    bool raid = false;
    bool highPriority = false;
    bool exclusive = false;
    bool leaderOnly = false;
    bool leaderDepartOnly = false;
    bool soloMode = false;
    bool ignoreFactions = false;
    bool allowQuickExit = false;
    bool hasDoubleBonus = false;
    bool freePass = true;
    bool canJoinActiveEvent = true;
    bool commonShard = false;
    QString failCause; // "ENUM_ActionFailCause_..." behind isAvailable
    MatchMechanics mechanics = MatchMechanics::Unknown;
    EventTypeKind typeKind = EventTypeKind::Solo;
    int capacity = 0;
    int minAvatarsCount = 0;
    int minAvatarLevel = 1;
    int maxVisitsPerDay = 0;
    int maxVisitsPerWeek = 0;
    std::optional<int> todayVisits;
    std::optional<int> weeklyVisits;
    std::int64_t durationMs = 0;
    int inviteTimeoutMs = 0;
    int activeEventJoinPeriod = 0;
    QString ticketItem;
    QString requiredItem;
    QString requiredCurrency;
    QString difficultyText;
    LfgDifficulty difficulty = LfgDifficulty::Normal;
    int joinEstimateMinutes = 0;
    // When the group is sent in by itself, as Unix ms; 0 for never.
    std::int64_t autoDepartMs = 0;
    int winCounter = 0;
    std::vector<FixtureTimeInterval> startTimes;
    std::vector<FixtureBattleAchievement> achievements;
    std::vector<FixtureRequirement> requirements;
    FixtureQueueReward reward;
};

// One LFG destination: somewhere a group is assembled to go.
struct FixtureLfgDestination {
    QString sysName;
    QString name;
    QString category; // LfgDestinationCategoryId
    bool available = true;
    bool departAvailable = true;
    bool freePass = true;
    std::int64_t groupQueueTimeMs = 0;
    std::int64_t timeForDepartMs = 0;
    std::int64_t groupStabilizationTimeMs = 0;
    std::optional<int> todayVisits;
    std::optional<int> weeklyVisits;
    int maxVisitsPerDay = 0;
    int maxVisitsPerWeek = 0;
    std::vector<FixtureRequirement> departRequirements;
    std::vector<FixtureRequirement> entryRequirements;
    FixtureQueueReward reward;
};

// One character's standing on a rating ladder, for one season.
struct FixtureRatingSeason {
    int games = 0;
    int wins = 0;
    int score = 0;
    int top = 0;
    std::int64_t timeSpentMs = 0;
    QString difficulty;
};

struct FixtureRating {
    FixtureRatingSeason current{};
    std::optional<FixtureRatingSeason> last{};
};

struct LfgVote {
    std::int64_t deadlineMs{};
    std::optional<bool> accepted{};
    std::vector<LfgRole> roles{};
};

class QueueWorld {
public:
    QueueWorld() = default;
    // From the fixture itself: the world picks out the fields that are its
    // own, instead of twelve positional arguments the caller could misorder.
    explicit QueueWorld(const WorldFixture& fixture);

    [[nodiscard]] const std::vector<FixtureInstancedEvent>& events() const { return events_; }
    [[nodiscard]] const std::vector<FixtureLfgDestination>& destinations() const {
        return destinations_;
    }
    [[nodiscard]] const FixtureInstancedEvent* event(std::size_t index) const {
        return atOrNull(events_, index);
    }
    [[nodiscard]] const FixtureLfgDestination* destination(std::size_t index) const {
        return atOrNull(destinations_, index);
    }
    [[nodiscard]] std::optional<std::size_t> eventNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> eventByResource(const QString& resource) const;
    [[nodiscard]] std::optional<std::size_t> destinationNamed(const QString& sysName) const;
    // Every category named by an event or by a destination, in first-seen order.
    [[nodiscard]] QStringList eventCategories() const;
    [[nodiscard]] QStringList destinationCategories() const;

    [[nodiscard]] const FixtureBattleProgress& progress() const { return progress_; }
    [[nodiscard]] std::optional<std::size_t> currentBattle() const { return currentBattle_; }
    [[nodiscard]] std::optional<std::size_t> currentDestination() const {
        return currentDestination_;
    }
    [[nodiscard]] std::optional<std::size_t> departedTo() const { return departedTo_; }
    [[nodiscard]] const std::vector<LfgRole>& roles() const { return roles_; }
    [[nodiscard]] const std::vector<LfgRole>& rolesFor(std::size_t event) const {
        const auto& selected = events_.at(event).roles;
        return selected ? *selected : roles_;
    }
    [[nodiscard]] const std::optional<LfgVote>& vote() const { return vote_; }
    void startVote(std::int64_t deadlineMs) { vote_.emplace(LfgVote{.deadlineMs = deadlineMs}); }
    void endVote() { vote_.reset(); }
    void answerVote(std::int64_t nowMs, std::optional<std::vector<LfgRole>> acceptedRoles);
    void setMatchMakingAvailable(bool available) { canUse_ = available; }
    void setWeeklyVisits(std::size_t index, std::optional<int> visits) {
        events_.at(index).weeklyVisits = visits;
    }
    void setRoles(std::size_t index, std::vector<LfgRole> roles) {
        events_.at(index).roles = std::move(roles);
    }
    [[nodiscard]] bool joined(std::size_t event) const;
    [[nodiscard]] bool joinedAny() const { return !joined_.empty(); }
    // "стоит ли аватар в очереди на какие-либо PVE (или PVP) инстанс-ивенты".
    enum class Side : std::uint8_t { Pve, Pvp };
    [[nodiscard]] bool joinedAny(Side side) const;
    [[nodiscard]] const FixtureInstancedEvent* pvpBattle() const;
    [[nodiscard]] std::array<QString, 2> teamMarks(const QString& avatarMark) const;
    [[nodiscard]] int teamScore(const QString& mark) const;
    [[nodiscard]] int memberScore(const FixtureBattleMember& member,
                                  const FixtureBattleAchievement& achievement) const;
    [[nodiscard]] bool setScore(ScoreRecipient recipient, const QString& target,
                                const QString& achievement, int amount);
    void startBattleClock() { progress_.waitForScenario = false; }
    void tickBattle(std::int64_t deltaMs);
    [[nodiscard]] bool finishBattle(const QString& winner);
    [[nodiscard]] bool away() const { return away_; }
    [[nodiscard]] bool listening() const { return listening_; }
    [[nodiscard]] bool replicating() const { return replicating_; }
    [[nodiscard]] bool canUseMatchMaking() const { return canUse_; }
    [[nodiscard]] const QString& matchMakingFailCause() const { return failCause_; }
    [[nodiscard]] bool lfgAvailable() const { return lfgAvailable_; }
    [[nodiscard]] const QString& ratingUrl() const { return ratingUrl_; }
    [[nodiscard]] const FixtureRatingSeason* rating(std::size_t season) const {
        return atOrNull(ratings_, season);
    }

    // ---- the writers --------------------------------------------------------
    // Leaving a queue. Refused for an event the avatar is not in: "Если аватар не
    // стоит в очереди ... вызов функции считается ошибкой".
    [[nodiscard]] bool leaveQueue(std::size_t event);
    // Stepping out of a battle and back into it, which only makes sense one way
    // round at a time.
    [[nodiscard]] bool stepAway(const QString& avatarName = {});
    [[nodiscard]] bool returnToBattle(const QString& avatarName = {});
    [[nodiscard]] bool canStepAway() const {
        return currentBattle_.has_value() && !away_ && !progress_.completed;
    }
    [[nodiscard]] bool canReturn() const {
        return currentBattle_.has_value() && away_ && !progress_.completed;
    }
    void listen(bool wanted) { listening_ = wanted; }
    void replicate(bool wanted) { replicating_ = wanted; }

    // LFG: joining a search with a set of roles, leaving it, and being sent.
    [[nodiscard]] bool canSearch(std::size_t destination) const;
    [[nodiscard]] bool canDepart(std::size_t destination) const;
    [[nodiscard]] bool joinSearch(std::size_t destination, std::vector<LfgRole> roles);
    [[nodiscard]] bool leaveSearch();
    // "Немедленно отправляет участников группы в выбранный пункт назначения" --
    // refused where the destination itself refuses departure.
    [[nodiscard]] bool depart(std::size_t destination);

private:
    std::vector<FixtureInstancedEvent> events_;
    std::vector<FixtureLfgDestination> destinations_;
    FixtureBattleProgress progress_;
    std::optional<std::size_t> currentBattle_;
    std::optional<std::size_t> currentDestination_;
    std::optional<std::size_t> departedTo_;
    std::vector<std::size_t> joined_;
    std::vector<LfgRole> roles_;
    std::optional<LfgVote> vote_{};
    std::vector<FixtureRatingSeason> ratings_;
    QString ratingUrl_;
    QString failCause_;
    bool canUse_ = true;
    bool lfgAvailable_ = true;
    bool away_ = false;
    bool listening_ = false;
    bool replicating_ = false;
};

} // namespace aoui::emu
