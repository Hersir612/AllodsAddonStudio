#include "app/TexturePreview.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

#include "app/TextureCanvas.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "io/texture_loader.h"
#include "model/textures.h"
#include "model/widget.h"
#include "model/widget_layer.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"

namespace aoui::app {

namespace {

const model::UITexture* fromItem(const model::UITextureItem* item) {
    return item ? dynamic_cast<const model::UITexture*>(item->singleTexture.target) : nullptr;
}

const model::UITexture* fromLayer(const model::WidgetLayer* layer) {
    if (const auto* s = dynamic_cast<const model::WidgetLayerSimpleTexture*>(layer))
        return fromItem(dynamic_cast<const model::UITextureItem*>(s->textureItem.target));
    if (const auto* t = dynamic_cast<const model::WidgetLayerTiledTexture*>(layer))
        return fromItem(dynamic_cast<const model::UITextureItem*>(t->textureItem.target));
    return nullptr;
}

std::optional<QImage> decode(const model::UITexture& tex) {
    if (tex.binaryFile.empty())
        return std::nullopt;
    // The .bin href often disagrees in case with the file on disk (Windows-
    // authored addons on a case-sensitive FS) -- resolve like the loader does.
    const std::filesystem::path path =
        io::resolveCaseInsensitive(tex.directory / io::utf8ToPath(tex.binaryFile));
    QFile f(io::toQString(path));
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    return io::decodeAllodsTexture(f.readAll(), tex.width.value_or(0), tex.height.value_or(0),
                                       tex.realWidth.value_or(0), tex.realHeight.value_or(0),
                                       QString::fromStdString(tex.type));
}

} // namespace

const model::UITexture* TexturePreview::resolveTexture(const model::XdbObject* obj) {
    if (obj == nullptr)
        return nullptr;
    if (const auto* tex = dynamic_cast<const model::UITexture*>(obj))
        return tex;
    if (const auto* item = dynamic_cast<const model::UITextureItem*>(obj))
        return fromItem(item);
    if (const auto* layer = dynamic_cast<const model::WidgetLayer*>(obj))
        return fromLayer(layer);
    if (const auto* w = dynamic_cast<const model::Widget*>(obj)) {
        if (const auto* t = fromLayer(dynamic_cast<const model::WidgetLayer*>(w->BackLayer.target)))
            return t;
        return fromLayer(dynamic_cast<const model::WidgetLayer*>(w->FrontLayer.target));
    }
    return nullptr;
}

TexturePreview::~TexturePreview() = default;

TexturePreview::TexturePreview(QWidget* parent)
    : QWidget(parent), m_canvas(new TextureCanvas(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    m_info = new QLabel(tr("(no texture selected)"), this);
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_open = new QPushButton(tr("Open…"), this);
    m_open->setToolTip(tr("Preview a texture descriptor from disk, even one no widget uses yet"));
    connect(m_open, &QPushButton::clicked, this, &TexturePreview::chooseFile);
    m_save = new QPushButton(tr("Save as PNG…"), this);
    m_save->setEnabled(false);
    connect(m_save, &QPushButton::clicked, this, &TexturePreview::saveAsPng);
    auto* header = new QHBoxLayout;
    header->addWidget(m_info, 1);
    header->addWidget(m_open);
    header->addWidget(m_save);
    layout->addLayout(header);
    layout->addWidget(m_canvas, 1);
}

void TexturePreview::chooseFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a texture descriptor"), m_lastDir,
        tr("XDB descriptors (*.xdb);;All files (*)"));
    if (path.isEmpty())
        return;
    m_lastDir = QFileInfo(path).absolutePath();
    if (!showFile(path))
        QMessageBox::warning(this, tr("Texture preview"),
                             tr("%1 does not lead to a displayable texture.").arg(path));
}

bool TexturePreview::showFile(const QString& xdbPath) {
    const std::filesystem::path full = io::toPath(xdbPath);
    // A private loader instance: resolves the descriptor chain (layer ->
    // UISingleTexture -> UITexture) exactly like opening an addon would,
    // without touching the main project.
    auto project = std::make_unique<io::Project>(full.parent_path());
    model::XdbObject* obj = project->load(full);
    if (resolveTexture(obj) == nullptr)
        return false;
    m_ownedProject = std::move(project); // keep the graph alive while shown
    showObject(obj);
    return Tasks::current() != nullptr || !m_image.isNull();
}

void TexturePreview::saveAsPng() {
    if (m_image.isNull())
        return;
    const QString file = QFileDialog::getSaveFileName(
        this, tr("Save texture as PNG"), m_suggestedName + QStringLiteral(".png"),
        tr("PNG image (*.png)"));
    if (file.isEmpty())
        return;
    schedule(this, {.title = tr("Save texture as PNG"),
                    .work =
                        [image = m_image, file](base::Job& job) {
                            QSaveFile out(file);
                            if (!out.open(QIODevice::WriteOnly) || !image.save(&out, "PNG") ||
                                (job.seal() && !out.commit()))
                                job.error() = tr("Could not write %1.").arg(file);
                        },
                    .ready = [] {},
                    .access = Access::Document});
}

void TexturePreview::showObject(model::XdbObject* obj) {
    ++m_generation;
    const model::UITexture* tex = resolveTexture(obj);
    if (tex == nullptr) {
        m_info->setText(tr("(no texture selected)"));
        m_canvas->setImage(QImage());
        m_image = QImage();
        m_save->setEnabled(false);
        return;
    }
    const auto result = std::make_shared<std::optional<QImage>>();
    m_save->setEnabled(false);
    m_info->setText(tr("Loading…"));
    schedule(this, {.title = tr("Texture preview"),
                    .work = [result, texture = *tex](base::Job&) { *result = decode(texture); },
                    .ready =
                        [this, result, texture = *tex, generation = m_generation] {
                            if (generation != m_generation)
                                return;
                            const auto& img = *result;
                            const QString name = QString::fromStdString(
                                texture.file.empty() ? texture.binaryFile : texture.file);
                            if (!img) {
                                m_info->setText(
                                    tr("%1 — cannot decode (missing/mismatched .bin?)").arg(name));
                                m_canvas->setImage(QImage());
                                m_image = QImage();
                                m_save->setEnabled(false);
                                return;
                            }
                            m_image = *img;
                            // "Btn.(UITexture).xdb" -> "Btn" as the suggested PNG base name.
                            m_suggestedName = QFileInfo(name).fileName().section(u'.', 0, 0);
                            m_save->setEnabled(true);
                            m_info->setText(tr("%1 — %2×%3, %4")
                                                .arg(name)
                                                .arg(img->width())
                                                .arg(img->height())
                                                .arg(QString::fromStdString(texture.type)));
                            m_canvas->setImage(*img);
                        },
                    .key = QStringLiteral("texture")});
}

} // namespace aoui::app
