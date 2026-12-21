#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPainterStateGuard>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTextOption>

#include "render/text.h"

namespace aoui::render {
namespace {

[[nodiscard]] int scaledPixels(int pixels, float scale) {
    return std::max(1, static_cast<int>(std::lround(static_cast<float>(pixels) * scale)));
}

[[nodiscard]] QFont fontOf(const TextStyle& style, float scale) {
    QFont font;
    if (!style.families.isEmpty())
        font.setFamilies(style.families);
    font.setPixelSize(scaledPixels(style.pixelSize, scale));
    font.setBold(style.bold);
    font.setItalic(style.italic);
    return font;
}

enum class Inks : std::uint8_t { SpanColours, PainterPen };

using Formats = QList<QTextLayout::FormatRange>;

[[nodiscard]] Formats formatsOf(const ResolvedText& text, float scale, Inks inks) {
    // QTextLayout addresses text in ints, including the end of each range.
    constexpr qsizetype kEnd = std::numeric_limits<int>::max();
    Formats formats;
    for (const TextSpan& span : text.spans) {
        const auto from = std::clamp<qsizetype>(span.start, 0, kEnd);
        const auto length = std::clamp<qsizetype>(span.length, 0, kEnd - from);
        QTextCharFormat format;
        format.setFont(fontOf(span.style, scale));
        if (inks == Inks::SpanColours)
            format.setForeground(span.style.color);
        formats.push_back({.start = static_cast<int>(from),
                           .length = static_cast<int>(length),
                           .format = format});
    }
    return formats;
}

// Shape the visible fragment with its original format ranges. A replacement
// ellipsis occupies the first omitted character's place and inherits its span.
[[nodiscard]] std::unique_ptr<QTextLayout> fragment(const QTextLayout& block, const Formats& ranges,
                                                    int start, int length, QStringView suffix,
                                                    int width) {
    QString s = block.text().mid(start, length);
    s += suffix;
    auto result = std::make_unique<QTextLayout>(s, block.font());
    QTextOption option = block.textOption();
    option.setWrapMode(QTextOption::NoWrap);
    result->setTextOption(option);
    Formats clipped;
    const int end = start + static_cast<int>(s.size());
    for (const auto& range : ranges) {
        const int lo = std::max(start, range.start);
        const int hi = std::min(end, range.start + range.length);
        if (lo < hi)
            clipped.push_back({.start = lo - start, .length = hi - lo, .format = range.format});
    }
    result->setFormats(clipped);
    result->setCacheEnabled(true);
    result->beginLayout();
    if (auto line = result->createLine(); line.isValid())
        line.setLineWidth(width);
    result->endLayout();
    return result;
}

[[nodiscard]] std::unique_ptr<QTextLayout> elidedLine(const QTextLayout& block,
                                                      const Formats& ranges, int start, int length,
                                                      int width, const TextStyle& style) {
    // Measure the actual shaped prefix *including* the marker (mixed fonts,
    // kerning, fallback); a UTF-16 code unit is not a character boundary.
    std::unique_ptr<QTextLayout> best;
    int lo = start;
    int hi = start + length - 1;
    while (lo <= hi) {
        const int probe = std::midpoint(lo, hi);
        const int end =
            block.isValidCursorPosition(probe) ? probe : block.previousCursorPosition(probe);
        auto candidate = fragment(block, ranges, start, end - start, u"…", width);
        if (candidate->lineAt(0).naturalTextWidth() <= width) {
            best = std::move(candidate);
            lo = probe + 1;
        } else {
            hi = probe - 1;
        }
    }
    if (!best && style.showClippedSymbol)
        return fragment(block, ranges, start, 0, u"…", width);
    return best;
}

// At each edge suppress the cluster straddling it, keeping the original
// positions of all fully visible symbols (also for centred/right alignment).
[[nodiscard]] QRectF wholeSymbolClip(const QTextLine& line, QSize box) {
    const auto intervalAt = [&](qreal x) {
        const int ch = line.xToCursor(x, QTextLine::CursorOnCharacter);
        const qreal a = line.cursorToX(ch);
        const qreal b = line.cursorToX(ch, QTextLine::Trailing);
        return std::pair{std::min(a, b), std::max(a, b)};
    };
    const auto [leftStart, leftEnd] = intervalAt(0);
    const auto [rightStart, rightEnd] = intervalAt(box.width());
    const qreal left = leftStart < 0 && leftEnd > 0 ? leftEnd : 0;
    const qreal right =
        rightStart < box.width() && rightEnd > box.width() ? rightStart : box.width();
    return {left, 0, std::max(0.0, right - left), static_cast<qreal>(box.height())};
}

enum class BlockHeight : std::uint8_t { Box, Content };

[[nodiscard]] int boxPixels(qreal size) {
    return qRound(std::clamp(size, 1.0, 4096.0));
}

class GlyphBlock {
public:
    GlyphBlock(const ResolvedText& text, QSize box, float scale, Inks inks,
               BlockHeight sizing = BlockHeight::Box)
        : layout_(QString(text.text).replace(u'\n', QChar::LineSeparator),
                  fontOf(text.style, scale)) {
        const Formats formats = formatsOf(text, scale, inks);
        QTextOption option(text.style.alignX);
        option.setWrapMode(text.style.wrap ? QTextOption::WordWrap : QTextOption::NoWrap);
        layout_.setTextOption(option);
        layout_.setFormats(formats);
        layout_.setCacheEnabled(true);
        layout_.beginLayout();
        qreal y = 0;
        qreal height = 0;
        const qreal step = static_cast<qreal>(text.style.lineSpacing) * static_cast<qreal>(scale);
        for (auto line = layout_.createLine(); line.isValid(); line = layout_.createLine()) {
            line.setLineWidth(box.width());
            lines_.push_back({.line = line, .y = y});
            height = y + line.height();
            y += step > 0 ? step : line.height();
        }
        layout_.endLayout();
        metrics_.fullHeight = height;
        if (sizing == BlockHeight::Content)
            box.setHeight(boxPixels(height));
        qreal top = 0;
        if (text.style.alignY.testFlag(Qt::AlignVCenter))
            top = (box.height() - height) / 2;
        else if (text.style.alignY.testFlag(Qt::AlignBottom))
            top = box.height() - height;
        for (auto& row : lines_) {
            metrics_.clippedWidth |= row.line.naturalTextWidth() > box.width();
            row.y += top;
            const qreal bottom = row.y + row.line.height();
            metrics_.clippedHeight |= bottom > box.height() || row.y < 0;
            if (bottom <= 0 || row.y >= box.height() ||
                (!text.style.showClippedLine && (row.y < 0 || bottom > box.height()))) {
                row.line = {};
            } else if (row.line.naturalTextWidth() > box.width()) {
                fitWidth(row, formats, box, text.style);
            }
            if (row.line.isValid()) {
                const QRectF clip = row.clip.value_or(QRectF(QPointF(), box));
                metrics_.visible |= row.line.naturalTextRect().translated(0, row.y) & clip;
            }
        }
    }

    [[nodiscard]] TextMetrics metrics() const { return metrics_; }

    void draw(QPainter& p, QPoint offset) const {
        for (const auto& row : lines_) {
            if (!row.line.isValid())
                continue;
            const QPointF at(offset.x(), row.y + offset.y());
            if (row.clip) {
                const QPainterStateGuard guard{&p};
                p.setClipRect(row.clip->translated(offset.x(), 0), Qt::IntersectClip);
                row.line.draw(&p, at);
            } else {
                row.line.draw(&p, at);
            }
        }
    }

private:
    struct Row {
        QTextLine line{};
        qreal y{};
        std::unique_ptr<QTextLayout> replacement{};
        std::optional<QRectF> clip{};
    };
    TextMetrics metrics_;
    QTextLayout layout_;
    std::vector<Row> lines_;

    void fitWidth(Row& row, const Formats& formats, QSize box, const TextStyle& style) const {
        const int start = row.line.textStart();
        int length = row.line.textLength();
        if (length > 0 && layout_.text().at(start + length - 1) == QChar::LineSeparator)
            --length;
        if (style.ellipsis)
            row.replacement = elidedLine(layout_, formats, start, length, box.width(), style);
        else if (style.showClippedSymbol)
            return; // the glyph texture itself clips the shaped line
        else if (style.wrap)
            // Wrapped lines clamp cursorToX to their width; measure the same
            // unbreakable word unwrapped to see the cluster's true outer edge.
            row.replacement = fragment(layout_, formats, start, length, {}, box.width());
        if (row.replacement) {
            const auto line = row.replacement->lineAt(0);
            row.y += row.line.ascent() - line.ascent(); // keep the original baseline
            row.line = line;
        } else if (style.ellipsis) {
            row.line = {}; // not even a whole ellipsis fits
        }
        if (row.line.isValid() && !style.ellipsis)
            row.clip = wholeSymbolClip(row.line, box);
    }
};

void paintText(QPainter& p, const ResolvedText& text, const QRect& box, float scale) {
    const auto& style = text.style;
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setFont(fontOf(style, scale));
    auto flagBits = static_cast<unsigned>(static_cast<int>(style.alignX | style.alignY));
    if (style.wrap)
        flagBits |= static_cast<unsigned>(Qt::TextWordWrap);
    const int flags = static_cast<int>(flagBits);
    bool plain = text.spans.empty() && style.lineSpacing == 0;
    if (plain && (style.ellipsis || !style.showClippedSymbol || !style.showClippedLine)) {
        // Keep QPainter's original rounding/placement wherever its own layout
        // fits, including a vertically cropped block when partial lines are on.
        const QRectF bounds = p.boundingRect(QRectF(box), flags, text.text);
        plain = (bounds.width() <= box.width() || (!style.ellipsis && style.showClippedSymbol)) &&
                (bounds.height() <= box.height() || style.showClippedLine);
    }
    std::optional<GlyphBlock> content;
    std::optional<GlyphBlock> silhouette;
    const auto draw = [&](QPoint offset, QColor color, Inks inks) {
        p.setPen(color);
        if (plain) {
            p.drawText(box.translated(offset), flags, text.text);
            return;
        }
        // A halo has many passes but only one layout; fonts stay the same,
        // while the painter's pen replaces all span colours.
        auto& block = inks == Inks::SpanColours || text.spans.empty() ? content : silhouette;
        if (!block)
            block.emplace(text, box.size(), scale, inks);
        block->draw(p, offset);
    };
    if (style.shadow) {
        const int unit = scaledPixels(1, scale);
        draw({unit, unit}, QColor(0, 0, 0, style.color.alpha() * 3 / 5), Inks::PainterPen);
    }
    if (style.outline > 0) {
        const int o = scaledPixels(style.outline, scale);
        for (int dx = -o; dx <= o; ++dx)
            for (int dy = -o; dy <= o; ++dy)
                if (dx != 0 || dy != 0)
                    draw({dx, dy}, QColor(0, 0, 0, style.color.alpha()), Inks::PainterPen);
    }
    draw({}, style.color, Inks::SpanColours);
}

// Measurement and painting advance by the same height. A wrapped element is
// one row, so the interval belongs between elements, never between its lines.
[[nodiscard]] TextMetrics layoutRows(const ResolvedText& block, QSize box, float scale,
                                     QPainter* painter) {
    TextMetrics result;
    const auto gap = double{block.rowInterval} * double{scale};
    const QRectF viewport{QPointF{}, box};
    const auto fixed = std::max(0.0, double{block.rowExtent.value_or(0.0F)} * double{scale});
    const QSize rowBox{box.width(), boxPixels(fixed)};
    const auto sizing = block.rowExtent ? BlockHeight::Box : BlockHeight::Content;
    qreal top = 0;
    for (const auto& row : block.rows) {
        const auto measured = GlyphBlock(row, rowBox, scale, Inks::SpanColours, sizing).metrics();
        qreal height = measured.fullHeight;
        if (block.rowExtent)
            height = fixed;
        else if (row.text.isEmpty())
            height = QFontMetricsF(fontOf(row.style, scale)).height();
        const auto bottom = top + height;
        result.fullHeight = bottom;
        result.clippedWidth |= measured.clippedWidth;
        result.clippedHeight |= bottom > box.height() || top < 0 || measured.fullHeight > height;
        if (height > 0 && top < box.height() && bottom > 0 && !row.text.isEmpty()) {
            const QRectF bounds{0.0, top, static_cast<double>(box.width()), height};
            const auto clip = viewport & bounds;
            if (painter) {
                const QPainterStateGuard guard{painter};
                painter->setClipRect(clip, Qt::IntersectClip);
                painter->translate(0.0, top);
                const auto pixels = boxPixels(height);
                paintText(*painter, row, QRect{0, 0, box.width(), pixels}, scale);
            }
            result.visible |= measured.visible.translated(0.0, top) & clip;
        }
        top = bottom + gap;
    }
    result.fullHeight = std::max(0.0, result.fullHeight);
    return result;
}

} // namespace

TextMetrics measureText(const ResolvedText& text, QSizeF units, float scale) {
    if (text.text.isEmpty() && text.rows.empty())
        return {};
    if (units.isEmpty())
        return {.visible = {},
                .clippedWidth = units.width() <= 0,
                .clippedHeight = units.height() <= 0};
    const auto pixels = [scale](qreal size) { return boxPixels(size * double{scale}); };
    const QSize box{pixels(units.width()), pixels(units.height())};
    if (!text.rows.empty())
        return layoutRows(text, box, scale, nullptr);
    return GlyphBlock(text, box, scale, Inks::SpanColours).metrics();
}

QImage rasterizeTextImage(const ResolvedText& text, int wPx, int hPx, float scale) {
    QImage image(wPx, hPx, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        if (text.rows.empty())
            paintText(painter, text, image.rect(), scale);
        else
            static_cast<void>(layoutRows(text, image.size(), scale, &painter));
    }
    return image.convertToFormat(QImage::Format_RGBA8888);
}

} // namespace aoui::render
