// MainWindow, часть «доки и layout»: buildDocks() строит все панели/доки и их
// сигнальные связи; placeDock / docksInLayoutOrder / rehomeUnassignedDocks /
// showDock знают, где какая панель живёт; resetWindowLayout возвращает
// фабричную раскладку.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <DockManager.h>
#include <DockWidget.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTreeView>
#include <QUndoView>
#include <QVBoxLayout>

#include "ads_globals.h"
#include "app/AddonDocument.h"
#include "app/ApiHelpPanel.h"
#include "app/CanvasMinimap.h"
#include "app/CorpusPanel.h"
#include "app/DiffView.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/InfoBar.h"
#include "app/InlineTextOverlay.h"
#include "app/IssuesPanel.h"
#include "app/LocaleMatrix.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/OutputLog.h"
#include "app/OutputPane.h"
#include "app/PakBrowserPanel.h"
#include "app/ProgressToast.h"
#include "app/PropertyDelegate.h"
#include "app/PropertyModel.h"
#include "app/PrototypePalette.h"
#include "app/RecentFiles.h"
#include "app/ReferencePanel.h"
#include "app/RenderView.h"
#include "app/RulerBar.h"
#include "app/ScriptEditor.h"
#include "app/SearchPanel.h"
#include "app/SoundPlayer.h"
#include "app/StartPage.h"
#include "app/StatesStrip.h"
#include "app/TextFileEditor.h"
#include "app/TexturePreview.h"
#include "app/UsagesView.h"
#include "app/addon_path.h"
#include "app/dependencies.h"
#include "app/dock_util.h"
#include "app/file_batch.h"
#include "app/issue.h"
#include "app/mainwindow_detail.h"
#include "app/references.h"
#include "app/tasks.h"
#include "base/contracts.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/debugger.h"
#include "emu/dnd.h"
#include "emu/global_constants.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/lua_vm.h"
#include "io/project.h" // m_doc->project()->location(): Project must be complete
#include "model/widget_placement.h"
#include "render/button_state.h"
#include "render/layout.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

ads::CDockWidget* makeDock(ads::CDockManager* m, const QString& title, QWidget* content) {
    auto* dock = new ads::CDockWidget(m, title);
    dock->setWidget(content);
    return dock;
}

} // namespace

ads::CDockWidget* MainWindow::addPluginDock(const QString& objectName, const QString& title,
                                            QWidget* content) {
    if (m_dockManager == nullptr || content == nullptr)
        return nullptr;
    if (const ads::CDockWidget* const already = m_dockManager->findDockWidget(objectName);
        already != nullptr)
        removePluginDock(objectName);
    ads::CDockWidget* const dock = makeDock(m_dockManager, title, content);
    // Latin and untranslated, like every other dock here: ADS stores a
    // perspective by object name, and a name that followed the UI language
    // would lose the layout the moment somebody switched languages.
    dock->setObjectName(objectName);
    // Straight into the bottom strip, where the panels that report things live,
    // and rehomed in the same breath: a dock that belongs to no area is the
    // trap dock_util.h opens with.
    ensureDockVisible(*m_dockManager, *dock, m_outputDock, ads::CenterDockWidgetArea);
    return dock;
}

// A `path:line` in a log line links when the file exists -- absolute as
// written, or relative to the open addon (the loader and the validator print
// both shapes; Lua tracebacks print absolute chunk names).
std::optional<QString> MainWindow::resolveOutputLink(const QString& candidate) const {
    const QString normalized = QDir::fromNativeSeparators(candidate);
    QFileInfo info(normalized);
    if (!info.isAbsolute()) {
        if (!m_doc->isOpen())
            return std::nullopt;
        info = QFileInfo(QDir(io::toQString(m_doc->project()->location())), normalized);
    }
    if (!info.isFile())
        return std::nullopt;
    return info.absoluteFilePath();
}

// Every dock and the wiring between them, in the order they have always been
// built -- the order matters (a later section connects to what an earlier one
// made). This was one function of 980 lines; the sections below are that
// function cut where no local variable crossed, and nothing else changed.
void MainWindow::buildDocks() {
    buildDockManagerAndTree();
    buildCanvasArea();
    buildEditorPropertiesAndOutputDocks();
    buildResourceDocks();
    buildSearchIssuesAndCorpusDocks();
    buildDependenciesDock();
    m_emuPanel->setSession(m_emuSession);
    m_emuPanel->setCanvas(
        m_render, [this](const render::Rect& rect) { return m_render->virtualToWidget(rect); });
    buildEmulatorDock();
    wireEmulatorSession();
    buildReferenceApiHelpAndScriptDocks();
    wireDebuggerAndScriptEditor();
    arrangeDocks();
}

void MainWindow::buildDockManagerAndTree() {
    applyDockConfigFlags(); // before the manager exists: the flags are static
    m_dockManager = new ads::CDockManager(this);
    // Non-modal notifications, pinned over the dock area's top edge.
    m_infoBar = new InfoBar(m_dockManager);
    // Bottom-right progress card for the long synchronous loops.
    m_progress = new ProgressToast(this);

    m_treePanel = new ObjectTreePanel;
    connect(m_treePanel, &ObjectTreePanel::objectSelected, this, &MainWindow::onObjectSelected);
    connect(m_treePanel, &ObjectTreePanel::editorFlagsChanged, this, [this] {
        m_render->setEditorFlags(m_treePanel->hiddenWidgets(), m_treePanel->lockedWidgets());
    });
    connect(m_treePanel, &ObjectTreePanel::typeFilterChanged, this,
            &MainWindow::saveTreeTypeFilter);
    connect(m_treePanel, &ObjectTreePanel::reparentRequested, this,
            [this](model::Widget* child, model::Widget* oldParent, model::Widget* newParent,
                   int index) {
                // Refresh the views without setObject/setRoot (the load-path
                // clear); the blocker keeps the rebuild's selection reset out
                // of onObjectSelected while the tree is mid-rebuild.
                auto refresh = [this, child] {
                    const QSignalBlocker block(m_treePanel);
                    refreshViews(); // re-resolve inherited locks under the new parent
                    m_treePanel->select(child);
                    m_propModel->refresh();
                    m_render->setSelected(child);
                    m_render->update();
                };
                m_propModel->undoStack()->push(
                    new ReparentCommand(child, oldParent, newParent, index, std::move(refresh)));
                log(tr("Reparented %1.")
                        .arg(QString::fromStdString(child->Name.empty() ? child->file : child->Name)));
            });
    m_treeDock = makeDock(m_dockManager, tr("Tree"), m_treePanel);
    // Stable object names, on every dock: ADS keys the saved layout by them,
    // and CDockWidget defaults the name to the title -- which is translated, so
    // a language switch would make the layout forget the panel.
    m_treeDock->setObjectName(QStringLiteral("dock_tree"));
    // The one panel every other one is read against: what is selected, what the
    // inspector shows, what the canvas outlines. It cannot be closed.
    makeDockPermanent(*m_treeDock);

    // Graphic editor: QRhi-rendered widget layout (central canvas).
    m_render = new RenderView;
    m_inlineText = new InlineTextOverlay(*m_render, this);
    // Our own write must not trigger the reload prompt.
    connect(m_inlineText, &InlineTextOverlay::aboutToWrite, this, &MainWindow::suppressWatch);
    connect(m_inlineText, &InlineTextOverlay::said, this,
            [this](const QString& message, LogLevel level) { log(message, level); });
    // Left-click on the canvas selects the widget in the tree (and inspector) --
    // unless the sync mode says the tree is being walked on its own.
    connect(m_render, &RenderView::objectPicked, this, [this](model::XdbObject* obj) {
        if (m_selectionSync != SelectionSync::CanvasFollowsTree)
            m_treePanel->select(obj);
    });
    // Right click, on the canvas and in the tree: one menu, the Edit menu's own
    // actions for the widget pointed at.
    connect(m_render, &RenderView::contextMenuRequested, this,
            [this](QPoint at, const model::XdbObject* under) {
                showWidgetContextMenu(at, under);
            });
    connect(m_treePanel, &ObjectTreePanel::contextMenuRequested, this,
            [this](QPoint at, const model::XdbObject* under) {
                showWidgetContextMenu(at, under);
            });
    // Ctrl+click and the marquee build a multi-selection the tree cannot show:
    // it reaches the inspector, which then edits all of them at once.
    connect(m_render, &RenderView::selectionSetChanged, this, &MainWindow::syncMultiSelection);
    // The selection pill's ↑/↓: an undoable move among the parent's Children
    // (the same command the tree's drag-reorder uses).
    connect(m_render, &RenderView::reorderRequested, this, [this](int delta) {
        reorderSelectedWidget(delta > 0 ? ReorderMove::Raise : ReorderMove::Lower);
    });
    // A canvas drag-move becomes one undoable placement change.
    connect(m_render, &RenderView::placementChanged, this,
            [this](model::Widget* w, model::WidgetPlacementXY before) {
                m_propModel->undoStack()->push(
                    new MoveWidgetCommand(m_propModel, w, std::move(before), w->Placement));
            });
    // A multi-select drag or arrow-key nudge: all placements in one undo step.
    connect(m_render, &RenderView::placementsChanged, this,
            [this](const std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>>& b) {
                if (!b.empty())
                    m_propModel->undoStack()->push(new MoveWidgetCommand(m_propModel, b));
            });
}

void MainWindow::buildCanvasArea() {
    // Shift-drop on the canvas: move the ref into the widget under the cursor
    // and rebase the placement so the on-screen rect is kept — one undo step
    // (move + reparent + rebase in a macro).
    connect(m_render, &RenderView::reparentDropRequested, this,
            [this](model::Widget* child, model::Widget* newParent, render::Rect childRect,
                   render::Rect parentRect, const model::WidgetPlacementXY& dragStart) {
                auto* oldParent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(child));
                if (oldParent == nullptr || newParent == oldParent || newParent == child) {
                    // Nothing to reparent into: keep the plain undoable move.
                    m_propModel->undoStack()->push(
                        new MoveWidgetCommand(m_propModel, child, dragStart, child->Placement));
                    return;
                }
                model::WidgetPlacementXY rebased = child->Placement;
                render::rebaseAxis(rebased.X, childRect.x, childRect.w, parentRect.x,
                                   parentRect.x + parentRect.w);
                render::rebaseAxis(rebased.Y, childRect.y, childRect.h, parentRect.y,
                                   parentRect.y + parentRect.h);
                auto refresh = [this, child] {
                    const QSignalBlocker block(m_treePanel);
                    refreshViews(); // re-resolve inherited locks under the new parent
                    m_treePanel->select(child);
                    m_propModel->refresh();
                    m_render->setSelected(child);
                    m_render->update();
                };
                QUndoStack* stack = m_propModel->undoStack();
                stack->beginMacro(tr("reparent widget"));
                stack->push(new MoveWidgetCommand(m_propModel, child, dragStart, child->Placement));
                stack->push(new ReparentCommand(child, oldParent, newParent,
                                                static_cast<int>(newParent->Children.size()),
                                                std::move(refresh)));
                stack->push(new MoveWidgetCommand(m_propModel, child, child->Placement, rebased));
                stack->endMacro();
                log(tr("Reparented %1 into %2.")
                        .arg(QString::fromStdString(child->Name.empty() ? child->file
                                                                        : child->Name),
                             QString::fromStdString(newParent->Name.empty() ? newParent->file
                                                                            : newParent->Name)));
            });
    // Double-click on a text view: inline-edit its widget-local tag text.
    connect(m_render, &RenderView::textEditRequested, this,
            [this](model::WidgetTextView* tv, render::Rect rect) {
                beginInlineTextEdit(tv, rect);
            });
    // The canvas framed by rulers (top + left) and its pan scrollbars (right +
    // bottom), synced both ways with the camera — panning at high zoom without
    // the middle mouse button.
    auto* canvasHost = new QWidget;
    auto* canvasGrid = new QGridLayout(canvasHost);
    canvasGrid->setContentsMargins(0, 0, 0, 0);
    canvasGrid->setSpacing(0);
    m_canvasHScroll = new QScrollBar(Qt::Horizontal, canvasHost);
    m_canvasVScroll = new QScrollBar(Qt::Vertical, canvasHost);
    m_rulerH = new RulerBar(Qt::Horizontal, m_render, canvasHost);
    m_rulerV = new RulerBar(Qt::Vertical, m_render, canvasHost);
    m_rulerCorner = new QWidget(canvasHost); // blank square where the rulers meet
    m_rulerCorner->setAutoFillBackground(true);
    canvasGrid->addWidget(m_rulerCorner, 0, 0);
    canvasGrid->addWidget(m_rulerH, 0, 1);
    canvasGrid->addWidget(m_rulerV, 1, 0);
    canvasGrid->addWidget(m_render, 1, 1);
    canvasGrid->addWidget(m_canvasVScroll, 1, 2);
    canvasGrid->addWidget(m_canvasHScroll, 2, 1);
    // The button-states filmstrip (hidden until a button is selected).
    m_statesStrip = new StatesStrip(canvasHost);
    canvasGrid->addWidget(m_statesStrip, 3, 0, 1, 3);
    // Every spare pixel goes to the canvas. Without a stretch the grid shares
    // the height out by size hints, and the strip -- whose hint is larger than
    // a QRhiWidget's -- took more than half of the Editor tab the moment a
    // button was selected.
    canvasGrid->setRowStretch(1, 1);
    canvasGrid->setColumnStretch(1, 1);
    connect(m_statesStrip, &StatesStrip::stateChosen, this, [this](render::ButtonStateSel s) {
        m_render->setButtonState(s);
        for (const auto& [action, sel] : m_stateActions)
            if (sel == s)
                action->setChecked(true);
    });
    // The navigator floats over the canvas as a child of the RenderView, so it
    // is created here rather than with the docks: it has no dock of its own.
    // Hidden until the View menu (or the restored setting) asks for it.
    m_minimap = new CanvasMinimap(m_render);
    connect(m_minimap, &CanvasMinimap::closed, this, [this] {
        if (m_actMinimap != nullptr)
            m_actMinimap->setChecked(false);
    });
    connect(m_render, &RenderView::cameraChanged, this, &MainWindow::syncCanvasScrollBars);
    connect(m_render, &RenderView::cameraChanged, m_rulerH,
            qOverload<>(&QWidget::update));
    connect(m_render, &RenderView::cameraChanged, m_rulerV,
            qOverload<>(&QWidget::update));
    connect(m_render, &RenderView::hoverMoved, this, [this](QPointF v) {
        m_rulerH->setMarker(v.x());
        m_rulerV->setMarker(v.y());
    });
    connect(m_render, &RenderView::guidesEdited, this, &MainWindow::saveGuides);
    const auto scrollPan = [this] {
        if (m_syncingCanvasScroll)
            return;
        // An axis whose bar is inactive keeps its camera value (fit centering).
        const QPointF cur = m_render->pan();
        m_render->setPan(
            {m_canvasHScroll->maximum() > 0 ? -static_cast<qreal>(m_canvasHScroll->value())
                                            : cur.x(),
             m_canvasVScroll->maximum() > 0 ? -static_cast<qreal>(m_canvasVScroll->value())
                                            : cur.y()});
    };
    connect(m_canvasHScroll, &QScrollBar::valueChanged, this, scrollPan);
    connect(m_canvasVScroll, &QScrollBar::valueChanged, this, scrollPan);

    auto* editorHost = new QWidget;
    auto* editorBox = new QVBoxLayout(editorHost);
    editorBox->setContentsMargins(0, 0, 0, 0);
    editorBox->setSpacing(0);
    m_crumbBar = new CrumbBar(editorHost);
    editorBox->addWidget(m_crumbBar);
    editorBox->addWidget(canvasHost, 1);
    // The Editor tab is two pages: the start page while there is nothing to
    // draw, the canvas once there is. One dock either way -- the dock's name is
    // an ADS key, and a second central dock would be a layout change for every
    // stored perspective.
    m_startPage = new StartPage;
    connect(m_startPage, &StartPage::newAddonRequested, this, &MainWindow::newAddon);
    connect(m_startPage, &StartPage::openAddonRequested, this, &MainWindow::openAddon);
    connect(m_startPage, &StartPage::recentFileRequested, this,
            [this](const QString& file) { openPath(io::toPath(file)); });
    m_editorPages = new QStackedWidget;
    m_editorPages->addWidget(m_startPage);
    m_editorPages->addWidget(editorHost);
}

void MainWindow::buildEditorPropertiesAndOutputDocks() {
    // The File menu was built before the page existed: show the list again.
    connect(m_recent, &RecentFiles::listed, m_startPage, &StartPage::setRecentFiles);
    m_recent->rebuild();
    m_editorDock = makeDock(m_dockManager, tr("Editor"), m_editorPages);
    m_editorDock->setObjectName(QStringLiteral("dock_editor")); // stable id for the dock-stress hook

    m_propModel = new PropertyModel(this);
    // Placement/property edits change how button states look; refresh the
    // filmstrip's thumbnails (debounced inside the strip).
    connect(m_propModel->undoStack(), &QUndoStack::indexChanged, m_statesStrip,
            &StatesStrip::refreshThumbnails);
    connect(m_propModel->undoStack(), &QUndoStack::cleanChanged, this, &MainWindow::updateModified);
    // Lets the Ref editor / collection "Add from file…" load an xdb into the graph.
    m_propModel->setLoader([this](const QString& file) -> model::XdbObject* {
        return m_doc->loadInto(io::toPath(file));
    });
    // soundShow / soundHide / soundPress / soundOver: every sound the addon
    // declares is on offer, not only the ones some widget already plays.
    m_propModel->setCandidateSource(
        [this](const QString& refType) { return unreferencedCandidates(refType); });
    m_inspector = new QTreeView;
    m_inspector->setModel(m_propModel);
    m_inspector->setItemDelegate(new PropertyDelegate(this));
    m_inspector->setAlternatingRowColors(true);
    m_inspector->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    // Live edit loop: a property change re-renders the canvas immediately.
    connect(m_propModel, &QAbstractItemModel::dataChanged, this,
            [this] { m_render->update(); });
    // The hide-empty fallback of the path-addressed commands rebuilds the tree
    // without a dataChanged — repaint on the reset too.
    connect(m_propModel, &QAbstractItemModel::modelReset, this,
            [this] { m_render->update(); });
    // A command undone/redone on a no-longer-inspected object: the model has
    // switched itself; jump the tree + views after it.
    connect(m_propModel, &PropertyModel::retargeted, this, &MainWindow::retargetInspector);
    // Array editing: right-click a vector property (or one of its elements) to
    // add / remove / reorder items.
    m_inspector->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_inspector, &QTreeView::customContextMenuRequested, this,
            &MainWindow::showInspectorContextMenu);
    // The inspector with a header line naming the selected object (C# ToString()).
    m_propTitle = new QLabel(tr("(no selection)"));
    m_propTitle->setStyleSheet(QStringLiteral("padding: 3px; font-weight: bold;"));
    auto* propsContainer = new QWidget;
    auto* propsLayout = new QVBoxLayout(propsContainer);
    propsLayout->setContentsMargins(0, 0, 0, 0);
    propsLayout->setSpacing(0);
    propsLayout->addWidget(m_propTitle);
    propsLayout->addWidget(m_inspector, 1);
    m_propsDock = makeDock(m_dockManager, tr("Properties"), propsContainer);
    m_propsDock->setObjectName(QStringLiteral("dock_props"));

    // Output log dock (created before the View menu so its toggle can join it).
    m_output = new OutputPane;
    m_output->setLinkResolver(
        [this](const QString& candidate) { return resolveOutputLink(candidate); });
    connect(m_output, &OutputPane::linkActivated, this,
            [this](const QString& file, int line) { openAddonFile(file, line); });
    m_outputDock = makeDock(m_dockManager, tr("Output"), m_output);
    m_outputDock->setObjectName(QStringLiteral("dock_output"));
    m_log = new OutputLog(*m_output, *m_outputDock, this);
    connect(m_log, &OutputLog::raiseRequested, this, [this] { showDock(m_outputDock); });

    // Texture preview dock: decoded view of whatever texture the selection
    // resolves to. Tabbed beside the Editor so it gets full-size space.
    m_texturePreview = new TexturePreview;
    m_textureDock = makeDock(m_dockManager, tr("Texture"), m_texturePreview);
    m_textureDock->setObjectName(QStringLiteral("dock_texture")); // stable id for revealTexture

    // Sound player dock: audition sound files (tabs with the Output log).
    m_soundPlayer = new SoundPlayer;
    connect(m_soundPlayer, &SoundPlayer::addRequested, this, &MainWindow::addSoundsToAddon);
}

void MainWindow::buildResourceDocks() {
    connect(m_soundPlayer, &SoundPlayer::assignRequested, this, &MainWindow::assignSound);
    connect(m_soundPlayer, &SoundPlayer::removeRequested, this,
            &MainWindow::removeSoundFromGroup);
    connect(m_soundPlayer, &SoundPlayer::usagesRequested, this, &MainWindow::showSoundUsages);
    m_soundDock = makeDock(m_dockManager, tr("Sounds"), m_soundPlayer);
    // Not in a scroll area, for the reason the paks dock is not: the panel's
    // word-wrapped line makes ADS's scroll area give it its PREFERRED height,
    // taller than the bottom strip -- the list then never scrolls itself, its
    // lower rows sit under the fold, and bringing a new sound into view
    // scrolls the buttons away. The list has its own scroll bar.
    m_soundDock->setWidget(m_soundPlayer, ads::CDockWidget::ForceNoScrollArea);
    m_soundDock->setObjectName(QStringLiteral("dock_sound")); // stable id for openSound

    // Text file editor dock: localized strings / format files of the selection.
    m_textEditor = new TextFileEditor;
    m_textDock = makeDock(m_dockManager, tr("Text"), m_textEditor);
    m_textDock->setObjectName(QStringLiteral("dock_text"));

    // Diff dock: results of Tools ▸ Compare with addon… (tabs with the log).
    m_diffView = new DiffView;
    m_diffDock = makeDock(m_dockManager, tr("Diff"), m_diffView);
    m_diffDock->setObjectName(QStringLiteral("dock_diff"));

    // Localization matrix: every string × every locale, missing cells flagged.
    m_localeMatrix = new LocaleMatrix;
    m_localeDock = makeDock(m_dockManager, tr("Locales"), m_localeMatrix);
    m_localeDock->setObjectName(QStringLiteral("dock_locale"));
    connect(m_localeMatrix, &LocaleMatrix::edited, this, &MainWindow::suppressWatch);
    // A write to the extraction is still temporary, even if it did not
    // change the widget graph. Undoing a widget cannot make that write permanent.
    const auto textSaved = [this] {
        if (m_doc->isTemporary())
            m_propModel->undoStack()->resetClean();
    };
    connect(m_localeMatrix, &LocaleMatrix::fileSaved, this, textSaved);
    connect(m_textEditor, &TextFileEditor::fileSaved, this, textSaved);
    connect(m_inlineText, &InlineTextOverlay::fileSaved, this, textSaved);

    // Prototype palette: stock widget templates, double-click inserts under the
    // selection.
    m_protoPalette = new PrototypePalette;
    m_paletteDock = makeDock(m_dockManager, tr("Prototypes"), m_protoPalette);
    m_paletteDock->setObjectName(QStringLiteral("dock_palette"));
    connect(m_protoPalette, &PrototypePalette::insertRequested, this,
            [this](const QString& type, const QString& variant) {
                insertPrototypeWidget(type, variant);
            });
    // A palette prototype dropped on the canvas lands under the hit widget, at
    // the drop point.
    connect(m_render, &RenderView::prototypeDropped, this,
            [this](const QString& type, const QString& variant, model::Widget* parent,
                   QPointF localPos) { insertPrototypeWidget(type, variant, parent, localPos); });

    // Game paks: the client's own resources, browsable and extractable. The
    // index is NOT built here -- booting the window must not read 711
    // archives; the panel loads on first sight (see the dock's visibility
    // hook below) or when the user asks.
    m_pakBrowser = new PakBrowserPanel;
    m_pakDock = makeDock(m_dockManager, tr("Game Paks"), m_pakBrowser);
    // Not in a scroll area. ADS wraps a dock's widget in one by default, which
    // sizes the panel to its minimum and shows only the top of it -- here that
    // is the tree, with the preview scrolled out of sight. This panel splits
    // its own space instead.
    m_pakDock->setWidget(m_pakBrowser, ads::CDockWidget::ForceNoScrollArea);
    m_pakDock->setObjectName(QStringLiteral("dock_paks"));
    connect(m_pakDock, &ads::CDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible)
            m_pakBrowser->loadIndex();
    });
    connect(m_pakBrowser, &PakBrowserPanel::insertRequested, this,
            &MainWindow::insertPakTexture);
    // The same extraction, reached by dragging the entry onto the canvas: no
    // folder dialog, and a panel wearing the texture at the drop point.
    connect(m_render, &RenderView::pakTextureDropped, this,
            [this](const QString& path, const io::TextureDims& dims, model::Widget* parent,
                   QPointF localPos) { dropPakTexture(path, dims, parent, localPos); });
    connect(m_pakBrowser, &PakBrowserPanel::logged, this,
            [this](const QString& message) { log(message); });
    connect(m_pakBrowser, &PakBrowserPanel::failed, this,
            [this](const QString& message) { log(message, LogLevel::Error); });

    // Undo history: the command stack as a list; clicking an entry rolls the
    // document back/forward to that point.
    auto* undoView = new QUndoView(m_propModel->undoStack());
    undoView->setEmptyLabel(tr("(initial state)"));
    m_historyDock = makeDock(m_dockManager, tr("History"), undoView);
    m_historyDock->setObjectName(QStringLiteral("dock_history"));

    // Usages dock: Edit ▸ Find Usages results. Double-click reveals the usage —
    // an .xdb selects its loaded object, a .lua opens in the Scripts dock,
    // anything else externally.
    m_usagesView = new UsagesView;
}

void MainWindow::buildSearchIssuesAndCorpusDocks() {
    m_usagesDock = makeDock(m_dockManager, tr("Usages"), m_usagesView);
    m_usagesDock->setObjectName(QStringLiteral("dock_usages"));
    connect(m_usagesView, &UsagesView::usageActivated, this,
            [this](const QString& file, int line) { openAddonFile(file, line); });
    // "Replace checked": the partial, per-line rename over .lua string
    // literals; the table then re-searches to show what's left.
    connect(m_usagesView, &UsagesView::replaceRequested, this,
            [this](const QString& oldName, const QString& newName,
                   const std::vector<std::pair<fs::path, QSet<int>>>& rows) {
                if (!m_doc->isOpen())
                    return;
                if (oldName.isEmpty() || oldName == newName)
                    return;
                if (m_doc->isTemporary()) {
                    hint(tr("Use Save As before replacing files in an archive."),
                         LogLevel::Warning);
                    return;
                }
                if (m_scriptEditor && m_scriptEditor->hasUnsavedChanges() &&
                    std::ranges::any_of(rows, [this](const auto& row) {
                        return io::toQString(row.first) == m_scriptEditor->currentFilePath();
                    })) {
                    hint(tr("The script editor has unsaved changes. Save them first?"));
                    return;
                }
                const auto result = std::make_shared<refs::ScriptRename>();
                auto usages = std::make_shared<std::vector<refs::Usage>>();
                auto index = std::make_shared<ScriptEditor::Index>();
                schedule(this,
                         {.title = tr("Replace in files"),
                          .work =
                              [rows, oldName, newName, result, usages, index,
                               dir = m_doc->project()->location()](base::Job& job) {
                                  FileBatch batch(job);
                                  int done = 0;
                                  for (const auto& [path, lines] : rows) {
                                      if (job.canceled())
                                          return;
                                      job.report(io::toQString(path.filename()), done++,
                                                 static_cast<int>(rows.size()));
                                      if (lines.isEmpty() || !io::hasExtension(path, ".lua"))
                                          continue;
                                      if (!withinAddon(path, dir)) {
                                          job.error() = tr("File is outside the open addon: %1")
                                                            .arg(io::toQString(path));
                                          return;
                                      }
                                      QFile file(io::toQString(path));
                                      if (!file.open(QIODevice::ReadOnly)) {
                                          job.error() = file.errorString();
                                          return;
                                      }
                                      const auto before = file.readAll();
                                      auto bytes = before;
                                      if (file.error() != QFileDevice::NoError) {
                                          job.error() = file.errorString();
                                          return;
                                      }
                                      const int count = refs::detail::replaceInLuaLiterals(
                                          bytes, oldName.toUtf8(), newName.toUtf8(), &lines,
                                          refs::CaseMode::Preserve);
                                      if (count == 0)
                                          continue;
                                      if (auto written = batch.replace(path, before, bytes);
                                          !written) {
                                          job.error() = written.error();
                                          return;
                                      }
                                      ++result->files;
                                      result->replacements += count;
                                  }
                                  batch.commit([&] {
                                      *usages = refs::findUsages(dir, oldName);
                                      *index = ScriptEditor::indexFiles(dir);
                                  });
                              },
                          .ready =
                              [this, oldName, newName, result, usages, index] {
                                  suppressWatch();
                                  log(tr("Replaced “%1” → “%2”: %3 occurrence(s) in %4 file(s).")
                                          .arg(oldName, newName)
                                          .arg(result->replacements)
                                          .arg(result->files));
                                  m_usagesView->showUsages(oldName, *usages);
                                  if (m_scriptEditor && !m_scriptEditor->hasUnsavedChanges()) {
                                      m_scriptEditor->prepareIndex(std::move(*index));
                                      m_scriptEditor->setAddon(m_doc->root(),
                                                               m_doc->project()->location());
                                  }
                              },
                          .access = Access::Document});
            });

    // Search dock: Edit ▸ Find in Files. The panel owns the query and the
    // result list; the window runs the search, because the addon root, the
    // editor's unsaved buffers and the progress card are its.
    m_searchPanel = new SearchPanel;
    m_searchDock = makeDock(m_dockManager, tr("Search"), m_searchPanel);
    m_searchDock->setObjectName(QStringLiteral("dock_search"));
    connect(m_searchPanel, &SearchPanel::searchRequested, this, &MainWindow::runSearch);
    connect(m_searchPanel, &SearchPanel::matchActivated, this,
            [this](const QString& file, int line) { openAddonFile(file, line); });
    connect(m_searchPanel, &SearchPanel::replaceRequested, this,
            &MainWindow::applySearchReplace);

    // Problems dock: the validator's findings, filterable and clickable —
    // a widget-name target reveals it in the tree, a file target routes
    // through openAddonFile (scripts land on the exact line).
    m_issuesPanel = new IssuesPanel;
    m_issuesDock = makeDock(m_dockManager, tr("Problems"), m_issuesPanel);
    m_issuesDock->setObjectName(QStringLiteral("dock_issues"));

    // Corpus dock: the thirty-two published addons the gate runs, run from
    // here. Its own dock rather than a tab of the Emulator: that one is about
    // ONE run and its seven tabs already say so, while this is about a set.
    m_corpusPanel = new CorpusPanel;
    m_corpusDock = makeDock(m_dockManager, tr("Corpus"), m_corpusPanel);
    m_corpusDock->setObjectName(QStringLiteral("dock_corpus"));
    m_corpusPanel->setCorpusDir(
        QSettings().value(QStringLiteral("corpus/dir")).toString().trimmed());
    connect(m_corpusPanel, &CorpusPanel::message, this,
            [this](const QString& text) { log(text, LogLevel::Info, LogCategory::Emulator); });
    // "Debug this one": open the failing addon and arm the breakpoint that
    // stops where it went wrong. The panel owns no document, so it asks.
    connect(m_corpusPanel, &CorpusPanel::debugRequested, this,
            [this](const QString& addonDir) { debugCorpusAddon(addonDir); });
    // (What the Emulator dock, the run and the script editor say to the window
    // -- a stop, a breakpoint edited in the gutter or in the dock, a journal to
    // replay -- is wired at the END of this function, once all three exist.
    // It used to be wired here, against three null pointers, and connected
    // nothing.)
    connect(m_issuesPanel, &IssuesPanel::issueActivated, this,
            [this](const QString& target, int line) {
                if (target.contains(u'/') || target.contains(u'\\')) {
                    openAddonFile(target, line);
                    return;
                }
                showDock(m_treeDock);
                m_treePanel->revealByLabel(target);
            });
    connect(m_issuesPanel, &IssuesPanel::countsChanged, this, [this](int errors, int warnings) {
        m_issuesDock->setWindowTitle(errors + warnings > 0
                                         ? tr("Problems (%1)").arg(errors + warnings)
                                         : tr("Problems"));
    });

    // Emulator dock: the run's transport, its clock, and the two manual ways
    // into a running addon (a declared reaction, or an event by name).
    m_emuSession = new EmulatorSession(this);
    m_emuPanel = new EmulatorPanel;
}

void MainWindow::buildDependenciesDock() {
    auto* const dependencies = deps::panel(
        this,
        [this] {
            return m_doc->isOpen() ? io::toQString(m_doc->project()->location()) : QString{};
        },
        [this] { return unsavedItems().empty() && !m_emuSession->active(); },
        [this] {
            if (m_doc->isOpen())
                openPath(m_doc->root()->fullPath());
        });
    m_dependenciesDock = makeDock(m_dockManager, tr("Dependencies"), dependencies);
    m_dependenciesDock->setObjectName(QStringLiteral("dock_dependencies"));
}

void MainWindow::buildEmulatorDock() {
    // The console's traffic pane links and opens files the way the Output
    // dock does: same resolver, same router.
    m_emuPanel->trafficPane()->setLinkResolver(
        [this](const QString& candidate) { return resolveOutputLink(candidate); });
    connect(m_emuPanel->trafficPane(), &OutputPane::linkActivated, this,
            [this](const QString& file, int line) { openAddonFile(file, line); });
    m_emuDock = makeDock(m_dockManager, tr("Emulator"), m_emuPanel);
    m_emuDock->setObjectName(QStringLiteral("dock_emulator"));
    connect(m_emuSession, &EmulatorSession::logged, this, [this](const emu::LogLine& line) {
        // The library says these in English, on purpose: the CLI's output and
        // the suites' assertions read them, and a translated sentence would
        // break both. What a line is ABOUT travels beside the prose as a kind
        // and a subject, so the window can say it in the user's language
        // without anything having to parse a sentence.
        const QString text = [&line] {
            switch (line.kind) {
                case emu::LogLine::Kind::Unimplemented:
                    return tr("not implemented by the emulator: %1").arg(line.subject);
                case emu::LogLine::Kind::StandIn:
                    return tr("answered with a stand-in: %1").arg(line.subject);
                case emu::LogLine::Kind::StockInterface:
                    return tr("the client's own interface: %1").arg(line.subject);
                case emu::LogLine::Kind::UndocumentedEvent:
                    return tr("a handler on an event no documentation names: %1")
                        .arg(line.subject);
                case emu::LogLine::Kind::Message:
                case emu::LogLine::Kind::Remark:
                    break;
            }
            return line.text;
        }();
        // The addon's own words are one voice, the emulator talking about the
        // run is another; the Output dock lets either be switched off alone.
        const LogLevel level = line.level == emu::LogLine::Level::Error     ? LogLevel::Error
                               : line.level == emu::LogLine::Level::Warning ? LogLevel::Warning
                                                                            : LogLevel::Info;
        const LogCategory category =
            line.kind == emu::LogLine::Kind::Message ? LogCategory::Addon : LogCategory::Emulator;
        const QString said = QString::fromUtf8("\u2022 ") + text;
        log(said, level, category);
        // And once more into the emulator's console, beside what was asked.
        m_emuPanel->appendTraffic({.text = said, .level = level, .category = category});
    });
    connect(m_emuSession, &EmulatorSession::failed, this, [this](const QString& message) {
        log(tr("Emulator: %1").arg(message), LogLevel::Error, LogCategory::Emulator);
    });
    // Script failures land in Problems like any other finding, so the existing
    // jump-to-line path (chunk names are absolute file paths) works on them.
    connect(m_emuSession, &EmulatorSession::scriptErrors, this,
            [this](const std::vector<emu::ScriptError>& errors) {
                std::vector<validate::Issue> issues;
                issues.reserve(errors.size());
                for (const emu::ScriptError& error : errors) {
                    issues.push_back(validate::Issue{
                        .severity = validate::Issue::Severity::Error,
                        .category = tr("Emulator"),
                        .message = error.message,
                        .target = QString::fromStdString(error.chunk),
                        .line = error.line});
                    log(tr("Emulator: %1").arg(error.message), LogLevel::Error,
                        LogCategory::Emulator);
                    // The call stack goes to the log rather than the Problems
                    // dock: it is what actually says which of the addon's
                    // functions got there, and it is several lines long. Each
                    // frame's `path:line` is a link there.
                    for (const QString& frame : error.traceback.split(QLatin1Char('\n'),
                                                                     Qt::SkipEmptyParts))
                        log(QStringLiteral("    %1").arg(frame.trimmed()), LogLevel::Error,
                            LogCategory::Emulator);
                }
                m_issuesPanel->setSourceIssues(QStringLiteral("emulator"), std::move(issues));
                showDock(m_issuesDock);
            });
    // A run owns the sandbox graph the canvas draws, so the canvas has to be
    // handed over and taken back in step with the session's own state.
    connect(m_emuSession, &EmulatorSession::stateChanged, this,
            [this](EmulatorSession::State state) {
                const bool active = state != EmulatorSession::State::Stopped;
                // A run starting dims what the log said before it, so the
                // lines that follow read as this run's and the previous run's
                // stay legible as history (Qt Creator's grayOutOldContent).
                if (active && !m_emuRunActive) {
                    m_output->grayOutOldContent();
                    m_emuPanel->trafficPane()->grayOutOldContent();
                    m_log->runStarted(); // "first error" counts per run
                }
                m_emuRunActive = active;
                // A run starting drops the last profile's costs from the text;
                // one stopping writes its own there (the session keeps it).
                showProfileCostsInEditor();
                // The document's undo stack is not part of a run, and reaching
                // into it mid-run would restore a pre-run shape over a graph the
                // scripts have moved on from (graph_snapshot.h names the
                // hazard). Off for the duration, back on at Stop -- the history
                // itself is untouched.
                if (m_actUndo != nullptr)
                    m_actUndo->setEnabled(!active && m_propModel->undoStack()->canUndo());
                if (m_actRedo != nullptr)
                    m_actRedo->setEnabled(!active && m_propModel->undoStack()->canRedo());
                m_historyDock->setEnabled(!active);
                m_actEmuStart->setEnabled(!active);
                m_actEmuStop->setEnabled(active);
                m_actEmuPause->setEnabled(active);
                m_actEmuPause->setChecked(state == EmulatorSession::State::Paused);
                m_actEmuStepFrame->setEnabled(active);
                m_actEmuStepSecond->setEnabled(active);
                // The debugger's transport answers a stop, so it is live only
                // while there is a stop to answer. Everything else is locked
                // out for the duration: the addon's Lua frames are on the C++
                // stack, and Run or a canvas click would re-enter the run.
                const bool broken = state == EmulatorSession::State::Broken;
                for (QAction* const action :
                     {m_actDebugContinue, m_actDebugStepInto, m_actDebugStepOver, m_actDebugStepOut,
                      m_actDebugRunTo, m_actDebugStepOutFrame})
                    action->setEnabled(broken);
                if (broken) {
                    m_actEmuStart->setEnabled(false);
                    m_actEmuPause->setEnabled(false);
                    m_actEmuStepFrame->setEnabled(false);
                    m_actEmuStepSecond->setEnabled(false);
                    // THE CANVAS LETS GO OF THE RUN'S GRAPH FOR THE DURATION,
                    // and this is not cosmetic. A stop happens INSIDE a Lua
                    // call, and the call the addon is stopped in is usually one
                    // that is building the graph -- half a window, a container
                    // whose children are still being appended. Painting that is
                    // meaningless at best; measured, it is a segfault, in
                    // layoutNode walking a widget the run had not finished
                    // making. The run itself is untouched: the graph comes back
                    // the moment it resumes.
                    m_render->setRoot(nullptr);
                } else if (m_emuSession->active() && m_emuSession->runtime() != nullptr) {
                    m_render->setRoot(m_emuSession->runtime()->screenRoot());
                }
                if (!active && m_render->inputMode() == RenderView::InputMode::Play) {
                    m_render->setInputMode(RenderView::InputMode::Edit);
                    resetCanvas(); // back to the document's own graph
                    // Release every selection-fed view while the sandbox is
                    // still alive. The same document and undo stack resume.
                    m_treePanel->rebuild(m_doc->root());
                    onObjectSelected(nullptr);
                    m_propModel->setEditPolicy(PropertyModel::EditPolicy::Editable);
                    m_treePanel->setEditPolicy(ObjectTreePanel::EditPolicy::Editable);
                    m_render->setEditorFlags(m_treePanel->hiddenWidgets(),
                                             m_treePanel->lockedWidgets());
                }
                // Last, because the layout switch reads the state everything
                // above has just finished settling -- the profile a stop leaves
                // behind included.
                followRunPerspective();
            });
}

void MainWindow::wireEmulatorSession() {
    wireRunScreen();
    wireRunInput();
}

void MainWindow::wireRunScreen() {
    // A change of member is a change of graph even when both selected the
    // same sheet IDs and the clock is paused. All borrowed hooks follow it.
    connect(m_emuSession, &EmulatorSession::shownMemberChanged, this,
            &MainWindow::attachCanvasToRun);
    connect(m_emuSession, &EmulatorSession::stylesChanged, this, &MainWindow::syncRunStyles);
    connect(m_emuSession, &EmulatorSession::advanced, this, [this](std::int64_t) {
        syncRunCursor();
        m_render->update();
    });
    // A resized game window is a new virtual screen: the canvas lays the run
    // out in it, as the run itself now does.
    connect(m_emuSession, &EmulatorSession::screenResized, this, [this] {
        if (const emu::AddonRuntime* const run = m_emuSession->runtime(); run != nullptr)
            m_render->setRunScreen(runScreenOf(*run));
    });
    // The run decides how faithfully it clips; the canvas follows it, and only
    // while a run is on -- editing sees everything, including what the game
    // would cut away.
    connect(m_emuSession, &EmulatorSession::clipFidelityChanged, this, [this] {
        if (const auto* run = m_emuSession->runtime(); m_emuSession->active() && run != nullptr)
            m_render->setClipPolicy(run->layout().clipPolicy());
    });
    connect(m_emuSession, &EmulatorSession::visibilityFidelityChanged, this,
            [this](EmulatorSession::VisibilityFidelity fidelity) {
                if (m_emuSession->active())
                    m_render->setVisibilityPolicy(
                        fidelity == EmulatorSession::VisibilityFidelity::AsTheGameDoes
                            ? render::LayoutOptions::VisibilityPolicy::Honour
                            : render::LayoutOptions::VisibilityPolicy::Ignore);
            });
}

void MainWindow::afterRunInput() {
    // Canvas input during a run belongs to the addon: the run resolves each
    // gesture against its own graph (only it knows which widgets are alive),
    // and the canvas repaints because a reaction may have moved something.
    // A press can start a drag, and a drag is when an addon asks for a cursor.
    using Command = emu::AddonRuntime::ClientCommand;
    if (auto* run = m_emuSession->inputRuntime()) {
        const auto command = run->takeClientCommand();
        if (command != Command::None) {
            stopEmulator();
            if (command == Command::Restart)
                startEmulator();
            return;
        }
    }
    syncRunCursor();
    m_render->update();
}

void MainWindow::wireRunPointerInput() {
    const auto kbFlagsOf = [](Qt::KeyboardModifiers modifiers) {
        using enum emu::KeyboardFlag;
        unsigned flags = emu::keyboardMask(None);
        if (modifiers.testFlag(Qt::ShiftModifier))
            flags |= emu::keyboardMask(Shift);
        if (modifiers.testFlag(Qt::ControlModifier))
            flags |= emu::keyboardMask(Ctrl);
        if (modifiers.testFlag(Qt::AltModifier))
            flags |= emu::keyboardMask(Alt);
        return static_cast<int>(flags);
    };
    // The canvas can keep sending input while the run is stopped inside Lua.
    // Only the end of a pointer gesture is kept, as a cancellation on resume.
    const auto mouseButtonOf = [](Qt::MouseButton button)
        -> std::optional<emu::AddonRuntime::MouseButton> {
        using enum emu::AddonRuntime::MouseButton;
        switch (button) {
            case Qt::LeftButton: return Left;
            case Qt::RightButton: return Right;
            case Qt::MiddleButton:
                return Middle;
            default: return std::nullopt;
        }
    };
    const auto playPress = [this, kbFlagsOf, mouseButtonOf](
                               QPointF pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                               emu::AddonRuntime::ClickKind kind) {
        const auto mouseButton = mouseButtonOf(button);
        if (!mouseButton)
            return;
        if (auto* run = m_emuSession->pointerRuntime()) {
            // The release arrives separately, including after a double press.
            // A press on an empty part of the canvas is a normal outcome.
            const auto x = base::saturateToFloat(pos.x());
            const auto y = base::saturateToFloat(pos.y());
            static_cast<void>(run->press(x, y, *mouseButton, kind, kbFlagsOf(modifiers)));
            // The press also selects the widget in the inspector.
            if (const model::Widget* const picked = run->layout().pickAt(x, y))
                // const_cast: the run's layout is const-in, the widget behind it
                // is the sandbox graph we own mutably (см. docs/guideline-exceptions.md#5).
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                m_propModel->switchObject(const_cast<model::Widget*>(picked));
        }
        afterRunInput();
    };
    connect(m_render, &RenderView::playPressed, this,
            [playPress](QPointF pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
                playPress(pos, button, modifiers, emu::AddonRuntime::ClickKind::Single);
            });
    connect(m_render, &RenderView::playDoublePressed, this,
            [playPress](QPointF pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
                playPress(pos, button, modifiers, emu::AddonRuntime::ClickKind::Double);
            });
    connect(m_render, &RenderView::playReleased, this,
            [this, kbFlagsOf, mouseButtonOf](
                QPointF pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                emu::CursorOutside outside) {
                const auto mouseButton = mouseButtonOf(button);
                if (!mouseButton)
                    return;
                if (auto* run = m_emuSession->pointerRuntime()) {
                    run->release(base::saturateToFloat(pos.x()), base::saturateToFloat(pos.y()),
                                 *mouseButton, kbFlagsOf(modifiers), outside);
                } else if (*mouseButton == emu::AddonRuntime::MouseButton::Left) {
                    m_emuSession->cancelPointerGesture();
                }
                afterRunInput();
            });
    connect(m_render, &RenderView::playCursorMoved, this,
            [this, kbFlagsOf](QPointF pos, Qt::MouseButtons buttons,
                                         Qt::KeyboardModifiers modifiers,
                                         emu::CursorOutside outside) {
                if (auto* run = m_emuSession->pointerRuntime()) {
                    if (!buttons.testFlag(Qt::LeftButton))
                        run->cancelPointerGesture();
                    run->moveCursor(base::saturateToFloat(pos.x()), base::saturateToFloat(pos.y()),
                                    outside, kbFlagsOf(modifiers));
                } else if (!buttons.testFlag(Qt::LeftButton)) {
                    m_emuSession->cancelPointerGesture();
                }
                afterRunInput();
            });
    connect(m_render, &RenderView::playPointerCancelled, this, [this] {
        if (!m_emuSession->active())
            return;
        m_emuSession->cancelPointerGesture();
        afterRunInput();
    });
    connect(m_render, &RenderView::playCursorLeft, this, [this] {
        if (!m_emuSession->active())
            return;
        if (emu::AddonRuntime* const run = m_emuSession->inputRuntime(); run != nullptr)
            run->clearCursor(emu::AddonRuntime::CursorExit::HoverOnly);
        afterRunInput();
    });
}

void MainWindow::wireRunInput() {
    wireRunPointerInput();
    // The keyboard. Where a keystroke lands is the run's business -- it holds
    // the focus -- so the window only carries it across.
    m_render->setPlayKeyClaim([this](const QString& key) {
        const auto* run = m_emuSession->inputRuntime();
        return run != nullptr && run->claimsKeyStroke(key);
    });
    connect(m_render, &RenderView::playKeyPressed, this,
            [this](const QString& key, const QString& text,
                               emu::InputEntry::KeyRepeat repeat) {
                auto* run = m_emuSession->inputRuntime();
                if (run == nullptr)
                    return;
                if (key == u"Return" && repeat == emu::InputEntry::KeyRepeat::First &&
                    run->focusedWidget() == nullptr && !run->hasStockChat() &&
                    !run->claimsKeyStroke(key)) {
                    m_emuPanel->focusChatLine();
                    return;
                }
                run->pressKeyStroke(key, text, repeat);
                afterRunInput();
            });
    connect(m_render, &RenderView::playWheel, this,
            [this](QPointF pos, int notches) {
                emu::AddonRuntime* const run = m_emuSession->inputRuntime();
                if (run == nullptr || notches == 0)
                    return;
                const auto direction = notches > 0 ? emu::AddonRuntime::WheelDirection::Up
                                                   : emu::AddonRuntime::WheelDirection::Down;
                for (int i = 0; i < std::abs(notches); ++i)
                    // Scrolling over nothing scrollable is a normal outcome.
                    static_cast<void>(run->wheel(static_cast<float>(pos.x()),
                                                 static_cast<float>(pos.y()), direction));
                afterRunInput();
            });
}

void MainWindow::buildReferenceApiHelpAndScriptDocks() {
    // Reference dock: a second addon, read-only, to copy widgets from (with
    // their texture / text / script dependencies).
    m_referencePanel = new ReferencePanel;
    m_referenceDock = makeDock(m_dockManager, tr("Reference"), m_referencePanel);
    m_referenceDock->setObjectName(QStringLiteral("dock_reference"));
    connect(m_referencePanel, &ReferencePanel::copyRequested, this,
            &MainWindow::importReferenceWidget);

    // API help dock: the official Allods docs page for an inspector field (F1)
    // or an API function card (script editor).
    m_apiHelp = new ApiHelpPanel;
    m_apiHelpDock = makeDock(m_dockManager, tr("API Help"), m_apiHelp);
    m_apiHelpDock->setObjectName(QStringLiteral("dock_apihelp"));
    auto* helpShortcut = new QShortcut(QKeySequence(Qt::Key_F1), m_inspector);
    helpShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(helpShortcut, &QShortcut::activated, this, &MainWindow::showApiHelpForInspector);

    // Scripts dock: the in-app Lua editor (highlighting, API completion, the
    // widget-name cross-check). Tabs with the Editor canvas for full height.
    m_scriptEditor = new ScriptEditor;
    connect(m_scriptEditor, &ScriptEditor::modificationChanged, this, &MainWindow::updateModified);
    connect(m_scriptEditor, &ScriptEditor::permanentCopyRequested, this, &MainWindow::saveAddonAs);
    m_scriptDock = makeDock(m_dockManager, tr("Scripts"), m_scriptEditor);
    m_scriptDock->setObjectName(QStringLiteral("dock_scripts"));
    connect(m_scriptEditor, &ScriptEditor::currentFileChanged, this,
            [this](const QString& file) {
                m_scriptEditor->setIssueMarks(m_issuesPanel->issuesForFile(file));
            });
    // A different script in the buffer: its own functions' costs, or none.
    connect(m_scriptEditor, &ScriptEditor::currentFileChanged, this,
            [this](const QString&) { showProfileCostsInEditor(); });
    // The editor's hover asks the dock what a name holds while the run is
    // stopped; the dock answers from its snapshot (hover_arbiter.h ranks it
    // above the server's text).
    m_scriptEditor->setDebugHoverSource(
        [this](const QString& absPath, int line, const QString& identifier) {
            return m_emuPanel->hoverValue(absPath, line, identifier);
        });
    // "Run to this line" in the text's own menu, while there is a run to send.
    connect(m_scriptEditor, &ScriptEditor::contextMenuBuilding, this,
            [this](QMenu* menu, const QString& absPath, int line) {
                if (m_emuSession->state() != EmulatorSession::State::Broken)
                    return;
                menu->addSeparator();
                menu->addAction(tr("Run to Line %1").arg(line), this, [this, absPath, line] {
                    static_cast<void>(m_emuSession->runTo(absPath, line));
                });
            });
    connect(m_scriptEditor, &ScriptEditor::helpRequested, this, [this](const QString& symbol) {
        m_apiHelp->showSymbol(symbol);
        showDock(m_apiHelpDock);
    });
    connect(m_scriptEditor, &ScriptEditor::fileSaved, this, [this] {
        suppressWatch();
        if (!isWindowModified())
            dropDraft();
    });
    // LSP go-to-definition across files rides the common file router.
    connect(m_scriptEditor, &ScriptEditor::openFileRequested, this,
            [this](const QString& absPath, int line) { openAddonFile(absPath, line); });
    // Shift+F12 (semantic references) lands in the same dock as Find Usages.
    connect(m_scriptEditor, &ScriptEditor::usagesFound, this,
            [this](const QString& name, const std::vector<refs::Usage>& usages) {
                m_usagesView->showUsages(name, usages);
                showDock(m_usagesDock);
            });
    // The server's diagnostics join the Problems dock, one source per file.
    connect(m_scriptEditor, &ScriptEditor::lspIssuesChanged, this,
            [this](const QString& absPath, const std::vector<validate::Issue>& issues) {
                m_issuesPanel->setSourceIssues(QStringLiteral("lsp:") + absPath, issues);
            });
    // …and so do the notes the scripts leave their author, as one source for
    // the whole addon: the scan walks every file, not the open one.
    connect(m_scriptEditor, &ScriptEditor::todosFound, this,
            [this](const std::vector<validate::Issue>& issues) {
                m_issuesPanel->setSourceIssues(QStringLiteral("todo"), issues);
            });

    // The run, its dock and the script editor, talking to the window. Wired
    // here and not beside the docks above because every sender below has to
    // EXIST: connect() on a null sender connects nothing and says nothing.
    AOUI_EXPECTS(m_emuPanel != nullptr && m_emuSession != nullptr && m_scriptEditor != nullptr);
    // A dear function in the profile is a place in a script; opening it is the
    // next thing anybody does after reading the row.
    connect(m_emuPanel, &EmulatorPanel::openScriptRequested, this,
            [this](const QString& path, int line) { openAddonFile(path, line); });
}

void MainWindow::wireDebuggerAndScriptEditor() {
    // The dock edited the armed set (it has already written it to the session):
    // the gutter redraws and the set is stored.
    connect(m_emuPanel, &EmulatorPanel::breakpointsChanged, this, [this] {
        showBreakpointsInEditor();
        saveBreakpoints();
    });
    // A journal to play back. The dock read the file; the window owns the addon
    // and does the starting, the same as Run.
    connect(m_emuPanel, &EmulatorPanel::replayRequested, this,
            [this](const QByteArray& journal) { replayEmulator(journal); });
    // The gutter and the window agree on one list: the editor draws what the
    // session is armed with, and a click there changes that list rather than
    // any state of its own.
    connect(m_scriptEditor, &ScriptEditor::breakpointToggled, this,
            [this](const QString& path, int line) { toggleBreakpointAt(path, line); });
    connect(m_scriptEditor, &ScriptEditor::currentFileChanged, this,
            [this](const QString&) { showBreakpointsInEditor(); });
    // And the other direction: the text under a breakpoint moved, so the
    // breakpoint moves with it -- condition, logpoint and all.
    connect(m_scriptEditor, &ScriptEditor::breakpointsMoved, this,
            [this](const QString& path, const QList<int>& was, const QList<int>& now) {
                moveBreakpointsIn(path, was, now);
            });
    connect(m_scriptEditor, &ScriptEditor::breakpointMenuRequested, this,
            [this](const QString& path, int line, const QPoint& globalPos) {
                showGutterBreakpointMenu(path, line, globalPos);
            });
    // Where the run is stopped, painted on the file it is stopped in -- and
    // what the frame holds, written beside the lines that declared it.
    const auto renderForEditor = [this](const emu::Variable& value) {
        return m_emuPanel->renderValue(value);
    };
    connect(m_emuSession, &EmulatorSession::stoppedAt, this,
            [this, renderForEditor](const emu::StopEvent& stop) {
                showDock(m_emuDock);
                // The innermost frame the author WROTE. A stop on an API call
                // stands in the C function being entered, an error raised by
                // the host stands in the host, and both have a Lua frame right
                // behind them -- which is the line the person came to see.
                const auto written = std::ranges::find_if(
                    stop.frames, [](const emu::StackFrame& frame) { return frame.line > 0; });
                if (written == stop.frames.end()) {
                    // A seam stops before its handler has a frame, and stripped
                    // bytecode has no lines: there is no place to open, but the
                    // run IS stopped, and the bar must not say otherwise.
                    if (m_debugWhereBar != nullptr)
                        m_debugWhereBar->setText(
                            tr("stopped: %1").arg(QString::fromStdString(stop.detail)));
                    return;
                }
                openAddonFile(QString::fromStdString(written->chunk), written->line);
                m_scriptEditor->setExecutionLine(written->line);
                m_scriptEditor->showFrameValues(*written, renderForEditor);
                if (m_debugWhereBar != nullptr)
                    m_debugWhereBar->setText(
                        tr("stopped at %1:%2")
                            .arg(QFileInfo(QString::fromStdString(written->chunk)).fileName())
                            .arg(written->line));
            });
    // The stack selection moved: the values follow the frame being looked at.
    connect(m_emuPanel, &EmulatorPanel::frameShown, this,
            [this, renderForEditor](const emu::StackFrame& frame) {
                if (m_emuSession->state() == EmulatorSession::State::Broken)
                    m_scriptEditor->showFrameValues(frame, renderForEditor);
            });
    connect(m_emuSession, &EmulatorSession::resumedRun, this, [this] {
        m_scriptEditor->setExecutionLine(0);
        m_scriptEditor->setRunAnnotations(ScriptEditor::RunNotes::DebugValue, {});
        // The pinned values stay, dimmed: what they hold is what the run held
        // when it was last standing still, and that is worth more than a gap.
        m_scriptEditor->markPinsStale();
        if (m_debugWhereBar != nullptr)
            m_debugWhereBar->setText(tr("not stopped"));
    });
    // A stack saved as findings: one per addon frame, so the Problems dock's
    // F6 walks it and its double-click opens each frame. The source is its
    // own ("debugger", not "emulator") so saving a stack does not wipe the
    // run's script errors, and the next run start drops both.
    connect(m_emuPanel, &EmulatorPanel::stackIssuesRequested, this,
            [this](const std::vector<validate::Issue>& issues) {
                m_issuesPanel->setSourceIssues(QStringLiteral("debugger"), issues);
                showDock(m_issuesDock);
            });
}

} // namespace aoui::app
