#pragma once

// How much of the documented Lua API this emulator actually answers.
//
// The number exists because "we implemented the API" is otherwise a claim
// nobody can check. Counting `installLibrary` entries in the sources does not
// work: common.DelayedCall and its neighbours are registered with a bare
// lua_setfield from event_bus.cpp, reaction_bus.cpp and text_groups.cpp, and a
// grep for the registration helper misses every one of them. The only honest
// count is taken from a running environment, which is what this does.

#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <vector>

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace aoui::emu {

struct ApiNames;
struct WorldFixture;

// What stands behind one documented name once the whole world is installed.
//
// Three states rather than two, and the third is the point. A name answered by
// a shared no-op (`nothing`, `emptyTable`) is not the API wall's stub, so a
// counter that only asked "is this the wall?" would score it as implemented --
// and the cheapest way to reach "100% of 1532" would be to register a no-op for
// every documented name. Placeholder is counted and reported separately so that
// route stays visible instead of being rewarded.
enum class ApiState : std::uint8_t {
    Stub,        // the API wall: announces itself once, returns nil
    Placeholder, // installed, but deliberately answers "nothing" / an empty list
    Real,        // an implementation of its own
};

struct ApiEntry {
    QString qualified; // "avatar.GetId" for a function, "ButtonSafe:SetVal" for a method
    ApiState state = ApiState::Stub;
};

// How many of each state a library or widget class holds.
struct ApiTally {
    int stub = 0;
    int placeholder = 0;
    int real = 0;

    [[nodiscard]] int documented() const { return stub + placeholder + real; }
};

struct ApiCoverage {
    // Every documented library function and widget method, sorted by name so
    // two measurements can be diffed at all.
    std::vector<ApiEntry> functions;
    std::vector<ApiEntry> methods;
    // Widget and value classes whose methods this measurement could not reach,
    // because nothing here can build an instance of them (Sound2DLuaSafe has no
    // model class, the Related*LuaSafe families hang off descriptor groups).
    // Reported rather than silently omitted: a coverage number that quietly
    // skipped a class would overstate itself.
    QStringList unmeasuredClasses;

    [[nodiscard]] int count(ApiState state) const;
    [[nodiscard]] int methodCount(ApiState state) const;
    [[nodiscard]] std::map<QString, ApiTally> byLibrary() const;
    [[nodiscard]] std::map<QString, ApiTally> byWidgetClass() const;
    [[nodiscard]] QJsonObject toJson() const;
};

// One implemented function that does not answer with everything its card says
// it answers with.
//
// "Real" and "correct" are different questions, and the counter above only asks
// the first. A sweep of the 192 functions that were real before this check
// existed found 15 dropping documented fields -- and the worst of them,
// unit.GetSex, killed any addon written to the documentation's own example.
// Without this, "1532/1532" could mean 1532 functions each a third wrong.
struct ShapeFinding {
    QString qualified;
    QStringList missing; // documented field names the answer did not carry
};

// What the audit could and could not look at, so a clean result cannot be
// mistaken for a complete one.
struct ShapeAudit {
    std::vector<ShapeFinding> findings;
    int checked = 0;   // functions actually called and compared
    int skipped = 0;   // documented a shape, but need an argument to produce it
    int notReal = 0;   // documented a shape, but nothing implements them yet
};

// Installs the whole environment over `fixture` and reads back what answers.
//
// Owns the synthetic addon it measures: the graph has to outlive the walk, and
// every caller that built its own was a chance for the two to drift apart.
// Fails only when the runtime cannot be created at all.
[[nodiscard]] std::expected<ApiCoverage, QString> measureCoverage();
[[nodiscard]] std::expected<ApiCoverage, QString> measureCoverage(const WorldFixture& fixture);

// One implemented function that answers the same thing about two different
// creatures.
//
// The counter above says whether a name is answered by something other than the
// wall; it cannot say whether that something LOOKS at what it was asked. A
// hard-coded `return false` scores as Real, because "Real" is decided by the
// address of the C function and a constant answer has an address like any
// other. That is the one way the 100% overstates itself, and this is the probe
// that finds it: ask about the avatar, ask about somebody else, and see whether
// the answer moved.
//
// A finding is NOT automatically a defect. Some answers are the same for
// everybody in this world and rightly so -- nobody in a fixture is AFK, and a
// world with one guild answers one guild's name. What the list is for is the
// same thing --placeholders was for: a work list that a person reads, and a
// ratchet that stops it growing behind our backs.
struct ConstantFinding {
    QString qualified;
    QString answer; // what it said about both of them, for the reader to judge
};

struct ConstantAudit {
    std::vector<ConstantFinding> findings;
    int checked = 0;    // called about every creature in the world and compared
    int notProbed = 0;  // no live argument for it, or it answered nil about all
    int subjects = 0;   // how many creatures it was asked about
    // Whether the world the probe ran in had two different creatures to ask
    // about at all. False makes every other number here meaningless, so it is
    // reported rather than left to be inferred from a suspiciously clean run.
    bool twoSubjects = false;
    // And whether those creatures were still there at the end. The probe calls
    // hundreds of functions in one world; if one of them moved it, every answer
    // after that was about a different world than the answers before, and the
    // findings mean nothing. Checked rather than assumed, because the first
    // version of this probe did exactly that and did not notice.
    bool worldHeldStill = false;
};

// Calls every implemented no-argument function that documents a record shape and
// compares the keys it produced against the ones its card names.
//
// Only no-argument functions, and that limit is the honest half of this tool:
// producing a valid ObjectId or ResourceId for the other 179 would mean knowing
// what each one wants, which is the work the domain suites do by hand. What is
// automatic here is the part that can be, and `skipped` says how much was not.
//
// A field the docs mark "or nil" is allowed to be absent -- absence IS its
// documented answer -- so the comparison is "no documented name is unknown to
// the implementation", checked against what the call actually returned.
[[nodiscard]] std::expected<ShapeAudit, QString> auditShapes();

// Asks every implemented function that takes a creature about two of them.
[[nodiscard]] std::expected<ConstantAudit, QString> auditConstants();

// Every global a script can read once the whole environment is installed, split
// the way a linter needs it: a library table is checked member by member,
// anything else only by its name.
//
// Taken from the running environment rather than from ApiNames, because the
// API list is only part of what a script meets. The client's AddonBase aliases
// (GetEWs, LogInfo), its table.nkeys, mainForm and ADDON_NAME are in no card,
// and a linter built from the cards alone would call every one of them a typo.
struct GlobalSurface {
    struct Library {
        std::string name;
        std::vector<std::string> members; // sorted
    };
    std::vector<std::string> values; // sorted; functions, constants, mainForm, _G itself
    std::vector<Library> libraries;  // sorted by name
};

// Reads the surface raw -- lua_next never wakes a read guard, so the walk
// cannot report the environment to itself -- from an environment built the
// same way measureCoverage builds its own. Fails only when the runtime cannot
// be created at all.
[[nodiscard]] std::expected<GlobalSurface, QString> readGlobalSurface();

} // namespace aoui::emu
