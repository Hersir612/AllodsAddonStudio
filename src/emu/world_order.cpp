#include "emu/world_order.h"

#include <algorithm>
#include <optional>
#include <cstddef>
#include <utility>
#include <vector>

#include "emu/indexing.h"

namespace aoui::emu {

OrderWorld::OrderWorld(std::vector<FixtureOrder> orders, std::vector<FixtureOrderBonus> bonuses,
                       std::vector<FixtureOrderSection> prestige,
                       std::vector<FixtureOrderSection> rating, std::optional<int> joined,
                       int voteWeight, int maxVotes, int bonusDurationDays, int score,
                       int topPosition, QString activeBonus, QString trainingEvent,
                       QString ratingEvent, std::vector<int> seasonStart)
    : orders_(std::move(orders)), bonuses_(std::move(bonuses)), prestige_(std::move(prestige)),
      rating_(std::move(rating)), joined_(joined), voteWeight_(voteWeight), maxVotes_(maxVotes),
      bonusDurationDays_(bonusDurationDays), score_(score), topPosition_(topPosition),
      activeBonus_(std::move(activeBonus)), trainingEvent_(std::move(trainingEvent)),
      ratingEvent_(std::move(ratingEvent)), seasonStart_(std::move(seasonStart)) {
    // An ordinal the fixture invented that names no order is no membership: the
    // alternative is a panel drawing the name of an order that is not there.
    if (joined_.has_value() &&
        (*joined_ < 0 || static_cast<std::size_t>(*joined_) >= orders_.size()))
        joined_.reset();
}

const FixtureOrderBonus* OrderWorld::bonusNamed(const QString& sysName) const {
    const auto found = std::ranges::find(bonuses_, sysName, &FixtureOrderBonus::sysName);
    return found == bonuses_.end() ? nullptr : &*found;
}

const FixtureOrderSection* OrderWorld::sectionOf(const QString& event) const {
    if (event.isEmpty())
        return nullptr;
    for (const std::vector<FixtureOrderSection>* list : {&prestige_, &rating_})
        for (const FixtureOrderSection& section : *list)
            if (section.event == event)
                return &section;
    return nullptr;
}

bool OrderWorld::join(int number) {
    const FixtureOrder* const one = atOrNull(orders_, number);
    if (joined_.has_value() || one == nullptr || !one->available)
        return false;
    joined_ = number;
    return true;
}

bool OrderWorld::leave() {
    if (!joined_.has_value())
        return false;
    joined_.reset();
    // The vote goes with the membership: a character who leaves has not voted in
    // the order they are no longer in.
    voted_ = false;
    return true;
}

OrderWorld::VoteResult OrderWorld::vote(const std::vector<QString>& bonuses) {
    if (!canVote())
        return {.accepted = false, .reason = QStringLiteral("cannot vote")};
    if (bonuses.empty() || std::cmp_greater(bonuses.size(), maxVotes_))
        return {.accepted = false, .reason = QStringLiteral("wrong number of bonuses")};
    // Checked in full BEFORE anything is counted: half a vote applied is worse
    // than none, because the panel would draw counts nobody asked for.
    for (const QString& name : bonuses) {
        const FixtureOrderBonus* const bonus = bonusNamed(name);
        if (bonus == nullptr)
            return {.accepted = false, .reason = QStringLiteral("no such bonus")};
        if (bonus->disabled)
            return {.accepted = false, .reason = QStringLiteral("bonus is not up for a vote")};
    }
    for (const QString& name : bonuses) {
        const auto found = std::ranges::find(bonuses_, name, &FixtureOrderBonus::sysName);
        found->voteCount += voteWeight_;
    }
    voted_ = true;
    return {.accepted = true, .reason = QStringLiteral("ok")};
}

} // namespace aoui::emu
