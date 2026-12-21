// Texture preview (app/TexturePreview.h): the object->UITexture resolution
// chain the dock uses, plus the end-to-end file path — import an image as the
// full descriptor chain and show it straight from disk.
#include <memory>
#include <vector>

#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/TexturePreview.h"
#include "io/texture_import.h"
#include "model/textures.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"

using namespace aoui;

namespace {

class TestTexturePreview : public QObject {
    Q_OBJECT

    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    template <typename T>
    T* keep(std::unique_ptr<T> p) {
        T* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }

private slots:
    void init() { m_keep.clear(); }

    void resolvesNull() {
        QCOMPARE(app::TexturePreview::resolveTexture(nullptr), nullptr);
        const auto* panel = keep(std::make_unique<model::WidgetPanel>()); // no layers
        QCOMPARE(app::TexturePreview::resolveTexture(panel), nullptr);
    }

    void resolvesEveryLink() {
        auto* tex = keep(std::make_unique<model::UITexture>());
        auto* single = keep(std::make_unique<model::UISingleTexture>());
        single->singleTexture.target = tex;

        // Direct texture, and the item wrapping it.
        QCOMPARE(app::TexturePreview::resolveTexture(tex), tex);
        QCOMPARE(app::TexturePreview::resolveTexture(single), tex);

        // Simple and tiled texture layers both go item -> single -> texture.
        auto* simple = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
        simple->textureItem.target = single;
        QCOMPARE(app::TexturePreview::resolveTexture(simple), tex);

        auto* tiled = keep(std::make_unique<model::WidgetLayerTiledTexture>());
        tiled->textureItem.target = single;
        QCOMPARE(app::TexturePreview::resolveTexture(tiled), tex);

        // A widget resolves via its BackLayer, falling back to FrontLayer.
        auto* back = keep(std::make_unique<model::WidgetPanel>());
        back->BackLayer.target = simple;
        QCOMPARE(app::TexturePreview::resolveTexture(back), tex);

        auto* front = keep(std::make_unique<model::WidgetPanel>());
        front->FrontLayer.target = tiled;
        QCOMPARE(app::TexturePreview::resolveTexture(front), tex);
    }

    void unresolvedItemIsNull() {
        // A layer whose item points at nothing must not crash and yields null.
        const auto* simple = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
        QCOMPARE(app::TexturePreview::resolveTexture(simple), nullptr);
    }

    // Import a PNG as the complete chain (UITexture + UISingleTexture + tiled
    // layer) and preview it from disk at every level of the chain.
    void importChainAndShowFile() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage src(8, 8, QImage::Format_ARGB32);
        src.fill(QColor(255, 0, 0));
        const QString png = dir.filePath(QStringLiteral("attack.png"));
        QVERIFY(src.save(png, "PNG"));

        const auto r = io::importImageAsTextureChain(
            png, dir.filePath(QStringLiteral("attack.(UITexture).xdb")),
            io::TextureLayerKind::Tiled);
        QVERIFY2(r.texture.ok, qPrintable(r.texture.error));
        QVERIFY(QFile::exists(r.texture.xdbPath));
        QVERIFY(QFile::exists(r.texture.binPath));
        QCOMPARE(QFileInfo(r.singleXdbPath).fileName(),
                 QStringLiteral("attack.(UISingleTexture).xdb"));
        QVERIFY(QFile::exists(r.singleXdbPath));
        QCOMPARE(QFileInfo(r.layerXdbPath).fileName(),
                 QStringLiteral("attack.(WidgetLayerTiledTexture).xdb"));
        QVERIFY(QFile::exists(r.layerXdbPath));

        app::TexturePreview preview;
        QVERIFY(preview.showFile(r.layerXdbPath));   // layer -> single -> texture
        QVERIFY(preview.showFile(r.singleXdbPath));  // the wrapper alone
        QVERIFY(preview.showFile(r.texture.xdbPath)); // the raw descriptor
    }

    // A Simple-layer chain resolves too, and a .bin whose on-disk case differs
    // from the href still decodes (Windows-authored addons on a case-sensitive FS).
    void simpleChainAndCaseInsensitiveBin() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage src(8, 8, QImage::Format_ARGB32);
        src.fill(QColor(0, 255, 0));
        const QString png = dir.filePath(QStringLiteral("panel.png"));
        QVERIFY(src.save(png, "PNG"));

        const auto r = io::importImageAsTextureChain(
            png, dir.filePath(QStringLiteral("panel.(UITexture).xdb")),
            io::TextureLayerKind::Simple);
        QVERIFY2(r.texture.ok, qPrintable(r.texture.error));
        QCOMPARE(QFileInfo(r.layerXdbPath).fileName(),
                 QStringLiteral("panel.(WidgetLayerSimpleTexture).xdb"));

        // The descriptor keeps the lowercase href; the file on disk goes camel-case.
        QVERIFY(QFile::rename(r.texture.binPath,
                              dir.filePath(QStringLiteral("Panel.(UITexture).bin"))));
        app::TexturePreview preview;
        QVERIFY(preview.showFile(r.layerXdbPath));
    }
};

} // namespace

QTEST_MAIN(TestTexturePreview)
#include "test_texture_preview.moc"
