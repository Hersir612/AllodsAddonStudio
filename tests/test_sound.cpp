// Sound-bank converter round-trips: audio decode -> (resample/downmix) ->
// Vorbis/MP3 encode -> FSB5 (PCM16 + MPEG + Vorbis) -> bsb zlib container ->
// read back -> decode. Mostly in-memory; the Vorbis game-compatibility tests
// use the real game bank fixture tests/data/mbm.bsb.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <ranges>
#include <vector>

#include <span>
#include <QtTest/QtTest>
#include <QTemporaryDir>

#include <vorbis/codec.h>
#include <ogg/ogg.h>
#include <vorbis/vorbisenc.h>

#include "io/audio_decode.h"
#include "io/bank_reader.h"
#include "io/fev.h"
#include "io/fmod_headers.h"
#include "io/fsb5.h"
#include "io/mp3_encode.h"
#include "io/sound_container.h"
#include "io/sound_import.h"
#include "io/vorbis_encode.h"

using namespace aoui::io;

namespace {

// Build a minimal 16-bit PCM WAV file in memory.
QByteArray makeWav(const std::vector<std::int16_t>& pcm, int rate, int channels) {
    QByteArray b;
    const auto u32 = [&](std::uint32_t x) {
        for (unsigned i = 0; i < 4u; ++i) b.append(static_cast<char>(x >> (8u * i)));
    };
    const auto u16 = [&](std::uint16_t x) {
        for (unsigned i = 0; i < 2u; ++i) b.append(static_cast<char>(x >> (8u * i)));
    };
    const auto dataBytes = static_cast<std::uint32_t>(pcm.size() * 2);
    b.append("RIFF"); u32(36 + dataBytes); b.append("WAVE");
    b.append("fmt "); u32(16); u16(1); u16(static_cast<std::uint16_t>(channels));
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate * channels * 2));
    u16(static_cast<std::uint16_t>(channels * 2)); u16(16);
    b.append("data"); u32(dataBytes);
    // Байтовое алиасинг: PCM-семплы уходят в QByteArray как байты,
    // см. guideline-exceptions.md#14.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    b.append(reinterpret_cast<const char*>(pcm.data()), static_cast<int>(dataBytes));
    return b;
}

std::vector<std::int16_t> sine(int frames, int ch, double freq, int rate, double amp = 18000) {
    std::vector<std::int16_t> p(static_cast<std::size_t>(frames) * static_cast<std::size_t>(ch));
    // One value per frame, repeated over the channels — write through the
    // iterator instead of computing a flat index.
    auto out = p.begin();
    for (int i = 0; i < frames; ++i) {
        const auto v =
            static_cast<std::int16_t>(std::sin(2 * std::numbers::pi * freq * i / rate) * amp);
        out = std::fill_n(out, ch, v);
    }
    return p;
}

// Pearson-style correlation over the overlapping prefix of the two windows.
double correlate(std::span<const std::int16_t> a, std::span<const std::int16_t> b) {
    double num = 0, da = 0, db = 0;
    for (const auto [x, y] : std::views::zip(a, b)) {
        num += static_cast<double>(x) * y;
        da += static_cast<double>(x) * x;
        db += static_cast<double>(y) * y;
    }
    return num / (std::sqrt(da * db) + 1e-9);
}

class TestSound : public QObject {
    Q_OBJECT
private slots:
    void decodeWav();
    void resampleAndDownmix();
    void pcm16BankRoundTrip();
    void mpegBankRoundTrip();
    void vorbisKnownSetupCrc();
    void vorbisBankRoundTrip();
    void vorbisSeekTable();
    void vorbisRealGameBank();
    void bsbContainerRoundTrip();
    void fevByteExactProj1();
    void endToEndBank();
    void addingToABankKeepsWhatItHeld();
    void addingTheSameNameReplacesTheSample();
    void anExistingBankKeepsItsCodec();
    void aFailedAddLeavesTheBankAlone();
    void aForeignBankIsLeftAlone();
    void aBankGrowsToFiftyEvents();
    void bankReaderRoundTrip();
    void bankReaderRealGameBank();
    void sampleNameTransliteration();
    void fmodHeaderTableFallback();
};

void TestSound::decodeWav() {
    const int rate = 44100, ch = 2, frames = rate / 2;
    const QByteArray wav = makeWav(sine(frames, ch, 440, rate), rate, ch);
    // Байтовое алиасинг: QByteArray хранит char, декодер просит std::uint8_t,
    // см. guideline-exceptions.md#14.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto ra = decodeAudioBuffer({reinterpret_cast<const std::uint8_t*>(wav.constData()),
                                 static_cast<std::size_t>(wav.size())},
                                {});
    QVERIFY2(ra.has_value(), ra ? "" : qPrintable(ra.error()));
    const DecodedAudio& a = *ra;
    QCOMPARE(a.sampleRate, rate);
    QCOMPARE(a.channels, ch);
    QCOMPARE(a.frames(), std::int64_t(frames));
}

void TestSound::resampleAndDownmix() {
    const int rate = 48000, ch = 2, frames = rate;
    DecodedAudio a; a.sampleRate = rate; a.channels = ch; a.pcm = sine(frames, ch, 200, rate);
    resampleLinear(a, 44100);
    QCOMPARE(a.sampleRate, 44100);
    QCOMPARE_LE(std::llabs(a.frames() - 44100), 2);
    downmixToMono(a);
    QCOMPARE(a.channels, 1);
    QCOMPARE(std::int64_t(a.pcm.size()), a.frames());
}

void TestSound::pcm16BankRoundTrip() {
    const int rate = 44100, ch = 2, frames = rate;
    auto pcm = sine(frames, ch, 330, rate);
    fsb5::Sample s;
    s.name = "tone"; s.sampleRate = rate; s.channels = ch; s.numSamples = frames;
    s.data.resize(pcm.size() * 2);
    std::memcpy(s.data.data(), pcm.data(), pcm.size() * 2);

    auto fsb = fsb5::write({s}, fsb5::Mode::PCM16);
    auto rp = fsb5::read(fsb);
    QVERIFY2(rp.has_value(), rp ? "" : rp.error().c_str());
    const fsb5::Parsed& p = *rp;
    QCOMPARE(int(p.samples.size()), 1);
    QCOMPARE(p.samples.at(0).name, std::string("tone"));
    QCOMPARE(p.samples.at(0).sampleRate, rate);
    QCOMPARE(p.samples.at(0).channels, ch);
    QCOMPARE(p.samples.at(0).numSamples, std::uint32_t(frames));
    QCOMPARE_GE(p.samples.at(0).data.size(), pcm.size() * 2);
    QCOMPARE_EQ(std::memcmp(p.samples.at(0).data.data(), pcm.data(), pcm.size() * 2), 0);
}

void TestSound::mpegBankRoundTrip() {
    const int rate = 44100, ch = 2, frames = rate;
    auto pcm = sine(frames, ch, 440, rate);

    auto enc = encodeMp3(pcm, rate, ch, 128);
    QVERIFY2(enc.ok, qPrintable(enc.error));
    QCOMPARE_GT(enc.data.size(), 500);
    QCOMPARE_LT(enc.data.size(), pcm.size() * 2); // MP3 is smaller than PCM

    fsb5::Sample s;
    s.name = "tone"; s.sampleRate = rate; s.channels = ch; s.numSamples = frames; s.data = enc.data;
    auto fsb = fsb5::write({s}, fsb5::Mode::MPEG);
    auto rp = fsb5::read(fsb);
    QVERIFY2(rp.has_value(), rp ? "" : rp.error().c_str());
    const fsb5::Parsed& p = *rp;
    QCOMPARE(p.mode == fsb5::Mode::MPEG, true);
    QCOMPARE_GE(p.samples.at(0).data.size(), enc.data.size());
    QCOMPARE_EQ(std::memcmp(p.samples.at(0).data.data(), enc.data.data(), enc.data.size()), 0);

    // decode the extracted MP3 frames back through the real mp3 path
    auto rback = decodeAudioBuffer(p.samples.at(0).data, QStringLiteral("mp3"));
    QVERIFY2(rback.has_value(), rback ? "" : qPrintable(rback.error()));
    const DecodedAudio& back = *rback;
    QCOMPARE(back.channels, ch);
    QCOMPARE(back.sampleRate, rate);
    // correlate a mid window (skip encoder delay); |corr| is what matters.
    const long lo = static_cast<long>(frames) / 4 * ch, hi = static_cast<long>(frames) * 3 / 4 * ch;
    const long n =
        std::min<long>({hi, static_cast<long>(back.pcm.size()), static_cast<long>(pcm.size())}) -
        lo;
    const auto ulo = static_cast<std::size_t>(lo);
    const auto un = static_cast<std::size_t>(n);
    const double corr =
        correlate(std::span{pcm}.subspan(ulo, un), std::span{back.pcm}.subspan(ulo, un));
    QVERIFY2(std::fabs(corr) > 0.7, qPrintable(QStringLiteral("corr=%1").arg(corr)));
}

// The game's FMOD runtime resolves Vorbis setup headers by CRC32 against a
// table generated from stock libvorbis, so our (pinned) libvorbis must keep
// producing bit-identical setup headers. These CRCs are the ones stored in the
// real game bank mbm.bsb — if this test breaks, banks stop playing in-game.
void TestSound::vorbisKnownSetupCrc() {
    auto enc44 = encodeVorbis(sine(4410, 2, 440, 44100), 44100, 2, 45);
    QVERIFY2(enc44.has_value(), enc44 ? "" : qPrintable(enc44.error()));
    QCOMPARE(enc44->setupCrc32, 0x6d1cdf90u);
    auto enc48 = encodeVorbis(sine(4800, 2, 440, 48000), 48000, 2, 45);
    QVERIFY2(enc48.has_value(), enc48 ? "" : qPrintable(enc48.error()));
    QCOMPARE(enc48->setupCrc32, 0xf2781a42u);
}

void TestSound::vorbisBankRoundTrip() {
    const int rate = 44100, ch = 2, frames = rate;
    auto pcm = sine(frames, ch, 440, rate);

    auto enc = encodeVorbis(pcm, rate, ch, 45);
    QVERIFY2(enc.has_value(), enc ? "" : qPrintable(enc.error()));
    QCOMPARE_GT(enc->data.size(), 500);
    QCOMPARE_LT(enc->data.size(), pcm.size() * 2); // compressed

    fsb5::Sample s;
    s.name = "tone"; s.sampleRate = rate; s.channels = ch; s.numSamples = frames;
    s.data = enc->data; s.vorbisCrc32 = enc->setupCrc32; s.vorbisSeek = enc->seekTable;
    auto fsb = fsb5::write({s}, fsb5::Mode::Vorbis);
    auto rp = fsb5::read(fsb);
    QVERIFY2(rp.has_value(), rp ? "" : rp.error().c_str());
    const fsb5::Parsed& p = *rp;
    QCOMPARE(p.mode == fsb5::Mode::Vorbis, true);
    QCOMPARE(p.samples.at(0).vorbisCrc32, enc->setupCrc32);
    QCOMPARE(p.samples.at(0).vorbisSeek, enc->seekTable);
    QCOMPARE(p.samples.at(0).sampleRate, rate);
    QCOMPARE(p.samples.at(0).numSamples, std::uint32_t(frames));
    QCOMPARE_GE(p.samples.at(0).data.size(), enc->data.size());

    // Decode back through the CRC-scan header rebuild (the same path the FMOD
    // runtime takes) and correlate.
    auto dec = decodeVorbisStream(p.samples.at(0).data, rate, ch, p.samples.at(0).vorbisCrc32,
                                  p.samples.at(0).numSamples);
    QVERIFY2(dec.has_value(), dec ? "" : qPrintable(dec.error()));
    QCOMPARE(std::int64_t(dec->size()), std::int64_t(frames) * ch);
    const long lo = static_cast<long>(frames) / 4 * ch, hi = static_cast<long>(frames) * 3 / 4 * ch;
    const auto ulo = static_cast<std::size_t>(lo);
    const auto un = static_cast<std::size_t>(hi - lo);
    const double corr =
        correlate(std::span{pcm}.subspan(ulo, un), std::span{*dec}.subspan(ulo, un));
    QVERIFY2(std::fabs(corr) > 0.9, qPrintable(QStringLiteral("corr=%1").arg(corr)));
}

// Independently re-walk the framed packet stream (u16 sizes + libvorbis
// blocksize accounting only) and check the encoder's seek entries obey the
// mbm-derived rule: one entry per full second k*rate, naming the packet after
// which the decode position still precedes k*rate while the next crosses it.
void TestSound::vorbisSeekTable() {
    const int rate = 44100, ch = 2;
    const int frames = rate * 5 / 2; // 2.5 s -> exactly 2 seek entries
    auto enc = encodeVorbis(sine(frames, ch, 330, rate), rate, ch, 45);
    QVERIFY2(enc.has_value(), enc ? "" : qPrintable(enc.error()));
    QCOMPARE(int(enc->seekTable.size()), 2);

    // RAII so an early QCOMPARE return doesn't leak the codec setup.
    struct ViGuard {
        vorbis_info vi{};
        ViGuard() { vorbis_info_init(&vi); }
        ~ViGuard() { vorbis_info_clear(&vi); }
        // vi owns codec-side allocations: a copy or move would double-clear them.
        ViGuard(const ViGuard&) = delete;
        ViGuard& operator=(const ViGuard&) = delete;
        ViGuard(ViGuard&&) = delete;
        ViGuard& operator=(ViGuard&&) = delete;
    } g;
    QCOMPARE(vorbis_encode_init_vbr(&g.vi, ch, rate, 0.45f), 0);
    std::vector<fsb5::VorbisSeek> expected;
    std::size_t pos = 0, prevOffset = 0;
    std::uint64_t granule = 0, nextSecond = rate;
    long prevBs = 0;
    while (pos + 2 <= enc->data.size()) {
        const std::uint32_t psz =
            enc->data.at(pos) | (static_cast<std::uint32_t>(enc->data.at(pos + 1)) << 8u);
        if (psz == 0) break;
        ogg_packet op{};
        // The C API wants a mutable pointer; blocksize lookup only reads.
        op.packet = const_cast<unsigned char*>(std::span{enc->data}.subspan(pos + 2).data());
        op.bytes = static_cast<long>(psz);
        const long bs = vorbis_packet_blocksize(&g.vi, &op);
        QCOMPARE_GT(bs, 0);
        const std::uint64_t before = granule;
        if (prevBs != 0) granule += static_cast<std::uint64_t>(prevBs + bs) / 4;
        while (granule >= nextSecond) {
            expected.push_back({.granule = static_cast<std::uint32_t>(before),
                                .offset = static_cast<std::uint32_t>(prevOffset)});
            nextSecond += rate;
        }
        prevBs = bs;
        prevOffset = pos;
        pos += 2 + psz;
    }
    QCOMPARE(enc->seekTable, expected);
}

// Parse the real, game-accepted bank (mbm.bsb): our reader must extract its
// Vorbis metadata, the stored CRCs must be the ones our encoder produces at
// quality 45, the stored seek entries must match the derived rule, and the
// packet streams must decode through the same header-rebuild path the game
// uses.
void TestSound::vorbisRealGameBank() {
#ifdef SOUND_TEST_MBM_BSB
    QFile f(QStringLiteral(SOUND_TEST_MBM_BSB));
    QVERIFY2(f.open(QIODevice::ReadOnly), "mbm.bsb fixture missing");
    const QByteArray raw = f.readAll();
    // Байтовое алиасинг QByteArray -> std::uint8_t, см. guideline-exceptions.md#14.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto infl = zlibInflate({reinterpret_cast<const std::uint8_t*>(raw.constData()),
                             static_cast<std::size_t>(raw.size())});
    QVERIFY(infl.has_value());
    auto rp = fsb5::read(std::span{*infl}.subspan(4));
    QVERIFY2(rp.has_value(), rp ? "" : rp.error().c_str());
    const fsb5::Parsed& p = *rp;
    QCOMPARE(p.mode == fsb5::Mode::Vorbis, true);
    QCOMPARE(int(p.samples.size()), 10);

    for (const auto& s : p.samples) {
        QCOMPARE(s.channels, 2);
        QCOMPARE(s.vorbisCrc32, s.sampleRate == 44100 ? 0x6d1cdf90u : 0xf2781a42u);
    }
    // The three samples long enough to carry a seek entry, values from the bank.
    using Seek = std::vector<fsb5::VorbisSeek>;
    const Seek seek0{{.granule = 43840u, .offset = 15099u}};
    const Seek seek4{{.granule = 43968u, .offset = 13352u}};
    const Seek seek5{{.granule = 43712u, .offset = 13449u}};
    QCOMPARE(p.samples.at(0).vorbisSeek, seek0);
    QCOMPARE(p.samples.at(4).vorbisSeek, seek4);
    QCOMPARE(p.samples.at(5).vorbisSeek, seek5);
    QCOMPARE(p.samples.at(1).vorbisSeek, Seek{});

    // Decode the first sample: CRC scan must land on a stock setup and the
    // packets must synthesize into exactly numSamples frames of real audio.
    const auto& s0 = p.samples.at(0);
    auto dec = decodeVorbisStream(s0.data, s0.sampleRate, s0.channels, s0.vorbisCrc32,
                                  s0.numSamples);
    QVERIFY2(dec.has_value(), dec ? "" : qPrintable(dec.error()));
    QCOMPARE(std::int64_t(dec->size()), std::int64_t(s0.numSamples) * s0.channels);
    double peak = 0;
    for (std::int16_t v : *dec) peak = std::max(peak, std::fabs(static_cast<double>(v)));
    QVERIFY2(peak > 1000, qPrintable(QStringLiteral("peak=%1").arg(peak)));
#else
    QSKIP("SOUND_TEST_MBM_BSB not defined");
#endif
}

void TestSound::bsbContainerRoundTrip() {
    fsb5::Sample s;
    s.name = "x"; s.sampleRate = 44100; s.channels = 1; s.numSamples = 100;
    s.data.assign(200, 0x11);
    const auto fsb = fsb5::write({s}, fsb5::Mode::PCM16);
    auto bsb = wrapBsb(fsb);
    QVERIFY(!bsb.empty());
    QCOMPARE(int(std::uint8_t(bsb.at(0))), 0x78); // zlib
    auto infl = zlibInflate(bsb);
    QVERIFY(infl.has_value());
    // strip 4-byte length prefix -> must equal the FSB bytes
    const std::vector<std::uint8_t> got(infl->begin() + 4, infl->end());
    QCOMPARE(got == fsb, true);
    const std::uint32_t storedLen = static_cast<std::uint32_t>(infl->at(0)) |
                                    (static_cast<std::uint32_t>(infl->at(1)) << 8u) |
                                    (static_cast<std::uint32_t>(infl->at(2)) << 16u) |
                                    (static_cast<std::uint32_t>(infl->at(3)) << 24u);
    QCOMPARE(storedLen, std::uint32_t(fsb.size()));
}

// The native FEV generator must reproduce fmod_designercl.exe's proj1.fev
// byte-for-byte (the offline correctness proof; see docs/allods_fev_generation.md).
void TestSound::fevByteExactProj1() {
#ifdef SOUND_TEST_DATA_DIR
    QFile f(QStringLiteral(SOUND_TEST_DATA_DIR "/proj1.fev"));
    QVERIFY2(f.open(QIODevice::ReadOnly), "proj1.fev fixture missing");
    const QByteArray ref = f.readAll();
    auto mine = fev::buildFev(
        "proj1", {{.eventName = "evt0", .sounddefName = "/snd0", .waveName = "w0.wav"}});
    QCOMPARE(int(mine.size()), int(ref.size()));
    QCOMPARE_EQ(std::memcmp(mine.data(), ref.constData(), mine.size()), 0);
#else
    QSKIP("SOUND_TEST_DATA_DIR not defined");
#endif
}

// End-to-end: WAV files -> importSoundsAsBank -> .bsb/.bev/.xdb, then verify the
// bank inflates to a valid FSB5 with the right sample names, and the FEV parses.
void TestSound::endToEndBank() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // write two short WAVs
    const std::array<const char*, 2> names = {"Alarm", "Alert"};
    std::vector<SoundImportItem> items;
    for (std::size_t k = 0; k < 2; ++k) {
        const QByteArray wav =
            makeWav(sine(11025, 1, 300 + 100 * static_cast<int>(k), 44100), 44100, 1);
        const QString p = dir.filePath(QStringLiteral("%1.wav").arg(names.at(k)));
        QFile wf(p); QVERIFY(wf.open(QIODevice::WriteOnly)); wf.write(wav); wf.close();
        items.push_back({.audioPath = p, .name = QString::fromLatin1(names.at(k))});
    }
    SoundImportOptions opt;
    opt.outDir = dir.filePath("Sounds");
    opt.projectName = "mbmtest";
    opt.groupName = "TestSounds";
    // default codec: Vorbis (what the shipped banks use)
    const auto r = importSoundsAsBank(opt, items);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.soundCount, 2);
    for (const QString& p : {r.bsbPath, r.bevPath, r.fmodXdbPath, r.relatedXdbPath})
        QVERIFY2(QFile::exists(p), qPrintable(p));

    // .bsb -> inflate -> strip 4-byte len -> FSB5 with 2 named samples
    QFile bf(r.bsbPath); QVERIFY(bf.open(QIODevice::ReadOnly));
    const QByteArray bsb = bf.readAll();
    // Байтовое алиасинг QByteArray -> std::uint8_t, см. guideline-exceptions.md#14.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto infl = zlibInflate({reinterpret_cast<const std::uint8_t*>(bsb.constData()),
                             static_cast<std::size_t>(bsb.size())});
    QVERIFY(infl.has_value());
    auto rp = fsb5::read(std::span{*infl}.subspan(4));
    QVERIFY2(rp.has_value(), rp ? "" : rp.error().c_str());
    const fsb5::Parsed& p = *rp;
    QCOMPARE(int(p.samples.size()), 2);
    QCOMPARE(p.samples.at(0).name, std::string("Alarm"));
    QCOMPARE(p.samples.at(1).name, std::string("Alert"));
    QCOMPARE(p.mode == fsb5::Mode::Vorbis, true);
    QCOMPARE_NE(p.samples.at(0).vorbisCrc32, 0);

    // .bev -> inflate -> [16B header] + RIFF/FEV
    QFile ef(r.bevPath); QVERIFY(ef.open(QIODevice::ReadOnly));
    const QByteArray bev = ef.readAll();
    // Байтовое алиасинг QByteArray -> std::uint8_t, см. guideline-exceptions.md#14.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto einf = zlibInflate({reinterpret_cast<const std::uint8_t*>(bev.constData()),
                             static_cast<std::size_t>(bev.size())});
    QVERIFY(einf.has_value());
    QCOMPARE_GE(einf->size(), 28); // [16B header] + "RIFF" + size + "FEV "
    const std::span<const std::uint8_t> fev{*einf};
    QCOMPARE_EQ(std::memcmp(fev.subspan(16, 4).data(), "RIFF", 4), 0);
    QCOMPARE_EQ(std::memcmp(fev.subspan(24, 4).data(), "FEV ", 4), 0);

    // XDB descriptors contain the event references
    QFile xf(r.fmodXdbPath); QVERIFY(xf.open(QIODevice::ReadOnly));
    const QString xml = QString::fromUtf8(xf.readAll());
    QVERIFY(xml.contains("<eventName>/mbmtest/Alarm</eventName>"));
    QVERIFY(xml.contains("mbmtest.bsb"));
}

namespace {

// A short mono WAV on disk under `dir`, named `name`.wav.
QString wavFile(const QTemporaryDir& dir, const QString& name, int freq) {
    const QString path = dir.filePath(name + QStringLiteral(".wav"));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write(makeWav(sine(11025, 1, freq, 44100), 44100, 1));
    return path;
}

QByteArray bytesOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

// "Add one more sound" must not mean "re-import every sound the addon has".
// The samples already in the bank are carried over as the bytes they are --
// same payload, same setup CRC, same seek table -- and only the new file is
// encoded; the FEV and the FMODProject descriptor name all of them.
void TestSound::addingToABankKeepsWhatItHeld() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("demo");

    const auto first = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alarm"), 300), .name = {}}});
    QVERIFY2(first.has_value(), first ? "" : qPrintable(first.error()));
    QVERIFY(first->created);
    QCOMPARE(first->added, QStringList{QStringLiteral("Alarm")});
    QCOMPARE(first->all, QStringList{QStringLiteral("Alarm")});
    QVERIFY(first->replaced.isEmpty());
    const auto before = readBankFile(first->bsbPath);
    QVERIFY(before.has_value());
    QCOMPARE(before->samples.size(), std::size_t{1});

    // Two more, one of them from a Cyrillic file name: the game loads by ASCII
    // name, so the stored event is the transliteration.
    const auto second = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alert"), 500), .name = {}},
              {.audioPath = wavFile(dir, QStringLiteral("Взрыв"), 700), .name = {}}});
    QVERIFY2(second.has_value(), second ? "" : qPrintable(second.error()));
    QVERIFY(!second->created);
    QCOMPARE(second->added, (QStringList{QStringLiteral("Alert"), QStringLiteral("Vzryv")}));
    QCOMPARE(second->all, (QStringList{QStringLiteral("Alarm"), QStringLiteral("Alert"),
                                       QStringLiteral("Vzryv")}));

    const auto after = readBankFile(second->bsbPath);
    QVERIFY(after.has_value());
    QCOMPARE(after->samples.size(), std::size_t{3});
    QCOMPARE_EQ(after->mode, fsb5::Mode::Vorbis);
    // The first sample is the one that was there, not a re-encode of it.
    QCOMPARE(after->samples.at(0).name, before->samples.at(0).name);
    QCOMPARE_EQ(after->samples.at(0).data, before->samples.at(0).data);
    QCOMPARE(after->samples.at(0).vorbisCrc32, before->samples.at(0).vorbisCrc32);
    QCOMPARE_EQ(after->samples.at(0).vorbisSeek, before->samples.at(0).vorbisSeek);
    QCOMPARE(after->samples.at(0).numSamples, before->samples.at(0).numSamples);
    // And every sample, old and new, still decodes to audio of the right length.
    for (std::size_t i = 0; i < after->samples.size(); ++i) {
        const auto pcm = decodeBankSample(*after, i);
        QVERIFY2(pcm.has_value(), pcm ? "" : qPrintable(pcm.error()));
        QCOMPARE_LE(std::llabs(pcm->frames() - 11025), 64);
    }

    const QString xml = QString::fromUtf8(bytesOf(second->fmodXdbPath));
    for (const char* const event : {"/demo/Alarm", "/demo/Alert", "/demo/Vzryv"})
        QVERIFY2(xml.contains(QStringLiteral("<eventName>%1</eventName>").arg(QLatin1StringView(event))),
                 event);
    QVERIFY(!bytesOf(second->bevPath).isEmpty());
    // The group's item list is the open document's to write, not the importer's.
    QVERIFY(QDir(opt.outDir).entryList({QStringLiteral("*.(UIRelatedSounds).xdb")}).isEmpty());
}

// A sound added under a name the bank already has replaces that sample where
// it stands; nothing else moves and nothing is duplicated.
void TestSound::addingTheSameNameReplacesTheSample() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("demo");
    const auto made = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alarm"), 300), .name = {}},
              {.audioPath = wavFile(dir, QStringLiteral("Alert"), 500), .name = {}}});
    QVERIFY(made.has_value());
    const auto before = readBankFile(made->bsbPath);
    QVERIFY(before.has_value());

    // The same name, a different tone.
    const auto again = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alarm"), 900), .name = {}}});
    QVERIFY2(again.has_value(), again ? "" : qPrintable(again.error()));
    QCOMPARE(again->added, QStringList{QStringLiteral("Alarm")});
    QCOMPARE(again->replaced, QStringList{QStringLiteral("Alarm")});
    QCOMPARE(again->all, (QStringList{QStringLiteral("Alarm"), QStringLiteral("Alert")}));
    const auto after = readBankFile(again->bsbPath);
    QVERIFY(after.has_value());
    QCOMPARE(after->samples.size(), std::size_t{2});
    QCOMPARE_NE(after->samples.at(0).data, before->samples.at(0).data); // replaced
    QCOMPARE_EQ(after->samples.at(1).data, before->samples.at(1).data); // untouched
}

// One bank, one codec: what is added to a PCM bank is PCM, whatever the options
// say -- they decide only for a bank that does not exist yet.
void TestSound::anExistingBankKeepsItsCodec() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("demo");
    opt.codec = SoundCodec::Pcm16;
    QVERIFY(addSoundsToBank(
                opt, {{.audioPath = wavFile(dir, QStringLiteral("Alarm"), 300), .name = {}}})
                .has_value());

    opt.codec = SoundCodec::Vorbis; // asked for, and overruled by the bank
    const auto more = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alert"), 500), .name = {}}});
    QVERIFY2(more.has_value(), more ? "" : qPrintable(more.error()));
    QCOMPARE_EQ(more->codec, SoundCodec::Pcm16);
    const auto bank = readBankFile(more->bsbPath);
    QVERIFY(bank.has_value());
    QCOMPARE_EQ(bank->mode, fsb5::Mode::PCM16);
    QCOMPARE(bank->samples.size(), std::size_t{2});
    for (std::size_t i = 0; i < bank->samples.size(); ++i)
        QVERIFY(decodeBankSample(*bank, i).has_value());
}

// All or nothing: a file that does not decode, or a bank that does not read,
// leaves the three files on disk exactly as they were.
void TestSound::aFailedAddLeavesTheBankAlone() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("demo");
    const auto made = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alarm"), 300), .name = {}}});
    QVERIFY(made.has_value());
    const QByteArray bsb = bytesOf(made->bsbPath);
    const QByteArray bev = bytesOf(made->bevPath);
    const QByteArray xdb = bytesOf(made->fmodXdbPath);

    // A good file followed by one that is not audio at all.
    const QString junk = dir.filePath(QStringLiteral("Broken.wav"));
    {
        QFile file(junk);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("this is not a wave file");
    }
    const auto failed = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alert"), 500), .name = {}},
              {.audioPath = junk, .name = {}}});
    QVERIFY(!failed.has_value());
    QVERIFY(failed.error().contains(QStringLiteral("Broken.wav")));
    QCOMPARE(bytesOf(made->bsbPath), bsb);
    QCOMPARE(bytesOf(made->bevPath), bev);
    QCOMPARE(bytesOf(made->fmodXdbPath), xdb);
    // No staging files left beside them either.
    QCOMPARE(QDir(opt.outDir).entryList(QDir::Files).size(), 3);

    // And a bank that cannot be read is not quietly replaced by a new one --
    // that would drop every sound the addon had.
    {
        QFile file(made->bsbPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("garbage");
    }
    const auto refused = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("Alert"), 500), .name = {}}});
    QVERIFY(!refused.has_value());
    QCOMPARE(bytesOf(made->bsbPath), QByteArray("garbage"));
    QCOMPARE(bytesOf(made->bevPath), bev);

    QVERIFY(!addSoundsToBank(opt, {}).has_value()); // nothing selected
}

// A bank made in FMOD Designer has events the builder cannot give back: a
// category in the path, a name that is not the sample's. Adding to it would
// rename them (the .bev is rebuilt from sample names), so it is refused and
// told apart up front -- the caller adds beside it instead.
void TestSound::aForeignBankIsLeftAlone() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("mbm");
    QCOMPARE(bankStateOf(opt.outDir, opt.projectName), BankState::Absent);
    const auto made = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("countdown1"), 300), .name = {}}});
    QVERIFY(made.has_value());
    QCOMPARE(bankStateOf(opt.outDir, opt.projectName), BankState::Appendable);

    // The same bank, described the way a hand-made project describes it.
    {
        QFile file(made->fmodXdbPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<FMODProject>\n"
                   "\t<fmodProject href=\"mbm.bev\" />\n"
                   "\t<fmodBanks>\n\t\t<Item href=\"mbm.bsb\" />\n\t</fmodBanks>\n"
                   "\t<eventsInfo>\n\t\t<Item><eventName>/mbm/countdown/1</eventName>"
                   "<bankNames><Item>mbm.bsb</Item></bankNames></Item>\n\t</eventsInfo>\n"
                   "</FMODProject>\n");
    }
    QCOMPARE(bankStateOf(opt.outDir, opt.projectName), BankState::Foreign);
    const QByteArray bsb = bytesOf(made->bsbPath);
    const QByteArray bev = bytesOf(made->bevPath);
    const QByteArray xdb = bytesOf(made->fmodXdbPath);
    const auto refused = addSoundsToBank(
        opt, {{.audioPath = wavFile(dir, QStringLiteral("click"), 500), .name = {}}});
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("not built by this editor")));
    QCOMPARE(bytesOf(made->bsbPath), bsb);
    QCOMPARE(bytesOf(made->bevPath), bev);
    QCOMPARE(bytesOf(made->fmodXdbPath), xdb);

    // A project file that is gone says nothing about the events: foreign too.
    QVERIFY(QFile::remove(made->fmodXdbPath));
    QCOMPARE(bankStateOf(opt.outDir, opt.projectName), BankState::Foreign);
    // And a .bsb that does not parse is its own answer.
    {
        QFile file(made->bsbPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("garbage");
    }
    QCOMPARE(bankStateOf(opt.outDir, opt.projectName), BankState::Unreadable);
}

// The FEV is rebuilt from every event on each add; fifty of them, added five at
// a time, still give a bank that reads back whole.
void TestSound::aBankGrowsToFiftyEvents() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SoundImportOptions opt;
    opt.outDir = dir.filePath(QStringLiteral("Sounds"));
    opt.projectName = QStringLiteral("many");
    opt.codec = SoundCodec::Pcm16; // the codec is not what is measured here
    constexpr int kBatches = 10;
    constexpr int kPerBatch = 5;
    QString bsbPath;
    QString xdbPath;
    for (int batch = 0; batch < kBatches; ++batch) {
        std::vector<SoundImportItem> items;
        for (int k = 0; k < kPerBatch; ++k) {
            const int n = batch * kPerBatch + k;
            items.push_back({.audioPath = wavFile(dir, QStringLiteral("s%1").arg(n), 200 + n * 10),
                             .name = {}});
        }
        const auto added = addSoundsToBank(opt, items);
        QVERIFY2(added.has_value(), added ? "" : qPrintable(added.error()));
        QCOMPARE(added->all.size(), (batch + 1) * kPerBatch);
        bsbPath = added->bsbPath;
        xdbPath = added->fmodXdbPath;
    }
    const auto bank = readBankFile(bsbPath);
    QVERIFY(bank.has_value());
    QCOMPARE(bank->samples.size(), static_cast<std::size_t>(kBatches * kPerBatch));
    QCOMPARE(bank->samples.front().name, std::string("s0"));
    QCOMPARE(bank->samples.back().name, std::string("s49"));
    QVERIFY(decodeBankSample(*bank, bank->samples.size() - 1).has_value());
    QCOMPARE(QString::fromUtf8(bytesOf(xdbPath)).count(QStringLiteral("<eventName>")),
             kBatches * kPerBatch);
}

// The Sound-dock facade: .bsb bytes -> parsed bank -> per-sample PCM. PCM16
// must come back bit-exact through the whole container.
void TestSound::bankReaderRoundTrip() {
    const std::vector<std::int16_t> pcm = sine(1000, 1, 440, 22050);
    fsb5::Sample s;
    s.name = "beep";
    s.sampleRate = 22050;
    s.channels = 1;
    s.numSamples = 1000;
    s.data.resize(pcm.size() * sizeof(std::int16_t));
    std::memcpy(s.data.data(), pcm.data(), s.data.size());

    const auto bsb = wrapBsb(fsb5::write({s}, fsb5::Mode::PCM16));
    auto bank = readBankBytes(bsb);
    QVERIFY2(bank.has_value(), bank ? "" : qPrintable(bank.error()));
    QCOMPARE(int(bank->samples.size()), 1);
    QCOMPARE(bank->samples.at(0).name, std::string("beep"));

    auto dec = decodeBankSample(*bank, 0);
    QVERIFY2(dec.has_value(), dec ? "" : qPrintable(dec.error()));
    QCOMPARE(dec->sampleRate, 22050);
    QCOMPARE(dec->channels, 1);
    QCOMPARE(dec->pcm == pcm, true);

    QVERIFY(!decodeBankSample(*bank, 1).has_value()); // out of range -> error
}

// The same facade over the REAL game bank: every sample must decode (this is
// exactly what selecting the addon's FMODProject in the tree plays).
void TestSound::bankReaderRealGameBank() {
#ifdef SOUND_TEST_MBM_BSB
    auto bank = readBankFile(QStringLiteral(SOUND_TEST_MBM_BSB));
    QVERIFY2(bank.has_value(), bank ? "" : qPrintable(bank.error()));
    QCOMPARE(int(bank->samples.size()), 10);
    auto dec = decodeBankSample(*bank, 0);
    QVERIFY2(dec.has_value(), dec ? "" : qPrintable(dec.error()));
    QCOMPARE(dec->channels, 2);
    QCOMPARE(std::int64_t(dec->pcm.size()),
             std::int64_t(bank->samples.at(0).numSamples) * bank->samples.at(0).channels);
#else
    QSKIP("SOUND_TEST_MBM_BSB not defined");
#endif
}

// Banks encoded by a foreign libvorbis build (old AOSoundConverter): the stock
// quality scan can't match their setup CRC, but the vendored FMOD header table
// carries the setup packet verbatim. 0x6a5436bf = a real such bank (22050/1,
// DotaSoundKills.bsb — proven to decode all 14 samples in full with this path).
void TestSound::fmodHeaderTableFallback() {
    const auto setup = fmodSetupHeader(0x6a5436bfu);
    QVERIFY(setup.has_value());
    QCOMPARE(int(setup->size()), 3528);
    QVERIFY(!fmodSetupHeader(0xDEADBEEFu).has_value());

    // An empty packet stream exercises the whole header path — synthesized
    // ident (256/2048) + empty comment + table setup must satisfy the decoder.
    auto dec = decodeVorbisStream({}, 22050, 1, 0x6a5436bfu, 0);
    QVERIFY2(dec.has_value(), dec ? "" : qPrintable(dec.error()));
    QVERIFY(dec->empty());

    // A CRC neither the scan nor the table knows reports both attempts.
    auto missing = decodeVorbisStream({}, 22050, 1, 0xDEADBEEFu, 0);
    QVERIFY(!missing.has_value());
    QVERIFY(missing.error().contains(QStringLiteral("FMOD-table")));
}

// Cyrillic import names transliterate to readable ASCII instead of "______".
void TestSound::sampleNameTransliteration() {
    QCOMPARE(safeSampleName(QStringLiteral("Взрыв")), QStringLiteral("Vzryv"));
    QCOMPARE(safeSampleName(QStringLiteral("боевой клич")), QStringLiteral("boevoy_klich"));
    QCOMPARE(safeSampleName(QStringLiteral("Alarm_2")), QStringLiteral("Alarm_2"));
    QCOMPARE(safeSampleName(QStringLiteral("!!!")), QStringLiteral("sound")); // nothing usable
}

} // namespace

QTEST_GUILESS_MAIN(TestSound)
#include "test_sound.moc"
