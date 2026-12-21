#include "emu/world_queue.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <set>
#include <utility>
#include <vector>

#include "base/narrow_number.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h" // memberFromName, for the role names a fixture writes

namespace aoui::emu {

QueueWorld::QueueWorld(const WorldFixture& fixture)
    : events_(fixture.instancedEvents), progress_(fixture.battleProgress),
      ratings_(fixture.ratingSeasons), ratingUrl_(fixture.ratingUrl),
      failCause_(fixture.matchMakingFailCause), canUse_(fixture.canUseMatchMaking),
      lfgAvailable_(fixture.lfgAvailable) {
    // A Lua LfgDestinationId is interned by sysName. A second row with the
    // same name would refer to the first row in Lua and a different one in the HUD.
    std::set<QString> names;
    for (const auto& destination : fixture.lfgDestinations)
        if (!destination.sysName.isEmpty() && names.insert(destination.sysName).second)
            destinations_.push_back(destination);
    currentBattle_ = eventNamed(fixture.currentBattle);
    // The Lua API materializes a table entry for every round including the current one.
    constexpr int kLastRound = 255;
    progress_.round = std::clamp(progress_.round, 0, kLastRound);
    currentDestination_ = destinationNamed(fixture.currentDestination);
    for (const QString& name : fixture.joinedQueues)
        if (const auto which = eventNamed(name); which && !joined(*which))
            joined_.push_back(*which);
    for (const QString& role : fixture.lfgRoles)
        if (const auto found = memberFromName<LfgRole>(kLfgRoleNames, role);
            found && !std::ranges::contains(roles_, *found))
            roles_.push_back(*found);
}

std::optional<std::size_t> QueueWorld::eventNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, event] : std::views::enumerate(events_))
        if (event.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> QueueWorld::eventByResource(const QString& resource) const {
    if (resource.isEmpty())
        return std::nullopt;
    for (const auto& [at, event] : std::views::enumerate(events_))
        if (event.resource == resource)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> QueueWorld::destinationNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, destination] : std::views::enumerate(destinations_))
        if (destination.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

QStringList QueueWorld::eventCategories() const {
    QStringList found;
    for (const FixtureInstancedEvent& event : events_)
        if (!event.category.isEmpty() && !found.contains(event.category))
            found << event.category;
    return found;
}

QStringList QueueWorld::destinationCategories() const {
    QStringList found;
    for (const FixtureLfgDestination& destination : destinations_)
        if (!destination.category.isEmpty() && !found.contains(destination.category))
            found << destination.category;
    return found;
}

bool QueueWorld::joined(std::size_t event) const {
    return std::ranges::find(joined_, event) != joined_.end();
}

void QueueWorld::answerVote(std::int64_t nowMs, std::optional<std::vector<LfgRole>> acceptedRoles) {
    if (!vote_ || vote_->accepted.has_value() || vote_->deadlineMs <= nowMs)
        return;
    vote_->accepted = acceptedRoles.has_value();
    if (acceptedRoles)
        vote_->roles = std::move(*acceptedRoles);
}

bool QueueWorld::joinedAny(Side side) const {
    for (const std::size_t at : joined_) {
        const FixtureInstancedEvent* const event = this->event(at);
        if (event != nullptr && event->pve == (side == Side::Pve))
            return true;
    }
    return false;
}

bool QueueWorld::leaveQueue(std::size_t event) {
    const auto found = std::ranges::find(joined_, event);
    if (found == joined_.end())
        return false;
    joined_.erase(found);
    return true;
}

namespace {
[[nodiscard]] bool matches(const BattleScore& score, const FixtureBattleAchievement& definition) {
    if (!score.sysName.isEmpty() && !definition.sysName.isEmpty())
        return score.sysName == definition.sysName;
    return !score.name.isEmpty() && score.name == definition.name;
}
} // namespace

const FixtureInstancedEvent* QueueWorld::pvpBattle() const {
    const auto* battle = currentBattle_ ? event(*currentBattle_) : nullptr;
    if (!battle || battle->pve || !progress_.exists)
        return nullptr;
    return battle->mechanics == MatchMechanics::Battleground ||
                   battle->mechanics == MatchMechanics::CapturePoints
               ? battle
               : nullptr;
}

std::array<QString, 2> QueueWorld::teamMarks(const QString& avatarMark) const {
    std::array<QString, 2> marks{avatarMark, QString{}};
    const auto add = [&](const QString& mark) {
        if (marks.front().isEmpty())
            marks.front() = mark;
        else if (marks.back().isEmpty() && mark != marks.front())
            marks.back() = mark;
    };
    for (const auto& team : progress_.teamScores)
        add(team.first);
    for (const auto& member : progress_.members)
        add(member.mark);
    return marks;
}

int QueueWorld::teamScore(const QString& mark) const {
    const auto* battle = pvpBattle();
    if (!battle || mark.isEmpty())
        return 0;
    for (const auto& [team, scores] : progress_.teamScores) {
        if (mark != team)
            continue;
        int total = 0;
        for (const auto& score : scores) {
            for (const auto& definition : battle->achievements) {
                if (matches(score, definition)) {
                    total = base::addSaturating(
                        total, base::mulSaturating(score.amount, definition.finalWeight));
                    break;
                }
            }
        }
        return total;
    }
    return 0;
}

int QueueWorld::memberScore(const FixtureBattleMember& member,
                            const FixtureBattleAchievement& achievement) const {
    for (const auto& score : member.achievements)
        if (matches(score, achievement))
            return score.amount;
    return 0;
}

bool QueueWorld::setScore(ScoreRecipient recipient, const QString& target,
                          const QString& achievement, int amount) {
    const auto* battle = pvpBattle();
    if (!battle || progress_.completed || target.isEmpty() || achievement.isEmpty())
        return false;
    const auto definition = std::ranges::find_if(battle->achievements, [&](const auto& item) {
        return (item.sysName.isEmpty() ? item.name : item.sysName) == achievement;
    });
    if (definition == battle->achievements.end())
        return false;
    const auto write = [&](std::vector<BattleScore>& scores) {
        for (auto& score : scores)
            if (matches(score, *definition))
                return std::exchange(score.amount, amount) != amount;
        scores.push_back({.name = definition->name,
                          .amount = amount,
                          .sysName = definition->sysName,
                          .description = definition->description});
        return true;
    };
    if (recipient == ScoreRecipient::Team) {
        for (auto& [mark, scores] : progress_.teamScores)
            if (mark == target)
                return write(scores);
    } else {
        for (auto& member : progress_.members)
            if (member.name == target)
                return write(member.achievements);
    }
    return false;
}

void QueueWorld::tickBattle(std::int64_t deltaMs) {
    if (pvpBattle() && !progress_.completed)
        progress_.elapsedMs = base::addSaturating(progress_.elapsedMs, deltaMs);
}

bool QueueWorld::finishBattle(const QString& winner) {
    if (!pvpBattle() || progress_.completed)
        return false;
    progress_.completed = true;
    progress_.durationMs = progress_.elapsedMs;
    progress_.winnerMark = winner;
    return true;
}

namespace {
void setAvatarPresent(FixtureBattleProgress& progress, const QString& avatarName, bool present) {
    for (auto& member : progress.members)
        if (member.unitName == QStringLiteral("avatar") ||
            (!avatarName.isEmpty() && member.unitName == avatarName))
            member.present = present;
}
} // namespace

bool QueueWorld::stepAway(const QString& avatarName) {
    if (!canStepAway())
        return false;
    away_ = true;
    setAvatarPresent(progress_, avatarName, false);
    return true;
}

bool QueueWorld::returnToBattle(const QString& avatarName) {
    if (!canReturn())
        return false;
    away_ = false;
    setAvatarPresent(progress_, avatarName, true);
    return true;
}

bool QueueWorld::canSearch(std::size_t destination) const {
    const FixtureLfgDestination* const target = this->destination(destination);
    return lfgAvailable_ && target != nullptr && target->available;
}

bool QueueWorld::canDepart(std::size_t destination) const {
    const FixtureLfgDestination* const target = this->destination(destination);
    return lfgAvailable_ && target != nullptr && target->departAvailable;
}

bool QueueWorld::joinSearch(std::size_t destination, std::vector<LfgRole> roles) {
    if (!canSearch(destination) || roles.empty() ||
        (currentDestination_ == destination && std::ranges::is_permutation(roles, roles_)))
        return false;
    departedTo_.reset();
    currentDestination_ = destination;
    roles_ = std::move(roles);
    return true;
}

bool QueueWorld::leaveSearch() {
    if (!currentDestination_.has_value())
        return false;
    currentDestination_.reset();
    roles_.clear();
    return true;
}

bool QueueWorld::depart(std::size_t destination) {
    if (!canDepart(destination))
        return false;
    // Departure can target a different activity, even without an active search.
    departedTo_ = destination;
    currentDestination_.reset();
    roles_.clear();
    return true;
}

} // namespace aoui::emu
