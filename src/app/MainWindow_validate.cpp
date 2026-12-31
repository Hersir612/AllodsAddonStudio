// MainWindow, the addon-wide checks: validating the open addon into the log
// and the Issues dock, and re-importing the textures whose source images
// changed.

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QMessageBox>
#include <QStandardPaths>

#include "app/AddonDocument.h"
#include "app/EmulatorSession.h"
#include "app/IssuesPanel.h"
#include "app/MainWindow.h"
#include "app/PropertyModel.h"
#include "app/ScriptEditor.h"
#include "app/file_batch.h"
#include "app/issue.h"
#include "app/pending_project.h"
#include "app/runtime_layout.h"
#include "app/tasks.h"
#include "app/validator.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "io/texture_import.h"
#include "io/texture_source.h"

namespace aoui::app {

namespace fs = std::filesystem;

std::optional<MainWindow::ValidationCounts> MainWindow::validateToLog() {
    if (!m_doc->isOpen()) {
        hint(tr("Open an addon first, then validate it."));
        return std::nullopt;
    }
    const auto path = io::toPath(m_scriptEditor->currentFilePath());
    const auto buffer = m_scriptEditor->unsavedTextOf(path);
    auto issues = validate::validateAddon(m_doc->root(), *m_doc->project(),
                                          buffer ? path : fs::path{}, buffer.value_or(QString{}));
    return showValidation(std::move(issues));
}

MainWindow::ValidationCounts MainWindow::showValidation(std::vector<validate::Issue> issues) {
    if (m_emuSession && m_emuSession->active()) {
        if (auto* run = m_emuSession->inputRuntime()) {
            auto live = validate::checkRuntimeLayout(*run);
            log(tr("Runtime layout: %1 button(s) checked.").arg(live.checked));
            issues.append_range(std::move(live.issues));
        }
    }
    ValidationCounts counts;
    log(tr("──── Validate Addon ────"));
    for (const validate::Issue& is : issues) {
        const bool isError = is.severity == validate::Issue::Severity::Error;
        if (isError)
            ++counts.errors;
        else
            ++counts.warnings;
        log(QStringLiteral("  %1 [%2] %3")
                .arg(isError ? tr("ERROR") : tr("warn "), is.category, is.message),
            isError ? LogLevel::Error : LogLevel::Warning);
    }
    if (issues.empty())
        log(tr("No problems found. ✓"));
    else
        log(tr("Finished: %1 error(s), %2 warning(s).").arg(counts.errors).arg(counts.warnings));
    // Mirror the run into the Problems dock and surface it when something's up.
    const bool anyIssues = !issues.empty();
    m_issuesPanel->setIssues(std::move(issues));
    if (anyIssues) {
        showDock(m_issuesDock);
    }
    m_scriptEditor->setIssueMarks(
        m_issuesPanel->issuesForFile(m_scriptEditor->currentFilePath()));
    return counts;
}

void MainWindow::validateAddon() {
    if (!m_doc->isOpen()) {
        hint(tr("Open an addon first, then validate it."));
        return;
    }
    const auto path = io::toPath(m_scriptEditor->currentFilePath());
    const auto buffer = m_scriptEditor->unsavedTextOf(path);
    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    const auto issues = std::make_shared<std::vector<validate::Issue>>();
    schedule(this,
             {.title = tr("Validate Addon"),
              .work =
                  [issues, snapshot, path, buffer](base::Job&) {
                      *issues = validate::validateAddon(snapshot->root(), snapshot->project(),
                                                        buffer ? path : fs::path{},
                                                        buffer.value_or(QString{}));
                  },
              .ready =
                  [this, issues, path, buffer] {
                      if (m_scriptEditor->unsavedTextOf(path) != buffer ||
                          (m_scriptEditor->hasUnsavedChanges() && !buffer)) {
                          hint(tr("The script changed during validation. Validate again."),
                               LogLevel::Warning);
                          return;
                      }
                      const auto counts = showValidation(std::move(*issues));
                      const bool clean = counts.errors == 0 && counts.warnings == 0;
                      QString summary =
                          clean ? tr("The addon validator reported no issues.")
                                : tr("%1 error(s), %2 warning(s).\nSee the Output log for details.")
                                      .arg(counts.errors)
                                      .arg(counts.warnings);
                      if (buffer)
                          summary += u'\n' + tr("Checked the unsaved script in the editor.");
                      if (QStandardPaths::findExecutable(QStringLiteral("luac5.1")).isEmpty() &&
                          QStandardPaths::findExecutable(QStringLiteral("luac")).isEmpty())
                          summary +=
                              u'\n' + tr("Lua syntax was not checked because luac was not found.");
                      summary +=
                          u'\n' +
                          tr("Language server diagnostics are listed separately in Problems.");
                      if (clean)
                          QMessageBox::information(this, tr("Validate Addon"), summary);
                      else
                          QMessageBox::warning(this, tr("Validate Addon"), summary);
                  },
              .key = QStringLiteral("validation")});
}

void MainWindow::reimportChangedTextures() {
    if (!m_doc->isOpen()) {
        hint(tr("Open an addon first."));
        return;
    }
    const fs::path location = m_doc->project()->location();
    const auto reload = m_propModel->undoStack()->isClean() && !m_scriptEditor->hasUnsavedChanges()
                            ? std::make_shared<PendingProject>(m_doc->root()->fullPath())
                            : nullptr;
    const auto imported = std::make_shared<QStringList>();
    const auto missing = std::make_shared<QStringList>();
    schedule(this, {.title = tr("Reimporting textures…"),
                    .work =
                        [location, imported, missing, reload](base::Job& job) {
                            FileBatch batch(job);
                            const auto links = io::scanTextureSources(location);
                            int step = 0;
                            for (const auto& link : links) {
                                if (job.canceled())
                                    return;
                                job.report(io::toQString(link.xdb.filename()), step++,
                                           static_cast<int>(links.size()));
                                if (!link.sourceExists)
                                    *missing << io::toQString(link.source);
                                else if (link.changed) {
                                    const auto folder = batch.folder(link.xdb.parent_path());
                                    const auto out = folder / link.xdb.filename();
                                    const auto result = io::importImageAsTexture(
                                        io::toQString(link.source), io::toQString(out), link.type,
                                        link.mips);
                                    if (!result.ok) {
                                        job.error() = result.error;
                                        return;
                                    }
                                    // Keep the sidecar's source path relative to its final folder.
                                    fs::remove(io::textureSidecarPath(out));
                                    batch.includeTree(folder, link.xdb.parent_path());
                                    *imported << io::toQString(link.xdb);
                                }
                            }
                            batch.commit([&] {
                                if (reload && !imported->isEmpty())
                                    reload->verify(job);
                            });
                        },
                    .ready =
                        [this, imported, missing, reload] {
                            suppressWatch();
                            for (const auto& file : *missing)
                                log(tr("Missing source image: %1").arg(file), LogLevel::Warning);
                            log(tr("Reimported %1 texture(s).").arg(imported->size()));
                            if (reload && reload->root && m_propModel->undoStack()->isClean() &&
                                !m_scriptEditor->hasUnsavedChanges())
                                installPrepared(*reload);
                        },
                    .access = Access::Document});
}

} // namespace aoui::app
