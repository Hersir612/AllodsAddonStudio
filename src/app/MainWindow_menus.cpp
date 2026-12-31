// MainWindow, часть «меню, тулбар и локатор»: buildMenusAndToolbar() строит
// меню Edit/View/Tools/Emulator/Help, главный тулбар, автообновление и
// PlacementToolbar; buildLocator() — Ctrl+K-попап и все его фильтры.

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include <DockWidget.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStyle>
#include <QToolBar>

#include "app/AddonDocument.h"
#include "app/AddonFileWatch.h"
#include "app/CanvasMinimap.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/IssuesPanel.h"
#include "app/LocatorPopup.h"
#include "app/LspClient.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PlacementToolbar.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/RulerBar.h"
#include "app/ScriptEditor.h"
#include "app/SettingsDialog.h"
#include "app/StatesStrip.h"
#include "app/UsagesView.h"
#include "app/addon_tools.h"
#include "app/dock_util.h"
#include "app/locator.h"
#include "app/mainwindow_detail.h"
#include "app/pak_locator.h"
#include "app/pak_session.h"
#include "app/perspectives.h"
#include "app/script_check.h"
#include "app/settings_util.h"
#include "app/tasks.h"
#include "app/theme.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "emu/debugger.h"
#include "io/api_docs.h"
#include "io/pak_index.h" // the index the pak scope searches, when one is built
#include "io/project.h"
#include "model/widget.h"
#include "model/widget_placement.h"
#include "render/arrange.h"
#include "render/button_state.h"
#include "render/canvas_style.h"
#include "update/UpdateChecker.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// Breathing room around a bare label sat between toolbar buttons.
constexpr int kToolbarLabelMargin = 8;

// Scan once per opening, even if the user types faster than a directory walk.
// The accept closures in the candidates are only invoked by the GUI thread.
using Candidates = QList<LocatorFilter::Candidate>;
LocatorFilter::Provider diskFilter(LocatorPopup* popup, const AddonDocument* doc,
                                   const QString& key,
                                   std::function<Candidates(const fs::path&)> scan) {
    struct Cache {
        fs::path path;
        Candidates rows;
        int generation = 0;
    };
    const auto cache = std::make_shared<Cache>();
    QObject::connect(popup, &LocatorPopup::opened, popup, [cache] {
        cache->path.clear();
        cache->rows.clear();
        ++cache->generation;
    });
    return [popup, doc, key, scan = std::move(scan), cache] {
        if (!doc->isOpen() || !doc->project())
            return Candidates{};
        const auto dir = doc->project()->location();
        if (!Tasks::current())
            return scan(dir);
        if (cache->path != dir) {
            cache->path = dir;
            cache->rows.clear();
            const auto rows = std::make_shared<Candidates>();
            schedule(popup, {.title = MainWindow::tr("Searching…"),
                             .work = [rows, dir, scan](base::Job&) { *rows = scan(dir); },
                             .ready =
                                 [popup, doc, cache, rows, dir, gen = ++cache->generation] {
                                     if (gen != cache->generation || !doc->isOpen() ||
                                         doc->project()->location() != dir)
                                         return;
                                     cache->rows = std::move(*rows);
                                     if (popup->isVisible())
                                         popup->refresh();
                                 },
                             .key = key});
        }
        return cache->rows;
    };
}

} // namespace

// The menus after File, the main toolbar and the debugger's own toolbar. One
// function of 767 lines until it was cut where no local variable crossed. The
// first section stays long for a reason: the toolbar at its end is built from
// the very actions the menus above it made (undo, redo, x-ray, the screen
// presets), so they are one scope until those actions become members.
void MainWindow::buildMenusAndToolbar() {
    buildEditViewAndRunMenusWithToolbar();
    buildToolsMenu();
    buildDebugToolbarHelpMenuAndPlacementBar();
}

void MainWindow::buildEditViewAndRunMenusWithToolbar() {
    ToolbarParts parts;
    buildEditMenu(parts);

    // View menu: inspector and canvas aids (built here, after the model/canvas).
    QMenu* view = menuBar()->addMenu(tr("&View"));
    addPanelMenus(*view);
    addCanvasViewActions(*view, parts);
    addCanvasAidActions(*view);
    addResolutionAndStateMenus(*view, parts);
    addLanguageBackendAndThemeMenus(*view);
    addWatchAndPerspectiveMenus(*view);

    buildMainToolbar(parts);
}

void MainWindow::buildEditMenu(ToolbarParts& parts) {
    // Edit menu: undo/redo of inspector property edits (built here, after the
    // model exists; the File menu was added in buildMenu).
    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    QAction* undo = m_propModel->undoStack()->createUndoAction(this, tr("&Undo"));
    undo->setShortcut(QKeySequence::Undo);
    undo->setIcon(QIcon::fromTheme(QIcon::ThemeIcon::EditUndo,
                                   style()->standardIcon(QStyle::SP_ArrowBack)));
    QAction* redo = m_propModel->undoStack()->createRedoAction(this, tr("&Redo"));
    redo->setShortcut(QKeySequence::Redo);
    redo->setIcon(QIcon::fromTheme(QIcon::ThemeIcon::EditRedo,
                                   style()->standardIcon(QStyle::SP_ArrowForward)));
    // Kept, because they have to be switched off while a run owns the canvas:
    // the stack is the DOCUMENT's, and undoing into it mid-run would put the
    // pre-run shape of a graph back over one the scripts have moved on from.
    // (Recording is refused by requireEditable; this closes the other half --
    // commands recorded BEFORE the run started are still on the stack.)
    m_actUndo = undo;
    m_actRedo = redo;
    edit->addAction(undo);
    edit->addAction(redo);
    edit->addSeparator();
    m_actAddWidget = edit->addAction(tr("&Add Widget…"), QKeySequence(Qt::CTRL | Qt::Key_Return),
                                     this, &MainWindow::addWidget);
    edit->addAction(tr("Create Widget &File…"),
                    QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), this,
                    &MainWindow::createWidgetFile);
    edit->addAction(tr("&Import Texture from Image…"), this, &MainWindow::importTexture);
    edit->addAction(tr("Add &Sounds to the Addon…"), this, &MainWindow::importSounds);
    // From here down to "Find Usages", the actions about ONE widget are also
    // the right-click menu of the tree and of the canvas (showWidgetContextMenu):
    // each is noted as it is made, a null for every separator between them.
    QAction* const rename = edit->addAction(tr("Re&name Widget…"), QKeySequence(Qt::Key_F2), this,
                                            &MainWindow::renameWidget);
    QAction* const remove =
        edit->addAction(tr("&Delete Widget"), QKeySequence::Delete, this, &MainWindow::deleteWidget);
    edit->addSeparator();
    QAction* const copy =
        edit->addAction(tr("&Copy Widget"), QKeySequence::Copy, this, &MainWindow::copyWidget);
    QAction* const paste =
        edit->addAction(tr("&Paste Widget"), QKeySequence::Paste, this, &MainWindow::pasteWidget);
    QAction* const duplicate =
        edit->addAction(tr("D&uplicate Widget"), QKeySequence(Qt::CTRL | Qt::Key_D), this,
                        &MainWindow::duplicateWidget);
    edit->addSeparator();
    QAction* const copyProps =
        edit->addAction(tr("Cop&y Properties"), this, &MainWindow::copyProperties);
    QAction* const pasteProps =
        edit->addAction(tr("Paste Propert&ies"), this, &MainWindow::pasteProperties);
    // The style brush: arm it on a source widget; the NEXT selection
    // receives the copied style as one undoable paste, then the brush drops.
    m_formatPainter = edit->addAction(tr("Style &Brush (apply to next selection)"));
    m_formatPainter->setCheckable(true);
    m_formatPainter->setIconText(tr("Brush"));
    m_formatPainter->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
    connect(m_formatPainter, &QAction::toggled, this, [this](bool on) {
        if (!on) {
            m_brushSource = nullptr;
            return;
        }
        auto* w = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
        if (w == nullptr) {
            hint(tr("Select the widget to copy the style FROM, then arm the brush."));
            m_formatPainter->setChecked(false);
            return;
        }
        m_doc->copyProperties(*w);
        m_brushSource = w;
        log(tr("Style brush armed with %1 — select the widget to paint.")
                .arg(QString::fromStdString(w->Name.empty() ? w->file : w->Name)));
    });
    edit->addAction(tr("E&xtract as Prototype…"), this, &MainWindow::extractToPrototype);
    edit->addSeparator();
    // Stacking order among siblings (Children order breaks Priority ties).
    QMenu* order = edit->addMenu(tr("&Order"));
    order->addAction(tr("Bring to &Front"),
                     QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight), this,
                     [this] { reorderSelectedWidget(ReorderMove::ToFront); });
    order->addAction(tr("&Raise"), QKeySequence(Qt::CTRL | Qt::Key_BracketRight), this,
                     [this] { reorderSelectedWidget(ReorderMove::Raise); });
    order->addAction(tr("&Lower"), QKeySequence(Qt::CTRL | Qt::Key_BracketLeft), this,
                     [this] { reorderSelectedWidget(ReorderMove::Lower); });
    order->addAction(tr("Send to &Back"),
                     QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft), this,
                     [this] { reorderSelectedWidget(ReorderMove::ToBack); });
    QAction* const enter =
        edit->addAction(tr("Enter &Widget"), QKeySequence(Qt::CTRL | Qt::Key_E), this, [this] {
            if (auto* w = dynamic_cast<model::Widget*>(m_treePanel->currentObject()))
                drillTo(w);
        });

    // Arrange: align / distribute / same-size over the canvas multi-selection.
    QMenu* arrange = edit->addMenu(tr("&Arrange Selection"));
    using AO = render::ArrangeOp;
    struct ArrangeAction {
        const char* label;
        AO op;
    };
    static constexpr std::array kArrange = {
        ArrangeAction{.label = QT_TR_NOOP("Align &Left"), .op = AO::AlignLeft},
        ArrangeAction{.label = QT_TR_NOOP("Align &Right"), .op = AO::AlignRight},
        ArrangeAction{.label = QT_TR_NOOP("Align Centers (&Horizontal)"), .op = AO::AlignHCenter},
        ArrangeAction{.label = QT_TR_NOOP("Align &Top"), .op = AO::AlignTop},
        ArrangeAction{.label = QT_TR_NOOP("Align &Bottom"), .op = AO::AlignBottom},
        ArrangeAction{.label = QT_TR_NOOP("Align Centers (&Vertical)"), .op = AO::AlignVCenter},
        ArrangeAction{.label = QT_TR_NOOP("&Distribute Horizontally"), .op = AO::DistributeH},
        ArrangeAction{.label = QT_TR_NOOP("D&istribute Vertically"), .op = AO::DistributeV},
        ArrangeAction{.label = QT_TR_NOOP("Same &Width (as active)"), .op = AO::SameWidth},
        ArrangeAction{.label = QT_TR_NOOP("Same &Height (as active)"), .op = AO::SameHeight},
    };
    for (const ArrangeAction& a : kArrange) {
        const AO op = a.op;
        arrange->addAction(tr(a.label), this, [this, op] { m_render->arrangeSelection(op); });
    }

    // Ctrl+F belongs to whatever has the focus. Routed HERE rather than by a
    // second shortcut inside the script editor: two actions on one sequence are
    // ambiguous, and Qt then fires neither.
    edit->addAction(tr("&Find"), QKeySequence::Find, this, [this] {
        if (m_scriptEditor != nullptr && QApplication::focusWidget() != nullptr &&
            m_scriptEditor->isAncestorOf(QApplication::focusWidget())) {
            m_scriptEditor->showFindBar();
            return;
        }
        showDock(m_treeDock); // make sure the pane is visible
        m_treePanel->focusFilter();
    });
    // Everything the script editor does to text, under one submenu: the
    // actions are its own, and they only fire while the Scripts dock has the
    // keyboard, so the canvas keeps Delete, Ctrl+C and the rest.
    if (m_scriptEditor != nullptr)
        edit->addMenu(m_scriptEditor->scriptMenu());
    QAction* const usages =
        edit->addAction(tr("Find &Usages"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U), this,
                        &MainWindow::findUsages);
    m_actPasteWidget = paste;
    m_actFindUsages = usages;
    m_widgetMenuActions = {m_actAddWidget, nullptr,   rename,    remove,     nullptr,
                           copy,           paste,     duplicate, nullptr,    copyProps,
                           pasteProps,     nullptr,   order->menuAction(),   enter,
                           nullptr,        usages};
    edit->addAction(tr("Find in &Files…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), this,
                    &MainWindow::findInFiles);
    edit->addAction(tr("&Locator…"), QKeySequence(Qt::CTRL | Qt::Key_K), this,
                    [this] { m_locator->open(); });
    parts.undo = undo;
    parts.redo = redo;
}

void MainWindow::addPanelMenus(QMenu& view) {
    // Dock-pane toggles (ADS keeps each action in sync with its dock) -- every
    // panel the window has, in the order the layout reads: columns, then the
    // bottom strip. A permanent panel has nothing to toggle; its entry brings
    // it forward instead.
    QMenu* panels = view.addMenu(tr("&Panels"));
    for (ads::CDockWidget* const dock :
         {m_treeDock,    m_editorDock,    m_textureDock, m_scriptDock, m_propsDock,
          m_paletteDock, m_referenceDock, m_pakDock,     m_outputDock, m_issuesDock,
          m_emuDock,     m_soundDock,     m_textDock,    m_diffDock,   m_localeDock,
          m_historyDock, m_usagesDock,    m_searchDock,  m_corpusDock, m_dependenciesDock,
          m_apiHelpDock}) {
        if (isDockPermanent(*dock))
            panels->addAction(dock->windowTitle(), this, [this, dock] { showDock(dock); });
        else
            panels->addAction(dock->toggleViewAction());
    }

    // Go to Panel: Alt+1…9 for the panels a session lives in. Hidden → shown
    // and focused; behind another tab → raised and focused; focused → hidden.
    QMenu* goTo = view.addMenu(tr("&Go to Panel"));
    const std::array<std::pair<ads::CDockWidget*, QString>, 9> numbered = {{
        {m_treeDock, tr("Tree")},
        {m_editorDock, tr("Editor")},
        {m_propsDock, tr("Properties")},
        {m_scriptDock, tr("Scripts")},
        {m_emuDock, tr("Emulator")},
        {m_issuesDock, tr("Problems")},
        {m_outputDock, tr("Output")},
        {m_searchDock, tr("Search")},
        {m_pakDock, tr("Game Paks")},
    }};
    for (std::size_t i = 0; i < numbered.size(); ++i) {
        ads::CDockWidget* const dock = numbered.at(i).first;
        goTo->addAction(
                numbered.at(i).second,
                QKeySequence(Qt::ALT | static_cast<Qt::Key>(Qt::Key_1 + static_cast<int>(i))), this,
                [this, dock] { goToDock(dock); })
            ->setProperty("aouiNavigation", true);
    }
    view.addSeparator();
}

void MainWindow::addCanvasViewActions(QMenu& view, ToolbarParts& parts) {
    QAction* hideEmpty = view.addAction(tr("Hide &Empty Properties"));
    hideEmpty->setCheckable(true);
    connect(hideEmpty, &QAction::toggled, this,
            [this](bool on) { m_propModel->setHideEmpty(on); });

    QAction* xray = view.addAction(tr("&X-Ray (see-through layers)"));
    xray->setIconText(tr("X-Ray")); // short label on the toolbar
    xray->setCheckable(true);
    connect(xray, &QAction::toggled, this, [this](bool on) { m_render->setXRay(on); });

    QAction* isolate = view.addAction(tr("&Isolate Selection"));
    isolate->setIconText(tr("Isolate"));
    isolate->setCheckable(true);
    connect(isolate, &QAction::toggled, this, [this](bool on) { m_render->setIsolate(on); });

    // Repeat preview: ghost N copies of the selection stacked below (list preview).
    QMenu* repeatMenu = view.addMenu(tr("&Repeat Preview"));
    auto* repeatGroup = new QActionGroup(this);
    for (const int n : {0, 3, 5, 10}) {
        QAction* a = repeatMenu->addAction(n == 0 ? tr("Off") : tr("%1 copies").arg(n));
        a->setCheckable(true);
        a->setChecked(n == 0);
        repeatGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, n] { m_render->setRepeatPreview(n > 1, n); });
    }

    // Camera: fit shortcuts (double-click on the canvas also fits all).
    view.addAction(tr("Fit &All"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_0), this,
                   [this] { m_render->fitAll(); })
        ->setProperty("aouiNavigation", true);
    view.addAction(tr("Fit Select&ion"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_I), this,
                   [this] { m_render->fitSelection(); })
        ->setProperty("aouiNavigation", true);
    // Zoom by steps. The wheel has always zoomed; these exist because the
    // percentage is now readable (it flashes over the canvas and stands in the
    // navigator's header), and a readable number invites setting it exactly.
    constexpr float kZoomStep = 1.25f;
    view.addAction(tr("Zoom &In"), QKeySequence::ZoomIn, this,
                   [this] { m_render->setZoom(m_render->zoom() * kZoomStep); })
        ->setProperty("aouiNavigation", true);
    view.addAction(tr("Zoom &Out"), QKeySequence::ZoomOut, this,
                   [this] { m_render->setZoom(m_render->zoom() / kZoomStep); })
        ->setProperty("aouiNavigation", true);
    view.addAction(tr("&Actual Size (100%)"), QKeySequence(Qt::CTRL | Qt::Key_0), this,
                   [this] { m_render->setZoom(1.0f); })
        ->setProperty("aouiNavigation", true);
    view.addSeparator();
    parts.xray = xray;
    parts.isolate = isolate;
}

void MainWindow::addCanvasAidActions(QMenu& view) {
    // Grid + rulers: canvas aids in the virtual coordinates placements use.
    const QSettings settings;
    // The navigator: shown by its own setting, not by the dock layout — it is
    // not a dock, so ADS's saved state knows nothing about it.
    m_actMinimap = view.addAction(tr("&Navigator"));
    m_actMinimap->setCheckable(true);
    m_actMinimap->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_N));
    connect(m_actMinimap, &QAction::toggled, this, [this](bool on) {
        QSettings s;
        setValueWithDefault(s, QStringLiteral("canvas/navigator"), on, false);
        if (on)
            m_minimap->showAndRestore();
        else
            m_minimap->hide();
    });
    m_actMinimap->setChecked(settings.value(QStringLiteral("canvas/navigator"), false).toBool());
    // AOUI_NAVIGATOR=1: show it for a screenshot WITHOUT recording the choice.
    // The action's own handler persists the setting, and a shot that left the
    // navigator switched on would put it into every frame shot after it.
    if (qEnvironmentVariableIsSet("AOUI_NAVIGATOR")) {
        const QSignalBlocker block(m_actMinimap);
        m_actMinimap->setChecked(true);
        m_minimap->showAndRestore();
    }
    // Which way the tree and the canvas follow each other. Both is what the
    // editor has always done; the one-way modes exist for walking one of the
    // two without dragging the other along -- reading down a long tree while
    // the canvas stays on the widget being worked on, or the reverse.
    QMenu* syncMenu = view.addMenu(tr("Selection S&ync"));
    auto* syncGroup = new QActionGroup(this);
    struct SyncItem {
        SelectionSync mode;
        QString label;
        QString key;
    };
    const std::array kSyncItems = {SyncItem{.mode = SelectionSync::Both,
                                            .label = tr("&Both ways"),
                                            .key = QStringLiteral("both")},
                                   SyncItem{.mode = SelectionSync::TreeFollowsCanvas,
                                            .label = tr("&Tree follows the canvas"),
                                            .key = QStringLiteral("treeFollowsCanvas")},
                                   SyncItem{.mode = SelectionSync::CanvasFollowsTree,
                                            .label = tr("&Canvas follows the tree"),
                                            .key = QStringLiteral("canvasFollowsTree")}};
    const QString storedSync =
        settings.value(QStringLiteral("canvas/selectionSync"), kSyncItems.front().key).toString();
    for (const SyncItem& item : kSyncItems) {
        QAction* action = syncMenu->addAction(item.label);
        action->setCheckable(true);
        action->setChecked(item.key == storedSync);
        if (action->isChecked())
            m_selectionSync = item.mode;
        syncGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, item] {
            m_selectionSync = item.mode;
            QSettings s;
            setValueWithDefault(s, QStringLiteral("canvas/selectionSync"), item.key,
                                QStringLiteral("both"));
        });
    }
    QAction* checker = view.addAction(tr("Chec&kerboard Background"));
    checker->setCheckable(true);
    checker->setChecked(settings.value(QStringLiteral("canvas/checkerBg"), false).toBool());
    m_render->setCheckerBackground(checker->isChecked());
    connect(checker, &QAction::toggled, this, [this](bool on) {
        QSettings s;
        setValueWithDefault(s, QStringLiteral("canvas/checkerBg"), on, false);
        m_render->setCheckerBackground(on);
    });
    QAction* wireframe = view.addAction(tr("&Widget Outlines"));
    wireframe->setCheckable(true);
    wireframe->setStatusTip(
        tr("A thin rectangle round every widget while editing. A run never draws it."));
    wireframe->setChecked(settings.value(QStringLiteral("canvas/wireframe"), true).toBool());
    const auto wireframeFor = [](bool on) {
        return on ? render::Wireframe::Shown : render::Wireframe::Hidden;
    };
    m_render->setWireframe(wireframeFor(wireframe->isChecked()));
    connect(wireframe, &QAction::toggled, this, [this, wireframeFor](bool on) {
        QSettings s;
        setValueWithDefault(s, QStringLiteral("canvas/wireframe"), on, true);
        m_render->setWireframe(wireframeFor(on));
    });
    QAction* grid = view.addAction(tr("Show Gri&d"));
    grid->setCheckable(true);
    grid->setChecked(settings.value(QStringLiteral("canvas/grid"), false).toBool());
    m_render->setGridVisible(grid->isChecked());
    connect(grid, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("canvas/grid"), on);
        m_render->setGridVisible(on);
    });
    QMenu* gridStepMenu = view.addMenu(tr("Grid S&tep"));
    auto* gridStepGroup = new QActionGroup(this);
    const int curStep = settings.value(QStringLiteral("canvas/gridStep"), 10).toInt();
    m_render->setGridStep(curStep);
    for (const int n : {5, 10, 20, 25, 50}) {
        QAction* a = gridStepMenu->addAction(tr("%1 px").arg(n));
        a->setCheckable(true);
        a->setChecked(n == curStep);
        a->setActionGroup(gridStepGroup);
        connect(a, &QAction::triggered, this, [this, n] {
            QSettings().setValue(QStringLiteral("canvas/gridStep"), n);
            m_render->setGridStep(n);
        });
    }
    QAction* rulers = view.addAction(tr("R&ulers"));
    rulers->setCheckable(true);
    rulers->setChecked(settings.value(QStringLiteral("canvas/rulers"), true).toBool());
    const auto applyRulers = [this](bool on) {
        m_rulerH->setVisible(on);
        m_rulerV->setVisible(on);
        m_rulerCorner->setVisible(on);
    };
    applyRulers(rulers->isChecked());
    connect(rulers, &QAction::toggled, this, [applyRulers](bool on) {
        QSettings().setValue(QStringLiteral("canvas/rulers"), on);
        applyRulers(on);
    });
    // Guide lines pulled out of the rulers; per-addon, widgets snap to them.
    QAction* guides = view.addAction(tr("&Guides"));
    guides->setCheckable(true);
    guides->setChecked(settings.value(QStringLiteral("canvas/guides"), true).toBool());
    m_render->setGuidesVisible(guides->isChecked());
    connect(guides, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("canvas/guides"), on);
        m_render->setGuidesVisible(on);
    });
    const QAction* clearGuides = view.addAction(tr("Clear G&uides"));
    connect(clearGuides, &QAction::triggered, this, [this] { m_render->clearGuides(); });
}

void MainWindow::addResolutionAndStateMenus(QMenu& view, ToolbarParts& parts) {
    view.addSeparator();
    QMenu* resMenu = view.addMenu(tr("&Resolution"));
    auto* resGroup = new QActionGroup(this);
    struct Preset {
        QString label;
        QSize size;
    };
    const std::array presets = {
        Preset{.label = tr("Auto (fit content)"), .size = QSize(0, 0)},
        Preset{.label = tr("1280 × 1024"), .size = QSize(1280, 1024)},
        Preset{.label = tr("1280 × 720"), .size = QSize(1280, 720)},
        Preset{.label = tr("1920 × 1080"), .size = QSize(1920, 1080)},
        Preset{.label = tr("2560 × 1440"), .size = QSize(2560, 1440)},
        Preset{.label = tr("3840 × 2160"), .size = QSize(3840, 2160)}};
    for (const Preset& p : presets) {
        QAction* a = resMenu->addAction(p.label);
        a->setCheckable(true);
        a->setActionGroup(resGroup);
        a->setChecked(p.size.isEmpty());
        const QSize size = p.size;
        connect(a, &QAction::triggered, this, [this, size] { m_render->setVirtualResolution(size); });
        parts.resolutions.push_back({.label = p.label, .action = a});
    }

    QMenu* stateMenu = view.addMenu(tr("&Button State"));
    auto* stateGroup = new QActionGroup(this);
    struct StateItem {
        QString label;
        render::ButtonStateSel sel;
    };
    const std::array states = {
        StateItem{.label = tr("Normal"), .sel = render::ButtonStateSel::Normal},
        StateItem{.label = tr("Highlighted"), .sel = render::ButtonStateSel::Highlighted},
        StateItem{.label = tr("Pushed"), .sel = render::ButtonStateSel::Pushed},
        StateItem{.label = tr("Pushed + Highlighted"),
                  .sel = render::ButtonStateSel::PushedHighlighted},
        StateItem{.label = tr("Disabled"), .sel = render::ButtonStateSel::Disabled}};
    for (const StateItem& s : states) {
        QAction* a = stateMenu->addAction(s.label);
        a->setCheckable(true);
        a->setActionGroup(stateGroup);
        a->setChecked(s.sel == render::ButtonStateSel::Normal);
        const render::ButtonStateSel sel = s.sel;
        m_stateActions.emplace_back(a, sel);
        connect(a, &QAction::triggered, this, [this, sel] {
            m_render->setButtonState(sel);
            m_statesStrip->setCurrentState(sel);
        });
    }
}

void MainWindow::addLanguageBackendAndThemeMenus(QMenu& view) {
    // Language: the UI translation is chosen at startup, so a switch writes the
    // preference and asks for a restart (the menus/strings are built only once).
    QMenu* langMenu = view.addMenu(tr("&Language"));
    auto* langGroup = new QActionGroup(this);
    // Options can change any of these without going through a menu action.
    // Re-read the checked choice whenever a submenu opens.
    const auto refreshChoice = [](QMenu* menu, const QString& value) {
        for (QAction* action : menu->actions())
            action->setChecked(action->data().toString() == value);
    };
    const auto refreshLanguage = [langMenu, refreshChoice] {
        refreshChoice(langMenu, QSettings().value(QStringLiteral("ui/language")).toString());
    };
    connect(langMenu, &QMenu::aboutToShow, this, refreshLanguage);
    struct Lang { const char* label; const char* code; };
    for (const Lang& l : {Lang{.label = QT_TR_NOOP("System default"), .code = ""},
                          Lang{.label = "English", .code = "en"},
                          Lang{.label = "Русский", .code = "ru"}}) {
        // The code as a QString up front: it is needed three times, and asking
        // it whether it is empty beats subscripting the char array.
        const QString code = QString::fromLatin1(l.code);
        QAction* a =
            langMenu->addAction(code.isEmpty() ? tr(l.label) : QString::fromUtf8(l.label));
        a->setCheckable(true);
        a->setData(code);
        a->setActionGroup(langGroup);
        connect(a, &QAction::triggered, this, [this, code] {
            QSettings().setValue(QStringLiteral("ui/language"), code);
            QMessageBox::information(this, tr("Language"),
                                     tr("The language change takes effect after a restart."));
        });
    }

    refreshLanguage();

    // Graphics backend: QRhiWidget's API must be set before the first frame, so
    // a switch persists the choice and takes effect after a restart. "Auto" is
    // the platform default (Direct3D 11 on Windows); OpenGL is the fallback the
    // app also selects itself when a session dies inside the graphics driver.
    QMenu* rhiMenu = view.addMenu(tr("&Graphics backend"));
    auto* rhiGroup = new QActionGroup(this);
    const auto refreshBackend = [rhiMenu, refreshChoice] {
        refreshChoice(rhiMenu, savedRhiBackend());
    };
    connect(rhiMenu, &QMenu::aboutToShow, this, refreshBackend);
    struct Backend { const char* label; const char* code; };
    for (const Backend& b :
         {Backend{.label = QT_TR_NOOP("Auto (platform default)"), .code = "auto"},
          Backend{.label = "OpenGL", .code = "opengl"},
          Backend{.label = "Direct3D 11", .code = "d3d11"},
          Backend{.label = "Direct3D 12", .code = "d3d12"},
          Backend{.label = "Vulkan", .code = "vulkan"}}) {
        QAction* a = rhiMenu->addAction(qstrcmp(b.code, "auto") == 0 ? tr(b.label)
                                                                     : QString::fromUtf8(b.label));
        a->setCheckable(true);
        a->setData(QString::fromLatin1(b.code));
        a->setActionGroup(rhiGroup);
        const QString code = QString::fromLatin1(b.code);
        connect(a, &QAction::triggered, this, [this, code] {
            QSettings().setValue(QStringLiteral("ui/rhiBackend"), code);
            QMessageBox::information(
                this, tr("Graphics backend"),
                tr("The graphics backend change takes effect after a restart."));
        });
    }

    refreshBackend();

    view.addSeparator();
    // Themes are INI token files (built-in + <config>/themes/*.ini) applied
    // live — Fusion palettes swap without a restart.
    QMenu* themeMenu = view.addMenu(tr("T&heme"));
    auto* themeGroup = new QActionGroup(this);
    const auto refreshTheme = [themeMenu, refreshChoice] {
        refreshChoice(themeMenu, savedThemeId());
    };
    connect(themeMenu, &QMenu::aboutToShow, this, refreshTheme);
    for (const ThemeSpec& spec : availableThemes()) {
        QAction* a = themeMenu->addAction(spec.name);
        a->setCheckable(true);
        a->setActionGroup(themeGroup);
        a->setData(spec.id);
        connect(a, &QAction::triggered, this, [id = spec.id] {
            QSettings().setValue(QStringLiteral("ui/theme"), id);
            applyThemeById(id);
        });
    }
    refreshTheme();
}

void MainWindow::addWatchAndPerspectiveMenus(QMenu& view) {
    const QSettings settings;
    // Ticked from the setting itself: the watch is built after the menus.
    m_watchAction = view.addAction(tr("A&uto-reload on external changes"));
    m_watchAction->setCheckable(true);
    m_watchAction->setChecked(watchFilesSetting());
    connect(m_watchAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(kWatchFilesKey, on);
        applyWatchSetting(); // start or drop the watches to match
    });
    view.addAction(tr("Reset &window layout"), this, &MainWindow::resetWindowLayout);

    // Perspectives: one saved layout per job. Switching keeps where the user
    // left the job being left, so an arrangement made once comes back.
    view.addSeparator();
    QMenu* perspectives = view.addMenu(tr("Pe&rspective"));
    auto* perspectiveGroup = new QActionGroup(this);
    struct PerspectiveItem {
        Perspective which;
        QString label;
    };
    const std::array perspectiveItems = {
        PerspectiveItem{.which = Perspective::Editing, .label = tr("&Editing")},
        PerspectiveItem{.which = Perspective::Running, .label = tr("&Running")},
        PerspectiveItem{.which = Perspective::Stopped, .label = tr("At a &Breakpoint")},
        PerspectiveItem{.which = Perspective::Profile, .label = tr("&Profile")}};
    for (const PerspectiveItem& item : perspectiveItems) {
        QAction* a = perspectives->addAction(item.label);
        a->setCheckable(true);
        a->setActionGroup(perspectiveGroup);
        a->setChecked(item.which == m_perspective);
        const Perspective which = item.which;
        connect(a, &QAction::triggered, this, [this, which] { setPerspective(which); });
        m_perspectiveActions.emplace_back(a, item.which);
    }
    perspectives->addSeparator();
    QAction* follow = perspectives->addAction(tr("&Follow the run"));
    follow->setCheckable(true);
    m_perspectiveFollow = settings.value(QStringLiteral("ui/perspectiveFollow"), true).toBool();
    follow->setChecked(m_perspectiveFollow);
    connect(follow, &QAction::toggled, this, [this](bool on) {
        m_perspectiveFollow = on;
        QSettings().setValue(QStringLiteral("ui/perspectiveFollow"), on);
    });
}

void MainWindow::buildMainToolbar(const ToolbarParts& parts) {
    // Main toolbar (the C# toolStrip1): quick access to New/Open/Save, Add
    // Widget, the virtual resolution, X-Ray and Isolate. Reuses the menu
    // QActions, so checked/enabled state stays in sync automatically.
    QAction* const undo = parts.undo;
    QAction* const redo = parts.redo;
    QAction* const xray = parts.xray;
    QAction* const isolate = parts.isolate;
    QList<QAction*> resActions;
    for (const ToolbarParts::ResolutionChoice& choice : parts.resolutions)
        resActions.push_back(choice.action);
    auto* mainBar = addToolBar(tr("Main"));
    mainBar->setObjectName(QStringLiteral("mainToolbar"));
    m_actNew->setIcon(style()->standardIcon(QStyle::SP_FileIcon));
    m_actOpen->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
    m_actSave->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
    mainBar->addAction(m_actNew);
    mainBar->addAction(m_actOpen);
    mainBar->addAction(m_actSave);
    mainBar->addSeparator();
    mainBar->addAction(undo);
    mainBar->addAction(redo);
    mainBar->addSeparator();
    mainBar->addAction(m_actAddWidget);
    mainBar->addSeparator();
    auto* resCombo = new QComboBox;
    resCombo->setToolTip(tr("Virtual resolution"));
    for (const ToolbarParts::ResolutionChoice& choice : parts.resolutions)
        resCombo->addItem(choice.label);
    connect(resCombo, &QComboBox::currentIndexChanged, this, [resActions](int i) {
        if (i >= 0 && i < resActions.size() && !resActions.at(i)->isChecked())
            resActions.at(i)->trigger();
    });
    for (int i = 0; i < resActions.size(); ++i)
        connect(resActions.at(i), &QAction::triggered, resCombo, [resCombo, i] {
            const QSignalBlocker block(resCombo);
            resCombo->setCurrentIndex(i);
        });
    mainBar->addWidget(resCombo);
    mainBar->addAction(xray);
    mainBar->addAction(isolate);
    mainBar->addAction(m_formatPainter);
}

void MainWindow::buildToolsMenu() {
    QMenu* tools = menuBar()->addMenu(tr("&Tools"));
    tools->addAction(tr("&Validate Addon"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V), this,
                     &MainWindow::validateAddon);
    tools->addAction(tr("Generate styled component…"), this, [this] {
        auto* parent = targetParentWidget();
        if (!parent || !m_doc->isOpen()) {
            hint(tr("Select a parent widget in an addon first."));
            return;
        }
        if (requireEditable(parent))
            generateComponent(this, *m_doc, *parent, *m_propModel->undoStack(),
                              graphCommandRefresh());
    });
    tools->addAction(tr("Texture groups and icons…"), this, [this] {
        if (!m_doc->isOpen())
            hint(tr("Open an addon first."));
        else if (requireEditable(m_doc->root()))
            manageIcons(this, *m_doc, *m_propModel->undoStack(), graphCommandRefresh());
    });
    m_externalMenu = tools->addMenu(tr("E&xternal Tools"));
    rebuildExternalToolsMenu();
    m_pluginMenu = tools->addMenu(tr("&Plugins"));
    rebuildPluginMenu();
    m_macroMenu = tools->addMenu(tr("&Macros"));
    rebuildMacroMenu();
    tools->addAction(tr("&Options…"), QKeySequence(Qt::CTRL | Qt::Key_Comma), this,
                     [this] { openOptionsAt(QString()); });
    // F6 navigates whichever findings pane is in front: Usages when its tab
    // is the current one, the Problems dock otherwise.
    const auto navigate = [this](int direction) {
        if (m_usagesDock->isCurrentTab() && m_usagesView->rowCount() > 0) {
            m_usagesView->activateRelative(direction);
            return;
        }
        showDock(m_issuesDock);
        direction > 0 ? m_issuesPanel->activateNext() : m_issuesPanel->activatePrevious();
    };
    tools->addAction(tr("&Next Problem"), QKeySequence(Qt::Key_F6), this,
                     [navigate] { navigate(+1); });
    tools->addAction(tr("&Previous Problem"), QKeySequence(Qt::SHIFT | Qt::Key_F6), this,
                     [navigate] { navigate(-1); });
    tools->addAction(tr("&Compare with Addon…"), this, &MainWindow::compareAddon);
    tools->addAction(tr("Document &Statistics…"), this, &MainWindow::showDocumentStats);
    tools->addAction(tr("&Reimport Changed Textures"), this,
                     &MainWindow::reimportChangedTextures);

    // Emulator: run the open addon's scripts against a private copy of its
    // graph, with the canvas showing the copy. The actions are shared with the
    // dock's toolbar, so both drive the same run.
    QMenu* emulator = menuBar()->addMenu(tr("E&mulator"));
    m_actEmuStart = emulator->addAction(tr("&Run Addon"), QKeySequence(Qt::Key_F5), this,
                                        &MainWindow::startEmulator);
    m_actEmuStop = emulator->addAction(tr("&Stop"), QKeySequence(Qt::SHIFT | Qt::Key_F5), this,
                                       &MainWindow::stopEmulator);
    m_actEmuPause = emulator->addAction(tr("&Pause"));
    m_actEmuPause->setCheckable(true);
    m_actEmuPause->setShortcut(QKeySequence(Qt::Key_F6 | Qt::CTRL));
    connect(m_actEmuPause, &QAction::toggled, this, [this](bool paused) {
        paused ? m_emuSession->pause() : m_emuSession->resume();
    });
    m_actEmuStepFrame = emulator->addAction(tr("Step &Frame"), QKeySequence(Qt::Key_F10), this,
                                            [this] { m_emuSession->stepFrame(); });
    m_actEmuStepSecond = emulator->addAction(tr("Step &Second"), QKeySequence(Qt::SHIFT | Qt::Key_F10),
                                             this, [this] { m_emuSession->stepSecond(); });
    // The window the next run starts in -- here as well as in the dock,
    // because the dock is a tab of the Running layout and the window is chosen
    // before running. Built when opened: the choice, the monitor and the sizes
    // typed in all live on the session, and a menu kept in sync with them
    // would be a second copy of the list the dock already keeps.
    QMenu* const gameWindow = emulator->addMenu(tr("Game &Window"));
    // One group for the menu's lifetime: clear() deletes the actions (and an
    // action leaves its group as it dies), but not a group -- a group made per
    // opening would be one more child of the menu every time it opens.
    auto* const windowGroup = new QActionGroup(gameWindow);
    connect(gameWindow, &QMenu::aboutToShow, this, [this, gameWindow, windowGroup] {
        gameWindow->clear();
        m_emuSession->setMonitorSize(monitorPixels());
        const std::optional<QSize> chosen = m_emuSession->startWindow();
        const auto offer = [&](const QString& label, std::optional<QSize> size) {
            QAction* const action = gameWindow->addAction(label);
            action->setCheckable(true);
            action->setActionGroup(windowGroup);
            action->setChecked(size == chosen);
            connect(action, &QAction::triggered, this,
                    [this, size] { m_emuSession->chooseStartWindow(size); });
        };
        offer(tr("&Auto (%1)").arg(windowSizeLabel(m_emuSession->autoStartWindow())), std::nullopt);
        gameWindow->addSeparator();
        std::vector<QSize> sizes(EmulatorSession::kWindowPresets.begin(),
                                 EmulatorSession::kWindowPresets.end());
        if (chosen.has_value() && !std::ranges::contains(sizes, *chosen))
            sizes.push_back(*chosen);
        for (const QSize size : sizes)
            offer(windowSizeLabel(size), size);
        gameWindow->addSeparator();
        gameWindow->addAction(tr("&Other…"), this, [this] {
            if (const std::optional<QSize> typed =
                    askGameWindow(this, m_emuSession->resolvedStartWindow()))
                m_emuSession->chooseStartWindow(typed);
        });
    });
    emulator->addSeparator();
    // The debugger's transport. Distinct keys rather than a second meaning for
    // F5/F10: two actions on one sequence are ambiguous and Qt then fires
    // NEITHER (the same trap the Ctrl+F routing above avoids). Step Over is
    // Ctrl+F10 because it is the debugger's answer to Step Frame's F10, and
    // that reads as the pair it is.
    m_actDebugToggle = emulator->addAction(tr("Toggle &Breakpoint"), QKeySequence(Qt::Key_F9),
                                           this, &MainWindow::toggleBreakpoint);
    m_actDebugContinue = emulator->addAction(tr("&Continue"), QKeySequence(Qt::Key_F8), this,
                                             [this] {
                                                 m_emuSession->resumeWith(
                                                     emu::DebugCommand::Continue);
                                             });
    m_actDebugStepInto = emulator->addAction(tr("Step &Into"), QKeySequence(Qt::Key_F11), this,
                                             [this] {
                                                 m_emuSession->resumeWith(
                                                     emu::DebugCommand::StepInto);
                                             });
    m_actDebugStepOver = emulator->addAction(tr("Step O&ver"),
                                             QKeySequence(Qt::CTRL | Qt::Key_F10), this, [this] {
                                                 m_emuSession->resumeWith(
                                                     emu::DebugCommand::StepOver);
                                             });
    m_actDebugStepOut = emulator->addAction(tr("Step &Out"),
                                            QKeySequence(Qt::SHIFT | Qt::Key_F11), this, [this] {
                                                m_emuSession->resumeWith(
                                                    emu::DebugCommand::StepOut);
                                            });
    // The two that name a place: the caret's line (a pair to F8's Continue),
    // and the frame picked in the dock (a pair to Shift+F11's Step Out).
    m_actDebugRunTo = emulator->addAction(
        tr("Run to Cursor &Line"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F8), this, [this] {
            if (m_scriptEditor != nullptr)
                static_cast<void>(m_emuSession->runTo(m_scriptEditor->currentFilePath(),
                                                      m_scriptEditor->currentLine()));
        });
    m_actDebugStepOutFrame = emulator->addAction(
        tr("Step Out of Selected &Frame"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F11), this,
        [this] { m_emuSession->stepOutOf(m_emuPanel->selectedFrame()); });
    for (QAction* const action :
         {m_actEmuStop, m_actEmuPause, m_actEmuStepFrame, m_actEmuStepSecond, m_actDebugContinue,
          m_actDebugStepInto, m_actDebugStepOver, m_actDebugStepOut, m_actDebugRunTo,
          m_actDebugStepOutFrame})
        action->setEnabled(false); // nothing to drive until a run starts
    emulator->addSeparator();
    emulator->addAction(tr("Common Scripts Folder…"), this,
                        [this] { openOptionsAt(tr("Emulator")); });
}

void MainWindow::buildDebugToolbarHelpMenuAndPlacementBar() {
    m_emuPanel->setActions({m_actEmuStart, m_actEmuStop, m_actEmuPause, m_actEmuStepFrame,
                            m_actEmuStepSecond});

    // The debugger's transport as a toolbar of its own, shown in the "at a
    // breakpoint" perspective and hidden everywhere else: at a stop these six
    // are what the hands reach for, and the rest of the time they are six
    // buttons that cannot be pressed. It carries where the run is standing,
    // because that is the one thing needed before deciding which to press.
    m_debugBar = addToolBar(tr("Debugger"));
    m_debugBar->setObjectName(QStringLiteral("debuggerToolbar"));
    for (QAction* const action : {m_actDebugContinue, m_actDebugStepInto, m_actDebugStepOver,
                                  m_actDebugStepOut, m_actDebugRunTo, m_actDebugStepOutFrame})
        m_debugBar->addAction(action);
    m_debugBar->addSeparator();
    m_debugWhereBar = new QLabel(tr("not stopped"), m_debugBar);
    m_debugWhereBar->setContentsMargins(kToolbarLabelMargin, 0, kToolbarLabelMargin, 0);
    m_debugBar->addWidget(m_debugWhereBar);
    m_debugBar->hide(); // the Editing perspective is where a session starts

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About Allods Addon Studio…"), this, &MainWindow::showAbout);

    // Auto-updater: a manual check, and a "Restart to update" action that appears
    // once a signed update has been downloaded, verified and staged.
    help->addSeparator();
    help->addAction(tr("Check for &updates…"), this, [this] {
        log(tr("Checking for updates…"));
        m_updater->checkNow(update::UpdateChecker::CheckOrigin::User);
    });
    m_applyUpdateAction =
        help->addAction(tr("&Restart to update"), this, [this] {
            // A refusal past the staged check arrives as `failed`; with nothing
            // staged the action is not even shown (readyToApply shows it).
            static_cast<void>(m_updater->applyStagedUpdate());
        });
    m_applyUpdateAction->setVisible(false);

    m_updater = new update::UpdateChecker(QCoreApplication::applicationVersion(), this);
    const auto showApply = [this](const QString& v) {
        m_applyUpdateAction->setText(tr("&Restart to update to %1").arg(v));
        m_applyUpdateAction->setVisible(true);
    };
    connect(m_updater, &update::UpdateChecker::updateAvailable, this,
            [this](const QString& v) { log(tr("Update %1 available — downloading…").arg(v)); });
    connect(m_updater, &update::UpdateChecker::upToDate, this,
            [this](update::UpdateChecker::CheckOrigin origin) {
                if (origin == update::UpdateChecker::CheckOrigin::User)
                    QMessageBox::information(this, tr("Updates"), tr("You are up to date."));
            });
    connect(m_updater, &update::UpdateChecker::readyToApply, this, [this, showApply](const QString& v) {
        showApply(v);
        log(tr("Update %1 is ready — Help ▸ Restart to update.").arg(v));
    });
    connect(m_updater, &update::UpdateChecker::failed, this,
            [this](const QString& e, update::UpdateChecker::CheckOrigin origin) {
                log(tr("Update check failed: %1").arg(e));
                if (origin == update::UpdateChecker::CheckOrigin::User)
                    QMessageBox::warning(this, tr("Updates"), tr("Update failed: %1").arg(e));
            });
    if (m_updater->hasStagedUpdate())
        showApply(m_updater->stagedVersion());
    m_updater->startAuto();

    m_placementBar = new PlacementToolbar(this);
    addToolBarBreak();
    addToolBar(m_placementBar);
    // Refresh from the actual placement after a drag, property change,
    // undo or redo, even when the selection has not changed.
    connect(m_propModel->undoStack(), &QUndoStack::indexChanged, this,
            [this] { m_placementBar->refresh(); });
    connect(
        m_placementBar, &PlacementToolbar::placementCommitted, this,
        [this](model::Widget* w, model::WidgetPlacementXY before, model::WidgetPlacementXY after) {
            if (!requireEditable(w)) {
                m_placementBar->refresh();
                return;
            }
            m_propModel->undoStack()->push(
                new MoveWidgetCommand(m_propModel, w, std::move(before), std::move(after)));
        });
}

namespace {

// The "> " command-palette scope: every triggerable menu action, recently
// used ones first (an MRU of path/label ids persisted in QSettings).
constexpr auto kLocatorMruKey = "locator/recentCommands";
constexpr int kLocatorMruMax = 30;

[[nodiscard]] QList<LocatorFilter::Candidate> commandCandidates(const QMenuBar* bar) {
    struct Row {
        QString display;
        QString path;
        QPointer<QAction> action;
    };
    std::vector<Row> rows;
    const auto walk = [&](this auto&& self, const QList<QAction*>& actions,
                          const QString& path) -> void {
        for (QAction* action : actions) {
            if (action->isSeparator())
                continue;
            QString text = action->text();
            text.remove(QLatin1Char('&'));
            if (text.isEmpty())
                continue;
            if (const QMenu* menu = action->menu()) {
                self(menu->actions(),
                     path.isEmpty() ? text : path + QStringLiteral(" › ") + text);
                continue;
            }
            if (!action->isEnabled() || !action->isVisible())
                continue;
            rows.push_back({.display = text, .path = path, .action = action});
        }
    };
    walk(bar->actions(), {});

    const auto rowId = [](const Row& r) { return r.path + QLatin1Char('/') + r.display; };
    const auto makeCandidate = [&rowId](const Row& r) {
        QString extra = r.path;
        if (const QKeySequence seq = r.action->shortcut(); !seq.isEmpty())
            extra += QStringLiteral("   ") + seq.toString(QKeySequence::NativeText);
        return LocatorFilter::Candidate{
            .display = r.display,
            .extra = extra,
            .accept = [action = r.action, id = rowId(r)] {
                QSettings settings;
                QStringList mru = settings.value(kLocatorMruKey).toStringList();
                mru.removeAll(id);
                mru.prepend(id);
                while (mru.size() > kLocatorMruMax)
                    mru.removeLast();
                settings.setValue(kLocatorMruKey, mru);
                if (action)
                    action->trigger();
            }};
    };

    QList<LocatorFilter::Candidate> out;
    QSet<QString> used;
    const QStringList mru = QSettings().value(kLocatorMruKey).toStringList();
    for (const QString& id : mru)
        for (const Row& r : rows)
            if (rowId(r) == id && !used.contains(id)) {
                out.push_back(makeCandidate(r));
                used.insert(id);
                break;
            }
    for (const Row& r : rows)
        if (!used.contains(rowId(r)))
            out.push_back(makeCandidate(r));
    return out;
}

} // namespace

void MainWindow::buildLocator() {
    m_locator = new LocatorPopup(this);

    addWidgetLocatorFilter();
    addFileLocatorFilter();
    addCommandLocatorFilter();
    addLineJumpLocatorFilter();
    addPakLocatorFilter();
    addApiLocatorFilter();
    addScriptSymbolLocatorFilters();
}

void MainWindow::addWidgetLocatorFilter() {
    // Widgets of the open addon — also the default, prefix-less scope.
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral("w"), tr("Widgets of the open addon"),
        LocatorFilter::DefaultScope::Included, [this] {
            QList<LocatorFilter::Candidate> out;
            if (!m_doc->isOpen())
                return out;
            QSet<const model::XdbObject*> seen;
            const auto walk = [&](this auto&& self, model::XdbObject* obj,
                                  const QString& path) -> void {
                if (obj == nullptr || seen.contains(obj))
                    return;
                seen.insert(obj);
                QString label;
                if (const auto* w = dynamic_cast<const model::Widget*>(obj);
                    w != nullptr && !w->Name.empty())
                    label = QString::fromStdString(w->Name);
                QString childPath = path;
                if (!label.isEmpty()) {
                    childPath =
                        path.isEmpty() ? label : path + QStringLiteral(" › ") + label;
                    out.push_back({.display = label,
                                   .extra = path,
                                   .accept =
                                       [this, obj] {
                                           showDock(m_treeDock);
                                           m_treePanel->select(obj);
                                       }});
                }
                obj->collectChildren(
                    [&](const QString&, model::XdbObject* child) { self(child, childPath); });
            };
            walk(m_doc->root(), {});
            return out;
        }));
}

void MainWindow::addFileLocatorFilter() {
    // Addon files (dot-prefixed editor sidecars and hidden dirs are skipped).
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral("f"), tr("Addon files"), LocatorFilter::DefaultScope::Included,
        diskFilter(m_locator, m_doc, QStringLiteral("files"), [this](const fs::path& rootDir) {
            QList<LocatorFilter::Candidate> out;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(rootDir, ec), end; it != end;
                 it.increment(ec)) {
                if (ec || base::canceled())
                    break;
                const fs::path p = it->path();
                const QString name = io::toQString(p.filename());
                if (name.startsWith(QLatin1Char('.'))) {
                    if (it->is_directory(ec))
                        it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec))
                    continue;
                const QString rel = io::toQString(fs::relative(p.parent_path(), rootDir, ec));
                out.push_back(
                    {.display = name,
                     .extra = rel == QLatin1String(".") ? QString() : rel,
                     .accept = [this, p] { openAddonFile(io::toQString(p)); }});
            }
            return out;
        })));
}

void MainWindow::addCommandLocatorFilter() {
    // The command palette over the whole menu bar + the Options pages.
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral(">"), tr("Menu commands"), LocatorFilter::DefaultScope::OptIn,
        [this] {
            QList<LocatorFilter::Candidate> out = commandCandidates(menuBar());
            for (const QString& title : SettingsDialog::pageTitles())
                out.push_back({.display = tr("Options: %1").arg(title),
                               .extra = tr("settings page"),
                               .accept = [this, title] { openOptionsAt(title); }});
            return out;
        }));
}

void MainWindow::addLineJumpLocatorFilter() {
    // "l 42": jump to a line of the current script.
    class LineJumpFilter final : public LocatorFilter {
    public:
        LineJumpFilter(QString name, std::function<int()> lineCount,
                       std::function<void(int)> jump)
            : LocatorFilter(QStringLiteral("l"), std::move(name), DefaultScope::OptIn, {}),
              m_lineCount(std::move(lineCount)), m_jump(std::move(jump)) {}
        [[nodiscard]] QList<LocatorEntry> match(const QString& needle) const override {
            bool ok = false;
            const int line = needle.toInt(&ok);
            const int count = m_lineCount();
            if (!ok || line < 1 || count == 0)
                return {};
            const int target = std::min(line, count);
            return {{.display = tr("Line %1").arg(target),
                     .extra = tr("current script"),
                     .accept = [this, target] { m_jump(target); },
                     .rank = LocatorEntry::Rank::Prefix}};
        }

    private:
        std::function<int()> m_lineCount;
        std::function<void(int)> m_jump;
    };
    m_locator->addFilter(std::make_unique<LineJumpFilter>(
        tr("Go to a line of the current script"),
        [this] { return m_scriptEditor->currentLineCount(); }, [this](int line) {
            showDock(m_scriptDock);
            m_scriptEditor->goToLine(line);
        }));
}

void MainWindow::addPakLocatorFilter() {
    // "p icon": the client's own archives, when their index is already built.
    m_locator->addFilter(std::make_unique<PakLocatorFilter>(
        tr("Files in the client's game paks"),
        [this]() -> std::shared_ptr<const io::PakIndex> {
            const std::optional<fs::path> packs =
                packsDirFor(m_doc->root() != nullptr ? m_doc->root()->directory : fs::path{});
            // existingPakIndex, never sharedPakIndex: a keystroke must not
            // start reading 711 archives.
            return packs ? existingPakIndex(*packs) : nullptr;
        },
        [this](const QString& virtualPath) { showPakEntry(virtualPath); },
        [this] { showPakEntry(QString()); })); // opens the dock, which builds it
}

void MainWindow::addApiLocatorFilter() {
    // Allods API reference cards (opens the API Help dock).
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral("?"), tr("Allods API reference"),
        LocatorFilter::DefaultScope::OptIn, [this] {
            QList<LocatorFilter::Candidate> out;
            for (const io::ApiSymbolDoc& s : io::ApiDocs::instance().symbols())
                out.push_back({.display = s.name,
                               .extra = s.qual == s.name ? s.lib : s.qual,
                               .accept = [this, name = s.name] { showApiSymbol(name); }});
            return out;
        }));
}

void MainWindow::addScriptSymbolLocatorFilters() {
    // "@": symbols of the CURRENT script (the language server's outline).
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral("@"), tr("Symbols of the current script"),
        LocatorFilter::DefaultScope::OptIn, [this] {
            // No capture: tr() is a static member of the enclosing class.
            const auto kindName = [](int kind) -> QString {
                switch (kind) { // LSP SymbolKind
                case 5: return tr("class");
                case 6: return tr("method");
                case 8: return tr("field");
                case 12: return tr("function");
                case 13: return tr("variable");
                case 14: return tr("constant");
                default: return {};
                }
            };
            QList<LocatorFilter::Candidate> out;
            for (const LspClient::SymbolInfo& sym : m_scriptEditor->documentSymbols()) {
                QString extra = kindName(sym.kind);
                if (!sym.container.isEmpty())
                    extra = extra.isEmpty()
                                ? sym.container
                                : sym.container + QStringLiteral(" · ") + extra;
                out.push_back({.display = sym.name,
                               .extra = extra,
                               .accept =
                                   [this, line = sym.line] {
                                       showDock(m_scriptDock);
                                       m_scriptEditor->goToLine(line + 1);
                                   }});
            }
            return out;
        }));

    // "s": function definitions across every script of the addon (independent of the language
    // server).
    m_locator->addFilter(std::make_unique<LocatorFilter>(
        QStringLiteral("s"), tr("Script functions (addon-wide)"),
        LocatorFilter::DefaultScope::OptIn,
        diskFilter(m_locator, m_doc, QStringLiteral("symbols"), [this](const fs::path& rootDir) {
            QList<LocatorFilter::Candidate> out;
            static const QRegularExpression def(QStringLiteral(
                R"(^\s*(?:local\s+)?function\s+([A-Za-z_][\w.:]*)|^\s*(?:local\s+)?([A-Za-z_][\w.]*)\s*=\s*function\b)"));
            const auto files = script::luaFilesUnder(rootDir);
            int done = 0;
            for (const fs::path& file : files) {
                if (base::canceled())
                    break;
                base::progress(io::toQString(file.filename()), done++,
                               static_cast<int>(files.size()));
                const QString source = script::readLuaSource(file);
                const QString rel =
                    QString::fromStdString(io::pathToUtf8(file.lexically_relative(rootDir)));
                int lineNo = 0;
                for (const QString& line : source.split(u'\n')) {
                    ++lineNo;
                    const QRegularExpressionMatch m = def.match(line);
                    if (!m.hasMatch())
                        continue;
                    const QString name =
                        !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
                    out.push_back(
                        {.display = name,
                         .extra = QStringLiteral("%1:%2").arg(rel).arg(lineNo),
                         .accept = [this, file, lineNo] {
                             showDock(m_scriptDock);
                             // A kept buffer has said why on its own info line.
                             if (m_scriptEditor->openFile(file, lineNo) ==
                                 ScriptEditor::OpenOutcome::NotInAddon)
                                 log(tr("Cannot open %1.").arg(io::toQString(file)),
                                     LogLevel::Warning);
                         }});
                }
            }
            return out;
        })));
}

} // namespace aoui::app
