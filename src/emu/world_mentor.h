#pragma once

// Mentorship: who is teaching whom, what the teaching pays, and the cooldowns
// that stop a player from churning through mentors.
//
// Its own domain because it has an identity of its own. The docs never call
// these players -- they call them "субъект менторских взаимоотношений", and
// GetPlayerInfo carries BOTH that id and a separate playerId which is nil when
// the person is offline. Two identities for one human being is exactly the shape
// the guild roster has, and for the same reason: the relationship outlives the
// presence.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <QString>

#include "emu/indexing.h"

namespace aoui::emu {

struct WorldFixture; // world_fixture.h, which includes this header

// One subject of the mentorship relation: a mentor, or somebody's apprentice.
struct FixtureMentorPlayer {
    QString name;
    QString guild;
    int level = 1;
    bool online = false;
    // The creature in the world, by name, when the roster holds one -- then
    // playerId is reported and a panel can target them.
    QString unitName;
    // Whose apprentice this is, by name; empty for a mentor.
    QString mentorName;
    QString zonesMap;  // sysName of the interface map they are on, if known
    QString raceClass; // sysName of the race-class pair
    QString sexName;   // SEX_... of the character
    // When the teaching started, and when they were last seen, as Unix ms.
    std::int64_t startTimeMs = 0;
    std::int64_t lastOnlineMs = 0;
    // What an apprentice pays their mentor.
    int moneyPercent = 0;
    int realMoney = 0;
    // The items a share of which goes to the mentor.
    struct Reward {
        QString itemName; // sysName of the item resource
        int percent = 0;
        int realCount = 0;
    };
    std::vector<Reward> rewards;
};

// The four cooldowns, which the client reports as one record twice over: what is
// left now, and what a fresh one would be.
struct FixtureMentorCooldowns {
    std::int64_t mentorRefuseMs = 0;
    std::int64_t apprenticeRefuseMs = 0;
    std::int64_t mentorFlagMs = 0;
    std::int64_t apprenticeFlagMs = 0;
};

class MentorWorld {
public:
    MentorWorld() = default;
    // From the fixture itself: the world picks out the fields that are its
    // own. A constructor of a dozen positional arguments -- four of them bare
    // bools side by side -- let the caller swap two without a word from the
    // compiler.
    explicit MentorWorld(const WorldFixture& fixture);

    [[nodiscard]] const std::vector<FixtureMentorPlayer>& players() const { return players_; }
    [[nodiscard]] const FixtureMentorPlayer* player(std::size_t index) const {
        return atOrNull(players_, index);
    }
    [[nodiscard]] std::optional<std::size_t> playerNamed(const QString& name) const;

    // The avatar's two seats at this table: the subject it is as a MENTOR, and
    // the subject it is as somebody's apprentice. Either may be absent, and a
    // character can genuinely be both.
    [[nodiscard]] std::optional<std::size_t> asMentor() const { return asMentor_; }
    [[nodiscard]] std::optional<std::size_t> asApprentice() const { return asApprentice_; }
    // Who the avatar is apprenticed TO, derived from the seat rather than stored
    // twice: two fields could disagree about the same relationship.
    [[nodiscard]] std::optional<std::size_t> mentorOfAvatar() const;

    // Everybody apprenticed to this subject, in fixture order.
    [[nodiscard]] std::vector<std::size_t> apprenticesOf(std::size_t mentor) const;

    [[nodiscard]] const FixtureMentorCooldowns& cooldowns() const { return cooldowns_; }
    [[nodiscard]] const FixtureMentorCooldowns& predicted() const { return predicted_; }

    // Virtual time passed: the four running cooldowns come down by `deltaMs`,
    // quietly and to a floor of zero. `predicted_` stands still -- it is a
    // forecast of the NEXT cooldown's length, not a countdown.
    void tickTimers(std::int64_t deltaMs) {
        if (deltaMs <= 0)
            return;
        for (std::int64_t FixtureMentorCooldowns::* const held :
             {&FixtureMentorCooldowns::mentorRefuseMs, &FixtureMentorCooldowns::apprenticeRefuseMs,
              &FixtureMentorCooldowns::mentorFlagMs, &FixtureMentorCooldowns::apprenticeFlagMs})
            cooldowns_.*held = std::max<std::int64_t>(0, cooldowns_.*held - deltaMs);
    }
    [[nodiscard]] const QString& message() const { return message_; }
    [[nodiscard]] bool mentorFlag() const { return mentorFlag_; }
    [[nodiscard]] bool apprenticeFlag() const { return apprenticeFlag_; }
    [[nodiscard]] bool canBeMentor() const { return canBeMentor_; }
    [[nodiscard]] bool canBeApprentice() const { return canBeApprentice_; }

    // The message a mentor shows their apprentices. Only a mentor has one
    // ("Сработает если главный игрок - ментор"), so this refuses for anybody
    // else rather than keeping a message nothing would ever show.
    [[nodiscard]] bool setMessage(QString message);

    // The two flags. Refused while the matching cooldown is still running --
    // which is the whole point of the cooldowns being reported at all.
    enum class Seat : std::uint8_t { Mentor, Apprentice };
    [[nodiscard]] bool setFlag(Seat seat, bool wanted);

    // Throws an apprentice out, or walks away from a mentor. Both refuse under
    // their cooldown, and both answer which subject left so the caller can name
    // it in the event the client sends.
    [[nodiscard]] std::optional<std::size_t> refuseApprentice(std::size_t apprentice);
    [[nodiscard]] std::optional<std::size_t> refuseMentor();

private:
    std::vector<FixtureMentorPlayer> players_;
    FixtureMentorCooldowns cooldowns_;
    FixtureMentorCooldowns predicted_;
    QString message_;
    bool mentorFlag_ = false;
    bool apprenticeFlag_ = false;
    bool canBeMentor_ = false;
    bool canBeApprentice_ = false;
    std::optional<std::size_t> asMentor_;
    std::optional<std::size_t> asApprentice_;
};

} // namespace aoui::emu
