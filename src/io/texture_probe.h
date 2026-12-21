#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <vector>

#include <QByteArray>
#include <QString>

#include "io/dxt.h"
#include "io/texture_loader.h"

// Recovering the geometry of an Allods texture whose descriptor is gone.
//
// A .bin lifted out of a client .pak carries nothing but DXT blocks: the
// resource compiler keeps width, height and format in the .(UITexture).xdb,
// and the paks hold no .xdb at all. decodeAllodsTexture takes those three as
// inputs, so without them the editor has a perfectly good decoder and nothing
// to feed it. This is the missing descriptor, reconstructed from the pixels.
//
// It works because the payload size pins w*h to a handful of candidates and
// because a DXT texture decoded at the wrong width falls apart in a way that
// is measurable: blocks that were neighbours in the image stop being
// neighbours, so the seams between 4x4 blocks become discontinuities and the
// coarse block grid stops being smooth. Two scores read those two symptoms and
// their ranks are summed -- the fusion is the load-bearing part, since either
// score alone is markedly worse (the block grid alone measures 82% top-1
// against 87.3% for the pair, over the 765 stock textures whose real
// descriptors are still on disk; the right answer is in the top three 98.4% of
// the time, which is why the UI offers three).
//
// What cannot be recovered: realWidth/realHeight, the crop back from
// power-of-two padding. Nothing in the payload records it, so an image
// reconstructed here keeps the transparent padding the descriptor used to trim.
namespace aoui::io {

// One reading of a payload. `score` fuses the two metrics below; smaller is
// better, and it is comparable only between guesses for the same payload.
struct TextureGuess {
    int width = 0;
    int height = 0;
    QString type; // "DXT1" or "DXT5", ready for decodeAllodsTexture
    double score = 0.0;
};

// At most this many guesses are ranked and returned. Three is what the UI
// offers; the rest are headroom for a caller that wants to widen the choice.
inline constexpr std::size_t kMaxTextureGuesses = 8;
// Beyond this many candidates the expensive score is computed only for the
// most promising few, ranked by the cheap one.
inline constexpr std::size_t kSeamCandidates = 6;
// A payload larger than this only gets the pruned treatment. Every stock UI
// texture is far below it, so the measured accuracy describes the full path.
inline constexpr qsizetype kFullProbeBytes = qsizetype{1024} * 1024;
// A .bin claiming to inflate past this is refused (decompression bomb).
inline constexpr qsizetype kMaxTexturePayload = qsizetype{64} * 1024 * 1024;
// Shapes past this are not textures anyone authored, and admitting them only
// gives the scores degenerate one-block-wide strips to prefer.
inline constexpr int kMaxAspect = 16;
// Weight of the mild "squarer is likelier" prior, in units of rank. Kept well
// under 1 so it only ever breaks ties between equal rank sums.
inline constexpr double kAspectPrior = 0.05;
// Floor for the seam ratio's denominator: a flat texture has no variation
// inside its blocks, and dividing by that is not information.
inline constexpr double kSeamEpsilon = 0.5;

namespace detail {

// Mean absolute difference of two 0xAARRGGBB pixels over all four channels.
[[nodiscard]] int pixelDelta(std::uint32_t a, std::uint32_t b);

// One RGB per 4x4 block, from its two endpoint colours alone -- no index bits,
// no per-pixel expansion. `colourAt` is where the colour half of a block
// starts (0 for DXT1, 8 for DXT3/DXT5).
[[nodiscard]] std::vector<std::uint32_t> blockAverages(std::span<const std::uint8_t> blocks,
                                                       int blocksWide, int blocksHigh,
                                                       int stride, int colourAt);

// Score A: how smooth the coarse block grid is. At the right width, adjacent
// blocks were adjacent in the image and their average colours agree; at the
// wrong width the grid is a shuffle and the differences jump.
[[nodiscard]] double gridVariation(std::span<const std::uint32_t> grid, int wide, int high);

// Score B: how much rougher the image is across 4x4 block boundaries than
// inside them. A real texture is about as continuous either way, so the ratio
// sits near 1; a wrong width tears the image at every block edge.
[[nodiscard]] double seamRatio(std::span<const std::uint32_t> pixels, int width, int height);

struct Candidate {
    int width = 0, height = 0;
    int bytesPerBlock = 0;
    double grid = 0.0, seam = 0.0;
};

// Every (format, width, height) the payload size admits. DXT3 and DXT5 are
// byte-identical in size and cannot be told apart from pixels, so the 16-byte
// form is always reported as DXT5 -- what the corpus overwhelmingly uses and
// what this editor's own importer writes.
[[nodiscard]] std::vector<Candidate> enumerateCandidates(std::size_t payload);

} // namespace detail

// The inflated block data of a .bin, or nothing when the file is not one.
// Rejects a container that is not `78 9c` + raw deflate, an 8-byte header
// whose declared size disagrees with what came out, and -- deliberately -- a
// non-zero first word, which marks a .(Texture) mip chain: that is a different
// geometry problem and guessing it here would be guessing wrong.
[[nodiscard]] std::optional<QByteArray> inflateTexturePayload(const QByteArray& fileBytes);

// Rank every geometry the block data admits, best first. Empty when the size
// admits none.
[[nodiscard]] std::vector<TextureGuess> probeTextureBlocks(std::span<const std::uint8_t> blocks);

// The same, straight from the bytes of a .bin.
[[nodiscard]] std::vector<TextureGuess> probeTextureGeometry(const QByteArray& fileBytes);

} // namespace aoui::io
