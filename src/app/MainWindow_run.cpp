// MainWindow, the part that puts a run on the canvas: starting, replaying and
// stopping the emulator, handing the canvas to the running addon and taking
// it back, and the two ways the Corpus dock starts one.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>

#include "app/AddonDocument.h"
#include "app/CorpusPanel.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/IssuesPanel.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/ScriptEditor.h"
#include "app/mainwindow_detail.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "emu/perf_report.h"
#include "emu/profiler.h"
#include "emu/reaction_bus.h"
#include "io/archive_extract.h"
#include "model/ui_addon.h"
#include "render/layout.h"

namespace aoui::app {

namespace fs = std::filesystem;

bool MainWindow::canRunScript(std::function<void()> resume) {
    if (!m_scriptEditor->hasUnsavedChanges())
        return true;
    const auto prompt = m_doc->isTemporary()
                            ? tr("The emulator reads scripts from disk. Save the archive as a "
                                 "permanent copy before running?")
                            : tr("The emulator reads scripts from disk. Save the edited script "
                                 "before running?");
    if (QMessageBox::question(this, tr("Emulator"), prompt, QMessageBox::Save | QMessageBox::Cancel,
                              QMessageBox::Save) == QMessageBox::Save)
        saveAsync(std::move(resume), {QStringLiteral("script")});
    return false;
}

// Emulator ▸ Run: load the open addon into a fresh runtime and give the canvas
// to the copy it runs against. The document itself is never touched -- the run
// mutates its own graph, and Stop drops it.
void MainWindow::startEmulator() {
    if (documentBusy())
        return;
    m_render->cancelGesture();
    auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (!addon) {
        finishRunStart();
        return;
    }
    if (!canRunScript([this] { startEmulator(); }))
        return;
    m_emuSession->prepare(
        *addon, m_emuPanel->peers(),
        {.useClient = QSettings().value(QStringLiteral("emu/stockUi")).toString() != u"map"},
        [this] { finishRunStart(); });
}

void MainWindow::finishRunStart() {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr) {
        hint(tr("Emulator: open an addon first."), LogLevel::Warning);
        return;
    }
    // A drag in flight has moved the document's widgets and files its undo
    // command only on release. The run copies the document below, so the
    // gesture goes back FIRST -- or the run, and the document after it, keep a
    // move nobody finished. (Switching the canvas to Play cancels too, but by
    // then setRoot has handed it the sandbox and the drag is already forgotten.)
    m_render->cancelGesture();
    m_issuesPanel->setSourceIssues(QStringLiteral("emulator"), {});
    m_issuesPanel->setSourceIssues(QStringLiteral("debugger"), {});
    // "Auto" is measured against the monitor the editor is on NOW: the window
    // may have been dragged to another one since it opened.
    m_emuSession->setMonitorSize(monitorPixels());
    log(tr("Emulator: running “%1”…").arg(QString::fromStdString(addon->Name)));
    // With addons chosen to run alongside it, one world holds all of them and
    // the canvas shows one member at a time (addon_set.h says what a set does
    // not share). Everything after this point is the same either way: the run
    // the docks follow is whichever member is being shown.
    const QStringList peers = m_emuPanel != nullptr ? m_emuPanel->peers() : QStringList();
    bool started = false;
    if (peers.isEmpty()) {
        started = m_emuSession->start(*addon);
    } else {
        std::vector<std::filesystem::path> descriptors;
        descriptors.reserve(static_cast<std::size_t>(peers.size()));
        for (const QString& peer : peers)
            descriptors.push_back(io::toPath(peer));
        started = m_emuSession->startTogether(*addon, descriptors);
    }
    if (!started)
        return;
    attachCanvasToRun();
}

// Replays a journal: the same run, started the same way, then handed everything
// the journal says was done. Split from startEmulator only at the top -- what
// the canvas, the tree and the inspector do afterwards is identical, and two
// copies of it would be two chances to hand the canvas over differently.
void MainWindow::replayEmulator(const QByteArray& journal) {
    if (documentBusy())
        return;
    auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (!addon) {
        finishReplay(journal);
        return;
    }
    if (!canRunScript([this, journal] { replayEmulator(journal); }))
        return;
    m_emuSession->prepare(*addon, {}, {.useClient = journal.contains("stock-ui "), .replay = true},
                          [this, journal] { finishReplay(journal); });
}

void MainWindow::finishReplay(const QByteArray& journal) {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr) {
        hint(tr("Emulator: open an addon first."), LogLevel::Warning);
        return;
    }
    m_render->cancelGesture(); // as startEmulator: before the run copies the document
    m_issuesPanel->setSourceIssues(QStringLiteral("emulator"), {});
    m_issuesPanel->setSourceIssues(QStringLiteral("debugger"), {});
    QString why;
    if (!m_emuSession->startReplay(*addon, journal, why)) {
        log(tr("Emulator: cannot replay — %1").arg(why), LogLevel::Warning);
        return;
    }
    attachCanvasToRun();
    log(tr("Emulator: journal replayed; the run is holding still at the end of it."));
}

void MainWindow::syncRunStyles() {
    const auto* run = m_emuSession->runtime();
    if (m_render->inputMode() != RenderView::InputMode::Play || run == nullptr ||
        run->styles().revision() == m_runStyleRevision)
        return;
    m_runStyleRevision = run->styles().revision();
    m_render->setTextStyles(run->styles().effective());
}

void MainWindow::syncRunCursor() {
    const emu::AddonRuntime* const run = m_emuSession->runtime();
    const QString alias = run == nullptr ? QString() : emu::cursorAlias(run->vm());
    if (alias == m_runCursorAlias)
        return;
    m_runCursorAlias = alias;
    m_render->setRunCursor(m_emuSession->runCursor());
}

QSize MainWindow::monitorPixels() const {
    const QScreen* const monitor = screen();
    if (monitor == nullptr)
        return {};
    // A game window is measured in the operating system's pixels, not in
    // Qt's device-independent ones: at 150% scaling a 2560x1440 monitor is
    // 1706x960 to Qt and still 2560x1440 to the client.
    const QSizeF physical = QSizeF(monitor->size()) * monitor->devicePixelRatio();
    return physical.toSize();
}

void MainWindow::attachCanvasToRun() {
    emu::AddonRuntime& run = *m_emuSession->runtime();
    m_render->setSelected(nullptr); // the document's selection is not in this graph
    // The canvas asks the run for what only it knows: the text scripts wrote
    // with SetVal, and which variant each button was switched to.
    m_runStyleRevision = run.styles().revision();
    m_render->setTextContext(m_emuSession->shownTextContext());
    // Variants, painted colours and textures, container contents -- whatever
    // the run knows that the XDB does not, in one value.
    m_render->setRunHooks(run.canvasHooks());
    // What the addon asked the client to show over the widget under the mouse.
    // The run computed it already (name, description and the widget's rect);
    // this is the first thing that draws it. `&run` is safe for exactly as long
    // as the other hooks above are, and resetCanvas drops all of them together.
    m_render->setTooltipSource([&run] {
        const emu::TooltipRequest& asked = run.tooltip();
        RenderView::RunTooltip tip;
        tip.active = asked.active;
        tip.title = asked.name;
        tip.text = asked.description;
        tip.placed = asked.rect.has_value();
        if (asked.rect)
            tip.over = *asked.rect;
        return tip;
    });
    // A run is where the game's own clipping belongs; the editor's canvas keeps
    // showing everything, including what the game would cut away.
    m_render->setClipPolicy(run.layout().clipPolicy());
    // Same reasoning for what the addon has not shown: a run draws what the
    // game would draw, and the dock's tick is what puts a hidden window back on
    // screen when the question is where it went.
    m_render->setVisibilityPolicy(
        m_emuSession->visibilityFidelity() == EmulatorSession::VisibilityFidelity::AsTheGameDoes
            ? render::LayoutOptions::VisibilityPolicy::Honour
            : render::LayoutOptions::VisibilityPolicy::Ignore);
    // The run's screen, not the canvas' own: the run picks clicks in its
    // layout, so the canvas must draw the same one.
    m_render->setRunScreen(runScreenOf(run));
    m_render->setRoot(run.screenRoot());
    m_render->setInputMode(RenderView::InputMode::Play);
    syncRunCursor();
    m_render->fitAll();

    // The tree and the inspector follow the run too, or they would describe a
    // graph nobody is looking at: the canvas shows the sandbox while the panels
    // still list the document, and the two disagree about every widget a script
    // created.
    //
    // The document stays alive. Switch the inspection target without resetting
    // its history, and refuse edits against the shorter-lived sandbox.
    m_propModel->setEditPolicy(PropertyModel::EditPolicy::ReadOnly);
    m_treePanel->setEditPolicy(ObjectTreePanel::EditPolicy::ReadOnly);
    m_treePanel->rebuild(run.screenRoot());
    onObjectSelected(nullptr);
    showDock(m_emuDock);
}

void MainWindow::stopEmulator() {
    if (!m_emuSession->active())
        return;
    m_emuSession->stop(); // stateChanged hands the canvas back to the document
    log(tr("Emulator: stopped."));
}

void MainWindow::runCorpusNamed(const QStringList& names) {
    if (m_corpusPanel == nullptr)
        return;
    showDock(m_corpusDock);
    m_corpusPanel->runNamed(names);
}

void MainWindow::debugCorpusAddon(const QString& addonDir) {
    const std::optional<fs::path> descriptor = io::findAddonDesc(io::toPath(addonDir));
    if (!descriptor.has_value()) {
        log(tr("%1 holds no addon descriptor.").arg(addonDir), LogLevel::Error);
        return;
    }
    openProjectAsync(*descriptor, [this, addonDir](bool ok) {
        if (!ok || !m_doc->isOpen() || m_emuSession == nullptr)
            return;
        // The breakpoint that answers the question a red row asks. Added rather
        // than set: whatever the person already had armed for this addon is theirs,
        // and a second stop-on-error is not a second stop.
        std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
        const auto plain = std::ranges::find_if(armed, [](const emu::Breakpoint& breakpoint) {
            return breakpoint.kind == emu::BreakKind::Error && breakpoint.condition.empty() &&
                   breakpoint.logMessage.empty() && breakpoint.ignoreBefore == 0;
        });
        if (plain == armed.end())
            armed.push_back(emu::Breakpoint::onError());
        else
            plain->armed = emu::Breakpoint::Armed::Yes;
        m_emuSession->setBreakpoints(std::move(armed));
        m_emuSession->setDebugging(EmulatorSession::Debugging::On);
        saveBreakpoints();
        showBreakpointsInEditor();
        m_emuPanel->showDebuggerTab();
        showDock(m_emuDock);
        log(tr("Opened %1 with a breakpoint on the error — press Run to stop where it raises.")
                .arg(QFileInfo(addonDir).fileName()));
    });
}

void MainWindow::showProfileCostsInEditor() {
    if (m_scriptEditor == nullptr)
        return;
    QHash<int, QString> notes;
    const QString open = m_scriptEditor->currentFilePath();
    const std::optional<emu::PerfReport> profile = m_emuSession->profile();
    if (profile.has_value() && !open.isEmpty()) {
        const auto whole = static_cast<double>(std::max<std::int64_t>(profile->ticksInSeams, 1));
        for (const emu::Profiler::NamedFunction& function : profile->functions) {
            if (function.line <= 0 ||
                QDir::cleanPath(QString::fromStdString(function.name))
                        .compare(QDir::cleanPath(open), Qt::CaseInsensitive) != 0)
                continue;
            const double share = 100.0 * static_cast<double>(function.cost.ticks) / whole;
            notes.insert(function.line - 1,
                         QStringLiteral("%1% (%2)")
                             .arg(share, 0, 'f', 1)
                             .arg(tr("%n call(s)", "", static_cast<int>(function.cost.calls))));
        }
    }
    m_scriptEditor->setRunAnnotations(ScriptEditor::RunNotes::ProfileCost, std::move(notes));
}

} // namespace aoui::app
