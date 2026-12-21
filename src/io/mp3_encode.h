#pragma once

// Encode interleaved 16-bit PCM to an MP3 (MPEG-1/2 Layer III) frame stream via
// the vendored `shine` fixed-point encoder (third_party/audio/shine). Used to
// fill an FSB5 bank in MPEG mode (see io/fsb5.h). Implementation in mp3_encode.cpp.

#include <cstdint>
#include <vector>

#include <QString>

namespace aoui::io {

struct Mp3EncodeResult {
    bool ok = false;
    QString error;
    std::vector<std::uint8_t> data;   // raw MP3 frame stream
    int sampleRate = 0;               // possibly resampled to a shine-supported rate
    int channels = 0;
};

// shine only accepts MPEG-1 (44100/48000/32000), MPEG-2 (22050/24000/16000) and
// MPEG-2.5 (11025/12000/8000) sample rates. Returns the nearest supported rate.
[[nodiscard]] int nearestShineSampleRate(int rate);

// Encode. `pcm` is interleaved int16 of length frames*channels. If `rate` is not
// a supported rate the caller should resample first (io::resampleLinear).
[[nodiscard]] Mp3EncodeResult encodeMp3(const std::vector<std::int16_t>& pcm, int rate, int channels, int bitrateKbps);

} // namespace aoui::io
