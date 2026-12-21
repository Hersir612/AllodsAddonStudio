#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include <QString>

#include "emu/world_ids.h"
#include "emu/world_roster.h"

struct lua_State;

// Which creatures the client bothers to report about.
//
// Unit frames and combat addons subscribe to the documented personal events. The client "формирует [их] только для тех объектов,
// для которых хотя-бы один аддон включил персональное событие на конкретную
// пару (событие : объект)". An addon claims a pair through
// common.EnablePersonalEvent, or gets a claim made for it when it registers a
// handler with a filter naming an object.
//
// Modelling this is what separates "the emulator sent an event" from "the game
// would have". Forgetting a claim is a real and common bug -- the bar simply
// never updates, in the game, with no error anywhere -- and a run that
// broadcasts everything can never show it. So: an event about a creature nobody
// claimed is dropped, and the run says so once, by name.
//
// The table is global to the whole interface, and in the game the rest of the
// interface is holding claims of its own: the stock unit frames watch the
// avatar and its target, which is why an addon like MSBT can subscribe to
// damage with no filter and no claim and still see the avatar's fights. The
// emulator plays that part -- the baseline below -- or it would be stricter
// than the game rather than equal to it.
namespace aoui::emu {

class EventPayload;
class EventBus;

class PersonalEvents {
public:
    PersonalEvents() = default;
    // Holds a borrowed roster and is the ONE claim table of a run: a copy would
    // answer for claims nobody is making, next to a roster nobody is changing.
    PersonalEvents(const PersonalEvents&) = delete("one claim table per run");
    PersonalEvents& operator=(const PersonalEvents&) = delete("one claim table per run");
    PersonalEvents(PersonalEvents&&) = delete("one claim table per run");
    PersonalEvents& operator=(PersonalEvents&&) = delete("one claim table per run");
    ~PersonalEvents() = default;
    // The closed set, verbatim from CommonEnablePersonalEvent.md. Claiming
    // anything outside it is an error in the client (which is why AceEvent
    // wraps the call in pcall), so it is an error here.
    [[nodiscard]] static bool isPersonal(const std::string& event);

    static constexpr int kMaxPerAddon = 10;
    static constexpr int kMaxGlobal = 200;

    void attach(const WorldRoster* roster) { roster_ = roster; }

    enum class ClaimResult : std::uint8_t { Ok, OverAddonLimit, OverGlobalLimit };
    [[nodiscard]] ClaimResult claim(const EventBus& owner, const std::string& event, int id);
    void release(const EventBus& owner, const std::string& event, int id);
    // What the rest of the interface is watching: the avatar and whoever it has
    // targeted. Not a claim by the addon -- it is never counted against the
    // addon's limits and never released by it.
    void setBaseline(SlotId avatar, std::optional<SlotId> target);

    // Whether an event about `unit` reaches the addon at all.
    [[nodiscard]] bool delivers(lua_State* L, const std::string& event, const EventPayload& payload) const;

    // How many claims the addon holds, for the run's report.
    [[nodiscard]] int claimCount() const { return total_; }

    // The creature's name, for a diagnostic a person has to read. Falls back to
    // the slot number for one that has already left the world.
    [[nodiscard]] QString nameOf(CombatTarget unit) const;
    [[nodiscard]] static QString identityOf(CombatTarget target);

private:
    using Pair = std::pair<std::string, int>;

    std::map<Pair, std::map<const EventBus*, int>> claims_;
    std::set<SlotId> baseline_;
    int total_ = 0;
    const WorldRoster* roster_ = nullptr;
};

} // namespace aoui::emu
