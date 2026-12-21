#include "io/mp3_encode.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>

extern "C" {
#include "layer3.h" // shine public API
}

namespace aoui::io {

namespace {

// The rates shine accepts, preferred first (ties in distance keep the earlier entry).
constexpr std::array<int, 9> kShineRates = {44100, 48000, 32000, 22050, 24000,
                                            16000, 11025, 12000, 8000};

// File-local constexpr core; the exported wrapper below keeps the header's linkage.
constexpr int nearestRate(int rate) {
    return std::ranges::min(kShineRates, {},
                            [rate](int r) { return rate > r ? rate - r : r - rate; });
}

} // namespace

int nearestShineSampleRate(int rate) { return nearestRate(rate); }

Mp3EncodeResult encodeMp3(const std::vector<std::int16_t>& pcm, int rate, int channels,
                          int bitrateKbps) {
    Mp3EncodeResult res;
    if (channels < 1 || channels > 2) {
        res.error = QStringLiteral("MP3 encode: only mono/stereo supported (got %1 ch)").arg(channels);
        return res;
    }
    if (pcm.empty()) {
        res.error = QStringLiteral("MP3 encode: empty PCM");
        return res;
    }
    if (shine_check_config(rate, bitrateKbps) < 0) {
        res.error = QStringLiteral("MP3 encode: unsupported rate/bitrate %1 Hz / %2 kbps")
                        .arg(rate).arg(bitrateKbps);
        return res;
    }

    // Aggregate-initialized instead of memset (ES.20), and `channels` is named
    // rather than left to the zero fill: `enum channels` has no zero
    // enumerator, so a plain `{}` would put a value the enum does not name into
    // the field. `mpeg` below does have one (STEREO / NONE), so it may zero.
    shine_config_t cfg{.wave = {.channels = channels == 1 ? PCM_MONO : PCM_STEREO,
                                .samplerate = rate},
                       .mpeg = {}};
    cfg.mpeg.mode = channels == 1 ? MONO : JOINT_STEREO;
    cfg.mpeg.bitr = bitrateKbps;
    cfg.mpeg.emph = NONE;
    cfg.mpeg.copyright = 0;
    cfg.mpeg.original = 1;

    // RAII over the C handle so an allocation failure below can't leak it.
    using ShineHandle = std::unique_ptr<std::remove_pointer_t<shine_t>,
                                        decltype([](shine_t p) { shine_close(p); })>;
    const ShineHandle s{shine_initialise(&cfg)};
    if (!s) {
        res.error = QStringLiteral("MP3 encode: shine_initialise failed");
        return res;
    }
    const int spp = shine_samples_per_pass(s.get()); // samples per channel per pass
    const std::int64_t totalFrames = static_cast<std::int64_t>(pcm.size()) / channels;
    const auto chN = static_cast<std::size_t>(channels); // 1 or 2: validated above

    std::vector<std::int16_t> chunk(static_cast<std::size_t>(spp) * chN);
    const std::span<const std::int16_t> frames{pcm};
    const std::span<std::int16_t> pass{chunk};
    for (std::int64_t pos = 0; pos < totalFrames; pos += spp) {
        const std::int64_t n = std::min<std::int64_t>(spp, totalFrames - pos);
        // Copy n frames, zero-pad the tail of the final short pass. `totalFrames`
        // is pcm.size()/channels, so this window is inside the buffer.
        const std::span<const std::int16_t> src = frames.subspan(
            static_cast<std::size_t>(pos) * chN, static_cast<std::size_t>(n) * chN);
        std::ranges::copy(src, pass.begin());
        std::ranges::fill(pass.subspan(src.size()), std::int16_t{0});
        int written = 0;
        unsigned char* enc = shine_encode_buffer_interleaved(s.get(), chunk.data(), &written);
        if (written > 0 && enc)
            res.data.append_range(std::span{enc, static_cast<std::size_t>(written)});
    }
    int flushed = 0;
    unsigned char* tail = shine_flush(s.get(), &flushed);
    if (flushed > 0 && tail)
        res.data.append_range(std::span{tail, static_cast<std::size_t>(flushed)});

    if (res.data.empty()) {
        res.error = QStringLiteral("MP3 encode produced no output");
        return res;
    }
    res.ok = true;
    res.sampleRate = rate;
    res.channels = channels;
    return res;
}

} // namespace aoui::io
