#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include "app/EmulatorSession.h"
#include "base/fs_util.h"
#include "cli/common.h"
#include "cli/emulate_run.h"
#include "cli/modes.h"
#include "emu/addon_runtime.h"
#include "emu/api_coverage.h"
#include "emu/api_stubs.h"
#include "emu/class_action_presets.h"
#include "emu/combat_script.h"
#include "emu/corpus_baseline.h"
#include "emu/debug_report.h"
#include "emu/debugger.h"
#include "emu/input_journal.h"
#include "emu/journal_setup.h"
#include "emu/lua_mode.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/run_report.h"
#include "emu/screen_geometry.h"
#include "emu/stock_interface.h"
#include "emu/world_fixture.h"
#include "io/archive_extract.h"
#include "io/client_interface.h"

namespace aoui::cli {

namespace fs = std::filesystem;

// `--emulate <addon> [--ticks N] [--common <dir>] [--fixture <world.json>]`:
// run an addon's scripts headlessly, the same way the Emulator dock does, and
// report what happened -- for an addon repository's CI, where "does it still
// load and survive a few seconds" is the question a pull request has to answer.
//
// Exit 0 = the addon loaded and no script or handler raised; 1 = something
// raised; 2 = bad input. Calls the emulator has no model for are printed but
// never fail the run: that list is a property of the emulator, not of the addon.

namespace {

constexpr std::array kEmulateFlags{
    FlagSpec{.name = QLatin1StringView("--emulate")},
    FlagSpec{.name = QLatin1StringView("--failure-screenshot"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--config-in"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--config-out"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--previous-addon"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--previous-character"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--character"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--test"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--common"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--fixture"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--scenario"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--ticks"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--corpus"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--addon"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--together")},
    FlagSpec{.name = QLatin1StringView("--baseline"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--write-baseline"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--record"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--replay"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--game-root"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--screen"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--stock"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--lua-encoding"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--spell-input-policy"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--stock-ui"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--exercise")},
    FlagSpec{.name = QLatin1StringView("--check-layout")},
    FlagSpec{.name = QLatin1StringView("--check-frames")},
    FlagSpec{.name = QLatin1StringView("--modal"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--relogin"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--snapshot"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--json")},
    FlagSpec{.name = QLatin1StringView("--profile"), .value = FlagValue::Optional},
    FlagSpec{.name = QLatin1StringView("--profile-out"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--profile-top"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--profile-ticks"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--profile-functions")},
    FlagSpec{.name = QLatin1StringView("--debug")},
    FlagSpec{.name = QLatin1StringView("--debug-interactive")},
    FlagSpec{.name = QLatin1StringView("--debug-out"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--debug-stops"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--break"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--break-seam"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--break-api"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--break-error")},
    FlagSpec{.name = QLatin1StringView("--break-if"), .value = FlagValue::Required},
    FlagSpec{.name = QLatin1StringView("--log-point"), .value = FlagValue::Required}};

// What `--emulate` with nothing to run prints. Kept beside the table it
// describes, and checked against it: --game-root, --baseline and
// --write-baseline were all accepted for a release or more while this text never
// named them, which is the drift a flag table and a paragraph of prose get into.
constexpr std::string_view kEmulateUsage =
    "usage: --emulate <AddonDesc.(UIAddon).xdb | addon folder> "
    "[--failure-screenshot file.png] [--previous-addon addon] [--previous-character name] "
    "[--config-in file.json] [--config-out file.json] [--character name] "
    "[--test <file.lua>] [--ticks N] [--common <SampleCommon dir>] [--fixture "
    "<world.json|class:CLASS|purgatory>] "
    "[--scenario <fight.json|purgatory>] [--exercise] [--check-layout] [--check-frames] [--modal "
    "<widget>] [--relogin <ticks>] [--snapshot <file.json>] [--json]\n"
    "        [--game-root <game folder>]  (where the game's own icons come from; found "
    "beside the addon when it is inside a client)\n"
    "        [--screen WxH]  (the game window in real pixels; the run starts at 1920x1080 "
    "and is resized to it)\n"
    "        [--stock off|lenient|strict]  (how strictly the client's own interface "
    "is held to the map of it)\n"
    "        [--lua-encoding auto|utf8|cp1251] [--spell-input-policy compatible|strict]\n"
    "        [--stock-ui auto|client|map]  (load the installed client UI or use its widget map)\n"
    "        [--record <journal>] [--replay <journal>]\n"
    "        [--profile [count|time]] [--profile-out <file.json>] "
    "[--profile-top N] [--profile-ticks N]\n"
    "        [--profile-functions]\n"
    "        [--debug] [--debug-interactive] [--debug-out <file.json>] "
    "[--debug-stops N]\n"
    "        [--break <file:line>] [--break-seam <kind[:subject]>] "
    "[--break-api <library.Member>] [--break-error]\n"
    "        [--break-if <expr>] [--log-point <text>]  (both attach to the --break "
    "before them)\n"
    "   or: --emulate --corpus <dir with addon folders> [same options] "
    "[--baseline <file.json>] [--write-baseline <file.json>]\n"
    "   or: --emulate --addon <a> --addon <b> ... --together   "
    "(one world, one clock, one audience)\n";

} // namespace

static_assert(namesEveryFlag(kEmulateUsage, kEmulateFlags),
              "a flag --emulate accepts is missing from its usage text");

namespace {

// The value written after `name`, or nothing: for a flag given once.
[[nodiscard]] QString option(const QStringList& args, const QString& name) {
    const qsizetype at = args.indexOf(name);
    return at >= 0 && at + 1 < args.size() ? args.at(at + 1) : QString();
}

// A test has exactly one addon and one clock. Reject extra positional
// arguments and flag combinations before opening any output files.
[[nodiscard]] bool readTestFlags(const QStringList& args, EmulateSettings& settings,
                                 QTextStream& out) {
    if (!args.contains(QStringLiteral("--test")))
        return true;
    if (args.value(2).isEmpty() || args.at(2).startsWith(u"--")) {
        out << "--test requires --emulate <single addon>\n";
        return false;
    }
    const QSet<QString> allowed{QStringLiteral("--failure-screenshot"),
                                QStringLiteral("--lua-encoding"),
                                QStringLiteral("--spell-input-policy"),
                                QStringLiteral("--config-in"),
                                QStringLiteral("--config-out"),
                                QStringLiteral("--previous-addon"),
                                QStringLiteral("--previous-character"),
                                QStringLiteral("--character"),
                                QStringLiteral("--test"),
                                QStringLiteral("--fixture"),
                                QStringLiteral("--scenario"),
                                QStringLiteral("--ticks"),
                                QStringLiteral("--common"),
                                QStringLiteral("--game-root"),
                                QStringLiteral("--screen"),
                                QStringLiteral("--json"),
                                QStringLiteral("--check-layout"),
                                QStringLiteral("--check-frames"),
                                QStringLiteral("--modal"),
                                QStringLiteral("--relogin"),
                                QStringLiteral("--snapshot")};
    QSet<QString> seen;
    for (qsizetype i = 3; i < args.size(); ++i) {
        const auto& flag = args.at(i);
        if (!allowed.contains(flag) || seen.contains(flag)) {
            out << "unexpected or repeated argument with --test: " << flag << "\n";
            return false;
        }
        seen.insert(flag);
        if (flag == u"--json" || flag == u"--check-layout" || flag == u"--check-frames")
            continue;
        const QString value = args.value(++i);
        if (value.isEmpty() || value.startsWith(u"--")) {
            out << flag << " requires a value\n";
            return false;
        }
        if (flag == u"--ticks") {
            bool ok = false;
            settings.ticks = value.toInt(&ok);
            if (!ok || settings.ticks < 0) {
                out << "--ticks requires a non-negative integer\n";
                return false;
            }
        }
    }
    settings.testFile = option(args, QStringLiteral("--test"));
    QFile file(settings.testFile);
    if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
        out << "cannot read test " << settings.testFile << "\n";
        return false;
    }
    settings.testSource = file.readAll();
    if (file.error() != QFileDevice::NoError || settings.testSource.contains('\0')) {
        out << "--test requires readable Lua source: " << settings.testFile << "\n";
        return false;
    }
    return true;
}

// The flags below are read in groups, each into `settings`, in the order the
// groups are called -- which is the order a line with two mistakes is answered
// in. Like readBreakpoints, each returns an exit code only when the line is bad
// input; nullopt means it was read.

[[nodiscard]] std::optional<int> readRuntimeModes(const QStringList& args,
                                                  EmulateSettings& settings, QTextStream& out) {
    const auto encodingFlag = QStringLiteral("--lua-encoding");
    const auto policyFlag = QStringLiteral("--spell-input-policy");
    if (args.count(encodingFlag) > 1 || args.count(policyFlag) > 1) {
        out << "specify each Lua encoding and spell input policy only once\n";
        return kBadInputExit;
    }
    if (args.contains(encodingFlag)) {
        const auto value = option(args, encodingFlag);
        settings.luaMode.requested = emu::explicitEncoding(value);
        if (!settings.luaMode.requested && value != u"auto") {
            out << "--lua-encoding wants auto, utf8 or cp1251\n";
            return kBadInputExit;
        }
    }
    if (args.contains(policyFlag)) {
        const auto policy = emu::spellPolicyFromName(option(args, policyFlag));
        if (!policy) {
            out << "--spell-input-policy wants compatible or strict\n";
            return kBadInputExit;
        }
        settings.spellInputPolicy = *policy;
    }
    return std::nullopt;
}

// Where the run happens and how it is reported: --common, --fixture,
// --scenario, --ticks, --stock, --exercise, --record, --screen, --json.
[[nodiscard]] std::optional<int> readWorldFlags(const QStringList& args, EmulateSettings& settings,
                                                QTextStream& out) {
    if (const QString common = option(args, QStringLiteral("--common")); !common.isEmpty())
        settings.commonScriptsDir = aoui::io::toPath(common);
    if (const QString fixture = option(args, QStringLiteral("--fixture")); !fixture.isEmpty()) {
        QFile file(fixture == u"purgatory" ? QStringLiteral(":/emu/world_purgatory.json")
                                           : fixture);
        const bool preset = fixture.startsWith(QLatin1StringView("class:"));
        if (!preset && !file.open(QIODevice::ReadOnly)) {
            out << "cannot read fixture " << fixture << "\n";
            return 2;
        }
        const QByteArray json = preset ? aoui::emu::demoClassWorld(fixture.mid(6).toUpper())
                                       : aoui::emu::expandClassActionDocument(file.readAll());
        if (preset && json.isEmpty()) {
            out << "unknown class fixture " << fixture << "\n";
            return 2;
        }
        auto parsed = aoui::emu::WorldFixture::fromJson(json);
        if (!parsed) {
            out << "fixture " << fixture << ": " << parsed.error() << "\n";
            return 2;
        }
        settings.world = std::move(*parsed);
        settings.fixtureJson = QString::fromUtf8(json);
    }
    if (const QString fight = option(args, QStringLiteral("--scenario")); !fight.isEmpty()) {
        // A scenario names its participants; the built-in ones expect the
        // fixture they ship beside, and a mismatch shows up as a fight in
        // which nothing happens rather than as an error.
        QFile file(fight == u"purgatory" ? QStringLiteral(":/emu/scenario_purgatory.json") : fight);
        if (!file.open(QIODevice::ReadOnly)) {
            out << "cannot read scenario " << fight << "\n";
            return 2;
        }
        const QByteArray json = file.readAll();
        auto parsed = aoui::emu::CombatScript::fromJson(json);
        if (!parsed) {
            out << "scenario " << fight << ": " << parsed.error() << "\n";
            return 2;
        }
        settings.scenario = std::move(*parsed);
        settings.scenarioJson = QString::fromUtf8(json);
    }
    if (bool ticksOk = false;
        option(args, QStringLiteral("--ticks")).toInt(&ticksOk) > 0 && ticksOk)
        settings.ticks = option(args, QStringLiteral("--ticks")).toInt();
    // --stock off|lenient|strict: how strictly the run holds an ask about the
    // CLIENT's own interface against the map of it. Lenient by default; `off`
    // is what the emulator did before the map existed, and is kept so a run can
    // be compared against that behaviour rather than only argued about.
    if (const QString stock = option(args, QStringLiteral("--stock")); !stock.isEmpty()) {
        if (stock == QLatin1String("off"))
            settings.stockPolicy = aoui::emu::stock::Policy::Off;
        else if (stock == QLatin1String("lenient"))
            settings.stockPolicy = aoui::emu::stock::Policy::Lenient;
        else if (stock == QLatin1String("strict"))
            settings.stockPolicy = aoui::emu::stock::Policy::Strict;
        else {
            out << "--stock wants off, lenient or strict, got " << stock << "\n";
            return 2;
        }
    }
    if (const QString source = option(args, QStringLiteral("--stock-ui")); !source.isEmpty()) {
        using enum aoui::io::StockUiSource;
        if (source == QLatin1String("client"))
            settings.stockUi = Client;
        else if (source == QLatin1String("map"))
            settings.stockUi = Map;
        else if (source != QLatin1String("auto")) {
            out << "--stock-ui wants auto, client or map, got " << source << "\n";
            return 2;
        }
    }
    if (args.contains(QStringLiteral("--exercise")))
        settings.exercise = EmulateSettings::Exercise::Yes;
    settings.snapshot = option(args, QStringLiteral("--snapshot"));
    settings.modal = option(args, QStringLiteral("--modal"));
    settings.checkFrames =
        args.contains(QStringLiteral("--check-frames")) || !settings.modal.isEmpty();
    if (args.contains(QStringLiteral("--relogin"))) {
        bool ok = false;
        const int ticks = option(args, QStringLiteral("--relogin")).toInt(&ok);
        if (!ok || ticks < 0) {
            out << "--relogin requires a non-negative tick count\n";
            return 2;
        }
        settings.relogin = ticks;
    }
    settings.failureScreenshot = option(args, QStringLiteral("--failure-screenshot"));
    settings.configIn = option(args, QStringLiteral("--config-in"));
    settings.configOut = option(args, QStringLiteral("--config-out"));
    settings.previousAddon = option(args, QStringLiteral("--previous-addon"));
    settings.previousCharacter = option(args, QStringLiteral("--previous-character"));
    settings.character = option(args, QStringLiteral("--character"));
    if ((!settings.previousAddon.isEmpty() || !settings.previousCharacter.isEmpty()) &&
        !settings.relogin) {
        out << "Previous addon or character requires --relogin\n";
        return 2;
    }
    if (!settings.failureScreenshot.isEmpty() && settings.testFile.isEmpty()) {
        out << "--failure-screenshot requires --test\n";
        return 2;
    }
    if ((settings.checkFrames || settings.relogin || !settings.snapshot.isEmpty() ||
         !settings.configIn.isEmpty() || !settings.configOut.isEmpty() ||
         !settings.character.isEmpty()) &&
        (args.contains(QStringLiteral("--corpus")) || args.contains(QStringLiteral("--addon")) ||
         args.contains(QStringLiteral("--together")) ||
         args.contains(QStringLiteral("--replay")))) {
        out << "Frame checks, relogin and snapshots require a single live run\n";
        return 2;
    }
    settings.recordTo = option(args, QStringLiteral("--record"));
    // --screen WxH: the game window's size in real pixels. Applied as the
    // window being resized at the very start -- journalled like any resize, so
    // a replay needs no flag of its own to reach the same screen.
    if (const QString screen = option(args, QStringLiteral("--screen")); !screen.isEmpty()) {
        const QStringList sides = screen.split(QLatin1Char('x'));
        bool wide = false;
        bool tall = false;
        const float width = sides.value(0).toFloat(&wide);
        const float height = sides.value(1).toFloat(&tall);
        if (sides.size() != 2 || !wide || !tall ||
            !aoui::emu::ScreenGeometry::isWindowSize(width, height)) {
            out << "--screen wants a window size, e.g. 1280x1024\n";
            return 2;
        }
        settings.screen = QSizeF(static_cast<qreal>(width), static_cast<qreal>(height));
    }
    if (args.contains(QStringLiteral("--json")))
        settings.output = EmulateSettings::Output::Json;
    return std::nullopt;
}

// --replay <journal>: read now, with the other flags, and its header sets
// the run up the way the recorded one was -- the world, the window it began
// in, its CoreScripts folder (emu/journal_setup.h). A flag that would make
// the replay a DIFFERENT run is refused rather than half-honoured: a world
// that is not the journal's, a fight on top of the one the journal carries,
// a resize on top of the ones it recorded.
[[nodiscard]] std::optional<int> readReplayFlag(const QStringList& args, EmulateSettings& settings,
                                                QTextStream& out) {
    const bool json = settings.output == EmulateSettings::Output::Json;
    if (const QString from = option(args, QStringLiteral("--replay")); !from.isEmpty()) {
        QFile file(from);
        if (!file.open(QIODevice::ReadOnly)) {
            out << "cannot read journal " << from << "\n";
            return 2;
        }
        auto bytes = file.readAll();
        if (bytes.startsWith('{')) {
            const auto snapshot = QJsonDocument::fromJson(bytes).object();
            bytes = snapshot.value(QStringLiteral("journal")).toString().toUtf8();
            settings.character = snapshot.value(QStringLiteral("character")).toString();
            const auto seed = snapshot.value(QStringLiteral("initialSettings"));
            if (seed.isObject()) {
                settings.replaySettings = seed.toObject();
            } else if (!seed.isUndefined()) {
                out << "Invalid initial settings in snapshot\n";
                return 2;
            } else if (snapshot.contains(QStringLiteral("warmupTicks"))) {
                // Older snapshots stored only the number of warm-up ticks.
                settings.relogin = snapshot.value(QStringLiteral("warmupTicks")).toInt();
            }
        }
        auto journal = aoui::emu::InputJournal::fromText(bytes);
        if (!journal) {
            out << from << ": " << journal.error() << "\n";
            return 2;
        }
        if (settings.scenario.has_value() || settings.screen.has_value()) {
            out << "--scenario and --screen do not go with --replay: the journal carries the "
                   "fight it recorded and every resize\n";
            return 2;
        }
        const aoui::emu::ReplayGiven given{
            .fixture = args.contains(QStringLiteral("--fixture")) ? aoui::emu::Given::ByCaller
                                                                  : aoui::emu::Given::ByJournal,
            .common = args.contains(QStringLiteral("--common")) ? aoui::emu::Given::ByCaller
                                                                : aoui::emu::Given::ByJournal};
        aoui::emu::RunOptions setup{.commonScriptsDir = settings.commonScriptsDir,
                                    .world = std::move(settings.world),
                                    .fixtureJson = settings.fixtureJson};
        const auto applied = aoui::emu::applyJournalHeader(journal->header(), setup, given);
        if (!applied) {
            out << from << ": " << applied.error() << "\n";
            return 2;
        }
        // Said to the person, never into a report: --json prints the report
        // and nothing else.
        if (!json)
            for (const QString& remark : *applied)
                out << "note  " << remark << "\n";
        settings.commonScriptsDir = setup.commonScriptsDir;
        settings.world = std::move(setup.world);
        settings.fixtureJson = setup.fixtureJson;
        if (setup.luaMode.effective) {
            if ((settings.luaMode.requested &&
                 settings.luaMode.requested != setup.luaMode.effective) ||
                (args.contains(QStringLiteral("--spell-input-policy")) &&
                 settings.spellInputPolicy != setup.spellInputPolicy)) {
                out << "Lua encoding or spell input policy conflicts with the journal\n";
                return kBadInputExit;
            }
            settings.luaMode = setup.luaMode;
            settings.spellInputPolicy = setup.spellInputPolicy;
        }
        settings.stockUi = setup.stockUi;
        settings.expectedStockUi = setup.expectedStockUi;
        settings.startScreen =
            QSizeF(static_cast<qreal>(setup.screenWidth), static_cast<qreal>(setup.screenHeight));
        settings.replay = std::move(*journal);
    }
    return std::nullopt;
}

// --profile and what goes with it.
[[nodiscard]] std::optional<int> readProfileFlags(const QStringList& args,
                                                  EmulateSettings& settings, QTextStream& out) {
    const bool json = settings.output == EmulateSettings::Output::Json;
    // --profile [count|time]: measure the run. The mode is optional because the
    // deterministic one is the one a person wants by default -- the other is
    // for the question "how long", which only its own numbers can answer.
    if (const qsizetype at = args.indexOf(QStringLiteral("--profile")); at >= 0) {
        const QString mode = args.value(at + 1);
        if (mode == QLatin1String("time"))
            settings.profile = aoui::emu::ProfileMode::Time;
        else if (mode.isEmpty() || mode == QLatin1String("count") ||
                 mode.startsWith(QLatin1String("--")))
            settings.profile = aoui::emu::ProfileMode::Count;
        else {
            out << "unknown profile mode " << mode << " (expected count or time)\n";
            return 2;
        }
    }
    if (args.contains(QStringLiteral("--profile-functions")))
        settings.profileDetail = aoui::emu::CallDetail::Functions;
    settings.profileOut = option(args, QStringLiteral("--profile-out"));
    if (bool topOk = false;
        option(args, QStringLiteral("--profile-top")).toInt(&topOk) >= 0 && topOk)
        settings.profileTop = option(args, QStringLiteral("--profile-top")).toInt();
    if (bool tickOk = false;
        option(args, QStringLiteral("--profile-ticks")).toInt(&tickOk) > 0 && tickOk)
        settings.profileTicks = option(args, QStringLiteral("--profile-ticks")).toInt();
    if (settings.profile == aoui::emu::ProfileMode::Off &&
        (!settings.profileOut.isEmpty() || args.contains(QStringLiteral("--profile-top")) ||
         args.contains(QStringLiteral("--profile-ticks")) ||
         args.contains(QStringLiteral("--profile-functions")))) {
        out << "--profile-out/--profile-top/--profile-ticks/--profile-functions need --profile\n";
        return 2;
    }
    // Following calls is a count-mode instrument: it needs the tick hook to
    // charge the frames it opens, and a time run deliberately has no hook.
    if (settings.profileDetail == aoui::emu::CallDetail::Functions &&
        settings.profile != aoui::emu::ProfileMode::Count) {
        out << "--profile-functions belongs to --profile count: a time profile installs no hook "
               "(that is what keeps its nanoseconds honest)\n";
        return 2;
    }
    // A json run prints the report and nothing else, by contract -- so a
    // profile asked for there has to be given somewhere to go, or it would be
    // measured and silently dropped.
    if (settings.profile != aoui::emu::ProfileMode::Off && json && settings.profileOut.isEmpty()) {
        out << "--profile with --json needs --profile-out <file.json>: the run report on stdout "
               "must stay exactly what it is\n";
        return 2;
    }
    return std::nullopt;
}

// --debug and its breakpoints. A breakpoint is repeatable, so these are
// read by walking the arguments rather than by asking for one value: the
// question "stop here and here" is the normal one.
[[nodiscard]] std::optional<int> readDebugFlags(const QStringList& args, EmulateSettings& settings,
                                                QTextStream& out) {
    const bool json = settings.output == EmulateSettings::Output::Json;
    if (args.contains(QStringLiteral("--debug")))
        settings.debug = aoui::emu::DebugMode::On;
    if (args.contains(QStringLiteral("--debug-interactive"))) {
        settings.debug = aoui::emu::DebugMode::On;
        settings.interactive = DebugInteractive::Yes;
    }
    settings.debugOut = option(args, QStringLiteral("--debug-out"));
    if (bool limitOk = false;
        option(args, QStringLiteral("--debug-stops")).toInt(&limitOk) > 0 && limitOk)
        settings.stopLimit = option(args, QStringLiteral("--debug-stops")).toInt();
    if (args.contains(QStringLiteral("--debug-stops")) && settings.stopLimit <= 0) {
        out << "--debug-stops needs a positive count\n";
        return 2;
    }
    std::expected<std::vector<aoui::emu::Breakpoint>, int> breakpoints =
        readBreakpoints(args, out);
    if (!breakpoints.has_value())
        return breakpoints.error();
    settings.breakpoints = std::move(*breakpoints);
    // --together runs several addons, and each of these three names ONE run in
    // its report: a journal is one addon's input, a profile is one addon's cost,
    // a debug session is one addon's stops. Which of the four the report would
    // be about is a question the shapes have not been asked yet -- so it is
    // refused rather than silently answered about whichever came first.
    if (args.contains(QStringLiteral("--together")) &&
        (!settings.recordTo.isEmpty() || settings.replay.has_value() ||
         settings.profile != aoui::emu::ProfileMode::Off ||
         settings.debug == aoui::emu::DebugMode::On)) {
        out << "--together does not go with --record/--replay/--profile/--debug: each of those "
               "reports about one run, and this is several\n";
        return 2;
    }
    if (settings.debug == aoui::emu::DebugMode::Off &&
        (!settings.breakpoints.empty() || !settings.debugOut.isEmpty() ||
         args.contains(QStringLiteral("--debug-stops")))) {
        out << "--break*/--debug-out/--debug-stops need --debug\n";
        return 2;
    }
    // A stop is a pause of unbounded length, and a Time profile measures with a
    // wall clock: the two together would report the length of somebody's coffee
    // break as the cost of a handler.
    if (settings.debug == aoui::emu::DebugMode::On &&
        settings.profile == aoui::emu::ProfileMode::Time) {
        out << "--debug and --profile time do not go together: a stop is a human pause, and a "
               "time profile would charge it to the addon\n";
        return 2;
    }
    // Same contract as the profile: a json run prints the report and nothing
    // else, so a debug session asked for there has to be given somewhere to go.
    if (settings.debug == aoui::emu::DebugMode::On && json && settings.debugOut.isEmpty()) {
        out << "--debug with --json needs --debug-out <file.json>: the run report on stdout must "
               "stay exactly what it is\n";
        return 2;
    }
    return std::nullopt;
}

// The documents a run writes beside its report -- profiles, debug sessions --
// and the one way either is written: once, after every addon has run, one
// document for one command, whether that command watched one addon or the whole
// corpus (one addon's document is the object itself, not a list of one).
struct InstrumentDocs {
    QJsonArray profiles;
    QJsonArray sessions;

    void take(const RunOutcome& outcome) {
        if (outcome.profile.has_value())
            profiles.append(outcome.profile->toJson());
        if (outcome.debug.has_value())
            sessions.append(outcome.debug->toJson());
    }
};

// False when `path` could not be written, which is said on `out` in `what`'s name.
[[nodiscard]] bool writeDocuments(const QString& path, const QJsonArray& documents,
                                  QLatin1StringView what, QTextStream& out) {
    if (path.isEmpty())
        return true;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out << "cannot write " << what << " " << path << "\n";
        return false;
    }
    const QJsonDocument document = documents.size() == 1 ? QJsonDocument(documents.at(0).toObject())
                                                         : QJsonDocument(documents);
    file.write(document.toJson(QJsonDocument::Indented));
    return true;
}

// The profile first, then the debug session; false as soon as one cannot be written.
[[nodiscard]] bool writeInstrumentDocs(const InstrumentDocs& docs, const EmulateSettings& settings,
                                       QTextStream& out) {
    return writeDocuments(settings.profileOut, docs.profiles, QLatin1StringView("profile"), out) &&
           writeDocuments(settings.debugOut, docs.sessions, QLatin1StringView("debug session"),
                          out);
}

// --addon <path> --addon <path> ... --together: a named set of addons in one
// world. The usual way to reach a set: --corpus --together runs all
// thirty-two, which answers a different (and blunter) question.
[[nodiscard]] int runNamedSet(const QStringList& named, const QStringList& args,
                              const EmulateSettings& settings, QTextStream& out) {
    if (!args.contains(QStringLiteral("--together"))) {
        out << "--addon comes with --together: one addon at a time is what the positional "
               "argument is for\n";
        return 2;
    }
    // One scratch per member, kept until the run is over: an addon named as
    // an archive is extracted into it, and the extraction has to outlive the
    // set that is reading widgets out of it.
    std::vector<std::unique_ptr<QTemporaryDir>> scratches(static_cast<std::size_t>(named.size()));
    std::vector<fs::path> descriptors;
    for (qsizetype at = 0; at < named.size(); ++at) {
        const std::optional<fs::path> resolved =
            resolveAddonArg(named.at(at), scratches.at(static_cast<std::size_t>(at)), out);
        if (!resolved)
            return 2;
        descriptors.push_back(*resolved);
    }
    const QJsonObject together = emulateTogether(descriptors, settings, args, out);
    if (settings.output == EmulateSettings::Output::Json)
        out << QString::fromUtf8(QJsonDocument(together).toJson(QJsonDocument::Indented));
    return together.value(QStringLiteral("exitCode")).toInt(kBadInputExit);
}

// Every addon one level under `root`, in a stable order, so two runs diff cleanly.
[[nodiscard]] std::vector<fs::path> discoverCorpus(const fs::path& root) {
    std::error_code corpusEc;
    std::vector<fs::path> descriptors;
    for (const fs::directory_entry& entry : fs::directory_iterator(root, corpusEc))
        if (entry.is_directory(corpusEc))
            if (const std::optional<fs::path> desc = aoui::io::findAddonDesc(entry.path()))
                descriptors.push_back(*desc);
    std::ranges::sort(descriptors);
    return descriptors;
}

// Which addon of the set is the dear one. A shell loop cannot answer
// that -- it can print thirty-two profiles, but not order them.
void printCostRanking(QTextStream& out, std::vector<aoui::emu::PerfReport>& ranking,
                      aoui::emu::ProfileMode mode) {
    const bool counting = mode == aoui::emu::ProfileMode::Count;
    std::ranges::sort(ranking,
                      [counting](const aoui::emu::PerfReport& a, const aoui::emu::PerfReport& b) {
                          const std::int64_t left = counting ? a.ticksInSeams : a.nanosInSeams;
                          const std::int64_t right = counting ? b.ticksInSeams : b.nanosInSeams;
                          if (left != right)
                              return left > right;
                          return a.addon < b.addon; // a stable last resort
                      });
    out << "\n== the corpus by cost ==\n";
    for (const aoui::emu::PerfReport& profile : ranking)
        out << QStringLiteral("  %1  %2\n")
                   .arg(counting ? QString::number(profile.ticksInSeams)
                                 : QString::number(static_cast<double>(profile.nanosInSeams) / 1e6,
                                                   'f', 3),
                        12)
                   .arg(profile.addon);
}

// --write-baseline: the corpus' answer recorded, for a later run to be held to.
[[nodiscard]] int writeCorpusBaseline(const QString& writeBaseline, const QString& baselinePath,
                                      const QJsonArray& reports,
                                      const aoui::emu::MaskedRoots& roots, QTextStream& out) {
    // The unstable list is carried over rather than re-derived: it
    // records a judgement about WHY a field wanders, and no run can
    // rediscover that. It comes from the file being overwritten, or --
    // for a baseline recorded to a fresh path -- from --baseline.
    const auto baselineAt = [](const QString& path) {
        QFile old(path);
        return !path.isEmpty() && old.open(QIODevice::ReadOnly)
                   ? QJsonDocument::fromJson(old.readAll()).object()
                   : QJsonObject{};
    };
    const aoui::emu::UnstableFields carried =
        aoui::emu::carriedUnstable(baselineAt(writeBaseline), baselineAt(baselinePath));
    QFile file(writeBaseline);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out << "cannot write " << writeBaseline << "\n";
        return 2;
    }
    file.write(QJsonDocument(aoui::emu::makeBaseline(reports, roots, carried.fields, carried.why))
                   .toJson(QJsonDocument::Indented));
    out << "baseline written: " << writeBaseline << " (" << reports.size() << " addon(s))\n";
    const QStringList names = aoui::emu::unstableNames(carried.fields);
    out << "unstable carried: "
        << (names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", "))) << "\n";
    return 0;
}

// --baseline: the corpus held to its own last answer; 1 when a field moved.
[[nodiscard]] int holdToBaseline(const QString& baselinePath, const QJsonArray& reports,
                                 const aoui::emu::MaskedRoots& roots, QTextStream& out) {
    QFile file(baselinePath);
    if (!file.open(QIODevice::ReadOnly)) {
        out << "cannot read baseline " << baselinePath << "\n";
        return 2;
    }
    const QJsonObject baseline = QJsonDocument::fromJson(file.readAll()).object();
    if (baseline.value(QStringLiteral("reports")).toArray().isEmpty()) {
        out << baselinePath << ": no reports in it\n";
        return 2;
    }
    const std::vector<aoui::emu::BaselineDiff> diffs =
        aoui::emu::compareToBaseline(reports, roots, baseline);
    for (const aoui::emu::BaselineDiff& diff : diffs)
        out << "changed: " << diff.addon << " " << diff.field << ": " << diff.was << " -> "
            << diff.now << "\n";
    out << (diffs.empty() ? QStringLiteral("the corpus answers as recorded (%1 addon(s))\n")
                                .arg(reports.size())
                          : QStringLiteral("%1 field(s) moved against %2\n")
                                .arg(diffs.size())
                                .arg(baselinePath));
    return diffs.empty() ? 0 : 1;
}

// --corpus <dir>: every addon one level down, in one pass. A milestone that
// claims to have closed gaps has to compare two runs over the same set, and
// a shell loop cannot aggregate what it prints.
[[nodiscard]] int runCorpus(const QString& corpus, const QStringList& args,
                            const EmulateSettings& settings, QTextStream& out) {
    const bool json = settings.output == EmulateSettings::Output::Json;
    const fs::path root = aoui::io::toPath(corpus);
    std::error_code corpusEc;
    if (!fs::is_directory(root, corpusEc)) {
        out << corpus << " is not a directory\n";
        return 2;
    }
    const std::vector<fs::path> descriptors = discoverCorpus(root);
    if (descriptors.empty()) {
        out << "no addon found under " << corpus << "\n";
        return 2;
    }

    // --together: one world for all of them, instead of one run each. The
    // corpus is thirty-two addons that were never meant to be installed at
    // once, so this is not the ordinary way to run it -- what it answers is
    // whether they can stand each other's company at all.
    if (args.contains(QStringLiteral("--together"))) {
        const QJsonObject together = emulateTogether(descriptors, settings, args, out);
        if (json)
            out << QString::fromUtf8(QJsonDocument(together).toJson(QJsonDocument::Indented));
        return together.value(QStringLiteral("exitCode")).toInt(kBadInputExit);
    }

    QJsonArray reports;
    InstrumentDocs docs;
    std::vector<aoui::emu::PerfReport> ranking; // the corpus ordered by cost
    int worst = 0;
    for (const fs::path& descriptor : descriptors) {
        if (!json)
            out << "== " << aoui::io::toQString(descriptor) << "\n";
        const std::optional<RunOutcome> outcome = emulateOne(descriptor, settings, args, out);
        if (!outcome.has_value()) {
            out << "failed to load " << aoui::io::toQString(descriptor) << "\n";
            worst = 2;
            continue;
        }
        reports.append(outcome->report.toJson());
        docs.take(*outcome);
        if (outcome->profile.has_value())
            ranking.push_back(*outcome->profile);
        worst = std::max(worst, outcome->report.exitCode());
    }
    if (!json && ranking.size() > 1)
        printCostRanking(out, ranking, settings.profile);
    if (json)
        out << QString::fromUtf8(QJsonDocument(reports).toJson(QJsonDocument::Indented));
    if (!writeInstrumentDocs(docs, settings, out))
        return 2;

    // --write-baseline / --baseline: the corpus held to its own last answer.
    //
    // The exit code changes meaning here, on purpose. A corpus run normally
    // exits 1 because published addons DO raise -- seven load errors and six
    // distinct handler errors are today's honest total -- so a gate on the
    // ordinary code would fail every time and prove nothing. With a baseline
    // the question is not "did anything raise" but "did anything CHANGE",
    // and that is a question with a useful answer.
    const QString writeBaseline = option(args, QStringLiteral("--write-baseline"));
    const QString baselinePath = option(args, QStringLiteral("--baseline"));
    // Both machine roots a report's text can carry: the corpus, and the
    // common scripts whose full path a load error's message now spells.
    const aoui::emu::MaskedRoots roots{
        .corpus = corpus,
        .common = QString::fromStdString(aoui::io::pathToUtf8(settings.commonScriptsDir))};
    if (!writeBaseline.isEmpty())
        return writeCorpusBaseline(writeBaseline, baselinePath, reports, roots, out);
    if (!baselinePath.isEmpty())
        return holdToBaseline(baselinePath, reports, roots, out);
    return worst;
}

// One addon, named by the positional argument.
[[nodiscard]] int runSingle(const QString& pathArg, const QStringList& args,
                            const EmulateSettings& settings, QTextStream& out) {
    std::unique_ptr<QTemporaryDir> scratch; // owns an extracted archive, if any
    const std::optional<fs::path> resolved = resolveAddonArg(pathArg, scratch, out);
    if (!resolved.has_value())
        return 2;
    const fs::path& rootFile = *resolved;

    const std::optional<RunOutcome> outcome = emulateOne(rootFile, settings, args, out);
    if (!outcome.has_value()) {
        out << "failed to load " << pathArg << "\n";
        return 2;
    }
    if (settings.output == EmulateSettings::Output::Json)
        out << QString::fromUtf8(
            QJsonDocument(outcome->report.toJson()).toJson(QJsonDocument::Indented));
    InstrumentDocs docs;
    docs.take(*outcome);
    if (!writeInstrumentDocs(docs, settings, out))
        return 2;
    return outcome->report.exitCode();
}

} // namespace

int emulateAddonCli(const QStringList& args) {
    QTextStream out(stdout);
    // Before any file is opened: --fixture and --scenario may name the bundled
    // worlds by their resource path (":/emu/world_raid.json" -- the Corpus dock
    // does), and a static library's resources exist only once registered.
    aoui::emu::ensureEmuResources();
    if (!refuseUnknownFlags(args, kEmulateFlags, out))
        return 2;

    EmulateSettings settings;
    if (!readTestFlags(args, settings, out))
        return 2;
    if (const std::optional<int> bad = readRuntimeModes(args, settings, out))
        return *bad;
    if (const std::optional<int> bad = readWorldFlags(args, settings, out))
        return *bad;
    if (const std::optional<int> bad = readReplayFlag(args, settings, out))
        return *bad;
    if (const std::optional<int> bad = readProfileFlags(args, settings, out))
        return *bad;
    if (const std::optional<int> bad = readDebugFlags(args, settings, out))
        return *bad;

    if (const QStringList named = repeatedOption(args, QStringLiteral("--addon")); !named.isEmpty())
        return runNamedSet(named, args, settings, out);
    if (const QString corpus = option(args, QStringLiteral("--corpus")); !corpus.isEmpty())
        return runCorpus(corpus, args, settings, out);

    const QString pathArg = args.value(2);
    if (pathArg.isEmpty() || pathArg.startsWith(QLatin1String("--"))) {
        out << QLatin1StringView(kEmulateUsage.data(),
                                 static_cast<qsizetype>(kEmulateUsage.size()));
        return 2;
    }
    return runSingle(pathArg, args, settings, out);
}

} // namespace aoui::cli
