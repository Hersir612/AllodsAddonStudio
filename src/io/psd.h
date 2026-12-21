#pragma once

#include <algorithm>
#include <cstddef>
#include <expected>
#include <ranges>
#include <span>

#include <QByteArray>
#include <QImage>
#include <QString>

#include "io/le_bytes.h"

// Minimal Photoshop (.psd) reader: the flattened *composite* image only (no layer
// compositing), scoped to 8-bit RGB / RGBA -- enough to import artwork as a
// texture. Qt ships no PSD plugin, so this fills the gap. The input is untrusted
// (any file the user picks), so every header field is treated as hostile and
// bounds-checked before it drives arithmetic or an allocation.
namespace aoui::io {

[[nodiscard]] inline std::expected<QImage, QString> readPsd(const QByteArray& d) {
    const auto fail = [](const char* m) { return std::unexpected(QString::fromLatin1(m)); };
    // Byte view of the input: char -> unsigned char is the sanctioned aliasing
    // case (both are byte types), the same pattern the other io readers use.
    // Every read below goes through a subspan of it, so the offset a header
    // field produced is carried with the length that bounds it.
    // (см. docs/guideline-exceptions.md#14)
    const std::span<const unsigned char> bytes{
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        reinterpret_cast<const unsigned char*>(d.constData()),
        static_cast<std::size_t>(d.size())};
    const auto byteAt = [bytes](qint64 o) {
        return bytes.subspan(static_cast<std::size_t>(o), 1).front();
    };
    // Big-endian header fields, at offsets the caller has already checked.
    const auto u16 = [bytes](qint64 o) {
        return static_cast<int>(le::get16be(bytes.subspan(static_cast<std::size_t>(o)).first<2>()));
    };
    const auto u32 = [bytes](qint64 o) {
        return quint32{le::get32be(bytes.subspan(static_cast<std::size_t>(o)).first<4>())};
    };

    if (d.size() < 26 || d.left(4) != "8BPS")
        return fail("not a PSD file");
    if (u16(4) != 1)
        return fail("unsupported PSD version (PSB not supported)");
    const int channels = u16(12);
    const int height = static_cast<int>(u32(14));
    const int width = static_cast<int>(u32(18));
    const int depth = u16(22);
    const int mode = u16(24);
    if (depth != 8)
        return fail("only 8-bit PSD is supported");
    if (mode != 3)
        return fail("only RGB PSD is supported");
    // Attacker-controlled dimensions: reject before any size math or allocation.
    // 16384 matches the app's D3D11 texture cap; 56 is the PSD spec channel max.
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384)
        return fail("invalid PSD dimensions");
    if (channels < 3 || channels > 56)
        return fail("invalid PSD channel count");

    // Skip the three length-prefixed sections: color mode, image resources,
    // layer & mask info. Their u32 lengths are attacker-controlled: keep the
    // cursor in qint64 and bounds-check the advance so a huge length can't wrap
    // the cursor negative (the old int cast did exactly that).
    qint64 p = 26;
    for (int s = 0; s < 3; ++s) {
        if (p + 4 > d.size())
            return fail("truncated PSD");
        const quint32 len = u32(p);
        if (p + 4 + static_cast<qint64>(len) > d.size())
            return fail("truncated PSD");
        p += 4 + static_cast<qint64>(len);
    }
    if (p + 2 > d.size())
        return fail("truncated PSD (no image data)");
    const int compression = u16(p);
    p += 2;

    // Only R,G,B,[A] are consumed; extra (spot/mask) planes are skipped, never
    // stored, so a large channel count can't inflate the allocation.
    const int usedChannels = std::min(channels, 4);
    const qint64 planeSize = static_cast<qint64>(width) * height; // qint64: 16k x 16k overflows int
    QByteArray planar(static_cast<qsizetype>(usedChannels) * planeSize, '\0');
    if (compression == 0) { // raw
        if (p + static_cast<qint64>(channels) * planeSize > d.size())
            return fail("truncated raw PSD image data");
        std::ranges::copy(bytes.subspan(static_cast<std::size_t>(p),
                                        static_cast<std::size_t>(planar.size())),
                          // byte-type aliasing (см. docs/guideline-exceptions.md#14)
                          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                          reinterpret_cast<unsigned char*>(planar.data()));
    } else if (compression == 1) { // PackBits RLE, per scanline
        const qint64 rows = static_cast<qint64>(channels) * height;
        const qint64 usedRows = static_cast<qint64>(usedChannels) * height;
        const qint64 table = p;
        // The whole uint16 byte-count table must be in bounds before any entry
        // is trusted (each entry is read ahead of its scanline below).
        if (table + rows * 2 > d.size())
            return fail("truncated RLE PSD image data");
        p += rows * 2; // uint16 byte-count per scanline
        // Each scanline decodes into its own slice of the planar buffer, so the
        // write cursor cannot leave the row it belongs to.
        const std::span<char> out{planar.data(), static_cast<std::size_t>(planar.size())};
        for (qint64 row = 0; row < usedRows; ++row) {
            const int count = u16(table + row * 2);
            const qint64 end = p + count;
            if (end > d.size())
                return fail("truncated RLE PSD image data");
            const auto scanline = out.subspan(static_cast<std::size_t>(row * width),
                                              static_cast<std::size_t>(width));
            auto line = scanline.begin();
            const auto lineEnd = scanline.end();
            while (p < end && line != lineEnd) {
                // PackBits: the count byte is SIGNED. The sign extension is
                // written out by hand rather than left to a `signed char`
                // conversion, whose sign is implementation-defined for `char`.
                const unsigned raw = byteAt(p++);
                const int n = raw < 0x80U ? static_cast<int>(raw) : static_cast<int>(raw) - 0x100;
                if (n >= 0) { // copy n+1 literal bytes
                    for (int i = 0; i <= n && p < end && line != lineEnd; ++i)
                        *line++ = static_cast<char>(byteAt(p++));
                } else if (n != -128) { // repeat next byte 1-n times
                    if (p >= end) // the run's value byte is missing (truncated run)
                        break;
                    const auto v = static_cast<char>(byteAt(p++));
                    for (int i = 0; i < 1 - n && line != lineEnd; ++i)
                        *line++ = v;
                }
            }
            p = end;
        }
    } else {
        return fail("unsupported PSD compression");
    }

    // Planar R,G,B,[A] -> interleaved ARGB32.
    QImage img(width, height, QImage::Format_ARGB32);
    if (img.isNull()) // Qt refused the allocation (e.g. out of memory)
        return fail("cannot allocate image");
    // byte-type aliasing again, and one span per plane: R,G,B always exist
    // (channels >= 3 was checked), alpha only when the file carried one
    // (см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::span<const uchar> planes{reinterpret_cast<const uchar*>(planar.constData()),
                                        static_cast<std::size_t>(planar.size())};
    const auto planeStride = static_cast<std::size_t>(planeSize);
    const auto plane = [planes, planeStride](std::size_t index) {
        return planes.subspan(index * planeStride, planeStride);
    };
    const std::span<const uchar> alpha =
        channels >= 4 ? plane(3) : std::span<const uchar>{};
    const auto w = static_cast<std::size_t>(width);
    for (int y = 0; y < height; ++y) {
        // The uchar -> QRgb scan-line view Qt documents (реестр #14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const std::span<QRgb> line{reinterpret_cast<QRgb*>(img.scanLine(y)), w};
        const std::size_t at = static_cast<std::size_t>(y) * w;
        auto dst = line.begin();
        if (alpha.empty())
            for (auto&& [r, g, b] : std::views::zip(plane(0).subspan(at, w),
                                                    plane(1).subspan(at, w),
                                                    plane(2).subspan(at, w)))
                *dst++ = qRgba(r, g, b, 255);
        else
            for (auto&& [r, g, b, a] :
                 std::views::zip(plane(0).subspan(at, w), plane(1).subspan(at, w),
                                 plane(2).subspan(at, w), alpha.subspan(at, w)))
                *dst++ = qRgba(r, g, b, a);
    }
    return img;
}

} // namespace aoui::io
