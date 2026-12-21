// Audio decode implementation TU. Pulls in the vendored decoder implementations
// (dr_wav, dr_flac, minimp3) here, exactly once. stb_vorbis is compiled as its
// own .c and referenced through an extern "C" declaration.

#include "io/audio_decode.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <memory>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>
#include <utility>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>

#define DR_WAV_IMPLEMENTATION
#define DRWAV_NO_STDIO
#include "dr_wav.h"

#define DR_FLAC_IMPLEMENTATION
#define DRFLAC_NO_STDIO
#include "dr_flac.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_STDIO
#include "minimp3_ex.h"

// stb_vorbis is built from third_party/audio/stb_vorbis.c
extern "C" int stb_vorbis_decode_memory(const unsigned char* mem, int len, int* channels,
                                        int* sample_rate, short** output);

namespace aoui::io {

namespace {

// RAII for the malloc'd buffers the C decoders hand back (all use the default
// malloc/free, so a single free-based deleter is correct for every one). This
// makes the decode paths leak-free by construction (Core Guidelines R.1). The
// `std::free` and the array form are the foreign allocator's signature, not
// manual memory management (см. docs/guideline-exceptions.md#16).
struct CFree {
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    void operator()(void* p) const noexcept { std::free(p); }
};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
using ShortBuf = std::unique_ptr<short[], CFree>;

// Whether `tag` sits at `at`. The length test comes first and && short-circuits,
// so the subspan below is always inside the buffer -- these bytes are a file's,
// and a sniff must never read past what was actually read.
[[nodiscard]] bool tagAt(std::span<const std::uint8_t> d, std::size_t at, std::string_view tag) {
    return d.size() >= at + tag.size() &&
           std::memcmp(d.subspan(at).data(), tag.data(), tag.size()) == 0;
}

QString sniffFormat(std::span<const std::uint8_t> d) {
    if (tagAt(d, 0, "RIFF") && tagAt(d, 8, "WAVE")) return QStringLiteral("wav");
    if (tagAt(d, 0, "OggS")) return QStringLiteral("ogg");
    if (tagAt(d, 0, "fLaC")) return QStringLiteral("flac");
    if (tagAt(d, 0, "ID3")) return QStringLiteral("mp3");
    if (d.size() >= 2) {
        const std::span<const std::uint8_t, 2> head = d.first<2>();
        if (head.front() == 0xFF && (head.back() & 0xE0u) == 0xE0u)
            return QStringLiteral("mp3"); // MPEG sync
    }
    return {};
}

} // namespace

std::expected<DecodedAudio, QString> decodeAudioBuffer(std::span<const std::uint8_t> data,
                                                       const QString& formatHint) {
    if (data.empty()) return std::unexpected(QStringLiteral("empty audio buffer"));
    const auto* bytes = data.data();
    const std::size_t size = data.size();

    QString fmt = formatHint.trimmed().toLower();
    if (fmt.isEmpty()) fmt = sniffFormat(data);
    if (fmt.isEmpty())
        return std::unexpected(QStringLiteral("unrecognized audio format (not wav/mp3/ogg/flac)"));

    DecodedAudio out;
    if (fmt == QLatin1String("wav")) {
        unsigned int ch = 0, rate = 0;
        drwav_uint64 frames = 0;
        const ShortBuf p{
            drwav_open_memory_and_read_pcm_frames_s16(bytes, size, &ch, &rate, &frames, nullptr)};
        if (!p) return std::unexpected(QStringLiteral("WAV decode failed"));
        out.channels = static_cast<int>(ch);
        out.sampleRate = static_cast<int>(rate);
        out.pcm.assign_range(std::span{p.get(), static_cast<std::size_t>(frames) * ch});
    } else if (fmt == QLatin1String("flac")) {
        unsigned int ch = 0, rate = 0;
        drflac_uint64 frames = 0;
        const ShortBuf p{
            drflac_open_memory_and_read_pcm_frames_s16(bytes, size, &ch, &rate, &frames, nullptr)};
        if (!p) return std::unexpected(QStringLiteral("FLAC decode failed"));
        out.channels = static_cast<int>(ch);
        out.sampleRate = static_cast<int>(rate);
        out.pcm.assign_range(std::span{p.get(), static_cast<std::size_t>(frames) * ch});
    } else if (fmt == QLatin1String("mp3")) {
        mp3dec_t dec;
        mp3dec_file_info_t info{};
        const int failed = mp3dec_load_buf(&dec, bytes, size, &info, nullptr, nullptr);
        // Owned before the result is looked at: minimp3 may have allocated
        // before failing, and the buffer is then ours to free on that path too.
        const ShortBuf owner{info.buffer};
        if (failed != 0 || !owner)
            return std::unexpected(QStringLiteral("MP3 decode failed"));
        out.channels = info.channels;
        out.sampleRate = info.hz;
        out.pcm.assign_range(std::span{info.buffer, static_cast<std::size_t>(info.samples)});
    } else if (fmt == QLatin1String("ogg")) {
        int ch = 0, rate = 0;
        short* raw = nullptr;
        const int frames = stb_vorbis_decode_memory(bytes, static_cast<int>(size), &ch, &rate, &raw);
        const ShortBuf p{raw};
        // `ch` comes from the file header: reject a non-positive value before it
        // feeds the unsigned size arithmetic below.
        if (frames < 0 || ch <= 0 || !p)
            return std::unexpected(QStringLiteral("OGG/Vorbis decode failed"));
        out.channels = ch;
        out.sampleRate = rate;
        out.pcm.assign_range(
            std::span{p.get(), static_cast<std::size_t>(frames) * static_cast<std::size_t>(ch)});
    } else {
        return std::unexpected(QStringLiteral("unsupported audio format: %1").arg(fmt));
    }

    if (out.channels <= 0 || out.sampleRate <= 0 || out.pcm.empty())
        return std::unexpected(QStringLiteral("decoded audio is empty or malformed"));
    return out;
}

std::expected<DecodedAudio, QString> decodeAudioFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return std::unexpected(QStringLiteral("cannot open %1: %2").arg(path, f.errorString()));
    const QByteArray data = f.readAll();
    QString hint = QFileInfo(path).suffix().toLower();
    if (hint == QLatin1String("oga")) hint = QStringLiteral("ogg");
    // Byte view of the QByteArray: char -> uint8_t is the sanctioned aliasing
    // (см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return decodeAudioBuffer({reinterpret_cast<const std::uint8_t*>(data.constData()),
                              static_cast<std::size_t>(data.size())},
                             hint);
}

void resampleLinear(DecodedAudio& a, int targetRate) {
    if (targetRate <= 0 || a.sampleRate == targetRate || a.channels <= 0 || a.pcm.empty()) {
        if (targetRate > 0 && a.sampleRate == 0) a.sampleRate = targetRate;
        return;
    }
    const auto ch = static_cast<std::size_t>(a.channels); // > 0: guarded above
    const std::int64_t inFrames = a.frames();
    const std::int64_t outFrames =
        std::max<std::int64_t>(
            1, std::llround(static_cast<double>(inFrames) * targetRate / a.sampleRate));
    std::vector<std::int16_t> dst(static_cast<std::size_t>(outFrames) * ch);
    const double step = static_cast<double>(inFrames - 1) /
                        static_cast<double>(std::max<std::int64_t>(1, outFrames - 1));
    // Frames, not samples: `pcm` holds inFrames*ch of them and `dst` outFrames*ch,
    // so a frame-sized subspan is the bound each of the three walks below needs,
    // and zip keeps the channel index from being spelled three times.
    const std::span<const std::int16_t> src{a.pcm};
    const std::span<std::int16_t> into{dst};
    const auto frame = [ch](auto samples, std::int64_t at) {
        return samples.subspan(static_cast<std::size_t>(at) * ch, ch);
    };
    for (std::int64_t i = 0; i < outFrames; ++i) {
        const double srcPos = static_cast<double>(i) * step;
        const auto i0 = static_cast<std::int64_t>(srcPos);
        const std::int64_t i1 = std::min(i0 + 1, inFrames - 1);
        const double frac = srcPos - static_cast<double>(i0);
        for (auto&& [low, high, o] :
             std::views::zip(frame(src, i0), frame(src, i1), frame(into, i))) {
            const double s0 = low, s1 = high;
            o = static_cast<std::int16_t>(std::lround(s0 + (s1 - s0) * frac));
        }
    }
    a.pcm = std::move(dst);
    a.sampleRate = targetRate;
}

void downmixToMono(DecodedAudio& a) {
    if (a.channels <= 1) { a.channels = 1; return; }
    const auto ch = static_cast<std::size_t>(a.channels); // >= 2: guarded above
    const std::int64_t frames = a.frames();
    std::vector<std::int16_t> mono;
    mono.resize(static_cast<std::size_t>(frames));
    // One output sample per input frame, so the walk over `mono` IS the frame
    // counter, and the frame it sums is a ch-long window of `pcm`.
    const std::span<const std::int16_t> src{a.pcm};
    for (auto&& [i, out] : std::views::enumerate(mono)) {
        std::int32_t acc = 0;
        for (const std::int16_t sample : src.subspan(static_cast<std::size_t>(i) * ch, ch))
            acc += sample;
        out = static_cast<std::int16_t>(acc / a.channels); // int division: acc may be negative
    }
    a.pcm = std::move(mono);
    a.channels = 1;
}

} // namespace aoui::io
