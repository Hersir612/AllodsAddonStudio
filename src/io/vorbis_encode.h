#pragma once

// Encode interleaved 16-bit PCM to an FMOD FSB5 "Vorbis" (mode 15) payload via
// the vendored, version-pinned libvorbis (third_party/audio/libvorbis).
//
// FSB5 Vorbis is a stripped Ogg Vorbis stream: the bank stores no Vorbis
// headers at all, only the CRC32 of the *setup header* packet; the FMOD
// runtime rebuilds the headers by looking that CRC up in an internal table
// generated from stock libvorbis at its standard quality settings. Encoding
// with stock libvorbis at a standard quality therefore produces a bank the
// game can decode (proven against the real game bank mbm.bsb: quality 45/100
// reproduces its stored CRCs exactly — 0x6d1cdf90 @44100 stereo, 0xf2781a42
// @48000 stereo). See docs/allods_sound_format.md.
//
// Payload layout (verified against mbm.bsb):
//   stream  = { u16le packetSize, packet bytes }* , u16le 0 terminator
//   seek    = one fsb5::VorbisSeek entry per full second of audio: for target
//             k*rate, the entry names the packet P after which the decode
//             position is still < k*rate but the next packet crosses it
//             (granule = position after P, offset = P's byte offset).
// Implementation in vorbis_encode.cpp.

#include <cstdint>
#include <expected>
#include <span>
#include <vector>

#include <QString>

#include "io/fsb5.h"

namespace aoui::io {

// A successfully encoded FSB5 Vorbis sample payload.
struct VorbisStream {
    std::vector<std::uint8_t> data;        // framed packet stream (see header comment)
    std::uint32_t setupCrc32 = 0;          // CRC32 of the setup-header packet (FMOD table key)
    std::vector<fsb5::VorbisSeek> seekTable;
};

// FMOD's header table only covers the standard sample-rate list, so callers
// must resample to one of these before encoding (mirrors nearestShineSampleRate).
[[nodiscard]] int nearestVorbisSampleRate(int rate);

// Encode. `pcm` is interleaved int16 of length frames*channels (1 or 2
// channels). `quality` is the FMOD Designer 1..100 scale (= libvorbis VBR
// quality/100); 45 is the setting the real game banks were built with.
[[nodiscard]] std::expected<VorbisStream, QString> encodeVorbis(std::span<const std::int16_t> pcm,
                                                                int rate, int channels, int quality);

// Decode a framed FSB5 Vorbis stream to interleaved PCM. Rebuilds the Vorbis
// headers the same way the FMOD runtime does: scans stock libvorbis quality
// settings for a setup header whose CRC32 matches `setupCrc32`. Works on our
// own banks and on real game banks. `numSamples` caps the output (the lapped
// tail exceeds it); a stream shorter than advertised is tolerated (the caller
// sees the returned size).
[[nodiscard]] std::expected<std::vector<std::int16_t>, QString> decodeVorbisStream(
    std::span<const std::uint8_t> data, int rate, int channels, std::uint32_t setupCrc32,
    std::uint32_t numSamples);

} // namespace aoui::io
