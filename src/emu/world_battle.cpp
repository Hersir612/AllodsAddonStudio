#include "emu/world_battle.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <set>
#include <vector>

#include "emu/indexing.h"
#include "emu/world_fixture.h"

namespace aoui::emu {

namespace {
[[nodiscard]] bool capturing(CheckpointState state) {
    return state == CheckpointState::UnderAssault || state == CheckpointState::AssaultFrozen;
}
} // namespace

BattleWorld::BattleWorld(const WorldFixture& fixture)
    : checkpoints_(fixture.checkpoints), objectives_(fixture.dominationObjectives),
      scenarios_(fixture.dungeonScenarios), goals_(fixture.dungeonGoals),
      adventures_(fixture.adventures), guilds_(fixture.warGuilds), combats_(fixture.warCombats),
      stakes_(fixture.warStakes), avatarMark_(fixture.avatarBattleMark),
      warQueueEvent_(fixture.warQueueEvent), warQueueTarget_(fixture.warQueueTarget),
      adventureTimeoutMs_(fixture.adventureTimeoutMs),
      adventureRemainingMs_(fixture.adventureRemainingMs), warQueueRaid_(fixture.warQueueRaid),
      adventureActive_(fixture.adventureActive), inDungeon_(fixture.inProceduralDungeon) {
    for (auto& point : checkpoints_) {
        if (point.enabled && point.state == CheckpointState::UnderAssault &&
            point.capturedTimeMs == 0)
            point.state = CheckpointState::Captured;
        if (!capturing(point.state))
            point.capturedTimeMs.reset();
    }
}

std::optional<std::size_t> BattleWorld::checkpointNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, checkpoint] : std::views::enumerate(checkpoints_))
        if (checkpoint.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> BattleWorld::changeCheckpoint(const FixtureCheckpoint& change) {
    const auto index = checkpointNamed(change.sysName);
    if (!index)
        return std::nullopt;
    auto& point = checkpoints_.at(*index);
    const auto owner =
        capturing(change.state) && change.owner.isEmpty() ? point.owner : change.owner;
    if (point.state == change.state && owner == point.owner &&
        (!change.captureDurationMs || change.captureDurationMs == point.captureDurationMs) &&
        (!change.capturedTimeMs || change.capturedTimeMs == point.capturedTimeMs) &&
        change.attackersCount == point.attackersCount &&
        change.defendersCount == point.defendersCount && change.gain == point.gain)
        return std::nullopt;
    // A freeze and a subsequent resume belong to the same assault.
    if ((!capturing(point.state) && point.state != change.state) || owner != point.owner) {
        point.previousState = point.state;
        point.previousOwner = point.owner;
        point.capturedTimeMs.reset();
    }
    point.state = change.state;
    point.owner = owner;
    if (change.captureDurationMs)
        point.captureDurationMs = change.captureDurationMs;
    if (capturing(point.state)) {
        if (change.capturedTimeMs)
            point.capturedTimeMs = change.capturedTimeMs;
        if (!point.capturedTimeMs)
            point.capturedTimeMs = point.captureDurationMs;
        if (point.capturedTimeMs && point.captureDurationMs)
            point.capturedTimeMs = std::min(*point.captureDurationMs, *point.capturedTimeMs);
        if (point.capturedTimeMs == 0 && point.state == CheckpointState::UnderAssault)
            point.state = CheckpointState::Captured;
    }
    if (!capturing(point.state))
        point.capturedTimeMs.reset();
    point.attackersCount = change.attackersCount;
    point.defendersCount = change.defendersCount;
    point.gain = change.gain;
    return index;
}

std::int64_t BattleWorld::captureInterval(std::int64_t limit) const {
    for (const auto& point : checkpoints_)
        if (point.enabled && point.state == CheckpointState::UnderAssault && point.capturedTimeMs &&
            *point.capturedTimeMs > 0)
            limit = std::min<std::int64_t>(limit, *point.capturedTimeMs);
    return limit;
}

std::vector<std::size_t> BattleWorld::tickCaptures(std::int64_t deltaMs) {
    std::vector<std::size_t> completed;
    for (auto&& [index, point] : std::views::enumerate(checkpoints_)) {
        if (!point.enabled || point.state != CheckpointState::UnderAssault || !point.capturedTimeMs)
            continue;
        if (deltaMs < *point.capturedTimeMs) {
            *point.capturedTimeMs -= static_cast<int>(deltaMs);
            continue;
        }
        point.capturedTimeMs.reset();
        point.state = CheckpointState::Captured;
        completed.push_back(static_cast<std::size_t>(index));
    }
    return completed;
}

std::optional<std::size_t> BattleWorld::scenarioNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, scenario] : std::views::enumerate(scenarios_))
        if (scenario.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> BattleWorld::guildNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, guild] : std::views::enumerate(guilds_))
        if (guild.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::vector<std::size_t> BattleWorld::listedCheckpoints() const {
    std::vector<std::size_t> shown;
    // A one-way link must show its source even if the target came first.
    // For a reciprocal pair the first point is the representative.
    std::set<QString> hidden;
    for (const auto& point : checkpoints_)
        if (!point.linked.isEmpty() && point.linked != point.sysName &&
            !hidden.contains(point.sysName))
            hidden.insert(point.linked);
    for (const auto& [index, point] : std::views::enumerate(checkpoints_))
        if (!hidden.contains(point.sysName))
            shown.push_back(static_cast<std::size_t>(index));
    return shown;
}

std::vector<std::size_t> BattleWorld::goalsOfScenario(const QString& scenario) const {
    std::vector<std::size_t> found;
    for (const auto& [at, goal] : std::views::enumerate(goals_))
        if (goal.scenario == scenario)
            found.push_back(static_cast<std::size_t>(at));
    return found;
}

bool BattleWorld::chooseAdventure(int adventure, int reward) {
    if (!adventureActive_)
        return false;
    const FixtureAdventure* const picked = atOrNull(adventures_, adventure);
    if (picked == nullptr || atOrNull(picked->rewards, reward) == nullptr)
        return false;
    chosen_ = static_cast<std::size_t>(adventure);
    chosenReward_ = static_cast<std::size_t>(reward);
    // The choice is made, so the client stops asking for one.
    adventureActive_ = false;
    return true;
}

bool BattleWorld::stake(const QString& target, const QString& owner, int value,
                        std::int64_t timeMs) {
    if (target.isEmpty() || owner.isEmpty() || value <= 0)
        return false;
    if (!guildNamed(target).has_value() || !guildNamed(owner).has_value())
        return false;
    const auto found = std::ranges::find_if(stakes_, [&](const FixtureWarStake& bid) {
        return bid.target == target && bid.owner == owner;
    });
    if (found != stakes_.end()) {
        found->value = value;
        found->timeMs = timeMs;
        return true;
    }
    stakes_.push_back(
        FixtureWarStake{.target = target, .owner = owner, .value = value, .timeMs = timeMs});
    return true;
}

} // namespace aoui::emu
