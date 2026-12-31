#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include <QByteArray>
#include <QString>

#include "emu/lua_mode.h"
#include "emu/spell_input.h"

// Everything that was ever done TO a run, in order, with the virtual time it
// happened at.
//
// A run is deterministic in one direction already: the clock is virtual and
// moves only when someone asks for a step, and the watchdog counts VM
// instructions rather than seconds, so the same inputs produce the same run.
// What was missing was the inputs -- they lived in whoever's hands were on the
// mouse. Written down, they make a run repeatable: as a regression an addon can
// keep, as a bug report someone else can reproduce, and as the only honest way
// to step a run BACKWARDS (there is no snapshot to restore -- the graph, the
// Lua state and the effect schedule are one tangle keyed by addresses -- so
// going back means running forwards again, one input short).
//
// The format is a line per entry, `<virtualMs> <verb> <args...>`, with a header
// that carries the fixture INLINE rather than by path: a fixture file edited
// after the fact would silently change what "the same run" means.
namespace aoui::emu {

// What was done. Deliberately flat -- this is a transcript, not a command
// pattern; whoever replays it switches on the verb.
struct InputEntry {
    enum class Verb : std::uint8_t {
        Step,       // a: elapsed ms
        Cursor,     // a, b: virtual x, y; c: outside canvas (0 inside, 1 outside); e: kbFlags
        CursorOff,  // c: clear hover (1), or also synthesize legacy outside motion (0)
        Click,      // a, b: x, y; c: button (0 left, 1 right); d: kind (0 single, 1 double); e: kbFlags
        // The two halves of a click, as the canvas sends them. A click records
        // itself as Click and replays as one: what these two exist for is the
        // gap in between, where a drag lives.
        Press,      // same arguments as Click
        Release,    // a, b: x, y; c: button; d: outside canvas (0 inside, 1 outside); e: kbFlags
        Wheel,      // a, b: x, y; c: direction (0 up, 1 down)
        Reaction,   // text: the reaction name
        Bind,       // text: the bind's reaction name
        Event,      // text: the event name
        Zone,       // text: "zone\tsubZone"
        Target,     // a: index into the fixture's units, -1 for nothing
        Combat,     // a: 0 idle, 1 fighting
        Health,     // a: absolute value
        Mana,       // a
        Rage,       // a
        PvPFlag,    // a: 0 off, 1 on
        Scenario,   // a written fight started; the script itself is in the header
        // text: a Lua line somebody ran INSIDE the run from the console. It is
        // an input like any other: it can move the graph, and a replay that
        // skipped it would diverge from the run it claims to repeat.
        Eval,
        // text: what was typed into whatever holds the focus, and c: one of the
        // editing keys beside the letters (EditKey below). A run has no
        // keyboard of its own -- the canvas is the keyboard -- so these are
        // inputs like a click, and a replay that dropped them would repeat a
        // run in which nobody typed.
        Type,
        EditKey,
        // text: a line the player sent from the chat box, exactly as typed.
        // Not the same input as Type: that one goes into whatever field an
        // ADDON focused, this one into the client's own chat line -- which is
        // where a slash command the client does not know becomes an event
        // every addon hears.
        Chat,
        // c: which of the dock's hand buttons (PokeKind below), d: on whom (the
        // roster slot), text: what the blow or the effect is called. They hit
        // the world directly and were the one input nothing recorded, so a run
        // somebody poked replayed as a run nobody had.
        Poke,
        // c: one of the keys that are not text (ControlKey below).
        Key,
        // a, b: the game window's new size in real pixels. The header's
        // `screen` line is where a run STARTED; this is the window changing
        // under it.
        Resize,
        // text: an expression the DEBUGGER asked in a stopped frame -- a watch,
        // a breakpoint's condition, a logpoint's braces. Written down so the
        // journal says the run was looked into, and NOT run again by a replay:
        // it read a frame's locals, and a replay has no frame to read them in.
        // A replay under the same breakpoints asks them again by itself.
        Probe,
        // text: portable key name, tab, and the text it produced; c: repeat.
        KeyStroke,
        PointerCancel, // the canvas lost the button before it received a release
        ScenarioInline, // text: JSON for this start only, independent of the header
    };

    // Enter, Esc, Tab and Shift+Tab: what a field, the Esc manager and the tab
    // ring answer. Named, not Qt codes, for the reason EditingKey is.
    enum class ControlKey : std::uint8_t { Enter, Escape, Tab, BackTab };
    enum class KeyRepeat : std::uint8_t { First, Repeat };

    // The dock's hand buttons: a tenth of the maximum off or back on, the test
    // effect on or off, and one more stack of it.
    enum class PokeKind : std::uint8_t { Hit, Heal, Buff, Stack, ExchangeInvite };

    // The keys that edit rather than insert. Named rather than left as Qt key
    // codes: the journal is text somebody reads and diffs, and Qt's numbers
    // would tie it to a Qt version.
    enum class EditingKey : std::uint8_t { Backspace, Delete, Left, Right, Home, End };

    std::int64_t atMs = 0;
    Verb verb = Verb::Step;
    double a = 0.0;
    double b = 0.0;
    int c = 0;
    int d = 0;
    int e = 0;
    QString text{};
};

// The longest stretch of virtual time one `step` line may ask for. A journal is
// a file, so the number in it is whatever somebody typed: the bound is checked
// when the line is read, before any clock arithmetic sees it. A day is far past
// any recorded frame, and still only 86 400 second-timer events to deliver.
inline constexpr std::int64_t kMaxJournalStepMs = 24LL * 60 * 60 * 1000;

class InputJournal {
public:
    // What the run was started with. Replaying into a differently configured
    // runtime would answer a different question than the one recorded.
    struct Header {
        float screenWidth = 0.0F;
        float screenHeight = 0.0F;
        QString commonScriptsDir{};
        QString fixtureJson{};  // inline, on purpose: see the file comment
        QString scenarioJson{}; // and the fight, for the same reason
        QString stockUiFingerprint{};
        LuaMode luaMode{};
        SpellInputPolicy spellInputPolicy = SpellInputPolicy::Compatible;
    };

    void setHeader(Header header) { header_ = std::move(header); }
    [[nodiscard]] const Header& header() const { return header_; }

    void record(const InputEntry& entry) { entries_.push_back(entry); }
    [[nodiscard]] const std::vector<InputEntry>& entries() const { return entries_; }
    [[nodiscard]] bool empty() const { return entries_.empty(); }
    void clear() { entries_.clear(); }

    // Everything up to but not including `index` -- what "one step back" is.
    [[nodiscard]] InputJournal prefix(std::size_t count) const;

    [[nodiscard]] QByteArray toText() const;
    // Refuses a malformed journal rather than guessing at it: a half-understood
    // transcript would replay as a DIFFERENT run and look like a real result.
    [[nodiscard]] static std::expected<InputJournal, QString> fromText(const QByteArray& text);

private:
    Header header_;
    std::vector<InputEntry> entries_;
};

} // namespace aoui::emu
