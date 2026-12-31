#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QJsonObject>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTextStream>

#include "emu/combat_script.h"
#include "emu/debug_report.h"
#include "emu/debugger.h"
#include "emu/input_journal.h"
#include "emu/lua_mode.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/run_report.h"
#include "emu/spell_input.h"
#include "emu/stock_interface.h"
#include "emu/world_fixture.h"
#include "io/client_interface.h"

// One run of --emulate, apart from the command line that asked for it: how a
// run is set up, what it answers with, and the two ways of running -- one addon
// in its own world, or several in one (cli/emulate_cli.cpp reads the flags and
// chooses).
namespace aoui::cli {

// Whether a stop asks the terminal what to do next.
enum class DebugInteractive : std::uint8_t { No, Yes };

// How one run is set up, shared by the single-addon and the corpus paths.
struct EmulateSettings {
    std::filesystem::path commonScriptsDir;
    aoui::emu::WorldFixture world = aoui::emu::WorldFixture::builtin();
    QString fixtureJson;
    QString snapshot;
    QString modal;
    bool checkFrames = false;
    std::optional<int> relogin;
    QString failureScreenshot;
    QString configIn, configOut, previousAddon, previousCharacter, character;
    std::optional<QJsonObject> replaySettings;
    QString testFile;
    QByteArray testSource;
    // How strictly the run holds an ask about the client's own interface
    // against the map of it. Lenient by default: the map is a walk of one
    // client at one moment, so an ask it cannot speak to is answered and
    // reported rather than raised.
    aoui::emu::stock::Policy stockPolicy = aoui::emu::stock::Policy::Lenient;
    aoui::io::StockUiSource stockUi = aoui::io::StockUiSource::Auto;
    QString expectedStockUi;
    emu::LuaMode luaMode{};
    emu::SpellInputPolicy spellInputPolicy = emu::SpellInputPolicy::Compatible;
    int ticks = 60; // two virtual seconds: the client's AceAddon layer only
                    // enables an addon on the first EVENT_SECOND_TIMER
    enum class Exercise : std::uint8_t { No, Yes } exercise = Exercise::No;
    // Human: the run's log streams to stdout as a person watching wants it.
    // Json: nothing but the report, so the output stays parseable.
    enum class Output : std::uint8_t { Human, Json } output = Output::Human;
    // A journal to write when the run ends, and one to replay instead of
    // ticking. Replaying is not "in addition": the journal already says how
    // many steps were taken and when, so a --ticks on top would be a different
    // run wearing the same name.
    QString recordTo;
    // The journal --replay named, read with the flags; its header has already
    // set up the world, the CoreScripts folder and `startScreen` above and
    // below (emu/journal_setup.h).
    std::optional<aoui::emu::InputJournal> replay;
    // The window the run begins in, when a journal's header says so.
    std::optional<QSizeF> startScreen;
    // The game window, when not the one the run starts in (--screen).
    std::optional<QSizeF> screen;
    // A written fight to play against this world, and the bytes it was read
    // from -- the journal embeds the fight itself, never a path to it.
    std::optional<aoui::emu::CombatScript> scenario;
    QString scenarioJson;
    // Whether the run is measured, in what unit, and where the profile goes.
    // A separate document on purpose: the run report is gated on being a
    // function of its inputs, and a wall-clock number is a function of the
    // machine (docs/conventions.md).
    aoui::emu::ProfileMode profile = aoui::emu::ProfileMode::Off;
    aoui::emu::CallDetail profileDetail = aoui::emu::CallDetail::Off;
    int profileTicks = aoui::emu::Profiler::kDefaultTickInstructions;
    QString profileOut;
    int profileTop = 20; // rows of the human table; 0 = all of them
    // Whether the run is watched, what it is watched for, and where the record
    // of the stops goes. A separate document for the same reason the profile is
    // one: where a person chose to stop is a function of the person.
    aoui::emu::DebugMode debug = aoui::emu::DebugMode::Off;
    std::vector<aoui::emu::Breakpoint> breakpoints;
    QString debugOut;
    // Whether a stop asks the terminal what to do next. Off by default, and
    // deliberately: a gate runs with nothing attached to stdin, and a front
    // that waited there would hang the suite for ever. Without it a stop is
    // recorded and the run continues, which is also what a batch session wants.
    DebugInteractive interactive = DebugInteractive::No;
    // How many stops before the run is torn down. A guard, not a preference:
    // a breakpoint on a frame handler hits sixty times a second, and an
    // unattended run that stopped at every one of them would never end.
    int stopLimit = 20;
};

// One addon's run: what happened, what it cost when someone asked, and where it
// was stopped when someone was watching.
struct RunOutcome {
    aoui::emu::RunReport report;
    std::optional<aoui::emu::PerfReport> profile;
    std::optional<aoui::emu::DebugReport> debug;
};

// The exit code of a command line that cannot be acted on.
inline constexpr int kBadInputExit = 2;

// Reads every --break* out of the command line, in the order given; the exit
// code instead when the line is bad input (the reason goes to `err`). See the
// definition.
[[nodiscard]] std::expected<std::vector<aoui::emu::Breakpoint>, int>
readBreakpoints(const QStringList& args, QTextStream& err);

// Runs one addon and reports it. Nullopt means the addon could not be opened
// at all, which is bad input rather than a failing addon.
[[nodiscard]] std::optional<RunOutcome> emulateOne(const std::filesystem::path& rootFile,
                                                   const EmulateSettings& settings,
                                                   const QStringList& args, QTextStream& out);

// Runs SEVERAL addons in one world, as a player has several installed. See the
// definition for why it is not a loop over emulateOne.
[[nodiscard]] QJsonObject emulateTogether(const std::vector<std::filesystem::path>& descriptors,
                                          const EmulateSettings& settings, const QStringList& args,
                                          QTextStream& out);

} // namespace aoui::cli
