// MainWindow, the search part: Find Usages and Find in Files, replacing the
// checked matches on disk, and renaming a widget together with the script
// strings that name it.

#include <algorithm>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QFile>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QUndoStack>

#include "app/AddonDocument.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PropertyModel.h"
#include "app/ScriptEditor.h"
#include "app/SearchPanel.h"
#include "app/UsagesView.h"
#include "app/addon_path.h"
#include "app/file_batch.h"
#include "app/pending_project.h"
#include "app/references.h"
#include "app/staged_project.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/ascii_names.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "io/text_search.h"
#include "model/widget.h"

namespace aoui::app {

namespace fs = std::filesystem;
namespace names = aoui::io::names;

void MainWindow::findUsages() {
    const model::XdbObject* sel = m_treePanel->currentObject();
    if (!m_doc->isOpen() || sel == nullptr) {
        hint(tr("Select an object to find usages of."));
        return;
    }
    // Widgets are referenced by Name; file-backed resources by their base name.
    QString name;
    if (const auto* w = dynamic_cast<const model::Widget*>(sel))
        name = QString::fromStdString(w->Name);
    if (name.isEmpty() && !sel->file.empty())
        name = QString::fromStdString(sel->file.substr(0, sel->file.find('.')));
    if (name.isEmpty()) {
        log(tr("The selection has neither a name nor a file to search for."));
        return;
    }
    const auto usages = std::make_shared<std::vector<refs::Usage>>();
    schedule(this,
             {.title = tr("Searching…"),
              .work = [usages, name, dir = m_doc->project()->location()](
                          base::Job&) { *usages = refs::findUsages(dir, name); },
              .ready =
                  [this, name, usages] {
                      m_usagesView->showUsages(name, *usages);
                      showDock(m_usagesDock);
                      log(tr("Find usages: “%1” — %2 match(es).").arg(name).arg(usages->size()));
                  },
              .key = QStringLiteral("usages")});
}

void MainWindow::findInFiles() {
    if (!m_doc->isOpen()) {
        hint(tr("Open an addon to search its files."));
        return;
    }
    showDock(m_searchDock);
    // A selection in the script editor is almost always what the search is
    // about; anything else leaves the last query in place.
    m_searchPanel->focusQuery(m_scriptEditor != nullptr ? m_scriptEditor->selectedText()
                                                        : QString());
}

void MainWindow::runSearch(const io::search::Query& query, SearchPanel::Scope scope) {
    if (!m_doc->isOpen() || m_doc->project() == nullptr) {
        m_searchPanel->showError(tr("no addon is open"));
        return;
    }
    const fs::path root = m_doc->project()->location();

    const QString currentScript =
        m_scriptEditor != nullptr ? m_scriptEditor->currentFilePath() : QString();
    if (scope == SearchPanel::Scope::CurrentFile && currentScript.isEmpty()) {
        // "Nothing found" would be a lie: there is nothing to search in.
        m_searchPanel->showError(tr("no script is open in the editor"));
        return;
    }
    const auto results = std::make_shared<std::expected<std::vector<io::search::Match>, QString>>();
    const auto file = io::toPath(currentScript);
    const auto buffer = m_scriptEditor->unsavedTextOf(file);
    schedule(this, {.title = tr("Searching…"),
                    .work =
                        [root, query, scope, file, buffer, results](base::Job& job) {
                            io::search::Hooks hooks;
                            hooks.buffer = [file, buffer](const fs::path& path) {
                                return file == path ? buffer : std::nullopt;
                            };
                            hooks.progress = [&job](int done, int total) {
                                job.report({}, done, total);
                                return job.canceled() ? io::search::Progress::Cancel
                                                      : io::search::Progress::Continue;
                            };
                            *results = scope == SearchPanel::Scope::CurrentFile
                                           ? io::search::findInFile(file, root, query, hooks)
                                           : io::search::findInAddon(root, query, hooks);
                        },
                    .ready =
                        [this, query, results] {
                            const auto& hits = *results;
                            if (!hits) {
                                m_searchPanel->showError(hits.error());
                                log(tr("Find in files: %1").arg(hits.error()), LogLevel::Warning);
                                return;
                            }
                            m_searchPanel->showResults(*hits, query);
                            log(tr("Find in files: “%1” — %2 match(es).")
                                    .arg(query.pattern)
                                    .arg(hits->size()));
                        },
                    .key = QStringLiteral("search")});
}

void MainWindow::applySearchReplace(const std::vector<io::search::Match>& matches,
                                    const QString& replacement, const io::search::Query& query) {
    if (!m_doc->isOpen() || matches.empty())
        return;

    if (m_doc->isTemporary()) {
        hint(tr("Use Save As before replacing files in an archive."), LogLevel::Warning);
        return;
    }
    const auto isXdb = [](const io::search::Match& m) {
        return io::search::fileKindOf(m.file) == io::search::FileKind::Xdb;
    };
    const auto descriptors = static_cast<int>(std::ranges::count_if(matches, isXdb));

    // A descriptor rewritten on disk would leave the loaded graph describing a
    // file that no longer says that — so the document has to be saved first,
    // and the addon is reloaded afterwards.
    if (descriptors > 0 && !m_propModel->undoStack()->isClean()) {
        if (QMessageBox::question(
                this, tr("Replace in files"),
                tr("%1 of the checked matches are in .xdb descriptors, and the addon has "
                   "unsaved changes. Save the addon first?")
                    .arg(descriptors),
                QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save)
            return;
        saveAsync([this, matches, replacement, query] {
            applySearchReplace(matches, replacement, query);
        });
        return;
    }
    // Reloading a descriptor also replaces the script editor's current buffer.
    const bool editingAReplacedFile =
        m_scriptEditor != nullptr && m_scriptEditor->hasUnsavedChanges() &&
        (descriptors > 0 || std::ranges::any_of(matches, [this](const io::search::Match& m) {
             return io::toQString(m.file) == m_scriptEditor->currentFilePath();
         }));
    if (editingAReplacedFile) {
        if (QMessageBox::question(
                this, tr("Replace in files"),
                tr("The script editor has unsaved changes. Save them first?"),
                QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save)
            return;
        m_scriptEditor->saveAsync([this, matches, replacement, query] {
            applySearchReplace(matches, replacement, query);
        });
        return;
    }

    const QString detail =
        descriptors > 0
            ? tr("%1 occurrence(s), %2 of them in .xdb descriptors — the addon will be "
                 "reloaded afterwards.")
                  .arg(matches.size())
                  .arg(descriptors)
            : tr("%1 occurrence(s).").arg(matches.size());
    if (QMessageBox::question(this, tr("Replace in files"),
                              tr("Replace “%1” with “%2”?\n%3\nThis writes the files directly "
                                 "and cannot be undone.")
                                  .arg(query.pattern, replacement, detail)) != QMessageBox::Yes)
        return;

    const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
    const auto result = std::make_shared<io::search::ReplaceResult>();
    schedule(
        this,
        {.title = tr("Replace in files"),
         .work =
             [matches, replacement, query, result, reload, descriptors,
              dir = m_doc->project()->location()](base::Job& job) {
                 FileBatch batch(job);
                 std::map<fs::path, std::vector<io::search::Match>> grouped;
                 for (const auto& match : matches)
                     grouped[match.file].push_back(match);
                 int done = 0;
                 for (auto& [file, group] : grouped) {
                     if (job.canceled())
                         return;
                     if (!withinAddon(file, dir)) {
                         job.error() =
                             tr("File is outside the open addon: %1").arg(io::toQString(file));
                         return;
                     }
                     job.report(io::toQString(file.filename()), done++,
                                static_cast<int>(grouped.size()));
                     const auto temp = batch.folder(file.parent_path()) / file.filename();
                     fs::copy_file(file, temp);
                     // The replacement engine rechecks hits in the copy. Also
                     // reject edits to the real file while the batch is running.
                     QFile original(io::toQString(temp));
                     if (!original.open(QIODevice::ReadOnly)) {
                         job.error() = original.errorString();
                         return;
                     }
                     auto before = original.readAll();
                     if (original.error() != QFileDevice::NoError) {
                         job.error() = original.errorString();
                         return;
                     }
                     original.close();
                     for (auto& match : group)
                         match.file = temp;
                     auto part = io::search::applyReplacements(group, replacement, query);
                     if (!part || part->failed) {
                         job.error() = part ? io::toQString(file) : part.error();
                         return;
                     }
                     if (part->files > 0)
                         batch.include(temp, file, std::move(before));
                     result->files += part->files;
                     result->replacements += part->replacements;
                     result->stale += part->stale;
                 }
                 batch.commit([&] {
                     if (descriptors == 0)
                         reload->scripts = ScriptEditor::indexFiles(dir);
                     else if (result->replacements > 0)
                         reload->verify(job);
                 });
             },
         .ready =
             [this, result, descriptors, query, replacement, reload] {
                 suppressWatch();
                 log(tr("Replaced “%1” → “%2”: %3 occurrence(s) in %4 file(s).")
                         .arg(query.pattern, replacement)
                         .arg(result->replacements)
                         .arg(result->files));
                 if (result->stale > 0)
                     log(tr("%1 match(es) were skipped — those files changed since the search.")
                             .arg(result->stale),
                         LogLevel::Warning);

                 if (descriptors > 0 && result->replacements > 0) {
                     installPrepared(*reload);
                 } else if (descriptors == 0 && m_scriptEditor &&
                            !m_scriptEditor->hasUnsavedChanges()) {
                     m_scriptEditor->prepareIndex(std::move(reload->scripts));
                     m_scriptEditor->setAddon(m_doc->root(), m_doc->project()->location());
                 }
                 m_searchPanel->rerunLastQuery();
             },
         .access = Access::Document});
}

void MainWindow::renameWidget() {
    if (m_doc->isTemporary()) {
        hint(tr("Use Save As to keep changes outside the archive."), LogLevel::Warning);
        return;
    }
    const auto* w = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
    if (w == nullptr || !m_doc->isOpen()) {
        hint(tr("Select a widget to rename."));
        return;
    }
    if (!requireEditable(w))
        return;
    if (m_scriptEditor && m_scriptEditor->hasUnsavedChanges()) {
        if (QMessageBox::question(this, tr("Rename widget"),
                                  tr("The script editor has unsaved changes. Save them first?"),
                                  QMessageBox::Save | QMessageBox::Cancel,
                                  QMessageBox::Save) == QMessageBox::Save)
            m_scriptEditor->saveAsync([this, w] {
                if (m_treePanel->currentObject() == w)
                    renameWidget();
            });
        return;
    }
    const QString oldName = QString::fromStdString(w->Name);
    bool ok = false;
    const QString newName =
        QInputDialog::getText(this, tr("Rename widget"),
                              tr("New name (string references in the addon's scripts are "
                                 "updated too; file names stay unchanged):"),
                              QLineEdit::Normal, oldName, &ok)
            .trimmed();
    if (!ok || newName.isEmpty() || newName == oldName)
        return;
    if (names::hasNonEnglish(newName)) {
        // GetChild matches bytes: a non-ASCII name spelled in cp1251 by Lua
        // never equals its UTF-8 XDB spelling, so such names break in-game.
        QMessageBox::warning(this, tr("Rename widget"),
                             tr("“%1” contains non-English characters — the game's Lua "
                                "(ANSI) cannot match them against the XDB (UTF-8). Use an "
                                "ASCII name, e.g. “%2”.")
                                 .arg(newName, names::toAsciiName(newName)));
        return;
    }

    // Preview what the script refactor would touch, then confirm.
    const fs::path location = m_doc->project()->location();
    const auto planned = std::make_shared<refs::ScriptRename>();
    const auto changes = std::make_shared<refs::RenamePreview>();
    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    auto* copy = dynamic_cast<model::Widget*>(snapshot->copyOf(w));
    if (!copy)
        return;
    copy->Name = newName.toStdString();
    schedule(
        this,
        {.title = tr("Rename widget"),
         .work =
             [planned, changes, location, oldName, newName](base::Job& job) {
                 *planned = refs::renameInScripts(location, oldName, newName,
                                                  refs::RenameMode::DryRun, changes.get());
                 job.error() = changes->error;
             },
         .ready =
             [this, snapshot, changes, planned, oldName, newName] {
                 const auto& dry = *planned;
                 const QString detail =
                     dry.replacements > 0
                         ? tr("%1 string reference(s) in %2 script file(s) will be updated.")
                               .arg(dry.replacements)
                               .arg(dry.files)
                         : tr("No script references found.");
                 if (QMessageBox::question(
                         this, tr("Rename widget"),
                         tr("Rename “%1” to “%2”?\n%3").arg(oldName, newName, detail)) !=
                     QMessageBox::Yes)
                     return;

                 const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
                 schedule(this,
                          {.title = tr("Rename widget"),
                           .work =
                               [snapshot, changes, reload](base::Job& job) {
                                   FileBatch batch(job);
                                   const auto saved = stageProject(*snapshot, batch);
                                   if (!saved.ok()) {
                                       job.error() = QString::fromStdString(saved.firstError);
                                       return;
                                   }
                                   for (const auto& [file, change] : changes->changes) {
                                       if (job.canceled())
                                           return;
                                       if (!withinAddon(file, snapshot->project().location())) {
                                           job.error() = tr("File is outside the open addon: %1")
                                                             .arg(io::toQString(file));
                                           return;
                                       }
                                       if (auto written =
                                               batch.replace(file, change.before, change.after);
                                           !written) {
                                           job.error() = written.error();
                                           return;
                                       }
                                   }
                                   batch.commit([&] { reload->verify(job); });
                               },
                           .ready =
                               [this, planned, oldName, newName, reload] {
                                   suppressWatch();
                                   installPrepared(*reload);
                                   log(tr("Renamed “%1” → “%2”; %3 script reference(s) updated.")
                                           .arg(oldName, newName)
                                           .arg(planned->replacements));
                               },
                           .access = Access::Document});
             },
         .access = Access::Document});
}

} // namespace aoui::app
