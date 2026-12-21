#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ranges>
#include <span>
#include <vector>

// DXT1 / DXT5 block compression -- the inverse of dxt.h's decoders, laid out so a
// round-trip (compress then decompress) reproduces the block bytes those decoders
// expect. Endpoints are chosen along the block's principal colour axis (PCA).
// Input pixels are 0xAARRGGBB (QImage ARGB32).
namespace aoui::io::dxt {

namespace encdetail {

[[nodiscard]] constexpr int clamp8(int v) { return std::clamp(v, 0, 255); }

// Quantize an 8-bit channel to rgb565, then expand back exactly as dxt.h's
// rgb565() does, so index selection uses the colors the decoder will produce.
constexpr std::uint16_t to565(int r, int g, int b) {
    const auto r5 = static_cast<unsigned>((r * 31 + 127) / 255),
               g6 = static_cast<unsigned>((g * 63 + 127) / 255),
               b5 = static_cast<unsigned>((b * 31 + 127) / 255);
    return static_cast<std::uint16_t>((r5 << 11u) | (g6 << 5u) | b5);
}
constexpr void from565(std::uint16_t c, int& r, int& g, int& b) {
    const unsigned bits = c;
    const unsigned r8 = (bits & 0xf800u) >> 8u;
    const unsigned g8 = (bits & 0x07e0u) >> 3u;
    const unsigned b8 = (bits & 0x001fu) << 3u;
    r = static_cast<int>(r8 | (r8 >> 5u));
    g = static_cast<int>(g8 | (g8 >> 6u));
    b = static_cast<int>(b8 | (b8 >> 5u));
}

// Whether `rgba` really holds the w*h pixels the geometry promises -- the
// encoder's half of dxt.h's blocksFit(), and what lets gatherBlock() address a
// clamped (x, y) without a check of its own.
[[nodiscard]] inline bool pixelsFit(std::span<const std::uint32_t> rgba, int w, int h) {
    return w > 0 && h > 0 &&
           rgba.size() >= static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
}

// Read a 4x4 block into 16 RGBA pixels (clamping reads at the image edge).
// `rgba` is w*h long -- the compressors below refuse anything shorter, which is
// what makes the clamped (x, y) here an address inside it.
inline void gatherBlock(std::span<const std::uint32_t> rgba, int w, int h, int bx, int by,
                        std::array<std::uint32_t, 16>& px) {
    for (auto&& [i, slot] : std::views::enumerate(px)) {
        const int x = std::min(bx * 4 + static_cast<int>(i % 4), w - 1);
        const int y = std::min(by * 4 + static_cast<int>(i / 4), h - 1);
        const std::size_t at =
            static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        slot = rgba.subspan(at).front();
    }
}

inline void writeU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>(v >> 8u));
}

// One 8-bit RGB colour of a block's four-entry palette.
struct PaletteColor {
    int r = 0, g = 0, b = 0;
};

// A block's two 8-bit RGB colour endpoints (max end, then min end).
struct Endpoints {
    int maxR = 0, maxG = 0, maxB = 0;
    int minR = 0, minG = 0, minB = 0;
};

// The 8-bit RGB colour endpoints for a block, chosen along its principal colour
// axis (PCA). The axis is the dominant eigenvector of the RGB covariance matrix
// (a few power-iteration steps); endpoints sit at the extreme projections, pulled
// in slightly. This tracks diagonal colour spreads that an axis-aligned bounding
// box misfits, cutting block error markedly. Falls back to the mean when the
// block is (near-)solid.
[[nodiscard]] inline Endpoints endpoints(const std::array<std::uint32_t, 16>& px) {
    Endpoints ep;
    auto& [maxR, maxG, maxB, minR, minG, minB] = ep;
    float mr = 0, mg = 0, mb = 0;
    int bxMaxR = 0, bxMaxG = 0, bxMaxB = 0, bxMinR = 255, bxMinG = 255, bxMinB = 255;
    for (const std::uint32_t pixel : px) {
        const int r = static_cast<int>((pixel >> 16u) & 0xffu),
                  g = static_cast<int>((pixel >> 8u) & 0xffu), b = static_cast<int>(pixel & 0xffu);
        mr += static_cast<float>(r); mg += static_cast<float>(g); mb += static_cast<float>(b);
        bxMaxR = std::max(bxMaxR, r); bxMaxG = std::max(bxMaxG, g); bxMaxB = std::max(bxMaxB, b);
        bxMinR = std::min(bxMinR, r); bxMinG = std::min(bxMinG, g); bxMinB = std::min(bxMinB, b);
    }
    mr /= 16; mg /= 16; mb /= 16;

    // Covariance of the centred colours (symmetric; 6 unique terms).
    float cxx = 0, cyy = 0, czz = 0, cxy = 0, cxz = 0, cyz = 0;
    for (const std::uint32_t pixel : px) {
        const float dr = static_cast<float>((pixel >> 16u) & 0xffu) - mr,
                    dg = static_cast<float>((pixel >> 8u) & 0xffu) - mg,
                    db = static_cast<float>(pixel & 0xffu) - mb;
        cxx += dr * dr; cyy += dg * dg; czz += db * db;
        cxy += dr * dg; cxz += dr * db; cyz += dg * db;
    }

    // Power-iterate for the dominant eigenvector, seeded from the bbox diagonal.
    auto vx = static_cast<float>(bxMaxR - bxMinR), vy = static_cast<float>(bxMaxG - bxMinG),
         vz = static_cast<float>(bxMaxB - bxMinB);
    if (vx == 0 && vy == 0 && vz == 0) { // solid block
        maxR = minR = static_cast<int>(std::floor(mr + 0.5f));
        maxG = minG = static_cast<int>(std::floor(mg + 0.5f));
        maxB = minB = static_cast<int>(std::floor(mb + 0.5f));
        return ep;
    }
    for (int it = 0; it < 8; ++it) {
        const float nx = cxx * vx + cxy * vy + cxz * vz;
        const float ny = cxy * vx + cyy * vy + cyz * vz;
        const float nz = cxz * vx + cyz * vy + czz * vz;
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-4f)
            break; // covariance ~0 -> keep the seed direction
        vx = nx / len; vy = ny / len; vz = nz / len;
    }

    // Project every pixel onto the axis; endpoints are the extreme projections.
    float tMin = 1e9f, tMax = -1e9f;
    for (const std::uint32_t pixel : px) {
        const float t = (static_cast<float>((pixel >> 16u) & 0xffu) - mr) * vx +
                        (static_cast<float>((pixel >> 8u) & 0xffu) - mg) * vy +
                        (static_cast<float>(pixel & 0xffu) - mb) * vz;
        tMin = std::min(tMin, t); tMax = std::max(tMax, t);
    }
    const float inset = (tMax - tMin) * (1.0f / 16.0f);
    tMax -= inset; tMin += inset;
    // std::floor over the same `+ 0.5f` sum, not lround: the encoder's block
    // bytes are compared byte-for-byte by the round-trip test, and lround would
    // disagree with the old truncation whenever `v + 0.5f` rounds up across an
    // integer in float arithmetic. floor(v + 0.5f) is that expression exactly,
    // and below zero clamp8 flattens the trunc/floor difference anyway.
    maxR = clamp8(static_cast<int>(std::floor(mr + vx * tMax + 0.5f)));
    maxG = clamp8(static_cast<int>(std::floor(mg + vy * tMax + 0.5f)));
    maxB = clamp8(static_cast<int>(std::floor(mb + vz * tMax + 0.5f)));
    minR = clamp8(static_cast<int>(std::floor(mr + vx * tMin + 0.5f)));
    minG = clamp8(static_cast<int>(std::floor(mg + vy * tMin + 0.5f)));
    minB = clamp8(static_cast<int>(std::floor(mb + vz * tMin + 0.5f)));
    return ep;
}

// Whether the two endpoints of a colour block may come out in either order.
// DXT1 reads q0 <= q1 as "three colours and transparent", so an opaque DXT1
// block has to force q0 > q1; in DXT5 the colour block is four-colour anyway.
enum class ColourOrder : std::uint8_t { AsFound, ForceFourColour };

// Emit the 8-byte colour block: q0, q1, then the 32-bit 2-bit-index field.
inline void colorBlock(std::vector<std::uint8_t>& out, const std::array<std::uint32_t, 16>& px,
                       ColourOrder order) {
    const Endpoints ep = endpoints(px);
    std::uint16_t c0 = to565(ep.maxR, ep.maxG, ep.maxB), c1 = to565(ep.minR, ep.minG, ep.minB);
    if (order == ColourOrder::ForceFourColour && c0 <= c1) {
        if (c0 == c1) { // solid block: nudge so q0>q1 keeps 4-colour mode
            if (c1 > 0) --c1; else ++c0;
        } else {
            std::swap(c0, c1);
        }
    }
    // The four colours the decoder will produce, as it produces them. One array
    // of triples rather than three parallel arrays: the palette is walked as a
    // whole (below), and structured bindings name the four entries without a
    // subscript apiece.
    std::array<PaletteColor, 4> pal{};
    auto& [e0, e1, mid0, mid1] = pal;
    from565(c0, e0.r, e0.g, e0.b);
    from565(c1, e1.r, e1.g, e1.b);
    mid0 = {.r = (e0.r * 2 + e1.r) / 3, .g = (e0.g * 2 + e1.g) / 3, .b = (e0.b * 2 + e1.b) / 3};
    mid1 = {.r = (e0.r + e1.r * 2) / 3, .g = (e0.g + e1.g * 2) / 3, .b = (e0.b + e1.b * 2) / 3};
    std::uint32_t idx = 0;
    for (const auto [i, pixel] : std::views::enumerate(px)) {
        const int r = static_cast<int>((pixel >> 16u) & 0xffu),
                  g = static_cast<int>((pixel >> 8u) & 0xffu), b = static_cast<int>(pixel & 0xffu);
        int best = 0, bestD = std::numeric_limits<int>::max();
        for (const auto [k, c] : std::views::enumerate(pal)) {
            const int d = (r - c.r) * (r - c.r) + (g - c.g) * (g - c.g) + (b - c.b) * (b - c.b);
            if (d < bestD) { bestD = d; best = static_cast<int>(k); }
        }
        idx |= static_cast<std::uint32_t>(best) << static_cast<unsigned>(2 * i);
    }
    writeU16(out, c0);
    writeU16(out, c1);
    out.push_back(static_cast<std::uint8_t>(idx & 0xffu));
    out.push_back(static_cast<std::uint8_t>((idx >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((idx >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((idx >> 24u) & 0xffu));
}

} // namespace encdetail

// DXT1: 8 bytes/block, opaque 4-colour. Alpha is discarded.
[[nodiscard]] inline std::vector<std::uint8_t> compressDXT1(std::span<const std::uint32_t> rgba, int w, int h) {
    using namespace encdetail;
    if (!pixelsFit(rgba, w, h))
        return {};
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>((w + 3) / 4) * static_cast<std::size_t>((h + 3) / 4) * 8);
    std::array<std::uint32_t, 16> px{};
    for (int by = 0; by < (h + 3) / 4; ++by)
        for (int bx = 0; bx < (w + 3) / 4; ++bx) {
            gatherBlock(rgba, w, h, bx, by, px);
            colorBlock(out, px, ColourOrder::ForceFourColour);
        }
    return out;
}

// DXT5: 16 bytes/block. Alpha block (a0>a1 8-value mode) + a 4-colour block.
[[nodiscard]] inline std::vector<std::uint8_t> compressDXT5(std::span<const std::uint32_t> rgba, int w, int h) {
    using namespace encdetail;
    if (!pixelsFit(rgba, w, h))
        return {};
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>((w + 3) / 4) * static_cast<std::size_t>((h + 3) / 4) *
                16);
    std::array<std::uint32_t, 16> px{};
    for (int by = 0; by < (h + 3) / 4; ++by)
        for (int bx = 0; bx < (w + 3) / 4; ++bx) {
            gatherBlock(rgba, w, h, bx, by, px);
            int aMax = 0, aMin = 255;
            for (const std::uint32_t pixel : px) {
                const int a = static_cast<int>((pixel >> 24u) & 0xffu);
                aMax = std::max(aMax, a);
                aMin = std::min(aMin, a);
            }
            const int a0 = aMax, a1 = aMin; // a0>=a1 -> 8-value interpolation
            // The eight-value table of the format, written out -- the same rows
            // dxt.h's decoder reads back. Solid alpha takes the whole array.
            std::array<int, 8> pal{};
            if (a0 > a1)
                pal = {a0, a1,
                       (a0 * 6 + a1 * 1) / 7, (a0 * 5 + a1 * 2) / 7, (a0 * 4 + a1 * 3) / 7,
                       (a0 * 3 + a1 * 4) / 7, (a0 * 2 + a1 * 5) / 7, (a0 * 1 + a1 * 6) / 7};
            else
                pal.fill(a0); // solid alpha: a0 == a1, so every entry is a0
            std::uint64_t abits = 0;
            for (const auto [i, pixel] : std::views::enumerate(px)) {
                const int a = static_cast<int>((pixel >> 24u) & 0xffu);
                int best = 0, bestD = std::numeric_limits<int>::max();
                for (const auto [k, level] : std::views::enumerate(pal)) {
                    const int d = (a - level) * (a - level);
                    if (d < bestD) { bestD = d; best = static_cast<int>(k); }
                }
                abits |= static_cast<std::uint64_t>(best) << static_cast<unsigned>(3 * i);
            }
            out.push_back(static_cast<std::uint8_t>(a0));
            out.push_back(static_cast<std::uint8_t>(a1));
            for (unsigned b = 0; b < 6u; ++b) // 48-bit alpha index field, little-endian
                out.push_back((abits >> (8u * b)) & 0xffu);
            colorBlock(out, px, ColourOrder::AsFound); // DXT5 colour is always 4-colour
        }
    return out;
}

} // namespace aoui::io::dxt
