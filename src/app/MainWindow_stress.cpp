// MainWindow, часть «отладочные и скриншотные хуки» (AOUI_*): dockStress /
// zoomStress / walkTreeSelection / insertPrototypeStress / editStress /
// hoverWidget / emulateFrames — стресс-прогоны и детерминированные кадры
// эмулятора для headless-запусков.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <DockManager.h>
#include <DockWidget.h>

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QCursor>
#include <QDataStream>
#include <QDebug>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QUndoStack>
#include <lua.hpp>

#include "ads_globals.h"
#include "app/AddonDocument.h"
#include "app/AddonFileWatch.h"
#include "app/CodeEdit.h"
#include "app/CorpusPanel.h"
#include "app/Dialogs.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/FindBar.h"
#include "app/IssuesPanel.h"
#include "app/MainWindow.h"
#include "app/McpService.h"
#include "app/ObjectTreePanel.h"
#include "app/PinnedValue.h"
#include "app/PluginService.h"
#include "app/PropertyModel.h"
#include "app/RecentFiles.h"
#include "app/RenderView.h"
#include "app/ScriptEditor.h"
#include "app/SettingsDialog.h"
#include "app/SoundPlayer.h"
#include "app/addon_sounds.h"
#include "app/autosave.h"
#include "app/demo_scenes.h"
#include "app/dock_util.h"
#include "app/graph_commands.h"
#include "app/path_util.h"
#include "app/perspectives.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/combat_script.h"
#include "emu/corpus_baseline.h"
#include "emu/debugger.h"
#include "emu/dnd.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"
#include "emu/widget_registry.h"
#include "io/bank_reader.h"
#include "io/lua_text.h"
#include "io/project.h"
#include "io/prototypes.h"
#include "io/sound_import.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "plugin/command_registry.h"
#include "plugin/macro.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_scan.h"
#include "plugin/plugin_spec.h"
#include "render/layout.h"

namespace aoui::app {

namespace fs = std::filesystem;

// How long the MCP self-test pumps the event loop for one exchange. Generous
// because it is a loopback socket answered by the same thread that is doing
// the pumping: the number bounds a hang, it does not measure anything.
constexpr qint64 kMcpPatienceMs = 5000;
// How long after asking debug_wait the self-test ends the run under it.
constexpr std::chrono::milliseconds kMcpStopAfter{400};

// How long the corpus self-test waits for one addon to be run by a subprocess.
// A real emulator run of a published addon takes about a second here; the
// number bounds a hang, it does not measure anything.
constexpr std::chrono::milliseconds kCorpusPatience{90000};

void MainWindow::dockStress(int cycles) {
    auto* editor = m_dockManager->findDockWidget(QStringLiteral("dock_editor"));
    auto* texture = m_dockManager->findDockWidget(QStringLiteral("dock_texture"));
    if (editor == nullptr || texture == nullptr) {
        log(QStringLiteral("dockStress: docks not found"));
        return;
    }
    const auto pump = [] {
        for (int i = 0; i < 5; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    for (int i = 0; i < cycles; ++i) {
        texture->setAsCurrentTab(); // hides the QRhiWidget behind the Texture tab
        pump();
        m_render->update();
        pump();
        editor->setAsCurrentTab();
        pump();
        editor->setFloating(); // reparent into a floating window (new QRhi)
        pump();
        m_render->update();
        pump();
        // Re-dock next to the texture dock (reparent back to the main window).
        m_dockManager->addDockWidget(ads::CenterDockWidgetArea, editor,
                                     texture->dockAreaWidget());
        pump();
        editor->setAsCurrentTab();
        pump();
        m_render->update();
        pump();
    }
    log(QStringLiteral("dockStress: %1 cycle(s) survived").arg(cycles));
}

void MainWindow::zoomStress(int steps) {
    const auto pump = [] {
        for (int i = 0; i < 3; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    for (int i = 0; i < steps; ++i) {
        // Sweep in and out so the glyph textures re-rasterize at many sizes.
        m_render->zoomBy(i % 20 < 10 ? 1.15f : 1.0f / 1.15f);
        pump();
    }
    log(QStringLiteral("zoomStress: %1 step(s) survived").arg(steps));
}

void MainWindow::walkTreeSelection() {
    const int count = m_treePanel->walkAll(); // selects every node -> onObjectSelected -> all docks
    log(tr("walk: selected %1 tree node(s)").arg(count));
}

bool MainWindow::insertPrototypeStress() {
    if (!m_doc->isOpen()) {
        log(tr("insertProto: no addon open."));
        return false;
    }
    // Give the tree a live selection so the reload inside insertPrototypeWidget
    // invalidates a pointer the selection model still holds — the exact setup of
    // the field crash (selecting a prototype-derived widget, then inserting).
    m_treePanel->select(m_doc->root());
    for (const QString& type : io::PrototypeCatalog::instance().types()) {
        const QList<io::PrototypeVariant>* variants =
            io::PrototypeCatalog::instance().variantsFor(type);
        if (variants == nullptr)
            continue;
        for (const io::PrototypeVariant& v : *variants)
            if (v.isTemplate()) {
                log(tr("insertProto: stamping %1 / %2").arg(type, v.name));
                insertPrototypeWidget(type, v.name);
                return true;
            }
    }
    log(tr("insertProto: catalog ships no template."));
    return false;
}

bool MainWindow::editStress() {
    if (!m_doc->isOpen()) {
        log(tr("editStress: no addon open."));
        return false;
    }
    model::Widget* parent = targetParentWidget();
    if (parent == nullptr) {
        log(tr("editStress: no parent widget."));
        return false;
    }
    QUndoStack* stack = m_propModel->undoStack();

    const auto added = m_doc->quickAddWidget("WidgetPanel");
    if (!added) {
        log(added.error(), LogLevel::Error);
        return false;
    }
    const std::size_t before = parent->Children.size();
    stack->push(new AttachWidgetCommand(*added, parent, graphCommandRefresh()));
    m_treePanel->select(*added);
    stack->push(new DetachWidgetCommand(*added, parent, graphCommandRefresh()));
    stack->undo(); // delete
    stack->undo(); // add
    stack->redo(); // add again
    const bool attached = parent->Children.size() == before + 1;
    saveAddon();
    std::error_code ec;
    const bool onDisk = fs::exists((*added)->fullPath(), ec);
    const bool clean = stack->isClean();

    // Phase 2: the undo history must survive a REAL selection change. Edit the
    // added widget's Name, select the parent through the tree (the full
    // onObjectSelected path), undo — the edit reverts and the inspector jumps
    // back to the edited widget.
    bool retarget = false;
    m_treePanel->select(*added);
    QModelIndex nameIdx;
    for (int r = 0; r < m_propModel->rowCount({}); ++r)
        if (m_propModel->data(m_propModel->index(r, 0, {}), Qt::DisplayRole).toString() ==
            QStringLiteral("Name")) {
            nameIdx = m_propModel->index(r, 1, {});
            break;
        }
    if (nameIdx.isValid()) {
        const std::string oldName = (*added)->Name;
        m_propModel->setData(nameIdx, QStringLiteral("StressRenamed"), Qt::EditRole);
        m_treePanel->select(parent); // the selection change must keep the stack
        const bool kept = stack->canUndo();
        stack->undo();
        retarget = kept && (*added)->Name == oldName &&
                   m_treePanel->currentObject() == *added && stack->canRedo();
    }

    log(tr("editStress: attached=%1 onDisk=%2 clean=%3 retarget=%4")
            .arg(int{attached})
            .arg(int{onDisk})
            .arg(int{clean})
            .arg(int{retarget}));
    return attached && onDisk && clean && retarget;
}

// AOUI_EDITGUARD=1: prove that a structural edit cannot reach the run's graph.
//
// The tree stays clickable while something runs, on purpose -- the eye and the
// padlock are useful then -- and during a run it shows the SANDBOX. So every
// structural action in the Object menu is one keystroke away from a widget the
// run owns, and the sandbox dies at Stop. A command recorded against it
// snapshots a Children vector that scripts are still changing, and undoing it
// afterwards restores a pre-run list over whatever they made since; the widget
// files an Insert would write are worse still, because those outlive everything.
//
// A window, not a suite: the actions live on MainWindow, and it is the wiring
// between the tree, the canvas and the undo stack that was wrong.
bool MainWindow::editDuringRunIsRefused() {
    if (!m_doc->isOpen()) {
        log(tr("EditGuard: no addon open."), LogLevel::Error);
        return false;
    }
    // Two duplicates of the same original must remain independently
    // addressable, and all three unsaved commands must outlive the run.
    model::Widget* const parent = targetParentWidget();
    if (!parent)
        return false;
    const auto added = m_doc->quickAddWidget("WidgetPanel");
    if (!added)
        return false;
    const auto initial = parent->Children.size();
    QUndoStack* const stack = m_propModel->undoStack();
    stack->push(new AttachWidgetCommand(*added, parent, graphCommandRefresh()));
    duplicateWidget();
    const auto* first = dynamic_cast<const model::Widget*>(m_treePanel->currentObject());
    m_treePanel->select(*added);
    duplicateWidget();
    const auto* second = dynamic_cast<const model::Widget*>(m_treePanel->currentObject());
    if (!first || !second || first->Name != (*added)->Name + "_copy" ||
        second->Name != (*added)->Name + "_copy2" || parent->Children.size() != initial + 3) {
        log(QStringLiteral("EditGuard: duplicate names collided."), LogLevel::Error);
        return false;
    }
    const int before = stack->count();
    startEmulator();
    const emu::AddonRuntime* const run = m_emuSession->runtime();
    if (!m_emuSession->active() || run == nullptr) {
        log(tr("EditGuard: the run did not start."), LogLevel::Error);
        return false;
    }
    const model::Widget* const form = run->sandboxForm();
    // childrenOf, not Children: a widget's children can come from its prototype,
    // and the raw vector is not the tree the canvas and GetChildChecked see.
    const std::vector<model::Widget*> children =
        form != nullptr ? emu::WidgetRegistry::childrenOf(*form) : std::vector<model::Widget*>{};
    model::Widget* const victim = children.empty() ? nullptr : children.front();
    if (victim == nullptr) {
        log(tr("EditGuard: the run's form has no child to aim at."), LogLevel::Error);
        stopEmulator();
        return false;
    }

    m_treePanel->select(victim);
    // Exactly what a person can reach: Ctrl+] , Delete, and the style brush.
    reorderSelectedWidget(ReorderMove::Raise);
    deleteWidget();
    if (m_doc->hasPropertyClipboard())
        onObjectSelected(victim);
    const int after = stack->count();
    const bool refused = after == before && !m_historyDock->isEnabled() &&
                         !m_actUndo->isEnabled() &&
                         m_propModel->editPolicy() == PropertyModel::EditPolicy::ReadOnly;
    stopEmulator();
    const bool retained = stack->count() == before && !stack->isClean() && stack->canUndo() &&
                          m_historyDock->isEnabled() && m_actUndo->isEnabled() &&
                          m_propModel->editPolicy() == PropertyModel::EditPolicy::Editable;
    stack->undo();
    const bool undone = parent->Children.size() == initial + 2;
    stack->redo();
    const bool redone = parent->Children.size() == initial + 3;
    stack->setIndex(0);
    if (!retained || !undone || !redone || !stack->isClean() ||
        parent->Children.size() != initial) {
        log(QStringLiteral("EditGuard: run lost the unsaved history."), LogLevel::Error);
        return false;
    }
    log(refused ? tr("EditGuard: the run's graph refused %1 edit(s).").arg(3)
                : tr("EditGuard: %1 command(s) were recorded against the run's graph.")
                      .arg(after - before),
        refused ? LogLevel::Info : LogLevel::Error);
    return refused;
}

// AOUI_RUNCURSOR=client|system: the cursor a running addon asks for (common.SetCursor) is
// the one the canvas wears -- in Play, and only there. What LibDnD does on a
// pick is ask for "drag"; editing, and a stopped run, show the editor's own
// pointer again.
//
// A window, not a suite: the alias lives in the run, the cursor file in the
// game's resources, and it is MainWindow that carries one to the other.
bool MainWindow::runCursorIsWornInPlayOnly() {
    // AOUI_RUNCURSOR=client|system names what "drag" must turn out to be: the
    // client's own Drag.cur (a bitmap from the game's resources), or the
    // system's closed hand when there is no game. The CALLER says so -- asking
    // the run which one it made would accept whichever it made.
    const QByteArray expect = qgetenv("AOUI_RUNCURSOR");
    const std::optional<Qt::CursorShape> wanted =
        expect == "client"   ? std::optional{Qt::BitmapCursor}
        : expect == "system" ? std::optional{Qt::ClosedHandCursor}
                             : std::nullopt;
    if (!wanted.has_value()) {
        log(tr("RunCursor: AOUI_RUNCURSOR must say client or system."), LogLevel::Error);
        return false;
    }
    if (!m_doc->isOpen()) {
        log(tr("RunCursor: no addon open."), LogLevel::Error);
        return false;
    }
    // Two instances of the demo give the test independent VMs and cursors
    // without depending on a second addon or on a player-installed font/icon.
    const auto peers = m_emuPanel->peers();
    const auto savedClip = m_emuSession->clipFidelity();
    m_emuPanel->setPeers({io::toQString(m_doc->root()->fullPath())});
    m_emuSession->setClipFidelity(EmulatorSession::ClipFidelity::AsTheGameDoes);
    startEmulator();
    m_emuPanel->setPeers(peers);
    if (!m_emuSession->active() || m_emuSession->memberCount() != 2) {
        log(tr("RunCursor: the run did not start."), LogLevel::Error);
        stopEmulator();
        m_emuSession->setClipFidelity(savedClip);
        return false;
    }
    m_emuSession->pause();
    using Clip = render::LayoutOptions::ClipPolicy;
    const bool initialClip = m_render->clipPolicy() == Clip::Documented;
    m_emuSession->setClipFidelity(EmulatorSession::ClipFidelity::AsDeclared);
    // Two cursors are the same cursor when they draw the same: one shape, and --
    // for the client's own files, which are all BitmapCursor -- one picture
    // with one hotspot. The shape alone cannot tell Drag.cur from Default.cur.
    const auto same = [](const QCursor& a, const QCursor& b) {
        return a.shape() == b.shape() &&
               (a.shape() != Qt::BitmapCursor ||
                (a.pixmap().cacheKey() == b.pixmap().cacheKey() && a.hotSpot() == b.hotSpot()));
    };
    m_emuSession->evaluate(QStringLiteral("common.SetCursor('drag')"));
    const QCursor dragged = m_render->cursor();
    const std::optional<QCursor> meant = m_emuSession->runCursor();
    const bool wornInPlay = m_render->testAttribute(Qt::WA_SetCursor) && meant.has_value() &&
                            same(dragged, *meant) && dragged.shape() == *wanted;
    m_emuSession->evaluate(QStringLiteral("common.SetCursor('default')"));
    const bool backToDefault =
        m_render->testAttribute(Qt::WA_SetCursor) && !same(m_render->cursor(), dragged);
    const auto startDrag = [](emu::AddonRuntime& run) {
        const auto error = run.evaluate(QStringLiteral(R"lua(
            local source = mainForm:GetChildChecked('DemoButton', true)
            source:DNDRegisterGeneric(false)
            common.RegisterEventHandler(function() source:DNDConfirmPickAttempt() end,
                                        'EVENT_DND_PICK_ATTEMPT')
        )lua"));
        const auto registrations = run.dnd().registrations();
        if (error || registrations.size() != 1 || registrations.front().widget == nullptr)
            return false;
        const auto& source = *registrations.front().widget;
        const auto rect = run.layout().rectOf(source);
        if (!rect)
            return false;
        const auto point = render::centreOf(*rect);
        // The DnD pick depends on the registration, independently of any click reaction.
        static_cast<void>(run.press(point.x, point.y));
        return run.dnd().stateOf(source) == emu::DndState::Dragging;
    };
    const QCursor primary = m_render->cursor();
    auto* const primaryRun = m_emuSession->runtime();
    const bool primaryDragged = primaryRun != nullptr && startDrag(*primaryRun);
    m_emuSession->showMember(1);
    const bool memberDragCancelled = primaryDragged && !primaryRun->dnd().dragging();
    const bool peerClip = m_render->clipPolicy() == Clip::Declared;
    m_emuSession->evaluate(QStringLiteral("common.SetCursor('drag')"));
    m_emuSession->showMember(0);
    const bool primaryCursor = same(m_render->cursor(), primary);
    m_emuSession->showMember(1);
    const bool peerCursor = same(m_render->cursor(), dragged);
    auto* const peerRun = m_emuSession->runtime();
    const bool peerDragged = peerRun != nullptr && startDrag(*peerRun);
    m_render->setInputMode(RenderView::InputMode::Edit);
    const bool playDragCancelled = peerDragged && !peerRun->dnd().dragging();
    const bool droppedWhenEditing = !m_render->testAttribute(Qt::WA_SetCursor);
    m_render->setInputMode(RenderView::InputMode::Play);
    const bool wornAgain = m_render->testAttribute(Qt::WA_SetCursor);
    stopEmulator();
    m_emuSession->setClipFidelity(savedClip);
    const bool droppedWhenStopped = !m_render->testAttribute(Qt::WA_SetCursor);
    const bool ok = wornInPlay && backToDefault && initialClip && peerClip && primaryCursor &&
                    peerCursor && droppedWhenEditing && wornAgain && droppedWhenStopped &&
                    memberDragCancelled && playDragCancelled;
    if (!memberDragCancelled || !playDragCancelled)
        log(tr("RunCursor Drag: cancelled on member switch %1, cancelled on leaving Play %2")
                .arg(int{memberDragCancelled})
                .arg(int{playDragCancelled}),
            LogLevel::Error);
    log(tr("RunCursor: worn in Play %1 (%2), back to default %3, dropped when editing %4, worn "
           "again %5, dropped when stopped %6%7")
            .arg(int{wornInPlay})
            .arg(dragged.shape() == Qt::BitmapCursor ? tr("the client's own")
                                                     : tr("a system shape"))
            .arg(int{backToDefault})
            .arg(int{droppedWhenEditing})
            .arg(int{wornAgain})
            .arg(int{droppedWhenStopped})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_GOTOPANEL=1: the Alt+digit panel keys, end to end.
//
// A window, not a suite, for the same reason as the edit guard: the actions
// hang off the menu bar, and what can go wrong is the wiring -- a key bound
// twice fires nowhere (Qt refuses an ambiguous shortcut outright), and a
// "go to" that hides a panel tabbed behind another is the bug the plain
// toggle action has.
bool MainWindow::goToPanelCycles() {
    QSet<QString> shortcuts;
    for (const QAction* const action : menuBar()->findChildren<QAction*>()) {
        const QString key = action->shortcut().toString();
        constexpr qsizetype kAltDigitLength = 5; // "Alt+1"
        if (key.startsWith(QStringLiteral("Alt+")) && key.size() == kAltDigitLength &&
            key.back().isDigit())
            shortcuts.insert(key);
    }
    constexpr int kNumberedPanels = 9;
    ads::CDockWidget* const dock = m_outputDock;
    dock->toggleView(false);
    goToDock(dock); // hidden → shown and focused
    const bool shown = !dock->isClosed() && dock->isCurrentTab();
    const QWidget* const focus = dock->widget()->window()->focusWidget();
    const bool focused = focus != nullptr && dock->widget()->isAncestorOf(focus);
    goToDock(dock); // focused → hidden
    const bool hidden = dock->isClosed();
    const bool ok = shortcuts.size() == kNumberedPanels && shown && focused && hidden;
    log(tr("GoToPanel: shortcuts %1/%2, shown %3, focused %4, hidden %5%6")
            .arg(shortcuts.size())
            .arg(kNumberedPanels)
            .arg(int{shown})
            .arg(int{focused})
            .arg(int{hidden})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_PERSPECTIVES=1: the per-job layouts, in the window they are for.
//
// A window, not a suite, for what a three-dock fixture cannot reach: nineteen
// docks, a stored layout that is as old as the config file it came from, and a
// toolbar whose visibility is the only thing that says which job is on. The
// invariant that matters most is the one dock_util.h is about -- after all this
// restoring, no panel may be left belonging to nowhere, or the next thing to
// show it gets an undecorated floating window instead of a tab.
bool MainWindow::perspectivesArrangeTheWindow() {
    const QStringList names = m_dockManager->perspectiveNames();
    bool allFour = true;
    for (const Perspective which : kPerspectives)
        allFour = allFour && names.contains(QString(perspectiveKey(which)));

    // A panel of this job's own, opened by hand, before going anywhere.
    setPerspective(Perspective::Editing);
    showDock(m_usagesDock);

    // The column widths are part of the saved job, too. The factory
    // overlays left and right panels around a wider editor. A zero-sized
    // seed restores with the opposite proportions.
    const auto editorHasRoom = [this] {
        const QList<int> widths = m_dockManager->splitterSizes(m_treeDock->dockAreaWidget());
        return widths.size() == 3 && widths.at(1) > widths.first() && widths.at(1) > widths.last();
    };
    setPerspective(Perspective::Running);
    const bool runningHasRoom = editorHasRoom();

    // A user-chosen asymmetric layout must survive. Then reproduce the
    // exact split 0.50.2 left in a profile after the first F5 at 150%.
    auto* const treeArea = m_treeDock->dockAreaWidget();
    m_dockManager->setSplitterSizes(treeArea, {280, 60, 932});
    const QList<int> custom = m_dockManager->splitterSizes(treeArea);
    repairCollapsedPerspective();
    const bool customKept = custom == m_dockManager->splitterSizes(treeArea);
    m_dockManager->setSplitterSizes(treeArea, {606, 60, 606});
    m_dockManager->setSplitterSizes(m_editorDock->dockAreaWidget(), {354, 354});
    repairCollapsedPerspective();
    const bool recovered = editorHasRoom();

    setPerspective(Perspective::Stopped);
    const bool stoppedHasRoom = editorHasRoom();
    const bool debugBarShown = m_debugBar != nullptr && m_debugBar->isVisibleTo(this);
    const bool stoppedOpensTheStack = !m_emuDock->isClosed() && !m_scriptDock->isClosed();

    setPerspective(Perspective::Profile);
    const bool profileHasRoom = editorHasRoom();
    const bool debugBarHidden = m_debugBar != nullptr && !m_debugBar->isVisibleTo(this);
    const bool profileOpensTheTable = !m_emuDock->isClosed();

    setPerspective(Perspective::Editing);
    const bool keptTheHandmadeOne = !m_usagesDock->isClosed();

    // Nothing was stranded on the way -- the whole point of re-homing after
    // every switch.
    int homeless = 0;
    for (const ads::CDockWidget* const dock : docksInLayoutOrder())
        if (dock != nullptr && dock->dockAreaWidget() == nullptr)
            ++homeless;

    const bool room = runningHasRoom && stoppedHasRoom && profileHasRoom && editorHasRoom() &&
                      customKept && recovered;
    if (!room)
        log(QStringLiteral("Perspectives: running %1, stopped %2, profile %3, editing %4, "
                           "custom %5, repaired %6")
                .arg(int{runningHasRoom})
                .arg(int{stoppedHasRoom})
                .arg(int{profileHasRoom})
                .arg(int{editorHasRoom()})
                .arg(int{customKept})
                .arg(int{recovered}),
            LogLevel::Error);
    const bool ok = allFour && room && debugBarShown && stoppedOpensTheStack && debugBarHidden &&
                    profileOpensTheTable && keptTheHandmadeOne && homeless == 0;
    log(tr("Perspectives: four %1, debugger bar on %2 off %3, stopped %4, profile %5, "
           "kept %6, homeless %7%8")
            .arg(int{allFour})
            .arg(int{debugBarShown})
            .arg(int{debugBarHidden})
            .arg(int{stoppedOpensTheStack})
            .arg(int{profileOpensTheTable})
            .arg(int{keptTheHandmadeOne})
            .arg(homeless)
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_LAYOUT=1: the Tree is always there.
//
// A window, because the claim is about this window's twenty docks and four
// stored layouts: the Tree has its column to itself in the factory layout,
// the key that toggles every other panel only ever brings this one forward, a
// layout that recorded it closed does not keep it closed, and no perspective
// loses it. The bottom strip opens on four tabs, and every panel -- open or
// not -- is under View ▸ Panels.
bool MainWindow::layoutKeepsTheTree() {
    applyFactoryLayout();
    const ads::CDockAreaWidget* const treeArea = m_treeDock->dockAreaWidget();
    const bool alone = treeArea != nullptr && treeArea->dockWidgetsCount() == 1;
    const bool permanent = isDockPermanent(*m_treeDock);

    int bottomOpen = 0;
    if (const ads::CDockAreaWidget* const strip = m_outputDock->dockAreaWidget())
        bottomOpen = static_cast<int>(strip->openedDockWidgets().size());
    constexpr int kBottomTabs = 4; // Output, Problems, Emulator, Sounds

    // Alt+1 twice, with the keyboard in the tree: shown both times.
    goToDock(m_treeDock);
    goToDock(m_treeDock);
    const bool keyKeepsIt = !m_treeDock->isClosed();

    // A layout from a version in which the Tree could be closed.
    m_treeDock->toggleView(false);
    const QByteArray closedTree = m_dockManager->saveState();
    m_dockManager->restoreState(closedTree);
    rehomeUnassignedDocks();
    ensureTreePresent();
    const bool reopened = !m_treeDock->isClosed();

    bool everyJobHasIt = true;
    for (const Perspective which : kPerspectives) {
        setPerspective(which);
        everyJobHasIt = everyJobHasIt && !m_treeDock->isClosed();
    }
    setPerspective(Perspective::Editing);

    // View ▸ Panels names every dock there is.
    int listed = 0;
    const std::vector<ads::CDockWidget*> docks = docksInLayoutOrder();
    for (const QMenu* const menu : menuBar()->findChildren<QMenu*>()) {
        int here = 0;
        for (const QAction* const action : menu->actions())
            here += static_cast<int>(std::ranges::count_if(
                docks, [action](const ads::CDockWidget* dock) {
                    return action == dock->toggleViewAction() ||
                           (isDockPermanent(*dock) && action->text() == dock->windowTitle());
                }));
        listed = std::max(listed, here);
    }
    const int total = static_cast<int>(docks.size());

    const bool fullTabs =
        ads::CDockManager::testConfigFlag(ads::CDockManager::DisableTabTextEliding) &&
        ads::CDockManager::testConfigFlag(ads::CDockManager::DockAreaHasTabsMenuButton);
    const bool ok = alone && permanent && fullTabs && bottomOpen == kBottomTabs && keyKeepsIt &&
                    reopened && everyJobHasIt && listed == total;
    log(tr("Layout: tree alone %1, permanent %2, bottom tabs %3/%4, key keeps it %5, "
           "reopened %6, in every job %7, panels listed %8/%9%10")
            .arg(int{alone})
            .arg(int{permanent})
            .arg(bottomOpen)
            .arg(kBottomTabs)
            .arg(int{keyKeepsIt})
            .arg(int{reopened})
            .arg(int{everyJobHasIt})
            .arg(listed)
            .arg(total)
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

namespace {

// A quarter of a second of one tone as a 16-bit mono WAV: the smallest thing
// the sound importer will take for a sound.
[[nodiscard]] bool writeToneWav(const QString& path, double frequency) {
    constexpr int kRate = 22050;
    constexpr int kFrames = kRate / 4;
    constexpr double kAmplitude = 12000.0;
    constexpr quint16 kPcm = 1;
    constexpr quint16 kMono = 1;
    constexpr quint16 kBitsPerSample = 16;
    constexpr quint16 kBytesPerFrame = kBitsPerSample / 8;
    constexpr quint32 kFormatChunkSize = 16;
    constexpr quint32 kHeaderAfterRiffSize = 36; // "WAVE" + the fmt chunk + the data header
    const quint32 dataSize = static_cast<quint32>(kFrames) * kBytesPerFrame;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << (kHeaderAfterRiffSize + dataSize);
    out.writeRawData("WAVEfmt ", 8);
    out << kFormatChunkSize << kPcm << kMono << static_cast<quint32>(kRate)
        << static_cast<quint32>(kRate * kBytesPerFrame) << kBytesPerFrame << kBitsPerSample;
    out.writeRawData("data", 4);
    out << dataSize;
    for (int i = 0; i < kFrames; ++i)
        out << static_cast<qint16>(std::sin(2.0 * std::numbers::pi * frequency * i / kRate) *
                                   kAmplitude);
    return out.status() == QDataStream::Ok;
}

} // namespace

// AOUI_SOUNDS=1 (+ AOUI_DEMO): a sound, from a file on disk to a button that
// plays it.
//
// A window and not a suite because every step crosses something a suite stubs
// out: the importer writes a bank into a real addon folder, the registration
// goes onto the document's own undo stack, the Sounds dock is refilled by the
// window from the graph, and the proof at the end is the addon loaded back
// from the files a Save wrote. This is the path the user feedback was about --
// "try adding a sound to any addon" -- so it is held end to end, not in parts.
bool MainWindow::soundsGoFromFileToButton() {
    const auto failed = [this](const QString& why) {
        log(tr("Sounds: %1 — FAILED").arg(why), LogLevel::Error);
        return false;
    };
    auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr || !m_doc->isOpen())
        return failed(QStringLiteral("no addon to work on"));
    // The demo addon is this test's own and is rebuilt on every start, but its
    // folder is not emptied: a bank left by the previous run would turn "add"
    // into "append to what is there".
    const fs::path soundsDir = soundsDirOf(addon->directory);
    std::error_code swept;
    fs::remove_all(soundsDir, swept);

    const QTemporaryDir sources;
    // A Cyrillic file name on purpose: the game loads sounds by ASCII name, and
    // the transliteration is part of what "no names typed by hand" has to cover.
    const QString firstWav = sources.filePath(QStringLiteral("Щелчок.wav"));
    const QString secondWav = sources.filePath(QStringLiteral("beep.wav"));
    constexpr double kFirstTone = 880.0;
    constexpr double kSecondTone = 440.0;
    if (!sources.isValid() || !writeToneWav(firstWav, kFirstTone) ||
        !writeToneWav(secondWav, kSecondTone))
        return failed(QStringLiteral("cannot write the source files"));
    const QString project = io::safeSampleName(QString::fromStdString(addon->Name));
    const QString sample = io::safeSampleName(QStringLiteral("Щелчок"));
    const QString event = QStringLiteral("%1/%2").arg(project, sample);
    const QString bank = io::toQString(soundsDir / (project.toStdString() + ".bsb"));

    // 1. One call: the bank on disk, the group in AddonDesc, the row in the dock.
    addSoundsToAddon({firstWav});
    const bool listed = m_soundPlayer->listedEvents() == QStringList{event};
    const bool registered = addon->soundsGroups.size() == 1 &&
                            dynamic_cast<model::UIRelatedSounds*>(
                                addon->soundsGroups.front().sounds.target) != nullptr;
    const auto firstBank = io::readBankFile(bank);
    const bool banked = firstBank.has_value() && firstBank->samples.size() == 1 &&
                        firstBank->samples.front().name == sample.toStdString();
    const bool asciiName = sample != QStringLiteral("Щелчок") && !sample.isEmpty();

    // 2. The button plays it on press -- in every variant, as one undo step.
    model::WidgetButton* button = nullptr;
    sounds::forEachWidget(addon, [&button](model::Widget& widget) {
        if (button == nullptr)
            button = dynamic_cast<model::WidgetButton*>(&widget);
    });
    if (button == nullptr)
        return failed(QStringLiteral("the demo addon has no button"));
    m_treePanel->select(button);
    const int stackBefore = m_propModel->undoStack()->count();
    assignSound(sounds::Slot::Press, event);
    const bool oneStep = m_propModel->undoStack()->count() == stackBefore + 1;
    const auto everyVariantPlays = [&event](const model::WidgetButton& b) {
        return !b.Variants.empty() &&
               std::ranges::all_of(b.Variants, [&event](const model::WidgetButtonVariant& v) {
                   return sounds::eventOf(v.soundPress) == event;
               });
    };
    const bool pressed = everyVariantPlays(*button);
    const bool lineSays = m_soundPlayer->selectionLine().contains(sample);
    const std::vector<sounds::Entry> afterAssign = sounds::list(*addon);
    const bool counted = afterAssign.size() == 1 && afterAssign.front().uses == 1;

    // 3. Undo takes it back, redo puts it on again.
    m_propModel->undoStack()->undo();
    const bool undone = sounds::eventsOf(*button, sounds::Slot::Press).isEmpty();
    m_propModel->undoStack()->redo();
    const bool redone = everyVariantPlays(*button);

    // 4. A second sound is ADDED to the bank: the first sample is not re-encoded.
    addSoundsToAddon({secondWav});
    const auto secondBank = io::readBankFile(bank);
    const bool appended = firstBank.has_value() && secondBank.has_value() &&
                          secondBank->samples.size() == 2 &&
                          secondBank->samples.front().data == firstBank->samples.front().data;
    const bool bothListed = m_soundPlayer->listedEvents().size() == 2;

    // 5. Save, and read all of it back from the files.
    saveAddon();
    const fs::path location = m_doc->project()->location();
    const fs::path rootFile = m_doc->root()->fullPath();
    loadProject(location, rootFile);
    addon = dynamic_cast<model::UIAddon*>(m_doc->root()); // the old graph is gone
    if (addon == nullptr)
        return failed(QStringLiteral("the saved addon does not load"));
    const std::vector<sounds::Entry> reloaded = sounds::list(*addon);
    const bool savedList = reloaded.size() == 2 && reloaded.front().event == event &&
                           reloaded.front().uses == 1 && reloaded.front().project != nullptr &&
                           reloaded.back().uses == 0;
    bool savedButton = false;
    model::WidgetButton* reloadedButton = nullptr;
    sounds::forEachWidget(addon, [&](model::Widget& widget) {
        if (auto* const b = dynamic_cast<model::WidgetButton*>(&widget); b != nullptr) {
            savedButton = savedButton || everyVariantPlays(*b);
            if (reloadedButton == nullptr)
                reloadedButton = b;
        }
    });
    // Leave the window on what was just built -- the button selected, the
    // Sounds dock forward, its sound current. The user guide's picture of the
    // panel is this self-test with AOUI_SHOT set (scripts/shoot-docs.sh).
    if (reloadedButton != nullptr)
        m_treePanel->select(reloadedButton);
    showDock(m_soundDock);
    m_soundPlayer->reveal(event);
    const bool wrapperOnDisk = QFile::exists(
        io::toQString(soundsDir / (sample.toStdString() + ".(UIWidgetSound).xdb")));

    const bool ok = listed && registered && banked && asciiName && oneStep && pressed &&
                    lineSays && counted && undone && redone && appended && bothListed &&
                    savedList && savedButton && wrapperOnDisk;
    log(tr("Sounds: listed %1, registered %2, banked %3, ascii %4, one step %5, pressed %6, "
           "line %7, counted %8, undo %9, redo %10, appended %11, both %12, saved list %13, "
           "saved button %14, wrapper %15%16")
            .arg(int{listed})
            .arg(int{registered})
            .arg(int{banked})
            .arg(int{asciiName})
            .arg(int{oneStep})
            .arg(int{pressed})
            .arg(int{lineSays})
            .arg(int{counted})
            .arg(int{undone})
            .arg(int{redone})
            .arg(int{appended})
            .arg(int{bothListed})
            .arg(int{savedList})
            .arg(int{savedButton})
            .arg(int{wrapperOnDisk})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_PINS=1: the pinned values, in the editor they hang over.
//
// A window rather than a suite, for the same reason as above: what can go
// wrong with a pin is geometry -- it is parented to the viewport and placed by
// hand beside a line, so nothing but a real editor with a real file in it can
// say whether it lands on the text or off the edge of the world.
bool MainWindow::pinnedValuesRideTheEditor() {
    if (m_scriptEditor == nullptr || m_scriptEditor->currentFilePath().isEmpty()) {
        log(tr("Pins: no script open to pin anything to."), LogLevel::Error);
        return false;
    }
    // The editor has to be on screen for its viewport to have the geometry a
    // pin is placed against -- a dock in a background tab lays nothing out.
    showDock(m_scriptDock);
    QCoreApplication::processEvents();
    m_scriptEditor->unpinAll();
    m_scriptEditor->pinValue(1, QStringLiteral("indSmesh"));
    m_scriptEditor->pinValue(2, QStringLiteral("TargetSmesh"));
    // The same name on the same line twice is one pin, not two stacked.
    m_scriptEditor->pinValue(2, QStringLiteral("TargetSmesh"));
    const bool two = m_scriptEditor->pinCount() == 2;

    const QList<PinnedValue*> pins = m_scriptEditor->findChildren<PinnedValue*>();
    bool placed = !pins.isEmpty();
    QString where;
    for (const PinnedValue* const pin : pins) {
        const QWidget* const over = pin->parentWidget(); // the editor's viewport
        const bool inside = over != nullptr && over->rect().contains(pin->geometry().topLeft()) &&
                            pin->geometry().right() <= over->rect().right();
        placed = placed && !pin->isHidden() && inside;
        where += QStringLiteral(" [%1 in %2%3]")
                     .arg(QDebug::toString(pin->geometry()),
                          over != nullptr ? QDebug::toString(over->rect()) : QStringLiteral("-"),
                          pin->isHidden() ? QStringLiteral(" hidden") : QString());
    }

    // The run moved on: every pin says so, and none of them empties.
    m_scriptEditor->markPinsStale();
    bool dimmed = !pins.isEmpty();
    for (const PinnedValue* const pin : pins)
        dimmed = dimmed && pin->isStale() && !pin->text().isEmpty();

    m_scriptEditor->unpinAll();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const bool cleared =
        m_scriptEditor->pinCount() == 0 && m_scriptEditor->findChildren<PinnedValue*>().isEmpty();

    const bool ok = two && placed && dimmed && cleared;
    // The geometry goes into the log only when it is wrong: a failure here is
    // about numbers, and a self-test that says "placed 0" and nothing else
    // sends whoever reads it back to a debugger.
    log(tr("Pins: two %1, placed %2, dimmed %3, cleared %4%5")
            .arg(int{two})
            .arg(int{placed})
            .arg(int{dimmed})
            .arg(int{cleared})
            .arg(ok ? QStringLiteral(" — ok") : where),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_MULTISELECT=1: the inspector over a canvas multi-selection, in the
// window that wires the two together.
//
// A window rather than a suite: the suite can ask PropertyModel what it does
// with peers, but not whether anything ever GIVES it peers. Everything between
// the canvas's set and the model -- the signal, the window's slot, the header
// -- lives only here. The set is placed through setExtraSelection rather than
// a click because the canvas picks out of the last frame's layout and headless
// there is no frame.
bool MainWindow::multiSelectionEditsTogether() {
    const model::Widget* const form = targetParentWidget();
    const std::vector<model::Widget*> kids =
        form != nullptr ? emu::WidgetRegistry::childrenOf(*form) : std::vector<model::Widget*>{};
    if (kids.size() < 2) {
        log(tr("MultiSelect: need a form with at least two child widgets."), LogLevel::Error);
        return false;
    }
    model::Widget* const primary = kids.at(0);
    model::Widget* const extra = kids.at(1);
    const std::string primaryWas = primary->Name;
    const std::string extraWas = extra->Name;

    m_treePanel->select(primary);
    m_render->setExtraSelection({extra});
    const bool paired = m_propModel->peerCount() == 1;
    // The header stops naming one widget the moment two are being edited.
    const bool headerCounts = m_propTitle->text().contains(QStringLiteral("2"));

    // The Name row, written once, lands on both.
    const auto nameRow = [this]() -> QModelIndex {
        for (int r = 0; r < m_propModel->rowCount({}); ++r)
            if (m_propModel->data(m_propModel->index(r, 0, {}), Qt::DisplayRole).toString() ==
                QStringLiteral("Name"))
                return m_propModel->index(r, 1, {});
        return {};
    };
    const QModelIndex name = nameRow();
    const int before = m_propModel->undoStack()->count();
    const bool wrote =
        name.isValid() && m_propModel->setData(name, QStringLiteral("Together"), Qt::EditRole);
    const bool bothWritten = primary->Name == "Together" && extra->Name == "Together";
    const bool oneStep = m_propModel->undoStack()->count() == before + 1;

    // ...and one undo gives each of them ITS OWN name back.
    m_propModel->undoStack()->undo();
    const bool restored = primary->Name == primaryWas && extra->Name == extraWas;

    // Negative control: with the extras dropped, the same edit reaches only the
    // primary. Without this the test would pass just as well against a model
    // that always wrote to everything it had ever seen.
    m_render->setExtraSelection({});
    const bool unpaired = m_propModel->peerCount() == 0;
    const QModelIndex again = nameRow();
    const bool wroteAlone =
        again.isValid() && m_propModel->setData(again, QStringLiteral("Alone"), Qt::EditRole);
    const bool onlyPrimary = primary->Name == "Alone" && extra->Name == extraWas;

    // Leave the document as it was found: an unsaved graph raises a modal
    // question on close, and headless nobody can answer it.
    while (m_propModel->undoStack()->canUndo())
        m_propModel->undoStack()->undo();
    m_propModel->undoStack()->clear();
    const bool cleaned = primary->Name == primaryWas && extra->Name == extraWas;

    const bool ok = paired && headerCounts && wrote && bothWritten && oneStep && restored &&
                    unpaired && wroteAlone && onlyPrimary && cleaned;
    log(tr("MultiSelect: paired %1, header %2, both %3, one step %4, restored %5, "
           "alone %6, cleaned %7%8")
            .arg(int{paired})
            .arg(int{headerCounts})
            .arg(int{bothWritten})
            .arg(int{oneStep})
            .arg(int{restored})
            .arg(int{onlyPrimary})
            .arg(int{cleaned})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::corpusRunsFromTheWindow() {
    // The corpus folder is the stand's, not the addon's: AOUI_CORPUS_DIR names
    // it, and without one there is nothing to run and nothing to claim.
    const QString dir = qEnvironmentVariable("AOUI_CORPUS_DIR");
    if (dir.isEmpty()) {
        log(tr("Corpus: set AOUI_CORPUS_DIR to a folder of addons."), LogLevel::Error);
        return false;
    }
    m_corpusPanel->setCorpusDir(dir);
    const int found = m_corpusPanel->rowCount();
    if (found == 0) {
        log(tr("Corpus: no addon under %1.").arg(dir), LogLevel::Error);
        return false;
    }

    const QString target = qEnvironmentVariable("AOUI_CORPUS_ONE");
    if (target.isEmpty()) {
        log(tr("Corpus: set AOUI_CORPUS_ONE to the addon to run."), LogLevel::Error);
        return false;
    }
    // A row that has not been run says so, and says nothing else. A panel that
    // showed "passed" before anything ran would be worse than no panel.
    const bool idleAtStart = m_corpusPanel->outcomeOf(target) == CorpusPanel::Outcome::NotRun;

    // One real run, through the real binary: the whole point of the dock is
    // that this is the same run the ctest gate makes.
    m_corpusPanel->setCheckedNames({});
    QEventLoop loop;
    connect(m_corpusPanel, &CorpusPanel::runFinished, &loop, &QEventLoop::quit);
    QTimer::singleShot(kCorpusPatience, &loop, &QEventLoop::quit); // bounds a hang
    m_corpusPanel->runOne(target);
    loop.exec();

    const CorpusPanel::Outcome outcome = m_corpusPanel->outcomeOf(target);
    const bool ran =
        outcome == CorpusPanel::Outcome::Passed || outcome == CorpusPanel::Outcome::Failed;
    const bool reported = m_corpusPanel->reports().size() == 1;
    // ...and the panel holds the run's own report, which is what the baseline
    // comparison is made of. Held to the report it just produced: a comparison
    // of a thing against itself must come out empty, and if it does not, the
    // masking or the collection is wrong rather than the addon.
    bool selfCompare = false;
    if (reported) {
        const QString baseline =
            io::toQString(io::toPath(QDir::tempPath()) / "aoui-corpus-selftest.json");
        QFile file(baseline);
        if (file.open(QIODevice::WriteOnly)) {
            const emu::MaskedRoots roots{
                .corpus = dir,
                .common =
                    QSettings().value(QStringLiteral("emu/commonScriptsDir")).toString().trimmed()};
            file.write(QJsonDocument(emu::makeBaseline(m_corpusPanel->reports(), roots, {}))
                           .toJson(QJsonDocument::Indented));
            file.close();
            selfCompare = m_corpusPanel->compareToBaseline(baseline) == 0;
            QFile::remove(baseline);
        }
    }

    // Exercise the red row's action on an independent addon. The signal
    // passes through the real asynchronous open and per-addon settings.
    const QTemporaryDir sample;
    if (!sample.isValid() || !buildDemoAddon(io::toPath(sample.path())))
        return false;
    const auto requestDebug = [this, &sample] {
        QEventLoop opened;
        connect(this, &MainWindow::addonOpened, &opened, &QEventLoop::quit);
        QTimer::singleShot(std::chrono::seconds{10}, &opened, &QEventLoop::quit);
        emit m_corpusPanel->debugRequested(sample.path());
        opened.exec();
        return m_doc->isOpen() && m_emuSession->debugging() == EmulatorSession::Debugging::On &&
               std::ranges::any_of(m_emuSession->breakpoints(), [](const emu::Breakpoint& at) {
                   return at.kind == emu::BreakKind::Error &&
                          at.armed == emu::Breakpoint::Armed::Yes && at.condition.empty();
               });
    };
    const bool armed = requestDebug();
    bool rearmed = false;
    if (armed) {
        auto disabled = emu::Breakpoint::onError();
        disabled.armed = emu::Breakpoint::Armed::No;
        m_emuSession->setBreakpoints({emu::Breakpoint::onLine("Scripts/Demo.lua", 2), disabled});
        saveBreakpoints();
        m_emuSession->setDebugging(EmulatorSession::Debugging::Off);
        rearmed = requestDebug() && m_emuSession->breakpoints().size() == 2 &&
                  m_emuSession->breakpoints().front().kind == emu::BreakKind::Line;
    }

    const bool ok = idleAtStart && ran && reported && selfCompare && armed && rearmed;
    // The outcome is spelled out rather than folded into pass/fail: a probe
    // that printed "raised" for an addon it never found would send whoever
    // reads the failure looking in the wrong place.
    const auto outcomeName = [](CorpusPanel::Outcome which) {
        switch (which) {
        case CorpusPanel::Outcome::Passed:
            return tr("passed");
        case CorpusPanel::Outcome::Failed:
            return tr("raised");
        case CorpusPanel::Outcome::Broken:
            return tr("did not run");
        case CorpusPanel::Outcome::NotRun:
            break;
        }
        return tr("never started");
    };
    log(tr("Corpus: found %1, ran %2 (%3), report kept %4, self-compare clean %5%6")
            .arg(found)
            .arg(target)
            .arg(outcomeName(outcome))
            .arg(int{reported})
            .arg(int{selfCompare})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::unsavedIsItemized() {
    if (!m_doc->isOpen() || m_scriptEditor == nullptr) {
        log(tr("Unsaved: no addon open."), LogLevel::Error);
        return false;
    }
    // Nothing unsaved: nothing to ask about. A dialog that comes up over a
    // saved document is the failure mode this replaces, not an improvement on it.
    const bool quietWhenClean = unsavedItems().empty() && !isWindowModified();

    const QString script = m_scriptEditor->currentFilePath();
    if (script.isEmpty()) {
        log(tr("Unsaved: the demo addon has no script."), LogLevel::Error);
        return false;
    }
    // A typed-into buffer: the case the old yes/no question dropped in silence.
    // Read the way the editor reads (io::readLuaText): the demo's script is
    // cp1251, like half the corpus, and taking it as UTF-8 would hand the
    // buffer replacement characters that cannot be written back at all.
    QString typed = io::readLuaText(io::toPath(script)).text;
    typed += QStringLiteral("\nlocal neverSaved = 1\n");
    const bool buffered = m_scriptEditor->restoreDraftText(io::toPath(script), typed);
    const bool scriptStar = isWindowModified();
    m_propModel->undoStack()->resetClean(); // ...and an unsaved graph beside it

    const std::vector<UnsavedDialog::Item> items = unsavedItems();
    const bool bothListed = items.size() == 2;
    bool scriptHasDiff = false;
    bool graphHasNoDiff = false;
    for (const UnsavedDialog::Item& item : items) {
        if (item.id == QStringLiteral("script"))
            scriptHasDiff = item.diff.contains(QStringLiteral("+local neverSaved = 1"));
        if (item.id == QStringLiteral("graph"))
            graphHasNoDiff = item.diff.isEmpty();
    }
    // Every row must survive a round trip through the dialog's own model --
    // what is checked is what Save writes, and an id that does not come back
    // is a row that silently would not be saved.
    const UnsavedDialog preview(items, this);
    const QStringList checked = preview.checkedIds();
    const bool allChecked = checked.size() == static_cast<qsizetype>(items.size()) &&
                            checked.contains(QStringLiteral("script")) &&
                            checked.contains(QStringLiteral("graph"));

    // A project switch must settle the exact same rows as closing the window.
    const auto rootFile = m_doc->root()->fullPath();
    const auto answer = [this](QDialogButtonBox::StandardButton choice) {
        QTimer::singleShot(0, this, [choice] {
            auto* dialog = qobject_cast<UnsavedDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (const auto* box = dialog->findChild<QDialogButtonBox*>()) {
                if (auto* button = box->button(choice)) {
                    button->click();
                    return;
                }
            }
            dialog->reject();
        });
    };
    answer(QDialogButtonBox::Cancel);
    bool canceled = false;
    openProjectAsync(rootFile, [&canceled](bool ok) { canceled = !ok; });
    const bool editsKept = canceled && isWindowModified() && unsavedItems().size() == 2 &&
                           m_scriptEditor->unsavedTextOf(io::toPath(script)) == typed;
    answer(QDialogButtonBox::Save);
    bool switched = false;
    openProjectAsync(rootFile, [&switched](bool ok) { switched = ok; });
    const bool persisted =
        switched && !isWindowModified() && io::readLuaText(io::toPath(script)).text == typed;
    const auto extra = typed + QStringLiteral("-- Ctrl+S\n");
    const bool edited = m_scriptEditor->restoreDraftText(io::toPath(script), extra);
    m_actSave->trigger();
    const bool saveKey =
        edited && !isWindowModified() && io::readLuaText(io::toPath(script)).text == extra;
    // An old recent-list entry may use native separators or a redundant dot.
    const auto path = io::toQString(rootFile);
    const auto alias =
        QDir::toNativeSeparators(io::toQString(rootFile.parent_path() / "." / rootFile.filename()));
    const auto before = RecentFiles::files();
    QSettings().setValue(QStringLiteral("recent/files"), QStringList{alias, path} + before);
    const bool normalized = RecentFiles::files() == before;
    m_recent->remember(alias);
    m_recent->remember(path);
    const bool unique =
        normalized && RecentFiles::files() == before && before.count(QDir::cleanPath(path)) == 1;
    QStringList leftover;
    for (const UnsavedDialog::Item& item : unsavedItems())
        leftover << item.id;
    const bool cleanedUp = leftover.isEmpty();

    const bool ok = quietWhenClean && buffered && bothListed && scriptHasDiff && graphHasNoDiff &&
                    allChecked && cleanedUp && scriptStar && editsKept && persisted && saveKey &&
                    unique;
    if (!ok) {
        qWarning() << "Unsaved probe: star, kept, persisted, Ctrl+S, recent:" << scriptStar
                   << editsKept << persisted << saveKey << unique;
        // A failing synchronous probe must not block headless shutdown.
        m_propModel->undoStack()->setClean();
        m_closeSaved = true;
    }
    log(tr("Unsaved: quiet-when-clean %1, rows %2, script diff %3, graph has none %4, "
           "checked %5, left over [%6]%7")
            .arg(int{quietWhenClean})
            .arg(items.size())
            .arg(int{scriptHasDiff})
            .arg(int{graphHasNoDiff})
            .arg(int{allChecked})
            .arg(leftover.join(QStringLiteral(", ")))
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::sessionComesBackWithTheAddon() {
    if (!m_doc->isOpen() || m_scriptEditor == nullptr) {
        log(tr("Session: no addon open."), LogLevel::Error);
        return false;
    }
    const fs::path where = m_doc->project()->location();
    const fs::path rootFile = m_doc->root()->fullPath();
    const QString script = m_scriptEditor->currentFilePath();
    if (script.isEmpty()) {
        log(tr("Session: the demo addon has no script to stand in."), LogLevel::Error);
        return false;
    }
    // Stand somewhere that is not the top of the file, so "came back to the
    // work" is distinguishable from "opened the file".
    constexpr int kLine = 3;
    m_scriptEditor->goToLine(kLine);
    const int stoodAt = m_scriptEditor->currentLine();

    // The round trip a person makes: leave the addon and come back. Loading it
    // again is that door -- loadProject writes the outgoing addon's session
    // itself, which is exactly the step under test. (Clearing the editor first
    // would not be a shortcut but a different scenario: loadProject would then
    // save an EMPTY session over the real one, and the probe would be measuring
    // its own setup.)
    loadProject(where, rootFile);

    const bool sameScript = m_scriptEditor->currentFilePath() == script;
    const bool sameLine = m_scriptEditor->currentLine() == stoodAt;

    // ...and the addon itself comes back from the recent list, which is what
    // the start-up setting rides on. Going through it again from an open state
    // is the same path start-up takes: openPath on the newest entry that is
    // still there.
    const bool reopened =
        reopenLastAddon() && m_doc->isOpen() && m_doc->project()->location() == where;

    const bool ok = sameScript && sameLine && reopened;
    log(tr("Session: same script %1, same line %2 (stood at %3), reopened %4%5")
            .arg(int{sameScript})
            .arg(int{sameLine})
            .arg(stoodAt)
            .arg(int{reopened})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

namespace {

// The isolated gui_watch fixture lets the real dialog write its settings.
// Opening a page by its locator title must land on the corresponding page,
// and an empty search must not leave the previous page editable.
[[nodiscard]] bool optionsPagesAreReachable(SettingsDialog& dialog) {
    auto* const search = dialog.findChild<QLineEdit*>(Qt::FindDirectChildrenOnly);
    const auto* const list = dialog.findChild<QListWidget*>(Qt::FindDirectChildrenOnly);
    const auto* const pages = dialog.findChild<QStackedWidget*>(Qt::FindDirectChildrenOnly);
    if (search == nullptr || list == nullptr || pages == nullptr || dialog.screen() == nullptr)
        return false;
    const QStringList titles = SettingsDialog::pageTitles();
    if (titles.size() != 9 || list->count() != titles.size() ||
        dialog.size().boundedTo(dialog.screen()->availableGeometry().size()) != dialog.size())
        return false;
    for (const QString& title : titles) {
        dialog.showPage(title);
        if (list->currentItem() == nullptr || list->currentItem()->text() != title ||
            list->currentRow() != pages->currentIndex())
            return false;
    }
    search->setText(QStringLiteral("no-matching-options-page"));
    const bool empty = list->currentItem() == nullptr && pages->currentIndex() == list->count();
    search->clear();
    return empty && pages->currentIndex() == 0;
}

// A menu entry that Apply destroys is enough to reproduce the crash. The
// second Apply and OK must both see the rebuilt menu. A surviving command
// must keep an override set before the rebuild.
[[nodiscard]] bool repeatedApplyWorks(const SettingsDialog& dialog, const QAction& command) {
    const auto* const buttons = dialog.findChild<QDialogButtonBox*>();
    auto* const edit = dialog.findChild<QKeySequenceEdit*>();
    if (buttons == nullptr || edit == nullptr)
        return false;
    const QString name = command.text().remove(QLatin1Char('&'));
    const QString temporary = QStringLiteral("temporary-menu-command");
    for (QTreeWidget* const tree : dialog.findChildren<QTreeWidget*>()) {
        if (tree->findItems(temporary, Qt::MatchContains).isEmpty())
            continue;
        const auto entries = tree->findItems(name, Qt::MatchEndsWith);
        if (entries.isEmpty())
            return false;
        tree->setCurrentItem(entries.first());
        const QKeySequence shortcut(Qt::CTRL | Qt::ALT | Qt::Key_F11);
        edit->setKeySequence(shortcut);
        buttons->button(QDialogButtonBox::Apply)->click();
        if (!tree->findItems(temporary, Qt::MatchContains).isEmpty() ||
            command.shortcut() != shortcut)
            return false;
        buttons->button(QDialogButtonBox::Apply)->click();
        buttons->button(QDialogButtonBox::Ok)->click();
        return dialog.result() == QDialog::Accepted && command.shortcut() == shortcut;
    }
    return false;
}

} // namespace

bool MainWindow::autoReloadFollowsTheSetting() {
    if (!m_doc->isOpen() || m_watchAction == nullptr) {
        log(tr("Watch: no addon open."), LogLevel::Error);
        return false;
    }
    // The test starts the window with the setting off. The menu is built
    // before the watch, and the tick used to be taken from a watch that did
    // not exist yet -- ticked whatever the setting said.
    const bool offAtStart = !m_watchAction->isChecked() && !m_fileWatch->watching();

    // The Options page turns it on: the same path its Apply takes. The menu
    // has to follow, and the open addon has to be watched now, not from the
    // next time it is opened.
    QSettings().setValue(kWatchFilesKey, true);
    m_externalMenu->addAction(QStringLiteral("temporary-menu-command"));
    SettingsDialog options(menuBar(), {}, this);
    connect(&options, &SettingsDialog::settingsApplied, this, &MainWindow::applyOptions);
    options.show();
    const bool pages = optionsPagesAreReachable(options);
    const bool applied = repeatedApplyWorks(options, *m_watchAction);
    if (!pages || !applied)
        log(QStringLiteral("Options: pages %1, repeated Apply %2")
                .arg(int{pages})
                .arg(int{applied}),
            LogLevel::Error);
    const bool onFromOptions = m_watchAction->isChecked() && m_fileWatch->watching();

    // ...and the menu turns it off again, writing the setting as it does.
    m_watchAction->toggle();
    const bool offFromMenu =
        !m_watchAction->isChecked() && !m_fileWatch->watching() && !watchFilesSetting();

    const bool ok = offAtStart && pages && applied && onFromOptions && offFromMenu;
    log(tr("Watch: off at start %1, on from Options %2, off from the menu %3%4")
            .arg(int{offAtStart})
            .arg(int{onFromOptions})
            .arg(int{offFromMenu})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::aFailedScriptSaveKeepsTheEdit() {
    if (!m_doc->isOpen() || m_scriptEditor == nullptr) {
        log(tr("Script save: no addon open."), LogLevel::Error);
        return false;
    }
    const QString demo = m_scriptEditor->currentFilePath();
    if (demo.isEmpty()) {
        log(tr("Script save: the demo addon has no script."), LogLevel::Error);
        return false;
    }
    const auto bytesOf = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const auto bufferHas = [this, &demo](QChar mark) {
        return m_scriptEditor->unsavedTextOf(io::toPath(demo)).value_or(QString()).contains(mark);
    };

    // A second script to switch to. The list is the folder's, so it is read
    // again; the watch is told the write is the editor's own.
    suppressWatch();
    const fs::path second = io::toPath(demo).parent_path() / "Second.lua";
    if (QString why; !io::writeBytes(io::toQString(second), "function Second() end\n", why)) {
        log(tr("Script save: cannot write the second script — %1").arg(why), LogLevel::Error);
        return false;
    }
    m_scriptEditor->setAddon(m_doc->root(), m_doc->project()->location());
    const bool onDemo =
        m_scriptEditor->openFile(io::toPath(demo)) == ScriptEditor::OpenOutcome::Shown;

    // The demo script is Windows-1251, and an arrow has no byte there: every
    // write of this buffer is refused, which is the case under test.
    constexpr char16_t kNoCp1251Byte = 0x2192; // RIGHTWARDS ARROW
    const QByteArray before = bytesOf(demo);
    const QString typed = io::readLuaText(io::toPath(demo)).text + QStringLiteral("\n-- ") +
                          QChar(kNoCp1251Byte) + QStringLiteral("  \t\n");
    const bool buffered = m_scriptEditor->restoreDraftText(io::toPath(demo), typed);

    // The close question answered "Save": the window must stay.
    bool closeRefused = false;
    saveAsync({}, {QStringLiteral("script")}, [&closeRefused] { closeRefused = true; });
    const bool keptOnClose = m_scriptEditor->hasUnsavedChanges() &&
                             m_scriptEditor->unsavedTextOf(io::toPath(demo)) == typed &&
                             bytesOf(demo) == before;

    // Another file selected, the switch question answered "Save": no switch.
    const bool switchRefused =
        m_scriptEditor->openFile(second, 0, ScriptEditor::EditedBuffer::Save) ==
        ScriptEditor::OpenOutcome::EditKept;
    const bool keptOnSwitch = m_scriptEditor->currentFilePath() == demo &&
                              m_scriptEditor->hasUnsavedChanges() && bufferHas(kNoCp1251Byte) &&
                              bytesOf(demo) == before;

    // ...and answered "Discard": that is the knowing drop, and it switches.
    const bool discardSwitches =
        m_scriptEditor->openFile(second, 0, ScriptEditor::EditedBuffer::Discard) ==
            ScriptEditor::OpenOutcome::Shown &&
        !m_scriptEditor->hasUnsavedChanges() && bytesOf(demo) == before;

    // A script removed behind the editor's back cannot be shown -- and going
    // back to the one that was showing reads it again rather than finding the
    // emptied buffer "already there".
    static_cast<void>(m_scriptEditor->openFile(io::toPath(demo)));
    suppressWatch();
    std::error_code removed;
    fs::remove(second, removed);
    const bool goneIsUnreadable =
        m_scriptEditor->openFile(second) == ScriptEditor::OpenOutcome::Unreadable;
    const bool backReads =
        m_scriptEditor->openFile(io::toPath(demo)) == ScriptEditor::OpenOutcome::Shown &&
        m_scriptEditor->currentLineCount() > 1;
    m_scriptEditor->setAddon(m_doc->root(), m_doc->project()->location());

    const bool ok = onDemo && buffered && closeRefused && keptOnClose && switchRefused &&
                    keptOnSwitch && discardSwitches && goneIsUnreadable && backReads;
    log(tr("Script save: refused on close %1, kept %2; refused on switch %3, kept %4; "
           "discard switches %5; a gone script is unreadable %6, the way back reads %7%8")
            .arg(int{closeRefused})
            .arg(int{keptOnClose})
            .arg(int{switchRefused})
            .arg(int{keptOnSwitch})
            .arg(int{discardSwitches})
            .arg(int{goneIsUnreadable})
            .arg(int{backReads})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::bookmarksStayWithTheirFile() {
    if (!m_doc->isOpen() || m_scriptEditor == nullptr) {
        log(tr("Bookmarks: no addon open."), LogLevel::Error);
        return false;
    }
    const QList<CodeEdit*> views = m_scriptEditor->findChildren<CodeEdit*>();
    const QString demo = m_scriptEditor->currentFilePath();
    if (demo.isEmpty() || views.size() != 1) {
        log(tr("Bookmarks: the demo addon has no script, or the editor is split."),
            LogLevel::Error);
        return false;
    }
    CodeEdit* const view = views.front();
    const fs::path location = m_doc->project()->location();

    // A mark in the demo's script, and the addon switched with the script
    // still in the buffer -- the switch itself has to file the mark.
    constexpr int kMarkedLine = 2; // 1-based, as goToLine counts
    m_scriptEditor->goToLine(kMarkedLine);
    view->toggleBookmark();
    const QList<int> marked = view->bookmarks();
    const bool placed = marked.size() == 1;

    // Another addon, whose first script stands where the demo's did.
    QString why;
    const QTemporaryDir other;
    const fs::path otherScript = io::toPath(other.path()) / "Other.lua";
    const bool otherWritten =
        other.isValid() &&
        io::writeBytes(io::toQString(otherScript), "local a = 1\nlocal b = 2\nlocal c = 3\n", why);
    m_scriptEditor->setAddon(m_doc->root(), io::toPath(other.path()));
    // The Windows directory iterator may mix native and Qt path separators.
    const bool otherIsBare =
        otherWritten &&
        QFileInfo(m_scriptEditor->currentFilePath()) == QFileInfo(io::toQString(otherScript)) &&
        view->bookmarks().isEmpty();

    // F9 and Find belong to the last active pane, including while the
    // find strip owns keyboard focus. A drag must update the opposite gutter.
    showDock(m_scriptDock);
    auto* const split = m_scriptEditor->findChild<QPushButton*>(QStringLiteral("splitScript"));
    auto* const bar = m_scriptEditor->findChild<FindBar*>();
    if (split == nullptr || bar == nullptr)
        return false;
    split->click();
    QCoreApplication::processEvents();
    const auto panes = m_scriptEditor->findChildren<CodeEdit*>();
    if (panes.size() != 2)
        return false;
    CodeEdit* const right = panes.front() == view ? panes.back() : panes.front();
    const auto saved = m_emuSession->breakpoints();
    m_emuSession->setBreakpoints({});
    view->setTextCursor(QTextCursor(view->document()));
    right->setFocus();
    // A background self-test window only records the pending focus widget.
    // Exercise the same FocusIn handler as a click in the active window.
    if (!right->isActiveWindow()) {
        QFocusEvent focus(QEvent::FocusIn, Qt::MouseFocusReason);
        QCoreApplication::sendEvent(right, &focus);
    }
    QTextCursor caret(right->document()->findBlockByNumber(2));
    caret.select(QTextCursor::WordUnderCursor);
    right->setTextCursor(caret);
    toggleBreakpoint();
    const auto singleDot = [this](int line) {
        const auto& dots = m_emuSession->breakpoints();
        return dots.size() == 1 && dots.front().line == line;
    };
    const bool set = singleDot(3);
    right->moveBreakpointMark(3, 2);
    const bool moved = singleDot(2);
    view->moveBreakpointMark(2, 3);
    const bool mirrored = singleDot(3);
    toggleBreakpoint();
    const bool removed = m_emuSession->breakpoints().empty();

    // Adjacent breakpoints keep their own conditions when the right pane
    // inserts a line and the left pane undoes the same edit.
    const auto chunk = m_scriptEditor->currentFilePath().toStdString();
    auto first = emu::Breakpoint::onLine(chunk, 2);
    first.condition = "a == 1";
    m_emuSession->setBreakpoints({first, emu::Breakpoint::onLine(chunk, 3)});
    showBreakpointsInEditor();
    const auto adjacent = [this](int line) {
        const auto& dots = m_emuSession->breakpoints();
        return dots.size() == 2 && dots.front().line == line && dots.back().line == line + 1 &&
               dots.front().condition == "a == 1";
    };
    right->moveCursor(QTextCursor::Start);
    right->insertPlainText(QStringLiteral("\n"));
    const bool inserted = adjacent(3);
    view->undo();
    const bool restored = adjacent(2);
    m_emuSession->setBreakpoints(saved);
    showBreakpointsInEditor();
    saveBreakpoints();
    right->setTextCursor(caret);
    m_scriptEditor->showFindBar();
    m_scriptEditor->findPreviousMatch();
    const bool found = bar->matchCount() == 3 && m_scriptEditor->currentLine() == 2 &&
                       m_scriptEditor->selectedText() == QStringLiteral("local") &&
                       view->textCursor().blockNumber() == 0;
    split->click();
    bar->dismiss();
    const bool splitOk = set && moved && mirrored && removed && inserted && restored && found &&
                         m_scriptEditor->currentLine() == 1;

    // The demo back: its script finds its own mark again.
    m_scriptEditor->setAddon(m_doc->root(), location);
    static_cast<void>(m_scriptEditor->openFile(io::toPath(demo)));
    const bool cameBack = view->bookmarks() == marked;

    m_scriptEditor->goToLine(kMarkedLine);
    view->toggleBookmark(); // on the marked line, so this clears it

    const bool ok = placed && otherIsBare && cameBack && splitOk;
    log(tr("Bookmarks: placed %1, other addon's file bare %2, came back %3%4")
            .arg(int{placed})
            .arg(int{otherIsBare})
            .arg(int{cameBack})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::aCutShortDragLeavesNoEdit() {
    const model::Widget* const form = targetParentWidget();
    if (form == nullptr) {
        log(tr("Gesture: no form open."), LogLevel::Error);
        return false;
    }
    // An offscreen run paints no frames, so the canvas is laid out by hand:
    // the picks and the camera a frame would leave behind.
    constexpr QSize kCanvas{1280, 800};
    m_render->layOutForTest(kCanvas);
    model::Widget* target = nullptr;
    QPointF press;
    for (model::Widget* const kid : emu::WidgetRegistry::childrenOf(*form))
        if (const std::optional<QPointF> at = m_render->pickPointOf(kid)) {
            target = kid;
            press = *at;
            break;
        }
    if (target == nullptr) {
        log(tr("Gesture: no child widget of the form can be picked."), LogLevel::Error);
        return false;
    }
    const auto samePlace = [](const model::WidgetPlacementXY& a,
                              const model::WidgetPlacementXY& b) {
        const auto axis = [](const model::WidgetPlacement& x, const model::WidgetPlacement& y) {
            return x.Align == y.Align && x.Sizing == y.Sizing && x.Pos == y.Pos &&
                   x.HighPos == y.HighPos && x.Size == y.Size;
        };
        return axis(a.X, b.X) && axis(a.Y, b.Y);
    };
    const auto mouse = [this](QEvent::Type type, QPointF at, Qt::MouseButtons held) {
        QMouseEvent event(type, at, m_render->mapToGlobal(at), Qt::LeftButton, held,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(m_render, &event);
    };
    const model::WidgetPlacementXY before = target->Placement;
    const int undoBefore = m_propModel->undoStack()->count();

    // Press on the widget and drag it: the canvas moves it live.
    constexpr QPointF kDrag{40.0, 30.0};
    mouse(QEvent::MouseButtonPress, press, Qt::LeftButton);
    mouse(QEvent::MouseMove, press + kDrag, Qt::LeftButton);
    const bool moved = !samePlace(target->Placement, before) && m_render->gestureInFlight();

    // A run starts under the held button -- Emulator ▸ Run itself, which
    // copies the document before the canvas ever hears of Play.
    startEmulator();
    const bool restored = m_emuSession->active() && samePlace(target->Placement, before) &&
                          !m_render->gestureInFlight();

    // The run stops before the button is let go: the release finds no drag,
    // and the document the canvas comes back to was never moved.
    stopEmulator();
    mouse(QEvent::MouseButtonRelease, press + kDrag, Qt::NoButton);
    const bool noEdit = !m_emuSession->active() && samePlace(target->Placement, before) &&
                        m_propModel->undoStack()->count() <= undoBefore;

    // Even a selection made in the tree cannot move a descendant of a
    // locked parent. Exercise the keyboard and the resize handle directly.
    m_treePanel->select(target);
    m_render->layOutForTest(kCanvas);
    const auto rects = m_render->selectionRects();
    if (rects.empty())
        return false;
    const QPointF handle = m_render->virtualToWidget(rects.front()).bottomRight();
    const auto nudge = [this] {
        QKeyEvent event(QEvent::KeyPress, Qt::Key_Right, Qt::ShiftModifier);
        QCoreApplication::sendEvent(m_render, &event);
    };
    m_render->setEditorFlags({}, {form});
    m_render->layOutForTest(kCanvas);
    nudge();
    mouse(QEvent::MouseButtonPress, handle, Qt::LeftButton);
    mouse(QEvent::MouseMove, handle + kDrag, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, handle + kDrag, Qt::NoButton);
    QUndoStack* const stack = m_propModel->undoStack();
    const bool locked = samePlace(target->Placement, before) && stack->count() == undoBefore;
    m_render->setEditorFlags({}, {});
    m_treePanel->select(target);
    m_render->layOutForTest(kCanvas);

    // A nudge changes the displayed placement. The next size edit must
    // preserve that move, including any inherited fields and exact floats.
    const auto* pos = findChild<QDoubleSpinBox*>(QStringLiteral("placementXPos"));
    auto* size = findChild<QDoubleSpinBox*>(QStringLiteral("placementXSize"));
    if (!pos || !size)
        return false;
    const double x = pos->value();
    const double width = size->value();
    nudge();
    const auto nudged = target->Placement;
    const bool synced = pos->value() == x + 10.0 && !samePlace(nudged, before);
    auto resized = nudged;
    resized.X.Size = static_cast<float>(width + 11.0);
    size->setValue(width + 11.0);
    const bool sized = samePlace(target->Placement, resized);
    stack->undo();
    const bool undidSize = samePlace(target->Placement, nudged) && size->value() == width;
    stack->undo();
    const bool undidMove = samePlace(target->Placement, before) && pos->value() == x;
    const bool ok =
        moved && restored && noEdit && locked && synced && sized && undidSize && undidMove;
    if (!ok)
        log(QStringLiteral("Gesture: locked %1, synced %2, sized %3, undo size %4, undo move %5")
                .arg(int{locked})
                .arg(int{synced})
                .arg(int{sized})
                .arg(int{undidSize})
                .arg(int{undidMove}),
            LogLevel::Error);
    log(tr("Gesture: dragged %1, put back by the run start %2, no edit after the run %3%4")
            .arg(int{moved})
            .arg(int{restored})
            .arg(int{noEdit})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::draftSurvivesAnAbruptExit() {
    if (!m_doc->isOpen()) {
        log(tr("Autosave: no addon open to draft."), LogLevel::Error);
        return false;
    }
    const fs::path location = m_doc->project()->location();
    const DraftStore store{location};
    store.discard();

    // Nothing unsaved: the timer firing must leave nothing behind, or every
    // open would be greeted by an offer to restore a document that was saved.
    takeDraft();
    const bool quietWhenClean = !store.peek().exists;

    model::Widget* form = nullptr;
    if (const auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root()); addon != nullptr)
        form = dynamic_cast<model::Widget*>(addon->Form.target);
    if (form == nullptr)
        form = dynamic_cast<model::Widget*>(m_doc->root());
    if (form == nullptr) {
        log(tr("Autosave: the demo addon has no form to edit."), LogLevel::Error);
        return false;
    }
    const auto readAll = [](const fs::path& p) {
        QFile file(io::toQString(p));
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    };
    const fs::path formFile = form->fullPath();
    const QString diskBefore = readAll(formFile);

    // Something unsaved. The undo stack is what the window calls dirty; the
    // probe edits the object and says so through the same door a command does.
    const auto wasX = form->Placement.X.Pos;
    constexpr float kMovedTo = 123.0F;
    form->Placement.X.Pos = kMovedTo;
    m_propModel->undoStack()->resetClean();
    takeDraft();

    const Draft draft = store.peek();
    const bool drafted = draft.exists && draft.xdbFiles > 0;
    // The addon itself was not touched: a draft is not a save.
    const bool addonUntouched = readAll(formFile) == diskBefore && !diskBefore.isEmpty();
    // ...and the draft holds the edit that would have been lost. Compared
    // against the file rather than searched for a spelling of 123: how a float
    // reaches XDB is the serializer's business, not this probe's.
    const QString draftText = readAll(store.dir() / "graph" / fs::relative(formFile, location));
    const bool draftHasIt = !draftText.isEmpty() && draftText != diskBefore;

    // A save is the end of a draft's life -- including the one this probe made.
    form->Placement.X.Pos = wasX;
    m_propModel->undoStack()->setClean();
    dropDraft();
    const bool goneAfterSave = !store.peek().exists;

    const bool ok = quietWhenClean && drafted && addonUntouched && draftHasIt && goneAfterSave;
    log(tr("Autosave: quiet-when-clean %1, drafted %2 file(s) %3, addon untouched %4, "
           "draft holds the edit %5, gone after save %6%7")
            .arg(int{quietWhenClean})
            .arg(draft.xdbFiles)
            .arg(int{drafted})
            .arg(int{addonUntouched})
            .arg(int{draftHasIt})
            .arg(int{goneAfterSave})
            .arg(ok ? QStringLiteral(" — ok") : QString()),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

bool MainWindow::hoverWidget(const QString& name) {
    const model::Widget* target = m_treePanel->widgetByName(name);
    if (target == nullptr) {
        log(tr("hoverWidget: no widget named '%1'.").arg(name));
        return false;
    }
    const model::Widget* hit = m_render->simulateHoverOnWidget(target);
    log(tr("hoverWidget '%1' → pick resolved to %2")
            .arg(name, hit != nullptr ? QString::fromStdString(hit->Name.empty()
                                                                   ? std::string("(unnamed)")
                                                                   : hit->Name)
                                      : QStringLiteral("(nothing)")));
    return hit != nullptr;
}

bool MainWindow::emulateFrames(int frames, AfterFrames after) {
    // AOUI_EMUPROFILE=1: measure this headless run, so the documentation's
    // screenshot of the dock shows a profile rather than an empty table. Set
    // before the run starts, because that is when the hooks are armed.
    if (std::getenv("AOUI_EMUPROFILE") != nullptr)
        m_emuSession->setProfiling(EmulatorSession::Profiling::On);
    // AOUI_EMUDEBUG=<file:line>: arm one breakpoint and watch the run, so the
    // documentation's screenshot of the debugger shows a stopped stack. There
    // is nobody here to click a gutter, which is the same reason
    // AOUI_EMUPROFILE exists.
    //
    // A stop spins a NESTED event loop, and QApplication::quit() does not leave
    // one -- so a headless run that stopped and was never answered would hang
    // for ever. The auto-answer below is not a convenience: it is what keeps
    // that from being possible. It fires well after the screenshot's own delay,
    // so the picture is of the stop.
    if (const char* const stopAt = std::getenv("AOUI_EMUDEBUG"); stopAt != nullptr) {
        const QString where = QString::fromUtf8(stopAt);
        if (const qsizetype colon = where.lastIndexOf(u':'); colon > 0) {
            std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
            armed.push_back(emu::Breakpoint::onLine(where.left(colon).toStdString(),
                                                    where.mid(colon + 1).toInt()));
            m_emuSession->setBreakpoints(std::move(armed));
            m_emuSession->setDebugging(EmulatorSession::Debugging::On);
        }
        // Only the FIRST stop is held, and only long enough for a screenshot to
        // land on it; the rest are waved through at once so the run still
        // finishes its frames and the hook can report an honest clock. A hard
        // ceiling on top of that, because a breakpoint on a busy line fires
        // over and over: ModernUI hits the one in the guide three times, a
        // frame handler would hit sixty times a second.
        static constexpr std::chrono::milliseconds kHoldFirstStop{4000};
        constexpr std::int64_t kMaxAutoStops = 20;
        connect(m_emuSession, &EmulatorSession::stoppedAt, this,
                [this](const emu::StopEvent& stop) {
                    const bool tooMany = stop.index > kMaxAutoStops;
                    const emu::DebugCommand answer = tooMany ? emu::DebugCommand::StopRun
                                                             : emu::DebugCommand::Continue;
                    const std::chrono::milliseconds hold =
                        stop.index == 1 ? kHoldFirstStop : std::chrono::milliseconds::zero();
                    QTimer::singleShot(hold, this,
                                       [this, answer] { m_emuSession->resumeWith(answer); });
                });
    }
    startEmulator();
    if (!m_emuSession->active())
        return false;
    // The canvas must be drawing the run's own copy by now, not the document.
    if (m_render->root() != m_emuSession->runtime()->screenRoot() ||
        m_render->inputMode() != RenderView::InputMode::Play) {
        log(tr("Emulator: the canvas did not change hands."), LogLevel::Error);
        stopEmulator();
        return false;
    }
    // AOUI_EMUSCENARIO=<fight.json>: play a fight over the run from its first
    // frame, as the dock's Play button would -- so a documentation screenshot
    // of a meter or a boss mod shows the numbers a fight puts there. The file
    // is read and parsed HERE first: the dock's chooser answers a bad one with
    // a message box, and nobody is here to close it.
    if (const QString fight = qEnvironmentVariable("AOUI_EMUSCENARIO"); !fight.isEmpty()) {
        QFile file(fight);
        QString refused;
        if (!file.open(QIODevice::ReadOnly))
            refused = tr("cannot be read");
        else if (const auto parsed = emu::CombatScript::fromJson(file.readAll()); !parsed)
            refused = parsed.error();
        if (!refused.isEmpty()) {
            log(tr("Emulator: fight %1: %2").arg(fight, refused), LogLevel::Error);
            stopEmulator();
            return false;
        }
        m_emuPanel->setScenarioPath(fight);
        if (!m_emuPanel->playChosenScenario()) {
            log(tr("Emulator: the fight %1 did not start.").arg(fight), LogLevel::Error);
            stopEmulator();
            return false;
        }
        log(tr("Emulator: fight %1 plays over the run.").arg(QFileInfo(fight).fileName()));
    }
    // Stepping by hand rather than waiting on the timer: the point of the hook
    // is a deterministic number of frames, not a stretch of wall clock. The
    // timer is stopped for the duration, or it would slip extra frames in
    // between ours whenever the event loop is pumped.
    m_emuSession->pause();
    for (int frame = 0; frame < frames; ++frame) {
        m_emuSession->stepFrame();
        QCoreApplication::processEvents();
    }
    // Report what the clock actually did, so the smoke test asserts on the run
    // rather than on the process merely surviving.
    const std::int64_t elapsed = m_emuSession->nowMs();
    const std::int64_t expected = frames * EmulatorSession::kFrameMs;
    log(tr("Emulator: %1 frames, virtual time %2 ms.").arg(frames).arg(elapsed));
    if (after == AfterFrames::KeepRunning) {
        // A measured run left open is one somebody wants to LOOK at the profile
        // of -- the documentation's screenshot, and any headless triage.
        if (m_emuSession->profiling() == EmulatorSession::Profiling::On)
            m_emuPanel->showProfileTab();
        if (m_emuSession->debugging() == EmulatorSession::Debugging::On)
            m_emuPanel->showDebuggerTab();
        return elapsed == expected; // left paused, with the canvas still the run's
    }
    stopEmulator();
    // ...and back to the document's own graph, with the editor's mouse again.
    if (m_render->root() != formRenderRoot() ||
        m_render->inputMode() != RenderView::InputMode::Edit) {
        log(tr("Emulator: the canvas was not handed back."), LogLevel::Error);
        return false;
    }
    return elapsed == expected;
}

// AOUI_MCP=1: the MCP endpoint, end to end and through a real socket.
//
// A unit test can reach the parser and the dispatcher, and tests/test_mcp.cpp
// does. What it cannot reach is this: the listener bound, the token enforced,
// a request answered from inside the SAME event loop that is serving it. The
// client here therefore never blocks on the socket -- waitForReadyRead would
// stop the thread the server runs on, and the answer would never come.
bool MainWindow::mcpAnswersOverTheSocket() {
    if (m_mcp == nullptr) {
        log(tr("MCP: no service."), LogLevel::Error);
        return false;
    }
    m_mcp->serveOnce(0); // 0: whatever port the OS has free -- a test owns no port
    if (!m_mcp->listening()) {
        log(tr("MCP: could not listen."), LogLevel::Error);
        return false;
    }
    const quint16 port = m_mcp->port();

    // One exchange: write, then pump the loop until the body announced by
    // Content-Length has arrived (or the patience runs out).
    const auto ask = [port](const QByteArray& body, const QByteArray& token) -> QByteArray {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        QElapsedTimer patience;
        patience.start();
        while (socket.state() != QAbstractSocket::ConnectedState &&
               patience.elapsed() < kMcpPatienceMs)
            QCoreApplication::processEvents();
        if (socket.state() != QAbstractSocket::ConnectedState)
            return {};
        QByteArray request = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n";
        if (!token.isEmpty())
            request += "Authorization: Bearer " + token + "\r\n";
        request += "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
        socket.write(request);
        QByteArray answer;
        while (patience.elapsed() < kMcpPatienceMs) {
            QCoreApplication::processEvents();
            answer += socket.readAll();
            const qsizetype head = answer.indexOf("\r\n\r\n");
            if (head < 0)
                continue;
            // The status line is enough for the refusals; a 200 is read to the
            // end of its announced body.
            const qsizetype at = answer.indexOf("Content-Length: ");
            if (at < 0 || at > head)
                break;
            const qsizetype declared =
                answer.mid(at + 16, answer.indexOf('\r', at) - at - 16).toLongLong();
            if (answer.size() >= head + 4 + declared)
                break;
        }
        return answer;
    };
    const auto status = [](const QByteArray& answer) { return answer.split(' ').value(1).toInt(); };
    const auto payload = [](const QByteArray& answer) {
        const qsizetype head = answer.indexOf("\r\n\r\n");
        return head < 0 ? QJsonObject() : QJsonDocument::fromJson(answer.mid(head + 4)).object();
    };

    const QByteArray token = McpService::token().toLatin1();
    const bool refusesStrangers =
        status(ask(R"({"jsonrpc":"2.0","id":1,"method":"ping"})", {})) == 401 &&
        status(ask(R"({"jsonrpc":"2.0","id":1,"method":"ping"})", "wrong")) == 401;

    const QJsonObject hello = payload(ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize",)"
                                          R"("params":{"protocolVersion":"2025-06-18"}})",
                                          token));
    const bool agrees = hello.value(QLatin1StringView("result"))
                            .toObject()
                            .value(QLatin1StringView("protocolVersion"))
                            .toString() == QLatin1StringView("2025-06-18");

    const QJsonArray tools =
        payload(ask(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", token))
            .value(QLatin1StringView("result"))
            .toObject()
            .value(QLatin1StringView("tools"))
            .toArray();
    const bool offers = !tools.isEmpty();

    // A notification is acknowledged, not answered -- and the acknowledgement
    // is a status line like any other, with its own reason phrase.
    const bool acknowledges =
        ask(R"({"jsonrpc":"2.0","method":"notifications/initialized"})", token)
            .startsWith("HTTP/1.1 202 Accepted\r\n");

    const QJsonObject called = payload(ask(R"({"jsonrpc":"2.0","id":3,"method":"tools/call",)"
                                           R"("params":{"name":"editor_status"}})",
                                           token))
                                   .value(QLatin1StringView("result"))
                                   .toObject();
    // The answer has to be about THIS window, not a shape that would parse for
    // any editor: the run's state is what the window is holding right now.
    const bool answers = !called.value(QLatin1StringView("isError")).toBool() &&
                         called.value(QLatin1StringView("structuredContent"))
                             .toObject()
                             .value(QLatin1StringView("run"))
                             .toObject()
                             .contains(QLatin1StringView("state"));

    // The debugger, driven the way an agent drives it. Only with an addon to
    // run (AOUI_DEMO beside AOUI_MCP, which is how the gate launches this).
    //
    // A stop is a nested event loop INSIDE the pump that is waiting for
    // run_start's answer, so everything asked at the stop is asked from a
    // timer that fires in that loop -- which is exactly where a real agent's
    // next request is served from.
    const auto call = [&ask, &payload, &token](const char* name, const QJsonObject& arguments) {
        const QJsonObject request{
            {QLatin1StringView("jsonrpc"), QStringLiteral("2.0")},
            {QLatin1StringView("id"), 9},
            {QLatin1StringView("method"), QStringLiteral("tools/call")},
            {QLatin1StringView("params"),
             QJsonObject{{QLatin1StringView("name"), QString::fromLatin1(name)},
                         {QLatin1StringView("arguments"), arguments}}}};
        const QJsonObject result =
            payload(ask(QJsonDocument(request).toJson(QJsonDocument::Compact), token))
                .value(QLatin1StringView("result"))
                .toObject();
        return result.value(QLatin1StringView("isError")).toBool()
                   ? QJsonObject()
                   : result.value(QLatin1StringView("structuredContent")).toObject();
    };
    bool debugs = !m_doc->isOpen();
    if (m_doc->isOpen()) {
        int stops = 0;
        bool sawTheStop = false;
        bool sawTheFrame = false;
        bool evaluated = false;
        bool statusNamesIt = false;
        bool windowSawTheStop = false;
        QMetaObject::Connection atStop =
            connect(m_emuSession, &EmulatorSession::stoppedAt, this, [&, this] {
                ++stops;
                QTimer::singleShot(0, this, [&] {
                    sawTheStop =
                        call("debug_wait", {}).value(QLatin1StringView("stopped")).toBool();
                    sawTheFrame = !call("debug_stack", {})
                                       .value(QLatin1StringView("frames"))
                                       .toArray()
                                       .isEmpty();
                    evaluated = call("debug_evaluate",
                                     {{QLatin1StringView("expression"), QStringLiteral("1 + 1")}})
                                    .value(QLatin1StringView("value"))
                                    .toObject()
                                    .value(QLatin1StringView("value"))
                                    .toString() == QLatin1StringView("2");
                    statusNamesIt = call("run_status", {}).contains(QLatin1StringView("stop"));
                    // The window heard of the stop too: its bar names the
                    // place. (For five releases it did not -- the connection
                    // was made before the session it listens to existed.)
                    windowSawTheStop =
                        m_debugWhereBar != nullptr && m_debugWhereBar->text() != tr("not stopped");
                    static_cast<void>(call("debug_resume", {{QLatin1StringView("command"),
                                                             QStringLiteral("continue")}}));
                });
            });
        const QJsonObject armed =
            call("break_add", {{QLatin1StringView("kind"), QStringLiteral("line")},
                               {QLatin1StringView("chunk"), QStringLiteral("Scripts/Demo.lua")},
                               {QLatin1StringView("line"), 3}});
        // An agent's breakpoint is the session's breakpoint -- and the gutter's
        // and the dock's, which is what the signal is for.
        const bool armedIt =
            armed.value(QLatin1StringView("kind")).toString() == QLatin1StringView("line") &&
            !m_emuSession->breakpoints().empty();
        const QJsonObject started = call("run_start", {{QLatin1StringView("debugging"), true}});
        const bool boxFollowed = m_emuSession->debugging() == EmulatorSession::Debugging::On;
        // A wait on a run that is past its breakpoints is answered by the run
        // ending, not by the clock. The stop is asked for a moment later, so it
        // lands while debug_wait is pending -- well inside the wait's own
        // timeout, which is what would answer if the run's end did not.
        QTimer::singleShot(kMcpStopAfter, this, [this] { stopEmulator(); });
        const QJsonObject ended =
            call("debug_wait", {{QLatin1StringView("timeout_ms"), kMcpPatienceMs}});
        const bool endAnswers =
            !ended.isEmpty() && !ended.value(QLatin1StringView("stopped")).toBool() &&
            ended.value(QLatin1StringView("state")).toString() == QLatin1StringView("stopped");
        disconnect(atStop);
        // Left as found: the set is stored with the addon, and the next launch
        // of this gate must not start with a breakpoint this one armed.
        while (!m_emuSession->breakpoints().empty() &&
               !call("break_remove", {{QLatin1StringView("index"), 0}}).isEmpty()) {
        }
        // A second run, with nobody watching it: run_eval is the other door
        // into the addon's Lua, and the run owns up to it without a debugger.
        // The first run could not show this -- its debug_evaluate had already
        // touched it.
        const QLatin1StringView touchedKey("touchedTheRun");
        const bool plainStarted = !call("run_start", {}).isEmpty();
        const QJsonObject clean = call("run_status", {});
        const QJsonObject poked =
            call("run_eval", {{QLatin1StringView("lua"), QStringLiteral("1 + 1")}});
        const QJsonObject after = call("run_status", {});
        static_cast<void>(call("run_stop", {}));
        const bool evalOwnsUp =
            plainStarted && clean.contains(touchedKey) && !clean.value(touchedKey).toBool() &&
            poked.value(touchedKey).toBool() && after.value(touchedKey).toBool();
        // A third run, for the logpoint: it never stops, so the only place an
        // agent can read what it wrote is run_log's own "debugger" list.
        static_cast<void>(
            call("break_add", {{QLatin1StringView("kind"), QStringLiteral("seam")},
                               {QLatin1StringView("seam"), QStringLiteral("script")},
                               {QLatin1StringView("log_message"), QStringLiteral("said {1 + 1}")}}));
        static_cast<void>(call("run_start", {{QLatin1StringView("debugging"), true}}));
        const bool logpointIsRead = call("run_log", {})
                                        .value(QLatin1StringView("debugger"))
                                        .toArray()
                                        .contains(QJsonValue(QStringLiteral("said 2")));
        static_cast<void>(call("run_stop", {}));
        while (!m_emuSession->breakpoints().empty() &&
               !call("break_remove", {{QLatin1StringView("index"), 0}}).isEmpty()) {
        }
        debugs = armedIt && !started.isEmpty() && stops > 0 && sawTheStop && sawTheFrame &&
                 evaluated && statusNamesIt && windowSawTheStop && boxFollowed && endAnswers &&
                 evalOwnsUp && logpointIsRead && m_emuSession->breakpoints().empty();
        if (!debugs) {
            log(tr("MCP debug: eval owns up %1, window %2, logpoint %3")
                    .arg(int{evalOwnsUp})
                    .arg(int{windowSawTheStop})
                    .arg(int{logpointIsRead}),
                LogLevel::Error);
            log(tr("MCP debug: armed %1, started %2, stops %3, wait %4, stack %5, evaluate %6, "
                   "status %7, switch %8, end %9")
                    .arg(int{armedIt})
                    .arg(int{!started.isEmpty()})
                    .arg(stops)
                    .arg(int{sawTheStop})
                    .arg(int{sawTheFrame})
                    .arg(int{evaluated})
                    .arg(int{statusNamesIt})
                    .arg(int{boxFollowed})
                    .arg(int{endAnswers}),
                LogLevel::Error);
        }
    }

    const bool ok = refusesStrangers && agrees && offers && acknowledges && answers && debugs;
    log(tr("MCP: token %1, initialize %2, tools %3, notification %4, call %5, debug %6%7")
            .arg(int{refusesStrangers})
            .arg(int{agrees})
            .arg(tools.size())
            .arg(int{acknowledges})
            .arg(int{answers})
            .arg(m_doc->isOpen() ? int{debugs} : -1)
            .arg(ok ? QStringLiteral(" — ok") : QStringLiteral(" — FAILED")),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_PLUGINS=1 (+ AOUI_PLUGINS_DIR): the plugin platform in the window that
// hosts it. The plugin is written by this probe rather than shipped, so what is
// checked is the road from a folder on disk to a menu item that runs Lua --
// which is the whole feature.
namespace {

// The demo plugin both the self-test and the documentation frame use. One
// source, because a picture of a feature and the test of that feature
// disagreeing about what the feature is would be the worst of both.
[[nodiscard]] bool writeDemoPlugin(const QDir& folder) {
    if (!QDir().mkpath(folder.absolutePath()))
        return false;
    QFile file(folder.absoluteFilePath(QStringLiteral("demo.lua")));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(
               QStringLiteral(
                   "seen = 0\n"
                   "return {\n"
                   "  Id = \"demo\",\n"
                   "  Name = \"Demo\",\n"
                   "  Version = \"1.0.0\",\n"
                   "  hooks = { canvas = { selectionChanged = function(names)\n"
                   "      seen = seen + 1\n"
                   "  end }, emulator = { logged = function(line)\n"
                   "      if line.text == 'Queued log probe' then sawQueuedLog = true end\n"
                   "      if line.text == 'Previous run log probe' then sawPreviousRun = true end\n"
                   "  end } },\n"
                   "  setup = function()\n"
                   "    local a = aoui.async\n"
                   "    asyncRan = false\n"
                   "    a.sync(function() asyncRan = true end)()\n"
                   "    aoui.ui.dock(\"stats\", {\n"
                   "      title = \"Demo panel\",\n"
                   "      layout = { \"Column\",\n"
                   "        { \"Label\", id = \"line\", text = \"nothing yet\" },\n"
                   "        { \"Row\", { \"Button\", text = \"Go\", onClick = function() end },\n"
                   "                  { \"Stretch\" } },\n"
                   "        { \"Table\", id = \"rows\", headers = { \"A\", \"B\" },\n"
                   "          rows = { { \"1\", \"one\" }, { \"2\", \"two\" } } },\n"
                   "      },\n"
                   "    })\n"
                   "    badPanel = select(2, aoui.ui.dock(\"bad\",\n"
                   "      { layout = { \"Column\", { \"Nonesuch\" } } })) ~= nil\n"
                   "    aoui.action.create(\"speak\", {\n"
                   "      title = \"Demo says something\",\n"
                   "      onTrigger = function()\n"
                   "        aoui.log(\"the demo plugin was asked to speak\")\n"
                   "        local done, why = aoui.document.save()\n"
                   "        refusedWrite = done == nil and why ~= nil\n"
                   "        local text, badPath = aoui.fs.read(\"/etc/hostname\")\n"
                   "        refusedFile = text == nil and badPath ~= nil\n"
                   "        aoui.ui.set(\"stats\", \"line\", { text = \"spoken\" })\n"
                   "        panelSays = aoui.ui.get(\"stats\", \"line\") == \"spoken\"\n"
                   "        aoui.problems.set({\n"
                   "          { severity = \"warning\", category = \"Demo\", message = \"first\" "
                   "},\n"
                   "          { severity = \"info\", category = \"Demo\", message = \"second\" },\n"
                   "        })\n"
                   "      end,\n"
                   "    })\n"
                   "  end,\n"
                   "}\n")
                   .toUtf8()) > 0;
}

// Points the settings at `root` and loads what is there.
void armPlugins(PluginService& plugins, const QString& root) {
    QSettings settings;
    settings.setValue(QString(PluginService::kRootKey), root);
    settings.setValue(QString(PluginService::kEnabledKey), true);
    settings.setValue(QString(PluginService::kPluginPrefix) + QStringLiteral("demo/enabled"), true);
    plugins.reload();
}

} // namespace

void MainWindow::loadDemoPlugin(const QString& root) {
    if (m_plugins == nullptr)
        return;
    if (!writeDemoPlugin(QDir(QDir(root).absoluteFilePath(QStringLiteral("demo"))))) {
        log(tr("Plugins: cannot write the demo plugin — FAILED"), LogLevel::Error);
        return;
    }
    armPlugins(*m_plugins, root);
    // The action is triggered so the picture shows a panel with something in it
    // and rows in Problems -- an empty panel says nothing about the feature.
    m_plugins->triggerAction(QStringLiteral("demo"), QStringLiteral("speak"));
}

bool MainWindow::pluginsReachTheWindow() {
    const char* const where = std::getenv("AOUI_PLUGINS_DIR");
    if (where == nullptr || m_plugins == nullptr) {
        log(tr("Plugins: no folder given — FAILED"), LogLevel::Error);
        return false;
    }
    const QString root = QString::fromLocal8Bit(where);
    if (!writeDemoPlugin(QDir(QDir(root).absoluteFilePath(QStringLiteral("demo"))))) {
        log(tr("Plugins: cannot write the demo plugin — FAILED"), LogLevel::Error);
        return false;
    }
    armPlugins(*m_plugins, root);

    const bool loaded = m_plugins->entries().size() == 1 &&
                        m_plugins->entries().front().error.isEmpty() &&
                        m_plugins->entries().front().host != nullptr;
    // The item is a real QAction on the real menu bar, which is what gives it a
    // shortcut and a place in Ctrl+K: finding it by walking the bar is
    // therefore the honest check, not reading the service's own list.
    QAction* found = nullptr;
    if (m_pluginMenu != nullptr)
        for (QAction* const item : m_pluginMenu->actions())
            if (item->text() == QLatin1String("Demo says something"))
                found = item;
    const bool inMenu = found != nullptr;

    int rowsBefore = 0;
    if (const auto* tree = m_issuesPanel->findChild<QTreeWidget*>(); tree != nullptr)
        rowsBefore = tree->topLevelItemCount();
    if (inMenu)
        found->trigger();
    int rowsAfter = 0;
    if (const auto* tree = m_issuesPanel->findChild<QTreeWidget*>(); tree != nullptr)
        rowsAfter = tree->topLevelItemCount();
    const bool spoke = rowsAfter - rowsBefore == 2;

    // The two grants, from the plugin's own side: both are "ask" by default, so
    // both attempts come back as `nil, why` rather than as a change nobody
    // agreed to. Read out of the plugin's state, because what matters is what
    // the PLUGIN was told.
    const auto flag = [this](const char* name) {
        plugin::PluginHost* const host = m_plugins->hostOf(QStringLiteral("demo"));
        if (host == nullptr)
            return false;
        lua_State* const state = host->state();
        lua_getglobal(state, name);
        const bool set = lua_toboolean(state, -1) != 0;
        lua_pop(state, 1);
        return set;
    };
    const bool guarded = flag("refusedWrite") && flag("refusedFile");
    // The coroutine helper is there and runs -- the negative control for "the
    // module was installed" being mistaken for "the module works".
    const bool asyncRan = flag("asyncRan");
    // The panel: built, findable by the name ADS knows it by, and ASSIGNED to a
    // dock area -- an unassigned dock on Linux is an undecorated floating window
    // with no way to close it (dock_util.h), which is the trap this checks. A
    // layout naming a widget nobody has is refused rather than half-built.
    const ads::CDockWidget* const panel =
        m_dockManager->findDockWidget(QStringLiteral("plugin_demo_stats"));
    const bool paneled =
        panel != nullptr && panel->dockAreaWidget() != nullptr && flag("badPanel") &&
        flag("panelSays") &&
        m_dockManager->findDockWidget(QStringLiteral("plugin_demo_bad")) == nullptr;

    // The hook, through the window's own selection path.
    const auto heard = [this]() -> int {
        plugin::PluginHost* const host = m_plugins->hostOf(QStringLiteral("demo"));
        if (host == nullptr)
            return -1;
        lua_State* const state = host->state();
        lua_getglobal(state, "seen");
        const int count =
            lua_type(state, -1) == LUA_TNUMBER ? emu::intFromStack(state, -1) : -1;
        lua_pop(state, 1);
        return count;
    };
    const int before = heard();
    syncSelectionViews(m_doc->root());
    const bool hooked = heard() > before;

    m_emuSession->note(QStringLiteral("Queued log probe"));
    const bool logPending = !flag("sawQueuedLog");
    if (auto* host = m_plugins->hostOf(QStringLiteral("demo")))
        QCoreApplication::sendPostedEvents(host->guard(), QEvent::MetaCall);
    const bool logQueued = logPending && flag("sawQueuedLog");

    model::WidgetForm logProbeForm;
    logProbeForm.Name = "MainForm";
    model::UIAddon logProbeAddon;
    logProbeAddon.Name = "LogProbe";
    logProbeAddon.Form.target = &logProbeForm;
    const bool runStarted = m_emuSession->start(logProbeAddon);
    m_emuSession->note(QStringLiteral("Previous run log probe"));
    m_emuSession->stop();
    const bool replacementStarted = m_emuSession->start(logProbeAddon);
    if (auto* host = m_plugins->hostOf(QStringLiteral("demo")))
        QCoreApplication::sendPostedEvents(host->guard(), QEvent::MetaCall);
    const bool oldLogIgnored = runStarted && replacementStarted && !flag("sawPreviousRun");
    m_emuSession->stop();

    // The negative control: switching the plugin off takes the menu item, the
    // rows and the hook with it. A platform that only adds is not a platform.
    QSettings().setValue(QString(PluginService::kPluginPrefix) + QStringLiteral("demo/enabled"),
                         false);
    m_plugins->reload();
    // The menu keeps its three own items (New Plugin…, Open the folder, Reload)
    // whatever happens, so what "gone" means is that the PLUGIN's item is not
    // among them any more.
    const auto named = [this](const QString& title) {
        if (m_pluginMenu == nullptr)
            return false;
        const QList<QAction*> items = m_pluginMenu->actions();
        return std::ranges::any_of(items,
                                   [&title](const QAction* one) { return one->text() == title; });
    };
    const bool gone = m_plugins->actions().empty() && !named(QStringLiteral("Demo says something"));
    const int afterUnload = heard();

    const bool ok = loaded && inMenu && spoke && guarded && asyncRan && paneled && hooked && gone &&
                    logQueued && oldLogIgnored && afterUnload == -1 &&
                    m_dockManager->findDockWidget(QStringLiteral("plugin_demo_stats")) == nullptr;
    log(tr("Plugins: loaded %1, menu %2, rows %3, guarded %4, async %5, panel %6, hook %7, "
           "unloaded %8, queued log %9, previous run ignored %10%11")
            .arg(int{loaded})
            .arg(int{inMenu})
            .arg(rowsAfter - rowsBefore)
            .arg(int{guarded})
            .arg(int{asyncRan})
            .arg(int{paneled})
            .arg(int{hooked})
            .arg(int{gone})
            .arg(int{logQueued})
            .arg(int{oldLogIgnored})
            .arg(ok ? QStringLiteral(" — ok") : QStringLiteral(" — FAILED")),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

// AOUI_MACROS=1: recording, replay and export, over a real document.
//
// The oracle is deliberately not "the same number of steps came back": it is
// the GRAPH. A macro that replayed into a different tree while counting the
// same steps is exactly the failure worth catching, and the widget names after
// a replay are a fact the recording cannot fake.
bool MainWindow::macrosReplayWhatTheyRecorded() {
    const model::Widget* const form = targetParentWidget();
    if (form == nullptr || m_plugins == nullptr) {
        log(tr("Macros: no form to work on — FAILED"), LogLevel::Error);
        return false;
    }
    const QString parent = QString::fromStdString(form->Name);
    plugin::CommandRegistry& commands = m_plugins->commands();

    m_plugins->startRecording(QStringLiteral("probe"));
    const bool selected =
        commands.run(QStringLiteral("canvas.select"), {{QStringLiteral("widget"), parent}})
            .has_value();
    const auto added = commands.run(QStringLiteral("document.addWidget"),
                                    {{QStringLiteral("parent"), parent},
                                     {QStringLiteral("tag"), QStringLiteral("WidgetPanel")},
                                     {QStringLiteral("name"), QStringLiteral("MacroOne")}});
    const bool renamed = commands
                             .run(QStringLiteral("document.renameWidget"),
                                  {{QStringLiteral("widget"), QStringLiteral("MacroOne")},
                                   {QStringLiteral("name"), QStringLiteral("MacroTwo")}})
                             .has_value();
    // A read is deliberately NOT recorded: a macro of questions replays to
    // nothing, and this is the negative control for that rule.
    const bool asked = commands.run(QStringLiteral("document.info"), {}).has_value();
    const plugin::Macro macro = m_plugins->stopRecording();
    // Three: the two edits and the one selection. The reads are not recorded,
    // and neither are the selections the edits themselves caused.
    const bool recorded =
        selected && added.has_value() && renamed && asked && macro.events.size() == 3;
    if (!recorded)
        log(QStringLiteral("Macros probe: select=%1 add=%2 (%3) rename=%4 info=%5 events=%6")
                .arg(int{selected})
                .arg(int{added.has_value()})
                .arg(added.has_value() ? added->toString() : added.error())
                .arg(int{renamed})
                .arg(int{asked})
                .arg(macro.events.size()),
            LogLevel::Error);

    // Undo everything the recording did, so the replay starts where it started.
    const QString afterRecord = QString::fromStdString(form->Name);
    static_cast<void>(afterRecord);
    while (m_propModel->undoStack()->canUndo())
        m_propModel->undoStack()->undo();
    const std::size_t before = emu::WidgetRegistry::childrenOf(*form).size();

    const bool replayed = m_plugins->play(macro).has_value();
    const std::vector<model::Widget*> after = emu::WidgetRegistry::childrenOf(*form);
    const bool sameGraph =
        after.size() == before + 1 && std::ranges::any_of(after, [](const model::Widget* one) {
            return one != nullptr && one->Name == "MacroTwo";
        });

    // The file round trip: what is written is what comes back.
    const QString file =
        QDir(PluginService::macroDir()).absoluteFilePath(QStringLiteral("probe.json"));
    const bool wrote = m_plugins->writeMacro(macro, file).has_value();
    const std::expected<plugin::Macro, QString> back = m_plugins->readMacro(file);
    const bool roundTrip = wrote && back.has_value() && back->events.size() == 3 &&
                           back->events.at(1).args.value(QStringLiteral("name")).toString() ==
                               QStringLiteral("MacroOne");

    // And it prints as a plugin the scan accepts: the whole reason a command's
    // id is its Lua path.
    // Its own leftovers from a previous run are the probe's to clear: exporting
    // refuses to write over a folder that exists, which is the right answer for
    // a person and the wrong one for a test that runs twice.
    static_cast<void>(
        QDir(QDir(m_plugins->root()).absoluteFilePath(QStringLiteral("recorded-probe")))
            .removeRecursively());
    const std::expected<QString, QString> exported =
        m_plugins->exportAsPlugin(macro, QStringLiteral("recorded-probe"));
    bool printsAsPlugin = exported.has_value();
    if (printsAsPlugin) {
        const plugin::ScanResult found = plugin::scanPlugins(m_plugins->root());
        printsAsPlugin = found.problems.empty() &&
                         std::ranges::any_of(found.ordered, [](const plugin::PluginSpec& one) {
                             return one.id == QLatin1String("recorded-probe");
                         });
    }

    // Put the document back and mark it clean before anybody asks. A probe that
    // leaves unsaved work behind meets the close question on the way out, and
    // that question is a MODAL dialog with nobody headless to answer it -- the
    // same trap the autosave milestone hit, found here the same way (a run that
    // printed "ok" and then hung until its timeout).
    while (m_propModel->undoStack()->canUndo())
        m_propModel->undoStack()->undo();
    m_propModel->undoStack()->setClean();

    const bool ok = recorded && replayed && sameGraph && roundTrip && printsAsPlugin;
    log(tr("Macros: recorded %1, replayed %2, graph %3, file %4, plugin %5%6")
            .arg(int{recorded})
            .arg(int{replayed})
            .arg(int{sameGraph})
            .arg(int{roundTrip})
            .arg(int{printsAsPlugin})
            .arg(ok ? QStringLiteral(" — ok") : QStringLiteral(" — FAILED")),
        ok ? LogLevel::Info : LogLevel::Error);
    return ok;
}

} // namespace aoui::app
