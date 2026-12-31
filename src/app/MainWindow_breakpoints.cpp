// MainWindow, the breakpoints part: arming and editing them from the script
// editor's gutter, keeping them with the addon in QSettings, and showing in
// the editor what the debugger holds.

#include "app/MainWindow.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <QMenu>
#include <QSettings>

#include "app/AddonDocument.h"
#include "app/BreakpointDialog.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/ScriptEditor.h"
#include "app/addon_settings_key.h"
#include "app/breakpoint_look.h"
#include "app/breakpoint_store.h"
#include "emu/debugger.h"

namespace aoui::app {

void MainWindow::toggleBreakpoint() {
    if (m_scriptEditor == nullptr)
        return;
    toggleBreakpointAt(m_scriptEditor->currentFilePath(), m_scriptEditor->currentLine());
}

void MainWindow::toggleBreakpointAt(const QString& absPath, int line) {
    if (absPath.isEmpty() || line <= 0)
        return;
    std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
    const std::string chunk = absPath.toStdString();
    const auto same = [&chunk, line](const emu::Breakpoint& breakpoint) {
        return breakpoint.kind == emu::BreakKind::Line && breakpoint.chunk == chunk &&
               breakpoint.line == line;
    };
    if (const auto at = std::ranges::find_if(armed, same); at != armed.end()) {
        armed.erase(at);
        log(tr("Breakpoint removed: %1:%2").arg(absPath).arg(line));
    } else {
        armed.push_back(emu::Breakpoint::onLine(chunk, line));
        log(tr("Breakpoint set: %1:%2").arg(absPath).arg(line));
        // Said once, here, rather than left for the person to wonder about: a
        // breakpoint armed while a run is already going will not be armed in
        // THAT run, because the debugger goes up with the run.
        if (m_emuSession->active())
            log(tr("(it takes effect on the next Run — the debugger is armed with the run)"),
                LogLevel::Warning);
        else if (m_emuSession->debugging() == EmulatorSession::Debugging::Off)
            log(tr("(tick “Debug the run” in the Emulator dock, or it will not stop)"),
                LogLevel::Warning);
    }
    m_emuSession->setBreakpoints(std::move(armed));
    showBreakpointsInEditor();
    saveBreakpoints();
    if (m_emuPanel != nullptr)
        m_emuPanel->showDebuggerTab();
}

void MainWindow::moveBreakpointsIn(const QString& absPath, const QList<int>& was,
                                   const QList<int>& now) {
    if (absPath.isEmpty() || was.size() != now.size() || was.isEmpty())
        return;
    std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
    const std::string chunk = absPath.toStdString();
    bool changed = false;
    // Visit each breakpoint once. When lines 2 and 3 move to 3 and 4,
    // looking up 3 in the updated list would move the first one twice.
    for (auto dot = armed.begin(); dot != armed.end();) {
        const auto at =
            dot->kind == emu::BreakKind::Line && dot->chunk == chunk ? was.indexOf(dot->line) : -1;
        if (at < 0) {
            ++dot;
            continue;
        }
        if (now.at(at) <= 0) {
            log(tr("Breakpoint dropped with its line: %1:%2").arg(absPath).arg(was.at(at)));
            dot = armed.erase(dot);
        } else {
            dot->line = now.at(at);
            ++dot;
        }
        changed = true;
    }
    if (!changed)
        return;
    m_emuSession->setBreakpoints(std::move(armed));
    // Not showBreakpointsInEditor(): the editor is where the move came from and
    // already draws the dots where they are now. Re-arming it here would push
    // the same lines back through the marks that just reported them.
    saveBreakpoints();
    if (m_emuPanel != nullptr)
        m_emuPanel->refreshBreakpoints();
}

void MainWindow::showGutterBreakpointMenu(const QString& absPath, int line,
                                          const QPoint& globalPos) {
    if (absPath.isEmpty() || line <= 0)
        return;
    std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
    const std::string chunk = absPath.toStdString();
    const auto at = std::ranges::find_if(armed, [&chunk, line](const emu::Breakpoint& b) {
        return b.kind == emu::BreakKind::Line && b.chunk == chunk && b.line == line;
    });
    QMenu menu(this);
    if (at == armed.end()) {
        // Nothing here yet: the right-click is as good a place to arm one as
        // the left-click, and it can arm one with a condition straight away.
        const QAction* const add = menu.addAction(tr("Add breakpoint"));
        const QAction* const addWith = menu.addAction(tr("Add breakpoint…"));
        const QAction* const chosen = menu.exec(globalPos);
        if (chosen == add) {
            toggleBreakpointAt(absPath, line);
        } else if (chosen == addWith) {
            BreakpointDialog dialog(emu::Breakpoint::onLine(chunk, line), this);
            if (dialog.exec() == QDialog::Accepted) {
                armed.push_back(dialog.breakpoint());
                m_emuSession->setBreakpoints(std::move(armed));
                showBreakpointsInEditor();
                saveBreakpoints();
                if (m_emuPanel != nullptr)
                    m_emuPanel->refreshBreakpoints();
            }
        }
        return;
    }
    const bool on = at->armed == emu::Breakpoint::Armed::Yes;
    const QAction* const edit = menu.addAction(tr("Edit breakpoint…"));
    const QAction* const toggle = menu.addAction(on ? tr("Disable") : tr("Enable"));
    const QAction* const remove = menu.addAction(tr("Remove"));
    const QAction* const chosen = menu.exec(globalPos);
    if (chosen == nullptr)
        return;
    if (chosen == remove) {
        toggleBreakpointAt(absPath, line); // the same door the gutter click uses
        return;
    }
    if (chosen == toggle) {
        m_emuSession->setArmedAt(
            static_cast<std::size_t>(std::distance(armed.begin(), at)),
            on ? emu::Breakpoint::Armed::No : emu::Breakpoint::Armed::Yes);
    } else if (chosen == edit) {
        BreakpointDialog dialog(*at, this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        *at = dialog.breakpoint();
        m_emuSession->setBreakpoints(std::move(armed));
        if (m_emuSession->active())
            log(tr("(the change takes effect on the next Run — the debugger is armed with "
                   "the run)"),
                LogLevel::Warning);
    }
    showBreakpointsInEditor();
    saveBreakpoints();
    if (m_emuPanel != nullptr)
        m_emuPanel->refreshBreakpoints();
}

void MainWindow::loadBreakpoints() {
    const QString key = addonSettingsKey(m_doc->project(), QLatin1StringView("breakpoints"));
    if (key.isEmpty()) {
        m_emuSession->setBreakpoints({});
        showBreakpointsInEditor();
        return;
    }
    const QSettings settings;
    m_emuSession->setBreakpoints(breakpointsFromSettings(
        settings.value(key).toStringList(), m_doc->project()->location()));
    showBreakpointsInEditor();
}

void MainWindow::saveBreakpoints() {
    // A screenshot run seeds a breakpoint through AOUI_EMUDEBUG; that one is
    // the camera's, not a person's, and must not land in their settings (the
    // same deal saveGuides has with AOUI_GUIDES -- without it a red dot would
    // turn up on the script editor's documentation shot).
    if (qEnvironmentVariableIsSet("AOUI_EMUDEBUG"))
        return;
    const QString key = addonSettingsKey(m_doc->project(), QLatin1StringView("breakpoints"));
    if (key.isEmpty())
        return;
    QSettings settings;
    const std::vector<emu::Breakpoint> armed = m_emuSession->breakpoints();
    settings.setValue(key, breakpointsToSettings(armed, m_doc->project()->location()));
}

void MainWindow::showBreakpointsInEditor() {
    if (m_scriptEditor == nullptr)
        return;
    const QString open = m_scriptEditor->currentFilePath();
    std::vector<BreakpointMark> marks;
    if (!open.isEmpty()) {
        const std::string chunk = open.toStdString();
        // The run's own copy carries the refusals; the armed set carries the
        // rest. Matched by what a breakpoint names, as the dock matches them.
        const std::vector<emu::Breakpoint> live = m_emuSession->liveBreakpoints();
        for (const emu::Breakpoint& breakpoint : m_emuSession->breakpoints()) {
            if (breakpoint.kind != emu::BreakKind::Line || breakpoint.chunk != chunk)
                continue;
            const auto inRun = std::ranges::find_if(live, [&breakpoint](const emu::Breakpoint& o) {
                return o.kind == emu::BreakKind::Line && o.chunk == breakpoint.chunk &&
                       o.line == breakpoint.line;
            });
            BreakpointLook look = BreakpointLook::Plain;
            if (breakpoint.armed == emu::Breakpoint::Armed::No)
                look = BreakpointLook::Disabled;
            else if (inRun != live.end() && !inRun->refusal.empty())
                look = BreakpointLook::Refused;
            else if (!breakpoint.condition.empty() || !breakpoint.logMessage.empty())
                look = BreakpointLook::Conditional;
            marks.push_back(BreakpointMark{.line = breakpoint.line, .look = look});
        }
    }
    m_scriptEditor->setBreakpointMarks(marks);
}

} // namespace aoui::app
