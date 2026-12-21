#pragma once

// The engine's EscSequenceManager, as an addon meets it.
//
// This one is worth modelling faithfully rather than answering with silence,
// because the client PUNISHES misuse: break one of its rules and the addon is
// banned from the manager until the player fully exits the game -- a reload
// does not clear it. That makes every mistake cost a real restart to retest,
// which is exactly the loop an emulator exists to remove. Here the same
// mistakes produce the same errors, immediately and for free.
//
// The rules, from the engine's own documentation:
//   1. at most five locks held by one addon at a time;
//   2. every CLOSE aimed at this addon must be acknowledged with
//      NotifyEscSequence(false, rank);
//   3. no deadlocks;
//   4. wrong argument counts are rejected silently by the engine -- so
//      RegisterEscSequence() with no argument never registers, and every later
//      Notify fails with NOTIFY_NOREG until the addon becomes a ZOMBIE.

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include <QString>

namespace aoui::emu {

class EventBus;
class LuaVm;

// The events the manager sends an addon. No event card lists them -- they are
// the manager's own protocol -- so the API stubs add them to the EVENT_*
// names an event parameter accepts (`--api-stubs`).
inline constexpr std::array<std::string_view, 3> kEscSequenceEvents{
    "SCRIPT_ESCSEQUENCE_CLOSE", "SCRIPT_ESCSEQUENCE_ERROR", "SCRIPT_ESCSEQUENCE_READY"};

// Why the manager refused something. The numbers are the engine's own, in the
// order its SCRIPT_ESCSEQUENCE_ERROR reason codes run.
enum class EscError : std::uint8_t {
    Register = 0,
    Unregister = 1,
    DoubleRegister = 2,
    NotifyWithoutRegister = 3,
    NotifyBadRank = 4,
    NotifyOverLimit = 5,
    NotifyRelease = 6,
    Zombie = 7,
};

// The manager for one run.
class EscSequenceHost {
public:
    // "≤ 5 escapes per addon at any time" -- the engine's own limit, and the
    // one an addon leaking locks trips first.
    static constexpr int kMaxHeldLocks = 5;

    EscSequenceHost(LuaVm& vm, EventBus& bus) : vm_(&vm), bus_(&bus) {}

    // Installs userMods.RegisterEscSequence / NotifyEscSequence.
    void install();

    // Fires SCRIPT_ESCSEQUENCE_READY, which is what an addon waits for before
    // registering. The client takes a second or two to get here; the run does it
    // once, on the first step, so an addon that registers eagerly still sees the
    // same ordering it would in the game.
    void announceReady();

    [[nodiscard]] bool registered() const { return registered_; }
    [[nodiscard]] int heldLocks() const { return static_cast<int>(held_.size()); }

    // The player pressed Esc and no field took it. The manager closes this
    // addon's innermost lock -- the highest rank it holds -- by sending
    // SCRIPT_ESCSEQUENCE_CLOSE { addonName, rank }, and the addon must answer
    // NotifyEscSequence(false, rank) (rule 2). One that does not is banned
    // until the game is restarted; the run marks it a zombie and says so.
    // False when there was no lock to close (the client then opens its menu).
    // `addonName` is what common.GetAddonSysName answers, which is what an
    // addon compares the event's own field against.
    [[nodiscard]] bool escape(const QString& addonName);

private:
    LuaVm* vm_;
    EventBus* bus_;
    bool registered_ = false;
    bool zombie_ = false;
    // The ranks this addon currently holds, innermost last. A vector rather than
    // a count because releasing names a rank, and releasing one never taken is
    // its own error.
    std::vector<int> held_;

    friend struct EscAccess;
};

} // namespace aoui::emu
