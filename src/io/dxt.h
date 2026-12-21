#pragma once

#include <array>
#include <cstdint>
#include <ranges>
#include <span>
#include <vector>

#include "io/le_bytes.h"

// DXT1/3/5 block decompression, ported from the C# DxtDecoder. Output pixels are
// 0xAARRGGBB; on a little-endian host that is BGRA byte order in memory, which
// matches QImage::Format_ARGB32 directly.
namespace aoui::io::dxt {

namespace detail {

// The field readers take a FIXED-EXTENT span, so the width of the read is part
// of the type: `p + 2` and `p[1]` become first<2>()/last<2>()/back(), the offset
// is checked by the compiler, and the block window itself is cut once (below)
// out of the span whose size blocksFit() already vouched for.
// The byte order is io/le_bytes.h's; the names stay as the decoder reads.
[[nodiscard]] constexpr std::uint32_t read16(std::span<const std::uint8_t, 2> p) noexcept {
    return io::le::get16(p);
}
[[nodiscard]] constexpr std::uint32_t read32(std::span<const std::uint8_t, 4> p) noexcept {
    return io::le::get32(p);
}
[[nodiscard]] constexpr std::uint64_t read64(std::span<const std::uint8_t, 8> p) noexcept {
    return io::le::get64(p);
}

inline std::uint32_t packColor(int r, int g, int b, int a) {
    return (static_cast<std::uint32_t>(a) << 24u) | (static_cast<std::uint32_t>(r) << 16u) |
           (static_cast<std::uint32_t>(g) << 8u) | static_cast<std::uint32_t>(b);
}

inline void rgb565(std::uint32_t c, int& r, int& g, int& b) {
    const std::uint32_t r8 = (c & 0xf800u) >> 8u;
    const std::uint32_t g8 = (c & 0x07e0u) >> 3u;
    const std::uint32_t b8 = (c & 0x001fu) << 3u;
    r = static_cast<int>(r8 | (r8 >> 5u));
    g = static_cast<int>(g8 | (g8 >> 6u));
    b = static_cast<int>(b8 | (b8 >> 5u));
}

inline void place(std::vector<std::uint32_t>& out, int width, int height, int s, int t, int i,
                  std::uint32_t color) {
    const int x = s * 4 + i % 4;
    const int y = t * 4 + i / 4;
    if (x >= width || y >= height)
        return;
    // `out` is width*height long and the guard above put (x, y) inside it; the
    // subspan spells that bound instead of trusting a bare subscript.
    const std::size_t at =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
    std::span{out}.subspan(at).front() = color;
}

// Whether `in` holds the block payload the geometry promises. The historical
// crash here was exactly a descriptor whose width/height outran its .bin — a
// heap over-read that faulted on strict allocators. Every caller checks too;
// carrying the size in the parameter type keeps the contract where it cannot
// be forgotten, and this one refusal backs it up.
[[nodiscard]] inline bool blocksFit(std::span<const std::uint8_t> in, int width, int height,
                                    std::size_t bytesPerBlock) {
    if (width <= 0 || height <= 0)
        return false;
    const std::size_t bcw = (static_cast<std::size_t>(width) + 3) / 4;
    const std::size_t bch = (static_cast<std::size_t>(height) + 3) / 4;
    return in.size() >= bcw * bch * bytesPerBlock;
}

} // namespace detail

[[nodiscard]] inline std::vector<std::uint32_t> decompressDXT1(std::span<const std::uint8_t> data,
                                                               int width, int height) {
    using namespace detail;
    if (!blocksFit(data, width, height, 8))
        return {};
    std::vector<std::uint32_t> out(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
    const int bcw = (width + 3) / 4, bch = (height + 3) / 4;
    std::array<std::uint32_t, 4> colors{};
    for (int t = 0, off = 0; t < bch; ++t) {
        for (int s = 0; s < bcw; ++s, off += 8) {
            // blocksFit() counted bcw*bch blocks of 8 bytes into `data`, so this
            // 8-byte window is inside it; from here the extents are the type's.
            const std::span<const std::uint8_t, 8> block =
                data.subspan(static_cast<std::size_t>(off)).first<8>();
            int r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
            const std::uint32_t q0 = read16(block.first<2>());
            const std::uint32_t q1 = read16(block.subspan<2, 2>());
            rgb565(q0, r0, g0, b0);
            rgb565(q1, r1, g1, b1);
            const std::uint32_t c0 = packColor(r0, g0, b0, 255);
            const std::uint32_t c1 = packColor(r1, g1, b1, 255);
            // q0 > q1 is the four-colour mode; otherwise three colours and a
            // transparent fourth. Whole-array assignment, so the four slots are
            // named by position instead of by four subscripts.
            if (q0 > q1)
                colors = {c0, c1,
                          packColor((r0 * 2 + r1) / 3, (g0 * 2 + g1) / 3, (b0 * 2 + b1) / 3, 255),
                          packColor((r0 + r1 * 2) / 3, (g0 + g1 * 2) / 3, (b0 + b1 * 2) / 3, 255)};
            else
                colors = {c0, c1, packColor((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 255), 0};
            std::uint32_t d = read32(block.subspan<4, 4>());
            for (int i = 0; i < 16; ++i, d >>= 2u)
                place(out, width, height, s, t, i, std::span{colors}.subspan(d & 3u).front());
        }
    }
    return out;
}

[[nodiscard]] inline std::vector<std::uint32_t> decompressDXT3(std::span<const std::uint8_t> data,
                                                               int width, int height) {
    using namespace detail;
    if (!blocksFit(data, width, height, 16))
        return {};
    std::vector<std::uint32_t> out(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
    const int bcw = (width + 3) / 4, bch = (height + 3) / 4;
    std::array<std::uint32_t, 4> colors{};
    std::array<std::uint32_t, 16> alphas{};
    for (int t = 0, off = 0; t < bch; ++t) {
        for (int s = 0; s < bcw; ++s, off += 16) {
            // blocksFit() vouched for bcw*bch blocks of 16 bytes; the window is
            // cut once and every field below is a compile-time offset into it.
            const std::span<const std::uint8_t, 16> block =
                data.subspan(static_cast<std::size_t>(off)).first<16>();
            for (std::size_t i = 0; i < 4; ++i) {
                std::uint32_t a = read16(block.subspan(i * 2).first<2>());
                // Four 4-bit alphas per byte pair, low nibble first -- the same
                // order the >>0 / >>4 / >>8 / >>12 reads spelled out.
                for (std::uint32_t& slot : std::span{alphas}.subspan(i * 4).first<4>()) {
                    slot = ((a & 0xFu) * 0x11u) << 24u;
                    a >>= 4u;
                }
            }
            int r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
            rgb565(read16(block.subspan<8, 2>()), r0, g0, b0);
            rgb565(read16(block.subspan<10, 2>()), r1, g1, b1);
            colors = {packColor(r0, g0, b0, 0), packColor(r1, g1, b1, 0),
                      packColor((r0 * 2 + r1) / 3, (g0 * 2 + g1) / 3, (b0 * 2 + b1) / 3, 0),
                      packColor((r0 + r1 * 2) / 3, (g0 + g1 * 2) / 3, (b0 + b1 * 2) / 3, 0)};
            std::uint32_t d = read32(block.subspan<12, 4>());
            // One alpha per pixel, in pixel order -- so the walk IS the alpha
            // table and the pixel index comes along with it.
            for (const auto [i, alpha] : std::views::enumerate(alphas)) {
                place(out, width, height, s, t, static_cast<int>(i),
                      std::span{colors}.subspan(d & 3u).front() | alpha);
                d >>= 2u;
            }
        }
    }
    return out;
}

[[nodiscard]] inline std::vector<std::uint32_t> decompressDXT5(std::span<const std::uint8_t> data,
                                                               int width, int height) {
    using namespace detail;
    if (!blocksFit(data, width, height, 16))
        return {};
    std::vector<std::uint32_t> out(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
    const int bcw = (width + 3) / 4, bch = (height + 3) / 4;
    std::array<std::uint32_t, 4> colors{};
    std::array<int, 8> alphas{};
    for (int t = 0, off = 0; t < bch; ++t) {
        for (int s = 0; s < bcw; ++s, off += 16) {
            // blocksFit() vouched for bcw*bch blocks of 16 bytes; the window is
            // cut once and every field below is a compile-time offset into it.
            const std::span<const std::uint8_t, 16> block =
                data.subspan(static_cast<std::size_t>(off)).first<16>();
            const std::span<const std::uint8_t, 2> ends = block.first<2>();
            const int a0 = ends.front(), a1 = ends.back();
            // The two interpolation tables of the format, written out: a0 > a1
            // is the eight-value mode, otherwise six values plus 0 and 255.
            if (a0 > a1)
                alphas = {a0, a1,
                          (a0 * 6 + a1 * 1) / 7, (a0 * 5 + a1 * 2) / 7, (a0 * 4 + a1 * 3) / 7,
                          (a0 * 3 + a1 * 4) / 7, (a0 * 2 + a1 * 5) / 7, (a0 * 1 + a1 * 6) / 7};
            else
                alphas = {a0, a1,
                          (a0 * 4 + a1 * 1) / 5, (a0 * 3 + a1 * 2) / 5, (a0 * 2 + a1 * 3) / 5,
                          (a0 * 1 + a1 * 4) / 5, 0, 255};
            int r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
            rgb565(read16(block.subspan<8, 2>()), r0, g0, b0);
            rgb565(read16(block.subspan<10, 2>()), r1, g1, b1);
            colors = {packColor(r0, g0, b0, 0), packColor(r1, g1, b1, 0),
                      packColor((r0 * 2 + r1) / 3, (g0 * 2 + g1) / 3, (b0 * 2 + b1) / 3, 0),
                      packColor((r0 + r1 * 2) / 3, (g0 + g1 * 2) / 3, (b0 + b1 * 2) / 3, 0)};
            std::uint64_t da = read64(block.first<8>()) >> 16u;
            std::uint32_t dc = read32(block.subspan<12, 4>());
            for (int i = 0; i < 16; ++i, da >>= 3u, dc >>= 2u) {
                // The 3-bit and 2-bit masks ARE the bound of the two tables.
                const int alpha = std::span{alphas}.subspan(da & 7u).front();
                place(out, width, height, s, t, i,
                      (static_cast<std::uint32_t>(alpha) << 24u) |
                          std::span{colors}.subspan(dc & 3u).front());
            }
        }
    }
    return out;
}

} // namespace aoui::io::dxt
