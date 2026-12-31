#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QCursor>
#include <QObject>
#include <QSize>
#include <QString>

// Safe for a moc'd header, like host_world.h in EmulatorPanel.h: these carry
// the run's own vocabulary and pull in no model type (see the metatype note in
// ObjectTreePanel.h).
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "emu/load_report.h"
#include "emu/lua_vm.h"
#include "emu/perf_report.h"
#include "emu/spell_input.h"
#include "io/lua_text.h"

class QEventLoop;
class QTimer;

namespace aoui::model {
class UIAddon;
}

namespace aoui::render {
struct TextContext;
}

namespace aoui::emu {
struct RunOptions;
class AddonRuntime;
class AddonSet;
struct CombatScript;
class InputJournal;
struct WorldFixture;
}

namespace aoui::io {
class GameTextureSource;
class Project;
}

namespace aoui::app {

class RunCursors;

// Drives an emu::AddonRuntime from the editor: owns the run, paces it with a
// QTimer and re-emits what the window shows. The pacing lives here rather than
// in src/emu on purpose -- the emulator's clock is virtual and moves only when
// step() is called, which is what makes a headless run reproducible; the timer
// only decides how often the editor asks for a step, never how much time a
// step is worth.
class EmulatorSession : public QObject {
    Q_OBJECT

public:
    explicit EmulatorSession(QObject* parent = nullptr);
    ~EmulatorSession() override;

    // Sole owner of the run (and a QObject): copying/moving is meaningless.
    EmulatorSession(const EmulatorSession&) = delete("the session owns the run");
    EmulatorSession& operator=(const EmulatorSession&) = delete("the session owns the run");
    EmulatorSession(EmulatorSession&&) = delete("the session owns the run");
    EmulatorSession& operator=(EmulatorSession&&) = delete("the session owns the run");

    // Broken is a pause of a different kind from Paused: the run is stopped
    // INSIDE Lua, with the addon's frames still standing on the C++ stack. The
    // window stays alive so a person can read them, but everything that could
    // destroy the run under those frames is locked out until it resumes.
    //
    // The legal moves, asserted in setState (a debugger whose states drift is
    // the class of bug that shows up as a segfault three calls later):
    //
    //   Stopped --start--> Running --pause--> Paused --resume--> Running
    //   Running|Paused --a hook stops the run (awaitCommand)--> Broken
    //   Broken --resumeWith--> Running|Paused (whichever it was before)
    //   Running|Paused --stop()--> Stopped
    //   Broken --stop()--> resumeWith(StopRun), Lua unwinds, THEN Stopped:
    //   never Broken --> Stopped directly, the frames are still on the stack.
    //   Stopped --breakpoint in top-level code--> Broken: the scripts run
    //   inside loadAddon, which is BEFORE start() has announced the run.
    enum class State : std::uint8_t { Stopped, Running, Paused, Broken };
    [[nodiscard]] static constexpr bool canTransition(State from, State to) noexcept {
        switch (from) {
        case State::Stopped:
            return to == State::Running || to == State::Paused || to == State::Broken;
        case State::Running:
            return to == State::Paused || to == State::Broken || to == State::Stopped;
        case State::Paused:
            return to == State::Running || to == State::Broken || to == State::Stopped;
        case State::Broken:
            return to == State::Running || to == State::Paused;
        }
        return false;
    }

    // One frame of virtual time at the nominal 30 fps the client renders at.
    static constexpr std::int64_t kFrameMs = 33;
    static constexpr std::int64_t kSecondMs = 1000;
    // How far the speed multiplier may be pushed either way.
    static constexpr double kMinSpeed = 0.1;
    static constexpr double kMaxSpeed = 8.0;

    [[nodiscard]] State state() const { return m_state; }
    [[nodiscard]] bool active() const { return m_state != State::Stopped; }
    [[nodiscard]] std::uint64_t runGeneration() const { return m_runGeneration; }
    // The run the canvas and the docks are looking at. With several addons in
    // one world (startTogether) that is whichever member is being SHOWN, so
    // every reader downstream keeps asking the question it always asked.
    [[nodiscard]] emu::AddonRuntime* runtime() const;
    // The cursor the shown run's addon asked for (common.SetCursor), as the
    // canvas wears it: the client's own when the game is known, a Qt shape
    // otherwise. Nothing when no run is on or the addon never asked. Not
    // const: the first ask for a name reads the client's file -- out of a pak,
    // onto disk -- and keeps the cursor.
    [[nodiscard]] std::optional<QCursor> runCursor();
    [[nodiscard]] std::int64_t nowMs() const;
    // Plays a written fight from now: against the set's shared world when
    // several addons run together (one director for all of them), against the
    // run's own otherwise. A member runtime of a set has no fight of its own,
    // and asking IT played nothing without a word. False when no run is on.
    [[nodiscard]] bool playScenario(const emu::CombatScript& script, const QString& sourceJson);

    // Loads `addon` into a fresh runtime (against a private copy of its graph)
    // and starts the clock. False when the runtime could not be created or the
    // addon's own scripts failed to load; failed() carries the reason and the
    // session stays stopped.
    struct PreparationOptions {
        bool useClient = false;
        bool replay = false;
    };
    void prepare(model::UIAddon& addon, const QStringList& peers, PreparationOptions options,
                 std::function<void()> launch);
    [[nodiscard]] bool start(model::UIAddon& addon);
    // The same, then everything a journal says was done, applied in one go. The
    // run is left PAUSED at the end of it: a replay is something to look at,
    // and letting the clock run on would move the graph out from under the look.
    // False with `why` filled when the journal cannot be read, when its header
    // names a run no replay can stand in (a world that does not read, a window
    // no screen can be) -- refused before the run already going is touched --
    // or when the addon cannot be started.
    [[nodiscard]] bool startReplay(model::UIAddon& addon, const QByteArray& journal, QString& why);

    // Several addons in ONE world, as a player has several installed: one
    // clock, one fight, one audience for common.SendUserModsEvent. `peers` are
    // descriptors to load beside `primary`; the session owns their projects for
    // the length of the run, because an addon's widgets belong to its project.
    //
    // What a set does NOT do is written in addon_set.h -- above all, the screen
    // is still one graph per addon, so the canvas shows one member at a time
    // rather than the whole desktop at once.
    [[nodiscard]] bool startTogether(model::UIAddon& primary, const std::vector<std::filesystem::path>& peers);
    [[nodiscard]] bool isSet() const { return m_set != nullptr; }
    [[nodiscard]] std::size_t memberCount() const;
    [[nodiscard]] QString memberName(std::size_t at) const;
    [[nodiscard]] std::size_t shownMember() const { return m_shownMember; }
    // Point the canvas and the docks at another member. Out-of-range is a
    // no-op: the caller is a combo, and a combo can be stale.
    void showMember(std::size_t at);
    // A canvas snapshot; its callbacks borrow the selected run until Stop.
    [[nodiscard]] render::TextContext shownTextContext();
    // One event that crossed from one addon to another, and how often. A
    // record of the app's own: this header is moc'd and stays clear of the
    // run's types (the metatype note in ObjectTreePanel.h is the same reason
    // LoadReport got its own small header).
    struct Crossing {
        QString event;
        QString from;
        QString to;
        int times = 0;
        QString latest{};
    };
    [[nodiscard]] std::vector<Crossing> crossings() const;
    [[nodiscard]] QString logSource() const;
    void stop();
    void pause();
    void resume();

    // What has been done to the run so far, in the form --replay reads. Empty
    // when nothing is running. This is the one thing the dock could not reach
    // before: the journal was written on every run and thrown away with it.
    [[nodiscard]] QByteArray journalText() const;

    // What loading the addon amounted to -- the errors and the script counts a
    // report is built from. Kept because a report is asked for LATER (a tab a
    // person opens), and by then the load is long over.
    [[nodiscard]] const emu::LoadReport& loadReport() const;
    [[nodiscard]] std::optional<io::LuaEncoding> luaEncoding() const { return m_luaEncoding; }
    void setLuaEncoding(std::optional<io::LuaEncoding> encoding) { m_luaEncoding = encoding; }
    [[nodiscard]] emu::SpellInputPolicy spellInputPolicy() const { return m_spellInputPolicy; }
    void setSpellInputPolicy(emu::SpellInputPolicy policy) { m_spellInputPolicy = policy; }

    // Manual stepping, available whether running or paused: one frame, or a
    // whole virtual second frame by frame (so per-frame handlers see the same
    // sequence they would live).
    void stepFrame();
    void stepSecond();

    // Sends every reaction the running graph declares, one frame apart, and
    // reports what happened into the log. Nothing else in a run ever calls a
    // handler unless a human clicks the right pixel, so this is how a whole
    // addon's reaction surface gets touched at all. No-op when stopped.
    void exerciseAll();

    // Runs one line of Lua inside the live run and logs what it evaluates to.
    // Asking the running addon a question -- what is this widget's rect, what
    // did that table end up holding -- is how most of the debugging in this
    // subsystem was actually done, from throwaway test cases; this is the same
    // lever, in the hands of whoever is watching the run. No-op when stopped.
    void evaluate(const QString& source);
    // A line the player sent from the client's chat box -- to every member when
    // several addons share the run, because the client has one chat box.
    // No-op when stopped.
    void sendChatLine(const QString& line);
    // The game window resized to `width` x `height` real pixels -- every member
    // of a set, since they share one window. No-op when stopped.
    void resizeScreen(int width, int height);

    // The game window the next run starts in: a size somebody chose, or
    // nothing for "Auto" -- the window the monitor gives
    // (emu::ScreenGeometry::startWindowFor). Read when a run STARTS, and not by
    // a replay, which starts in the window its journal recorded. Applied the
    // way `--screen` is: the run begins at the reference size and the window
    // is then resized, so the virtual screen follows the client's rule.
    void setStartWindow(std::optional<QSize> chosen);
    [[nodiscard]] const std::optional<QSize>& startWindow() const { return m_startWindow; }
    // What choosing a window means wherever it is chosen (the dock, the menu):
    // the next run starts in it, and a run under way is resized to it now --
    // the player resizing the window.
    void chooseStartWindow(std::optional<QSize> chosen);
    // The monitor the editor is on, in real pixels (what "Auto" is measured
    // against). The session knows no QScreen; the window tells it.
    void setMonitorSize(QSize physical);
    // What "Auto" resolves to on that monitor, whatever is chosen now.
    [[nodiscard]] QSize autoStartWindow() const;
    // The window the next run will actually start in.
    [[nodiscard]] QSize resolvedStartWindow() const {
        return m_startWindow.value_or(autoStartWindow());
    }
    // The sizes offered wherever a window is chosen (the dock and the menu):
    // one list, so the two can never offer different ones.
    static constexpr std::array kWindowPresets{
        QSize(1920, 1080), QSize(2560, 1440), QSize(3840, 2160), QSize(2560, 1080),
        QSize(1600, 900),  QSize(1366, 768),  QSize(1280, 1024)};
    // Whether a console line is a whole chunk yet, or the person is still in
    // the middle of one (an open `if`, an unclosed string) -- tried the way
    // evaluate() will run it, without running it. Complete with nothing
    // running: evaluate() is the one that says no then.
    [[nodiscard]] emu::ChunkStatus consoleChunkStatus(const QString& source) const;

    // A remark from the window into the run's log. Unlike the lines the
    // emulator library emits -- which are English on purpose, because the CLI
    // prints them and the suites read them -- this one is UI text and arrives
    // already translated.
    void note(const QString& text);

    // Whether a run clips content the way the game's default does (every
    // widget, unless it says otherwise) or only where a widget declares it.
    // The documented default re-cuts every addon at once, so it is a decision
    // the person watching makes, not something starting a run does to them.
    enum class ClipFidelity : std::uint8_t { AsDeclared, AsTheGameDoes };
    void setClipFidelity(ClipFidelity fidelity);
    [[nodiscard]] ClipFidelity clipFidelity() const { return m_clipFidelity; }

    // Whether the canvas hides what the addon has hidden. A run does what the
    // game does; showing everything is the debugging view, for the question
    // "where did that window go" -- and it is only a view, because the run
    // itself already treats a hidden widget as untouchable (SandboxLayout's
    // isShown), whichever way this is set.
    enum class VisibilityFidelity : std::uint8_t { AsTheGameDoes, ShowEverything };
    void setVisibilityFidelity(VisibilityFidelity fidelity);
    [[nodiscard]] VisibilityFidelity visibilityFidelity() const { return m_visibilityFidelity; }

    // How much virtual time one nominal frame is worth, as a multiplier. The
    // step is scaled, not the timer, so the addon sees clean 33 ms frames at
    // 1x and clean 66 ms ones at 2x regardless of how the host is loaded.
    void setSpeed(double factor);
    [[nodiscard]] double speed() const { return m_speed; }

    // Whether the next run is measured. Read when a run STARTS: the hooks that
    // charge a profile are armed with the runtime, and a run that began without
    // them cannot be told afterwards what it should have been counting.
    enum class Profiling : std::uint8_t { Off, On };
    // The world file THIS run should believe in, overriding the one configured
    // in Options. Empty means "whatever the settings say", which is what every
    // run did before the dock could choose. Read at start(): a run already
    // under way keeps the world it was born in.
    void setFixturePath(QString path) { m_fixturePath = std::move(path); }
    [[nodiscard]] const QString& fixturePath() const { return m_fixturePath; }
    // The bytes of the world file this run started from -- the chosen one, or
    // the shipped default. Saving the world edits THIS rather than writing a
    // fixture out from scratch.
    [[nodiscard]] const QByteArray& worldDocument() const { return m_worldDocument; }

    void setProfiling(Profiling profiling) { m_profiling = profiling; }
    [[nodiscard]] Profiling profiling() const { return m_profiling; }
    // What the run has cost so far -- or, once it has stopped, what it cost:
    // the last run's profile outlives the run, until the next one starts, so
    // the table and the costs in the editor do not vanish with the sandbox.
    // Nothing when the run was not (and the last one was not) measured.
    // Deterministic units (see emu/profiler.h): the dock shows work, not
    // milliseconds, because milliseconds in a paced GUI run would mostly
    // measure the timer.
    [[nodiscard]] std::optional<emu::PerfReport> profile() const;

    // --- the debugger ------------------------------------------------------

    // Whether the next run is watched. Read when a run STARTS, for the reason
    // the profile is: a breakpoint in a script's top-level code has to be armed
    // before that script runs, and that is what starting does.
    enum class Debugging : std::uint8_t { Off, On };
    void setDebugging(Debugging debugging);
    [[nodiscard]] Debugging debugging() const { return m_debugging; }

    // The breakpoints the next run is armed with. Kept HERE rather than in the
    // runtime so they survive Stop and Run: a person who set five of them does
    // not expect to lose them by restarting the addon.
    void setBreakpoints(std::vector<emu::Breakpoint> breakpoints);
    [[nodiscard]] const std::vector<emu::Breakpoint>& breakpoints() const { return m_breakpoints; }
    // Switches one breakpoint on or off, in the RUNNING debugger too when it is
    // still the same breakpoint at that index. The only edit a live run takes:
    // "stop stopping here" would be no answer at all if it waited for the next
    // run, while adding or removing one cannot travel -- a stop names its
    // breakpoint by index, and both would move the ground under it.
    void setArmedAt(std::size_t index, emu::Breakpoint::Armed armed);
    // Live hit counts and refusals, or the armed list when nothing is running.
    [[nodiscard]] std::vector<emu::Breakpoint> liveBreakpoints() const;
    // Which frame of the current stop a console line is asked in: the one the
    // person is looking at. Forgotten when the run resumes.
    void setInspectedFrame(int frameIndex) { m_inspectedFrame = frameIndex < 0 ? 0 : frameIndex; }

    // Answer the stop the run is sitting in. No-op when it is not stopped.
    void resumeWith(emu::DebugCommand command);
    // Run to a line of a script and stop there once, then continue. False --
    // with a note in the log -- when the run is not stopped or the target is
    // refused (a chunk with no line numbers).
    [[nodiscard]] bool runTo(const QString& absPath, int line);
    // Resume until frame `frameIndex` of the current stop has returned. 0 is
    // the innermost frame, which is what Step Out always meant.
    void stepOutOf(int frameIndex);
    // True while the addon's Lua frames are on the C++ stack. Every path that
    // could re-enter the run -- a canvas click, a step, a console line -- has
    // to ask this first: re-entering would run a handler inside a handler, and
    // stopping the run would free the graph those frames are standing on.
    [[nodiscard]] bool busy() const { return m_inLua; }
    // The run to put something INTO -- a click, a key, an event, a blow -- and
    // nothing while it is standing at a stop. runtime() is for looking; every
    // caller that used it to act had to remember busy() and most did not.
    [[nodiscard]] emu::AddonRuntime* inputRuntime() const { return m_inLua ? nullptr : runtime(); }
    // Apply a capture loss recorded while Lua was stopped before the next mouse input.
    [[nodiscard]] emu::AddonRuntime* pointerRuntime();
    void cancelPointerGesture();
    // Whether the run in progress is several addons in one world, which is the
    // one kind the debugger does not watch.
    [[nodiscard]] bool runningTogether() const { return m_set != nullptr; }

signals:
    void shownMemberChanged();
    void stylesChanged();
    // The next run will, or will not, be watched: whoever shows the switch
    // follows it, because the window is not the only one who can turn it.
    void debuggingChanged(EmulatorSession::Debugging debugging);
    // The run stopped inside Lua. The event is borrowed for the duration of the
    // call: its frames die when the run resumes.
    void stoppedAt(const emu::StopEvent& stop);
    void resumedRun();
    void stateChanged(EmulatorSession::State state);
    // The run's clipping changed and the canvas has to follow. Reported as this
    // class's own enum rather than the renderer's: a moc'd header that pulls in
    // render/layout.h drags the model layer with it, and the metatype clash
    // that causes is the one documented in ObjectTreePanel.h.
    void clipFidelityChanged(EmulatorSession::ClipFidelity fidelity);
    // Same bargain for hidden widgets, and this one is purely a view: nothing
    // in the run reads it, only the canvas does.
    void visibilityFidelityChanged(EmulatorSession::VisibilityFidelity fidelity);
    void logged(const emu::LogLine& line);
    // What the person told a stopped run -- continue, a step, "run to", stop --
    // as the console's own pane shows it: the person's side of the traffic,
    // beside what the run said back. Console lines are not here: the console
    // typed them and writes them itself.
    void commandIssued(const QString& text);
    // Virtual time moved: the canvas repaints, the panel updates its clock.
    void advanced(std::int64_t nowMs);
    // The game window was resized: the run's virtual screen is a new size, and
    // the canvas must lay the graph out in it (RenderView::setRunScreen).
    void screenResized();
    // The window the next run starts in changed (setStartWindow, or the
    // monitor "Auto" is measured against): every view of the choice follows.
    void startWindowChanged();
    void failed(const QString& message);
    // Errors raised inside handlers since the previous step, once each.
    void scriptErrors(const std::vector<emu::ScriptError>& errors);
    // The events the run delivered to the addon during the tick that just
    // finished, in order. Collected while the run was inside Lua and emitted
    // only AFTER step() returned: a listener here is the editor's own Lua
    // (a plugin), and a second Lua state entered from inside the first is how
    // a breakpoint would park the addon's run in a nested event loop.
    void eventsFired(const QStringList& names);

private:
    // The world the next run starts in, and the bytes it came from. Shared by
    // start() and startTogether(): one addon or several, the world is chosen
    // the same way.
    //
    // Returned rather than filled through out-parameters: two of those are two
    // things a caller can forget, and the pair travels together everywhere it
    // goes (the same reason countShown returns a WidgetCount).
    struct ChosenWorld;
    struct Preparation;
    std::shared_ptr<Preparation> m_prepared;
    static ChosenWorld readWorld(const QString& fixturePath, bool client);
    [[nodiscard]] ChosenWorld chooseWorld(const emu::RunOptions& options);
    // The cursors a run started from `addonDir` wears, telling this session's
    // log when a client cursor is there but does not read.
    [[nodiscard]] std::unique_ptr<RunCursors> makeRunCursors(const std::filesystem::path& addonDir);
    // start() and startReplay(): the run, set up the usual way -- and, for a
    // replay, then the way the journal's header says the recorded run was
    // (emu/journal_setup.h), which wins over the dock's own choices. The
    // error is why there is no run: a runtime that could not be created, or a
    // header that no replay could honour.
    [[nodiscard]] std::expected<void, QString> launch(model::UIAddon& addon,
                                                      const emu::InputJournal* replaying);
    // resumeWith, with the words the console shows for it. "Run to" and "step
    // out of frame N" resume with a plain Continue/StepOut and say what they
    // actually did.
    void resumeSaying(emu::DebugCommand command, const QString& label);
    // How the run asks the window what to do next: it hands the question to the
    // session, which spins a nested event loop so the window keeps painting and
    // answering clicks while the addon's frames wait.
    class Front;
    friend class Front;
    [[nodiscard]] emu::DebugCommand awaitCommand(const emu::StopEvent& event);

    // Observe style changes and record each member's Event seams.
    void watchRuntime(emu::AddonRuntime& runtime);
    // Puts every runtime of a fresh run into resolvedStartWindow(), and says
    // which window that is. Called after loading and before the first tick.
    void applyStartWindow();

    void setState(State state);
    void advance(std::int64_t elapsedMs);
    void drainErrors();
    void drainEvents();

    bool m_styleRefreshQueued = false; // read by the runtimes' style observers
    // Declared BEFORE the runtime, so it is destroyed after it: the run borrows
    // the front through RunOptions, and a front that died first would be a
    // dangling pointer for as long as the runtime's destructor runs.
    // Events seen during the tick in progress; drained after step() returns.
    // Capped, because an addon can fire thousands in a frame and nobody reads a
    // list that long -- the cap is a fact worth having rather than a queue that
    // grows until the machine notices.
    QStringList m_firedEvents{};
    // The game's own icons for the run in progress (spells, buffs, items), or
    // null without game resources. Declared before every runtime and the set:
    // their TextureIds and the canvas's layers point into it.
    std::unique_ptr<io::GameTextureSource> m_gameTextures;
    // The client's cursors for the run in progress (app/run_cursor.h), read
    // from the same game resources as the icons. Null while nothing runs.
    std::unique_ptr<RunCursors> m_runCursors;
    std::unique_ptr<Front> m_front;
    std::unique_ptr<emu::AddonRuntime> m_runtime;
    // The load this run began with. Copied rather than referenced: the report
    // outlives the call that produced it, and the tab that shows it opens
    // whenever somebody clicks.
    emu::LoadReport m_load;
    std::optional<io::LuaEncoding> m_luaEncoding{};
    emu::SpellInputPolicy m_spellInputPolicy = emu::SpellInputPolicy::Compatible;
    // The nested loop the current stop is sitting in, or null. Also the flag
    // that says whether resumeWith has anything to answer.
    QEventLoop* m_breakLoop = nullptr;
    emu::DebugCommand m_command = emu::DebugCommand::Continue;
    // What the state was before the stop, so resuming puts it back rather than
    // guessing.
    State m_stateBeforeBreak = State::Stopped;
    bool m_inLua = false;
    bool m_pointerCancelPending = false;
    int m_inspectedFrame = 0;
    // How many of the debugger's own lines (logpoints, a condition that did
    // not answer) have been passed on to the log already.
    std::size_t m_debuggerLinesSaid = 0;
    // Passes on the ones written since: the debugger keeps them for a report,
    // and a window has no report -- its log is where a logpoint is read.
    void sayDebuggerLines();
    std::vector<emu::Breakpoint> m_breakpoints;
    Debugging m_debugging = Debugging::Off;
    QTimer* m_timer = nullptr;
    State m_state = State::Stopped;
    std::uint64_t m_runGeneration = 0;
    QString m_fixturePath;
    QByteArray m_worldDocument;
    std::optional<QSize> m_startWindow; // nothing = Auto
    QSize m_monitor;                    // empty until the window says

    // A run of several addons. Holds the members' runtimes, so m_runtime stays
    // null for the length of one and runtime() answers from here instead.
    std::unique_ptr<emu::AddonSet> m_set;
    std::map<std::size_t, std::unique_ptr<render::TextContext>> m_memberText;
    std::size_t m_shownMember = 0;
    // The peers' projects: an addon's widgets are its project's, and the set
    // outlives neither. Destroyed after the set, which is what the declaration
    // order below is for.
    std::vector<std::unique_ptr<io::Project>> m_peerProjects;
    double m_speed = 1.0;
    Profiling m_profiling = Profiling::Off;
    // The last stopped run's profile, until the next run starts (profile()).
    std::optional<emu::PerfReport> m_lastProfile;
    ClipFidelity m_clipFidelity = ClipFidelity::AsDeclared;
    VisibilityFidelity m_visibilityFidelity = VisibilityFidelity::AsTheGameDoes;
};

} // namespace aoui::app
