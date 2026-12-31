// MainWindow, часть «файловые операции»: открытие/создание/сохранение аддона
// (openAddon / openArchive / newAddon / saveAddon / saveAddonAs), генерация
// AddonDesc, экспорт в zip и экспорт канвы в PNG.

#include <cmath>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QTemporaryDir>

#include "app/AddonDocument.h"
#include "app/Dialogs.h"
#include "app/MainWindow.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/ScriptEditor.h"
#include "app/addon_context.h"
#include "app/addon_export.h"
#include "app/addon_path.h"
#include "app/addondesc_generator.h"
#include "app/file_batch.h"
#include "app/pending_project.h"
#include "app/staged_project.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/lua_text.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "io/save_result.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "render/layout.h"
#include "render/offscreen.h"

namespace aoui::app {

namespace fs = std::filesystem;

void MainWindow::openAddon() {
    const QString file = QFileDialog::getOpenFileName(
        this, tr("Open addon descriptor"), {},
        tr("Addons (*.xdb *.zip *.rar *.7z *.pak);;XDB files (*.xdb);;"
           "Addon archives (*.zip *.rar *.7z *.pak)"));
    if (file.isEmpty())
        return;
    openPath(io::toPath(file));
}

void MainWindow::openArchive(const QString& archivePath) {
    openProjectAsync(io::toPath(archivePath));
}

void MainWindow::newAddon() {
    NewAddonDialog dlg(this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString name = dlg.addonName();
    const fs::path target = io::toPath(dlg.location()) / io::toPath(name);
    if (m_doc->inExtractionDir(target)) {
        QMessageBox::warning(this, tr("New addon"),
                             tr("Choose a permanent folder outside the extracted archive."));
        return;
    }
    const auto form = dlg.addEmptyForm() ? NewForm::Empty : NewForm::None;
    if (canLeave([this, name, target, form] { createAddon(name, target, form); }))
        createAddon(name, target, form);
}

void MainWindow::createAddon(const QString& name, const fs::path& target, NewForm formKind) {
    const auto reload = std::make_shared<PendingProject>(target / "AddonDesc.(UIAddon).xdb");
    schedule(
        this,
        {.title = tr("New addon"),
         .work =
             [target, name, reload, formKind](base::Job& job) {
                 FileBatch batch(job);
                 const auto location = batch.folder(target.parent_path());
                 const std::string n = name.toStdString();

                 // Refuse to clobber an existing non-empty addon folder (C# New refuses too).
                 if (fs::exists(target) && !fs::is_empty(target)) {
                     job.error() = tr("An addon already exists at:\n%1").arg(io::toQString(target));
                     return;
                 }

                 model::UIAddon addon;
                 addon.file = "AddonDesc.(UIAddon).xdb";
                 addon.directory = location;
                 addon.Name = n;

                 model::WidgetForm form;
                 form.file = "MainForm.(WidgetForm).xdb";
                 form.directory = location / "Widgets";
                 form.Name = n;
                 form.Priority = 4000;
                 form.PickChildrenOnly = true;
                 form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
                 form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
                 if (formKind == NewForm::Empty)
                     addon.Form.target = &form; // unlinked form isn't written by saveTree

                 model::TextRef script;
                 script.directory = location / "Scripts";
                 script.file = "ScriptMain.lua";
                 addon.ScriptFileRefs.push_back(script);

                 io::Project project{location};
                 const io::SaveResult saved = project.saveTree(addon, io::SaveScope::Everything);
                 if (!saved.ok()) {
                     job.error() = QString::fromStdString(saved.firstError);
                     return;
                 }
                 // Write a starter Lua script (the C# New copies a template; we generate a
                 // minimal stub). The client reads .lua as ANSI/cp1251, so ASCII is safe.
                 const fs::path scriptDir = location / "Scripts";
                 fs::create_directories(scriptDir);
                 const QString body = QStringLiteral("-- %1 addon entry point\n"
                                                     "function OnInitialize()\n"
                                                     "end\n\n"
                                                     "function OnDeinitialize()\n"
                                                     "end\n")
                                          .arg(name);
                 const fs::path scriptFile = scriptDir / "ScriptMain.lua";
                 QString scriptError;
                 const bool scriptWritten =
                     io::writeBytes(io::toQString(scriptFile), body.toLatin1(), scriptError);
                 if (!scriptWritten) {
                     job.error() = tr("Could not write the starter script: %1").arg(scriptError);
                     return;
                 }
                 batch.includeTree(location, target);
                 batch.commit([&] { reload->verify(job); });
             },
         .ready =
             [this, reload] {
                 if (isWindowModified())
                     dropDraft();
                 installPrepared(*reload);
             },
         .access = Access::Document});
}

void MainWindow::generateAddonDesc() {
    QString initial;
    if (m_doc->root() != nullptr)
        initial = io::toQString(m_doc->root()->directory);

    GenerateAddonDescDialog dlg(initial, this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    AddonDescGenInput in;
    in.folder = io::toPath(dlg.folder());
    in.name = dlg.addonName().toStdString();
    in.author = dlg.author().toStdString();
    in.version = dlg.version().toStdString();
    in.apiVersion = dlg.apiVersion().toStdString();
    in.preserveOrder = dlg.preserveExistingOrder();
    if (m_doc->inExtractionDir(in.folder)) {
        QMessageBox::warning(this, tr("Generate AddonDesc"),
                             tr("Choose a permanent folder outside the extracted archive."));
        return;
    }
    if (canLeave([this, in] { generateAndOpen(in); }))
        generateAndOpen(in);
}

void MainWindow::generateAndOpen(const AddonDescGenInput& in) {
    // From-scratch over an existing order is destructive -- confirm via the UI.
    const auto confirm = [this](std::size_t n) {
        return QMessageBox::question(
                   this, tr("Generate AddonDesc"),
                   tr("Rebuild ScriptFileRefs from scratch? The existing load order "
                      "(%1 entries) will be replaced with a path-sorted list.")
                       .arg(n)) == QMessageBox::Yes;
    };

    const auto generated = std::make_shared<AddonDescGenerated>();
    const auto contents = std::make_shared<QByteArray>();
    const fs::path descPath = in.folder / "AddonDesc.(UIAddon).xdb";
    schedule(
        this,
        {.title = tr("Generate AddonDesc"),
         .work =
             [in, generated, contents](base::Job& job) {
                 const auto output = generateAddonDescFile(
                     in, {}, [contents](io::Project& project, model::UIAddon& addon) {
                         io::ProjectSnapshot snapshot(project, addon);
                         snapshot.stageWrites(
                             [contents](const fs::path&,
                                        const QByteArray& text) -> std::expected<void, QString> {
                                 *contents = text;
                                 return {};
                             });
                         return snapshot.project().saveTree(*snapshot.root());
                     });
                 if (!output)
                     job.error() = tr("Generate AddonDesc: could not write %1.")
                                       .arg(QString::fromStdString(output.error().detail));
                 else
                     *generated = *output;
             },
         .ready =
             [this, in, descPath, generated, contents, confirm] {
                 if (!in.preserveOrder && generated->existingOrderCount &&
                     !confirm(generated->existingOrderCount))
                     return;
                 const auto reload = std::make_shared<PendingProject>(descPath);
                 schedule(this,
                          {.title = tr("Generate AddonDesc"),
                           .work =
                               [contents, descPath, reload](base::Job& job) {
                                   if (contents->isEmpty()) {
                                       reload->verify(job);
                                       return;
                                   }
                                   FileBatch batch(job);
                                   if (auto written = batch.write(descPath, *contents); !written) {
                                       job.error() = written.error();
                                       return;
                                   }
                                   batch.commit([&] { reload->verify(job); });
                               },
                           .ready =
                               [this, generated, in, descPath, reload] {
                                   const AddonDescGenerated& res = *generated;
                                   log(tr("Generated %1 — Form: %2, %3 script(s), order: %4.")
                                           .arg(io::toQString(descPath.filename()),
                                                res.formHref.empty()
                                                    ? tr("(none found)")
                                                    : QString::fromStdString(res.formHref),
                                                QString::number(res.scriptCount),
                                                in.preserveOrder ? tr("kept") : tr("sorted")));
                                   if (res.textsGroups != 0 || res.texturesGroups != 0 ||
                                       res.widgetGroups != 0 || res.soundsGroups != 0)
                                       log(tr("  groups — texts: %1, textures: %2, widgets: %3, "
                                              "sounds: %4.")
                                               .arg(QString::number(res.textsGroups),
                                                    QString::number(res.texturesGroups),
                                                    QString::number(res.widgetGroups),
                                                    QString::number(res.soundsGroups)));
                                   if (isWindowModified())
                                       dropDraft();
                                   installPrepared(*reload);
                               },
                           .access = Access::Document});
             },
         .access = Access::Document});
}

void MainWindow::saveAddon() {
    if (!m_doc->isOpen()) {
        log(tr("Nothing to save."));
        return;
    }
    saveAsync({});
}

void MainWindow::saveAsync(std::function<void()> done, const QStringList& closing,
                           std::function<void()> aborted) {
    if (!m_doc->isOpen() || documentBusy()) {
        if (aborted)
            aborted();
        return;
    }
    m_render->cancelGesture();
    if (m_doc->isTemporary()) {
        saveCopyAs(std::move(done), std::move(aborted));
        return;
    }
    const bool graph = closing.isEmpty() || closing.contains(QStringLiteral("graph"));
    const bool script = closing.isEmpty() ? m_scriptEditor->hasUnsavedChanges()
                                          : closing.contains(QStringLiteral("script"));
    const auto buffer = script ? m_scriptEditor->prepareWrite() : std::nullopt;
    if (script && !buffer) {
        if (aborted)
            aborted();
        log(tr("Cannot encode the edited script. Check its encoding and save it first."),
            LogLevel::Error);
        return;
    }
    const auto snapshot =
        graph ? std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root()) : nullptr;
    const auto saved = std::make_shared<io::SaveResult>();
    suppressWatch();
    schedule(this, {.title = tr("Saving addon…"),
                    .work =
                        [snapshot, saved, graph, buffer](base::Job& job) {
                            FileBatch batch(job);
                            if (graph) {
                                *saved = stageProject(*snapshot, batch);
                                if (!saved->ok()) {
                                    job.error() = QString::fromStdString(saved->firstError);
                                    return;
                                }
                            }
                            if (buffer) {
                                if (auto result = batch.write(buffer->path, buffer->bytes);
                                    !result) {
                                    job.error() = result.error();
                                    return;
                                }
                            }
                            batch.commit();
                        },
                    .ready =
                        [this, snapshot, saved, graph, buffer, done = std::move(done), aborted,
                         revision = m_propModel->undoStack()->index()] {
                            suppressWatch();
                            if (graph)
                                snapshot->publish(*m_doc->project());
                            if ((graph && m_propModel->undoStack()->index() != revision) ||
                                (buffer && !m_scriptEditor->finishWrite(*buffer))) {
                                if (graph)
                                    m_propModel->undoStack()->resetClean();
                                if (aborted)
                                    aborted();
                                return;
                            }
                            if (graph) {
                                m_propModel->undoStack()->setClean();
                                if (!buffer || saved->written != 0)
                                    logSaved(*saved);
                                if (!m_scriptEditor->hasUnsavedChanges())
                                    dropDraft();
                                emit addonSaved(io::toQString(m_doc->project()->location()));
                            }
                            if (buffer)
                                log(tr("Script saved: %1").arg(io::toQString(buffer->path)));
                            if (done)
                                done();
                        },
                    .access = Access::Document,
                    .aborted =
                        [this, saved, aborted = std::move(aborted)] {
                            if (aborted)
                                aborted();
                            suppressWatch();
                            if (!saved->ok())
                                logSaved(*saved);
                        }});
}

void MainWindow::saveAddonAs() {
    saveCopyAs({}, {});
}

void MainWindow::saveCopyAs(std::function<void()> done, std::function<void()> aborted) {
    if (!m_doc->isOpen() || documentBusy()) {
        if (aborted)
            aborted();
        log(tr("Nothing to save."));
        return;
    }
    m_render->cancelGesture();
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Save addon as — choose the target folder"));
    if (dir.isEmpty()) {
        if (aborted)
            aborted();
        return;
    }
    const fs::path target = io::toPath(dir);
    const auto source = m_doc->project()->location();
    if (m_doc->inExtractionDir(target)) {
        QMessageBox::warning(this, tr("Save As"),
                             tr("Choose a permanent folder outside the extracted archive."));
        if (aborted)
            aborted();
        return;
    }
    if (target.lexically_normal() == source.lexically_normal()) {
        saveAsync(std::move(done), {}, std::move(aborted));
        return;
    }
    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    const auto reload =
        std::make_shared<PendingProject>(target / io::utf8ToPath(snapshot->root()->file));
    const bool dirty = m_scriptEditor->hasUnsavedChanges();
    const auto buffer = dirty ? m_scriptEditor->prepareWrite() : std::nullopt;
    if (dirty && (!buffer || !withinAddon(buffer->path, source))) {
        if (aborted)
            aborted();
        log(tr("Cannot encode the edited script. Check its encoding and save it first."),
            LogLevel::Error);
        return;
    }
    schedule(this,
             {.title = tr("Saving addon…"),
              .work =
                  [snapshot, target, source, reload, buffer](base::Job& job) {
                      const auto rel = fs::relative(target, source);
                      if (!rel.empty() && *rel.begin() != "..") {
                          job.error() =
                              tr("Save As refused: %1 is the addon's own folder or lies inside it.")
                                  .arg(io::toQString(target));
                          return;
                      }
                      FileBatch batch(job);
                      const auto copy = batch.folder(target) / source.filename();
                      if (!snapshot->saveAs(copy)) {
                          if (job.canceled())
                              return;
                          job.error() = tr("Save As failed: the addon could not be copied to %1.")
                                            .arg(io::toQString(target));
                          return;
                      }
                      batch.includeTree(copy, target);
                      if (buffer) {
                          const auto file = target / fs::relative(buffer->path, source);
                          if (auto result = batch.write(file, buffer->bytes); !result) {
                              job.error() = result.error();
                              return;
                          }
                      }
                      batch.commit([&] { reload->verify(job); });
                  },
              .ready =
                  [this, reload, dir, buffer, done = std::move(done), aborted,
                   revision = m_propModel->undoStack()->index()] {
                      if (revision != m_propModel->undoStack()->index() ||
                          (buffer ? !m_scriptEditor->matchesBuffer(*buffer)
                                  : m_scriptEditor->hasUnsavedChanges())) {
                          log(tr("The copy was saved, but newer edits remain open."),
                              LogLevel::Warning);
                          if (aborted)
                              aborted();
                          return;
                      }
                      log(tr("Saved as %1").arg(dir));
                      dropDraft();
                      installPrepared(*reload);
                      if (done)
                          done();
                  },
              .access = Access::Document,
              // An empty std::function wrapped in a move_only_function can
              // still be callable at the outer level. Check the original.
              .aborted =
                  [aborted = std::move(aborted)] {
                      if (aborted)
                          aborted();
                  }});
}

void MainWindow::exportAddon() {
    if (!m_doc->isOpen()) {
        log(tr("Nothing to export."));
        return;
    }
    const fs::path addonRoot = m_doc->project()->location();
    const QStringList profiles{tr("Release (check E.1 and remove --@debug)"),
                               tr("Debug (original scripts)")};
    const auto choice =
        QInputDialog::getItem(this, tr("Export addon"), tr("Build profile"), profiles, 0, false);
    if (choice.isEmpty())
        return;
    const auto profile = choice == profiles.first() ? pack::Profile::Release : pack::Profile::Debug;
    const QString pakFilter = tr("Allods packages (*.pak)");
    QFileDialog dialog(this, tr("Export addon as"),
                       m_doc->isTemporary() ? QDir::homePath()
                                            : io::toQString(addonRoot.parent_path()));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilters({tr("Zip archives (*.zip)"), pakFilter});
    dialog.setDefaultSuffix(QStringLiteral("zip"));
    dialog.selectFile(io::toQString(addonRoot.filename()));
    connect(&dialog, &QFileDialog::filterSelected, &dialog,
            [&dialog, pakFilter](const QString& filter) {
                dialog.setDefaultSuffix(filter == pakFilter ? QStringLiteral("pak")
                                                            : QStringLiteral("zip"));
            });
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return;
    const QString out = dialog.selectedFiles().first();
    if (m_doc->inExtractionDir(io::toPath(out))) {
        QMessageBox::warning(this, tr("Export addon"),
                             tr("Choose a permanent folder outside the extracted archive."));
        return;
    }
    std::optional<pack::ScriptBuffer> buffer;
    const auto path = io::toPath(m_scriptEditor->currentFilePath());
    if (const auto text = m_scriptEditor->unsavedTextOf(path)) {
        const auto disk = io::readLuaText(path);
        const auto bytes = io::encodeLuaText(*text, disk.encoding,
                                             disk.endings == io::LineEndings::Crlf
                                                 ? io::EndingConversion::ToCrlf
                                                 : io::EndingConversion::Verbatim,
                                             disk.bom);
        if (!disk.ok || !bytes) {
            QMessageBox::warning(
                this, tr("Export addon"),
                tr("Cannot encode the edited script. Check its encoding and save it first."));
            return;
        }
        buffer = pack::ScriptBuffer{.file = path, .bytes = *bytes};
    }
    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    const auto summary = std::make_shared<QString>();
    const auto skipped = std::make_shared<std::vector<QString>>();
    schedule(
        this,
        {.title = tr("Exporting addon…"),
         .work =
             [snapshot, summary, skipped, addonRoot, buffer, out, profile](base::Job& job) mutable {
                 FileBatch batch(job);
                 std::map<fs::path, QByteArray> changes;
                 snapshot->stageWrites([&](const fs::path& file, const QByteArray& contents) {
                     changes.emplace(file, contents);
                     return batch.write(file, contents);
                 });
                 const auto saved = snapshot->project().saveTree(*snapshot->root());
                 snapshot->stageWrites({});
                 if (!saved.ok()) {
                     job.error() = QString::fromStdString(saved.firstError);
                     return;
                 }
                 job.report(tr("Exporting addon…"));
                 auto plan = pack::planAddonExport(snapshot->root(), addonRoot, std::move(buffer));
                 for (const auto& file : changes | std::views::keys)
                     if (!fs::exists(file))
                         plan.files.push_back(file);
                 plan.changes = std::move(changes);
                 const auto result =
                     pack::exportAddonZip(plan, addonRoot, batch.stage(io::toPath(out)), profile);
                 if (!result) {
                     job.error() = result.error();
                     return;
                 }
                 *skipped = plan.skipped;
                 *summary = tr("Exported %1 file(s) to %2 (%3 skipped).")
                                .arg(*result)
                                .arg(out)
                                .arg(plan.skipped.size() + plan.files.size() - *result);
                 batch.commit();
             },
         .ready =
             [this, snapshot, summary, skipped, addonRoot,
              revision = m_propModel->undoStack()->index()] {
                 snapshot->publish(*m_doc->project());
                 if (revision != m_propModel->undoStack()->index())
                     m_propModel->undoStack()->resetClean();
                 else if (!m_doc->isTemporary())
                     m_propModel->undoStack()->setClean();
                 suppressWatch();
                 for (const auto& line : *skipped)
                     log(tr("  export skipped: %1").arg(line));
                 log(*summary);
                 emit addonSaved(io::toQString(addonRoot));
                 QMessageBox::information(this, tr("Export addon"), *summary);
             },
         .access = Access::Document});
}

void MainWindow::exportCanvasPng() {
    const auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    const model::Widget* renderRoot = dynamic_cast<model::Widget*>(m_doc->root());
    if (renderRoot == nullptr && addon != nullptr)
        renderRoot = dynamic_cast<model::Widget*>(addon->Form.target);
    if (renderRoot == nullptr) {
        hint(tr("Open an addon (with a form) to export the canvas."));
        return;
    }
    const QString out = QFileDialog::getSaveFileName(
        this, tr("Export canvas as PNG"),
        m_doc->isTemporary() ? QDir::home().filePath(QStringLiteral("canvas.png"))
                             : io::toQString(m_doc->root()->directory / "canvas.png"),
        tr("PNG images (*.png)"));
    if (out.isEmpty())
        return;
    if (m_doc->inExtractionDir(io::toPath(out))) {
        QMessageBox::warning(this, tr("Export canvas as PNG"),
                             tr("Choose a permanent folder outside the extracted archive."));
        return;
    }
    // The window's current virtual canvas, rendered 1:1 offscreen — textures,
    // nine-slice, blends and text included (the same draw path as the window).
    QSizeF vs = m_render->currentVirtualSize();
    if (vs.isEmpty())
        vs = QSizeF(1638.0, 1024.0);
    const render::Layout lay = render::layoutWidget(
        *renderRoot, static_cast<float>(vs.width()), static_cast<float>(vs.height()));
    render::OffscreenRenderer renderer;
    if (!renderer.valid()) {
        log(tr("No offscreen graphics backend is available on this system."), LogLevel::Error);
        return;
    }
    renderer.setTextContext(contextFromAddon(addon));
    const QImage img = renderer.render(lay,
                                       QSize(static_cast<int>(std::lround(vs.width())),
                                             static_cast<int>(std::lround(vs.height()))),
                                       m_render->wireframe());
    schedule(this, {.title = tr("Export canvas as PNG"),
                    .work =
                        [img, out](base::Job& job) {
                            FileBatch batch(job);
                            if (img.isNull() ||
                                !img.save(io::toQString(batch.stage(io::toPath(out))), "PNG")) {
                                job.error() = tr("Canvas export failed (render or write error).");
                                return;
                            }
                            batch.commit();
                        },
                    .ready =
                        [this, out, img] {
                            log(tr("Canvas exported to %1 (%2×%3).")
                                    .arg(out)
                                    .arg(img.width())
                                    .arg(img.height()));
                        },
                    .access = Access::Document});
}

} // namespace aoui::app
