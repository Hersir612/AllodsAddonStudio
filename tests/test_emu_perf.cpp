// Profiling a run: where an addon's cost goes.
//
// Two properties carry the whole feature, and both are asserted here rather
// than described in a document nobody diffs: a count profile is a function of
// its inputs (so two runs of one addon agree, and two VERSIONS can be
// compared), and measuring changes nothing about the run being measured.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/load_report.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/reaction_bus.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "emu/reaction_map.h"
#include "model/value_types.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"
#include "support/script_files.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::PerfReport;
using emu::ProfileMode;
using emu::SiteKind;

namespace {

// The cost recorded for one named site, or a zeroed record when the run never
// entered it -- which is itself an assertable fact.
[[nodiscard]] emu::SiteCost costOf(const PerfReport& report, SiteKind kind,
                                   const QString& subject) {
    for (const emu::PerfSite& site : report.sites)
        if (site.kind == kind && site.subject == subject)
            return site.cost;
    return {};
}

[[nodiscard]] bool hasSite(const PerfReport& report, SiteKind kind, const QString& subject) {
    for (const emu::PerfSite& site : report.sites)
        if (site.kind == kind && site.subject == subject)
            return true;
    return false;
}

// A profiling run's options, with the tick interval the suite measures at.
// Finer than the default so a handler of a few hundred instructions is not
// rounded to nothing in a test that has to distinguish two of them.
[[nodiscard]] emu::RunOptions counting() {
    emu::RunOptions options;
    options.profile = ProfileMode::Count;
    options.profileTicks = 50;
    return options;
}

// The same, following every call as well -- what names the dear function and
// counts the API calls.
[[nodiscard]] emu::RunOptions following() {
    emu::RunOptions options = counting();
    options.profileDetail = emu::CallDetail::Functions;
    return options;
}

[[nodiscard]] emu::FunctionCost apiCostOf(const std::vector<emu::Profiler::NamedFunction>& list,
                                          const std::string& name) {
    for (const emu::Profiler::NamedFunction& function : list)
        if (function.name == name)
            return function.cost;
    return {};
}

// The Lua function defined on `line` of the test chunk, or a zeroed record.
[[nodiscard]] emu::FunctionCost functionAt(const std::vector<emu::Profiler::NamedFunction>& list,
                                           int line) {
    for (const emu::Profiler::NamedFunction& function : list)
        if (function.line == line)
            return function.cost;
    return {};
}

// The edge from the function defined on `fromLine` to `to` (a line for a Lua
// callee, a name for an API one), or a zeroed record.
[[nodiscard]] emu::Profiler::CallEdge edgeOf(const std::vector<emu::Profiler::CallEdge>& edges,
                                             int fromLine, int toLine, const std::string& toName) {
    for (const emu::Profiler::CallEdge& edge : edges)
        if (edge.fromLine == fromLine && (edge.toIsApi ? edge.to == toName : edge.toLine == toLine))
            return edge;
    return {};
}

// A parent that calls a leaf that calls the API: the shape every inclusive,
// edge and histogram case reads its numbers off.
constexpr auto kCallTreeScript = "local function leaf()\n"
                                 "  local t = 0\n"
                                 "  for i = 1, 3000 do t = t + i end\n"
                                 "  avatar.GetId()\n"
                                 "  return t\n"
                                 "end\n"
                                 "local function parent()\n"
                                 "  local a = leaf()\n"
                                 "  return a\n"
                                 "end\n"
                                 "common.RegisterEventHandler(function() parent() end, "
                                 "'EVENT_SECOND_TIMER')\n";
constexpr int kLeafLine = 1;
constexpr int kParentLine = 7;

using testsupport::declareScript;
using testsupport::writeScriptFile;

class TestEmuPerf : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aRunIsNotMeasuredUnlessAskedTo();
    void everySeamIsChargedToItsOwnSubject();
    void loadingAScriptIsChargedToThatScript();
    void theExpensiveHandlerRanksFirstAndTheCheapOneDoesNot();
    void aCountProfileIsAFunctionOfItsInputs();
    void workOutsideAnySeamIsCountedApart();
    void nestedSeamsSeparateSelfFromInclusive();
    void theWatchdogStillFiresWhileProfiling();
    void theReportsShapeFollowsItsMode();
    void theDearestFunctionIsNamedByWhereItWasDefined();
    void apiCallsAreCountedByTheirDocumentedName();
    void aRaisingHandlerDoesNotStrandItsCallFrames();
    void followingCallsKeepsTheProfileAFunctionOfItsInputs();
    void aFunctionThatCallsTheApiKeepsItsOwnCost();
    void tailCallsKeepTheShadowStackBalanced();
    void inclusiveCoversCalleesAndSelfDoesNot();
    void perCallStatsAreExactInCountMode();
    void recursionIsChargedOnceToTheOuterInstance();
    void edgesNameCallerAndCallee();
    void theJsonKeepsEveryOldKey();
    void edgesAreCappedWithTheFunctions();

private:
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const emu::RunOptions& options,
                                                      const QString& source) {
        return testsupport::startAddon(*m_addon, options, source, m_error, "setup");
    }

    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    std::unique_ptr<model::WidgetButton> m_button;
    QString m_error;
};

void TestEmuPerf::init() {
    m_button = std::make_unique<model::WidgetButton>();
    m_button->Name = "Button";
    m_button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "button_click"});

    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_button.get(), .href = {}});

    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "PerfAddon";
    m_addon->Form.target = m_form.get();
    m_error.clear();
}

void TestEmuPerf::aRunIsNotMeasuredUnlessAskedTo() {
    // Off is the default everywhere: nothing is allocated, nothing is charged,
    // and the seams cost one predicted branch each.
    const auto plain = start({}, QStringLiteral("LogInfo('hello')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(plain->profiler() == nullptr);

    const auto measured = start(counting(), QStringLiteral("LogInfo('hello')\n"));
    QVERIFY(measured->profiler() != nullptr);
    QCOMPARE(measured->profiler()->mode(), ProfileMode::Count);
    QCOMPARE(measured->profiler()->tickInstructions(), 50);
}

void TestEmuPerf::everySeamIsChargedToItsOwnSubject() {
    // One addon that answers through three different doors. Each has to appear
    // under its own kind and its own name: a profile that lumped an event in
    // with a reaction would send its reader to the wrong file.
    const auto runtime = start(counting(), QStringLiteral(
        "local function burn(n)\n"
        "  local total = 0\n"
        "  for i = 1, n do total = total + i * i end\n"
        "  return total\n"
        "end\n"
        "common.RegisterEventHandler(function() burn(3000) end, 'EVENT_SECOND_TIMER')\n"
        "common.RegisterReactionHandler(function() burn(3000) end, 'button_click')\n"
        "common.RegisterFrameHandler(function() burn(300) end)\n"
        "common.DelayedCall(100, function() burn(3000) end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->bus().fire("EVENT_SECOND_TIMER");
    for (const emu::DeclaredReaction& reaction : runtime->declaredReactions())
        if (reaction.name == "button_click")
            runtime->sendReaction(reaction, emu::ReactionParams{});
    for (int frame = 0; frame < 5; ++frame)
        runtime->step(33);

    const PerfReport report = emu::collectPerf(*runtime->profiler());
    QVERIFY(hasSite(report, SiteKind::Event, QStringLiteral("EVENT_SECOND_TIMER")));
    QVERIFY(hasSite(report, SiteKind::Reaction, QStringLiteral("button_click")));
    QVERIFY(hasSite(report, SiteKind::FrameHandler, QStringLiteral("frame handler")));
    QVERIFY(hasSite(report, SiteKind::DelayedCall, QStringLiteral("DelayedCall")));

    // Calls are exact, not sampled: five steps means five frames, and the
    // delayed call fires once however long the run goes on.
    QCOMPARE(costOf(report, SiteKind::FrameHandler, QStringLiteral("frame handler")).calls, 5);
    QCOMPARE(costOf(report, SiteKind::DelayedCall, QStringLiteral("DelayedCall")).calls, 1);
    // And every one of them did work, or the ticks would prove nothing.
    QCOMPARE_GT(costOf(report, SiteKind::Event, QStringLiteral("EVENT_SECOND_TIMER")).ticks, 0);
    QCOMPARE_GT(costOf(report, SiteKind::Reaction, QStringLiteral("button_click")).ticks, 0);
}

void TestEmuPerf::loadingAScriptIsChargedToThatScript() {
    // Top-level code IS an addon's initialization, and for a real addon it is
    // usually the single dearest thing it does -- so a profile that stopped at
    // the handlers would miss the finding an author most needs.
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = io::toPath(dir.path());
    writeScriptFile(root / "Scripts" / "Heavy.lua",
              "local total = 0\nfor i = 1, 20000 do total = total + i end\n");
    writeScriptFile(root / "Scripts" / "Light.lua", "local unused = 1\n");

    model::WidgetForm form;
    form.Name = "MainForm";
    model::UIAddon addon;
    addon.Name = "ScriptedAddon";
    addon.directory = root; // where the declared hrefs resolve from
    addon.Form.target = &form;
    declareScript(addon, root, "Scripts/Heavy.lua");
    declareScript(addon, root, "Scripts/Light.lua");

    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const emu::LoadReport load = (*runtime)->loadAddon(addon, counting());
    QCOMPARE(load.scriptsRun, 2);

    const PerfReport report = emu::collectPerf(*(*runtime)->profiler());
    const QString heavy = io::toQString(root / "Scripts" / "Heavy.lua");
    const QString light = io::toQString(root / "Scripts" / "Light.lua");
    QVERIFY(hasSite(report, SiteKind::ScriptLoad, heavy));
    QVERIFY(hasSite(report, SiteKind::ScriptLoad, light));
    QVERIFY(costOf(report, SiteKind::ScriptLoad, heavy).ticks >
            costOf(report, SiteKind::ScriptLoad, light).ticks);
}

void TestEmuPerf::theExpensiveHandlerRanksFirstAndTheCheapOneDoesNot() {
    // The whole point of the instrument: the dear handler has to come out on
    // top. The control is the same addon with the loops swapped -- if the
    // ranking did not follow the work, it would survive that swap unchanged.
    const auto source = [](int first, int second) {
        return QStringLiteral(
                   "local function burn(n)\n"
                   "  local total = 0\n"
                   "  for i = 1, n do total = total + i * i end\n"
                   "end\n"
                   "common.RegisterEventHandler(function() burn(%1) end, 'EVENT_FIRST')\n"
                   "common.RegisterEventHandler(function() burn(%2) end, 'EVENT_SECOND')\n")
            .arg(first)
            .arg(second);
    };
    const auto run = [this](const QString& text) {
        auto runtime = start(counting(), text);
        runtime->bus().fire("EVENT_FIRST");
        runtime->bus().fire("EVENT_SECOND");
        return emu::collectPerf(*runtime->profiler());
    };

    const PerfReport heavyFirst = run(source(20000, 100));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(costOf(heavyFirst, SiteKind::Event, QStringLiteral("EVENT_FIRST")).ticks >
            costOf(heavyFirst, SiteKind::Event, QStringLiteral("EVENT_SECOND")).ticks);

    const PerfReport heavySecond = run(source(100, 20000));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(costOf(heavySecond, SiteKind::Event, QStringLiteral("EVENT_SECOND")).ticks >
            costOf(heavySecond, SiteKind::Event, QStringLiteral("EVENT_FIRST")).ticks);
}

void TestEmuPerf::aCountProfileIsAFunctionOfItsInputs() {
    // Two runs of one addon in one process must agree down to the byte. This is
    // the property that lets a count profile be diffed between two versions of
    // the emulator at all; wall-clock timings could not carry it, which is why
    // they are a mode of their own and never gated.
    const QString source = QStringLiteral(
        "local function burn(n)\n"
        "  local total = 0\n"
        "  for i = 1, n do total = total + i * i end\n"
        "end\n"
        "common.RegisterEventHandler(function() burn(5000) end, 'EVENT_SECOND_TIMER')\n"
        "common.RegisterFrameHandler(function() burn(500) end)\n");
    const auto once = [this, &source] {
        auto runtime = start(counting(), source);
        runtime->bus().fire("EVENT_SECOND_TIMER");
        for (int frame = 0; frame < 10; ++frame)
            runtime->step(33);
        return QJsonDocument(emu::collectPerf(*runtime->profiler()).toJson()).toJson();
    };

    const QByteArray first = once();
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QByteArray second = once();
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!first.isEmpty());
    QCOMPARE(first, second);
}

void TestEmuPerf::workOutsideAnySeamIsCountedApart() {
    // The rig runs its source through the VM directly rather than as one of the
    // addon's declared scripts, so it belongs to no seam -- and a profile whose
    // parts did not add up to the whole would invite the reader to call the
    // difference measurement error.
    const auto runtime = start(counting(), QStringLiteral(
        "local total = 0\n"
        "for i = 1, 20000 do total = total + i end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE_GT(runtime->profiler()->ticksOutside(), 0);
    QCOMPARE(runtime->profiler()->ticksInSeams(), 0);
}

void TestEmuPerf::nestedSeamsSeparateSelfFromInclusive() {
    // A handler that fires an event of its own nests one seam inside another.
    // Self is what the outer one did; inclusive adds what it caused. Reporting
    // only one of the two would either hide the caller or count its work twice.
    const auto runtime = start(counting(), QStringLiteral(
        "local function burn(n)\n"
        "  local total = 0\n"
        "  for i = 1, n do total = total + i * i end\n"
        "end\n"
        "common.RegisterEventHandler(function() burn(20000) end, 'EVENT_INNER')\n"
        "common.RegisterEventHandler(function()\n"
        "  burn(200)\n"
        "  common.SendEvent('EVENT_INNER')\n"
        "end, 'EVENT_OUTER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // SendEvent queues, so the inner handler runs on the next step -- and the
    // outer seam is closed by then. Delivering the outer one from inside the
    // bus is what puts one inside the other.
    runtime->bus().fire("EVENT_OUTER");
    runtime->step(33);

    const PerfReport report = emu::collectPerf(*runtime->profiler());
    const emu::SiteCost outer = costOf(report, SiteKind::Event, QStringLiteral("EVENT_OUTER"));
    const emu::SiteCost inner = costOf(report, SiteKind::Event, QStringLiteral("EVENT_INNER"));
    QCOMPARE_GT(inner.ticks, outer.ticks); // the work is in the inner one
    QCOMPARE(outer.ticks, outer.ticksInclusive); // nothing nested INSIDE it
    QCOMPARE_GE(report.ticksInSeams, inner.ticks + outer.ticks);
}

void TestEmuPerf::theWatchdogStillFiresWhileProfiling() {
    // The budget is spent in INSTRUCTIONS, and the profiler moves the interval
    // at which the hook is asked. Subtracting a constant instead of the live
    // interval would drain the budget fifty times too fast -- an addon aborted
    // for the sole reason that someone measured it.
    const auto runtime = start(counting(), QStringLiteral("LogInfo('armed')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->vm().setWatchdog({.instructionBudget = 200000, .shouldAbort = {}});

    const QByteArray runaway = QByteArray("while true do end\n");
    const auto ran = runtime->vm().run(std::span<const char>(runaway), "runaway");
    QVERIFY(!ran.has_value());
    QVERIFY(ran.error().message.contains(QStringLiteral("instruction budget")));

    // And the ticks the runaway burned were charged, not lost: work an addon
    // did is work it did, whether or not the tick that stopped it was the last.
    QCOMPARE_GT(runtime->profiler()->ticksOutside(), 0);
}

void TestEmuPerf::theReportsShapeFollowsItsMode() {
    // A count report has no nanoseconds and a time report has no ticks. Filling
    // the other mode's fields with zeros would invite them to be compared.
    const auto counted = start(counting(), QStringLiteral(
        "common.RegisterFrameHandler(function() local x = 1 end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    counted->step(33);
    const QJsonObject countJson = emu::collectPerf(*counted->profiler()).toJson();
    QVERIFY(countJson.contains(QStringLiteral("ticksInSeams")));
    QVERIFY(countJson.contains(QStringLiteral("tickInstructions")));
    QVERIFY(!countJson.contains(QStringLiteral("nanosInSeams")));

    emu::RunOptions timed;
    timed.profile = ProfileMode::Time;
    const auto measured = start(timed, QStringLiteral(
        "common.RegisterFrameHandler(function()\n"
        "  local total = 0\n"
        "  for i = 1, 5000 do total = total + i end\n"
        "end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    for (int frame = 0; frame < 5; ++frame)
        measured->step(33);
    const PerfReport timeReport = emu::collectPerf(*measured->profiler());
    const QJsonObject timeJson = timeReport.toJson();
    QVERIFY(timeJson.contains(QStringLiteral("nanosInSeams")));
    QVERIFY(!timeJson.contains(QStringLiteral("ticksInSeams")));
    QVERIFY(costOf(timeReport, SiteKind::FrameHandler, QStringLiteral("frame handler")).nanos > 0);
    QCOMPARE(costOf(timeReport, SiteKind::FrameHandler, QStringLiteral("frame handler")).ticks, 0);
}

void TestEmuPerf::theDearestFunctionIsNamedByWhereItWasDefined() {
    // A closure has no name of its own, so a profile names it by the chunk and
    // line it was defined on -- which is also where its reader has to go.
    const auto runtime = start(following(), QStringLiteral(
        "local function cheap()\n"
        "  return 1\n"
        "end\n"
        "local function dear()\n"
        "  local total = 0\n"
        "  for i = 1, 20000 do total = total + i * i end\n"
        "  return total\n"
        "end\n"
        "common.RegisterEventHandler(function()\n"
        "  cheap()\n"
        "  dear()\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    const std::vector<emu::Profiler::NamedFunction> functions = runtime->profiler()->luaFunctions();
    QVERIFY(!functions.empty());
    // `dear` is defined on line 4 of the test chunk and is the only thing in it
    // that does work: it has to be first, and it has to be named by its line.
    QCOMPARE(functions.front().name, std::string("setup"));
    QCOMPARE(functions.front().line, 4);
    QCOMPARE_GT(functions.front().cost.ticks, 0);
    QCOMPARE(functions.front().cost.calls, 1);
}

void TestEmuPerf::apiCallsAreCountedByTheirDocumentedName() {
    // Exact, not sampled: "this handler asks the world eight hundred times a
    // frame" is a finding, and a rounded number would not be one.
    //
    // The count is taken by READING which address stands behind a name, never
    // by wrapping it -- api_coverage tells its three states apart by the
    // address of the installed function, so a wrapper here would report the
    // whole API as implemented by the profiler.
    constexpr int kCalls = 25;
    const auto runtime = start(following(), QStringLiteral(
                                                "common.RegisterEventHandler(function()\n"
                                                "  for i = 1, %1 do avatar.GetId() end\n"
                                                "end, 'EVENT_SECOND_TIMER')\n")
                                                .arg(kCalls));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    const std::vector<emu::Profiler::NamedFunction> api = runtime->profiler()->apiFunctions();
    QCOMPARE(apiCostOf(api, "avatar.GetId").calls, kCalls);
    // And a function nobody called is not a fact about this run.
    QCOMPARE(apiCostOf(api, "avatar.GetLevel").calls, 0);
}

void TestEmuPerf::aRaisingHandlerDoesNotStrandItsCallFrames() {
    // pcall unwinds a raising handler without a return hook for every frame it
    // left. If the shadow stack believed those frames were still running, every
    // later tick would be charged to a function that had already died.
    const auto runtime = start(following(), QStringLiteral(
        "local function deep(n)\n"
        "  if n == 0 then error('by design') end\n"
        "  return deep(n - 1)\n"
        "end\n"
        "common.RegisterEventHandler(function() deep(8) end, 'EVENT_RAISE')\n"
        "common.RegisterEventHandler(function()\n"
        "  local total = 0\n"
        "  for i = 1, 20000 do total = total + i end\n"
        "end, 'EVENT_AFTER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->bus().fire("EVENT_RAISE");
    runtime->bus().fire("EVENT_AFTER");

    const PerfReport report = emu::collectPerf(*runtime->profiler());
    // The raise was seen as an error of the run, not swallowed by the profiler.
    QVERIFY(!runtime->bus().errors().empty());
    // And the seam that ran after it is charged with its own work.
    QCOMPARE_GT(costOf(report, SiteKind::Event, QStringLiteral("EVENT_AFTER")).ticks, 0);
}

void TestEmuPerf::followingCallsKeepsTheProfileAFunctionOfItsInputs() {
    // The same demand as the seam profile, one level deeper: following calls
    // must not import anything that is not the addon's own behaviour. Names are
    // the risk here -- one C function reachable by two paths is named by
    // whichever the raw walk saw first, and that order follows the string hash
    // seed. The index resolves ties by the smallest name for exactly this.
    const QString source = QStringLiteral(
        "local function work(n)\n"
        "  local total = 0\n"
        "  for i = 1, n do total = total + i end\n"
        "  return total\n"
        "end\n"
        "common.RegisterEventHandler(function()\n"
        "  work(5000)\n"
        "  avatar.GetId()\n"
        "  common.GetAddonName()\n"
        "end, 'EVENT_SECOND_TIMER')\n");
    const auto once = [this, &source] {
        auto runtime = start(following(), source);
        runtime->bus().fire("EVENT_SECOND_TIMER");
        for (int frame = 0; frame < 5; ++frame)
            runtime->step(33);
        return QJsonDocument(emu::collectPerf(*runtime->profiler()).toJson()).toJson();
    };

    const QByteArray first = once();
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QByteArray second = once();
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(first.contains("avatar.GetId"));
    if (first != second) {
        // Where the two part company, with some room around it: the whole
        // document is too long for the failure message to show the difference.
        qsizetype at = 0;
        while (at < first.size() && at < second.size() && first.at(at) == second.at(at))
            ++at;
        constexpr qsizetype kContext = 300;
        const qsizetype from = std::max<qsizetype>(0, at - kContext);
        qWarning().noquote() << "first differs at" << at << "\n--- first:\n"
                             << first.mid(from, 2 * kContext) << "\n--- second:\n"
                             << second.mid(from, 2 * kContext);
    }
    QCOMPARE(first, second);
}


void TestEmuPerf::aFunctionThatCallsTheApiKeepsItsOwnCost() {
    // The shadow stack has to stay symmetric: one frame pushed per CALL hook,
    // one popped per RETURN. A C function that fired a return hook without ever
    // having been pushed would pop its CALLER's frame instead -- and the work
    // done after the first API call in a loop would be charged to somebody else.
    const auto runtime = start(following(), QStringLiteral(
        "local function work()\n"
        "  local total = 0\n"
        "  for i = 1, 2000 do\n"
        "    avatar.GetId()\n"
        "    total = total + i * i\n"
        "  end\n"
        "  return total\n"
        "end\n"
        "common.RegisterEventHandler(function() work() end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    const std::vector<emu::Profiler::NamedFunction> functions = runtime->profiler()->luaFunctions();
    QVERIFY(!functions.empty());
    // `work` is defined on line 1 of the test chunk and is the only thing in it
    // that does any work; the loop's cost is its own.
    const emu::Profiler::NamedFunction& dearest = functions.front();
    qInfo() << "dearest:" << QString::fromStdString(dearest.name) << dearest.line
            << "ticks" << dearest.cost.ticks << "calls" << dearest.cost.calls;
    QCOMPARE(dearest.line, 1);
    QCOMPARE(dearest.cost.calls, 1);
    // The seam saw the same work: what the function was charged cannot exceed
    // what the event was charged, and must be most of it.
    const PerfReport report = emu::collectPerf(*runtime->profiler());
    const std::int64_t seam =
        costOf(report, SiteKind::Event, QStringLiteral("EVENT_SECOND_TIMER")).ticks;
    qInfo() << "seam ticks" << seam;
    QCOMPARE_GT(dearest.cost.ticks * 2, seam); // the majority of the seam's cost
}


void TestEmuPerf::inclusiveCoversCalleesAndSelfDoesNot() {
    // Self is what the frame did while innermost; inclusive adds what it
    // called. The parent does almost nothing itself and everything through the
    // leaf, so its two numbers must part company -- and the leaf, which calls
    // nothing that returns, has them equal.
    const auto runtime = start(following(), QString::fromUtf8(kCallTreeScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    const std::vector<emu::Profiler::NamedFunction> functions = runtime->profiler()->luaFunctions();
    const emu::FunctionCost leaf = functionAt(functions, kLeafLine);
    const emu::FunctionCost parent = functionAt(functions, kParentLine);
    QCOMPARE(leaf.calls, 1);
    QCOMPARE(parent.calls, 1);
    QCOMPARE_GT(leaf.ticks, 0);
    QCOMPARE(leaf.ticksInclusive, leaf.ticks);
    QCOMPARE_LT(parent.ticks, leaf.ticks);
    QCOMPARE(parent.ticksInclusive, parent.ticks + leaf.ticksInclusive);
}

void TestEmuPerf::perCallStatsAreExactInCountMode() {
    // Three calls of three sizes: the histogram holds three returns, the spread
    // reads off it exactly, and a second run of the same input reads the same.
    constexpr auto script = "local function work(n)\n"
                            "  local t = 0\n"
                            "  for i = 1, n do t = t + i end\n"
                            "  return t\n"
                            "end\n"
                            "common.RegisterEventHandler(function() work(100) work(5000) "
                            "work(20000) end, 'EVENT_SECOND_TIMER')\n";
    const auto first = start(following(), QString::fromUtf8(script));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    first->bus().fire("EVENT_SECOND_TIMER");
    const emu::PerCallStats spread =
        emu::perCallStats(functionAt(first->profiler()->luaFunctions(), 1));
    qInfo() << "per call: calls" << spread.calls << "min" << spread.min << "median" << spread.median
            << "max" << spread.max;
    QCOMPARE(spread.calls, 3);
    QCOMPARE_LE(spread.min, spread.median);
    QCOMPARE_LE(spread.median, spread.max);
    QCOMPARE_LT(spread.min, spread.max);

    const auto second = start(following(), QString::fromUtf8(script));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    second->bus().fire("EVENT_SECOND_TIMER");
    const emu::PerCallStats again =
        emu::perCallStats(functionAt(second->profiler()->luaFunctions(), 1));
    QCOMPARE(again.min, spread.min);
    QCOMPARE(again.median, spread.median);
    QCOMPARE(again.max, spread.max);
    // Nothing that never returned has a spread.
    QCOMPARE(emu::perCallStats(emu::FunctionCost{}).calls, 0);
}

void TestEmuPerf::recursionIsChargedOnceToTheOuterInstance() {
    // A function that calls itself (not a tail call: the `+ 1` keeps the frame)
    // six frames deep. Charged naively, its inclusive cost would count the
    // innermost work six times over; charged to the outermost instance only,
    // inclusive equals self -- it called nothing but itself.
    const auto runtime =
        start(following(),
              QStringLiteral(
                  "local function rec(n)\n"
                  "  if n == 0 then\n"
                  "    local t = 0\n"
                  "    for i = 1, 3000 do t = t + i end\n"
                  "    return t\n"
                  "  end\n"
                  "  return rec(n - 1) + 1\n"
                  "end\n"
                  "common.RegisterEventHandler(function() rec(5) end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    const emu::FunctionCost rec = functionAt(runtime->profiler()->luaFunctions(), 1);
    QCOMPARE(rec.calls, 6);
    QCOMPARE_GT(rec.ticks, 0);
    QCOMPARE(rec.ticksInclusive, rec.ticks);
    // Every instance returned, and each return is one entry of the histogram.
    QCOMPARE(emu::perCallStats(rec).calls, 6);
}

void TestEmuPerf::edgesNameCallerAndCallee() {
    // Who called whom: parent -> leaf once, carrying the leaf's inclusive cost,
    // and leaf -> avatar.GetId once, carrying calls only -- no RET hook ever
    // comes for a C function, so there is nothing to charge to that edge.
    const auto runtime = start(following(), QString::fromUtf8(kCallTreeScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    const std::vector<emu::Profiler::CallEdge> edges = runtime->profiler()->callEdges();
    QVERIFY(!edges.empty());
    const emu::Profiler::CallEdge toLeaf = edgeOf(edges, kParentLine, kLeafLine, {});
    QCOMPARE(toLeaf.calls, 1);
    QVERIFY(!toLeaf.toIsApi);
    const emu::FunctionCost leaf = functionAt(runtime->profiler()->luaFunctions(), kLeafLine);
    QCOMPARE(toLeaf.ticksInclusive, leaf.ticksInclusive);
    const emu::Profiler::CallEdge toApi = edgeOf(edges, kLeafLine, 0, "avatar.GetId");
    QCOMPARE(toApi.calls, 1);
    QVERIFY(toApi.toIsApi);
    QCOMPARE(toApi.ticksInclusive, 0);
    // Most-called first, and the report carries the same edges.
    const PerfReport report = emu::collectPerf(*runtime->profiler(), 0);
    QCOMPARE(report.edges.size(), edges.size());
    for (std::size_t at = 1; at < report.edges.size(); ++at)
        QCOMPARE_GE(report.edges.at(at - 1).calls, report.edges.at(at).calls);
}

void TestEmuPerf::theJsonKeepsEveryOldKey() {
    // A reader of last release's profile finds every key it knew, and the new
    // ones beside them: a Lua function gains its inclusive cost and spread, an
    // API name gains nothing (it has none), and the edges are their own array.
    const auto runtime = start(following(), QString::fromUtf8(kCallTreeScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    const QJsonObject json = emu::collectPerf(*runtime->profiler()).toJson();
    const QJsonObject function =
        json.value(QStringLiteral("functions")).toArray().first().toObject();
    for (const char* const key :
         {"name", "calls", "ticks", "line", "ticksInclusive", "median", "max", "min"})
        QVERIFY2(function.contains(QLatin1String(key)), key);
    const QJsonObject api = json.value(QStringLiteral("apiCalls")).toArray().first().toObject();
    QCOMPARE(api.keys(), QStringList({QStringLiteral("calls"), QStringLiteral("name"),
                                      QStringLiteral("ticks")}));
    QVERIFY(json.contains(QStringLiteral("edges")));
    const QJsonObject edge = json.value(QStringLiteral("edges")).toArray().first().toObject();
    for (const char* const key :
         {"from", "fromLine", "to", "toLine", "api", "calls", "ticksInclusive"})
        QVERIFY2(edge.contains(QLatin1String(key)), key);
}

void TestEmuPerf::edgesAreCappedWithTheFunctions() {
    // The cap on the function lists caps the edges too: an edge into something
    // the report dropped would name what the reader cannot look up.
    const auto runtime = start(following(), QString::fromUtf8(kCallTreeScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    const PerfReport whole = emu::collectPerf(*runtime->profiler(), 0);
    const PerfReport one = emu::collectPerf(*runtime->profiler(), 1);
    QCOMPARE_GT(whole.edges.size(), one.edges.size());
    for (const emu::Profiler::CallEdge& edge : one.edges) {
        bool fromKept = false;
        for (const emu::Profiler::NamedFunction& function : one.functions)
            fromKept = fromKept || (function.name == edge.from && function.line == edge.fromLine);
        QVERIFY(fromKept);
    }
}

void TestEmuPerf::tailCallsKeepTheShadowStackBalanced() {
    // A proper tail call reuses its caller's stack slot, and LuaJIT reports the
    // collapsed returns as TAILRET rather than RET. If those two were not one
    // pop per push, the shadow stack would drift -- and every tick after the
    // drift would be charged to the wrong function, or to no function at all.
    //
    // The detector is an invariant, not an eyeball: when every instruction of a
    // seam runs inside some function, the self-ticks of the functions must add
    // up to exactly what the seam was charged. An underflow loses ticks from
    // the functions while the seam keeps them, so the sums part company.
    const auto runtime = start(following(), QStringLiteral(
        "local function tailrec(n)\n"
        "  if n == 0 then return 0 end\n"
        "  return tailrec(n - 1)\n"
        "end\n"
        "common.RegisterEventHandler(function()\n"
        "  tailrec(500)\n"
        "  local total = 0\n"
        "  for i = 1, 20000 do total = total + i * i end\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    const PerfReport report = emu::collectPerf(*runtime->profiler(), 0); // no cap: sums must add up
    std::int64_t inFunctions = 0;
    for (const emu::Profiler::NamedFunction& function : report.functions)
        inFunctions += function.cost.ticks;
    const std::int64_t seam =
        costOf(report, SiteKind::Event, QStringLiteral("EVENT_SECOND_TIMER")).ticks;
    qInfo() << "functions" << inFunctions << "seam" << seam;
    QCOMPARE_GT(seam, 0);
    QCOMPARE(inFunctions, seam);
}

} // namespace

QTEST_MAIN(TestEmuPerf)
#include "test_emu_perf.moc"
