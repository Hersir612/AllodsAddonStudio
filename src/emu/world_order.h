#pragma once

// The Order: which one the avatar belongs to, the daily bonuses its members vote
// for, and the ladders it is ranked on.
//
// Its own domain because it owns a vote. Everything else here is a list the
// server sends, but the bonus voting is state a run moves: an avatar with a vote
// weight picks up to N bonuses, sends them, and the counts change. Modelled as
// state rather than as a no-op writer, because an addon reads the counts back
// and draws them.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <QString>

#include "emu/indexing.h"

namespace aoui::emu {

// One of the orders a character may join. The client identifies them by ORDINAL
// ("orderNumber: number - порядковый номер ордена"), not by an id, which is why
// this list is ordered and why joining is SetMainPlayerOrder( number ).
struct FixtureOrder {
    QString sysName;
    QString name;
    QString description;
    bool available = true;
    std::string icon;
};

// A daily bonus the order's members vote for.
struct FixtureOrderBonus {
    QString sysName;
    QString name;
    QString description;
    int voteCount = 0;
    // "disabled : bool - признак доступности для голосования" -- a bonus that is
    // in force today cannot be voted for again.
    bool disabled = false;
    std::string icon;
};

// One row of a ladder: who, where, and how many points.
struct FixtureOrderAchievement {
    QString name;
    QString guildName;
    QString shardName;
    int position = 0;
    int achievement = 0;
    bool mainPlayer = false;
    QString raceClass; // sysName of the race-class pair, or empty
};

// One section of a ladder -- prestige or rating -- and the event it is scored
// on. The event is a RULE event, which is what the addon feeds back to
// order.GetAchievements and to matchMaking.GetEventInfo.
struct FixtureOrderSection {
    QString name;
    QString event; // sysName of the rule event
    // The leader of the previous season on this section, if there was one.
    QString previousLeader;
    int previousAchievement = 0;
    std::vector<FixtureOrderAchievement> rows;
    int mainPlayerAchievement = 0;
};

// The run's Order.
class OrderWorld {
public:
    OrderWorld() = default;
    OrderWorld(std::vector<FixtureOrder> orders, std::vector<FixtureOrderBonus> bonuses,
               std::vector<FixtureOrderSection> prestige,
               std::vector<FixtureOrderSection> rating, std::optional<int> joined,
               int voteWeight, int maxVotes, int bonusDurationDays, int score, int topPosition,
               QString activeBonus, QString trainingEvent, QString ratingEvent,
               std::vector<int> seasonStart);

    [[nodiscard]] const std::vector<FixtureOrder>& orders() const { return orders_; }
    [[nodiscard]] const std::vector<FixtureOrderBonus>& bonuses() const { return bonuses_; }
    [[nodiscard]] const std::vector<FixtureOrderSection>& prestige() const { return prestige_; }
    [[nodiscard]] const std::vector<FixtureOrderSection>& rating() const { return rating_; }

    [[nodiscard]] const FixtureOrder* order(std::size_t number) const {
        return atOrNull(orders_, number);
    }
    [[nodiscard]] const FixtureOrderBonus* bonusNamed(const QString& sysName) const;
    // Which section a rule event is scored on, whichever ladder it belongs to.
    [[nodiscard]] const FixtureOrderSection* sectionOf(const QString& event) const;

    // "number or nil - порядковый номер": nothing when the avatar is in no
    // order, which is the branch every panel draws its "join one" state from.
    [[nodiscard]] std::optional<int> joined() const { return joined_; }
    [[nodiscard]] int voteWeight() const { return voteWeight_; }
    [[nodiscard]] int maxVotes() const { return maxVotes_; }
    [[nodiscard]] int bonusDurationDays() const { return bonusDurationDays_; }
    [[nodiscard]] int score() const { return score_; }
    [[nodiscard]] int topPosition() const { return topPosition_; }
    [[nodiscard]] const QString& activeBonus() const { return activeBonus_; }
    [[nodiscard]] const QString& trainingEvent() const { return trainingEvent_; }
    [[nodiscard]] const QString& ratingEvent() const { return ratingEvent_; }
    [[nodiscard]] const std::vector<int>& seasonStart() const { return seasonStart_; }

    // Whether the avatar may vote at all: it has to be in an order, have a vote
    // to give, and not have spent it already this round.
    [[nodiscard]] bool canVote() const { return joined_.has_value() && voteWeight_ > 0 && !voted_; }
    [[nodiscard]] bool isAvailable() const { return !joined_.has_value() && !orders_.empty(); }

    // Joins one by its ordinal, or refuses -- an ordinal outside the list, an
    // order that is not accepting members, or a second join while already in one.
    [[nodiscard]] bool join(int number);
    [[nodiscard]] bool leave();

    // Sends the votes. Refuses more than the ceiling, an unknown or disabled
    // bonus, and a second vote in the same round; otherwise every named bonus
    // gains the avatar's vote WEIGHT (not one), which is what the weight is for.
    struct VoteResult {
        bool accepted = false;
        QString reason; // the "result: string" the answer event carries
    };
    [[nodiscard]] VoteResult vote(const std::vector<QString>& bonuses);

private:
    std::vector<FixtureOrder> orders_;
    std::vector<FixtureOrderBonus> bonuses_;
    std::vector<FixtureOrderSection> prestige_;
    std::vector<FixtureOrderSection> rating_;
    std::optional<int> joined_;
    int voteWeight_ = 0;
    int maxVotes_ = 0;
    int bonusDurationDays_ = 0;
    int score_ = 0;
    int topPosition_ = 0;
    QString activeBonus_;
    QString trainingEvent_;
    QString ratingEvent_;
    // The season's first day, as {year, month, day}. A list rather than a date
    // type because that is all the card reports and all a panel draws.
    std::vector<int> seasonStart_;
    bool voted_ = false;
};

} // namespace aoui::emu
