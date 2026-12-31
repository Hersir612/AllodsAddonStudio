// MainWindow, часть «вставка и импорт»: добавление виджетов (addWidget /
// createWidgetFile / insertPrototypeWidget / extractToPrototype), импорт
// текстур и звуков, извлечение стоковой текстуры из клиентского пака.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <DockManager.h>

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>

#include "app/AddonDocument.h"
#include "app/Dialogs.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PakBrowserPanel.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/TexturePreview.h"
#include "app/file_batch.h"
#include "app/form_fix.h"
#include "app/graph_commands.h"
#include "app/pak_session.h"
#include "app/path_util.h"
#include "app/pending_project.h"
#include "app/staged_project.h"
#include "app/tasks.h"
#include "app/widget_catalog.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/ascii_names.h"
#include "io/pak.h"
#include "io/pak_index.h"
#include "io/project.h"
#include "io/prototypes.h"
#include "io/save_result.h"
#include "io/texture_dims.h"
#include "io/texture_import.h"
#include "io/texture_source.h"
#include "model/ref.h"
#include "model/registry.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/widget_align.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"

namespace aoui::app {

namespace fs = std::filesystem;
namespace names = aoui::io::names;

void MainWindow::addWidget() {
    // The new widget becomes a child of the selected widget, else of the form.
    model::Widget* parent = targetParentWidget();
    if (parent == nullptr) {
        hint(tr("Select a widget (or load an addon) to add a child to."));
        return;
    }

    static const QStringList kTypes = [] {
        QStringList list;
        for (const std::string_view t : kQuickAddWidgetTypes)
            list << QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
        return list;
    }();
    bool ok = false;
    const QString type =
        QInputDialog::getItem(this, tr("Add Widget"), tr("Type:"), kTypes, 0,
                              false, &ok);
    if (!ok || type.isEmpty())
        return;

    if (m_doc->project() == nullptr) {
        // In-memory demo scene (AOUI_TEXDEMO/AOUI_AIDDEMO): no addon on disk to
        // write to, so the widget stays graph-only (cloneTree/save guard on the
        // empty file name).
        auto obj = model::createByTag(type.toStdString());
        auto* w = dynamic_cast<model::Widget*>(obj.get());
        if (w == nullptr) {
            log(tr("%1 is not a widget type.").arg(type));
            return;
        }
        constexpr qsizetype kWidgetPrefixLen = 6; // strlen("Widget"), stripped from the type name
        w->Name = (type.mid(kWidgetPrefixLen) + QStringLiteral("1")).toStdString(); // e.g. "Panel1"
        w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w->Placement.X.Pos = 20.0f;
        w->Placement.X.Size = 140.0f;
        w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w->Placement.Y.Pos = 20.0f;
        w->Placement.Y.Size = 48.0f;
        auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
        layer->Color = "0x80a0a0a0";
        if (auto* button = dynamic_cast<model::WidgetButton*>(w)) {
            model::WidgetButtonVariant variant;
            variant.StateNormal.LayerMain.target = layer.get();
            button->Variants.push_back(variant);
        } else {
            w->BackLayer.target = layer.get();
        }
        model::Widget* raw = w;
        m_doc->own(std::move(layer));
        m_doc->own(std::move(obj));
        parent->Children.push_back(model::Ref<model::Widget>{.target = raw, .href = {}});
        refreshViews();
        m_render->update();
        m_treePanel->select(raw);
        log(tr("Added %1.").arg(type));
        return;
    }

    // An addon is open: the widget gets real file names up front (every widget
    // and layer is its own XDB file), is attached through the undo stack, and
    // the files are written by the next Ctrl+S — undo before that leaves no
    // trace on disk.
    const auto added = m_doc->quickAddWidget(type.toStdString());
    if (!added) {
        log(added.error(), LogLevel::Error);
        return;
    }
    const QString name = QString::fromStdString((*added)->Name);
    m_propModel->undoStack()->push(
        new AttachWidgetCommand(*added, parent, graphCommandRefresh()));
    log(tr("Added %1 (%2).").arg(name, type));
}

void MainWindow::importTexture() {
    const QString start =
        m_doc->root() != nullptr ? io::toQString(m_doc->root()->directory) : QString();
    const QString img = QFileDialog::getOpenFileName(
        this, tr("Choose an image"), start,
        tr("Images (*.png *.jpg *.jpeg *.psd);;All files (*)"));
    if (img.isEmpty())
        return;
    const QFileInfo fi(img);
    QString base = fi.completeBaseName();
    // Allods loads textures by their exact file name; a non-English (Cyrillic)
    // name fails to load or crashes the client. Offer a game-safe ASCII rename.
    if (names::hasNonEnglish(base)) {
        const QString ascii = names::toAsciiName(base);
        const auto ans = QMessageBox::warning(
            this, tr("Import texture"),
            tr("The texture name “%1” contains non-English characters, which "
               "Allods cannot load (the client may crash). Rename it to “%2”?")
                .arg(base, ascii),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (ans == QMessageBox::Yes)
            base = ascii;
    }
    const QString suggested =
        fi.absolutePath() + QLatin1Char('/') + base + QStringLiteral(".(UITexture).xdb");
    const QString out = QFileDialog::getSaveFileName(this, tr("Save texture descriptor as"),
                                                     suggested, tr("UITexture (*.xdb)"));
    if (out.isEmpty())
        return;
    // The chain kind: which layer descriptor to generate on top of
    // UITexture + UISingleTexture, so the result is directly usable on a widget.
    const QStringList kinds = {
        tr("Simple layer — UITexture + UISingleTexture + WidgetLayerSimpleTexture"),
        tr("Tiled (nine-slice) layer — UITexture + UISingleTexture + WidgetLayerTiledTexture"),
        tr("Texture only — UITexture descriptor + .bin, no layer")};
    bool ok = false;
    const QString kindAns = QInputDialog::getItem(this, tr("Import texture"),
                                                  tr("What should be generated?"), kinds, 0,
                                                  false, &ok);
    if (!ok)
        return;
    const io::TextureLayerKind kind = kindAns == kinds.at(1) ? io::TextureLayerKind::Tiled
                                    : kindAns == kinds.at(2) ? io::TextureLayerKind::None
                                                             : io::TextureLayerKind::Simple;
    const auto mipAns =
        QMessageBox::question(this, tr("Import texture"), tr("Generate a mipmap chain?"),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    const auto result = std::make_shared<io::TextureChainResult>();
    schedule(this,
             {.title = tr("Import texture"),
              .work =
                  [img, out, kind, mipAns, result](base::Job& job) {
                      FileBatch batch(job);
                      const auto dest = io::toPath(out);
                      const auto dir = batch.folder(dest.parent_path());
                      const auto staged = io::toQString(dir / dest.filename());
                      *result = io::importImageAsTextureChain(
                          img, staged, kind, {},
                          mipAns == QMessageBox::Yes ? io::Mipmaps::Generate : io::Mipmaps::None);
                      if (!result->texture.ok) {
                          job.error() = tr("Texture import failed: %1").arg(result->texture.error);
                          return;
                      }
                      // The source path is relative to the final XDB, not the staging folder.
                      QFile sidecar(io::toQString(io::textureSidecarPath(io::toPath(staged))));
                      if (sidecar.open(QIODevice::ReadOnly)) {
                          auto json = QJsonDocument::fromJson(sidecar.readAll()).object();
                          sidecar.close();
                          json.insert(QStringLiteral("source"),
                                      QDir(QFileInfo(out).absolutePath()).relativeFilePath(img));
                          if (auto written = batch.write(io::textureSidecarPath(dest),
                                                         QJsonDocument(json).toJson());
                              !written) {
                              job.error() = written.error();
                              return;
                          }
                          fs::remove(io::toPath(sidecar.fileName()));
                      }
                      batch.includeTree(dir, dest.parent_path());
                      batch.commit();
                  },
              .ready =
                  [this, result, fi, out] {
                      suppressWatch();
                      const auto& r = *result;
                      QStringList written{QFileInfo(r.texture.xdbPath).fileName(),
                                          QFileInfo(r.texture.binPath).fileName()};
                      if (!r.singleXdbPath.isEmpty())
                          written << QFileInfo(r.singleXdbPath).fileName();
                      if (!r.layerXdbPath.isEmpty())
                          written << QFileInfo(r.layerXdbPath).fileName();
                      log(tr("Imported %1 (%2, %3×%4, content %5×%6, %7 mip(s)) → %8")
                              .arg(fi.fileName(), r.texture.type)
                              .arg(r.texture.storW)
                              .arg(r.texture.storH)
                              .arg(r.texture.realW)
                              .arg(r.texture.realH)
                              .arg(r.texture.mips)
                              .arg(written.join(QStringLiteral(", "))));
                      // Show the result right away: the imported texture appears in the Texture
                      // dock even though nothing references it yet.
                      if (m_texturePreview->showFile(out))
                          if (auto* d =
                                  m_dockManager->findDockWidget(QStringLiteral("dock_texture"))) {
                              showDock(d);
                          }
                  },
              .access = Access::Document});
}

// A stock texture out of a client pak, written into the addon as an asset it
// can actually use: the block data verbatim, plus the two descriptors the
// resource compiler stripped, reconstructed around the geometry the browser
// settled on. The generators are the importer's own, so what lands here is
// byte-for-byte what Import Texture would have written.
void MainWindow::showPakEntry(const QString& needle) {
    if (auto* d = m_dockManager->findDockWidget(QStringLiteral("dock_paks"))) {
        showDock(d);
    }
    m_pakBrowser->revealFirstMatch(needle);
}

void MainWindow::runSearchQuery(const QString& text) {
    showDock(m_searchDock);
    m_searchPanel->runQuery(text);
}

void MainWindow::extractPakTexture(const QString& virtualPath, const io::TextureDims& dims,
                                   const QString& destDir, io::TextureLayerKind layer,
                                   std::function<void(const ExtractedTexture&)> ready) {
    const auto result = std::make_shared<ExtractedTexture>();
    const auto packs = packsDirFor(m_doc->root()->directory);
    schedule(
        this,
        {.title = tr("Extracting texture…"),
         .work =
             [result, packs, virtualPath, dims, destDir, layer](base::Job& job) {
                 FileBatch batch(job);
                 const auto extract = [&]() -> std::expected<ExtractedTexture, QString> {
                     const std::shared_ptr<const io::PakIndex> index =
                         packs.has_value() ? sharedPakIndex(*packs) : nullptr;
                     const QByteArray pathUtf8 = virtualPath.toUtf8();
                     const io::PakIndex::Entry* entry =
                         index
                             ? index->find(std::string_view{
                                   pathUtf8.constData(), static_cast<std::size_t>(pathUtf8.size())})
                             : nullptr;
                     if (entry == nullptr)
                         return std::unexpected(
                             tr("%1 is not in the pak index any more.").arg(virtualPath));
                     const auto pak = io::PakArchive::open(index->pakOf(*entry).path);
                     if (!pak)
                         return std::unexpected(pak.error());
                     const auto* found = pak->find(index->nameOf(*entry));
                     const auto bytes = found != nullptr
                                            ? pak->read(*found)
                                            : std::expected<QByteArray, QString>{
                                                  std::unexpect, tr("entry vanished from its pak")};
                     if (!bytes)
                         return std::unexpected(bytes.error());

                     // "Interface/Icons/Foo.(UITexture).bin" -> "Foo", and a name already taken
                     // in the destination grows a number rather than overwriting what is there.
                     QString base = virtualPath.section(u'/', -1);
                     base = base.left(base.indexOf(QLatin1String(".(")));
                     QString stem = base;
                     for (int nth = 2; QFileInfo::exists(destDir + QLatin1Char('/') + stem +
                                                         QStringLiteral(".(UITexture).xdb"));
                          ++nth)
                         stem = base + QString::number(nth);

                     const QString dir = io::toQString(batch.folder(io::toPath(destDir)));
                     const QString binName = stem + QStringLiteral(".(UITexture).bin");
                     const QString texName = stem + QStringLiteral(".(UITexture).xdb");
                     const QString singleName = stem + QStringLiteral(".(UISingleTexture).xdb");
                     QString err;

                     if (!io::writeBytes(dir + QLatin1Char('/') + binName, *bytes, err))
                         return std::unexpected(err);
                     // realWidth/realHeight are the padded size on purpose: a pak carries no
                     // descriptor, so how much of the power-of-two block the art actually
                     // occupied is not recorded anywhere and must not be invented.
                     const QString xml =
                         io::uiTextureXml(io::UITextureDesc{.type = dims.type,
                                                            .storW = dims.width,
                                                            .storH = dims.height,
                                                            .realW = dims.width,
                                                            .realH = dims.height,
                                                            .mips = 1,
                                                            .binarySize = bytes->size(),
                                                            .binaryName = binName,
                                                            .sourceName = QString()});
                     if (!io::writeText(dir + QLatin1Char('/') + texName, xml, err) ||
                         !io::writeText(dir + QLatin1Char('/') + singleName,
                                        io::uiSingleTextureXml(texName, QString()), err))
                         return std::unexpected(err);

                     ExtractedTexture out;
                     out.texturePath = dir + QLatin1Char('/') + texName;
                     out.singleName = singleName;
                     if (layer != io::TextureLayerKind::None) {
                         out.layerPath =
                             dir + QLatin1Char('/') + stem + io::textureLayerSuffix(layer);
                         if (!io::writeText(
                                 out.layerPath,
                                 io::textureLayerXml(layer, singleName, dims.width, dims.height),
                                 err))
                             return std::unexpected(err);
                     }
                     batch.includeTree(io::toPath(dir), io::toPath(destDir));
                     out.texturePath = destDir + QLatin1Char('/') + texName;
                     if (!out.layerPath.isEmpty())
                         out.layerPath =
                             destDir + QLatin1Char('/') + QFileInfo(out.layerPath).fileName();
                     return out;
                 };
                 auto extracted = extract();
                 if (!extracted) {
                     job.error() = extracted.error();
                     return;
                 }
                 *result = std::move(*extracted);
                 batch.commit();
             },
         .ready =
             [this, result, virtualPath, dims, ready = std::move(ready)] {
                 const auto texName = QFileInfo(result->texturePath).fileName();
                 const auto binName = texName.chopped(3) + QStringLiteral("bin");
                 log(tr("Extracted %1 (%2, %3×%4) → %5, %6, %7")
                         .arg(virtualPath, dims.type)
                         .arg(dims.width)
                         .arg(dims.height)
                         .arg(binName, texName, result->singleName));
                 log(tr("Size and format were recovered from the pixels, not read from a "
                        "descriptor — "
                        "check the picture before you ship it."),
                     LogLevel::Warning);
                 ready(*result);
             },
         .access = Access::Document});
}

void MainWindow::insertPakTexture(const QString& virtualPath, const io::TextureDims& dims) {
    if (m_doc->root() == nullptr) {
        hint(tr("Open an addon first — a stock texture has to be extracted into one."),
            LogLevel::Error);
        return;
    }
    const QString start = io::toQString(m_doc->root()->directory);
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Where in the addon should the texture go?"), start);
    if (dir.isEmpty())
        return;
    // From the menu: descriptors only, as this has always done -- the person
    // picked the folder, not a place on the canvas.
    extractPakTexture(
        virtualPath, dims, dir, io::TextureLayerKind::None, [this](const ExtractedTexture& done) {
            if (m_texturePreview->showFile(done.texturePath))
                if (auto* d = m_dockManager->findDockWidget(QStringLiteral("dock_texture"))) {
                    showDock(d);
                }
            refreshViews();
        });
}

void MainWindow::dropPakTexture(const QString& virtualPath, const io::TextureDims& dims,
                                model::Widget* parentOverride, QPointF localPos) {
    if (!m_doc->isOpen() || m_doc->root() == nullptr) {
        hint(tr("Open an addon first — a stock texture has to be extracted into one."),
            LogLevel::Error);
        return;
    }
    model::Widget* const parent =
        parentOverride != nullptr ? parentOverride : targetParentWidget();
    if (parent == nullptr) {
        hint(tr("Select a parent widget (or open a Form) to drop onto."), LogLevel::Error);
        return;
    }

    // No dialogs on a drop: the gesture already said where it goes on the
    // canvas, and asking twice for a folder would make dragging slower than
    // the menu it replaces. Textures/ is where an asset lands when nobody was
    // asked -- the same convention Widgets/ follows.
    const fs::path texturesDir = texturesDirOf(m_doc->root()->directory);
    extractPakTexture(
        virtualPath, dims, io::toQString(texturesDir), io::TextureLayerKind::Simple,
        [this, parent, localPos, dims, virtualPath,
         texturesDir](const ExtractedTexture& extracted) {
            auto obj = model::createByTag("WidgetPanel");
            auto* w = dynamic_cast<model::Widget*>(obj.get());
            if (w == nullptr) {
                log(tr("Cannot create a panel for the dropped texture."), LogLevel::Error);
                return;
            }
            const fs::path widgetsDir = widgetsDirOf(m_doc->root()->directory);
            QString clean = QFileInfo(extracted.texturePath).fileName();
            clean = clean.left(clean.indexOf(QLatin1String(".(")));
            std::string base = clean.toStdString();
            for (int nth = 2; m_doc->fileTaken(widgetsDir / (base + ".(WidgetPanel).xdb")); ++nth)
                base = clean.toStdString() + std::to_string(nth);
            const std::string fileName = base + ".(WidgetPanel).xdb";
            obj->file = fileName;
            obj->directory = widgetsDir;
            w->Name = base;
            m_doc->claimFile(widgetsDir / fileName);

            // The layer is referenced the way an addon references its own assets: a
            // relative href with forward slashes, resolved from the widget's folder.
            std::error_code failed;
            const fs::path layerRelative =
                fs::relative(io::toPath(extracted.layerPath), widgetsDir, failed);
            const std::string href =
                failed ? io::toQString(io::toPath(extracted.layerPath)).toStdString()
                       : io::pathToUtf8Generic(layerRelative);
            w->BackLayer.href = href;
            w->BackLayer.target = m_doc->loadInto(io::Project::resolveFull(widgetsDir, href));

            // Placed at the drop point, and sized to the texture: a panel with neither
            // would be an invisible widget wearing a picture.
            w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            w->Placement.X.Pos = static_cast<float>(std::round(localPos.x()));
            w->Placement.X.Size = static_cast<float>(dims.width);
            w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            w->Placement.Y.Pos = static_cast<float>(std::round(localPos.y()));
            w->Placement.Y.Size = static_cast<float>(dims.height);

            model::Widget* raw = w;
            m_doc->own(std::move(obj));
            m_propModel->undoStack()->push(
                new AttachWidgetCommand(raw, parent, graphCommandRefresh()));
            log(tr("Dropped %1 as %2. Undo removes the widget; the extracted files stay in %3.")
                    .arg(virtualPath, QString::fromStdString(base), io::toQString(texturesDir)));
            refreshViews();
        });
}

// (Adding sounds lives in MainWindow_sounds.cpp.)

void MainWindow::createWidgetFile() {
    if (!m_doc->isOpen()) {
        hint(tr("Open or create an addon first."));
        return;
    }
    NewWidgetDialog dlg(io::toQString(widgetsDirOf(m_doc->root()->directory)), this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString type = dlg.widgetType();
    auto obj = model::createByTag(type.toStdString());
    if (!obj) {
        log(tr("Cannot create type %1.").arg(type));
        return;
    }
    const std::string fileName =
        (dlg.widgetName() + QStringLiteral(".(") + type + QStringLiteral(").xdb")).toStdString();
    obj->file = fileName;
    obj->directory = io::toPath(dlg.location());
    if (dlg.makePrototype())
        obj->Header.isPrototype = true;

    auto* w = dynamic_cast<model::Widget*>(obj.get());
    if (w != nullptr)
        w->Name = dlg.widgetName().toStdString();

    const io::PrototypeVariant variant = dlg.selectedVariant();
    if (!variant.isTemplate() && w != nullptr) {
        // Blank default (mirror the C# NewWidgetDialog index-0 handling).
        if (dynamic_cast<model::WidgetForm*>(w) != nullptr) {
            w->Priority = 4000;
            w->PickChildrenOnly = true;
            w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
            w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        } else {
            w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            w->Placement.X.Pos = 20.0f;
            w->Placement.X.Size = 140.0f;
            w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
            w->Placement.Y.Pos = 20.0f;
            w->Placement.Y.Size = 48.0f;
            if (auto* tv = dynamic_cast<model::WidgetTextView*>(w)) {
                w->TransparentInput = true;
                // The Empty WidgetTextView variant authors a companion .txt format
                // file (UTF-16) and self-sizes to its text, like the C#.
                if (!variant.format.isEmpty()) {
                    const fs::path fmt =
                        obj->directory / io::toPath(dlg.widgetName() + QStringLiteral(".txt"));
                        tv->FormatFileRef.directory = obj->directory;
                        tv->FormatFileRef.file = io::pathToUtf8(fmt.filename());
                        tv->FormatFileRef.href = tv->FormatFileRef.file;
                        tv->Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
                        tv->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
                }
            }
        }
    }

    const auto* destination = w ? targetParentWidget() : nullptr;
    if (!requireEditable(destination))
        return;
    const auto item = std::make_shared<io::ProjectSnapshot>(io::Project(obj->directory), *obj);
    const auto copy = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    auto* parent = destination ? dynamic_cast<model::Widget*>(copy->copyOf(destination)) : nullptr;
    // A standalone resource never rewrites the descriptor. Reloading it
    // would replace the live graph with an older copy and clear its history.
    const auto reload =
        parent ? std::make_shared<PendingProject>(m_doc->root()->fullPath()) : nullptr;
    const bool temporary = m_doc->inExtractionDir(obj->directory);
    schedule(
        this,
        {.title = tr("Create widget file"),
         .work =
             [item, copy, parent, variant, reload](base::Job& job) {
                 FileBatch batch(job);
                 if (variant.isTemplate()) {
                     const auto folder = batch.folder(copy->project().location());
                     const auto installed =
                         io::installTemplate(variant, folder, folder / "Widgets");
                     if (!installed.ok) {
                         job.error() = tr("Prototype install failed: %1").arg(installed.error);
                         return;
                     }
                     const auto widgets = widgetsDirOf(copy->project().location());
                     batch.includeTree(folder / "Widgets", widgets);
                     item->root()->Header.Prototype.href = io::Project::gameReadyRelative(
                         item->root()->directory,
                         widgets / io::utf8ToPath(installed.prototypeHref));
                 } else if (const auto* text = dynamic_cast<model::WidgetTextView*>(item->root());
                            text && !variant.format.isEmpty()) {
                     const auto path = text->FormatFileRef.fullPath();
                     if (!io::writeUtf16File(batch.stage(path), variant.format)) {
                         job.error() = io::toQString(path);
                         return;
                     }
                 }
                 const auto own = stageProject(*item, batch, io::SaveScope::Everything);
                 if (!own.ok()) {
                     job.error() = QString::fromStdString(own.firstError);
                     return;
                 }
                 if (parent) {
                     parent->Children.push_back({.target = nullptr,
                                                 .href = io::Project::gameReadyRelative(
                                                     parent->directory, item->root()->fullPath())});
                     const auto saved = stageProject(*copy, batch);
                     if (!saved.ok()) {
                         job.error() = QString::fromStdString(saved.firstError);
                         return;
                     }
                 }
                 batch.commit([&] {
                     if (reload)
                         reload->verify(job);
                 });
             },
         .ready =
             [this, fileName, reload, temporary] {
                 suppressWatch();
                 if (reload)
                     installPrepared(*reload);
                 else if (temporary)
                     m_propModel->undoStack()->resetClean();
                 log(tr("Created %1.").arg(QString::fromStdString(fileName)));
             },
         .access = Access::Document});
}

void MainWindow::insertPrototypeWidget(const QString& type, const QString& variantName,
                                       model::Widget* parentOverride,
                                       std::optional<QPointF> localPos) {
    if (!m_doc->isOpen()) {
        hint(tr("Open or create an addon first."));
        return;
    }
    const QList<io::PrototypeVariant>* variants = io::PrototypeCatalog::instance().variantsFor(type);
    const io::PrototypeVariant* variant = nullptr;
    if (variants != nullptr)
        for (const io::PrototypeVariant& v : *variants)
            if (v.name == variantName && v.isTemplate()) {
                variant = &v;
                break;
            }
    if (variant == nullptr) {
        log(tr("Unknown prototype: %1 / %2").arg(type, variantName));
        return;
    }

    auto obj = model::createByTag(type.toStdString());
    auto* w = dynamic_cast<model::Widget*>(obj.get());
    if (w == nullptr) {
        log(tr("Cannot create widget of type %1.").arg(type));
        return;
    }

    // Resolve the parent before touching the disk — a missing parent must not
    // leave orphan template files behind.
    model::Widget* parent = parentOverride != nullptr ? parentOverride : targetParentWidget();
    if (parent == nullptr || parent == w) {
        hint(tr("Select a parent widget (or open a Form) to insert under."));
        return;
    }

    // A free, ASCII base name in the addon's Widgets/ folder (probing the
    // document's claim set too: writes are deferred to Ctrl+S).
    const fs::path widgetsDir = widgetsDirOf(m_doc->root()->directory);
    QString clean;
    for (const QChar c : variantName)
        if (c.isLetterOrNumber() || c == u'_')
            clean += c;
    std::string base = (clean.isEmpty() ? type : clean).toStdString();
    for (int i = 2; m_doc->fileTaken(widgetsDir / (base + ".(" + type.toStdString() + ").xdb"));
         ++i)
        base = (clean.isEmpty() ? type : clean).toStdString() + std::to_string(i);
    const std::string fileName = base + ".(" + type.toStdString() + ").xdb";
    obj->file = fileName;
    obj->directory = widgetsDir;
    w->Name = base;
    const auto href = std::make_shared<std::string>();
    schedule(
        this,
        {.title = tr("Insert prototype"),
         .work =
             [variantCopy = *variant, widgetsDir, href](base::Job& job) {
                 FileBatch batch(job);
                 const auto folder = batch.folder(widgetsDir);
                 const auto inst = io::installTemplate(variantCopy, folder, folder / "Widgets");
                 if (!inst.ok) {
                     job.error() = tr("Prototype install failed: %1").arg(inst.error);
                     return;
                 }
                 *href = inst.prototypeHref;
                 batch.includeTree(folder / "Widgets", widgetsDir);
                 batch.commit();
             },
         .ready =
             [this, pending = std::move(obj), fileName, widgetsDir, w, parent, variantName,
              localPos, href]() mutable {
                 m_doc->claimFile(widgetsDir / fileName);
                 w->Header.Prototype.href = *href;
                 // Resolve the prototype target right away so render inheritance works
                 // without a reload (the reload used to do this). The template joins the
                 // graph as a loaded file: Ctrl+S leaves it alone until its object is
                 // edited — the same state a reload produced before.
                 w->Header.Prototype.target =
                     m_doc->loadInto(io::Project::resolveFull(widgetsDir, *href));

                 if (localPos.has_value()) {
                     // Dropped on the canvas: place the instance at the drop point. Only the
                     // position is stamped -- the unset size fields still inherit from the
                     // prototype up the chain.
                     w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
                     w->Placement.X.Pos = static_cast<float>(std::round(localPos->x()));
                     w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
                     w->Placement.Y.Pos = static_cast<float>(std::round(localPos->y()));
                 }

                 model::Widget* raw = w;
                 m_doc->own(std::move(pending));
                 m_propModel->undoStack()->push(
                     new AttachWidgetCommand(raw, parent, graphCommandRefresh()));

                 // A prototype insert leaves the host MainForm untouched, so warn (and offer
                 // to fix) when the form is set up such that the new widget can't show or be
                 // clicked in-game -- the reported "added a button, nothing happened" trap.
                 // Runs after the insert so the new widget counts as an interactive child.
                 if (const auto* addon = dynamic_cast<model::UIAddon*>(m_doc->root()))
                     if (auto* form = dynamic_cast<model::Widget*>(addon->Form.target)) {
                         const FormFixes fx = diagnoseForm(*form);
                         if (fx.any()) {
                             const QString formName = QString::fromStdString(
                                 form->Name.empty() ? form->file : form->Name);
                             QStringList probs;
                             if (fx.alignX || fx.alignY)
                                 probs << tr("• zero size (an axis is WIDGET_ALIGN_LOW/HIGH with "
                                             "no Size) — "
                                             "children stay invisible");
                             if (fx.visible)
                                 probs << tr(
                                     "• Visible=false — the form and its children do not render");
                             if (fx.input)
                                 probs << tr("• TransparentInput=true — clicks pass through, "
                                             "buttons never react");
                             if (fx.pick)
                                 probs << tr("• PickChildrenOnly is not true — child widgets are "
                                             "not clickable");
                             const auto answer = QMessageBox::question(
                                 this, tr("Fix the MainForm?"),
                                 tr("The addon's MainForm '%1' is set up so the inserted widget "
                                    "will not show "
                                    "or be clickable in-game:\n\n%2\n\nFix the MainForm now?")
                                     .arg(formName, probs.join(u'\n')),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
                             if (answer == QMessageBox::Yes) {
                                 applyFormFixes(*form, fx);
                                 log(tr("MainForm '%1' adjusted so the inserted widget is visible "
                                        "and clickable.")
                                         .arg(formName));
                             }
                         }
                     }

                 log(tr("Inserted %1 (%2) under %3.")
                         .arg(QString::fromStdString(fileName), variantName,
                              QString::fromStdString(parent->Name.empty() ? parent->file
                                                                          : parent->Name)));
             },
         .access = Access::Document});
}

void MainWindow::extractToPrototype() {
    auto* w = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
    if (w == nullptr) {
        hint(tr("Select a widget to extract as a prototype."));
        return;
    }
    if (!requireEditable(w))
        return;
    if (w->file.empty()) {
        hint(tr("Save the addon first — this widget has no file yet."));
        return;
    }
    auto* parent = dynamic_cast<model::Widget*>(m_treePanel->parentOf(w));
    if (parent == nullptr) {
        log(tr("Can't extract the root — select a child widget."));
        return;
    }
    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *m_doc->root());
    parent = dynamic_cast<model::Widget*>(snapshot->copyOf(parent));
    w = dynamic_cast<model::Widget*>(snapshot->copyOf(w));
    if (!w || !parent)
        return;
    auto& children = parent->Children;
    const auto slot = std::ranges::find(children, static_cast<model::XdbObject*>(w),
                                        &model::Ref<model::Widget>::target);
    if (slot == children.end()) {
        log(tr("This widget is inherited, not an own child — can't extract it."));
        return;
    }

    // The selected widget becomes the reusable prototype definition...
    w->Header.isPrototype = true;

    // ...and a thin instance that inherits everything from it takes its place in
    // the parent (kept reachable so the prototype file is re-saved with the flag).
    const std::string type(w->xdbType());
    auto obj = model::createByTag(type);
    auto* inst = dynamic_cast<model::Widget*>(obj.get());
    if (inst == nullptr) {
        log(tr("Cannot create an instance of type %1.").arg(QString::fromStdString(type)));
        return;
    }
    const std::string stem = w->file.substr(0, w->file.find('.'));
    std::error_code ec;
    // The "<stem>.(<Type>).xdb" spelling is appended rather than chained with
    // `+`: the loop below rebuilds it once per probe.
    const auto xdbFileName = [&type](const std::string& fileStem) {
        std::string out = fileStem;
        out += ".(";
        out += type;
        out += ").xdb";
        return out;
    };
    std::string base = stem + "Inst";
    for (int i = 2; fs::exists(w->directory / xdbFileName(base), ec); ++i)
        base = stem + "Inst" + std::to_string(i);
    inst->file = xdbFileName(base);
    inst->directory = w->directory;
    inst->Name = w->Name;                  // the instance keeps the visible name
    inst->Header.Prototype.target = w;     // inherit placement / layers / children
    inst->Header.Prototype.href = w->file; // recomputed from target on save

    // swap the instance in for the original
    *slot = model::Ref<model::Widget>{.target = inst, .href = {}};

    const auto reload = std::make_shared<PendingProject>(m_doc->root()->fullPath());
    const QString what = QString::fromStdString(w->Name.empty() ? w->file : w->Name);
    schedule(this,
             {.title = tr("Extracting prototype…"),
              .work =
                  [snapshot, reload, instance = std::move(obj)](base::Job& job) {
                      FileBatch batch(job);
                      const auto saved = stageProject(*snapshot, batch);
                      if (!saved.ok()) {
                          job.error() = QString::fromStdString(saved.firstError);
                          return;
                      }
                      batch.commit([&] { reload->verify(job); });
                  },
              .ready =
                  [this, what, reload] {
                      suppressWatch();
                      installPrepared(*reload);
                      log(tr("Extracted %1 as a prototype; the tree now holds an instance of it.")
                              .arg(what));
                  },
              .access = Access::Document});
}

} // namespace aoui::app
