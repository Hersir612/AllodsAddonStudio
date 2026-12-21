#include "emu/world_mentor.h"

#include "emu/world_fixture.h"

#include <optional>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/indexing.h"

namespace aoui::emu {

MentorWorld::MentorWorld(const WorldFixture& fixture)
    : players_(fixture.mentorPlayers), cooldowns_(fixture.mentorCooldowns),
      predicted_(fixture.mentorPredictedCooldowns), message_(fixture.mentorMessage),
      mentorFlag_(fixture.mentorFlag), apprenticeFlag_(fixture.apprenticeFlag),
      canBeMentor_(fixture.canBeMentor), canBeApprentice_(fixture.canBeApprentice),
      asMentor_(fixture.avatarAsMentor), asApprentice_(fixture.avatarAsApprentice) {
    for (std::optional<std::size_t>* seat : {&asMentor_, &asApprentice_})
        if (seat->has_value() && **seat >= players_.size())
            seat->reset();
}

std::optional<std::size_t> MentorWorld::playerNamed(const QString& name) const {
    if (name.isEmpty())
        return std::nullopt;
    for (const auto& [at, one] : std::views::enumerate(players_))
        if (one.name == name)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> MentorWorld::mentorOfAvatar() const {
    if (!asApprentice_.has_value())
        return std::nullopt;
    const FixtureMentorPlayer* const self = player(*asApprentice_);
    return self != nullptr ? playerNamed(self->mentorName) : std::nullopt;
}

std::vector<std::size_t> MentorWorld::apprenticesOf(std::size_t mentor) const {
    std::vector<std::size_t> found;
    const FixtureMentorPlayer* const teacher = player(mentor);
    if (teacher == nullptr)
        return found;
    for (const auto& [at, one] : std::views::enumerate(players_))
        if (std::cmp_not_equal(at, mentor) && one.mentorName == teacher->name)
            found.push_back(static_cast<std::size_t>(at));
    return found;
}

bool MentorWorld::setMessage(QString message) {
    if (!asMentor_.has_value() || message == message_)
        return false;
    message_ = std::move(message);
    return true;
}

bool MentorWorld::setFlag(Seat seat, bool wanted) {
    const bool mentor = seat == Seat::Mentor;
    bool& flag = mentor ? mentorFlag_ : apprenticeFlag_;
    if (flag == wanted)
        return false; // nothing moved, so nothing to announce
    // "кулдаун на СБРОС флага" -- raising one is free, lowering one waits.
    const std::int64_t cooldown =
        mentor ? cooldowns_.mentorFlagMs : cooldowns_.apprenticeFlagMs;
    if (!wanted && cooldown > 0)
        return false;
    if (wanted && !(mentor ? canBeMentor_ : canBeApprentice_))
        return false;
    flag = wanted;
    return true;
}

std::optional<std::size_t> MentorWorld::refuseApprentice(std::size_t apprentice) {
    if (!asMentor_.has_value() || cooldowns_.apprenticeRefuseMs > 0)
        return std::nullopt;
    const FixtureMentorPlayer* const teacher = player(*asMentor_);
    FixtureMentorPlayer* const leaving = atOrNull(players_, apprentice);
    if (teacher == nullptr || leaving == nullptr || leaving->mentorName != teacher->name)
        return std::nullopt;
    // The subject stays in the list and stops being an apprentice, exactly as an
    // abandoned quest stays in the book: the index IS the identity for the run.
    leaving->mentorName.clear();
    return apprentice;
}

std::optional<std::size_t> MentorWorld::refuseMentor() {
    if (!asApprentice_.has_value() || cooldowns_.mentorRefuseMs > 0)
        return std::nullopt;
    const std::optional<std::size_t> teacher = mentorOfAvatar();
    FixtureMentorPlayer* const self = atOrNull(players_, *asApprentice_);
    if (!teacher.has_value() || self == nullptr)
        return std::nullopt;
    self->mentorName.clear();
    return teacher;
}

} // namespace aoui::emu
