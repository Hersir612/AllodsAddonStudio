#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

#include <zconf.h>

#include <QByteArray>
#include <QtTest>
#include <zlib.h>

#include "io/sound_container.h"
#include "io/texture_loader.h"
#include "io/zlib_inflate.h"

using namespace aoui;

// The one zlib inflater (io/zlib_inflate.h) the pak, texture and sound readers
// share. Their inputs are files of the game or of an addon, so what is held
// here is what a hostile or broken blob gets back: a named refusal, never more
// output than the caller allowed, never a stream left open.
namespace {

using Bytes = std::vector<std::uint8_t>;

// What a writer of each framing would have produced from `plain`.
Bytes deflated(const Bytes& plain, io::ZlibFraming framing) {
    z_stream s{};
    const int bits = framing == io::ZlibFraming::Raw ? -MAX_WBITS : MAX_WBITS;
    if (deflateInit2(&s, Z_BEST_COMPRESSION, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    Bytes out(deflateBound(&s, static_cast<uLong>(plain.size())));
    // The test's own buffer; zlib's API predates ZLIB_CONST (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    s.next_in = const_cast<Bytef*>(plain.data());
    s.avail_in = static_cast<uInt>(plain.size());
    s.next_out = out.data();
    s.avail_out = static_cast<uInt>(out.size());
    const int ret = deflate(&s, Z_FINISH);
    out.resize(s.total_out);
    deflateEnd(&s);
    return ret == Z_STREAM_END ? out : Bytes{};
}

// Bytes that do not compress: the output is as long as the input, so a stream
// of them crosses every buffer boundary the inflater has.
Bytes noise(std::size_t n) {
    // xorshift64: the same bytes on every run, and nothing deflate can find.
    constexpr unsigned kShiftA = 13;
    constexpr unsigned kShiftB = 7;
    constexpr unsigned kShiftC = 17;
    constexpr unsigned kTopByte = 56;
    std::uint64_t x = 0x2026'1016'0000'0001ULL;
    Bytes out(n);
    for (std::uint8_t& b : out) {
        x ^= x << kShiftA;
        x ^= x >> kShiftB;
        x ^= x << kShiftC;
        b = static_cast<std::uint8_t>(x >> kTopByte);
    }
    return out;
}

// The loop of the pak's extractTo: feed a piece when the stream has taken all
// it was given and there is more, pump either way, stop at the end or a refusal.
std::expected<Bytes, io::InflateError> inPieces(const Bytes& compressed, std::size_t inPiece,
                                                std::size_t outPiece) {
    const std::span<const Bytef> in{compressed};
    io::InflateStream stream(io::ZlibFraming::Raw);
    Bytes out;
    std::vector<Bytef> buf(outPiece);
    std::size_t at = 0;
    for (bool ended = false; !ended;) {
        if (stream.hungry() && at < in.size()) {
            const std::size_t piece = std::min(inPiece, in.size() - at);
            stream.feed(in.subspan(at, piece));
            at += piece;
        }
        const auto step = stream.pump(buf);
        if (!step)
            return std::unexpected(step.error());
        out.insert(out.end(), buf.begin(),
                   buf.begin() + static_cast<std::ptrdiff_t>(step->produced));
        ended = step->ended;
    }
    return out;
}

constexpr std::size_t kNoise = 100'000; // > the 16 KiB chunk of inflateAll

class TestInflate : public QObject {
    Q_OBJECT

private slots:
    void bothFramingsComeBackWhole() {
        const Bytes plain = noise(kNoise);
        for (const io::ZlibFraming framing : {io::ZlibFraming::Raw, io::ZlibFraming::Zlib}) {
            const auto out = io::inflateAll<Bytes>(deflated(plain, framing), framing, kNoise);
            QVERIFY(out.has_value());
            QVERIFY(*out == plain);
        }
    }

    void theQtBufferGetsTheSameBytes() {
        const Bytes plain = noise(kNoise);
        const auto out = io::inflateAll<QByteArray>(deflated(plain, io::ZlibFraming::Raw),
                                                    io::ZlibFraming::Raw, kNoise);
        QVERIFY(out.has_value());
        QCOMPARE(out->size(), static_cast<qsizetype>(kNoise));
        QVERIFY(std::ranges::equal(io::zlibBytes(*out), plain));
    }

    void aCapThatFitsExactlyIsEnough() {
        const Bytes plain(5000, 'a');
        QVERIFY(io::inflateAll<Bytes>(deflated(plain, io::ZlibFraming::Raw), io::ZlibFraming::Raw,
                                      plain.size())
                    .has_value());
    }

    void oneByteOverTheCapIsRefused() {
        const Bytes plain(5000, 'a');
        const auto out = io::inflateAll<Bytes>(deflated(plain, io::ZlibFraming::Raw),
                                               io::ZlibFraming::Raw, plain.size() - 1);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::TooLarge);
    }

    void aStreamCutShortIsTruncated() {
        Bytes z = deflated(noise(kNoise), io::ZlibFraming::Zlib);
        z.resize(z.size() / 2);
        const auto out = io::inflateAll<Bytes>(z, io::ZlibFraming::Zlib, kNoise);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::Truncated);
    }

    void nothingAtAllIsTruncated() {
        const auto out = io::inflateAll<Bytes>({}, io::ZlibFraming::Raw, kNoise);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::Truncated);
    }

    void aWrongHeaderIsCorrupt() {
        // A raw stream read as zlib: its first bytes are not an RFC 1950 header.
        const Bytes raw = deflated(noise(1000), io::ZlibFraming::Raw);
        const auto out = io::inflateAll<Bytes>(raw, io::ZlibFraming::Zlib, kNoise);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::Corrupt);
    }

    void aDamagedChecksumIsCorrupt() {
        Bytes z = deflated(noise(1000), io::ZlibFraming::Zlib);
        z.back() ^= 0xFFU; // the last byte of the adler32 trailer
        const auto out = io::inflateAll<Bytes>(z, io::ZlibFraming::Zlib, kNoise);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::Corrupt);
    }

    // The pak's streaming extractor feeds the stream a file chunk at a time and
    // drains it a buffer at a time; neither boundary may lose or repeat a byte.
    void aStreamFedAndDrainedInPiecesComesBackWhole() {
        const Bytes plain = noise(kNoise);
        const auto out = inPieces(deflated(plain, io::ZlibFraming::Raw), 7, 1000);
        QVERIFY(out.has_value());
        QVERIFY(*out == plain);
    }

    // A stream that compresses well can hand zlib its last input byte while
    // output is still owed: out of input is not the end of the stream. The
    // pak's extractTo took it for one and called such an entry truncated --
    // 65537 zeros in its own 64 KiB pieces were enough.
    void outputOwedAfterTheLastInputStillComesOut() {
        constexpr std::size_t kPakChunk = std::size_t{64} * 1024;
        for (const std::size_t n : {kPakChunk + 1, kPakChunk + 3, 2 * kPakChunk + 1}) {
            const Bytes zeros(n, 0);
            const auto out = inPieces(deflated(zeros, io::ZlibFraming::Raw), kPakChunk, kPakChunk);
            QVERIFY2(out.has_value(), qPrintable(QString::number(n)));
            QVERIFY(*out == zeros);
        }
    }

    void aStreamCutShortInPiecesIsTruncated() {
        Bytes raw = deflated(noise(kNoise), io::ZlibFraming::Raw);
        raw.resize(raw.size() / 2);
        const auto out = inPieces(raw, 7, 1000);
        QVERIFY(!out.has_value());
        QCOMPARE(out.error(), io::InflateError::Truncated);
    }

    // The readers keep their own signatures over the shared inflater.
    void theTextureReaderKeepsItsCap() {
        const Bytes plain(5000, 'a');
        const Bytes raw = deflated(plain, io::ZlibFraming::Raw);
        const QByteArrayView view{raw.data(), static_cast<qsizetype>(raw.size())};
        QVERIFY(io::rawInflate(view, 5000).has_value());
        QVERIFY(!io::rawInflate(view, 4999).has_value());
    }

    // A sound bank is an addon's file: a zlib bomb in it is refused at the
    // cap instead of growing until the editor runs out of memory.
    void aSoundBombIsRefused() {
        const Bytes zeros(io::kMaxSoundPayload + 1, 0);
        const Bytes bomb = deflated(zeros, io::ZlibFraming::Zlib);
        QVERIFY(!bomb.empty());
        QVERIFY(bomb.size() < zeros.size() / 500); // what makes it a bomb
        QVERIFY(!io::zlibInflate(bomb).has_value());
        const Bytes fits(io::kMaxSoundPayload, 0);
        QVERIFY(io::zlibInflate(deflated(fits, io::ZlibFraming::Zlib)).has_value());
    }
};

} // namespace

QTEST_APPLESS_MAIN(TestInflate)
#include "test_inflate.moc"
