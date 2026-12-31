#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QSize>
#include <QStringList>
#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QEvent;
class QSlider;
class QTabWidget;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolBar;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

namespace aoui::render {
struct Rect;
}

namespace aoui::model {
class Widget;
}

// Safe for a moc'd header: these carry the fixture, the world knobs and the
// debugger's own vocabulary, and pull in no model type (see the metatype note
// in ObjectTreePanel.h).
#include "app/issue.h" // validate::Issue: the stack as problems
#include "app/profile_notes.h"
#include "app/value_format.h"
#include "emu/debugger.h"
#include "emu/host_world.h"
#include "emu/input_journal.h" // InputEntry::PokeKind: which hand button
#include "emu/perf_report.h" // the profile the tree shows, kept for callers/callees

namespace aoui::app {

class CostDelegate;
class EmulatorSession;
struct OutputLine;
class OutputPane;

// The "Emulator" dock: the transport for a run (the window's own actions, so
// the menu and this toolbar drive the same ones), the virtual clock, and the
// two ways to poke a running addon by hand -- every reaction its graph
// declares, and an event by name.
class EmulatorPanel : public QWidget {
    Q_OBJECT

public:
    explicit EmulatorPanel(QWidget* parent = nullptr);
    ~EmulatorPanel() override; // out-of-line: the row store holds an incomplete type

    // A QWidget with live child pointers: copying/moving is meaningless.
    EmulatorPanel(const EmulatorPanel&) = delete("widgets are not copyable");
    EmulatorPanel& operator=(const EmulatorPanel&) = delete("widgets are not copyable");
    EmulatorPanel(EmulatorPanel&&) = delete("widgets are not copyable");
    EmulatorPanel& operator=(EmulatorPanel&&) = delete("widgets are not copyable");

    // The transport actions, shared with the Emulator menu.
    void setActions(const std::vector<QAction*>& actions);
    // The session to drive and follow. Must outlive the panel.
    void setSession(EmulatorSession* session);
    void setCanvas(QWidget* canvas, std::function<QRect(const render::Rect&)> project);
    [[nodiscard]] QByteArray liveTreeJson() const;
    // The open document's form. With nothing running the list still shows what
    // the addon declares -- it answers "does this addon react to anything, and
    // to what" without starting it -- and the rows become live on Run.
    void setDocumentRoot(const model::Widget* root);

    // Bring the profile forward. For the documentation's screenshots, which run
    // headlessly and cannot click a tab.
    void showProfileTab();
    // The same, for the debugger. A headless shot cannot click a tab either,
    // and it certainly cannot click a gutter.
    void showDebuggerTab();
    // And for the console.
    void showConsoleTab();
    // Puts the keyboard in the chat line: Enter on a canvas where no field
    // holds the focus opens the chat box in the client, and this is that box.
    void focusChatLine();

    // The console's right half: every line the run says, the same lines the
    // Output dock shows. The window feeds it -- it owns the translation of what
    // a LogLine is about -- and wires its links the way it wires the dock's.
    [[nodiscard]] OutputPane* trafficPane() const { return m_traffic; }
    void appendTraffic(const OutputLine& line);
    // The console's own bookkeeping, for the suites: the chunk still being
    // typed (empty between commands) and the commands run so far, oldest first.
    [[nodiscard]] QString consolePending() const { return m_consolePending; }
    [[nodiscard]] QStringList consoleHistory() const { return m_consoleHistory; }
    // What the person's pane holds, as text.
    [[nodiscard]] QString consoleMineText() const;

    // What a stop looks like, and the end of one. Public for the same reason
    // showDebuggerTab is: a suite has no more way to reach a stop than a
    // headless shot has, and reaching one through a real session would mean
    // standing up a world fixture and a nested event loop to assert that a
    // tree has children. Both are idempotent; the session drives them.
    void showStop(const emu::StopEvent& stop);
    void clearStop();
    // Which frame of the stopped stack the dock is looking at: 0 is the
    // innermost, and what "step out of the selected frame" steps out of.
    [[nodiscard]] int selectedFrame() const;
    // What an identifier holds in the shown frame -- a local or a captured
    // value by name, or a dotted path off one of them, evaluated in the frame
    // (which counts as touching the run, as a watch does). Nothing when the
    // run is not stopped, the file is another frame's, or the name is nobody
    // the frame knows. The editor's hover asks this.
    [[nodiscard]] std::optional<QString> hoverValue(const QString& absPath, int line,
                                                    const QString& identifier);
    // One value as this dock shows it, under its display formats -- and the
    // formats themselves, which re-render everything shown when they change.
    [[nodiscard]] QString renderValue(const emu::Variable& value) const;
    void setFormats(ValueFormats formats);
    [[nodiscard]] ValueFormats formats() const { return m_formats; }

    // The armed set changed outside this dock -- the editor's gutter, or a line
    // that moved under a breakpoint. The window owns that set; the panel shows
    // it and never polls for it.
    void refreshBreakpoints();

    // What this dock holds that is worth outliving the session. The window
    // saves and restores it, because it is the window that knows which addon is
    // open and keys per-addon settings by it (the same three-way arrangement
    // the guides, the tree flags and the breakpoints already use).
    [[nodiscard]] QStringList watches() const;
    void setWatches(QStringList watches);
    // What somebody wrote down about the rows of the profile (profile_notes.h).
    // Kept per addon, because that is what a note is about: the measurement it
    // was written on is gone with its run, and the function it is about is not.
    [[nodiscard]] QStringList profileNotes() const;
    void setProfileNotes(const QStringList& notes);
    [[nodiscard]] QString scenarioPath() const;
    void setScenarioPath(const QString& path);
    // Plays the chosen fight over the run in progress, as the dock's button
    // does. False when there is no run, or no fight chosen that parsed.
    [[nodiscard]] bool playChosenScenario();
    [[nodiscard]] QString fixturePath() const;
    void setFixturePath(const QString& path);
    // The addons chosen to run in the same world as the open one, as descriptor
    // paths. The window starts the run, so it is the window that reads these.
    [[nodiscard]] QStringList peers() const { return m_peers; }
    void setPeers(QStringList peers);
    // Re-read the session's knobs into the widgets. The window calls this after
    // restoring what an earlier session left.
    void refreshSettings();
    // Puts the window box on the window a run is in, or -- with nothing
    // running -- on the one the next run starts in.
    void refreshWindowChoice();

signals:
    void stockWindowsAvailable(bool available);
    // A profile row that names a place in a script was double-clicked. The
    // window opens it, the same way it opens a problem or a usage.
    void openScriptRequested(const QString& path, int line);
    // The armed set was edited HERE. The panel has already written it to the
    // session; the window redraws the gutter and stores it -- one writer, two
    // consumers, rather than a vector travelling through a signal.
    void breakpointsChanged();
    // Somebody picked a journal to play back. The window owns the document, and
    // a replay starts the addon again -- so the bytes travel and the window
    // does the starting, exactly as Run does.
    void replayRequested(const QByteArray& journal);
    // The dock is looking at this frame now (a stop landed, or the stack
    // selection moved): whoever writes its values into the editor follows.
    void frameShown(const emu::StackFrame& frame);
    // "Save the stack as problems": one finding per frame, for the Problems
    // dock the window owns.
    void stackIssuesRequested(const std::vector<validate::Issue>& issues);

public:
    // ↑/↓ walk the console's history and Esc drops an unfinished chunk; a line
    // edit has no signals for any of the three.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refreshReactions(); // re-read what the running graph declares
    // Re-labels the hover rows from the run's own answer to "who is hovered".
    void refreshReactionHolds();
    void clearReactions();   // drop the rows when the run (and its graph) ends
    void invokeSelectedReaction();
    void exerciseAllReactions();
    // The console. A chunk is typed a line at a time and runs once it is whole;
    // what was typed goes into the person's pane, what the run said back
    // arrives in the traffic pane through the window. Debugger commands from
    // anywhere land in both panes.
    void evaluateConsole();
    void repeatLastCommand();
    void walkConsoleHistory(int step);
    void resetConsolePrompt();
    void noteCommand(const QString& text);
    void sendEvent();
    // The client's chat box: a line the player sends, which is how a slash
    // command reaches an addon (EVENT_UNKNOWN_SLASH_COMMAND).
    void sendChatLine();
    void updateClock();
    // The world knobs: they follow the run's fixture when one starts, and each
    // change sends the event the client sends.
    [[nodiscard]] emu::WorldHost* worldHost() const;
    // The same world for a knob to CHANGE, and nothing while the run is
    // standing at a stop: every change here sends an event, and an event then
    // would run a handler on top of the stopped frames.
    [[nodiscard]] emu::WorldHost* inputWorld() const;
    void refreshWorld();
    void applyZone();
    void applyTarget(int index);
    void applyCombat(emu::WorldHost::CombatState state);
    // The pools, as percentages of the fixture's own maxima: a slider is a
    // percentage everywhere else in this dock, and an addon watching a bar
    // cares about the fraction rather than the absolute number.
    void applyPools();
    // The fight: which one is chosen, starting it, and the three manual pokes
    // beside it. A poke is the same verb a scenario step is -- the world moves
    // and announces it -- so a person and a file reach the addon the same way.
    void chooseFixture();
    void saveWorld();
    void chooseTogether();
    void refreshMembers();
    void refreshCrossings();
    void chooseScenario();
    void pokeDamage();
    void pokeHeal();
    void pokeBuff();
    void pokeStack();
    // The four above, through the run -- which journals them.
    void poke(emu::InputEntry::PokeKind kind, const QString& label);
    // The profile: what the run has cost so far, dearest first, and the way to
    // keep it. Refreshed on demand rather than every frame -- folding the
    // tables is cheap, but rebuilding a tree thirty times a second is not, and
    // a number that never stops moving cannot be read anyway.
    void refreshProfile();
    void saveProfile();
    // Who calls the selected function and whom it calls, from the profile's
    // edges. Empty for a row that is not a Lua function.
    void refreshRelatives();
    // The notes on the profile's rows: writing one, dropping one, and putting
    // the ones already written onto a row as it is built.
    void showProfileMenu(const QPoint& where);
    void editProfileNote(QTreeWidgetItem* item);
    void applyProfileNote(QTreeWidgetItem* item, const QString& key);
    // The journal: keeping one, and playing one back. Playing back needs the
    // document's addon, which the window owns, so this asks rather than does.
    void saveJournal();
    void replayJournal();
    // The run as data -- the same report --json prints. On demand, like the
    // profile beside it: it is a summary of a run, not a live gauge.
    void refreshReport();
    void refreshRuntimeModes();
    // The expressions somebody is watching. Filled from the stop rather than
    // polled -- a stop is an event, and between two of them there is nothing
    // new to show.
    void addWatch();
    void refreshWatches();
    // Editing the armed set from here. The dialog does the asking; these four
    // write the answer into the session and say so. Everything except the
    // "On" box takes effect on the NEXT run, because the debugger goes up with
    // the run it belongs to -- which is exactly what the log says at the time.
    void addBreakpoint();
    void editBreakpoint(QTreeWidgetItem* item);
    void removeBreakpoint(QTreeWidgetItem* item);
    void removeAllBreakpoints();
    // Every breakpoint at once, through the same door the "On" box uses.
    void setAllArmed(emu::Breakpoint::Armed armed);
    // Every line breakpoint of one script.
    void removeBreakpointsOf(const QString& chunk);
    // A cell of the table edited in place: the "On" box, the condition, the
    // hits to skip. The box reaches a running debugger; the other two take
    // effect on the next run, and the log says so.
    void breakpointCellChanged(QTreeWidgetItem* item, int column);
    void showBreakpointMenu(const QPoint& where);
    // The stack as text on the clipboard, and as findings for Problems.
    void showStackMenu(const QPoint& where);
    [[nodiscard]] QString stackAsText() const;
    // The values: copy one, copy the tree, open the tree in a viewer, and the
    // display formats (value_format.h), which re-render everything shown.
    void showVariableMenu(QTreeWidget* tree, const QPoint& where);
    [[nodiscard]] QString variablesAsText(const QTreeWidget* tree) const;
    // Opens one frame's variables. Also what a click on the stack does, because
    // "which frame am I looking at" and "what does it hold" are one question.
    void showFrame(int index);
    // One value, wherever it is shown: a local, a captured upvalue or a watched
    // expression. A table gets an arrow instead of children -- see below.
    QTreeWidgetItem* addVariableRow(QTreeWidgetItem* parent, QTreeWidget* tree,
                                    const emu::Variable& value);
    // Reads one table out of the stopped run, on the click that opens it.
    // LAZILY: opening every table a frame holds would walk the graph at every
    // stop, and each walk mints registry handles the run has to carry.
    void expandVariable(QTreeWidgetItem* item);
    // Drag and drop: what the run has registered, and the way out of a drag a
    // handler left hanging.
    void refreshDnd();
    void cancelDrag();
    // Named at the call site, like applyCombat above it: the Qt signal's bool
    // stops at the boundary and everything below speaks the domain's states.
    enum class Party : std::uint8_t { Group, Raid };
    void applyRaid(Party party);
    // The creature the target combo names, or nothing.
    [[nodiscard]] std::optional<emu::SlotId> selectedUnit() const;

    EmulatorSession* m_session = nullptr;
    const model::Widget* m_documentRoot = nullptr;
    QToolBar* m_toolBar = nullptr;
    QLabel* m_clock = nullptr;
    QDoubleSpinBox* m_speed = nullptr;
    QTreeWidget* m_reactions = nullptr;
    QLineEdit* m_eventName = nullptr;
    QLineEdit* m_chatLine = nullptr;
    QLineEdit* m_console = nullptr;
    QPlainTextEdit* m_mine = nullptr;  // the console's left half: what the person said
    OutputPane* m_traffic = nullptr;   // its right half: everything the run said
    QLabel* m_consolePrompt = nullptr; // "Lua:" or "…" while a chunk is unfinished
    QWidget* m_consoleTab = nullptr;
    QString m_consolePending;         // the lines of the chunk being typed
    QStringList m_consoleHistory;     // chunks run, oldest first
    qsizetype m_consoleHistoryAt = 0; // where ↑/↓ stand; == size() is "a new line"
    QLineEdit* m_zone = nullptr;
    QLineEdit* m_subZone = nullptr;
    QComboBox* m_target = nullptr;
    QCheckBox* m_combat = nullptr;
    QCheckBox* m_clipLikeGame = nullptr;
    QCheckBox* m_showHidden = nullptr;
    QCheckBox* m_pvpFlag = nullptr;
    QSlider* m_health = nullptr;
    QSlider* m_mana = nullptr;
    QSlider* m_rage = nullptr;
    QLabel* m_dndSummary = nullptr;
    QLabel* m_ownedSummary = nullptr;
    QPushButton* m_cancelDrag = nullptr;
    QTreeWidget* m_report = nullptr;
    QLabel* m_reportSummary = nullptr;
    QCheckBox* m_profileRun = nullptr;
    QTreeWidget* m_profile = nullptr;
    QPushButton* m_saveProfile = nullptr;
    QLabel* m_profileTotal = nullptr;
    QComboBox* m_costFormat = nullptr; // absolute / of the run / of the parent group
    QCheckBox* m_moreStats = nullptr;  // shows the median/max/min columns
    CostDelegate* m_costDelegate = nullptr;
    QTreeWidget* m_callers = nullptr;
    QTreeWidget* m_callees = nullptr;
    // What somebody wrote down about rows of the profile, keyed by what the row
    // is rather than where it sat (profile_notes.h).
    ProfileNotes m_profileNotes;
    // The profile the tree was filled from, so a click on a function can look
    // its edges up without another fold of the profiler's tables.
    std::optional<emu::PerfReport> m_shownProfile;
    QCheckBox* m_debugRun = nullptr;
    QLabel* m_debugWhere = nullptr;
    QTreeWidget* m_stack = nullptr;
    QTreeWidget* m_vars = nullptr;
    QLineEdit* m_watchInput = nullptr;
    QTreeWidget* m_watches = nullptr;
    QTreeWidget* m_breakpoints = nullptr;
    QPushButton* m_continue = nullptr;
    QPushButton* m_stepInto = nullptr;
    QPushButton* m_stepOver = nullptr;
    QPushButton* m_stepOut = nullptr;
    // Expressions somebody asked to see at every stop. Kept across stops and
    // across runs: a watch you have to retype at every breakpoint is not one.
    QStringList m_watchList;
    // The frame the watch rows were last asked in, so moving the selection
    // asks again and re-selecting the same frame does not.
    int m_watchedFrame = 0;
    // The stopped stack, copied. The event the run hands over is alive only for
    // the length of the stop, and the panel outlives it -- a pointer kept here
    // would be read again on the next repaint, after the run had moved on.
    std::vector<emu::StackFrame> m_frames;
    // The debugger that is stopped right now, for evaluating a watch. Null
    // whenever the run is not sitting in a stop, which is what makes every
    // read of it safe.
    emu::Debugger* m_stopped = nullptr;
    // How numbers and strings are shown in the variables, the watches and the
    // hover (value_format.h). The person's choice, kept for the session.
    ValueFormats m_formats;
    QComboBox* m_fixture = nullptr;
    QPushButton* m_saveWorld = nullptr;
    QComboBox* m_luaEncoding = nullptr;
    QComboBox* m_spellInput = nullptr;
    QLabel* m_runtimeMode = nullptr;
    QComboBox* m_member = nullptr;
    QPushButton* m_chooseTogether = nullptr;
    QTreeWidget* m_crossings = nullptr;
    // Descriptors of the addons to run alongside the open one. Persisted per
    // addon by the window, like the watches and the chosen fight.
    QStringList m_peers;
    QComboBox* m_scenario = nullptr;
    QPushButton* m_playFight = nullptr;
    QLabel* m_fightPosition = nullptr;
    QCheckBox* m_raid = nullptr;
    // The fight the combo names, read once when it is chosen: the file may be
    // gone by the time somebody presses Play, and a dialog then is worse than
    // a refusal now.
    QString m_scenarioJson;
    // Where that JSON came from. Kept apart from the combo's data because a
    // fight chosen from disk answers "?" there.
    QString m_scenarioPath;
    bool m_updatingWorld = false; // guard: refreshing the knobs must not fire them
    // The declared reactions behind the rows; indices are stored on the items.
    // They point into the run's sandbox graph and are dropped when it ends.
    // Held behind a pointer so this moc'd header stays clear of the model
    // layer (see the metatype note in ObjectTreePanel.h).
    // The game window: "Auto", the presets, the sizes typed in, "Other…".
    QComboBox* m_window = nullptr;
    // The constructor's steps (EmulatorPanel.cpp): one row of the column or one
    // tab each, called once and in the order the dock shows them.
    void buildTransportRow(QVBoxLayout& column);
    void buildWorldRow(QVBoxLayout& column);
    void buildTargetRow(QVBoxLayout& column);
    void buildPoolRow(QVBoxLayout& column);
    void buildFixtureRow(QVBoxLayout& column);
    void buildTogetherRow(QVBoxLayout& column);
    void buildFightRow(QVBoxLayout& column);
    void buildDndRow(QVBoxLayout& column);
    [[nodiscard]] QTabWidget* buildTabsWithReactions(QVBoxLayout& column);
    void buildEventRow(QVBoxLayout& column);
    void buildChatRow(QVBoxLayout& column);
    void buildJournalRow(QVBoxLayout& column);
    void buildReportTab(QTabWidget& tabs);
    void buildCrossingsTab(QTabWidget& tabs);
    void buildProfileTab(QTabWidget& tabs);
    void buildDebuggerTab(QTabWidget& tabs);
    void buildDebugTransport(QVBoxLayout& debugColumn);
    void buildDebugStackAndVars(QVBoxLayout& debugColumn);
    void buildDebugWatches(QVBoxLayout& debugColumn);
    void buildDebugBreakpoints(QVBoxLayout& debugColumn);
    void buildConsoleTab(QTabWidget& tabs);
    void buildLiveTreeTab(QTabWidget& tabs);
    void resetLiveTree();
    class LiveTree;
    LiveTree* m_live = nullptr;

    struct Rows;
    std::unique_ptr<Rows> m_rows;
};

// Asks for a game window size (Emulator ▸ Game Window ▸ Other…, and the dock's
// own "Other…"): nothing when the person cancelled.
[[nodiscard]] std::optional<QSize> askGameWindow(QWidget* parent, QSize initial);
// "1920×1080": how a game window is named wherever one is offered.
[[nodiscard]] QString windowSizeLabel(QSize size);

} // namespace aoui::app
