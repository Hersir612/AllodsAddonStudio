// Recovering a texture's geometry from a .bin with no descriptor
// (io/texture_probe.h): candidate enumeration, the container guards, a
// hermetic round trip through the editor's own importer, and -- when a client
// is present -- the accuracy floor over stock textures whose real descriptors
// are known.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <vector>
#include <zconf.h>

#include <zlib.h>

#include <QByteArray>
#include <QDirIterator>
#include <QDomDocument>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/texture_import.h"
#include "io/texture_probe.h"

using namespace aoui;

namespace {

// The container the game writes: two zlib magic bytes, then a deflate stream
// of [uint32 mipCount][uint32 payloadSize] + block data. A standard zlib
// stream starts with those same two bytes, so compress2 makes a faithful
// fixture (the loader raw-inflates from byte 2 and ignores the trailing
// checksum).
QByteArray allodsBin(const QByteArray& payload, std::uint32_t mipCount,
                     std::uint32_t declaredSize) {
    QByteArray raw;
    for (const std::uint32_t field : {mipCount, declaredSize})
        for (unsigned i = 0; i < 4u; ++i)
            raw.append(static_cast<char>((field >> (8u * i)) & 0xffu));
    raw += payload;

    uLongf bound = ::compressBound(static_cast<uLong>(raw.size()));
    QByteArray out(static_cast<qsizetype>(bound), Qt::Uninitialized);
    // reinterpret_cast: zlib takes Bytef* (unsigned char) where QByteArray stores
    // char -- byte-type aliasing at a C-API boundary, см. guideline-exceptions.md#14.
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
    ::compress2(reinterpret_cast<Bytef*>(out.data()), &bound,
                reinterpret_cast<const Bytef*>(raw.constData()), static_cast<uLong>(raw.size()),
                Z_DEFAULT_COMPRESSION);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    out.resize(static_cast<qsizetype>(bound));
    return out;
}

bool holds(const std::vector<io::TextureGuess>& guesses, int width, int height,
           const QString& type, std::size_t within) {
    for (const auto& g : guesses | std::views::take(within))
        if (g.width == width && g.height == height && g.type == type)
            return true;
    return false;
}

// A texture that behaves like authored art: smooth, but APERIODIC.
//
// The aperiodicity is the point. A plain left-to-right gradient re-read at
// half its width is still two smooth gradients side by side, so it cannot tell
// the right geometry from a wrong one -- and a fixture that cannot fail for
// the right reason cannot pass for one either. Value noise on a lattice whose
// period is coprime with every candidate width has no such symmetry: only the
// true width puts the neighbours back together.
QImage structuredImage(int width, int height) {
    constexpr int kLattice = 7; // coprime with 4 and with every power of two
    const auto corner = [](int i, int j, int channel) {
        std::uint32_t h = static_cast<std::uint32_t>(i) * 374761393u +
                          static_cast<std::uint32_t>(j) * 668265263u +
                          static_cast<std::uint32_t>(channel) * 2246822519u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        return static_cast<double>((h ^ (h >> 16u)) & 0xffu);
    };
    const auto sample = [&](int x, int y, int channel) {
        const int i = x / kLattice, j = y / kLattice;
        const double fx = static_cast<double>(x % kLattice) / kLattice;
        const double fy = static_cast<double>(y % kLattice) / kLattice;
        const double top = corner(i, j, channel) * (1 - fx) + corner(i + 1, j, channel) * fx;
        const double bottom =
            corner(i, j + 1, channel) * (1 - fx) + corner(i + 1, j + 1, channel) * fx;
        return static_cast<int>(top * (1 - fy) + bottom * fy);
    };
    QImage img(width, height, QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            img.setPixel(x, y,
                         qRgba(sample(x, y, 0), sample(x, y, 1), sample(x, y, 2),
                               128 + sample(x, y, 3) / 2));
    return img;
}

// The .bin the editor's own importer writes for `img` at `type`.
QByteArray importedBin(const QImage& img, const QString& type, const QTemporaryDir& tmp,
                       const QString& stem) {
    const QString png = tmp.filePath(stem + QStringLiteral(".png"));
    [&] { QVERIFY(img.save(png, "PNG")); }();
    const QString xdb = tmp.filePath(stem + QStringLiteral(".(UITexture).xdb"));
    const io::TextureImportResult res = io::importImageAsTexture(png, xdb, type);
    [&] { QVERIFY2(res.error.isEmpty(), qPrintable(res.error)); }();
    QFile f(tmp.filePath(stem + QStringLiteral(".(UITexture).bin")));
    [&] { QVERIFY(f.open(QIODevice::ReadOnly)); }();
    return f.readAll();
}

class TestTextureProbe : public QObject {
    Q_OBJECT

private slots:
    // The payload size alone pins the candidate set. 2048 bytes is the most
    // common stock size and admits exactly these nine shapes.
    void enumeratesOnlyPlausibleShapes() {
        const auto shapes = io::detail::enumerateCandidates(2048);
        QSet<QString> got;
        for (const auto& c : shapes)
            got.insert(QStringLiteral("%1x%2/%3").arg(c.width).arg(c.height).arg(c.bytesPerBlock));
        const QSet<QString> want{
            QStringLiteral("16x256/8"),  QStringLiteral("32x128/8"), QStringLiteral("64x64/8"),
            QStringLiteral("128x32/8"),  QStringLiteral("256x16/8"), QStringLiteral("16x128/16"),
            QStringLiteral("32x64/16"),  QStringLiteral("64x32/16"), QStringLiteral("128x16/16"),
        };
        QCOMPARE(got, want);

        // Aspects past the cap and degenerate one-block strips stay out.
        for (const auto& c : shapes) {
            QVERIFY(std::max(c.width, c.height) / std::min(c.width, c.height) <=
                    io::kMaxAspect);
            QCOMPARE_GE(std::min(c.width, c.height), 8);
        }
        // A size divisible by neither block size admits nothing.
        QVERIFY(io::detail::enumerateCandidates(2050).empty());
    }

    // The container guards: the probe must say "not mine" rather than guess.
    void refusesWhatIsNotASingleMipTexture() {
        const QByteArray blocks(2048, '\x40');
        // A .(Texture) mip chain -- first header word is the mip count.
        QVERIFY(!io::inflateTexturePayload(allodsBin(blocks, 5, 2048)).has_value());
        // A header that disagrees with what actually inflated.
        QVERIFY(!io::inflateTexturePayload(allodsBin(blocks, 0, 4096)).has_value());
        // Not a zlib container at all.
        QVERIFY(!io::inflateTexturePayload(QByteArray(512, '\x11')).has_value());
        QVERIFY(!io::inflateTexturePayload(QByteArray()).has_value());
        // And the well-formed one is accepted, so the guards are not vacuous.
        const auto payload = io::inflateTexturePayload(allodsBin(blocks, 0, 2048));
        QVERIFY(payload.has_value());
        QCOMPARE(payload->size(), blocks.size());
    }

    // Hermetic accuracy: encode known geometries with the editor's own
    // importer, then recover them.
    void recoversGeometryOfGeneratedTextures() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        struct Case {
            int width, height;
            const char* type;
        };
        const std::array<Case, 6> cases{{
            {.width = 64, .height = 64, .type = "DXT1"},
            {.width = 128, .height = 32, .type = "DXT1"},
            {.width = 256, .height = 256, .type = "DXT1"},
            {.width = 64, .height = 64, .type = "DXT5"},
            {.width = 128, .height = 32, .type = "DXT5"},
            {.width = 32, .height = 128, .type = "DXT5"},
        }};
        int topOne = 0;
        for (const Case& c : cases) {
            const QString type = QString::fromLatin1(c.type);
            const QString stem =
                QStringLiteral("t%1x%2%3").arg(c.width).arg(c.height).arg(type);
            const auto guesses =
                io::probeTextureGeometry(importedBin(structuredImage(c.width, c.height), type,
                                                         tmp, stem));
            QVERIFY2(!guesses.empty(), qPrintable(stem));
            QVERIFY2(holds(guesses, c.width, c.height, type, 3), qPrintable(stem));
            if (holds(guesses, c.width, c.height, type, 1))
                ++topOne;
            else
                qInfo("no top-1 for %s: got %dx%d %s", qPrintable(stem), guesses.front().width,
                      guesses.front().height, qPrintable(guesses.front().type));
        }
        // Structured art is exactly the case the scores are built for.
        QCOMPARE(topOne, int(std::size(cases)));
    }

    // The regression that matters: the real thing, against real descriptors.
    // Skipped where no client is installed, so CI stays green.
    void stockCorpusAccuracy() {
        const QByteArray root = qgetenv("AOUI_TEXTURE_CORPUS");
        if (root.isEmpty())
            QSKIP("set AOUI_TEXTURE_CORPUS to a tree of stock .(UITexture).xdb/.bin pairs "
                  "(e.g. <client>/data/Mods)");

        // Measured 0.873 / 0.984 over the 765 pairs under <client>/data/Mods.
        // The floors leave room for benign scoring tweaks but catch a real
        // regression -- collapsing the fusion back to one score measures 0.82.
        constexpr double kTop1Floor = 0.85;
        constexpr double kTop3Floor = 0.95;
        constexpr int kMinSample = 400;

        int total = 0, top1 = 0, top3 = 0;
        QDirIterator it(QString::fromLocal8Bit(root), {QStringLiteral("*.(UITexture).xdb")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString xdbPath = it.next();
            QFile xdb(xdbPath);
            if (!xdb.open(QIODevice::ReadOnly))
                continue;
            QDomDocument doc;
            if (!doc.setContent(&xdb))
                continue;
            const QDomElement e = doc.documentElement();
            const int width = e.firstChildElement(QStringLiteral("width")).text().toInt();
            const int height = e.firstChildElement(QStringLiteral("height")).text().toInt();
            const QString type = e.firstChildElement(QStringLiteral("type")).text();
            if (width <= 0 || height <= 0 || type.isEmpty())
                continue;

            QString binPath = xdbPath;
            binPath.chop(4);
            binPath += QStringLiteral(".bin");
            QFile bin(io::toQString(io::resolveCaseInsensitive(io::toPath(binPath))));
            if (!bin.open(QIODevice::ReadOnly))
                continue;
            const auto guesses = io::probeTextureGeometry(bin.readAll());
            if (guesses.empty())
                continue; // a mip chain or a shape the size does not admit

            // DXT3 and DXT5 are the same size and indistinguishable from
            // pixels, so compare on bytes-per-block, not on the spelling.
            const bool wantsEightByteBlocks = type == QLatin1String("DXT1");
            const auto matches = [&](const io::TextureGuess& g) {
                return g.width == width && g.height == height &&
                       (g.type == QLatin1String("DXT1")) == wantsEightByteBlocks;
            };
            ++total;
            if (matches(guesses.front()))
                ++top1;
            for (const auto& g : guesses | std::views::take(3))
                if (matches(g)) {
                    ++top3;
                    break;
                }
        }
        if (total < kMinSample)
            QSKIP(qPrintable(QStringLiteral("corpus too small to measure: %1 pairs").arg(total)));

        const double rate1 = static_cast<double>(top1) / static_cast<double>(total);
        const double rate3 = static_cast<double>(top3) / static_cast<double>(total);
        qInfo("texture probe over %d stock pairs: top-1 %.1f%%, top-3 %.1f%%", total,
              100.0 * rate1, 100.0 * rate3);
        QVERIFY2(rate1 >= kTop1Floor,
                 qPrintable(QStringLiteral("top-1 %1 below floor %2").arg(rate1).arg(kTop1Floor)));
        QVERIFY2(rate3 >= kTop3Floor,
                 qPrintable(QStringLiteral("top-3 %1 below floor %2").arg(rate3).arg(kTop3Floor)));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestTextureProbe)
#include "test_texture_probe.moc"
