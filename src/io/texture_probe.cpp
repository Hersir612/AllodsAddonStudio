#include "io/texture_probe.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include "io/dxt.h"
#include "io/texture_loader.h"

namespace aoui::io {

namespace detail {

int pixelDelta(std::uint32_t a, std::uint32_t b) {
    int sum = 0;
    for (unsigned shift = 0; shift < 32u; shift += 8u)
        sum += std::abs(static_cast<int>((a >> shift) & 0xffu) -
                        static_cast<int>((b >> shift) & 0xffu));
    return sum;
}

std::vector<std::uint32_t> blockAverages(std::span<const std::uint8_t> blocks, int blocksWide,
                                         int blocksHigh, int stride, int colourAt) {
    const std::size_t count =
        static_cast<std::size_t>(blocksWide) * static_cast<std::size_t>(blocksHigh);
    std::vector<std::uint32_t> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at =
            i * static_cast<std::size_t>(stride) + static_cast<std::size_t>(colourAt);
        // A candidate geometry only exists when its blocks tile the payload
        // exactly (enumerateCandidates), so block i's colour pair is inside
        // `blocks`; a payload that does not tile refuses here rather than read
        // past the end -- the bytes came out of a game file.
        if (at + 4 > blocks.size())
            break;
        const std::span<const std::uint8_t, 4> pair = blocks.subspan(at).first<4>();
        int r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
        dxt::detail::rgb565(dxt::detail::read16(pair.first<2>()), r0, g0, b0);
        dxt::detail::rgb565(dxt::detail::read16(pair.last<2>()), r1, g1, b1);
        out.push_back(dxt::detail::packColor((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 255));
    }
    return out;
}

double gridVariation(std::span<const std::uint32_t> grid, int wide, int high) {
    long long horizontal = 0, vertical = 0;
    long long horizontalCount = 0, verticalCount = 0;
    const auto stride = static_cast<std::size_t>(wide);
    // A grid shorter than the geometry it claims is a refusal, not a read past
    // the end: `grid` is derived from a game file's payload. (wide/high <= 0
    // already returned max below, through the zero counts.)
    if (wide <= 0 || high <= 0 || grid.size() < stride * static_cast<std::size_t>(high))
        return std::numeric_limits<double>::max();
    // The row subspan carries the width, so neighbours are named inside it.
    for (int y = 0; y < high; ++y) {
        const std::span<const std::uint32_t> row =
            grid.subspan(static_cast<std::size_t>(y) * stride, stride);
        for (int x = 0; x + 1 < wide; ++x, ++horizontalCount)
            horizontal += pixelDelta(row.subspan(static_cast<std::size_t>(x)).front(),
                                     row.subspan(static_cast<std::size_t>(x) + 1).front());
    }
    for (int y = 0; y + 1 < high; ++y) {
        const std::span<const std::uint32_t> rowPair =
            grid.subspan(static_cast<std::size_t>(y) * stride, stride * 2);
        for (int x = 0; x < wide; ++x, ++verticalCount)
            vertical += pixelDelta(rowPair.subspan(static_cast<std::size_t>(x)).front(),
                                   rowPair.subspan(stride + static_cast<std::size_t>(x)).front());
    }
    if (horizontalCount == 0 || verticalCount == 0)
        return std::numeric_limits<double>::max();
    return (static_cast<double>(horizontal) / static_cast<double>(horizontalCount) +
            static_cast<double>(vertical) / static_cast<double>(verticalCount)) /
           2.0;
}

double seamRatio(std::span<const std::uint32_t> pixels, int width, int height) {
    long long across = 0, inside = 0, acrossCount = 0, insideCount = 0;
    const auto tally = [&](int delta, bool onSeam) {
        if (onSeam) {
            across += delta;
            ++acrossCount;
        } else {
            inside += delta;
            ++insideCount;
        }
    };
    const auto stride = static_cast<std::size_t>(width);
    // Same refusal as gridVariation: a decoder that turned the payload down
    // hands back an EMPTY pixel buffer, and that must not be indexed.
    if (width <= 0 || height <= 0 || pixels.size() < stride * static_cast<std::size_t>(height))
        return std::numeric_limits<double>::max();
    for (int y = 0; y < height; ++y) {
        const std::span<const std::uint32_t> row =
            pixels.subspan(static_cast<std::size_t>(y) * stride, stride);
        for (int x = 0; x + 1 < width; ++x)
            tally(pixelDelta(row.subspan(static_cast<std::size_t>(x)).front(),
                             row.subspan(static_cast<std::size_t>(x) + 1).front()),
                  x % 4 == 3);
    }
    for (int y = 0; y + 1 < height; ++y) {
        const std::span<const std::uint32_t> rowPair =
            pixels.subspan(static_cast<std::size_t>(y) * stride, stride * 2);
        for (int x = 0; x < width; ++x)
            tally(pixelDelta(rowPair.subspan(static_cast<std::size_t>(x)).front(),
                             rowPair.subspan(stride + static_cast<std::size_t>(x)).front()),
                  y % 4 == 3);
    }
    if (acrossCount == 0 || insideCount == 0)
        return std::numeric_limits<double>::max();
    return (static_cast<double>(across) / static_cast<double>(acrossCount)) /
           std::max(static_cast<double>(inside) / static_cast<double>(insideCount), kSeamEpsilon);
}

std::vector<Candidate> enumerateCandidates(std::size_t payload) {
    std::vector<Candidate> out;
    for (const int bytesPerBlock : {8, 16}) {
        if (payload % static_cast<std::size_t>(bytesPerBlock) != 0)
            continue;
        const std::size_t blocks = payload / static_cast<std::size_t>(bytesPerBlock);
        if (blocks < 4)
            continue;
        for (std::size_t wide = 1; wide <= blocks; wide *= 2) {
            if (blocks % wide != 0)
                continue;
            const std::size_t high = blocks / wide;
            if (wide < 2 || high < 2)
                continue;
            const auto longer = static_cast<double>(std::max(wide, high));
            const auto shorter = static_cast<double>(std::min(wide, high));
            if (longer / shorter > static_cast<double>(kMaxAspect))
                continue;
            out.push_back(Candidate{.width = static_cast<int>(wide) * 4,
                                    .height = static_cast<int>(high) * 4,
                                    .bytesPerBlock = bytesPerBlock});
        }
    }
    return out;
}

} // namespace detail

std::optional<QByteArray> inflateTexturePayload(const QByteArray& fileBytes) {
    constexpr qsizetype kHeaderSize = 8;
    // A zlib header, not one particular spelling of it: the game's own files
    // are 78 9C, but this editor's importer writes 78 DA (level 9) and other
    // levels give 78 01 / 78 5E. Check what zlib actually specifies -- the
    // 32K-window method byte, and the two bytes forming a multiple of 31.
    constexpr int kDeflate32K = 0x78;
    constexpr int kZlibCheckModulus = 31;
    if (fileBytes.size() < 2 + kHeaderSize)
        return std::nullopt;
    const int cmf = static_cast<std::uint8_t>(fileBytes.at(0));
    const int flg = static_cast<std::uint8_t>(fileBytes.at(1));
    if (cmf != kDeflate32K || (cmf * 256 + flg) % kZlibCheckModulus != 0)
        return std::nullopt;
    std::optional<QByteArray> inflated =
        rawInflate(QByteArrayView{fileBytes}.sliced(2), kMaxTexturePayload);
    if (!inflated || inflated->size() < kHeaderSize)
        return std::nullopt;
    // byte aliasing: the mip header is read as bytes over the same storage. The
    // size check above is what lets the two fixed-extent windows below exist
    // (см. docs/guideline-exceptions.md#14).
    const std::span<const std::uint8_t> body{
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        reinterpret_cast<const std::uint8_t*>(inflated->constData()),
        static_cast<std::size_t>(inflated->size())};
    if (dxt::detail::read32(body.first<4>()) != 0)
        return std::nullopt; // a mip chain, not a single-level UI texture
    if (dxt::detail::read32(body.subspan<4, 4>()) !=
        static_cast<std::uint32_t>(inflated->size() - kHeaderSize))
        return std::nullopt;
    return inflated->sliced(kHeaderSize);
}

std::vector<TextureGuess> probeTextureBlocks(std::span<const std::uint8_t> blocks) {
    std::vector<detail::Candidate> candidates = detail::enumerateCandidates(blocks.size());
    if (candidates.empty())
        return {};

    for (detail::Candidate& c : candidates) {
        const int colourAt = c.bytesPerBlock == 8 ? 0 : 8;
        c.grid = detail::gridVariation(
            detail::blockAverages(blocks, c.width / 4, c.height / 4, c.bytesPerBlock, colourAt),
            c.width / 4, c.height / 4);
    }

    // Order by the cheap score first: it is also the shortlist when the
    // payload is too big to decode every candidate. The ranking passes below
    // all walk `candidates` by index, so they share one span over it -- every
    // index is a position in byGrid/bySeam, which iota filled from its size.
    const std::span<detail::Candidate> byIndex{candidates};
    std::vector<std::size_t> byGrid(candidates.size());
    std::ranges::iota(byGrid, std::size_t{0});
    std::ranges::sort(byGrid, [&](std::size_t a, std::size_t b) {
        return byIndex.subspan(a).front().grid < byIndex.subspan(b).front().grid;
    });

    const std::size_t scored = blocks.size() > static_cast<std::size_t>(kFullProbeBytes)
                                   ? std::min(kSeamCandidates, byGrid.size())
                                   : byGrid.size();
    const std::vector<std::size_t> shortlist(byGrid.begin(),
                                             byGrid.begin() + static_cast<std::ptrdiff_t>(scored));
    for (const std::size_t i : shortlist) {
        detail::Candidate& c = byIndex.subspan(i).front();
        const std::vector<std::uint32_t> pixels =
            c.bytesPerBlock == 8 ? dxt::decompressDXT1(blocks, c.width, c.height)
                                 : dxt::decompressDXT5(blocks, c.width, c.height);
        c.seam = detail::seamRatio(pixels, c.width, c.height);
    }

    // Rank fusion: the sum of the two ranks, nudged by the aspect prior. Two
    // independent symptoms of a wrong width agreeing is a far better signal
    // than either being confident on its own.
    std::vector<std::size_t> bySeam = shortlist;
    std::ranges::sort(bySeam, [&](std::size_t a, std::size_t b) {
        return byIndex.subspan(a).front().seam < byIndex.subspan(b).front().seam;
    });
    std::vector<double> fused(candidates.size(), std::numeric_limits<double>::max());
    std::vector<std::size_t> gridRankOf(candidates.size(), 0);
    const std::span<std::size_t> rankOf{gridRankOf};
    const std::span<double> fusedAt{fused};
    for (const auto [rank, i] : std::views::enumerate(byGrid))
        rankOf.subspan(i).front() = static_cast<std::size_t>(rank);
    for (const auto [rank, i] : std::views::enumerate(bySeam)) {
        const detail::Candidate& c = byIndex.subspan(i).front();
        const auto longer = static_cast<double>(std::max(c.width, c.height));
        const auto shorter = static_cast<double>(std::min(c.width, c.height));
        fusedAt.subspan(i).front() =
            static_cast<double>(rankOf.subspan(i).front() + static_cast<std::size_t>(rank)) +
            kAspectPrior * std::log2(longer / shorter);
    }

    std::vector<TextureGuess> out;
    out.reserve(shortlist.size());
    for (const std::size_t i : shortlist) {
        const detail::Candidate& c = byIndex.subspan(i).front();
        out.push_back(TextureGuess{.width = c.width,
                                   .height = c.height,
                                   .type = c.bytesPerBlock == 8 ? QStringLiteral("DXT1")
                                                                : QStringLiteral("DXT5"),
                                   .score = fusedAt.subspan(i).front()});
    }
    std::ranges::sort(out, [](const TextureGuess& a, const TextureGuess& b) {
        return a.score < b.score;
    });
    if (out.size() > kMaxTextureGuesses)
        out.resize(kMaxTextureGuesses);
    return out;
}

std::vector<TextureGuess> probeTextureGeometry(const QByteArray& fileBytes) {
    const std::optional<QByteArray> payload = inflateTexturePayload(fileBytes);
    if (!payload)
        return {};
    // byte aliasing over the payload (см. docs/guideline-exceptions.md#14)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* blocks = reinterpret_cast<const std::uint8_t*>(payload->constData());
    return probeTextureBlocks(std::span{blocks, static_cast<std::size_t>(payload->size())});
}

} // namespace aoui::io
