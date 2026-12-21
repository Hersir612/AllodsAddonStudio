// The pak reader (io/pak.h): a game .pak is a plain zip, so this drives the
// central-directory parser over both storage methods the client uses (its
// resource paks store, its addon paks deflate), and over the malformed inputs
// a 17 GB shelf of untrusted archives will eventually hand it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <utility>

#include <QByteArray>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "io/archive_write.h"
#include "io/client_database.h"
#include "io/pak.h"
#include "io/pak_index.h"
#include "support/zip_builder.h"

namespace fs = std::filesystem;
using namespace aoui;

namespace {

using testsupport::ZipBuilder;

fs::path writeFile(const fs::path& p, const QByteArray& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    QFile f(io::toQString(p));
    [&] { QVERIFY(f.open(QIODevice::WriteOnly)); }();
    [&] { QCOMPARE(f.write(bytes), bytes.size()); }();
    return p;
}

class TestPak : public QObject {
    Q_OBJECT

private slots:
    // The two storage methods the client actually ships, read back byte-exact.
    void readsStoredAndDeflatedEntries() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QByteArray icon(2048, '\x7f');
        const QByteArray script = QByteArray("-- hello\n").repeated(200);

        ZipBuilder zb;
        zb.addStored("Interface/Icons/Thing.(UITexture).bin", icon);
        zb.addDeflated("Mods/Addons/Demo/Scripts/main.lua", script);
        const fs::path pak = writeFile(io::toPath(tmp.path()) / "Test.pak", zb.finish());

        const auto opened = io::PakArchive::open(pak);
        QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
        QCOMPARE(opened->entries().size(), std::size_t(2));

        const auto* stored = opened->find("Interface/Icons/Thing.(UITexture).bin");
        QVERIFY(stored != nullptr);
        QCOMPARE(stored->method, io::PakArchive::Method::Stored);
        QCOMPARE(stored->uncompressedSize, std::uint64_t(icon.size()));
        const auto storedBytes = opened->read(*stored);
        QVERIFY2(storedBytes.has_value(), qPrintable(storedBytes ? QString() : storedBytes.error()));
        QCOMPARE(*storedBytes, icon);

        const auto* deflated = opened->find("Mods/Addons/Demo/Scripts/main.lua");
        QVERIFY(deflated != nullptr);
        QCOMPARE(deflated->method, io::PakArchive::Method::Deflated);
        QCOMPARE_LT(deflated->compressedSize, deflated->uncompressedSize);
        const auto deflatedBytes = opened->read(*deflated);
        QVERIFY2(deflatedBytes.has_value(),
                 qPrintable(deflatedBytes ? QString() : deflatedBytes.error()));
        QCOMPARE(*deflatedBytes, script);
    }

    void coldClientDatabaseReadsCommittedEntry() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        const auto bytes = QByteArray("client database").repeated(20000);
        // pack.bin wraps the data in zlib without Qt's size prefix.
        ZipBuilder zip;
        zip.addStored("Bin/pack.bin", qCompress(bytes).sliced(sizeof(quint32)));
        const auto pak = io::PakArchive::open(writeFile(root / "Base.pak", zip.finish()));
        QVERIFY(pak);
        const auto* entry = pak->find("Bin/pack.bin");
        QVERIFY(entry);
        const auto target = root / "database";
        const auto result = io::client::inflateDatabase(*pak, *entry, target);
        QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error()));
        QFile data(io::toQString(target));
        QVERIFY(data.open(QIODevice::ReadOnly));
        QCOMPARE(data.readAll(), bytes);
    }

    // Hrefs are Windows-authored: they disagree with the archive on case and
    // on separators, and sometimes carry the leading slash of an ingame name.
    void findIsCaseAndSeparatorInsensitive() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        ZipBuilder zb;
        zb.addStored("Interface/Common/Buttons/Close.(UITexture).bin", QByteArray(512, 'x'));
        const fs::path pak = writeFile(io::toPath(tmp.path()) / "Case.pak", zb.finish());
        const auto opened = io::PakArchive::open(pak);
        QVERIFY(opened.has_value());

        QVERIFY(opened->find("interface/common/buttons/close.(uitexture).bin") != nullptr);
        QVERIFY(opened->find("Interface\\Common\\Buttons\\Close.(UITexture).bin") != nullptr);
        QVERIFY(opened->find("/Interface/Common/Buttons/Close.(UITexture).bin") != nullptr);
        QVERIFY(opened->find("Interface/Common/Buttons/Missing.bin") == nullptr);
    }

    // What libarchive writes must be readable here too: the addon-export zip
    // and an addon .pak are the same container.
    void readsWhatTheExporterWrote() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        const QByteArray desc("<?xml version=\"1.0\"?><UIAddon/>\n");
        writeFile(root / "src" / "AddonDesc.(UIAddon).xdb", desc);

        const io::ZipEntry entry{.source = root / "src" / "AddonDesc.(UIAddon).xdb",
                                 .entryName = "Mods/Addons/Demo/AddonDesc.(UIAddon).xdb"};
        const fs::path pak = root / "Demo.pak";
        const auto written = io::writeZipArchive(pak, std::span{&entry, 1});
        QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));

        const auto opened = io::PakArchive::open(pak);
        QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
        const auto* found = opened->find("Mods/Addons/Demo/AddonDesc.(UIAddon).xdb");
        QVERIFY(found != nullptr);
        const auto bytes = opened->read(*found);
        QVERIFY2(bytes.has_value(), qPrintable(bytes ? QString() : bytes.error()));
        QCOMPARE(*bytes, desc);
    }

    // extractTo streams instead of buffering; it must still produce exactly
    // what read() does, for both methods.
    void extractToMatchesRead() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        QByteArray blob;
        for (int i = 0; i < 300000; ++i)
            blob.append(static_cast<char>(i * 7));

        // A stream that compresses well can hand zlib its last input byte
        // while output is still owed; one byte past the 64 KiB streaming
        // chunk was enough for extractTo to call such an entry truncated.
        const QByteArray zeros(qsizetype{64} * 1024 + 1, '\0');

        ZipBuilder zb;
        zb.addStored("raw.bin", blob);
        zb.addDeflated("packed.bin", blob);
        zb.addDeflated("zeros.bin", zeros);
        const fs::path pak = writeFile(root / "Stream.pak", zb.finish());
        const auto opened = io::PakArchive::open(pak);
        QVERIFY(opened.has_value());

        for (const auto& [name, want] : {std::pair{"raw.bin", blob}, std::pair{"packed.bin", blob},
                                         std::pair{"zeros.bin", zeros}}) {
            const auto* e = opened->find(name);
            QVERIFY(e != nullptr);
            const fs::path out = root / "out" / name;
            const auto res = opened->extractTo(*e, out);
            QVERIFY2(res.has_value(), qPrintable(res ? QString() : res.error()));
            QFile f(io::toQString(out));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), want);
            const auto read = opened->read(*e);
            QVERIFY(read.has_value());
            QCOMPARE(*read, want);
        }
    }

    // Untrusted input: none of these may be parsed as data.
    void refusesMalformedArchives() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());

        QVERIFY(!io::PakArchive::open(root / "does-not-exist.pak").has_value());
        QVERIFY(!io::PakArchive::open(writeFile(root / "tiny.pak", QByteArray("PK"))).has_value());
        QVERIFY(!io::PakArchive::open(writeFile(root / "junk.pak", QByteArray(4096, '\x11')))
                     .has_value());

        ZipBuilder zb;
        zb.addStored("a.bin", QByteArray(64, 'a'));
        // A directory that claims more entries than it holds.
        QVERIFY(!io::PakArchive::open(writeFile(root / "overcount.pak", zb.finish(5)))
                     .has_value());
        // A directory that claims to live past the end of the file.
        QVERIFY(!io::PakArchive::open(
                     writeFile(root / "faroff.pak", zb.finish(-1, qint64{16} * 1024 * 1024)))
                     .has_value());
        // A file cut off mid-directory.
        const QByteArray full = zb.finish();
        QVERIFY(!io::PakArchive::open(writeFile(root / "cut.pak", full.first(full.size() - 30)))
                     .has_value());
    }

    // A stored entry whose payload cannot fit in the file is a lie about
    // offsets, and must be caught while reading the directory.
    void refusesEntryPointingOutsideTheFile() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        ZipBuilder zb;
        zb.addStored("a.bin", QByteArray(64, 'a'));
        QByteArray bytes = zb.finish();
        // The central header's compressed-size field: past the local header,
        // the fixed 46-byte central record starts at the directory offset.
        const qsizetype cdAt = bytes.size() - 22 - (46 + 5);
        const std::uint32_t huge = 0x00ff'0000;
        std::array<char, 4> le{};
        for (std::size_t i = 0; i < le.size(); ++i)
            le.at(i) = static_cast<char>((huge >> (8u * i)) & 0xffu);
        bytes.replace(cdAt + 20, 4, le.data(), static_cast<qsizetype>(le.size()));
        const fs::path pak = writeFile(io::toPath(tmp.path()) / "liar.pak", bytes);
        QVERIFY(!io::PakArchive::open(pak).has_value());
    }

    // read() is the in-memory door and refuses to be a decompression bomb;
    // the streaming door stays open for the genuinely huge entries.
    void readRefusesOversizedEntries() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        ZipBuilder zb;
        zb.addDeflated("small.bin", QByteArray(16, 'q'));
        QByteArray bytes = zb.finish();
        const qsizetype cdAt = bytes.size() - 22 - (46 + 9);
        const auto claimed = static_cast<std::uint32_t>(io::PakArchive::kMaxInMemoryEntry + 1);
        std::array<char, 4> le{};
        for (std::size_t i = 0; i < le.size(); ++i)
            le.at(i) = static_cast<char>((claimed >> (8u * i)) & 0xffu);
        bytes.replace(cdAt + 24, 4, le.data(), static_cast<qsizetype>(le.size()));
        const fs::path pak = writeFile(io::toPath(tmp.path()) / "bomb.pak", bytes);

        const auto opened = io::PakArchive::open(pak);
        QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
        const auto* e = opened->find("small.bin");
        QVERIFY(e != nullptr);
        QVERIFY(!opened->read(*e).has_value());
        // And the entry does not inflate to what it promised, so streaming it
        // out fails too rather than writing a short file and calling it done.
        QVERIFY(!opened->extractTo(*e, io::toPath(tmp.path()) / "out.bin").has_value());
    }

    // The index is what the browser is: one table over a folder of paks,
    // ordered once and then sliced by folder or scanned by search.
    void indexesAFolderOfPaks() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path packs = io::toPath(tmp.path()) / "Packs";

        ZipBuilder a;
        a.addStored("Interface/Icons/Alpha.(UITexture).bin", QByteArray(512, 'a'));
        a.addStored("Interface/Icons/Beta.(UITexture).bin", QByteArray(512, 'b'));
        a.addStored("Interface/Common/Close.(UITexture).bin", QByteArray(512, 'c'));
        a.addStored("Bin/", QByteArray()); // a folder marker, as Texts_x64.pak has
        writeFile(packs / "Interface.Mini.pak", a.finish());

        ZipBuilder b;
        b.addDeflated("Client/Sounds/Alpha.bsb", QByteArray(300, 's'));
        writeFile(packs / "Client.Mini.pak", b.finish());

        const auto partial = io::PakIndex::build(packs, [](int done, int, const fs::path&) {
            return done ? io::PakIndex::Step::Abort : io::PakIndex::Step::Continue;
        });
        QVERIFY(partial.empty());
        const io::PakIndex index = io::PakIndex::build(packs);
        QCOMPARE(index.paks().size(), std::size_t(2));
        QCOMPARE(index.entries().size(), std::size_t(4)); // the folder marker is not an entry
        QVERIFY(index.skipped().empty());

        // Exact lookup tolerates the spellings hrefs come in.
        const auto* alpha = index.find("/Interface\\Icons\\Alpha.(UITexture).BIN");
        QVERIFY(alpha != nullptr);
        QCOMPARE(QByteArray(index.nameOf(*alpha).data(), qsizetype(index.nameOf(*alpha).size())),
                 QByteArray("Interface/Icons/Alpha.(UITexture).bin"));
        QCOMPARE(alpha->uncompressedSize, std::uint64_t(512));
        QVERIFY(index.find("Interface/Icons/Nope.bin") == nullptr);

        // One folder's children are a contiguous slice of the order.
        const auto [begin, end] = index.folderRange("Interface/Icons/");
        QCOMPARE(end - begin, std::size_t(2));
        for (std::size_t i = begin; i < end; ++i)
            QVERIFY(
                io::toQString(io::utf8ToPath(index.nameOf(index.entries().at(index.order().at(i)))))
                    .startsWith(QStringLiteral("Interface/Icons/")));

        // Search prefers a hit in the file name over one in the folders.
        const auto hits = index.search("alpha", 10);
        QCOMPARE(hits.size(), std::size_t(2));
        QVERIFY(hits.at(0).inNamePart);
        QVERIFY(hits.at(1).inNamePart);
        QCOMPARE_EQ(index.search("interface", 10).size(), 3);
        QVERIFY(!index.search("interface", 10).front().inNamePart);
        QCOMPARE(index.search("a", 1).size(), std::size_t(1)); // the cap holds
    }

    // The cache exists to make a cold start instant; it must never hand back
    // a description of a folder that has since changed.
    void indexCacheRoundTripsAndInvalidates() {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const fs::path root = io::toPath(tmp.path());
        const fs::path packs = root / "Packs";
        const fs::path cache = root / "cache" / "pak-index.bin";

        ZipBuilder a;
        a.addStored("Interface/Icons/Alpha.(UITexture).bin", QByteArray(512, 'a'));
        writeFile(packs / "One.pak", a.finish());

        const io::PakIndex built = io::PakIndex::build(packs);
        QVERIFY(built.save(cache));
        const auto reloaded = io::PakIndex::load(cache, packs);
        QVERIFY(reloaded.has_value());
        QCOMPARE(reloaded->entries().size(), built.entries().size());
        QVERIFY(reloaded->find("Interface/Icons/Alpha.(UITexture).bin") != nullptr);

        // A second pak appears: the cache no longer describes the folder.
        ZipBuilder b;
        b.addStored("Interface/Icons/Beta.(UITexture).bin", QByteArray(512, 'b'));
        writeFile(packs / "Two.pak", b.finish());
        QVERIFY(!io::PakIndex::load(cache, packs).has_value());

        // And a truncated cache is refused rather than read out of bounds.
        QFile f(io::toQString(cache));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray whole = f.readAll();
        f.close();
        writeFile(cache, whole.first(whole.size() / 2));
        QVERIFY(!io::PakIndex::load(cache, packs).has_value());
    }

    // Opt-in: the real 17 GB shelf. Skipped where no client is installed.
    void indexesTheRealClient() {
        const QByteArray dir = qgetenv("AOUI_PAK_DIR");
        if (dir.isEmpty())
            QSKIP("set AOUI_PAK_DIR to the client's data/Packs folder");
        const io::PakIndex index = io::PakIndex::build(io::toPath(QString::fromLocal8Bit(dir)));
        qInfo("indexed %zu paks, %zu entries, %zu skipped", index.paks().size(),
              index.entries().size(), index.skipped().size());
        QCOMPARE_GT(index.paks().size(), 100);
        QCOMPARE_GT(index.entries().size(), 100000);
        QVERIFY(index.skipped().empty());

        const auto* close = index.find("Interface/Common/Buttons/Cross/CloseNormal.(UITexture).bin");
        QVERIFY(close != nullptr);
        const auto pak = io::PakArchive::open(index.paks().at(close->pak).path);
        QVERIFY(pak.has_value());
        const auto* entry = pak->find(index.nameOf(*close));
        QVERIFY(entry != nullptr);
        const auto bytes = pak->read(*entry);
        QVERIFY2(bytes.has_value(), qPrintable(bytes ? QString() : bytes.error()));
        QCOMPARE(std::uint64_t(bytes->size()), close->uncompressedSize);
    }

    void rejectsEscapingNames() {
        QVERIFY(io::isSafeEntryName("Mods/Addons/Demo/AddonDesc.(UIAddon).xdb"));
        QVERIFY(io::isSafeEntryName("a.bin"));
        QVERIFY(!io::isSafeEntryName(""));
        QVERIFY(!io::isSafeEntryName("/etc/passwd"));
        QVERIFY(!io::isSafeEntryName("C:\\Windows\\system32"));
        QVERIFY(!io::isSafeEntryName("../outside"));
        QVERIFY(!io::isSafeEntryName("a/../../outside"));
        QVERIFY(!io::isSafeEntryName(".."));
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestPak)
#include "test_pak.moc"
