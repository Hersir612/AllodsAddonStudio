#pragma once

// zlib container helpers for the Allods sound bank blobs. Both `.bsb` and `.bev`
// are a single zlib stream (compress2 / Z_BEST_COMPRESSION, adler32) wrapping a
// small header + payload — the same family as the texture `.bin`
// (io/texture_import.h). See docs/allods_sound_format.md.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <zlib.h>

#include "io/zlib_inflate.h"

namespace aoui::io {

[[nodiscard]] inline std::vector<std::uint8_t> zlibDeflate(std::span<const std::uint8_t> data) {
    uLongf clen = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> out(clen);
    if (compress2(out.data(), &clen, data.data(), static_cast<uLong>(data.size()),
                  Z_BEST_COMPRESSION) != Z_OK)
        return {};
    out.resize(clen);
    return out;
}

// The most a sound bank may inflate to. The client's own blobs stay near
// 5 MB (measured 2026-10-16: all 1458 .bsb/.bev in its paks inflated, the
// largest payload 5,257,456 bytes, SFX/Spells/Sounds.bev); the cap matches the
// pak and texture readers' 64 MiB and leaves room for an addon's bank of long
// music. A blob that inflates past it is refused rather than allowed to eat
// the memory a zlib bomb asks for.
inline constexpr std::size_t kMaxSoundPayload = std::size_t{64} * 1024 * 1024;

// Inflate a zlib stream when the decompressed size is not known up front.
[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> zlibInflate(std::span<const std::uint8_t> data) {
    auto out = inflateAll<std::vector<std::uint8_t>>(data, ZlibFraming::Zlib, kMaxSoundPayload);
    if (!out)
        return std::nullopt;
    return std::move(*out);
}

inline void put32le(std::vector<std::uint8_t>& v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x));
    v.push_back(static_cast<std::uint8_t>(x >> 8u));
    v.push_back(static_cast<std::uint8_t>(x >> 16u));
    v.push_back(static_cast<std::uint8_t>(x >> 24u));
}

// `.bsb` = zlib( [u32 fsbSize] + rawFSB5 ).
[[nodiscard]] inline std::vector<std::uint8_t> wrapBsb(const std::vector<std::uint8_t>& fsb) {
    std::vector<std::uint8_t> payload;
    payload.reserve(fsb.size() + 4);
    put32le(payload, static_cast<std::uint32_t>(fsb.size()));
    payload.insert(payload.end(), fsb.begin(), fsb.end());
    return zlibDeflate(payload);
}

// `.bev` = zlib( [16-byte header] + rawFEV ). Header = magic, capacity(round-up
// to 4096), constant 1, hash. See io/fev.h for hash derivation.
[[nodiscard]] inline std::vector<std::uint8_t> wrapBev(const std::vector<std::uint8_t>& fev, std::uint32_t hash) {
    std::vector<std::uint8_t> payload;
    payload.reserve(fev.size() + 16);
    put32le(payload, 0x45251610u);                             // magic
    const std::uint32_t cap =
        (static_cast<std::uint32_t>(fev.size()) + 0xFFFu) & ~0xFFFu; // round up to 4096
    put32le(payload, cap);
    put32le(payload, 1u);
    put32le(payload, hash);
    payload.insert(payload.end(), fev.begin(), fev.end());
    return zlibDeflate(payload);
}

} // namespace aoui::io
