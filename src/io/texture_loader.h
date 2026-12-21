#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <zlib.h>

#include <QByteArray>
#include <QByteArrayView>
#include <QImage>
#include <QString>

#include "base/contracts.h"
#include "io/dxt.h"

// Decode an Allods .bin texture into a QImage. The format is a raw DEFLATE
// stream prefixed with the 2-byte zlib header (78 9C); after inflating, the
// first 8 bytes are mip info, the rest is DXT1/3/5 block data. Matches the C#
// UITexture.LoadTexture.
namespace aoui::io {

// Direct3D 11 storage limit shared by the decoder and the image importer.
inline constexpr int kMaxTextureDim = 16384;

[[nodiscard]] constexpr bool supportedTextureDimensions(int width, int height) {
    return width > 0 && width <= kMaxTextureDim && height > 0 && height <= kMaxTextureDim;
}

// Inflate a raw DEFLATE stream, producing at most `maxOut` bytes. Driven on
// Z_STREAM_END so a valid stream whose tail still sits in zlib's bit buffer is
// flushed on the next pass instead of being cut short; Z_BUF_ERROR with a fresh
// output buffer means no progress (truncated/corrupt stream), so partial output
// is never returned as success. Exceeding `maxOut` fails (decompression bomb).
//
// A view and not (pointer, size): both callers hand over "everything past the
// two-byte zlib header", which is `sliced(2)` on a view and was `data + 2` with
// a separately-adjusted length before -- two chances to disagree.
[[nodiscard]] std::optional<QByteArray> rawInflate(QByteArrayView data, qsizetype maxOut)
    AOUI_PRE(maxOut >= 0);

[[nodiscard]] std::optional<QImage> decodeAllodsTexture(const QByteArray& fileBytes, int width,
                                                        int height, int realWidth, int realHeight,
                                                        const QString& type);

} // namespace aoui::io
