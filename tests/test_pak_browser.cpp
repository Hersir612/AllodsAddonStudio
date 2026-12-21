// The Game Paks dock (app/PakBrowserPanel.h) end to end: index a folder of
// paks, search it, select a texture, and check that what lands on the canvas
// is the picture that went in -- geometry and all, recovered from a .bin that
// carries no descriptor, exactly as a stock texture does.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <span>


#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QSettings>
#include <QStandardPaths>
#include <QSplitter>
#include <QTreeWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/PakBrowserPanel.h"
#include "app/pak_session.h"
#include "base/fs_util.h"
#include "io/archive_write.h"
#include "io/texture_import.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

// Aperiodic art, so the geometry probe has the structure it reads. Same
// reasoning as tests/test_texture_probe.cpp: a plain gradient is symmetric
// under halving the width and would make this test pass or fail by luck.
QImage noisyImage(int width, int height) {
    const auto corner = [](int i, int j, int channel) {
        std::uint32_t h = static_cast<std::uint32_t>(i) * 374761393u +
                          static_cast<std::uint32_t>(j) * 668265263u +
                          static_cast<std::uint32_t>(channel) * 2246822519u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        return static_cast<double>((h ^ (h >> 16u)) & 0xffu);
    };
    constexpr int kLattice = 7;
    QImage img(width, height, QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const int i = x / kLattice, j = y / kLattice;
            const double fx = static_cast<double>(x % kLattice) / kLattice;
            const double fy = static_cast<double>(y % kLattice) / kLattice;
            std::array<int, 4> rgba{};
            for (std::size_t c = 0; c < 4; ++c) {
                const int ch = static_cast<int>(c);
                const double top = corner(i, j, ch) * (1 - fx) + corner(i + 1, j, ch) * fx;
                const double bot =
                    corner(i, j + 1, ch) * (1 - fx) + corner(i + 1, j + 1, ch) * fx;
                rgba.at(c) = static_cast<int>(top * (1 - fy) + bot * fy);
            }
            img.setPixel(x, y, qRgba(rgba.at(0), rgba.at(1), rgba.at(2), 128 + rgba.at(3) / 2));
        }
    return img;
}

class TestPakBrowser : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_tmp;
    fs::path m_packs;

private slots:
    // One pak holding one real texture, and the settings pointed at it.
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true); // keep the index cache out of $HOME
        QVERIFY(m_tmp.isValid());
        const fs::path root = io::toPath(m_tmp.path());
        m_packs = root / "Packs";

        // Build the .bin with the editor's own importer, so the bytes in the
        // pak are shaped exactly like the client's.
        const QString png = m_tmp.filePath(QStringLiteral("Dragon.png"));
        QVERIFY(noisyImage(128, 32).save(png, "PNG"));
        const QString xdb = m_tmp.filePath(QStringLiteral("Dragon.(UITexture).xdb"));
        const io::TextureImportResult imported = io::importImageAsTexture(png, xdb,
                                                                          QStringLiteral("DXT5"));
        QVERIFY2(imported.error.isEmpty(), qPrintable(imported.error));

        const io::ZipEntry entry{
            .source = io::toPath(imported.binPath),
            .entryName = "Interface/Icons/Equipment/Dragon.(UITexture).bin"};
        std::error_code ec;
        fs::create_directories(m_packs, ec);
        const auto written =
            io::writeZipArchive(m_packs / "Interface.Mini.pak", std::span{&entry, 1});
        QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));

        QSettings().setValue(QString::fromLatin1(app::kPacksDirKey), io::toQString(m_packs));
        app::resetPakIndex();
    }

    void cleanupTestCase() {
        QSettings().remove(QString::fromLatin1(app::kPacksDirKey));
        app::resetPakIndex();
    }

    // The whole path a person walks: open the dock, find the resource, look
    // at it. The picture has to come out at the size it went in, from a file
    // that never recorded that size.
    void searchSelectsAndDecodesAStockTexture() {
        app::PakBrowserPanel panel;
        panel.loadIndex();
        panel.revealFirstMatch(QStringLiteral("Dragon"));

        const QImage shown = panel.previewImage();
        QVERIFY2(!shown.isNull(), qPrintable(panel.statusText()));
        QCOMPARE(shown.width(), 128);
        QCOMPARE(shown.height(), 32);
        // And the panel says so, including that the geometry was recovered --
        // a person acting on this needs to know it is not a read descriptor.
        QVERIFY(panel.statusText().contains(QStringLiteral("128")));
        QVERIFY(panel.statusText().contains(QStringLiteral("DXT5")));
        QVERIFY(panel.statusText().contains(QStringLiteral("recovered")));
    }

    // The dock reloads its index every time it becomes visible, which happens
    // whenever the person switches back to its tab. That must not throw away
    // what they were looking for -- and it did, because loading ended by
    // re-listing the root.
    void switchingBackToTheDockKeepsTheSearch() {
        app::PakBrowserPanel panel;
        panel.loadIndex();
        panel.revealFirstMatch(QStringLiteral("Dragon"));
        const QString found = panel.statusText();
        QVERIFY(!panel.previewImage().isNull());

        panel.loadIndex(); // what visibilityChanged does on every re-show
        QCOMPARE(panel.statusText(), found);
        QVERIFY2(!panel.previewImage().isNull(), "the search results were discarded");
    }

    // The preview is half of what this panel is for, so the tree must not be
    // allowed to take the whole dock -- which is exactly what size hints do
    // if the splitter is left to them.
    void previewAreaIsNotCollapsed() {
        // 250 px is what the default right-hand column actually gives this
        // dock -- the tall case was never the one that broke.
        for (const int height : {250, 460}) {
            app::PakBrowserPanel panel;
            panel.resize(320, height);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));

            const auto* split = panel.findChild<QSplitter*>();
            QVERIFY(split != nullptr);
            QCOMPARE(split->count(), 2);
            const QList<int> sizes = split->sizes();
            const auto* tree = panel.findChild<QTreeWidget*>();
            qInfo("panel %d px: splitter %d, sizes %d/%d, tree min %d, preview min %d", height,
                  split->height(), sizes.value(0), sizes.value(1),
                  tree != nullptr ? tree->minimumSizeHint().height() : -1,
                  split->widget(1)->minimumSizeHint().height());
            QVERIFY2(sizes.value(1) >= 80,
                     qPrintable(QStringLiteral("at %1 px the preview got %2")
                                    .arg(height)
                                    .arg(sizes.value(1))));
        }
    }

    // Dragging an entry onto the canvas carries the path AND the geometry the
    // person settled on -- the canvas has no way to recover the second, and a
    // descriptor written from a guess nobody looked at is the thing this dock
    // exists to prevent.
    void aTextureEntryDragsWithTheGeometryItWasGiven() {
        app::PakBrowserPanel panel;
        panel.loadIndex();
        QVERIFY(panel.dragPayload().isEmpty()); // nothing selected yet

        panel.revealFirstMatch(QStringLiteral("Dragon"));
        QVERIFY(!panel.previewImage().isNull());
        const QList<QByteArray> parts = panel.dragPayload().split('\n');
        QCOMPARE(parts.size(), 4);
        QVERIFY(QString::fromUtf8(parts.at(0)).contains(QStringLiteral("Dragon")));
        QCOMPARE(parts.at(1), QByteArray("DXT5"));
        QCOMPARE(parts.at(2).toInt(), 128);
        QCOMPARE(parts.at(3).toInt(), 32);

        // And with nothing previewed there is nothing to drag: a search that
        // matches no entry leaves the canvas empty, and a drag then would be a
        // drag of the last thing looked at.
        panel.revealFirstMatch(QStringLiteral("no-such-entry-anywhere"));
        QVERIFY(panel.previewImage().isNull());
        QVERIFY(panel.dragPayload().isEmpty());
    }

    // A non-texture entry must not be decoded as one, and must not leave the
    // previous selection's picture on the canvas.
    void nonTextureSelectionClearsThePicture() {
        const fs::path loose = io::toPath(m_tmp.path()) / "script.luac";
        QFile f(io::toQString(loose));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE_EQ(f.write(QByteArray(64, '\x1b')), 64);
        f.close();
        const io::ZipEntry entry{.source = loose,
                                 .entryName = "Interface/Common/Script/Thing.luac"};
        const auto written =
            io::writeZipArchive(m_packs / "LuaCompiledSystem_x64.pak", std::span{&entry, 1});
        QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
        app::resetPakIndex(); // the folder changed under us

        app::PakBrowserPanel panel;
        panel.loadIndex();
        panel.revealFirstMatch(QStringLiteral("Dragon"));
        QVERIFY(!panel.previewImage().isNull());
        panel.revealFirstMatch(QStringLiteral("Thing.luac"));
        QVERIFY(panel.previewImage().isNull());
        // And it explains what a client engine script is, rather than failing.
        QVERIFY(panel.statusText().contains(QStringLiteral("Thing.luac")));
    }
};

} // namespace

QTEST_MAIN(TestPakBrowser)
#include "test_pak_browser.moc"
