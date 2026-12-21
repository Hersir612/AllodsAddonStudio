#pragma once

#include <cstdint>
#include <optional>

#include <QString>

#include "emu/combat_script.h"
#include "emu/world_roster.h"

namespace aoui::emu {

class WorldHost;

// Runs a written fight against the world, on the run's virtual clock.
//
// It owns the schedule and nothing else: every step turns into a call on
// WorldHost, which is what changes the world and announces it. Keeping the two
// apart is what makes the dock's "hit the target" button and a scenario's
// twentieth hit the same thing to everyone downstream.
//
// Time comes from the bus, never from a wall clock, so a scenario advances only
// when somebody steps the run -- and the same file, over the same fixture,
// produces the same fight every time.
class CombatDirector {
public:
    explicit CombatDirector(WorldHost& world) : world_(&world) {}

    // Borrowed pointers into one run; a copy would drive a world nobody is
    // looking at, and a move would leave the run without its director.
    CombatDirector(const CombatDirector&) = delete("a director drives one world");
    CombatDirector& operator=(const CombatDirector&) = delete("a director drives one world");
    CombatDirector(CombatDirector&&) = delete("a director drives one world");
    CombatDirector& operator=(CombatDirector&&) = delete("a director drives one world");
    ~CombatDirector() = default;

    // Loads a fight and rewinds to its start. The clock does not move here:
    // nothing happens until the run is stepped.
    void play(CombatScript script, std::int64_t nowMs);
    void stop() { playing_ = false; }
    [[nodiscard]] bool playing() const { return playing_; }
    [[nodiscard]] const CombatScript& script() const { return script_; }
    // How far in, in the scenario's own milliseconds.
    [[nodiscard]] std::int64_t positionMs(std::int64_t nowMs) const {
        return playing_ ? nowMs - startedMs_ : 0;
    }
    // How many steps have already happened, for the dock's progress and for a
    // report that wants to say a scenario ran to its end.
    [[nodiscard]] std::size_t done() const { return next_; }

    // Runs everything due at or before `nowMs`. Called from the runtime's step,
    // before the effects and the frame handler: a fight is the world moving,
    // and the world moves before anybody is told about it.
    void advance(std::int64_t nowMs);

private:
    // A step names participants by name; this is where a name becomes an
    // identity. "avatar" and "target" are the two every fixture answers for.
    [[nodiscard]] std::optional<SlotId> resolve(const QString& name) const;
    void run(const CombatStep& step);

    WorldHost* world_;
    CombatScript script_;
    bool playing_ = false;
    std::int64_t startedMs_ = 0;
    std::size_t next_ = 0;
};

} // namespace aoui::emu
