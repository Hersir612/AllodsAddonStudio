// Stopping an addon where it is, and looking at what it is holding.
//
// Three properties carry the feature, and all three are asserted here rather
// than described in a document nobody diffs:
//
//   * a run nobody is watching is the run it always was -- an armed breakpoint
//     that never fires changes neither the report nor the hook;
//   * a stop shows the frame as it stands, with the locals the author wrote;
//   * what CANNOT work says so. Published addons ship stripped bytecode, which
//     has no line table at all, and a line breakpoint there must be refused out
//     loud rather than wait for ever.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QJsonDocument>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "emu/addon_runtime.h"
#include "emu/debug_report.h"
#include "emu/debugger.h"
#include "emu/host_common.h"   // LogLine: what a replay's transcript is read as
#include "emu/input_journal.h" // InputEntry: the verb a debugger's question is written under
#include "emu/lua_vm.h"
#include "emu/profiler.h" // SiteKind: what a seam breakpoint names
#include "emu/reaction_bus.h"
#include "io/lua_text.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::Breakpoint;
using emu::DebugCommand;
using emu::StopReason;

namespace {

// A front that answers from a script rather than from a person: the suite's
// stand-in for the terminal's REPL and for the editor's nested event loop.
// Everything the debugger hands it is kept, because what a stop LOOKED like is
// most of what these tests are about.
class ScriptedFront final : public emu::DebugFront {
public:
    ScriptedFront() = default;
    explicit ScriptedFront(std::vector<DebugCommand> answers) : answers_(std::move(answers)) {}

    DebugCommand awaitCommand(const emu::StopEvent& stop) override {
        seen_.push_back(stop);
        // Opening comes FIRST: it must be able to say "the run is untouched",
        // and a watch expression on the same stop would have touched it.
        openAt(stop);
        if (!watch_.empty() && stop.debugger != nullptr)
            watched_.push_back(stop.debugger->evaluate(0, watch_));
        // What a person does at the stop besides answering: arm a run-to
        // target, pick the frame to step out of.
        if (atStop_)
            atStop_(stop);
        const std::size_t at = answered_++;
        return at < answers_.size() ? answers_.at(at) : DebugCommand::Continue;
    }

    void watch(std::string expression) { watch_ = std::move(expression); }
    void atStop(std::function<void(const emu::StopEvent&)> action) { atStop_ = std::move(action); }

    // Opens the table a named local holds -- at the stop, because a handle
    // names a table only while the run is standing still.
    void open(std::string localName) { open_ = std::move(localName); }

    [[nodiscard]] const std::vector<emu::StopEvent>& stops() const noexcept { return seen_; }
    [[nodiscard]] const std::vector<emu::Variable>& watched() const noexcept { return watched_; }
    [[nodiscard]] const std::vector<emu::Variable>& opened() const noexcept { return opened_; }
    [[nodiscard]] const std::vector<emu::Variable>& nested() const noexcept { return nested_; }
    [[nodiscard]] int openedRef() const noexcept { return openedRef_; }
    // Whether the run counted as poked at the moment the table was opened.
    [[nodiscard]] bool touchedWhenOpened() const noexcept { return touchedWhenOpened_; }

private:
    void openAt(const emu::StopEvent& stop) {
        if (open_.empty() || stop.debugger == nullptr || stop.frames.empty())
            return;
        for (const emu::Variable& local : stop.frames.front().locals) {
            if (local.name != open_ || local.ref <= 0)
                continue;
            openedRef_ = local.ref;
            opened_ = stop.debugger->expand(local.ref);
            for (const emu::Variable& value : opened_)
                if (value.ref > 0)
                    nested_ = stop.debugger->expand(value.ref);
            touchedWhenOpened_ = stop.debugger->touchedTheRun();
            return;
        }
    }

    std::vector<DebugCommand> answers_;
    std::function<void(const emu::StopEvent&)> atStop_;
    std::vector<emu::StopEvent> seen_;
    std::vector<emu::Variable> watched_;
    std::vector<emu::Variable> opened_;
    std::vector<emu::Variable> nested_;
    std::string watch_;
    std::string open_;
    int openedRef_ = 0;
    bool touchedWhenOpened_ = false;
    std::size_t answered_ = 0;
};

// A watching run's options. The breakpoints travel with them because a
// breakpoint in a script's top-level code has to be armed before that script
// runs, and loadAddon is where scripts run.
[[nodiscard]] emu::RunOptions watching(ScriptedFront& front, std::vector<Breakpoint> armed = {}) {
    emu::RunOptions options;
    options.debugFront = &front;
    options.breakpoints = std::move(armed);
    return options;
}

[[nodiscard]] Breakpoint atLine(const char* chunk, int line) {
    return Breakpoint::onLine(chunk, line);
}

// The name of a local in a frame, or an empty string. Reading by NAME rather
// than by slot on purpose: a slot number is an accident of the compiler, and a
// test that pinned one would fail on an unrelated edit to the script.
[[nodiscard]] std::string localOf(const emu::StackFrame& frame, const std::string& name) {
    for (const emu::Variable& local : frame.locals)
        if (local.name == name)
            return local.value;
    return {};
}

class TestEmuDebug : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aRunIsNotWatchedUnlessAskedTo();
    void anArmedButUnhitBreakpointChangesNothing();
    void aBreakpointStopsOnItsLineAndOnlyThere();
    void theStoppedFrameNamesItsLocalsAndUpvalues();
    void stepIntoDescendsAndStepOverDoesNot();
    void stepOutReturnsToTheCaller();
    void aFalseConditionDoesNotStop();
    void aRaisingConditionDoesNotStopAndSaysSoOnce();
    void aLogpointNeverStopsAndWritesOneLine();
    void aDebuggerExpressionSeesConstantsWithoutCallingGlobalMetamethods();
    void breakOnErrorStopsWhereTheErrorWasRaised();
    void handlerErrorsCarryALineAndATraceback();
    void theWatchdogDoesNotDrainWhileStopped();
    void aSeamBreakpointStopsOnTheEventItNames();
    void anApiBreakpointNamesItsCallerFrame();
    void aStrippedChunkRefusesALineBreakpointOutLoud();
    void stoppingTheRunFromAStopUnwindsIt();
    void aWatchExpressionSeesTheFramesLocals();
    void anOpenedTableAnswersWithItsOwnEntries();
    void aTableHandleNamesNothingAfterTheRunResumed();
    void openingATableDoesNotTouchTheRun();
    void aConsoleLineTouchesTheRun();
    void anErrorTheAddonCaughtDoesNotStop();
    void aQuestionAskedAtAStopDoesNotStopAgain();
    void aBreakpointInsideACoroutineStopsAndShowsItsFrame();
    void runToStopsOnceAndForgetsItself();
    void runToIsCancelledByAnEarlierStop();
    void stepOutOfAnOuterFrameReturnsToItsCaller();
    void aResolvedBreakpointNamesWhatWasObtained();
    void aNumberCarriesItsValueAndAStringItsBytes();
    void expressionsAndResultsUseTheVmEncoding();
    void debuggerKeepsChunkNamesAndErrorMessagesInTheirOwnEncodings();
    void consoleAndDebuggerRefuseLossySource();
    void arrayEntriesAreToldFromNamedOnes();
    void anIncompleteChunkSaysSoWithoutRunning();
    void aTableEvaluatesToASortedInspectDump();
    void aCutTableLeavesTheStackWhereItFoundIt();
    void aSeamBreakpointAsksItsCondition();
    void anApiConditionReadsTheCallersLocals();
    void anErrorConditionReadsTheRaisingFramesLocals();
    void anApiLogpointReadsTheCallersLocals();
    void theFirstHitsAreLetThroughWhenAskedTo();
    void stoppingAtASeamKeepsItsHandlerFromRunning();
    void stoppingAtAnErrorKeepsLaterHandlersFromRunning();
    void aConditionOnALocalDoesNotBreakTheReplay();

private:
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const emu::RunOptions& options,
                                                      const QString& source) {
        return testsupport::startAddon(*m_addon, options, source, m_error, "test");
    }

    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    std::unique_ptr<model::WidgetButton> m_button;
    QString m_error;
};

void TestEmuDebug::init() {
    m_button = std::make_unique<model::WidgetButton>();
    m_button->Name = "Button";
    m_button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "button_click"});

    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_button.get(), .href = {}});

    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "DebugAddon";
    m_addon->Form.target = m_form.get();
    m_error.clear();
}

void TestEmuDebug::aRunIsNotWatchedUnlessAskedTo() {
    // Off is the default everywhere: no front, no debugger, and the VM's hook
    // is left exactly as it has always been.
    const auto plain = start({}, QStringLiteral("LogInfo('hello')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(plain->debugger() == nullptr);
    QVERIFY(plain->vm().debugger() == nullptr);

    ScriptedFront front;
    const auto watched = start(watching(front), QStringLiteral("LogInfo('hello')\n"));
    QVERIFY(watched->debugger() != nullptr);
    QCOMPARE(watched->vm().debugger(), watched->debugger());
    // A debugger with nothing armed asks for no line hook: the dearest hook
    // there is goes on only when somebody is actually watching for a line.
    QVERIFY(!watched->debugger()->wantsLineHook());
    QVERIFY(!watched->debugger()->wantsCallHook());
}

void TestEmuDebug::anArmedButUnhitBreakpointChangesNothing() {
    // An instrument that changes what it measures is not one. The control is a
    // breakpoint in a file this run never loads: it is armed, it is real, and
    // the run has to come out byte for byte as it does without it.
    const QString source = QStringLiteral(
        "local total = 0\n"
        "for i = 1, 50 do total = total + i end\n"
        "LogInfo('total ' .. total)\n");

    const auto plain = start({}, source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList saidPlain = testsupport::saidByTheAddon(*plain);

    ScriptedFront front;
    const auto armed = start(watching(front, {atLine("NeverLoaded.lua", 1)}), source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QCOMPARE(testsupport::saidByTheAddon(*armed), saidPlain);
    QVERIFY(front.stops().empty());
    QCOMPARE(armed->debugger()->breakpoints().front().hits, 0);
    QVERIFY(armed->debugger()->stops().empty());
}

void TestEmuDebug::aBreakpointStopsOnItsLineAndOnlyThere() {
    ScriptedFront front;
    const auto runtime = start(watching(front, {atLine("test", 3)}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 4 do\n"
        "  seen = seen + i\n"
        "end\n"
        "LogInfo('seen ' .. seen)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // Four times round the loop, four stops -- and every one of them on the
    // line that was armed, not on its neighbours.
    QCOMPARE(front.stops().size(), std::size_t(4));
    for (const emu::StopEvent& stop : front.stops()) {
        QCOMPARE(stop.reason, StopReason::Breakpoint);
        QVERIFY(!stop.frames.empty());
        QCOMPARE(stop.frames.front().line, 3);
        QCOMPARE(stop.frames.front().chunk, std::string("test"));
    }
    QCOMPARE(runtime->debugger()->breakpoints().front().hits, 4);
    // And the run went on to finish: a stop is a pause, not an abort.
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("seen 10")));
}

void TestEmuDebug::theStoppedFrameNamesItsLocalsAndUpvalues() {
    ScriptedFront front;
    const auto runtime = start(watching(front, {atLine("test", 5)}), QStringLiteral(
        "local captured = 'outer'\n"
        "local function inner(argument)\n"
        "  local doubled = argument * 2\n"
        "  local label = captured .. '!'\n"
        "  LogInfo(label .. doubled)\n"
        "end\n"
        "inner(21)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(1));

    const emu::StackFrame& frame = front.stops().front().frames.front();
    QCOMPARE(localOf(frame, "argument"), std::string("21"));
    QCOMPARE(localOf(frame, "doubled"), std::string("42"));
    QCOMPARE(localOf(frame, "label"), std::string("\"outer!\""));
    // The upvalue is the point of the second half: a closure's captured value
    // is not a local, and a view that showed only locals would leave the reader
    // asking where `captured` went.
    bool sawUpvalue = false;
    for (const emu::Variable& up : frame.upvalues)
        if (up.name == "captured")
            sawUpvalue = up.value == "\"outer\"";
    QVERIFY(sawUpvalue);
    // The caller is there too, innermost first.
    QCOMPARE_GE(front.stops().front().frames.size(), 2);
    static_cast<void>(runtime);
}

void TestEmuDebug::stepIntoDescendsAndStepOverDoesNot() {
    // The same script twice, answered differently. That IS the test: if the two
    // commands did the same thing, one of the two runs would be wrong.
    const QString source = QStringLiteral(
        "local function helper(n)\n"
        "  local squared = n * n\n"
        "  return squared\n"
        "end\n"
        "local a = helper(3)\n"
        "local b = a + 1\n"
        "LogInfo('b ' .. b)\n");

    ScriptedFront into({DebugCommand::StepInto, DebugCommand::Continue});
    static_cast<void>(start(watching(into, {atLine("test", 5)}), source));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(into.stops().size(), std::size_t(2));
    // Stepping IN from the call lands inside the callee.
    QCOMPARE(into.stops().at(1).reason, StopReason::Step);
    QCOMPARE(into.stops().at(1).frames.front().line, 2);

    ScriptedFront over({DebugCommand::StepOver, DebugCommand::Continue});
    static_cast<void>(start(watching(over, {atLine("test", 5)}), source));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(over.stops().size(), std::size_t(2));
    // Stepping OVER the same call lands on the next line of the caller, having
    // run the callee whole.
    QCOMPARE(over.stops().at(1).frames.front().line, 6);
}

void TestEmuDebug::stepOutReturnsToTheCaller() {
    ScriptedFront front({DebugCommand::StepOut, DebugCommand::Continue});
    static_cast<void>(start(watching(front, {atLine("test", 2)}), QStringLiteral(
        "local function helper(n)\n"
        "  local squared = n * n\n"
        "  local cubed = squared * n\n"
        "  return cubed\n"
        "end\n"
        "local a = helper(3)\n"
        "LogInfo('a ' .. a)\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(2));
    // Out of the callee is back in the caller, at the line that called it or
    // the one after -- never deeper.
    QCOMPARE(front.stops().at(1).reason, StopReason::Step);
    QCOMPARE_LT(front.stops().at(1).frames.size(), front.stops().at(0).frames.size());
}

void TestEmuDebug::aFalseConditionDoesNotStop() {
    ScriptedFront front;
    Breakpoint conditional = atLine("test", 3);
    conditional.condition = "i == 3";
    const auto runtime = start(watching(front, {conditional}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 5 do\n"
        "  seen = seen + i\n"
        "end\n"
        "LogInfo('seen ' .. seen)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // Five times round, one stop: the condition is what decides, and the loop
    // variable it names is read out of the frame that was stopped in.
    QCOMPARE(front.stops().size(), std::size_t(1));
    // The hit COUNT still counts every pass -- a condition filters stops, not
    // hits, and a reader wants to know how often the line ran.
    QCOMPARE(runtime->debugger()->breakpoints().front().hits, 5);
    // An expression ran inside the run, and the report says so.
    QVERIFY(runtime->debugger()->touchedTheRun());
}

void TestEmuDebug::aRaisingConditionDoesNotStopAndSaysSoOnce() {
    // A condition is untrusted input: it comes off a command line or out of a
    // text field, and it must answer with a value rather than take the run down
    // with it. The negative control is that a broken condition behaves like a
    // false one -- and complains exactly once, not once per pass.
    ScriptedFront front;
    Breakpoint broken = atLine("test", 3);
    broken.condition = "no_such_global.field";
    const auto runtime = start(watching(front, {broken}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 5 do\n"
        "  seen = seen + i\n"
        "end\n"
        "LogInfo('seen ' .. seen)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QVERIFY(front.stops().empty());
    QCOMPARE(runtime->debugger()->log().size(), std::size_t(1));
    // And the run itself finished untouched.
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("seen 15")));
}

void TestEmuDebug::aLogpointNeverStopsAndWritesOneLine() {
    ScriptedFront front;
    Breakpoint noisy = atLine("test", 3);
    noisy.logMessage = "round {i} of the loop";
    const auto runtime = start(watching(front, {noisy}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 3 do\n"
        "  seen = seen + i\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QVERIFY(front.stops().empty());
    QCOMPARE(runtime->debugger()->log().size(), std::size_t(3));
    // The braces are the point: a logpoint that could not read the frame would
    // be a comment, not an instrument.
    QCOMPARE(runtime->debugger()->log().front(), std::string("round 1 of the loop"));
    QCOMPARE(runtime->debugger()->log().back(), std::string("round 3 of the loop"));
}

void TestEmuDebug::aDebuggerExpressionSeesConstantsWithoutCallingGlobalMetamethods() {
    ScriptedFront front;
    Breakpoint point = atLine("test", 4);
    point.condition = "DEBUG_CONST == 37";
    front.watch("DEBUG_CONST + (UNDECLARED_WATCH_NAME or 0)");
    const auto runtime = start(
        watching(front, {point}),
        QStringLiteral("GlobalConst('DEBUG_CONST', 37)\n"
                       "local mt = getmetatable(_G); local saved = mt.__index; local reads = 0\n"
                       "mt.__index = function(...) reads = reads + 1; return saved(...) end\n"
                       "mt.__index = saved\n"
                       "assert(reads == 0 and DEBUG_CONST == 37)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t{1});
    QCOMPARE(front.watched().size(), std::size_t{1});
    QCOMPARE(front.watched().front().value, std::string("37"));
    QVERIFY(runtime->debugger()->log().empty());
}

void TestEmuDebug::breakOnErrorStopsWhereTheErrorWasRaised() {
    ScriptedFront front;
    const auto runtime = start(watching(front, {Breakpoint::onError()}), QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local victim = nil\n"
        "  LogInfo(victim.field)\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    QCOMPARE(front.stops().size(), std::size_t(1));
    const emu::StopEvent& stop = front.stops().front();
    QCOMPARE(stop.reason, StopReason::Error);
    // The frame is the RAISING line, not the seam: by the time pcall returns,
    // the stack that knew this is gone, which is why the stop happens inside
    // the message handler.
    QVERIFY(!stop.frames.empty());
    QCOMPARE(stop.frames.front().line, 3);
    QCOMPARE(localOf(stop.frames.front(), "victim"), std::string("nil"));
}

void TestEmuDebug::anErrorTheAddonCaughtDoesNotStop() {
    // A limit the guide names, as it is observed rather than as it was
    // assumed: an error raised under the addon's own pcall never reaches the
    // seam, so break-on-error has nothing to stop on.
    ScriptedFront front;
    const auto runtime = start(watching(front, {Breakpoint::onError()}), QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local victim = nil\n"
        "  local fine = pcall(function() return victim.field end)\n"
        "  LogInfo('caught ' .. tostring(not fine))\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    QVERIFY(front.stops().empty());
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("caught true")));
}

void TestEmuDebug::aBreakpointInsideACoroutineStopsAndShowsItsFrame() {
    // What the guide promises about coroutines, and no more: a breakpoint in a
    // coroutine's body stops, and the stopped frame names the coroutine's own
    // locals. (A watch asked there is another matter -- it is evaluated on the
    // main thread and does not see them; the guide says so, and this case
    // deliberately does not pin a gap as if it were behaviour.)
    ScriptedFront front;
    const auto runtime = start(watching(front, {atLine("test", 4)}), QStringLiteral(
        "local outer = 'main'\n"
        "local co = coroutine.create(function()\n"
        "  local inner = 'co'\n"
        "  LogInfo(inner)\n"
        "end)\n"
        "coroutine.resume(co)\n"
        "LogInfo(outer)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(1));
    const emu::StopEvent& stop = front.stops().front();
    QVERIFY(!stop.frames.empty());
    QCOMPARE(stop.frames.front().line, 4);
    QCOMPARE(localOf(stop.frames.front(), "inner"), std::string("\"co\""));
    QCOMPARE(testsupport::saidByTheAddon(*runtime), (QStringList{"co", "main"}));
}

void TestEmuDebug::aQuestionAskedAtAStopDoesNotStopAgain() {
    // A watch may call the addon's own functions, and one of them may hold a
    // breakpoint. Stopping there would open a second stop inside the first --
    // whose front asks its watches again. A stop on a line is spared this by
    // Lua, which runs no hook inside a hook; a stop at a seam is made between
    // hooks, and there the debugger has to keep to it by itself. While the run
    // is standing, what the debugger runs stops nowhere and counts as no hit.
    ScriptedFront front;
    front.watch("peek()");
    const auto runtime = start(
        watching(front, {atLine("test", 2),
                         Breakpoint::onSeam(emu::SiteKind::Event, "EVENT_SECOND_TIMER")}),
        QStringLiteral("Global('peek', function()\n"
                       "  return 7\n"
                       "end)\n"
                       "common.RegisterEventHandler(function() end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    QCOMPARE(front.stops().size(), std::size_t(1));
    QCOMPARE(front.stops().front().reason, StopReason::Seam);
    QCOMPARE(front.watched().size(), std::size_t(1));
    QCOMPARE(front.watched().front().value, std::string("7"));
    QCOMPARE(runtime->debugger()->breakpoints().at(0).hits, std::int64_t(0));
}

void TestEmuDebug::handlerErrorsCarryALineAndATraceback() {
    // Not a debugger test at all: the seams grew a message handler so that
    // "break on error" could exist, and giving every handler error a place and
    // a stack is what that bought for runs nobody is watching. Asserted
    // WITHOUT a debugger, because that is the run this has to be true of.
    const auto runtime = start({}, QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local victim = nil\n"
        "  LogInfo(victim.field)\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    // By value, because handlerErrors() answers with a vector rather than a
    // reference to one -- a reference bound to .front() here would dangle the
    // moment the temporary died, which is what -Wdangling-reference caught.
    const std::vector<emu::ScriptError> raised = runtime->handlerErrors();
    QCOMPARE(raised.size(), std::size_t(1));
    const emu::ScriptError& failed = raised.front();
    QCOMPARE(failed.chunk, std::string("test"));
    QCOMPARE(failed.line, 3);
    QVERIFY(!failed.traceback.isEmpty());
}

void TestEmuDebug::theWatchdogDoesNotDrainWhileStopped() {
    // The budget is spent in INSTRUCTIONS, and a stop spends none: LuaJIT does
    // not re-enter its hook, so no count tick fires while somebody is looking.
    //
    // The arithmetic is what makes this sharp rather than decorative. The
    // budget is 500000 and drains 10000 at a time (kHookInterval), so it can
    // afford fifty ticks; the loop below is some two thousand instructions and
    // spends none of them. If a stop drained one tick, two hundred stops would
    // want two million -- four times the budget -- and the run would abort.
    // It does not.
    const QString source = QStringLiteral(
        "local total = 0\n"
        "for i = 1, 200 do\n"
        "  total = total + i\n"
        "end\n"
        "LogInfo('total ' .. total)\n");
    const QByteArray utf8 = source.toUtf8();
    constexpr std::uint64_t kBudget = 500000;

    const auto plain = start({}, QStringLiteral("\n"));
    plain->vm().setWatchdog({.instructionBudget = kBudget, .shouldAbort = {}});
    QVERIFY(plain->vm().run(std::span<const char>(utf8), "again").has_value());

    ScriptedFront front;
    const auto watched = start(watching(front, {atLine("again", 3)}), QStringLiteral("\n"));
    watched->vm().setWatchdog({.instructionBudget = kBudget, .shouldAbort = {}});
    QVERIFY(watched->vm().run(std::span<const char>(utf8), "again").has_value());
    QCOMPARE(front.stops().size(), std::size_t(200));
}

void TestEmuDebug::aSeamBreakpointStopsOnTheEventItNames() {
    ScriptedFront front;
    const auto runtime = start(
        watching(front, {Breakpoint::onSeam(emu::SiteKind::Event, "EVENT_SECOND_TIMER")}),
        QStringLiteral("common.RegisterEventHandler(function() LogInfo('tick') end,"
                       " 'EVENT_SECOND_TIMER')\n"
                       "common.RegisterEventHandler(function() LogInfo('other') end,"
                       " 'EVENT_OTHER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->bus().fire("EVENT_OTHER");
    QVERIFY(front.stops().empty()); // a seam it does not name is not its business
    runtime->bus().fire("EVENT_SECOND_TIMER");
    QCOMPARE(front.stops().size(), std::size_t(1));
    QCOMPARE(front.stops().front().reason, StopReason::Seam);
    QCOMPARE(front.stops().front().detail, std::string("EVENT_SECOND_TIMER"));
}

void TestEmuDebug::anApiBreakpointNamesItsCallerFrame() {
    ScriptedFront front;
    const auto runtime =
        start(watching(front, {Breakpoint::onApi("avatar.GetId")}),
              // NOT `return avatar.GetId()`. That is a TAIL call, and a tail
              // call reuses its caller's stack slot -- so `ask` would not be on
              // the stack at all when the hook fires, and the debugger would be
              // telling the truth about a frame that no longer exists. Measured
              // here, not assumed: the first version of this test was written
              // with the tail call and the stack came back as "[C] then main".
              QStringLiteral("local function ask()\n"
                             "  local id = avatar.GetId()\n"
                             "  return id\n"
                             "end\n"
                             "ask()\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QCOMPARE(front.stops().size(), std::size_t(1));
    const emu::StopEvent& stop = front.stops().front();
    QCOMPARE(stop.reason, StopReason::ApiCall);
    QCOMPARE(stop.detail, std::string("avatar.GetId"));
    // The useful half is WHO called it. The innermost frame at a call hook is
    // the callee itself -- a C function, which has no line of its own -- so the
    // answer a person came for is the Lua frame behind it.
    bool namedTheCaller = false;
    QString seen;
    for (const emu::StackFrame& frame : stop.frames) {
        seen += QStringLiteral("%1:%2(%3) ")
                    .arg(QString::fromStdString(frame.chunk))
                    .arg(frame.line)
                    .arg(QString::fromStdString(frame.what));
        if (frame.chunk == "test" && frame.line == 2)
            namedTheCaller = true;
    }
    QVERIFY2(namedTheCaller, qPrintable(QStringLiteral("frames were: %1").arg(seen)));
    static_cast<void>(runtime);
}

void TestEmuDebug::aStrippedChunkRefusesALineBreakpointOutLoud() {
    // The header of every published addon, measured rather than assumed: the
    // flags byte of Universe's and UniverseMeter's dumps is 0x0a, which is
    // BCDUMP_F_STRIP | BCDUMP_F_FR2. A stripped prototype has no line table, so
    // lj_debug_line answers 0 for every instruction and a line breakpoint there
    // can never match.
    const QByteArray stripped = QByteArray::fromHex("1b4c4aa10a");
    QVERIFY(emu::bytecodeIsStripped(
        std::span<const char>(stripped.constData(), static_cast<std::size_t>(stripped.size()))));
    const QByteArray whole = QByteArray::fromHex("1b4c4aa108");
    QVERIFY(!emu::bytecodeIsStripped(
        std::span<const char>(whole.constData(), static_cast<std::size_t>(whole.size()))));

    ScriptedFront front;
    const auto runtime = start(watching(front, {atLine("Shipped.luac", 12)}), QStringLiteral("\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Armed before the chunk was known, refused the moment it is.
    QVERIFY(runtime->debugger()->breakpoints().front().refusal.empty());
    runtime->debugger()->noteChunk("/addons/Foo/Scripts/Shipped.luac", emu::LineInfo::Absent);
    QVERIFY(!runtime->debugger()->breakpoints().front().refusal.empty());
    // And it stops asking the VM for the line hook it can never use.
    QVERIFY(!runtime->debugger()->wantsLineHook());
    // The refusal reaches the report, which is where a person will read it.
    const emu::DebugReport report = emu::collectDebug(*runtime->debugger());
    QVERIFY(!report.breakpoints.front().refusal.isEmpty());
}

void TestEmuDebug::stoppingTheRunFromAStopUnwindsIt() {
    // "Stop the run" from a stop must tear the run down through Lua's own
    // unwinding, not by destroying anything under the frames that are still
    // standing. The chunk raises out to its caller; the addon's later lines
    // never run.
    ScriptedFront front({DebugCommand::StopRun});
    const auto runtime = start(watching(front, {atLine("test", 2)}), QStringLiteral(
        "LogInfo('before')\n"
        "LogInfo('at the breakpoint')\n"
        "LogInfo('after')\n"));
    QVERIFY(!m_error.isEmpty());
    QVERIFY(m_error.contains(QStringLiteral("debugger")));
    const QStringList said = testsupport::saidByTheAddon(*runtime);
    QVERIFY(said.contains(QStringLiteral("before")));
    QVERIFY(!said.contains(QStringLiteral("after")));
}

void TestEmuDebug::runToStopsOnceAndForgetsItself() {
    // Armed at the first stop, the target fires on the FIRST pass over its line
    // and never again: three iterations of the loop, one run-to stop.
    ScriptedFront front;
    front.atStop([](const emu::StopEvent& stop) {
        if (stop.index == 1)
            QVERIFY(!stop.debugger->runTo("test", 3).has_value());
    });
    const auto runtime =
        start(watching(front, {atLine("test", 1)}), QStringLiteral("local total = 0\n"
                                                                   "for i = 1, 3 do\n"
                                                                   "  total = total + i\n"
                                                                   "end\n"
                                                                   "LogInfo('done ' .. total)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(2));
    QCOMPARE(front.stops().at(1).reason, StopReason::RunTo);
    QCOMPARE(front.stops().at(1).frames.front().line, 3);
    QVERIFY(!runtime->debugger()->hasRunTarget());
    // Forgotten means the line hook goes with it once nothing else wants one:
    // with the line breakpoint gone too, the tax is off.
    runtime->debugger()->removeAll();
    QVERIFY(!runtime->debugger()->wantsLineHook());
    QCOMPARE(testsupport::saidByTheAddon(*runtime).last(), QStringLiteral("done 6"));
}

void TestEmuDebug::runToIsCancelledByAnEarlierStop() {
    // A breakpoint on the way there wins, and the target does not survive it:
    // the person is looking at line 2 now, and a stop at line 4 later would be
    // a surprise from a request they have moved on from.
    ScriptedFront front;
    front.atStop([](const emu::StopEvent& stop) {
        if (stop.index == 1)
            QVERIFY(!stop.debugger->runTo("test", 4).has_value());
    });
    static_cast<void>(start(watching(front, {atLine("test", 1), atLine("test", 2)}),
                            QStringLiteral("local a = 1\n"
                                           "local b = 2\n"
                                           "local c = 3\n"
                                           "LogInfo('x')\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(2));
    for (const emu::StopEvent& stop : front.stops())
        QCOMPARE(stop.reason, StopReason::Breakpoint);
}

void TestEmuDebug::stepOutOfAnOuterFrameReturnsToItsCaller() {
    // Stopped two calls deep, the person picks the MIDDLE frame to step out of:
    // the run comes back in main, past both calls, not merely in `outer`.
    ScriptedFront front({DebugCommand::StepOut, DebugCommand::Continue});
    front.atStop([](const emu::StopEvent& stop) {
        if (stop.index == 1)
            stop.debugger->setStepOutFrame(1);
    });
    static_cast<void>(
        start(watching(front, {atLine("test", 2)}), QStringLiteral("local function inner(n)\n"
                                                                   "  local x = n + 1\n"
                                                                   "  return x\n"
                                                                   "end\n"
                                                                   "local function outer(n)\n"
                                                                   "  local y = inner(n) * 2\n"
                                                                   "  return y\n"
                                                                   "end\n"
                                                                   "local r = outer(1)\n"
                                                                   "LogInfo('r ' .. r)\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(2));
    QCOMPARE(front.stops().at(1).reason, StopReason::Step);
    // Two frames shallower than where it stopped: inner and outer are both gone.
    QCOMPARE(front.stops().at(1).frames.size() + 2, front.stops().at(0).frames.size());
    QCOMPARE_GE(front.stops().at(1).frames.front().line, 9);
}

void TestEmuDebug::aResolvedBreakpointNamesWhatWasObtained() {
    // Requested by suffix, obtained as the chunk that matched -- announced by
    // the loader, or failing that seen at the hit; an API name, obtained as the
    // C functions it stands for. What was asked and what was got, side by side,
    // is how a breakpoint bound to the wrong file shows.
    ScriptedFront front;
    const auto runtime =
        start(watching(front, {atLine("test", 1), Breakpoint::onApi("avatar.GetId")}),
              QStringLiteral("local id = avatar.GetId()\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!front.stops().empty());
    const std::vector<Breakpoint>& armed = runtime->debugger()->breakpoints();
    QCOMPARE(armed.size(), std::size_t(2));
    QVERIFY2(!armed.at(0).resolved.empty(), "the line breakpoint fired: it knows its chunk");
    QVERIFY(armed.at(0).resolved.ends_with("test"));
    QVERIFY(armed.at(0).refusal.empty());
    QCOMPARE_NE(armed.at(1).resolved.find("C function"), std::string::npos);
    // The loader announcing a chunk WITH lines resolves the name too, before
    // any hit: the answer a person gets while the run is still loading.
    runtime->debugger()->noteChunk("/addons/Foo/Scripts/test", emu::LineInfo::Present);
    QCOMPARE(armed.at(0).resolved, std::string("/addons/Foo/Scripts/test"));
    // A breakpoint nothing ever loaded stays unresolved -- honestly.
    ScriptedFront other;
    const auto never =
        start(watching(other, {atLine("NeverLoaded.lua", 1)}), QStringLiteral("local a = 1\n"));
    QVERIFY(never->debugger()->breakpoints().front().resolved.empty());
}

void TestEmuDebug::aNumberCarriesItsValueAndAStringItsBytes() {
    ScriptedFront front;
    static_cast<void>(
        start(watching(front, {atLine("test", 3)}), QStringLiteral("local n = 42\n"
                                                                   "local s = 'abc'\n"
                                                                   "local mark = 1\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(1));
    const emu::StackFrame& frame = front.stops().front().frames.front();
    for (const emu::Variable& local : frame.locals) {
        if (local.name == "n") {
            QVERIFY(local.number.has_value());
            QCOMPARE(*local.number, 42.0);
            QVERIFY(local.bytes.empty());
        }
        if (local.name == "s") {
            QVERIFY(!local.number.has_value());
            QCOMPARE(local.bytes, std::string("abc"));
            QCOMPARE(local.value, std::string("\"abc\"")); // the rendering is unchanged
        }
    }
}

void TestEmuDebug::expressionsAndResultsUseTheVmEncoding() {
    // The bytes D0 B8 are both CP1251 for two letters and UTF-8 for just one.
    // Inferring the display encoding from a single value loses the distinction.
    for (const auto encoding : {io::LuaEncoding::Cp1251, io::LuaEncoding::Utf8}) {
        const bool ansi = encoding == io::LuaEncoding::Cp1251;
        ScriptedFront front;
        front.watch("held['Рё']");
        front.open("held");
        auto stop = atLine("test", 3);
        stop.condition = "s == 'Рё'";
        auto trace = atLine("test", 3);
        trace.logMessage = "значение {held['Рё']}";
        auto options = watching(front, {trace, stop});
        options.luaMode.requested = encoding;
        const auto source =
            QStringLiteral("local s = string.char(%1)\n"
                           "local held = {[s] = s}\n"
                           "LogInfo(s)\n")
                .arg(ansi ? QStringLiteral("208,184") : QStringLiteral("208,160,209,145"));
        const auto runtime = start(options, source);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QCOMPARE(front.stops().size(), std::size_t{1});
        QCOMPARE(localOf(front.stops().front().frames.front(), "s"), std::string("\"Рё\""));
        QCOMPARE(front.opened().size(), std::size_t{1});
        QCOMPARE(front.opened().front().name, std::string("\"Рё\""));
        QCOMPARE(front.watched().size(), std::size_t{1});
        QCOMPARE(front.watched().front().value, std::string("\"Рё\""));
        QCOMPARE(front.watched().front().bytes, ansi ? std::string("\xD0\xB8") : std::string("Рё"));
        QCOMPARE(runtime->debugger()->log().size(), std::size_t{1});
        QCOMPARE(runtime->debugger()->log().front(), std::string("значение \"Рё\""));

        QVERIFY(!runtime->evaluate(QStringLiteral("local text = 'Рё'\nLogInfo(text)")));
        QVERIFY(!runtime->evaluate(QStringLiteral("#'Рё'")));
        const QStringList expected{QStringLiteral("Рё"), QStringLiteral("Рё"),
                                   ansi ? QStringLiteral("2") : QStringLiteral("4")};
        QCOMPARE(testsupport::saidByTheAddon(*runtime), expected);
        const auto error = runtime->evaluate(QStringLiteral("error('Рё')"));
        QVERIFY(error.has_value());
        QCOMPARE(error->message, QStringLiteral("Рё"));
    }
}

void TestEmuDebug::debuggerKeepsChunkNamesAndErrorMessagesInTheirOwnEncodings() {
    for (const auto encoding : {io::LuaEncoding::Cp1251, io::LuaEncoding::Utf8}) {
        ScriptedFront front;
        front.watch("fail('Рё')");
        auto options = watching(front, {atLine("Путь.lua", 2)});
        options.luaMode.requested = encoding;
        const auto runtime =
            testsupport::startAddon(*m_addon, options,
                                    QStringLiteral("local function fail(s) error(s) end\n"
                                                   "local mark = 1\n"),
                                    m_error, "Путь.lua");
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QCOMPARE(front.watched().size(), std::size_t{1});
        QCOMPARE(front.watched().front().value, std::string("Путь.lua:1: Рё"));

        // Level zero suppresses Lua's location. The apparent location is user text.
        const auto error = runtime->evaluate(QStringLiteral("error('тест:7: ошибка', 0)"));
        QVERIFY(error.has_value());
        QCOMPARE(error->message, QStringLiteral("тест:7: ошибка"));
    }
}

void TestEmuDebug::consoleAndDebuggerRefuseLossySource() {
    ScriptedFront front;
    front.watch("LogInfo('✓')");
    auto options = watching(front, {atLine("test", 1)});
    options.luaMode.requested = io::LuaEncoding::Cp1251;
    const auto runtime = start(options, QStringLiteral("local i = 1\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.watched().size(), std::size_t{1});
    QVERIFY(front.watched().front().value.contains("Windows-1251"));
    const QString rejected = QStringLiteral("LogInfo('✓')");
    QCOMPARE(runtime->consoleChunkStatus(rejected), emu::ChunkStatus::Error);
    const auto error = runtime->evaluate(rejected);
    QVERIFY(error.has_value());
    QVERIFY(error->message.contains(QStringLiteral("Windows-1251")));
    QVERIFY(testsupport::saidByTheAddon(*runtime).isEmpty());
    QVERIFY(!runtime->touchedTheRun());
    for (const auto& entry : runtime->journal().entries()) {
        QCOMPARE_NE(entry.verb, emu::InputEntry::Verb::Eval);
        QCOMPARE_NE(entry.verb, emu::InputEntry::Verb::Probe);
    }
}

void TestEmuDebug::arrayEntriesAreToldFromNamedOnes() {
    ScriptedFront front;
    front.open("held");
    static_cast<void>(start(watching(front, {atLine("test", 2)}),
                            QStringLiteral("local held = {10, 20, name = 'x'}\n"
                                           "local mark = 1\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.opened().size(), std::size_t(3));
    int indexed = 0;
    int named = 0;
    for (const emu::Variable& entry : front.opened()) {
        if (entry.keyKind == emu::Variable::KeyKind::Index)
            ++indexed;
        if (entry.keyKind == emu::Variable::KeyKind::Named)
            ++named;
    }
    QCOMPARE(indexed, 2);
    QCOMPARE(named, 1);
}

void TestEmuDebug::anIncompleteChunkSaysSoWithoutRunning() {
    // The console asks before it evaluates: a `for` with no `end` wants another
    // line, a typo is wrong as it stands, an expression is whole. None of the
    // three runs anything -- the addon has said nothing new afterwards.
    const auto runtime = start({}, QStringLiteral("LogInfo('hello')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList before = testsupport::saidByTheAddon(*runtime);
    QCOMPARE(runtime->consoleChunkStatus(QStringLiteral("for i = 1, 3 do")),
             emu::ChunkStatus::Incomplete);
    QCOMPARE(runtime->consoleChunkStatus(QStringLiteral("local t = {")),
             emu::ChunkStatus::Incomplete);
    QCOMPARE(runtime->consoleChunkStatus(QStringLiteral("x = = 1")), emu::ChunkStatus::Error);
    QCOMPARE(runtime->consoleChunkStatus(QStringLiteral("1 + 1")), emu::ChunkStatus::Complete);
    QCOMPARE(runtime->consoleChunkStatus(QStringLiteral("local a = 1")),
             emu::ChunkStatus::Complete);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), before);
}

void TestEmuDebug::aTableEvaluatesToASortedInspectDump() {
    // A table typed at the console is unfolded with its keys in order, so two
    // runs print it the same; a scalar still reads as tostring() would say it.
    // The addon's own code, meanwhile, cannot name the printer: it lives in the
    // registry and reaches the console through the console's own environment,
    // never through _G (read RAW here, so the check itself wakes no guard).
    const auto runtime =
        start({}, QStringLiteral("LogInfo(tostring(rawget(_G, '__AOUI_INSPECT') == nil))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(testsupport::saidByTheAddon(*runtime).first(), QStringLiteral("true"));
    QVERIFY(!runtime->evaluate(QStringLiteral("{b = 1, a = {2, 3}}")).has_value());
    QVERIFY(!runtime->evaluate(QStringLiteral("1 + 1")).has_value());
    const QStringList said = testsupport::saidByTheAddon(*runtime);
    QCOMPARE_GE(said.size(), 3);
    const QString& dump = said.at(said.size() - 2);
    QVERIFY2(dump.contains(QStringLiteral("a = ")), qPrintable(dump));
    QVERIFY2(dump.contains(QStringLiteral("b = 1")), qPrintable(dump));
    QCOMPARE_LT(dump.indexOf(QStringLiteral("a = ")), dump.indexOf(QStringLiteral("b = 1")));
    QCOMPARE(said.last(), QStringLiteral("2"));
}

void TestEmuDebug::aWatchExpressionSeesTheFramesLocals() {
    ScriptedFront front;
    front.watch("seen * 2");
    static_cast<void>(start(watching(front, {atLine("test", 3)}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 1 do\n"
        "  seen = seen + 7\n"
        "end\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.watched().size(), std::size_t(1));
    // `seen` is still 0 on the line that assigns it -- which is exactly what a
    // person stepping through wants to see, and what a snapshot taken after the
    // line would have got wrong.
    QCOMPARE(front.watched().front().value, std::string("0"));
}

// The script the three table cases stop inside. `held` is a table with one
// scalar and one nested table, which is the shape that makes "opened one level"
// and "opened the level below it" two different answers.
constexpr auto kTableScript = "local held = {count = 7, inner = {deep = 'yes'}}\n"
                              "local mark = held.count\n"
                              "LogInfo(tostring(mark))\n";

void TestEmuDebug::anOpenedTableAnswersWithItsOwnEntries() {
    ScriptedFront front;
    front.open("held");
    static_cast<void>(start(watching(front, {atLine("test", 3)}), QString::fromUtf8(kTableScript)));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.opened().size(), std::size_t(2));

    // Keyed by their own names, and the nested table is itself openable --
    // which is what makes the tree lazy rather than one flat dump.
    QStringList names;
    int nestedHandles = 0;
    for (const emu::Variable& value : front.opened()) {
        names << QString::fromStdString(value.name);
        if (value.ref > 0)
            ++nestedHandles;
    }
    names.sort();
    // Keys are RENDERED, not raw: a string key arrives quoted, which is what
    // tells it apart from a numeric one in the tree.
    QCOMPARE(names, QStringList({QStringLiteral("\"count\""), QStringLiteral("\"inner\"")}));
    QCOMPARE(nestedHandles, 1);
    QCOMPARE(front.nested().size(), std::size_t(1));
    QCOMPARE(front.nested().front().name, std::string("\"deep\""));
}

void TestEmuDebug::aTableHandleNamesNothingAfterTheRunResumed() {
    ScriptedFront front;
    front.open("held");
    const auto runtime =
        start(watching(front, {atLine("test", 3)}), QString::fromUtf8(kTableScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE_GT(front.openedRef(), 0);

    // The same handle, asked after the run moved on: the registry reference is
    // gone, and a front redrawing itself late must get emptiness rather than
    // whatever now sits at that slot.
    emu::Debugger* const debugger = runtime->debugger();
    QVERIFY(debugger->expand(front.openedRef()).empty());
    QVERIFY(debugger->expand(0).empty());       // never a handle
    QVERIFY(debugger->expand(99999).empty());   // never issued
}

void TestEmuDebug::openingATableDoesNotTouchTheRun() {
    ScriptedFront front;
    front.open("held");
    const auto runtime =
        start(watching(front, {atLine("test", 3)}), QString::fromUtf8(kTableScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.opened().size(), std::size_t(2));

    // Opening a table is a raw walk: lua_next and rawget, no metamethods, no
    // compiled expression. Unlike a watch, it leaves the run a function of its
    // own inputs -- and that is the property the whole tool rests on.
    QVERIFY(!front.touchedWhenOpened());
    QVERIFY(!runtime->debugger()->touchedTheRun());

    // The control: a watch on the same run does count as touching it.
    ScriptedFront watching_front;
    watching_front.watch("held.count");
    const auto watched =
        start(watching(watching_front, {atLine("test", 3)}), QString::fromUtf8(kTableScript));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(watched->debugger()->touchedTheRun());
}

void TestEmuDebug::aConsoleLineTouchesTheRun() {
    // A console line is Lua the run did not ask for, exactly as a watch is --
    // it only arrives by another door. The run says so whether or not anybody
    // is debugging it: run_eval reaches an unwatched run too.
    const auto plain = start({}, QStringLiteral("Global('held', 1)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!plain->touchedTheRun());
    // A blank line runs nothing, and says nothing.
    QVERIFY(!plain->evaluate(QStringLiteral("   ")).has_value());
    QVERIFY(!plain->touchedTheRun());
    QVERIFY(!plain->evaluate(QStringLiteral("held + 1")).has_value());
    QVERIFY(plain->touchedTheRun());

    // Watched: the debugger asked nothing itself, and the run is touched all
    // the same -- the report is about the run, not about one of its doors.
    ScriptedFront front;
    const auto watched = start(watching(front), QStringLiteral("Global('held', 1)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!watched->touchedTheRun());
    QVERIFY(!watched->evaluate(QStringLiteral("held + 1")).has_value());
    QVERIFY(!watched->debugger()->touchedTheRun());
    QVERIFY(watched->touchedTheRun());

    // The other door still counts, for the run as for the debugger.
    ScriptedFront watching_front;
    watching_front.watch("held");
    const auto stoppedOnce =
        start(watching(watching_front, {atLine("test", 1)}), QStringLiteral("Global('held', 1)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(stoppedOnce->touchedTheRun());

    // A replay runs the line again, so it is as touched as the run it repeats.
    const auto replayed = start({}, QStringLiteral("Global('held', 1)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    replayed->replay(plain->journal());
    QVERIFY(replayed->touchedTheRun());
}

void TestEmuDebug::aCutTableLeavesTheStackWhereItFoundIt() {
    // A table longer than the cut is the one walk that ends with a key still
    // on the stack, and the stop this happens at is somebody else's frame: one
    // slot too many popped there is a slot of the addon's. The handler is fired
    // after the load so the front can ask the VM where its stack stands.
    ScriptedFront front;
    front.open("big");
    std::unique_ptr<AddonRuntime> runtime;
    int before = -1;
    int after = -1;
    front.atStop([&](const emu::StopEvent& stop) {
        lua_State* const state = runtime->vm().state();
        for (const emu::Variable& local : stop.frames.front().locals) {
            if (local.name != "big")
                continue;
            before = lua_gettop(state);
            static_cast<void>(stop.debugger->expand(local.ref));
            after = lua_gettop(state);
        }
    });
    runtime = start(watching(front, {atLine("test", 4)}), QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local big = {}\n"
        "  for i = 1, 250 do big[i] = i end\n"
        "  LogInfo('held ' .. #big)\n"
        "end, 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");

    QCOMPARE(front.opened().size(), static_cast<std::size_t>(emu::Debugger::kMaxTableEntries));
    QCOMPARE_GE(before, 0);
    QCOMPARE(after, before);
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("held 250")));
}

void TestEmuDebug::aSeamBreakpointAsksItsCondition() {
    // A seam is entered before its handler has a frame, so the condition has no
    // locals to read -- but it is still asked, in the globals. A condition that
    // is taken and then ignored is the worst of both.
    ScriptedFront never;
    Breakpoint unmet = Breakpoint::onSeam(emu::SiteKind::Event, "EVENT_SECOND_TIMER");
    unmet.condition = "1 == 2";
    const QString source =
        QStringLiteral("common.RegisterEventHandler(function() LogInfo('tick') end,"
                       " 'EVENT_SECOND_TIMER')\n");
    const auto quiet = start(watching(never, {unmet}), source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    quiet->bus().fire("EVENT_SECOND_TIMER");
    QVERIFY(never.stops().empty());
    QCOMPARE(quiet->debugger()->breakpoints().front().hits, 1);

    ScriptedFront always;
    Breakpoint met = Breakpoint::onSeam(emu::SiteKind::Event, "EVENT_SECOND_TIMER");
    met.condition = "1 == 1";
    const auto stopped = start(watching(always, {met}), source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    stopped->bus().fire("EVENT_SECOND_TIMER");
    QCOMPARE(always.stops().size(), std::size_t(1));
}

void TestEmuDebug::anApiConditionReadsTheCallersLocals() {
    // At a call hook the innermost frame is the C function being entered, which
    // has no locals at all. The frame a person means is the Lua one calling it.
    ScriptedFront front;
    Breakpoint second = Breakpoint::onApi("avatar.GetId");
    second.condition = "round == 2";
    static_cast<void>(start(watching(front, {second}), QStringLiteral(
        "local function ask(round)\n"
        "  local id = avatar.GetId()\n"
        "  return id\n"
        "end\n"
        "ask(1)\n"
        "ask(2)\n"
        "ask(3)\n")));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(front.stops().size(), std::size_t(1));
}

void TestEmuDebug::anErrorConditionReadsTheRaisingFramesLocals() {
    ScriptedFront front;
    Breakpoint picky = Breakpoint::onError();
    picky.condition = "tag == 'second'";
    const auto runtime = start(watching(front, {picky}), QStringLiteral(
        "local function fail(tag)\n"
        "  local victim = nil\n"
        "  LogInfo(victim.field)\n"
        "end\n"
        "common.RegisterEventHandler(function() fail('first') end, 'EVENT_ONE')\n"
        "common.RegisterEventHandler(function() fail('second') end, 'EVENT_TWO')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_ONE");
    QVERIFY(front.stops().empty());
    runtime->bus().fire("EVENT_TWO");
    QCOMPARE(front.stops().size(), std::size_t(1));
    QCOMPARE(front.stops().front().reason, StopReason::Error);
}

void TestEmuDebug::anApiLogpointReadsTheCallersLocals() {
    ScriptedFront front;
    Breakpoint noisy = Breakpoint::onApi("avatar.GetId");
    noisy.logMessage = "asked in round {round}";
    const auto runtime = start(watching(front, {noisy}), QStringLiteral(
        "local function ask(round)\n"
        "  local id = avatar.GetId()\n"
        "  return id\n"
        "end\n"
        "ask(1)\n"
        "ask(2)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(front.stops().empty());
    QCOMPARE(runtime->debugger()->log().size(), std::size_t(2));
    QCOMPARE(runtime->debugger()->log().back(), std::string("asked in round 2"));
}

void TestEmuDebug::theFirstHitsAreLetThroughWhenAskedTo() {
    ScriptedFront front;
    Breakpoint late = atLine("test", 3);
    late.ignoreBefore = 2;
    const auto runtime = start(watching(front, {late}), QStringLiteral(
        "local seen = 0\n"
        "for i = 1, 5 do\n"
        "  seen = seen + i\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Every pass is a hit; only the ones after the skipped two stop.
    QCOMPARE(runtime->debugger()->breakpoints().front().hits, 5);
    QCOMPARE(front.stops().size(), std::size_t(3));
    QCOMPARE(localOf(front.stops().front().frames.front(), "i"), std::string("3"));
}

void TestEmuDebug::stoppingAtASeamKeepsItsHandlerFromRunning() {
    // A seam stop happens BEFORE the handler is entered. "Stop the run" there
    // means the handler never starts -- not that it runs until the next count
    // hook, which a short handler never reaches.
    ScriptedFront front({DebugCommand::StopRun});
    const auto runtime = start(
        watching(front, {Breakpoint::onSeam(emu::SiteKind::Event, "EVENT_SECOND_TIMER")}),
        QStringLiteral("common.RegisterEventHandler(function() LogInfo('tick') end,"
                       " 'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_SECOND_TIMER");
    runtime->bus().fire("EVENT_SECOND_TIMER");
    QCOMPARE(front.stops().size(), std::size_t(1));
    QVERIFY(!testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("tick")));
}

void TestEmuDebug::stoppingAtAnErrorKeepsLaterHandlersFromRunning() {
    ScriptedFront front({DebugCommand::StopRun});
    const auto runtime = start(watching(front, {Breakpoint::onError()}), QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local victim = nil\n"
        "  LogInfo(victim.field)\n"
        "end, 'EVENT_ONE')\n"
        "common.RegisterEventHandler(function() LogInfo('later') end, 'EVENT_TWO')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->bus().fire("EVENT_ONE");
    runtime->bus().fire("EVENT_TWO");
    QCOMPARE(front.stops().size(), std::size_t(1));
    QVERIFY(!testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("later")));
}

void TestEmuDebug::aConditionOnALocalDoesNotBreakTheReplay() {
    // A condition reads a frame's locals. Written into the journal as a console
    // line, a replay ran it where no such local exists: it raised, or -- when
    // it happened to compile against the globals -- printed a line the recorded
    // run never had. It is written as what it was, and a replay leaves it be.
    const QString source = QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local round = 3\n"
        "  LogInfo('round ' .. round)\n"
        "end, 'EVENT_SECOND_TIMER')\n");
    ScriptedFront front;
    Breakpoint picky = atLine("test", 3);
    picky.condition = "round == 3";
    const auto recorded = start(watching(front, {picky}), source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    recorded->bus().fire("EVENT_SECOND_TIMER");
    QCOMPARE(front.stops().size(), std::size_t(1));

    bool probed = false;
    for (const emu::InputEntry& entry : recorded->journal().entries()) {
        QCOMPARE_NE(entry.verb, emu::InputEntry::Verb::Eval);
        probed = probed || entry.verb == emu::InputEntry::Verb::Probe;
    }
    QVERIFY(probed);

    const auto replayed = start({}, source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList before = testsupport::saidByTheAddon(*replayed);
    replayed->replay(recorded->journal());
    QCOMPARE(testsupport::saidByTheAddon(*replayed), before);
    for (const emu::LogLine& line : replayed->transcript())
        QVERIFY2(line.level != emu::LogLine::Level::Error, qPrintable(line.text));
}

} // namespace

QTEST_MAIN(TestEmuDebug)
#include "test_emu_debug.moc"
