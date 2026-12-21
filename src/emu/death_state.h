#pragma once

#include <cstdint>
#include <optional>

#include <QString>

#include "emu/world_fixture.h"
#include "emu/world_roster.h"

namespace aoui::emu {

[[nodiscard]] inline bool isMyrrh(const FixtureCurrency& currency) {
    return currency.sysName == u"myrrh";
}

// The roster's dead flag remains set until the avatar is alive again. Only
// Waiting and Ready place the avatar in the DeathRealm rather than at the body.
struct DeathState {
    enum class Phase : std::uint8_t { Outside, Waiting, Ready };
    enum class Reply : std::uint8_t { None, Accept, Decline, Respawn, CallSpark, FinallyRespawn };
    struct Offer {
        SlotId unit{};
        QString name{};
    };

    Phase phase = Phase::Outside;
    std::int64_t startedMs = 0;
    // A resurrection offer and a travelling spark are mutually exclusive.
    std::optional<std::int64_t> deadlineMs{};
    std::optional<Offer> offer{};
    std::uint64_t serial = 0;
    bool transitioning = false;
    bool notifying = false;
    Reply pending = Reply::None;

    // The first valid reply wins. A callback in one VM cannot change the
    // phase while another VM is still receiving the same question.
    [[nodiscard]] bool defer(Reply reply) {
        if (!notifying)
            return false;
        if (pending == Reply::None)
            pending = reply;
        return true;
    }

    [[nodiscard]] bool inRealm() const { return phase != Phase::Outside; }
    [[nodiscard]] bool waiting() const { return phase == Phase::Waiting; }
    [[nodiscard]] bool ready() const { return phase == Phase::Ready; }
};

} // namespace aoui::emu
