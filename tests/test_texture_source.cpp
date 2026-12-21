// Linked texture sources (io/texture_source.h): an import remembers its source
// image in a dot-named sidecar; the scan reports staleness by mtime and a
// reimport clears it.
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <system_error>
#include <vector>

#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/texture_import.h"
#include "io/texture_source.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

class TestTextureSource : public QObject {
    Q_OBJECT

private slots:
    void importWritesSidecarAndScanTracksStaleness() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());

        // A tiny source image + a first import.
        const QString png = io::toQString(root / "art.png");
        QImage img(8, 8, QImage::Format_ARGB32);
        img.fill(QColor(200, 30, 30));
        QVERIFY(img.save(png, "PNG"));
        const QString xdb = io::toQString(root / "Art.(UITexture).xdb");
        const io::TextureImportResult first = io::importImageAsTexture(png, xdb);
        QVERIFY2(first.ok, qPrintable(first.error));

        // The sidecar exists and the scan resolves it, up to date.
        std::error_code ec;
        QVERIFY(fs::exists(io::textureSidecarPath(io::toPath(xdb)), ec));
        std::vector<io::TextureSourceLink> links = io::scanTextureSources(root);
        QCOMPARE(links.size(), std::size_t(1));
        QVERIFY(links.at(0).sourceExists);
        QVERIFY(!links.at(0).changed);
        QCOMPARE(io::toQString(links.at(0).xdb.filename()),
                 QStringLiteral("Art.(UITexture).xdb"));

        // Age the descriptor (as if imported long ago) -> the source is newer.
        fs::last_write_time(io::toPath(xdb),
                            fs::last_write_time(io::toPath(xdb), ec) -
                                std::chrono::seconds(10), ec);
        links = io::scanTextureSources(root);
        QCOMPARE(links.size(), std::size_t(1));
        QVERIFY(links.at(0).changed);

        // Reimporting (what Tools ▸ Reimport Changed Textures runs) clears it.
        const io::TextureImportResult again = io::importImageAsTexture(
            io::toQString(links.at(0).source), io::toQString(links.at(0).xdb), links.at(0).type,
            links.at(0).mips);
        QVERIFY2(again.ok, qPrintable(again.error));
        links = io::scanTextureSources(root);
        QCOMPARE(links.size(), std::size_t(1));
        QVERIFY(!links.at(0).changed);
    }

    void missingSourceIsReportedNotChanged() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        const QString png = io::toQString(root / "gone.png");
        QImage img(4, 4, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QVERIFY(img.save(png, "PNG"));
        const QString xdb = io::toQString(root / "Gone.(UITexture).xdb");
        QVERIFY(io::importImageAsTexture(png, xdb).ok);
        std::error_code ec;
        fs::remove(io::toPath(png), ec);

        const std::vector<io::TextureSourceLink> links = io::scanTextureSources(root);
        QCOMPARE(links.size(), std::size_t(1));
        QVERIFY(!links.at(0).sourceExists);
        QVERIFY(!links.at(0).changed);
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestTextureSource)
#include "test_texture_source.moc"
