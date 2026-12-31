#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QHash>
#include <QMainWindow>
#include <QPointF>
#include <QSet>
#include <QSize>

#include "app/Dialogs.h"     // UnsavedDialog::Item: what the close question lists
#include "app/SearchPanel.h" // the Search dock's Query/Scope cross the window's API
#include "app/issue.h"
#include "app/macro_expander.h"
#include "app/output_filter.h" // the log's Level and Category, used by log()
#include "app/perspectives.h"  // Perspective: the window's layout per job
#include "io/save_result.h"
#include "io/text_file.h"
#include "io/texture_import.h" // TextureLayerKind: what an extraction generates
#include "render/button_state.h"

namespace ads {
class CDockManager;
class CDockWidget;
}
class QTreeWidget;
class QTreeWidgetItem;
class QTreeView;
class QPlainTextEdit;
class QLabel;
class QScrollBar;
class QTemporaryDir;
class QToolBar;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QStackedWidget;

namespace aoui::io {
class Project;
struct TextureDims;
}
namespace aoui::model {
class XdbObject;
class UIAddon;
class Widget;
class WidgetTextView;
class FMODProject;
class UIWidgetSound;
}
namespace aoui::app::sounds {
enum class Slot : std::uint8_t; // app/addon_sounds.h
}
namespace aoui::render {
struct Rect;
}

namespace aoui::update {
class UpdateChecker;
}

namespace aoui::app {

class PropertyModel;
class RenderView;
class ObjectTreePanel;
class PlacementToolbar;
class AddonDocument;
struct PendingProject;
struct AddonDescGenInput;
class AddonFileWatch;
class InlineTextOverlay;
class OutputLog;
class RecentFiles;
class McpService;
class PluginService;
class TexturePreview;
class SoundPlayer;
class StartPage;
class TextFileEditor;
class DiffView;
class LocaleMatrix;
class PrototypePalette;
class PakBrowserPanel;
class ApiHelpPanel;
class ReferencePanel;
class RulerBar;
class CanvasMinimap;
class CrumbBar;
class ScriptEditor;
class UsagesView;
class LocatorPopup;
class OutputPane;
class IssuesPanel;
class CorpusPanel;
class InfoBar;
class StatesStrip;
class ProgressToast;
class EmulatorPanel;
class EmulatorSession;
class DraftStore;

// What a plugin asks of a dock it owns.
enum class DockRequest : std::uint8_t { Hide, Show };

// Top-level window: ADS docks hosting the object tree, the reflective property
// inspector and a log, driven by io::Project for Open / New / Save.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // The one top-level window, full of live child pointers: copying/moving is meaningless.
    MainWindow(const MainWindow&) = delete("widgets are not copyable");
    MainWindow& operator=(const MainWindow&) = delete("widgets are not copyable");
    MainWindow(MainWindow&&) = delete("widgets are not copyable");
    MainWindow& operator=(MainWindow&&) = delete("widgets are not copyable");

    // Load an addon descriptor directly (used by the headless smoke hook).
    void openPath(const std::filesystem::path& rootFile);
    void openProjectAsync(const std::filesystem::path& rootFile,
                          std::function<void(bool)> done = {});
    [[nodiscard]] bool documentBusy() const;
    void saveAsync(std::function<void()> done, const QStringList& closing = {},
                   std::function<void()> aborted = {});

    // Reopen the addon of the last session (the General page's "Reopen the last
    // addon on start"). Returns whether anything was opened -- a recent entry
    // whose file is gone opens nothing and says so, rather than throwing a
    // dialog at somebody who has not asked for anything yet.
    [[nodiscard]] bool reopenLastAddon();

    // Display an already-built in-memory graph (used by the demo hooks); the
    // caller keeps ownership of the objects alive.
    void openInMemoryRoot(model::XdbObject* root);

    // Headless helper: select the first tree node whose label contains `substr`
    // and raise the Texture preview tab (used by the AOUI_SELECT screenshot hook).
    void revealTexture(const QString& substr);

    // Headless helper: load a sound file into the player and raise its tab
    // (used by the AOUI_PLAYSOUND screenshot hook).
    void openSound(const QString& path);

    // Headless helper: simulate hovering the named widget on the canvas (used by
    // the AOUI_HOVER hook to screenshot a button's live hover state). False
    // until a rendered frame's picks can resolve the widget — the hook retries.
    [[nodiscard]] bool hoverWidget(const QString& name);
    // AOUI_EDITGUARD=1: try the structural edits with a widget of a RUNNING
    // addon selected, and answer whether every one of them was refused.
    [[nodiscard]] bool editDuringRunIsRefused();
    // AOUI_RUNCURSOR=client|system: the cursor a running addon asks for is the
    // canvas's in Play and only there -- dropped when editing and when the run
    // stops -- and is the one the caller names (the client's file or the
    // system's fallback).
    [[nodiscard]] bool runCursorIsWornInPlayOnly();
    // AOUI_GOTOPANEL=1: View ▸ Go to Panel cycles a panel shown → focused →
    // hidden, and the nine Alt+digit shortcuts are all there and all different.
    [[nodiscard]] bool goToPanelCycles();
    // AOUI_PERSPECTIVES=1: the four per-job layouts, in the window that has all
    // nineteen docks — every one of them still belongs somewhere after the
    // switching, the debugger toolbar comes and goes with the job, and a panel
    // opened by hand survives a round trip.
    [[nodiscard]] bool perspectivesArrangeTheWindow();
    // AOUI_LAYOUT=1: the Tree alone in its column and never closed -- not by
    // its own shortcut, not by a stored layout, not by a perspective -- the
    // bottom strip down to four tabs, and all twenty panels in View ▸ Panels.
    [[nodiscard]] bool layoutKeepsTheTree();
    // AOUI_SOUNDS=1 (+ AOUI_DEMO): a sound goes from a file on disk to a button
    // that plays it -- added to the bank and to AddonDesc in one step, assigned
    // to every variant of the button, undone and redone, a second sound appended
    // without touching the first one's bytes, and all of it read back from the
    // files a Save wrote.
    [[nodiscard]] bool soundsGoFromFileToButton();
    // AOUI_MCP=1: the MCP endpoint, end to end through a real socket -- a
    // request without the token is refused, initialize agrees on a protocol,
    // tools/list is not empty, and a tool call answers about this very window.
    [[nodiscard]] bool mcpAnswersOverTheSocket();
    // AOUI_PINS=1: the values pinned to lines of a script — one per line, each
    // beside the text it is about and inside the view, dimmed when the run
    // moves on, and gone together when they are unpinned.
    [[nodiscard]] bool pinnedValuesRideTheEditor();
    // AOUI_AUTOSAVE=1: the draft of unsaved work in the window that takes it --
    // nothing written while the document is clean, the edit written once it is
    // not, the addon itself untouched, and the draft gone once it is saved.
    [[nodiscard]] bool draftSurvivesAnAbruptExit();
    // AOUI_SESSION=1: the session of one addon — the script that was open and
    // the line the caret stood on come back with it, and the addon itself
    // comes back from the recent list the way start-up brings it back.
    [[nodiscard]] bool sessionComesBackWithTheAddon();
    // AOUI_UNSAVED=1: the close question, itemized — a clean document asks
    // nothing, a typed-into script and an edited graph are two rows, and only
    // the one with a text carries a diff.
    [[nodiscard]] bool unsavedIsItemized();
    // AOUI_WATCH=1 (started with ui/watchFiles=false): View ▸ Auto-reload is
    // the setting -- unticked at start, ticked and watching once the Options
    // page turns it on, off again from the menu.
    [[nodiscard]] bool autoReloadFollowsTheSetting();
    // AOUI_SAVEFAIL=1: a script write the encoding refuses loses nothing -- the
    // close does not go ahead, the switch to another file does not happen, and
    // the buffer keeps its edit until it is knowingly discarded.
    [[nodiscard]] bool aFailedScriptSaveKeepsTheEdit();
    // AOUI_BOOKMARKS=1: a script's bookmarks stay with that script -- another
    // addon's file in the same place of the list does not inherit them, and
    // the script finds them again when its addon comes back.
    [[nodiscard]] bool bookmarksStayWithTheirFile();
    // AOUI_GESTURE=1: a canvas drag cut short by Emulator ▸ Run (a run started
    // under the held button) leaves no edit -- the widget is back where the
    // press found it before the run copies the document, and the release after
    // the run files nothing either.
    [[nodiscard]] bool aCutShortDragLeavesNoEdit();
    // AOUI_CORPUS=1 (+ AOUI_CORPUS_DIR, AOUI_CORPUS_ONE): the Corpus dock over a
    // real folder of addons — an untouched row says nothing, one real
    // subprocess run fills it in, and the report it keeps compares clean against
    // a baseline made from itself.
    [[nodiscard]] bool corpusRunsFromTheWindow();
    // AOUI_MULTISELECT=1: the inspector over a canvas multi-selection — the
    // extras reach the model, one edit lands on all of them as one undo step,
    // and (the negative control) with the extras dropped it lands on one.
    [[nodiscard]] bool multiSelectionEditsTogether();
    // AOUI_PLUGINS=1 (+ AOUI_PLUGINS_DIR): the plugin platform in the window --
    // a folder on disk becomes a menu item that runs Lua, its rows reach the
    // Problems dock, its hook hears the selection, and (the negative control)
    // switching it off takes all three away.
    [[nodiscard]] bool pluginsReachTheWindow();
    // AOUI_PLUGINS_DEMO=<dir>: the same demo plugin, written and left LOADED --
    // the documentation frame. The self-test above ends by switching it off,
    // which is the one state a picture of the feature must not be in.
    void loadDemoPlugin(const QString& root);
    // AOUI_MACROS=1 (+ AOUI_DEMO): a macro recorded through the command
    // registry replays onto the same document to the same graph, survives a
    // round trip through its file, and prints as a plugin that makes the same
    // calls -- two independent roads to one place.
    [[nodiscard]] bool macrosReplayWhatTheyRecorded();

    // Headless helper (the AOUI_ZOOM frame hook): put the canvas at this zoom,
    // keeping the viewport centre where the fit left it.
    void setCanvasZoom(float zoom);

    // Tools ▸ Document Statistics: what the open document is made of, shown
    // non-modally (it is a report, not a question -- and a screenshot run can
    // therefore catch it, which exec() would not allow).
    void showDocumentStats();

    // Show an API symbol's card in the API Help dock and raise it (used by the
    // AOUI_APIHELP screenshot hook; the same path the script editor's F1 takes).
    void showApiSymbol(const QString& name);
    // Show one pak entry in the Game Paks dock (the AOUI_PAKSEARCH hook).
    void showPakEntry(const QString& needle);
    // Run a named set in the Corpus dock (the AOUI_CORPUSRUN screenshot hook):
    // a picture of empty rows says nothing about the dock.
    void runCorpusNamed(const QStringList& names);
    // What lifting a stock texture out of a pak leaves in the addon. Named
    // because two callers want different parts of it: the menu shows the
    // descriptor, a drop on the canvas points a widget at the layer.
    struct ExtractedTexture {
        QString texturePath; // the .(UITexture).xdb written
        QString singleName;  // its .(UISingleTexture).xdb, by file name
        QString layerPath;   // the layer descriptor, when one was asked for
    };
    // The extraction itself: no dialogs, so a drop can use it too. Writes the
    // block data verbatim plus the descriptors the resource compiler stripped,
    // reconstructed around the geometry the browser settled on.
    void extractPakTexture(const QString& virtualPath, const io::TextureDims& dims,
                           const QString& destDir, io::TextureLayerKind layer,
                           std::function<void(const ExtractedTexture&)> ready);
    // A stock texture dragged out of the pak browser onto the canvas: lifted
    // into the addon's Textures/ folder and worn by a panel at the drop point.
    void dropPakTexture(const QString& virtualPath, const io::TextureDims& dims,
                        model::Widget* parentOverride, QPointF localPos);
    // Run one query in the Search dock and raise it (the AOUI_SEARCH hook:
    // documentation screenshots, and a headless check that the dock finds what
    // the engine finds).
    void runSearchQuery(const QString& text);

    // Run the validator and print every issue to the Output log — the dialog-free
    // core of Tools ▸ Validate Addon, also driven by the AOUI_VALIDATE hook.
    // nullopt when no addon is open.
    struct ValidationCounts {
        int errors = 0;
        int warnings = 0;
    };
    [[nodiscard]] std::optional<ValidationCounts> validateToLog();

    // Headless helper (AOUI_EMULATE=N): start a run on the open addon, advance
    // it N nominal frames and stop it again. False when no addon is open.
    // Whether the run ends with the helper. Holding it open is what the
    // documentation screenshots need: a stopped run looks like an empty dock.
    enum class AfterFrames : std::uint8_t { Stop, KeepRunning };
    [[nodiscard]] bool emulateFrames(int frames, AfterFrames after = AfterFrames::Stop);

    // Headless stress helper (AOUI_WALK): select every tree node in turn, so the
    // inspector / texture / text / sound docks process every object of the addon.
    void walkTreeSelection();

    // View ▸ Reset window layout: back to the factory dock/toolbar arrangement.
    void resetWindowLayout();

    // View ▸ Perspective: put the panels of one job on screen, keeping where
    // the user left the job being left. The window's layout is per job from
    // here on (app/perspectives.h).
    void setPerspective(Perspective which);
    [[nodiscard]] Perspective perspective() const noexcept { return m_perspective; }

    // Keep the Editor dock's pan scrollbars in step with the canvas camera.
    void syncCanvasScrollBars();

    // What a rename cost: the graph edit is one thing, the string references
    // in the addon's scripts are the other, and a caller that heard only about
    // the first would not know the scripts had been rewritten.
    struct RenameOutcome {
        int replacements = 0;
        int files = 0;
        int saveErrors = 0;
    };

    // The five structural edits, reachable from outside the menus (the MCP
    // service drives them). Each pushes the SAME undo command the menu item
    // does and refuses in the same places a person is refused; the reason
    // comes back instead of going to the log, because whoever asked is not
    // looking at the log. Definitions live in MainWindow_agent.cpp.
    [[nodiscard]] std::expected<QString, QString>
    addChildWidget(model::Widget& parent, const QString& tag, const QString& name);
    [[nodiscard]] std::expected<void, QString> removeWidget(model::Widget& widget);
    [[nodiscard]] std::expected<RenameOutcome, QString> renameWidgetTo(model::Widget& widget,
                                                                       const QString& newName);
    [[nodiscard]] std::expected<void, QString>
    setWidgetProperty(model::Widget& widget, const QString& path, const QString& value);
    [[nodiscard]] std::expected<int, QString> saveOpenAddon();

    // Selection, from outside the views. Same family and the same file: a
    // plugin that selects a widget has to land where a click lands, or the
    // inspector, the canvas and the states strip would disagree about what is
    // selected. Reading it back answers the primary first, then the canvas'
    // extras, in the order the canvas holds them.
    [[nodiscard]] std::expected<void, QString> selectWidgetNamed(const QString& name);
    void clearWidgetSelection();
    [[nodiscard]] QStringList selectedWidgetNames() const;

    // Emulator ▸ Run and ▸ Stop. Public because the MCP service drives the
    // editor through the SAME doors a person uses: Run clears the issue
    // sources and hands the canvas to the sandbox graph, and a run started
    // past that would leave the window showing the document instead of the
    // graph the run is actually moving.
    void startEmulator();
    void stopEmulator();

    // What the editor's Lua extensions listen to. Named for the EVENT rather
    // than for the panel that happens to notice it first: a hook name is part
    // of a plugin's published API and has to outlive whichever widget raises it
    // today. Kept few on purpose -- every one of them is a promise.
signals:
    void addonOpened(const QString& descriptorPath);
    void addonSaved(const QString& location);
    void widgetSelectionChanged(const QStringList& names);

public:
    // A plugin asked for something it has no grant for. Asked in the info bar
    // and not in a dialog: the request arrives from an event the person did not
    // start, and a modal box there would stop the editor on a plugin's
    // schedule. Nothing waits for the answer -- this attempt is refused either
    // way, and the answer decides the next one.
    void askPluginPermission(const QString& id, const QString& text,
                             const std::function<void(bool allow)>& decided);
    // Something a plugin wants said without a question attached.
    void tellFromPlugin(const QString& id, const QString& text);

    // A panel a plugin built. The window owns the dock and gives it a Latin
    // object name (ADS keys the saved layout by it), tabs it onto the bottom
    // strip and rehomes it at once -- an unassigned dock on Linux is an
    // undecorated floating window with no way to close it (dock_util.h).
    ads::CDockWidget* addPluginDock(const QString& objectName, const QString& title,
                                    QWidget* content);
    void removePluginDock(const QString& objectName);
    void showPluginDock(const QString& objectName, DockRequest request);

    // Headless stress helper (AOUI_DOCKSTRESS=N): N cycles of tab switches and
    // float/re-dock of the Editor dock, pumping frames in between — reproduces
    // the QRhiWidget reparent/tab-hide crash class from the field reports.
    void dockStress(int cycles);

    // Headless stress helper (AOUI_ZOOMSTRESS=N): N wheel-like zoom steps with
    // frames pumped in between — every step re-rasterizes the glyph textures.
    void zoomStress(int steps);

    // Headless stress helper (AOUI_INSERTPROTO=1): select a widget, then stamp
    // the first embedded prototype under the Form. The insert reloads the addon,
    // destroying the graph the tree's selection points into — reproduces the
    // dangling-selection-during-rebuild crash (crash-14548). Returns false if no
    // addon is open or the catalog ships no template.
    [[nodiscard]] bool insertPrototypeStress();

    // Headless stress helper (AOUI_EDITSTRESS=1): quick-add a panel, delete it,
    // undo both, redo the add, save — the whole structural-undo path (attach /
    // detach commands, deferred writes, clean tracking) — then a phase 2: a
    // property edit undone across a REAL tree selection change (the history
    // survives and the inspector retargets).
    [[nodiscard]] bool editStress();

private:
    void finishRunStart();
    void finishReplay(const QByteArray& journal);
    void installPrepared(PendingProject& pending);
    void installLoaded(const std::filesystem::path& rootFile);
    // Which way the tree and the canvas follow each other's selection
    // (View ▸ Selection Sync). Both is the old, and default, behaviour;
    // the one-way modes let somebody walk one of the two without disturbing
    // what the other is showing. (Declared here rather than beside the slot
    // that uses it: moc refuses anything but signals and slots inside a
    // `slots:` section.)
    enum class SelectionSync : std::uint8_t { Both, TreeFollowsCanvas, CanvasFollowsTree };
    // Whether a sync is allowed to move the canvas selection. A tree click in
    // TreeFollowsCanvas mode is not; every other path (undo retargeting, graph
    // commands, drill-in) always is -- the canvas has to keep showing the
    // object those paths just acted on.
    enum class CanvasSync : std::uint8_t { Follow, Leave };

private slots:
    void newAddon();
    void generateAddonDesc();
    void openAddon();
    void saveAddon();
    void saveAddonAs();
    void exportAddon();     // pack the live files into a player-ready zip
    void exportCanvasPng(); // offscreen textured render of the form to an image
    void onObjectSelected(model::XdbObject* obj); // tree selection -> inspector / canvas / docks
    // The selection-fed views minus the inspector model: canvas selection,
    // preview docks, states strip, inspector title, placement bar.
    void syncSelectionViews(model::XdbObject* obj, CanvasSync canvas = CanvasSync::Follow);
    // The right-click menu of a widget, for the tree and the canvas alike.
    // `under` is what was clicked (already selected by the view that asks);
    // null is empty space, which still offers "Add Widget" and "Paste".
    void showWidgetContextMenu(QPoint globalPos, const model::XdbObject* under);
    // The inspector's header line: what the table below it is showing.
    void showInspectorTitle(const model::XdbObject* shown);
    // The canvas's multi-selection reached the inspector: the extras become
    // the model's peers, and the header counts them instead of naming one.
    void syncMultiSelection();
    // An undo/redo command retargeted the inspector (PropertyModel::retargeted):
    // jump the tree selection and the views to `obj` without touching the model.
    void retargetInspector(model::XdbObject* obj);
    void addWidget();
    void createWidgetFile();
    void importTexture();
    // The addon's sounds (MainWindow_sounds.cpp). Adding puts the audio into
    // the addon's bank on disk at once and registers the names in AddonDesc as
    // ONE undoable step, written by the next Save -- no second "Generate
    // AddonDesc" pass, no reload.
    void importSounds();                                // Edit ▸ Add Sounds…: ask for files
    void addSoundsToAddon(const QStringList& files);    // …and the panel's button and drop
    // Point the selected widget's slot at a declared sound ("" clears it); a
    // button slot goes into every variant. One undo step.
    void assignSound(sounds::Slot slot, const QString& event);
    void removeSoundFromGroup(const QString& group, const QString& name);
    void showSoundUsages(const QString& event);         // select the widgets that play it
    void deleteWidget();
    void copyWidget();      // Ctrl+C: serialize the selected widget to the clipboard
    void pasteWidget();     // Ctrl+V: deep-copy the clipboard subtree under the selection
    void duplicateWidget(); // Ctrl+D: deep-copy the selection next to itself
    void copyProperties();  // capture the selected widget's Widget-base style
    void pasteProperties(); // apply the copied style to the selected widget (undoable)
    void extractToPrototype(); // promote the selection to a prototype + leave an instance
    ValidationCounts showValidation(std::vector<validate::Issue> issues);
    void validateAddon();      // static pre-flight checks, reported to the Output log
    // The same run, then a journal applied to it in one go (the dock's Replay).
    void replayEmulator(const QByteArray& journal);
    // What Run and Replay both do once the run exists: point the canvas, the
    // tree and the inspector at the sandbox graph and lock them read-only.
    void attachCanvasToRun();
    // The canvas wears the cursor the running addon asked for (common.SetCursor):
    // looked up again only when the alias changed, after a frame or an input.
    void syncRunCursor();
    void syncRunStyles();
    // Arms or disarms a breakpoint on the script editor's current line. Works
    // with no run in progress: a person sets their breakpoints and then presses
    // Run, which is the order the debugger needs anyway -- a breakpoint in
    // top-level code has to exist before the script that carries it loads.
    void toggleBreakpoint();
    // The same, at a place named outright -- what a click in the gutter means.
    // Separate from the one above because a click and the caret are different
    // places: clicking line 42 while the caret sits on line 10 must arm 42.
    void toggleBreakpointAt(const QString& absPath, int line);
    // The text under a file's breakpoints moved, so they move with it: `was`
    // and `now` are pairs, and a 0 in `now` retires that breakpoint. The
    // condition, the logpoint and the hit count travel with the breakpoint --
    // they belong to IT, not to the line number it once had.
    void moveBreakpointsIn(const QString& absPath, const QList<int>& was, const QList<int>& now);
    // The gutter's own menu for the breakpoint on that line -- edit it, switch
    // it off, remove it -- or the offer to arm one there.
    void showGutterBreakpointMenu(const QString& absPath, int line, const QPoint& globalPos);
    // Pushes the armed lines into the editor so the gutter shows them.
    void showBreakpointsInEditor();
    // The walk from a red row of the Corpus dock into the debugger: open that
    // addon and arm a stop on the error it raised.
    void debugCorpusAddon(const QString& addonDir);
    void compareAddon();  // diff the open addon against another one, into the Diff dock
    void findUsages();    // text search for the selection's name, into the Usages dock
    void findInFiles();   // Ctrl+Shift+F: raise the Search dock, seeded with the selection
    // Run the Search dock's query and hand the results back to it: the window
    // is what knows the addon root, the editor's unsaved buffers and the
    // progress card.
    void runSearch(const io::search::Query& query, SearchPanel::Scope scope);
    // Rewrite the dock's checked matches on disk, with the confirmations that
    // editing files outside the undo stack deserves.
    void applySearchReplace(const std::vector<io::search::Match>& matches,
                            const QString& replacement, const io::search::Query& query);
    void renameWidget();  // rename + refactor the scripts' string references
    void reimportChangedTextures(); // re-convert textures whose source image changed


protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override; // persists window/dock layout

private:
    // The constructor, step by step, in the order it takes them.
    void sizeStartWindow();           // the first launch's size; AOUI_WINSIZE overrides
    void registerMacroVariables();    // the %{...} vocabulary of external tools
    void startFileWatchAndAutosave(); // the watch over the addon's files, the draft timer
    void startMcpService();           // the MCP endpoint; --mcp-serve outranks the setting
    void startPluginService();        // the editor's Lua extensions; --no-plugins
    void buildStatusBar();            // the language-server indicator and the version
    void captureFactoryLayout();      // what Reset returns to, and the per-job perspectives
    void restoreStoredLayout();       // the last session's geometry and docks, migrated
    void restorePerspective();        // which job the last session ended in
    void sayReady();                  // the first lines of the log
    void buildMenu();            // the File menu (needs the shared m_actNew/Open/Save actions)
    void buildDocks();           // dock manager, all docks, canvas, inspector, layout
    // buildDocks() section by section, in call order (MainWindow_docks.cpp).
    void buildDockManagerAndTree();
    void buildCanvasArea();
    void buildEditorPropertiesAndOutputDocks();
    void buildResourceDocks();
    void buildSearchIssuesAndCorpusDocks();
    void buildDependenciesDock();
    void buildEmulatorDock();
    void wireEmulatorSession();
    // wireEmulatorSession() in its two halves.
    void wireRunScreen(); // the run's screen and fidelity, as the canvas follows them
    void wireRunInput();  // the canvas's pointer and keyboard in Play mode, to the run
    void wireRunPointerInput();
    void afterRunInput();
    void buildReferenceApiHelpAndScriptDocks();
    void wireDebuggerAndScriptEditor();
    void arrangeDocks();
    void buildMenusAndToolbar(); // Edit/View/Tools/Help menus, main toolbar, updater, placement bar
    // buildMenusAndToolbar() section by section (MainWindow_menus.cpp).
    void buildEditViewAndRunMenusWithToolbar();
    // buildEditViewAndRunMenusWithToolbar() menu by menu. What the main
    // toolbar reuses from the menus built before it travels in ToolbarParts:
    // the toolbar shows the menus' own actions, so the two stay in step.
    struct ToolbarParts {
        QAction* undo = nullptr;
        QAction* redo = nullptr;
        QAction* xray = nullptr;
        QAction* isolate = nullptr;
        // View ▸ Resolution, in menu order: what the toolbar's combo lists,
        // and the menu action each entry stands for.
        struct ResolutionChoice {
            QString label;
            QAction* action = nullptr;
        };
        std::vector<ResolutionChoice> resolutions;
    };
    void buildEditMenu(ToolbarParts& parts);
    void addPanelMenus(QMenu& view);                                // Panels, Go to Panel
    void addCanvasViewActions(QMenu& view, ToolbarParts& parts);    // X-Ray … zoom steps
    void addCanvasAidActions(QMenu& view);                          // navigator … guides
    void addResolutionAndStateMenus(QMenu& view, ToolbarParts& parts);
    void addLanguageBackendAndThemeMenus(QMenu& view);
    void addWatchAndPerspectiveMenus(QMenu& view);
    void buildMainToolbar(const ToolbarParts& parts);
    void buildToolsMenu();
    void buildDebugToolbarHelpMenuAndPlacementBar();
    void buildLocator();         // the Ctrl+K quick-open popup and its filters
    // buildLocator() filter by filter, in the order the popup lists them.
    void addWidgetLocatorFilter();        // "w": widgets of the open addon, also without a prefix
    void addFileLocatorFilter();          // "f": the addon's files
    void addCommandLocatorFilter();       // ">": every menu action and Options page
    void addLineJumpLocatorFilter();      // "l": a line of the current script
    void addPakLocatorFilter();           // "p": the client's own archives
    void addApiLocatorFilter();           // "?": the Allods API reference
    void addScriptSymbolLocatorFilters(); // "@" the current script's outline, "s" every script
    // The rest of the sound flow (MainWindow_sounds.cpp). Declared here and
    // not among the slots above: moc reads a slot's signature, and a return
    // type built on model::XdbObject* instantiates its metatype before
    // PropertyModel.h has declared it (the trap ObjectTreePanel.h describes).
    void addSoundMenu(QMenu& menu, const model::Widget& widget); // "Sound ▸" of a right click
    // What the inspector's Ref combo may offer beyond the objects the graph
    // already references: for a widget-sound reference, one UIWidgetSound per
    // sound the addon declares (made on demand, written only if picked).
    [[nodiscard]] std::vector<model::XdbObject*> unreferencedCandidates(const QString& refType);
    void refreshSoundPanel();                           // the list, from the graph
    void showSelectionSounds(const model::XdbObject* selected); // the line above the list
    [[nodiscard]] model::UIWidgetSound* ensureWidgetSound(const QString& event,
                                                          model::FMODProject* project);
    // Raise a panel the window is opening by itself. Never CDockWidget::
    // toggleView directly: a dock the restored layout left unassigned answers
    // that with a floating window instead of a tab (see app/dock_util.h).
    void showDock(ads::CDockWidget* dock);
    // Raise a panel, or only give it back the dock area a restored layout left
    // it without — placeDock holds the one map of which panel lives beside
    // which, so both paths agree on where a panel belongs.
    enum class DockPlacement : std::uint8_t { Raise, RehomeIfUnassigned };
    void placeDock(ads::CDockWidget* dock, DockPlacement how);
    [[nodiscard]] std::vector<ads::CDockWidget*> docksInLayoutOrder() const;
    void rehomeUnassignedDocks(); // after restoreState, before the window shows
    void ensureTreePresent();     // after every restore: the Tree is never closed
    // The factory arrangement on screen and in all four perspectives, the
    // stored one forgotten. Reset and the layout migration both end here.
    void applyFactoryLayout();
    // Ask, once, whether to replace a layout stored by an older generation of
    // the factory layout (app/dock_util.h: layoutMigration).
    void offerNewLayout();
    // Build the perspectives this config file has not got yet, each from the
    // factory layout with its own panels raised.
    void seedWindowPerspectives();
    void repairCollapsedPerspective();
    // The perspective menu's checkmarks and the debugger toolbar's visibility,
    // both of which follow m_perspective and nothing else.
    void updatePerspectiveUi();
    // The run changed state and View ▸ Follow the run is on: go where that
    // state is looked at.
    void followRunPerspective();
    void rebuildExternalToolsMenu(); // Tools ▸ External Tools from QSettings
    // Tools ▸ Plugins, rebuilt whenever a plugin adds an action or is switched
    // off. The items are real QActions on the real menu bar, which is what
    // gives them a place in Ctrl+K and a rebindable shortcut for free.
    void rebuildPluginMenu();
    // Tools ▸ Macros. Rebuilt on the same signal as the plugins' menu, because
    // "Play" and "Export…" only mean anything once something has been recorded.
    void rebuildMacroMenu();
    void openOptionsAt(const QString& pageTitle); // the Options dialog, optionally on a page
    void applyOptions(); // what the Options page's Apply/OK changes in the open window
    // Move the selected widget among its siblings' Children order (the
    // stacking order when Priorities tie) — one undoable ReparentCommand.
    enum class ReorderMove : std::uint8_t { Lower, Raise, ToBack, ToFront };
    void reorderSelectedWidget(ReorderMove move);
    // Drill-in: render `w`'s subtree as the canvas root (null = the form);
    // the crumb bar above the canvas climbs back out.
    void drillTo(model::Widget* w);
    void updateCrumbBar();
    [[nodiscard]] model::Widget* formRenderRoot() const; // addon Form / root widget
    // Route an addon file to its natural viewer: .xdb selects the loaded
    // object, .lua opens in the Scripts dock (on `line` when given), anything
    // else goes to the OS.
    void openAddonFile(const QString& file, int line = 0);
    void showInspectorContextMenu(const QPoint& pos); // right-click on the property inspector
    void showApiHelpForInspector(); // F1 on an inspector row -> the API Help dock
    // Extract a .zip addon archive into a managed temp dir and open the
    // AddonDesc inside; edits stay in the temp copy until Save As.
    void openArchive(const QString& zipPath);
    // The parent for a new/pasted widget: the selected widget, else the addon's
    // Form, else the root itself (when it is a widget). May return null.
    model::Widget* targetParentWidget();
    // The loaded object whose own file is `file` (case-insensitive), or null —
    // the Usages dock's jump-to-object.
    [[nodiscard]] model::XdbObject* objectForFile(const std::filesystem::path& file) const;
    // The Reference dock's copy: bring `widget`'s file closure over from the
    // reference addon at `refRoot` and attach it under the current selection.
    void importReferenceWidget(model::Widget* widget, const std::filesystem::path& refRoot);
    // Attach a pasted/duplicated clone under `parent` through the undo stack.
    void attachClone(model::Widget* clone, model::Widget* parent);
    // Stamp a stock prototype into the addon: install its template files, point
    // a new widget at them. Palette double-click inserts under the current
    // selection; a canvas drop passes the hit widget and the drop point
    // (parent-relative), which the instance is placed at.
    void insertPrototypeWidget(const QString& type, const QString& variantName,
                               model::Widget* parentOverride = nullptr,
                               std::optional<QPointF> localPos = {});
    // Write a stock pak texture into the addon as a ready-to-use asset.
    void insertPakTexture(const QString& virtualPath, const io::TextureDims& dims);
    void loadProject(const std::filesystem::path& location, const std::filesystem::path& rootFile);
    // loadProject() phase by phase. The order is the point: what the outgoing
    // addon owns is saved and let go BEFORE the load destroys its graph, and
    // every view is detached from that graph before anything reads it again.
    void releaseOutgoingAddon(const std::filesystem::path& location);
    void detachViewsFromLostGraph();
    [[nodiscard]] int reportLoadDiagnostics(); // logs them; returns the error count
    void showFailedLoad(const std::filesystem::path& rootFile, int errors);
    void attachViewsToLoadedAddon(const std::filesystem::path& rootFile);
    void announceLoadedAddon(const std::filesystem::path& rootFile, int errors);
    // Log every diagnostic `project` appended from `firstIndex` on (call BEFORE
    // loadProject — it replaces the Project and drops them).
    void logProjectDiagnosticsFrom(const io::Project& project, std::size_t firstIndex);
    // saveTree() with its new diagnostics surfaced in the Output log; returns
    // what the pass did (files written, left alone, write errors).
    [[nodiscard]] io::SaveResult saveTreeLogged();
    // "Saved." with the numbers of `saved`, or the write-error line.
    void logSaved(const io::SaveResult& saved);
    // The refresh callback for graph commands (graph_commands.h): rebuilds the
    // views and moves the selection without clearing the undo stack.
    std::function<void(model::Widget*)> graphCommandRefresh();
    // Canvas double-click on a WidgetTextView: an overlay editor over the
    // widget's rect for its widget-local tag text (unambiguous target), else
    // the Text dock. Enter/focus-out commits, Esc cancels.
    void beginInlineTextEdit(model::WidgetTextView* tv, render::Rect rect);
    void refreshViews(); // re-sync the tree + inspector root from the document
    // Live file-watch: (re)watch the open addon's files, suppress the events our
    // own saves cause, and offer to reload when something changes on disk.
    void rewatchAddon();
    void suppressWatch(); // ignore watch events for a short window (our own writes)
    // Bring the watch, its View-menu tick and the watched paths in line with
    // the stored setting (AddonFileWatch.h) -- after start-up, the menu and the
    // Options page alike.
    void applyWatchSetting();
    void resetCanvas();  // point the canvas at the graph's widget tree + re-fit (on load)
    // Canvas guide lines are per-addon: reloaded on open, re-saved on any edit
    // (QSettings, keyed by the addon location).
    void loadGuides();
    void saveGuides();
    // The tree's class filter, kept per addon beside the guides and the
    // eye/padlock flags: which classes are worth looking at is a fact about
    // this form, not a preference that should follow to the next addon.
    void saveTreeTypeFilter();
    // The armed breakpoints of the open addon, kept between two runs of the
    // editor beside its guides and its tree flags. A breakpoint outlives the
    // session that armed it: closing the editor is not "I am done debugging".
    void loadBreakpoints();
    // The emulator dock's own state: the knobs globally, the watches and the
    // chosen fight per addon.
    void loadEmulatorState();
    void saveEmulatorState();
    // The monitor this window is on, in real pixels: what the game window of
    // an "Auto" run is measured against (EmulatorSession::setMonitorSize).
    [[nodiscard]] QSize monitorPixels() const;
    void saveBreakpoints();
    // The session of one addon: which script was open and where the caret
    // stood. Keyed beside the guides, the tree flags, the breakpoints and the
    // watches -- coming back to an addon should mean coming back to the work,
    // not to its first file.
    void loadSession();
    void saveSession();
    // Everything that lives only in memory until Ctrl+S, as rows for the
    // unsaved-changes dialog: the widget graph (no diff -- its "before" is a
    // tree of files) and the script buffer (with one).
    [[nodiscard]] std::vector<UnsavedDialog::Item> unsavedItems() const;
    // True means proceed now. Otherwise the user canceled or the write
    // will call resume once the selected changes have reached disk.
    [[nodiscard]] bool canLeave(std::function<void()> resume,
                                const std::function<void()>& aborted = {});
    void beginOpen(const std::filesystem::path& rootFile, std::function<void(bool)> done);
    enum class NewForm : std::uint8_t { None, Empty };
    void createAddon(const QString& name, const std::filesystem::path& target, NewForm form);
    void generateAndOpen(const AddonDescGenInput& in);
    void saveCopyAs(std::function<void()> done, std::function<void()> aborted);
    void updateModified();
    [[nodiscard]] bool canRunScript(std::function<void()> resume);

    // Autosave (app/autosave.h): the draft of what has not been saved yet.
    // The timer takes one, the open path offers the last one back, and a save
    // (or a decided close) throws it away -- a draft only ever means "the
    // editor went away while something was unsaved".
    void reloadAutosaveSetting();
    void takeDraft();
    void offerDraftRecovery();
    // The way back from the one destructive step autosave takes, offered in the
    // same breath as the step itself.
    void offerRestoreUndo(const DraftStore& store, int files);
    void dropDraft();

    // Refuses (and says why) when the object belongs to the game rather than
    // to the addon -- see the definition.
    [[nodiscard]] bool requireEditable(const model::XdbObject* obj);

    // The Output dock's vocabulary. A line carries how loud it is and whose
    // voice it is; the pane filters by both without reading the prose.
    using LogLevel = output::Level;
    using LogCategory = output::Category;
    void log(const QString& message, LogLevel level = LogLevel::Info,
             LogCategory category = LogCategory::Editor);
    // A line that answers something the user just did and that did nothing --
    // "select a widget first", "stop the run first". Logged like any other,
    // and also flashed over the window and held in the status bar: the Output
    // tab is one of four at the bottom, and an action that silently does
    // nothing while its explanation scrolls past elsewhere is half of what
    // "I don't know what to click" means.
    void hint(const QString& message, LogLevel level = LogLevel::Info);
    // A `path:line` candidate in a log line, as a file that exists -- absolute
    // as written, or relative to the open addon. Both output panes (the dock
    // and the emulator's console) resolve links through this one.
    [[nodiscard]] std::optional<QString> resolveOutputLink(const QString& candidate) const;
    // View ▸ Go to Panel (Alt+1…9): show and focus a panel; hide it when it
    // already has the focus.
    void goToDock(ads::CDockWidget* dock);
    // The coalesced "files changed on disk" question -- or a quiet reload,
    // when nothing is unsaved and the user asked for silence.
    void askToReloadFromDisk(const QStringList& removed);
    void showAbout();
    // What a bug report wants to know about this installation, one line each.
    [[nodiscard]] QString systemInformation() const;
    // The last profile's costs beside the functions of the script in the
    // editor (an empty layer when there is no profile, or no script).
    void showProfileCostsInEditor();

    ads::CDockManager* m_dockManager = nullptr;
    // The docks, held so the View ▸ Panels toggles and the Find action can reach
    // them after construction.
    ads::CDockWidget* m_editorDock = nullptr;
    ads::CDockWidget* m_treeDock = nullptr;
    ads::CDockWidget* m_propsDock = nullptr;
    ads::CDockWidget* m_outputDock = nullptr;
    ads::CDockWidget* m_textureDock = nullptr;
    ads::CDockWidget* m_soundDock = nullptr;
    ads::CDockWidget* m_textDock = nullptr;
    ads::CDockWidget* m_diffDock = nullptr;
    ads::CDockWidget* m_localeDock = nullptr;
    ads::CDockWidget* m_paletteDock = nullptr;
    ads::CDockWidget* m_pakDock = nullptr;
    ads::CDockWidget* m_historyDock = nullptr;
    ads::CDockWidget* m_usagesDock = nullptr;
    ads::CDockWidget* m_searchDock = nullptr;
    ads::CDockWidget* m_issuesDock = nullptr;
    ads::CDockWidget* m_dependenciesDock = nullptr;
    ads::CDockWidget* m_corpusDock = nullptr;
    ads::CDockWidget* m_referenceDock = nullptr;
    ads::CDockWidget* m_apiHelpDock = nullptr;
    ads::CDockWidget* m_scriptDock = nullptr;
    ads::CDockWidget* m_emuDock = nullptr;
    ObjectTreePanel* m_treePanel = nullptr; // filtered object tree + item/object maps
    QTreeView* m_inspector = nullptr;
    QLabel* m_propTitle = nullptr; // selected-object header above the inspector
    PropertyModel* m_propModel = nullptr;
    RenderView* m_render = nullptr;
    QScrollBar* m_canvasHScroll = nullptr; // canvas pan scrollbars (Editor dock)
    QScrollBar* m_canvasVScroll = nullptr;
    bool m_syncingCanvasScroll = false;    // guard: camera->bars vs bars->camera
    CrumbBar* m_crumbBar = nullptr;        // drill-in breadcrumb above the canvas
    model::Widget* m_drillRoot = nullptr;  // non-null while drilled into a subtree
    RulerBar* m_rulerH = nullptr;          // canvas rulers (virtual coordinates)
    RulerBar* m_rulerV = nullptr;
    QWidget* m_rulerCorner = nullptr;      // blank square where the rulers meet
    CanvasMinimap* m_minimap = nullptr;    // floating navigator over the canvas
    QAction* m_actMinimap = nullptr;       // View ▸ Navigator (follows its ×)
    SelectionSync m_selectionSync = SelectionSync::Both; // View ▸ Selection Sync
    TexturePreview* m_texturePreview = nullptr; // decoded view of the selected texture
    PakBrowserPanel* m_pakBrowser = nullptr;    // the client's own .pak resources
    SoundPlayer* m_soundPlayer = nullptr;       // the addon's sounds: list, add, assign, play
    // The UIWidgetSound made or found for an event this session ("project/
    // event" -> object). An assignment that was undone leaves its object owned
    // by the document but referenced by nothing, so the graph alone cannot find
    // it again; cleared wherever the graph is replaced.
    QHash<QString, model::UIWidgetSound*> m_widgetSounds;
    TextFileEditor* m_textEditor = nullptr;     // localized strings / format files
    InlineTextOverlay* m_inlineText = nullptr; // the editor over a canvas widget (app/InlineTextOverlay.h)
    DiffView* m_diffView = nullptr;             // Tools ▸ Compare with addon… results
    LocaleMatrix* m_localeMatrix = nullptr;     // all-locales string coverage table
    PrototypePalette* m_protoPalette = nullptr; // stock-prototype insert palette
    UsagesView* m_usagesView = nullptr;         // Edit ▸ Find Usages results
    SearchPanel* m_searchPanel = nullptr;       // Edit ▸ Find in Files (Ctrl+Shift+F)
    IssuesPanel* m_issuesPanel = nullptr;       // Tools ▸ Validate findings
    CorpusPanel* m_corpusPanel = nullptr;       // the published addons, run from here
    EmulatorPanel* m_emuPanel = nullptr;        // Emulator dock: transport, reactions, events
    EmulatorSession* m_emuSession = nullptr;    // the run itself (null-safe when idle)
    InfoBar* m_infoBar = nullptr;               // non-modal notification strip
    StatesStrip* m_statesStrip = nullptr;       // button-states filmstrip under the canvas
    bool m_closeSaved = false;
    ProgressToast* m_progress = nullptr;        // bottom-right long-operation card
    // View ▸ Button State actions, kept so the filmstrip can sync the checkmark.
    std::vector<std::pair<QAction*, render::ButtonStateSel>> m_stateActions;
    ReferencePanel* m_referencePanel = nullptr; // a second addon, read-only
    ApiHelpPanel* m_apiHelp = nullptr;          // embedded Allods API docs viewer
    ScriptEditor* m_scriptEditor = nullptr;     // in-app Lua editor (Scripts dock)
    LocatorPopup* m_locator = nullptr;          // Ctrl+K quick-open popup
    update::UpdateChecker* m_updater = nullptr;
    QAction* m_applyUpdateAction = nullptr; // "Restart to update", enabled when staged
    OutputPane* m_output = nullptr;         // the Output dock: the log itself
    // Whether a run was active at the last state change, so the log can tell
    // a run STARTING (dim what came before) from any other transition.
    bool m_emuRunActive = false;
    // The alias the canvas last put on (syncRunCursor); empty = the editor's own.
    QString m_runCursorAlias;
    std::size_t m_runStyleRevision = 0;

    // File/Edit actions shared between the menus and the main toolbar.
    QAction* m_actNew = nullptr;
    QAction* m_actOpen = nullptr;
    QAction* m_actSave = nullptr;
    QAction* m_actAddWidget = nullptr;
    // What the Edit menu offers for one widget, in menu order, a null standing
    // for a separator -- the same actions, not copies, so the right-click menu
    // of the tree and of the canvas shows the same shortcuts and is switched
    // off by the same rules.
    // The Editor tab's two pages (app/StartPage.h says why there are two).
    static constexpr int kStartPage = 0;
    static constexpr int kCanvasPage = 1;
    QStackedWidget* m_editorPages = nullptr;
    StartPage* m_startPage = nullptr;
    QList<QAction*> m_widgetMenuActions;
    // The two of them that also make sense with no widget under the cursor.
    QAction* m_actPasteWidget = nullptr;
    QAction* m_actFindUsages = nullptr;
    // The undo stack's own actions, disabled for the length of a run.
    QAction* m_actUndo = nullptr;
    QAction* m_actRedo = nullptr;
    // Emulator transport, shared between the Emulator menu and the dock's bar.
    QAction* m_actEmuStart = nullptr;
    QAction* m_actEmuStop = nullptr;
    QAction* m_actEmuPause = nullptr;
    QAction* m_actEmuStepFrame = nullptr;
    QAction* m_actEmuStepSecond = nullptr;
    // The debugger's transport. Enabled only while a run is stopped inside Lua
    // -- there is nothing to answer otherwise -- except the breakpoint toggle,
    // which is about the editor's text and works with no run at all.
    QAction* m_actDebugToggle = nullptr;
    QAction* m_actDebugContinue = nullptr;
    QAction* m_actDebugStepInto = nullptr;
    QAction* m_actDebugStepOver = nullptr;
    QAction* m_actDebugStepOut = nullptr;
    QAction* m_actDebugRunTo = nullptr;        // to the caret's line of the open script
    QAction* m_actDebugStepOutFrame = nullptr; // out of the frame the dock shows
    // The style brush: checked = the NEXT selection receives the copied
    // widget style (one shot). The source guards against self-application.
    QAction* m_formatPainter = nullptr;
    model::Widget* m_brushSource = nullptr;
    RecentFiles* m_recent = nullptr; // File ▸ Open Recent (app/RecentFiles.h)
    QMenu* m_externalMenu = nullptr; // Tools ▸ External Tools (user commands)
    QMenu* m_pluginMenu = nullptr;   // Tools ▸ Plugins (what the Lua extensions added)
    QMenu* m_macroMenu = nullptr;    // Tools ▸ Macros (record, play, keep)

    // Placement quick-toolbar (Align + Sizing + Pos/Size/HighPos per axis) for the
    // selected widget; owns its own controls and emits placementCommitted.
    PlacementToolbar* m_placementBar = nullptr;

    // The open addon's object graph + widget clipboard: owns the io::Project, its
    // root, in-editor-created objects and any archive extraction dir.
    AddonDocument* m_doc = nullptr;
    // The MCP endpoint an agent talks to. Built after the docks (it drives the
    // run through m_emuSession); silent until the settings turn it on.
    McpService* m_mcp = nullptr;
    PluginService* m_plugins = nullptr;
    // Live file-watch over the open addon (app/AddonFileWatch.h); what to do
    // about a change it reports is askToReloadFromDisk.
    AddonFileWatch* m_fileWatch = nullptr;
    QAction* m_watchAction = nullptr; // View ▸ Auto-reload; built before the watch
    // Autosave: the tick, and the guard that keeps a draft the user is being
    // asked about from being overwritten by the answer's own reload.
    QTimer* m_autosaveTimer = nullptr;
    bool m_restoringDraft = false;
    OutputLog* m_log = nullptr; // what reaches the Output dock (app/OutputLog.h)

    // Addon-scoped %{...} variables for external tools and friends.
    MacroExpander m_macros;

    // The factory window/dock layout (captured before the session restore),
    // re-applied by View ▸ Reset window layout.
    bool m_firstShow = true;
    QByteArray m_defaultWindowState;
    QByteArray m_defaultDockState;

    // The job the window is arranged for, and whether a run may change it.
    Perspective m_perspective = Perspective::Editing;
    bool m_perspectiveFollow = true;
    std::vector<std::pair<QAction*, Perspective>> m_perspectiveActions;
    // The debugger's transport as a toolbar, shown in the Stopped perspective
    // only: at a breakpoint the six commands are what the hands reach for, and
    // every other minute they are six buttons nobody can press.
    QToolBar* m_debugBar = nullptr;
    QLabel* m_debugWhereBar = nullptr;
};

} // namespace aoui::app
