// Paks as the layer of last resort for in-game hrefs (io/pak_resources.h).
//
// Most "/Mods/..." names an addon uses are loose files and already resolve.
// "/Interface/..." names are not: the client keeps that half of its interface
// inside .pak archives, and those archives hold no descriptors at all. So this
// drives the whole reconstruction -- entry to file, and a texture's stripped
// .(UITexture).xdb and its wrapper back into existence around geometry
// recovered from the pixels -- and checks that what comes out actually loads.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <system_error>
#include <utility>

#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/archive_write.h"
#include "io/game_resources.h"
#include "io/game_texture_source.h"
#include "io/pak.h"
#include "io/pak_index.h"
#include "io/pak_resources.h"
#include "io/project.h"
#include "io/texture_dims.h"
#include "io/texture_import.h"
#include "io/texture_loader.h"
#include "model/textures.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

// Aperiodic art: the geometry probe reads structure, and a gradient is
// symmetric under halving the width. Same fixture reasoning as the probe test.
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
                const double bot = corner(i, j + 1, ch) * (1 - fx) + corner(i + 1, j + 1, ch) * fx;
                rgba.at(c) = static_cast<int>(top * (1 - fy) + bot * fy);
            }
            img.setPixel(x, y, qRgba(rgba.at(0), rgba.at(1), rgba.at(2), 128 + rgba.at(3) / 2));
        }
    return img;
}

class TestPakResources : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_tmp;
    std::shared_ptr<const io::PakIndex> m_index;
    fs::path m_cache;

private slots:
    // A client-shaped pak: one texture, under /Interface, with no descriptor
    // beside it -- exactly what data/Packs holds.
    void initTestCase() {
        QVERIFY(m_tmp.isValid());
        const fs::path root = io::toPath(m_tmp.path());
        m_cache = root / "cache";

        const QString png = m_tmp.filePath(QStringLiteral("Transparent.png"));
        QVERIFY(noisyImage(64, 64).save(png, "PNG"));
        const io::TextureImportResult imported = io::importImageAsTexture(
            png, m_tmp.filePath(QStringLiteral("Transparent.(UITexture).xdb")),
            QStringLiteral("DXT1"));
        QVERIFY2(imported.error.isEmpty(), qPrintable(imported.error));

        const io::ZipEntry entry{
            .source = io::toPath(imported.binPath),
            .entryName = "Interface/Common/Buttons/Unislot/Transparent.(UITexture).bin"};
        const fs::path packs = root / "Packs";
        std::error_code ec;
        fs::create_directories(packs, ec);
        const auto written =
            io::writeZipArchive(packs / "Interface.Mini.pak", std::span{&entry, 1});
        QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
        m_index = std::make_shared<const io::PakIndex>(io::PakIndex::build(packs));
        QCOMPARE(m_index->entries().size(), std::size_t(1));
    }

    void interleavedTextureChoicesSurvive() {
        const auto path = m_cache / "interleaved.json";
        const io::TextureDims choice{.width = 64,
                                     .height = 64,
                                     .type = QStringLiteral("DXT1"),
                                     .from = io::TextureDims::From::User};
        const io::TextureDims guess{.width = 128, .height = 32, .type = QStringLiteral("DXT1")};
        {
            io::TextureDimsCache browser(path);
            io::TextureDimsCache resolver(path);
            QVERIFY(!resolver.get("shared"));
            browser.put("shared", choice);
            browser.save();
            resolver.put("shared", guess); // a late result of the probe
            resolver.put("other", guess);
            resolver.save();
            QVERIFY(browser.get("other").has_value());
            const auto shared = resolver.get("shared");
            QVERIFY(shared.has_value());
            QCOMPARE(shared->width, choice.width);
            QCOMPARE(shared->from, io::TextureDims::From::User);
        }
        // Both views have closed. Check what actually reached the file.
        const io::TextureDimsCache reopened(path);
        const auto saved = reopened.get("shared");
        QVERIFY(saved.has_value());
        QCOMPARE(saved->width, choice.width);
        QCOMPARE(saved->from, io::TextureDims::From::User);
        QVERIFY(reopened.get("other").has_value());
    }

    void badChecksumLeavesThePreviousFileIntact() {
        const auto pak =
            io::PakArchive::open(io::toPath(m_tmp.path()) / "Packs" / "Interface.Mini.pak");
        QVERIFY(pak.has_value());
        QVERIFY(!pak->entries().empty());
        auto bad = pak->entries().front();
        bad.crc32 ^= 1U;
        const auto target = io::toPath(m_tmp.path()) / "unchanged.bin";
        const QByteArray original = QByteArrayLiteral("old");
        QString error;
        QVERIFY(io::writeBytes(io::toQString(target), original, error));
        QVERIFY(!pak->extractTo(bad, target));
        QFile file(io::toQString(target));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }

    // The entry itself: an href naming the .bin gets a real file back.
    void materializesAnEntryAsAFile() {
        io::GameResources resources{io::toPath(m_tmp.path()) / "no-such-data"};
        resources.setFallback(std::make_shared<const io::PakResources>(m_index, m_cache));

        // Nothing on disk answers this, so without the layer it is NotFound.
        const io::GameResources bare{io::toPath(m_tmp.path()) / "no-such-data"};
        QVERIFY(!bare.resolve("/Interface/Common/Buttons/Unislot/Transparent.(UITexture).bin")
                     .has_value());

        const auto made =
            resources.resolve("/Interface/Common/Buttons/Unislot/Transparent.(UITexture).bin");
        QVERIFY(made.has_value());
        std::error_code ec;
        QVERIFY(fs::exists(*made, ec));
        QCOMPARE_GT(fs::file_size(*made, ec), 0);
    }

    // The descriptor the resource compiler stripped, rebuilt around a
    // geometry recovered from the pixels -- and it has to load and decode.
    void synthesizesTheStrippedDescriptor() {
        io::GameResources resources{io::toPath(m_tmp.path()) / "no-such-data"};
        resources.setFallback(std::make_shared<const io::PakResources>(m_index, m_cache));

        const auto made =
            resources.resolve("/Interface/Common/Buttons/Unislot/Transparent.(UITexture).xdb");
        QVERIFY(made.has_value());

        io::Project project{made->parent_path()};
        const auto* loaded = dynamic_cast<model::UITexture*>(project.load(*made));
        QVERIFY(loaded != nullptr);
        QCOMPARE(loaded->width.value_or(0), 64);
        QCOMPARE(loaded->height.value_or(0), 64);
        QCOMPARE(QString::fromStdString(loaded->type), QStringLiteral("DXT1"));

        // The .bin it points at came out beside it, and the pair decodes.
        const fs::path bin =
            made->parent_path() / io::utf8ToPath(loaded->binaryFile);
        QFile f(io::toQString(bin));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto image = io::decodeAllodsTexture(f.readAll(), 64, 64, 0, 0,
                                                       QStringLiteral("DXT1"));
        QVERIFY(image.has_value());
        QCOMPARE(image->width(), 64);
        QCOMPARE(image->height(), 64);
    }

    // A wrapper type resolves too -- that is the spelling real addons use.
    void synthesizesTheWrapperType() {
        io::GameResources resources{io::toPath(m_tmp.path()) / "no-such-data"};
        resources.setFallback(std::make_shared<const io::PakResources>(m_index, m_cache));

        const auto made = resources.resolve(
            "/Interface/Common/Buttons/Unislot/Transparent.(UITextureElement).xdb");
        QVERIFY(made.has_value());
        io::Project project{made->parent_path()};
        const auto* loaded = dynamic_cast<model::UITextureElement*>(project.load(*made));
        QVERIFY(loaded != nullptr);
        QVERIFY(dynamic_cast<model::UITexture*>(loaded->singleTexture.target) != nullptr);
    }

    // What the layer must NOT do: invent a descriptor for something that is
    // not a texture, or answer for an entry no pak holds.
    void staysSilentOnWhatItCannotAnswer() {
        io::GameResources resources{io::toPath(m_tmp.path()) / "no-such-data"};
        resources.setFallback(std::make_shared<const io::PakResources>(m_index, m_cache));

        QVERIFY(!resources
                     .resolve("/Interface/Common/Buttons/Unislot/Transparent.(WidgetButton).xdb")
                     .has_value());
        QVERIFY(!resources.resolve("/Interface/Nothing/Here.(UITexture).xdb").has_value());
        QVERIFY(!resources.resolve("/Mods/SampleCommon/Button/Missing.xdb").has_value());
        // And an escaping name is still refused before the layer ever sees it.
        QVERIFY(!resources.resolve("/../outside.xdb").has_value());
    }

    // What the emulator asks for a game icon: an href in, a loaded UITexture
    // out -- the picture itself, the item that wraps it, or nothing for a
    // name that is not a texture, not in-game, or not there. The same href
    // twice is the same picture, because the run's values point at it.
    void aGameTextureSourceHandsOutThePicture() {
        io::GameResources resources{io::toPath(m_tmp.path()) / "no-such-data"};
        resources.setFallback(std::make_shared<const io::PakResources>(m_index, m_cache));
        io::GameTextureSource source{std::move(resources)};

        const model::UITexture* const picture =
            source.find("/Interface/Common/Buttons/Unislot/Transparent.(UITexture).xdb");
        QVERIFY(picture != nullptr);
        QCOMPARE(picture->width.value_or(0), 64);
        QVERIFY(picture->isIngame);
        QCOMPARE(source.find("/Interface/Common/Buttons/Unislot/Transparent.(UITexture).xdb"),
                 picture);
        QCOMPARE(source.find("/Interface/Common/Buttons/Unislot/Transparent.(UISingleTexture).xdb"),
                 picture);

        QCOMPARE(source.find("/Interface/Nothing/Here.(UITexture).xdb"), nullptr);
        QCOMPARE(source.find("Interface/Common/Buttons/Unislot/Transparent.(UITexture).xdb"),
                 nullptr); // not an in-game name
        QCOMPARE(source.find("/../outside.(UITexture).xdb"), nullptr);
        QCOMPARE(source.find(""), nullptr);
    }

    // Opt-in: every icon the emulator's worlds name is in the real client. A
    // typo in a fixture's href is otherwise silent -- the icon just stays
    // white -- so it is checked against the shelf itself.
    void everyIconTheWorldsNameIsInTheClient() {
        const QByteArray dir = qgetenv("AOUI_PAK_DIR");
        if (dir.isEmpty())
            QSKIP("set AOUI_PAK_DIR to the client's data/Packs folder");
        const io::PakIndex index = io::PakIndex::build(io::toPath(QString::fromLocal8Bit(dir)));

        QStringList refs;
        const auto collect = [&refs](this const auto& self, const QJsonValue& value) -> void {
            if (value.isArray()) {
                for (const QJsonValue one : value.toArray())
                    self(one);
            } else if (value.isObject()) {
                const QJsonObject object = value.toObject();
                for (auto it = object.begin(); it != object.end(); ++it) {
                    if (it.key() == QStringLiteral("imageRef"))
                        refs << it.value().toString();
                    else
                        self(it.value());
                }
            }
        };
        for (const QString& name :
             {QStringLiteral("world_default.json"), QStringLiteral("world_raid.json")}) {
            QFile file(QStringLiteral(AOUI_EMU_WORLDS_DIR "/") + name);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
            collect(QJsonDocument::fromJson(file.readAll()).object());
        }
        QCOMPARE_GT(refs.size(), 50);

        QStringList missing;
        for (const QString& ref : std::as_const(refs)) {
            // "/Interface/X.(UITexture).xdb" is served from the pak entry
            // "Interface/X.(UITexture).bin": the descriptor is rebuilt.
            QString entry = ref.mid(1);
            entry.replace(QStringLiteral(".(UITexture).xdb"), QStringLiteral(".(UITexture).bin"));
            if (!ref.startsWith(QLatin1Char('/')) || index.find(entry.toStdString()) == nullptr)
                missing << ref;
        }
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join(QLatin1Char('\n'))));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestPakResources)
#include "test_pak_resources.moc"
