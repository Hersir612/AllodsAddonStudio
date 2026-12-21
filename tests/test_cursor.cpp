// The run's cursor (common.SetCursor): the client's .cur files read by hand
// (io/cur.h) -- the Windows build ships no image plugin that would, and Qt's
// drops the hotspot -- and the cursors the canvas wears for an alias
// (app/run_cursor.h), from the game's resources or, without them, a shape.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "app/run_cursor.h"
#include "base/fs_util.h"
#include "io/cur.h"
#include "io/game_resources.h"
#include "io/pak.h"
#include "support/le_append.h"

using namespace aoui;
using testsupport::appendLe16;
using testsupport::appendLe32;

namespace {

[[nodiscard]] std::span<const char> spanOf(const QByteArray& bytes) {
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

// Why a file was refused, or nothing when it was read: asked of the answer
// itself, so a reader that wrongly ACCEPTS a lie fails the comparison instead
// of handing .error() an expected that holds a value.
[[nodiscard]] std::optional<io::CurError> errorOf(const QByteArray& file) {
    const auto read = io::readCur(spanOf(file));
    return read.has_value() ? std::nullopt : std::optional<io::CurError>(read.error());
}

// The picture inside a cursor: a BITMAPINFOHEADER and what follows it. The
// height is written doubled, as a cursor carries it -- the colour rows, then
// the AND mask's.
struct Dib {
    std::uint32_t headerSize = 40;
    std::uint32_t width = 4;
    std::uint32_t doubledHeight = 4;
    std::uint16_t bits = 8;
    std::uint32_t coloursUsed = 0;
    QByteArray palette{}; // blue, green, red, unused -- per entry
    QByteArray colourRows{};
    QByteArray maskRows{};
};

constexpr std::uint32_t kInfoHeaderSize = 40;

[[nodiscard]] QByteArray dibBytes(const Dib& dib) {
    QByteArray out;
    appendLe32(out, dib.headerSize);
    appendLe32(out, dib.width);
    appendLe32(out, dib.doubledHeight);
    appendLe16(out, 1); // planes
    appendLe16(out, dib.bits);
    for (int field = 0; field < 4; ++field)
        appendLe32(out, 0); // compression, image size, resolution x and y
    appendLe32(out, dib.coloursUsed);
    appendLe32(out, 0); // colours important
    // A longer header (BITMAPV5HEADER and kin) still starts the same way.
    if (dib.headerSize > kInfoHeaderSize)
        out.append(QByteArray(static_cast<qsizetype>(dib.headerSize - kInfoHeaderSize), '\0'));
    return out + dib.palette + dib.colourRows + dib.maskRows;
}

// A cursor directory of one entry, and what it may be made to lie about.
struct Directory {
    std::uint16_t type = 2; // 1 would be an icon
    std::uint16_t count = 1;
    std::uint16_t hotX = 0;
    std::uint16_t hotY = 0;
    std::optional<std::uint32_t> offset{}; // right after the one entry unless it lies
};

constexpr std::uint32_t kAfterTheEntry = 22;

[[nodiscard]] QByteArray cursorOf(const QByteArray& image, const Directory& dir = {}) {
    QByteArray file;
    appendLe16(file, 0);
    appendLe16(file, dir.type);
    appendLe16(file, dir.count);
    // Width, height, colours, reserved: the reader takes the size from the
    // picture itself, as the client's files make it do (256 is written 0).
    file.append(QByteArray(4, '\0'));
    appendLe16(file, dir.hotX);
    appendLe16(file, dir.hotY);
    appendLe32(file, static_cast<std::uint32_t>(image.size()));
    appendLe32(file, dir.offset.value_or(kAfterTheEntry));
    return file + image;
}

// What the hand-built 8-bit cursor may be made to lie about.
struct Knobs {
    std::uint16_t type = 2;
    std::uint16_t count = 1;
    std::uint16_t hotX = 2;
    std::uint16_t hotY = 1;
    std::optional<std::uint32_t> offset{};
    std::uint32_t width = 4;
    std::uint16_t bits = 8;
    std::uint32_t colours = 2; // the palette carries red, then blue, as far as this goes
};

// A 4x2 cursor at 8 bits a pixel over a two-colour palette (0 red, 1 blue):
// every pixel blue but the top-left one, and the mask clearing the top-right.
// Rows are stored bottom-up, as in every DIB.
[[nodiscard]] QByteArray paletted(const Knobs& knobs = {}) {
    const QByteArray entries = QByteArray::fromRawData("\x00\x00\xff\x00"  // red (B G R -)
                                                       "\xff\x00\x00\x00", // blue
                                                       8);
    const Dib dib{.width = knobs.width,
                  .bits = knobs.bits,
                  .coloursUsed = knobs.colours,
                  .palette = entries.left(static_cast<qsizetype>(knobs.colours) * 4),
                  .colourRows = QByteArray::fromRawData("\x01\x01\x01\x01"  // bottom row
                                                        "\x00\x01\x01\x01", // top row
                                                        8),
                  .maskRows = QByteArray::fromRawData("\x00\x00\x00\x00"  // bottom mask
                                                      "\x10\x00\x00\x00", // top mask: x = 3
                                                      8)};
    return cursorOf(dibBytes(dib), Directory{.type = knobs.type,
                                             .count = knobs.count,
                                             .hotX = knobs.hotX,
                                             .hotY = knobs.hotY,
                                             .offset = knobs.offset});
}

// A 2x1 cursor at 32 bits a pixel: half-transparent green, then opaque red.
// `width` may claim more pixels than the row carries.
[[nodiscard]] QByteArray deep(std::uint32_t width = 2) {
    return cursorOf(dibBytes(
        Dib{.width = width,
            .doubledHeight = 2,
            .bits = 32,
            .colourRows = QByteArray::fromRawData("\x00\xff\x00\x80\x00\x00\xff\xff", 8),
            .maskRows = QByteArray::fromRawData("\x00\x00\x00\x00", 4)})); // the mask, ignored
}

// A PNG of `size`, the whole picture one colour: how the newer cursors come.
[[nodiscard]] QByteArray pngOf(QSize size, QColor colour) {
    QImage image(size, QImage::Format_ARGB32);
    image.fill(colour);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

class TestCursor : public QObject {
    Q_OBJECT

private slots:
    void aSyntheticCursorGivesItsHotspotAndPixels();
    void everyDepthACursorComesInReads();
    void anIndexPastThePaletteShowsNothing();
    void aPngCursorReadsAndAnOversizedOneIsRefused();
    void aTruncatedOrLyingCursorIsRefused();
    void withoutTheGameAnAliasFallsBackToAShape();
    void anAliasResolvesToTheClientsFileWhenTheGameIsKnown();
    void theClientsCursorsReadFromThePak();
};

void TestCursor::aSyntheticCursorGivesItsHotspotAndPixels() {
    const auto read = io::readCur(spanOf(paletted()));
    QVERIFY(read.has_value());
    QCOMPARE(read->hotspotX, 2);
    QCOMPARE(read->hotspotY, 1);
    QCOMPARE(read->image.size(), QSize(4, 2));
    // The top row is the LAST colour row in the file.
    QCOMPARE(read->image.pixel(0, 0), qRgba(255, 0, 0, 255));
    QCOMPARE(read->image.pixel(1, 0), qRgba(0, 0, 255, 255));
    QCOMPARE(qAlpha(read->image.pixel(3, 0)), 0); // the mask cleared it
    QCOMPARE(read->image.pixel(3, 1), qRgba(0, 0, 255, 255));
    // A hotspot past the picture keeps to the corner nearest it.
    const auto far = io::readCur(spanOf(paletted({.hotX = 40, .hotY = 9})));
    QVERIFY(far.has_value());
    QCOMPARE(far->hotspotX, 3);
    QCOMPARE(far->hotspotY, 1);

    // Thirty-two bits a pixel carry their own alpha, and the mask is not asked.
    const auto rich = io::readCur(spanOf(deep()));
    QVERIFY(rich.has_value());
    QCOMPARE(rich->image.size(), QSize(2, 1));
    QCOMPARE(qAlpha(rich->image.pixel(0, 0)), 128);
    QCOMPARE(qGreen(rich->image.pixel(0, 0)), 255);
    QCOMPARE(rich->image.pixel(1, 0), qRgba(255, 0, 0, 255));
}

// Every depth a DIB cursor is drawn at, each one a row of its own shape: one
// bit a pixel over a two-entry palette, four bits (two pixels a byte, the high
// nibble first), and twenty-four bits of blue, green, red. A header longer than
// BITMAPINFOHEADER puts the palette where the header says it ends.
void TestCursor::everyDepthACursorComesInReads() {
    const QByteArray blackWhite = QByteArray::fromRawData("\x00\x00\x00\x00\xff\xff\xff\x00", 8);
    const QByteArray noMask = QByteArray(4, '\0');

    const auto one = io::readCur(spanOf(cursorOf(
        dibBytes(Dib{.width = 8,
                     .doubledHeight = 2,
                     .bits = 1,
                     .palette = blackWhite,
                     .colourRows = QByteArray::fromRawData("\x80\x00\x00\x00", 4), // x = 0 is white
                     .maskRows = noMask}))));
    QVERIFY(one.has_value());
    QCOMPARE(one->image.size(), QSize(8, 1));
    QCOMPARE(one->image.pixel(0, 0), qRgba(255, 255, 255, 255));
    QCOMPARE(one->image.pixel(1, 0), qRgba(0, 0, 0, 255));

    const auto four = io::readCur(spanOf(cursorOf(
        dibBytes(Dib{.width = 2,
                     .doubledHeight = 2,
                     .bits = 4,
                     .coloursUsed = 2,
                     .palette = QByteArray::fromRawData("\x00\x00\xff\x00\xff\x00\x00\x00", 8),
                     .colourRows = QByteArray::fromRawData("\x10\x00\x00\x00", 4), // blue, red
                     .maskRows = noMask}))));
    QVERIFY(four.has_value());
    QCOMPARE(four->image.pixel(0, 0), qRgba(0, 0, 255, 255));
    QCOMPARE(four->image.pixel(1, 0), qRgba(255, 0, 0, 255));

    const auto true24 = io::readCur(spanOf(cursorOf(
        dibBytes(Dib{.width = 1,
                     .doubledHeight = 2,
                     .bits = 24,
                     .colourRows = QByteArray::fromRawData("\x10\x20\x30\x00", 4), // B G R, padded
                     .maskRows = noMask}))));
    QVERIFY(true24.has_value());
    QCOMPARE(true24->image.pixel(0, 0), qRgba(0x30, 0x20, 0x10, 255));

    const QByteArray palette = QByteArray::fromRawData("\x00\x00\xff\x00\xff\x00\x00\x00", 8);
    const auto longHeader = io::readCur(
        spanOf(cursorOf(dibBytes(Dib{.headerSize = 124, // BITMAPV5HEADER
                                     .width = 1,
                                     .doubledHeight = 2,
                                     .coloursUsed = 2,
                                     .palette = palette,
                                     .colourRows = QByteArray::fromRawData("\x01\x00\x00\x00", 4),
                                     .maskRows = noMask}))));
    QVERIFY(longHeader.has_value());
    QCOMPARE(longHeader->image.pixel(0, 0), qRgba(0, 0, 255, 255));
}

// A pixel whose index the palette does not reach has no colour to show, and
// the mask letting it through does not invent one: it stays see-through
// rather than turning opaque black.
void TestCursor::anIndexPastThePaletteShowsNothing() {
    const auto read = io::readCur(spanOf(paletted({.colours = 1}))); // red only
    QVERIFY(read.has_value());
    QCOMPARE(read->image.pixel(0, 0), qRgba(255, 0, 0, 255)); // index 0: red
    QCOMPARE(qAlpha(read->image.pixel(1, 0)), 0);             // index 1: past it
    QCOMPARE(qAlpha(read->image.pixel(1, 1)), 0);
}

// A cursor may carry a whole PNG instead of a DIB. It is held to the same
// largest side as any other picture a cursor can have.
void TestCursor::aPngCursorReadsAndAnOversizedOneIsRefused() {
    const auto small =
        io::readCur(spanOf(cursorOf(pngOf(QSize(3, 2), QColor(10, 20, 30)), {.hotX = 1})));
    QVERIFY(small.has_value());
    QCOMPARE(small->image.size(), QSize(3, 2));
    QCOMPARE(small->image.pixel(2, 1), qRgba(10, 20, 30, 255));
    QCOMPARE(small->hotspotX, 1);

    QCOMPARE(errorOf(cursorOf(pngOf(QSize(257, 1), Qt::red))),
             std::optional<io::CurError>(io::CurError::UnsupportedImage));
}

// A cursor comes out of the game's packs: every lie a file can tell is
// answered with a reason, never with a read past its end.
void TestCursor::aTruncatedOrLyingCursorIsRefused() {
    const auto refused = [](io::CurError why) { return std::optional<io::CurError>(why); };
    const QByteArray good = paletted();
    QVERIFY(!errorOf(good).has_value());
    QCOMPARE(errorOf(good.left(5)), refused(io::CurError::Truncated));
    QCOMPARE(errorOf(paletted({.type = 1})), refused(io::CurError::NotACursor));
    QCOMPARE(errorOf(paletted({.count = 0})), refused(io::CurError::NoImage));
    QCOMPARE(errorOf(paletted({.offset = 5000})), refused(io::CurError::Truncated));
    QCOMPARE(errorOf(paletted({.bits = 7})), refused(io::CurError::UnsupportedImage));
    QCOMPARE(errorOf(paletted({.width = 0})), refused(io::CurError::UnsupportedImage));
    // Wider than the pixel rows that follow can hold: the rows would run past
    // the image's end.
    QCOMPARE(errorOf(paletted({.width = 200})), refused(io::CurError::Truncated));
    QCOMPARE(errorOf(good.left(good.size() - 6)), refused(io::CurError::Truncated));
    // A 32-bit cursor needs no mask, so nothing after its pixel rows would
    // notice them running short: eight pixels claimed, two carried.
    QCOMPARE(errorOf(deep(8)), refused(io::CurError::Truncated));
    // A top-down DIB (a negative height) and a palette no cursor needs are
    // shapes this reader does not take.
    QCOMPARE(errorOf(cursorOf(dibBytes(Dib{.doubledHeight = static_cast<std::uint32_t>(-4)}))),
             refused(io::CurError::UnsupportedImage));
    QCOMPARE(errorOf(cursorOf(dibBytes(Dib{.coloursUsed = 257}))),
             refused(io::CurError::UnsupportedImage));
}

// No game configured -- or a name the client has no cursor by -- and the
// canvas still shows something close.
void TestCursor::withoutTheGameAnAliasFallsBackToAShape() {
    app::RunCursors cursors;
    QCOMPARE(cursors.cursorFor(u"drag").shape(), Qt::ClosedHandCursor);
    QCOMPARE(cursors.cursorFor(u"default").shape(), Qt::ArrowCursor);
    QCOMPARE(cursors.cursorFor(u"Cast").shape(), Qt::CrossCursor);
    QCOMPARE(cursors.cursorFor(u"UseDisabled").shape(), Qt::ForbiddenCursor);
    QCOMPARE(cursors.cursorFor(u"nonsense").shape(), Qt::ArrowCursor);

    QCOMPARE(io::clientCursorStem(u"DRAG"), std::optional<std::string_view>("Drag"));
    QCOMPARE(io::clientCursorStem(u"usedisabled"), std::optional<std::string_view>("UseDisabled"));
    QVERIFY(!io::clientCursorStem(u"nonsense").has_value());
    QCOMPARE(io::clientCursorHref("Drag"), QStringLiteral("/Interface/System/Cursors/Drag.cur"));
    // The client's own pointer, however a script spells it.
    QVERIFY(io::isDefaultCursor(u"default"));
    QVERIFY(io::isDefaultCursor(u"Default"));
    QVERIFY(!io::isDefaultCursor(u"DefaultDisabled"));
    QVERIFY(!io::isDefaultCursor(u""));
}

// With the game known, the alias is the client's own file: its picture and
// its hotspot, found the way every other client resource is.
void TestCursor::anAliasResolvesToTheClientsFileWhenTheGameIsKnown() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("Interface/System/Cursors")));
    QFile drag(root.filePath(QStringLiteral("Interface/System/Cursors/Drag.cur")));
    QVERIFY(drag.open(QIODevice::WriteOnly));
    QCOMPARE(drag.write(paletted()), qint64{paletted().size()});
    drag.close();

    app::RunCursors cursors{io::GameResources{io::toPath(root.path())}};
    const QCursor worn = cursors.cursorFor(u"drag");
    QCOMPARE(worn.shape(), Qt::BitmapCursor);
    QCOMPARE(worn.hotSpot(), QPoint(2, 1));
    QCOMPARE(worn.pixmap().size(), QSize(4, 2));
    // Read once: the same cursor again, however the alias is spelled.
    QCOMPARE(cursors.cursorFor(u"DRAG").hotSpot(), QPoint(2, 1));
    // A cursor the client has but this game folder does not: the shape.
    QCOMPARE(cursors.cursorFor(u"use").shape(), Qt::PointingHandCursor);
}

// Opt-in: every one of the client's own cursors reads, and Drag is the
// 32x32 pointer whose hotspot is its top-left corner.
void TestCursor::theClientsCursorsReadFromThePak() {
    const QByteArray dir = qgetenv("AOUI_PAK_DIR");
    if (dir.isEmpty())
        QSKIP("set AOUI_PAK_DIR to the client's data/Packs folder");
    const auto pak =
        io::PakArchive::open(io::toPath(QString::fromLocal8Bit(dir)) / "Interface.Mini.pak");
    QVERIFY2(pak.has_value(), pak ? "" : qPrintable(pak.error()));
    for (const std::string_view stem : io::kClientCursors) {
        const std::string name = "Interface/System/Cursors/" + std::string(stem) + ".cur";
        const io::PakArchive::Entry* const entry = pak->find(name);
        QVERIFY2(entry != nullptr, name.c_str());
        const auto bytes = pak->read(*entry);
        QVERIFY(bytes.has_value());
        const auto read = io::readCur(spanOf(*bytes));
        QVERIFY2(read.has_value(), name.c_str());
        QCOMPARE(read->image.size(), QSize(32, 32));
        if (stem == "Drag") {
            QCOMPARE(read->hotspotX, 0);
            QCOMPARE(read->hotspotY, 0);
        }
    }
}

} // namespace

QTEST_MAIN(TestCursor)
#include "test_cursor.moc"
