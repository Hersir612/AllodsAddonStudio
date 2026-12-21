#pragma once

// Minimal FMOD FSB5 (version 1) wave-bank writer + reader.
//
// Spec verified byte-for-byte against a real game bank (mbm.bsb); see
// docs/allods_sound_format.md. Pure byte assembly, no deps beyond the stdlib;
// the writer/reader bodies live in fsb5.cpp. Supports the three codecs we can
// author natively:
//   mode 2  = PCM16   (interleaved little-endian 16-bit)
//   mode 11 = MPEG    (MP3 frame stream, from io/mp3_encode.h)
//   mode 15 = Vorbis  (framed packet stream + VORBISDATA chunk, from
//                      io/vorbis_encode.h — the codec real game banks use)

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "base/contracts.h"
#include "io/le_bytes.h"

namespace aoui::io::fsb5 {

// Sample codec, as the FSB5 header spells it. The base type is the header
// field's own width, not the width the three known values would fit in: the
// mode is read straight off untrusted bytes (`Mode(get32(...))` in fsb5.cpp),
// and a narrower base would fold an unknown codec onto a known one instead of
// letting it reach the honest "unsupported" path (guideline-exceptions.md#18).
// NOLINTNEXTLINE(performance-enum-size)
enum class Mode : std::uint32_t { PCM16 = 2, MPEG = 11, Vorbis = 15 };

// Vorbis seek point: the decode position (granule) after a packet plus that
// packet's byte offset within the sample's framed stream.
struct VorbisSeek {
    std::uint32_t granule = 0;
    std::uint32_t offset = 0;
    [[nodiscard]] bool operator==(const VorbisSeek&) const = default;
};

struct Sample {
    std::string name;                  // FSB sample name (stripped, e.g. "Alarm")
    int sampleRate = 44100;
    int channels = 1;                  // 1 or 2
    std::uint32_t numSamples = 0;      // PCM frame count (per channel)
    std::vector<std::uint8_t> data;    // codec payload (PCM16 / MP3 frames / framed Vorbis packets)
    // Vorbis only (chunk type 11 = VORBISDATA): the setup-header CRC32 that the
    // FMOD runtime resolves against its header table, plus one seek entry per
    // full second of audio. See io/vorbis_encode.h.
    std::uint32_t vorbisCrc32 = 0;
    std::vector<VorbisSeek> vorbisSeek;
};

// ---- helpers ---------------------------------------------------------------

using le::put32;
using le::put64;

// ---- writer ----------------------------------------------------------------

// Returns the raw FSB5 file bytes. `guid` is the 16-byte project id stored at
// 0x24 (identifier only; any value loads — defaults to zero).
[[nodiscard]] std::vector<std::uint8_t> write(const std::vector<Sample>& samples, Mode mode,
                                              const std::array<std::uint8_t, 16>& guid = {});

// ---- reader (for tests / verification) -------------------------------------

struct Parsed {
    Mode mode = Mode::PCM16;
    std::vector<Sample> samples;       // .data holds the extracted codec payload
};

// Little-endian reads come from io/le_bytes.h, the one spelling this family of
// formats uses. The header-only .bsb container reader (io/bank_reader.h) peels
// the outer framing with get32 before read() ever sees the FSB5 payload.
using le::get32;
using le::get64;

[[nodiscard]] std::expected<Parsed, std::string> read(std::span<const std::uint8_t> buf);

} // namespace aoui::io::fsb5
