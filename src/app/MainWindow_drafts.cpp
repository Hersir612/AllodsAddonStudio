// MainWindow, the autosave part: the draft of what has not been saved yet
// (app/autosave.h) -- taking it on a timer, offering it back after an abrupt
// exit, and throwing it away once the work is saved.

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <QFileInfo>
#include <QSettings>
#include <QTimer>
#include <QUndoStack>

#include "app/AddonDocument.h"
#include "app/InfoBar.h"
#include "app/MainWindow.h"
#include "app/PropertyModel.h"
#include "app/ScriptEditor.h"
#include "app/autosave.h"
#include "app/pending_project.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project_snapshot.h"

namespace aoui::app {

namespace fs = std::filesystem;

// --- autosave: the draft of what has not been saved yet ---------------------

void MainWindow::reloadAutosaveSetting() {
    if (m_autosaveTimer == nullptr)
        return;
    const QSettings settings;
    if (!settings.value(QStringLiteral("files/autosave"), true).toBool()) {
        m_autosaveTimer->stop();
        return;
    }
    constexpr int kDefaultMinutes = 5;
    constexpr int kMinMinutes = 1;
    constexpr int kMsPerMinute = 60 * 1000;
    const int minutes =
        std::max(kMinMinutes,
                 settings.value(QStringLiteral("files/autosaveMinutes"), kDefaultMinutes).toInt());
    m_autosaveTimer->start(minutes * kMsPerMinute);
}

void MainWindow::takeDraft() {
    if (!m_doc->isOpen() || m_restoringDraft || documentBusy())
        return;
    const bool graphDirty = !m_propModel->undoStack()->isClean();
    const bool scriptDirty = m_scriptEditor != nullptr && m_scriptEditor->hasUnsavedChanges();
    if (!graphDirty && !scriptDirty)
        return; // nothing to lose; the draft, if any, went away with the save
    QString scriptPath;
    QString scriptText;
    if (scriptDirty) {
        scriptPath = m_scriptEditor->currentFilePath();
        scriptText = m_scriptEditor->unsavedTextOf(io::toPath(scriptPath)).value_or(QString());
    }
    const DraftStore store{m_doc->project()->location()};
    const auto copy = graphDirty
                          ? std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root())
                          : nullptr;
    schedule(this, {.title = tr("Saving draft…"),
                    .work =
                        [copy, store, scriptPath, scriptText](base::Job& job) {
                            const auto saved =
                                store.write(copy ? &copy->project() : nullptr,
                                            copy ? copy->root() : nullptr, scriptPath, scriptText);
                            if (!saved.ok && !job.canceled())
                                job.error() = tr("Could not write the autosave draft to %1.")
                                                  .arg(io::toQString(store.dir()));
                        },
                    .ready = [] {},
                    .access = Access::Document});
}

void MainWindow::offerDraftRecovery() {
    if (!m_doc->isOpen() || m_restoringDraft)
        return;
    const fs::path location = m_doc->project()->location();
    const DraftStore store{location};
    const Draft draft = store.peek();
    if (!draft.exists)
        return;
    // A draft older than the addon's own files was superseded by a save --
    // possibly from another window, possibly by the restore that wrote it back.
    // Offering it would hand back work that has already been redone.
    if (const QDateTime written = addonNewestWrite(location);
        written.isValid() && draft.written.isValid() && draft.written <= written) {
        store.discard();
        return;
    }
    const QString id = QStringLiteral("autosave-draft");
    if (!m_infoBar->canShow(id))
        return;

    const QString when = draft.written.toString(QLocale().dateTimeFormat(QLocale::ShortFormat));
    QString what;
    if (draft.xdbFiles > 0 && !draft.scriptPath.isEmpty())
        what = tr("%n widget file(s) and the script %1", "", draft.xdbFiles)
                   .arg(QFileInfo(draft.scriptPath).fileName());
    else if (draft.xdbFiles > 0)
        what = tr("%n widget file(s)", "", draft.xdbFiles);
    else
        what = tr("the script %1").arg(QFileInfo(draft.scriptPath).fileName());

    std::vector<InfoBar::Button> buttons;
    buttons.push_back(
        {.text = tr("Restore"), .onClick = [this, store, draft, location] {
             if (!m_doc->isOpen() || m_doc->project()->location() != location || documentBusy())
                 return;
             // This is a non-modal prompt. New work can already exist when
             // the user returns to it, including a newer autosave.
             if (isWindowModified() || store.peek().written != draft.written) {
                 if (isWindowModified())
                     hint(tr("Undo the current edits before restoring the draft."),
                          LogLevel::Warning);
                 offerDraftRecovery();
                 return;
             }
             m_restoringDraft = true;
             const auto restored = std::make_shared<int>(0);
             const auto apply = [this, draft, store, restored](bool ok) {
                 m_restoringDraft = false;
                 if (!ok)
                     return;
                 if (!draft.scriptPath.isEmpty() && m_scriptEditor != nullptr) {
                     const std::optional<QString> text = store.scriptText();
                     if (text.has_value() &&
                         m_scriptEditor->restoreDraftText(io::toPath(draft.scriptPath), *text))
                         log(tr("Draft of %1 restored into the editor — unsaved.")
                                 .arg(QFileInfo(draft.scriptPath).fileName()));
                 }
                 if (*restored > 0)
                     offerRestoreUndo(store, *restored);
             };
             if (draft.xdbFiles == 0) {
                 apply(true);
                 return;
             }
             const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
             schedule(this, {.title = tr("Restore"),
                             .work =
                                 [store, restored, reload](base::Job& job) {
                                     const auto graph =
                                         store.restoreGraph([&] { reload->verify(job); });
                                     if (!graph.ok && !job.canceled() && job.error().isEmpty())
                                         job.error() = tr("Could not put the previous files back.");
                                     *restored = graph.files;
                                 },
                             .ready =
                                 [this, apply, reload] {
                                     suppressWatch();
                                     if (reload->root)
                                         installPrepared(*reload);
                                     apply(true);
                                 },
                             .access = Access::Document,
                             .aborted = [apply] { apply(false); }});
         }});
    buttons.push_back({.text = tr("Discard"), .onClick = [this, store, location] {
                           if (m_doc->isOpen() && m_doc->project()->location() == location &&
                               !documentBusy())
                               store.discard();
                       }});
    m_infoBar->show(
        id, tr("An autosave draft from %1 was left behind — %2. Restore it?").arg(when, what),
        buttons);
}

void MainWindow::offerRestoreUndo(const DraftStore& store, int files) {
    // Restoring the graph WRITES over the addon: the only destructive thing
    // autosave does, so the way back is offered in the same breath rather than
    // buried in a folder the user would have to be told about.
    const QString id = QStringLiteral("autosave-restore-undo");
    m_infoBar->dismiss(id);
    std::vector<InfoBar::Button> undo;
    undo.push_back(
        {.text = tr("Undo the restore"),
         .onClick = [this, store, files, location = m_doc->project()->location()] {
             if (!m_doc->isOpen() || m_doc->project()->location() != location)
                 return;
             if (documentBusy() || !m_propModel->undoStack()->isClean()) {
                 if (!m_propModel->undoStack()->isClean())
                     hint(tr("Undo the widget edits made after restoring the draft first."),
                          LogLevel::Warning);
                 offerRestoreUndo(store, files);
                 return;
             }
             const auto count = std::make_shared<int>(0);
             const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
             schedule(this,
                      {.title = tr("Undo the restore"),
                       .work =
                           [store, count, reload](base::Job& job) {
                               const auto back = store.undoRestore([&] { reload->verify(job); });
                               if (!back.ok && !job.canceled() && job.error().isEmpty())
                                   job.error() = tr("Could not put the previous files back.");
                               *count = back.files;
                           },
                       .ready =
                           [this, count, reload] {
                               m_restoringDraft = true;
                               suppressWatch();
                               if (reload->root)
                                   installPrepared(*reload);
                               m_restoringDraft = false;
                               log(tr("The restore was undone — %n file(s) put back.", "", *count));
                           },
                       .access = Access::Document,
                       .aborted =
                           [this, store, files, location] {
                               if (m_doc->isOpen() && m_doc->project()->location() == location)
                                   offerRestoreUndo(store, files);
                           }});
         }});
    m_infoBar->show(id,
                    tr("The draft was written over %n file(s) of the addon; the previous "
                       "state is kept until the next save.",
                       "", files),
                    undo);
}

void MainWindow::dropDraft() {
    if (!m_doc->isOpen())
        return;
    const DraftStore store{m_doc->project()->location()};
    store.discard();
    m_infoBar->dismiss(QStringLiteral("autosave-draft"));
    m_infoBar->dismiss(QStringLiteral("autosave-restore-undo"));
}

} // namespace aoui::app
