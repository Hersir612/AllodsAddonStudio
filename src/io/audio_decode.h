#pragma once

// Decode WAV / MP3 / OGG / FLAC source files to interleaved 16-bit PCM.
//
// Thin wrapper over the vendored single-file decoders (third_party/audio):
//   dr_wav, dr_flac, minimp3, stb_vorbis. The heavy decoder *implementations*
// live in audio_decode.cpp (one translation unit) to avoid ODR clashes; this
// header only exposes a small Qt-friendly API. Errors are reported via
// std::expected (the modern alternative to a bool + out-parameter).

#include <cstdint>
#include <expected>
#include <span>
#include <vector>

#include <QString>

namespace aoui::io {

// Interleaved signed-16-bit PCM plus its format.
struct DecodedAudio {
    std::vector<std::int16_t> pcm;   // interleaved, length == frames * channels
    int sampleRate = 0;
    int channels = 0;
    [[nodiscard]] std::int64_t frames() const {
        return channels > 0 ? static_cast<std::int64_t>(pcm.size()) / channels : 0;
    }
};

// Decode a file, dispatching on extension then content magic. Supported: .wav .mp3 .ogg .flac.
[[nodiscard]] std::expected<DecodedAudio, QString> decodeAudioFile(const QString& path);

// Decode from an in-memory buffer with an explicit format hint ("wav"/"mp3"/
// "ogg"/"flac"); if hint is empty the content magic is sniffed.
[[nodiscard]] std::expected<DecodedAudio, QString> decodeAudioBuffer(std::span<const std::uint8_t> data,
                                                                     const QString& formatHint);

// Simple linear resampler (interleaved int16, preserves channel count).
void resampleLinear(DecodedAudio& audio, int targetRate);

// Downmix any channel count to mono in place (averaging channels).
void downmixToMono(DecodedAudio& audio);

} // namespace aoui::io
