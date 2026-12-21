#include "io/cur.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QImageReader>
#include <QSize>
#include <QtGlobal>

#include "base/contracts.h"
#include "io/le_bytes.h"

namespace aoui::io {

namespace {

using Bytes = std::span<const std::uint8_t>;

// ICONDIR: reserved, type (2 = cursor), count -- then one 16-byte entry per
// image: width, height, colours, reserved, hotspot x, hotspot y, size, offset.
constexpr std::size_t kDirReservedAt = 0;
constexpr std::size_t kDirTypeAt = 2;
constexpr std::size_t kDirCountAt = 4;
constexpr std::size_t kEntryAt = 6;
constexpr std::size_t kHotspotXAt = kEntryAt + 4;
constexpr std::size_t kHotspotYAt = kEntryAt + 6;
constexpr std::size_t kImageSizeAt = kEntryAt + 8;
constexpr std::size_t kImageOffsetAt = kEntryAt + 12;
constexpr std::uint16_t kCursorType = 2;

// BITMAPINFOHEADER, as a cursor carries it: the height counts the colour rows
// AND the mask rows, so it is twice the picture's. A longer header (V4, V5)
// starts the same way; the palette follows wherever the header says it ends.
constexpr std::size_t kInfoSizeAt = 0;
constexpr std::size_t kInfoWidthAt = 4;
constexpr std::size_t kInfoHeightAt = 8;
constexpr std::size_t kInfoBitCountAt = 14;
constexpr std::size_t kInfoCompressionAt = 16;
constexpr std::size_t kInfoColoursUsedAt = 32;
constexpr std::uint32_t kInfoHeaderSize = 40;
constexpr std::uint32_t kUncompressed = 0; // BI_RGB

// The largest side a cursor picture has (ICONDIRENTRY writes 256 as 0), and the
// largest palette an 8-bit picture can index.
constexpr std::uint32_t kLargestSide = 256;
constexpr std::size_t kLargestPalette = 256;
constexpr std::size_t kPaletteEntry = 4; // blue, green, red, unused

// The depths a DIB cursor is drawn at.
constexpr std::uint16_t kMono = 1;
constexpr std::uint16_t kSixteen = 4;
constexpr std::uint16_t kIndexed = 8;
constexpr std::uint16_t kTrueColour = 24;
constexpr std::uint16_t kWithAlpha = 32;
constexpr std::array kDepths{kMono, kSixteen, kIndexed, kTrueColour, kWithAlpha};
constexpr std::size_t kBitsPerByte = 8;
constexpr std::size_t kTrueColourBytes = kTrueColour / kBitsPerByte; // blue, green, red
constexpr std::size_t kWithAlphaBytes = kWithAlpha / kBitsPerByte;   // ... and alpha
constexpr std::size_t kPixelsPerNibblePair = 2;
constexpr unsigned kNibbleBits = 4;
constexpr unsigned kLowNibble = 0x0FU;
constexpr std::uint8_t kHighBit = 0x80U;
constexpr int kOpaque = 255;

constexpr std::array<std::uint8_t, 4> kPngMagic{0x89, 'P', 'N', 'G'};

// Whether `size` bytes starting at `at` are all inside `bytes`.
[[nodiscard]] bool holds(Bytes bytes, std::size_t at, std::size_t size) {
    return at <= bytes.size() && bytes.size() - at >= size;
}

// A DIB row is padded to four bytes.
[[nodiscard]] constexpr std::size_t strideOf(std::size_t width, std::size_t bits) {
    return ((width * bits + 31) / 32) * 4;
}

// The palette entry `index` names, opaque -- or nothing to show (alpha 0) for
// an index the palette does not reach.
[[nodiscard]] QRgb fromPalette(Bytes palette, std::size_t index) {
    if (!holds(palette, index * kPaletteEntry, kPaletteEntry))
        return qRgba(0, 0, 0, 0);
    auto entry = palette.subspan(index * kPaletteEntry, kPaletteEntry).begin();
    const std::uint8_t blue = *entry++;
    const std::uint8_t green = *entry++;
    const std::uint8_t red = *entry;
    return qRgb(red, green, blue);
}

// The colours of one row, before the mask has its say. `row` is the row's
// whole stride, which decodeImage checked against the file before it cut the
// row out -- and a stride holds every pixel of the row, which is what lets
// each depth below walk bytes and pixels in step without an index.
void decodeRow(Bytes row, Bytes palette, std::uint16_t bits, std::span<QRgb> out)
    AOUI_PRE(row.size() >= strideOf(out.size(), bits)) {
    switch (bits) {
    case kWithAlpha:
        for (auto [pixel, colour] :
             std::views::zip(row | std::views::chunk(kWithAlphaBytes), out)) {
            auto byte = pixel.begin();
            const std::uint8_t blue = *byte++;
            const std::uint8_t green = *byte++;
            const std::uint8_t red = *byte++;
            colour = qRgba(red, green, blue, *byte);
        }
        return;
    case kTrueColour:
        for (auto [pixel, colour] :
             std::views::zip(row | std::views::chunk(kTrueColourBytes), out)) {
            auto byte = pixel.begin();
            const std::uint8_t blue = *byte++;
            const std::uint8_t green = *byte++;
            colour = qRgb(*byte, green, blue);
        }
        return;
    case kIndexed:
        for (auto [index, colour] : std::views::zip(row, out))
            colour = fromPalette(palette, index);
        return;
    case kSixteen: // two pixels a byte, the high nibble first
        for (auto [pair, two] :
             std::views::zip(row, out | std::views::chunk(kPixelsPerNibblePair))) {
            const unsigned both = pair;
            auto colour = two.begin();
            *colour = fromPalette(palette, both >> kNibbleBits);
            if (++colour != two.end())
                *colour = fromPalette(palette, both & kLowNibble);
        }
        return;
    default: // kMono: eight pixels a byte, the high bit first
        for (auto [eight, colours] : std::views::zip(row, out | std::views::chunk(kBitsPerByte))) {
            std::uint8_t bit = kHighBit;
            for (QRgb& colour : colours) {
                colour = fromPalette(palette, (eight & bit) != 0 ? std::size_t{1} : std::size_t{0});
                bit = static_cast<std::uint8_t>(bit >> 1U);
            }
        }
        return;
    }
}

// Which pixels of one row the AND mask clears -- one bit a pixel, the high bit
// first -- under the same promise decodeRow's row carries.
void clearedBy(Bytes maskRow, std::span<bool> out)
    AOUI_PRE(maskRow.size() >= strideOf(out.size(), kMono)) {
    for (auto [eight, cleared] : std::views::zip(maskRow, out | std::views::chunk(kBitsPerByte))) {
        std::uint8_t bit = kHighBit;
        for (bool& clear : cleared) {
            clear = (eight & bit) != 0;
            bit = static_cast<std::uint8_t>(bit >> 1U);
        }
    }
}

// A PNG cursor, held to the same largest side as a DIB one -- asked of the
// header before a pixel is decoded, so a file that claims a huge picture costs
// nothing to refuse.
[[nodiscard]] std::expected<QImage, CurError> decodePng(Bytes image) {
    // byte-type aliasing back to QByteArray's char (guideline-exceptions.md#14);
    // fromRawData copies nothing and the reader only reads.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const QByteArray bytes = QByteArray::fromRawData(reinterpret_cast<const char*>(image.data()),
                                                     static_cast<qsizetype>(image.size()));
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly))
        return std::unexpected(CurError::UnsupportedImage);
    QImageReader reader(&buffer, "PNG");
    const QSize size = reader.size();
    if (!size.isValid() || size.isEmpty() || size.width() > static_cast<int>(kLargestSide) ||
        size.height() > static_cast<int>(kLargestSide))
        return std::unexpected(CurError::UnsupportedImage);
    const QImage png = reader.read();
    if (png.isNull())
        return std::unexpected(CurError::UnsupportedImage);
    return png.convertToFormat(QImage::Format_ARGB32);
}

// The picture of one cursor image: a DIB whose height counts the colour rows
// and the AND mask below them, or -- as the newer ones are -- a whole PNG.
[[nodiscard]] std::expected<QImage, CurError> decodeImage(Bytes image) {
    if (image.size() >= kPngMagic.size() &&
        std::ranges::equal(image.first(kPngMagic.size()), kPngMagic))
        return decodePng(image);

    const std::optional<std::uint32_t> headerSize = le::tryGet32(image, kInfoSizeAt);
    const std::optional<std::uint32_t> width = le::tryGet32(image, kInfoWidthAt);
    const std::optional<std::uint32_t> doubledHeight = le::tryGet32(image, kInfoHeightAt);
    const std::optional<std::uint16_t> bits = le::tryGet16(image, kInfoBitCountAt);
    const std::optional<std::uint32_t> compression = le::tryGet32(image, kInfoCompressionAt);
    const std::optional<std::uint32_t> coloursUsed = le::tryGet32(image, kInfoColoursUsedAt);
    if (!headerSize || !width || !doubledHeight || !bits || !compression || !coloursUsed)
        return std::unexpected(CurError::Truncated);
    // A negative height (a top-down DIB) reads as a huge unsigned one and is
    // refused with the rest of the sizes no cursor has.
    const std::uint32_t height = *doubledHeight / 2;
    if (*headerSize < kInfoHeaderSize || *compression != kUncompressed || *width == 0 ||
        height == 0 || *width > kLargestSide || height > kLargestSide ||
        !std::ranges::contains(kDepths, *bits))
        return std::unexpected(CurError::UnsupportedImage);

    const std::size_t paletteCount =
        *bits > kIndexed ? 0 : (*coloursUsed != 0 ? *coloursUsed : std::size_t{1} << *bits);
    if (paletteCount > kLargestPalette)
        return std::unexpected(CurError::UnsupportedImage);
    // Every product below is of numbers bounded above: a header of at most
    // 2^32 bytes, a palette of at most 256 entries, rows of at most 256 pixels
    // at 32 bits -- far inside a size_t.
    const std::size_t paletteAt = *headerSize;
    const std::size_t colourAt = paletteAt + paletteCount * kPaletteEntry;
    const std::size_t colourStride = strideOf(*width, *bits);
    const std::size_t maskAt = colourAt + colourStride * height;
    const std::size_t maskStride = strideOf(*width, kMono);
    if (!holds(image, paletteAt, paletteCount * kPaletteEntry) ||
        !holds(image, colourAt, colourStride * height))
        return std::unexpected(CurError::Truncated);
    // The AND mask is what makes a paletted cursor transparent; a 32-bit one
    // carries alpha of its own and may come without it.
    const bool masked = holds(image, maskAt, maskStride * height);
    if (!masked && *bits != kWithAlpha)
        return std::unexpected(CurError::Truncated);
    const Bytes palette = image.subspan(paletteAt, paletteCount * kPaletteEntry);

    const auto side = [](std::uint32_t pixels) { return static_cast<int>(pixels); }; // <= 256
    QImage out(side(*width), side(height), QImage::Format_ARGB32);
    // One row at a time, in room for the widest row there is (checked above).
    std::array<QRgb, kLargestSide> colourRoom{};
    std::array<bool, kLargestSide> clearRoom{};
    const std::span<QRgb> colours = std::span(colourRoom).first(*width);
    const std::span<bool> cleared = std::span(clearRoom).first(*width);
    bool anyAlpha = false;
    for (std::uint32_t y = 0; y < height; ++y) {
        // Bottom-up, as every DIB is.
        const std::uint32_t source = height - 1 - y;
        decodeRow(image.subspan(colourAt + source * colourStride, colourStride), palette, *bits,
                  colours);
        anyAlpha = anyAlpha || std::ranges::any_of(colours, [](QRgb c) { return qAlpha(c) != 0; });
        // Paletted and 24-bit pixels are opaque until the mask clears them --
        // all but one whose index the palette does not reach, which has nothing
        // to show either way; a 32-bit cursor whose alpha is all zero is an old
        // one that meant the mask too, and that is decided once the whole
        // picture is read.
        if (masked && *bits != kWithAlpha) {
            clearedBy(image.subspan(maskAt + source * maskStride, maskStride), cleared);
            for (auto [colour, clear] : std::views::zip(colours, cleared))
                if (clear)
                    colour = qRgba(qRed(colour), qGreen(colour), qBlue(colour), 0);
        }
        for (auto [x, colour] : std::views::enumerate(colours))
            out.setPixel(static_cast<int>(x), side(y), colour);
    }
    if (masked && *bits == kWithAlpha && !anyAlpha)
        for (std::uint32_t y = 0; y < height; ++y) {
            clearedBy(image.subspan(maskAt + (height - 1 - y) * maskStride, maskStride), cleared);
            for (auto [x, clear] : std::views::enumerate(cleared)) {
                const QRgb pixel = out.pixel(static_cast<int>(x), side(y));
                out.setPixel(static_cast<int>(x), side(y),
                             qRgba(qRed(pixel), qGreen(pixel), qBlue(pixel), clear ? 0 : kOpaque));
            }
        }
    return out;
}

} // namespace

std::expected<CurImage, CurError> readCur(std::span<const char> file) {
    // byte-type aliasing: the same storage, spelled unsigned
    // (guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const Bytes bytes{reinterpret_cast<const std::uint8_t*>(file.data()), file.size()};
    const std::optional<std::uint16_t> reserved = le::tryGet16(bytes, kDirReservedAt);
    const std::optional<std::uint16_t> type = le::tryGet16(bytes, kDirTypeAt);
    const std::optional<std::uint16_t> count = le::tryGet16(bytes, kDirCountAt);
    if (!reserved || !type || !count)
        return std::unexpected(CurError::Truncated);
    if (*reserved != 0 || *type != kCursorType)
        return std::unexpected(CurError::NotACursor);
    if (*count == 0)
        return std::unexpected(CurError::NoImage);
    const std::optional<std::uint16_t> hotspotX = le::tryGet16(bytes, kHotspotXAt);
    const std::optional<std::uint16_t> hotspotY = le::tryGet16(bytes, kHotspotYAt);
    const std::optional<std::uint32_t> size = le::tryGet32(bytes, kImageSizeAt);
    const std::optional<std::uint32_t> offset = le::tryGet32(bytes, kImageOffsetAt);
    if (!hotspotX || !hotspotY || !size || !offset || !holds(bytes, *offset, *size))
        return std::unexpected(CurError::Truncated);
    std::expected<QImage, CurError> image = decodeImage(bytes.subspan(*offset, *size));
    if (!image)
        return std::unexpected(image.error());
    // A hotspot outside the picture points nowhere the picture is; the corner
    // nearest to it is the honest place to keep it.
    const int hotX = std::min(int{*hotspotX}, image->width() - 1);
    const int hotY = std::min(int{*hotspotY}, image->height() - 1);
    return CurImage{.hotspotX = hotX, .hotspotY = hotY, .image = std::move(*image)};
}

std::string_view whyRefused(CurError error) {
    switch (error) {
    case CurError::Truncated:
        return "a length or an offset reaches past the end of the file";
    case CurError::NotACursor:
        return "not a cursor file";
    case CurError::NoImage:
        return "a cursor file with no picture in it";
    case CurError::UnsupportedImage:
        return "a picture this reader does not take (compressed, top-down, over 256 px, ...)";
    }
    return "an unknown refusal";
}

} // namespace aoui::io
