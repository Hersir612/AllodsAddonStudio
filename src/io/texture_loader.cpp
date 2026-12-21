#include "io/texture_loader.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QImage>
#include <QString>

#include "io/dxt.h"
#include "io/zlib_inflate.h"

namespace aoui::io {

std::optional<QByteArray> rawInflate(QByteArrayView data, qsizetype maxOut) {
    auto out = inflateAll<QByteArray>(zlibBytes(data), ZlibFraming::Raw,
                                      static_cast<std::size_t>(maxOut)); // maxOut >= 0
    if (!out)
        return std::nullopt;
    return std::move(*out);
}

std::optional<QImage> decodeAllodsTexture(const QByteArray& fileBytes, int width, int height,
                                          int realWidth, int realHeight, const QString& type) {
    if (fileBytes.size() < 2 || !supportedTextureDimensions(width, height))
        return std::nullopt;

    // Bytes per 4x4 block: DXT1 is 8, DXT3/DXT5 are 16. Reject an unknown type.
    int bytesPerBlock = 0;
    if (type == QLatin1String("DXT1"))
        bytesPerBlock = 8;
    else if (type == QLatin1String("DXT3") || type == QLatin1String("DXT5"))
        bytesPerBlock = 16;
    else
        return std::nullopt;
    const std::size_t blocks_wh =
        static_cast<std::size_t>((width + 3) / 4) * static_cast<std::size_t>((height + 3) / 4);
    const std::size_t needed = blocks_wh * static_cast<std::size_t>(bytesPerBlock);

    // The most a well-formed .bin can inflate to: the 8-byte mip header, the
    // level-0 blocks, and a full mip chain down to 1x1 (each level rounded up
    // to whole 4x4 blocks). Capping rawInflate there stops decompression bombs
    // (the same guard idea as UpdatePackage's kMaxUncompressed).
    std::size_t maxInflated = 8;
    for (int lw = width, lh = height;;) {
        maxInflated += static_cast<std::size_t>((lw + 3) / 4) *
                       static_cast<std::size_t>((lh + 3) / 4) *
                       static_cast<std::size_t>(bytesPerBlock);
        if (lw <= 1 && lh <= 1)
            break;
        lw = std::max(1, lw / 2);
        lh = std::max(1, lh / 2);
    }

    const std::optional<QByteArray> inflated =
        rawInflate(QByteArrayView{fileBytes}.sliced(2), static_cast<qsizetype>(maxInflated));
    if (!inflated || inflated->size() < 8)
        return std::nullopt;

    // Crucially, reject a descriptor whose width/height claims more block data
    // than the .bin actually holds, so the decompressor can't read past the
    // inflated buffer (a heap over-read that faults on strict allocators).
    if (std::cmp_less(inflated->size() - 8, needed))
        return std::nullopt; // truncated / mismatched texture

    // Byte view of the payload past the 8-byte mip header; the span carries
    // the size the decoders' own guard re-checks. subspan() drops the header
    // rather than a `+ 8` on the pointer, so the length follows the offset.
    // The cast is byte aliasing (см. docs/guideline-exceptions.md#14).
    const std::span<const std::uint8_t> inflatedBytes{
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        reinterpret_cast<const std::uint8_t*>(inflated->constData()),
        static_cast<std::size_t>(inflated->size())};
    const std::span<const std::uint8_t> blocks = inflatedBytes.subspan(8);
    std::vector<std::uint32_t> pixels;
    if (type == QLatin1String("DXT1"))
        pixels = dxt::decompressDXT1(blocks, width, height);
    else if (type == QLatin1String("DXT3"))
        pixels = dxt::decompressDXT3(blocks, width, height);
    else
        pixels = dxt::decompressDXT5(blocks, width, height);

    // uint32 pixels seen as the bytes QImage borrows (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const QImage view(reinterpret_cast<const uchar*>(pixels.data()), width, height,
                      QImage::Format_ARGB32);
    const int rw = realWidth > 0 ? std::min(realWidth, width) : width;
    const int rh = realHeight > 0 ? std::min(realHeight, height) : height;
    return view.copy(0, 0, rw, rh); // copy() detaches from the temporary pixel buffer
}

} // namespace aoui::io
