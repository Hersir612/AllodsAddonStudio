// MainWindow, the part that arranges the docks: where each panel belongs,
// the factory layout and the way back to it, showing and going to a panel,
// and the per-job perspectives.

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>

#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QToolBar>

#include "ads_globals.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/dock_util.h"
#include "app/perspectives.h"
#include "emu/perf_report.h" // PerfReport: whether a finished run left numbers

namespace aoui::app {

namespace {

// The factory layout's proportions, in pixels of the default window; a
// splitter scales them to the window it actually gets.
constexpr int kTreeColumnWidth = 280;
constexpr int kEditorColumnWidth = 960;
constexpr int kPropertiesColumnWidth = 360;
constexpr int kEditorHeight = 680;
constexpr int kBottomStripHeight = 220;

} // namespace

// Where each panel belongs, for the days it belongs nowhere: the same
// neighbour/side pairs buildDocks() lays out below. Editor, Tree and Properties
// are anchors, each its own home -- the canvas in the middle, the tree a column
// to its left, the inspector a column to its right. Everything else tabs onto
// one of them, except Output, which splits off under the editor. Nothing calls
// the Tree's area home but the Tree: a panel raised there would cover it, and
// the tree being covered is what this arrangement exists to end.
void MainWindow::placeDock(ads::CDockWidget* dock, DockPlacement how) {
    if (dock == nullptr)
        return;
    const ads::CDockWidget* neighbour = m_outputDock; // the bottom strip holds most panels
    ads::DockWidgetArea where = ads::CenterDockWidgetArea;
    if (dock == m_editorDock) {
        neighbour = nullptr;
    } else if (dock == m_treeDock) {
        neighbour = nullptr;
        where = ads::LeftDockWidgetArea;
    } else if (dock == m_propsDock) {
        neighbour = nullptr;
        where = ads::RightDockWidgetArea;
    } else if (dock == m_outputDock) {
        neighbour = m_editorDock;
        where = ads::BottomDockWidgetArea;
    } else if (dock == m_textureDock || dock == m_scriptDock) {
        neighbour = m_editorDock;
    } else if (dock == m_paletteDock || dock == m_referenceDock || dock == m_pakDock) {
        neighbour = m_propsDock;
    }
    if (how == DockPlacement::Raise)
        ensureDockVisible(*m_dockManager, *dock, neighbour, where);
    else
        rehomeUnassignedDock(*m_dockManager, *dock, neighbour, where);
}

void MainWindow::removePluginDock(const QString& objectName) {
    if (m_dockManager == nullptr)
        return;
    ads::CDockWidget* const dock = m_dockManager->findDockWidget(objectName);
    if (dock == nullptr)
        return;
    m_dockManager->removeDockWidget(dock);
    // The panel goes NOW and the shell goes next turn, and the split is not
    // fussiness. The panel holds callbacks into a Lua state that is closed a
    // moment from here, so it must not outlive its plugin by even one event
    // loop turn. The dock SHELL, on the other hand, must: ADS posts
    // `QTimer::singleShot(0, …, [TabWidget]{ ensureWidgetVisible(TabWidget) })`
    // whenever a tab becomes current (DockAreaTabBar.cpp:114, their workaround
    // for #520), and that lambda holds the tab -- which is the dock's own
    // child -- as a raw pointer. Deleting the dock straight away left that call
    // pointing at freed memory; measured, as a segfault on the way out of a
    // self-test that had passed every check.
    const std::unique_ptr<QWidget> panel{dock->takeWidget()}; // freed on return
    dock->deleteLater();
}

void MainWindow::showPluginDock(const QString& objectName, DockRequest request) {
    if (m_dockManager == nullptr)
        return;
    ads::CDockWidget* const dock = m_dockManager->findDockWidget(objectName);
    if (dock == nullptr)
        return;
    if (request == DockRequest::Show)
        ensureDockVisible(*m_dockManager, *dock, m_outputDock, ads::CenterDockWidgetArea);
    else
        dock->toggleView(false);
}

// Every dock, in layout order: an anchor always precedes the panels that tab
// onto it, which is what makes rehomeUnassignedDocks a single pass.
std::vector<ads::CDockWidget*> MainWindow::docksInLayoutOrder() const {
    return {m_editorDock,    m_treeDock,   m_propsDock,   m_outputDock,  m_paletteDock,
            m_referenceDock, m_pakDock,    m_textureDock, m_scriptDock,  m_soundDock,
            m_textDock,      m_diffDock,   m_localeDock,  m_historyDock, m_usagesDock,
            m_searchDock,    m_issuesDock, m_emuDock,     m_corpusDock,  m_dependenciesDock,
            m_apiHelpDock};
}

// Undo the one thing a restored layout gets wrong: panels it never heard of
// come back belonging to no dock area at all.
void MainWindow::rehomeUnassignedDocks() {
    for (ads::CDockWidget* dock : docksInLayoutOrder())
        placeDock(dock, DockPlacement::RehomeIfUnassigned);
}

// The Tree is open in every layout, whatever the layout that was just restored
// says: one written before the panel became permanent may have recorded it
// closed, and so may each of the four stored perspectives.
void MainWindow::ensureTreePresent() {
    reopenPermanentDock(*m_dockManager, *m_treeDock, nullptr, ads::LeftDockWidgetArea);
}

void MainWindow::showDock(ads::CDockWidget* dock) { placeDock(dock, DockPlacement::Raise); }

// View ▸ Go to Panel (Alt+1…9): a hidden panel is shown and focused, one
// behind another tab is raised and focused, a focused one is hidden -- the
// same key both ways, as Qt Creator numbers its output panes. A permanent
// panel (the Tree) has no "hidden": the key only ever brings it forward.
void MainWindow::goToDock(ads::CDockWidget* dock) {
    if (dock == nullptr)
        return;
    QWidget* const panel = dock->widget();
    // The window's own focus widget, not the application's: a shortcut fired
    // in this window means this window, active or not (headless, it never is).
    const QWidget* const focus = panel != nullptr ? panel->window()->focusWidget() : nullptr;
    const bool focused =
        panel != nullptr && focus != nullptr && (focus == panel || panel->isAncestorOf(focus));
    if (!isDockPermanent(*dock) && !dock->isClosed() && dock->isCurrentTab() && focused) {
        dock->toggleView(false);
        return;
    }
    showDock(dock);
    if (panel == nullptr)
        return;
    // Focus lands on the first thing in the panel that takes it.
    if (panel->focusPolicy() != Qt::NoFocus) {
        panel->setFocus(Qt::ShortcutFocusReason);
        return;
    }
    for (QWidget* const child : panel->findChildren<QWidget*>())
        if (child->isVisibleTo(panel) && child->focusPolicy() != Qt::NoFocus) {
            child->setFocus(Qt::ShortcutFocusReason);
            return;
        }
}

void MainWindow::arrangeDocks() {
    // Three columns. The Tree has the left one to itself, so nothing is ever
    // tabbed over it; the Editor canvas is the dominant middle, with the bottom
    // strip under it only; Properties holds the right column, and the three
    // browsers a widget is picked from tab behind it -- Prototypes open, the
    // reference addon and the game paks closed until asked for (Alt+9, the
    // locator's `p`, View ▸ Panels): four titles do not fit a column this
    // narrow, and an elided "Pro…" tab is a tab nobody finds.
    auto* editorArea = m_dockManager->addDockWidget(ads::CenterDockWidgetArea, m_editorDock);
    m_dockManager->addDockWidget(ads::LeftDockWidgetArea, m_treeDock); // the column is its alone
    auto* propsArea = m_dockManager->addDockWidget(ads::RightDockWidgetArea, m_propsDock);
    m_dockManager->addDockWidget(ads::CenterDockWidgetArea, m_paletteDock, propsArea);
    for (ads::CDockWidget* const dock : {m_referenceDock, m_pakDock}) {
        m_dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, propsArea);
        dock->toggleView(false);
    }
    propsArea->setCurrentDockWidget(m_propsDock);
    m_dockManager->addDockWidget(ads::BottomDockWidgetArea, m_outputDock, editorArea);
    // Texture preview and the script editor share the central area as tabs; the
    // Editor stays the active one on startup.
    m_dockManager->addDockWidget(ads::CenterDockWidgetArea, m_textureDock, editorArea);
    m_dockManager->addDockWidget(ads::CenterDockWidgetArea, m_scriptDock, editorArea);
    editorArea->setCurrentDockWidget(m_editorDock);
    // The bottom strip opens on the four panels a session lives in. The rest
    // belong there too, but closed: each is raised by the action that fills it
    // (a comparison, a search, F1…) and listed under View ▸ Panels, and eleven
    // tabs in a strip this short read as none.
    auto* outputArea = m_outputDock->dockAreaWidget();
    for (ads::CDockWidget* const dock : {m_issuesDock, m_emuDock, m_soundDock})
        m_dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, outputArea);
    for (ads::CDockWidget* const dock :
         {m_textDock, m_diffDock, m_localeDock, m_historyDock, m_usagesDock, m_searchDock,
          m_corpusDock, m_dependenciesDock, m_apiHelpDock}) {
        m_dockManager->addDockWidget(ads::CenterDockWidgetArea, dock, outputArea);
        dock->toggleView(false);
    }
    outputArea->setCurrentDockWidget(m_outputDock);
    m_dockManager->setSplitterSizes(editorArea, {kEditorHeight, kBottomStripHeight});
    m_dockManager->setSplitterSizes(m_treeDock->dockAreaWidget(),
                                    {kTreeColumnWidth, kEditorColumnWidth, kPropertiesColumnWidth});
}

// 0.50.2 saved all-zero sizes for perspectives built in the constructor.
// Restoring such a layout yields equal side columns, a 60-pixel centre,
// and two equal rows. Repair just these sizes in the original topology,
// retaining open tabs, their order, and any customised layout.
void MainWindow::repairCollapsedPerspective() {
    const auto* const tree = m_treeDock->dockAreaWidget();
    const auto* const editor = m_editorDock->dockAreaWidget();
    if (tree == nullptr || editor == nullptr)
        return;
    auto* const columns = qobject_cast<QSplitter*>(tree->parentWidget());
    auto* const rows = qobject_cast<QSplitter*>(editor->parentWidget());
    if (columns == nullptr || rows == nullptr || columns->orientation() != Qt::Horizontal ||
        columns->count() != 3 || columns->widget(0) != tree || columns->widget(1) != rows ||
        columns->widget(2) != m_propsDock->dockAreaWidget() ||
        rows->orientation() != Qt::Vertical || rows->count() != 2 || rows->widget(0) != editor ||
        rows->widget(1) != m_outputDock->dockAreaWidget())
        return;
    // When the broken layout was saved again at 1280px or more, Qt
    // scales its 60px centre on a larger monitor (under 5% of the width).
    constexpr int kLegacyCollapsedWidth = 60;
    const int collapsedLimit = std::max(kLegacyCollapsedWidth, columns->width() / 20);
    const QList<int> widths = columns->sizes();
    const QList<int> heights = rows->sizes();
    if (widths.at(1) > collapsedLimit || std::abs(widths.first() - widths.last()) > 1 ||
        std::abs(heights.first() - heights.last()) > 1)
        return;
    columns->setSizes({kTreeColumnWidth, kEditorColumnWidth, kPropertiesColumnWidth});
    rows->setSizes({kEditorHeight, kBottomStripHeight});
}

// The factory arrangement, on screen and in every perspective, with nothing of
// the old one left in the config file to come back on the next launch.
void MainWindow::applyFactoryLayout() {
    m_dockManager->restoreState(m_defaultDockState);
    restoreState(m_defaultWindowState);
    // The four per-job layouts are part of "the window layout": kept, they
    // would put the arrangement being replaced back on the next run start.
    m_dockManager->removePerspectives(m_dockManager->perspectiveNames());
    m_perspective = Perspective::Editing;
    if (!m_firstShow)
        seedWindowPerspectives();
    updatePerspectiveUi();
    QSettings settings;
    settings.remove(QStringLiteral("ui/geometry"));
    settings.remove(QStringLiteral("ui/windowState"));
    settings.remove(QStringLiteral("ui/dockState"));
    settings.remove(QStringLiteral("ui/Perspectives")); // the whole ADS array
    settings.remove(QStringLiteral("ui/perspective"));
    settings.setValue(QString(kLayoutVersionKey), kLayoutVersion);
}

// The layout on screen was stored by an older generation of the factory layout
// (dock_util.h numbers them). It is the user's, so it is not replaced behind
// their back: one question, once, and either answer is remembered.
void MainWindow::offerNewLayout() {
    QMessageBox box(QMessageBox::Question, tr("Window layout"),
                    tr("The standard window layout has changed."), QMessageBox::NoButton, this);
    box.setInformativeText(
        tr("The Tree now has a column of its own on the left and can no longer be closed or "
           "covered by another tab; Properties, Prototypes, Reference and Game Paks share the "
           "right column; the bottom strip opens on Output, Problems, Emulator and Sounds only "
           "(the other panels are under View ▸ Panels).\n\n"
           "Your own arrangement is still on screen. Apply the new one?\n"
           "You can do it later with View ▸ Reset window layout."));
    QPushButton* const apply = box.addButton(tr("Apply the new layout"), QMessageBox::AcceptRole);
    box.addButton(tr("Keep mine"), QMessageBox::RejectRole);
    box.setDefaultButton(apply);
    box.exec();
    if (box.clickedButton() == apply) {
        applyFactoryLayout();
        log(tr("The new standard window layout is applied."));
        return;
    }
    QSettings().setValue(QString(kLayoutVersionKey), kLayoutVersion);
    log(tr("The window layout is kept as it was (View ▸ Reset window layout applies the new "
           "standard one)."));
}

void MainWindow::resetWindowLayout() {
    // Back to the factory layout captured at startup; also forget the saved
    // state so the next launch starts clean too.
    applyFactoryLayout();
    log(tr("Window layout reset to the default."));
}

// The panels each job opens on. Order matters where two panels share an area:
// the last one raised there is the tab that ends up current.
void MainWindow::seedWindowPerspectives() {
    const std::array<PerspectiveSeed, 4> seeds{
        // Editing: the factory layout, canvas forward.
        PerspectiveSeed{.which = Perspective::Editing, .visible = {m_editorDock}},
        // A run: its messages under the canvas, the transport a tab away.
        PerspectiveSeed{.which = Perspective::Running, .visible = {m_emuDock, m_outputDock}},
        // A stop: the script it stopped in, the stack and the variables, and
        // Problems within reach for a stack saved as findings.
        PerspectiveSeed{.which = Perspective::Stopped,
                        .visible = {m_scriptDock, m_issuesDock, m_emuDock}},
        // Reading a profile: the table, and the scripts its rows open.
        PerspectiveSeed{.which = Perspective::Profile, .visible = {m_scriptDock, m_emuDock}}};
    static_cast<void>(seedPerspectives(*m_dockManager, m_defaultDockState, seeds,
                                       [this](ads::CDockWidget& dock) { showDock(&dock); }));
}

void MainWindow::setPerspective(Perspective which) {
    switchPerspective(*m_dockManager, m_perspective, which);
    m_perspective = which;
    // A stored layout is as old as the session that wrote it: a panel added
    // since comes back belonging to no dock area, exactly as after any other
    // restoreState (dock_util.h names what that costs).
    rehomeUnassignedDocks();
    ensureTreePresent(); // a perspective stored before the Tree became permanent
    repairCollapsedPerspective();
    // Which tab of the emulator dock the job is about. Only the two jobs that
    // are about one tab say so -- during a run the user's own choice stands.
    if (which == Perspective::Stopped)
        m_emuPanel->showDebuggerTab();
    else if (which == Perspective::Profile)
        m_emuPanel->showProfileTab();
    updatePerspectiveUi();
}

void MainWindow::updatePerspectiveUi() {
    for (const auto& [action, which] : m_perspectiveActions)
        action->setChecked(which == m_perspective);
    if (m_debugBar != nullptr)
        m_debugBar->setVisible(m_perspective == Perspective::Stopped);
}

void MainWindow::followRunPerspective() {
    if (!m_perspectiveFollow)
        return;
    RunPhase phase = RunPhase::Live;
    switch (m_emuSession->state()) {
    case EmulatorSession::State::Stopped:
        phase = RunPhase::Idle;
        break;
    case EmulatorSession::State::Broken:
        phase = RunPhase::AtBreakpoint;
        break;
    case EmulatorSession::State::Running:
    case EmulatorSession::State::Paused:
        phase = RunPhase::Live;
        break;
    }
    // "Is there a profile" is asked of the session, which holds the finished
    // run's numbers after the run itself is gone.
    const std::optional<emu::PerfReport> report = m_emuSession->profile();
    const HaveProfile have =
        report && !report->functions.empty() ? HaveProfile::Yes : HaveProfile::No;
    setPerspective(perspectiveForPhase(phase, have));
}

} // namespace aoui::app
