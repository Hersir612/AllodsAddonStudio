#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <QColor>
#include <QPointF>
#include <QString>

#include "base/contracts.h"
#include "model/widget_align.h"
#include "model/widget_placement.h"
#include "render/draw_common.h"
#include "render/layout.h"
#include "render/measure.h"

// The geometry of the editor's own furniture -- the checker backdrop, the
// anchor ties, the snap hairlines, the marquee, the grid, the guides and the
// Alt measurement -- as pure functions: what to draw goes in, flat-coloured
// quads come out, appended to the caller's vertex buffer. None of it exists in
// the game; the canvas (app/RenderView.cpp) decides WHEN each is drawn, and
// what is here says only WHERE. Kept apart from the canvas so it can be held to
// its numbers without a window (tests/test_overlay_geometry.cpp).
//
// Sizes that should look the same at every zoom are given in device pixels and
// divided by `zoom` here, which is why most of these take it. `zoom` is the
// canvas's own and is NOT a precondition: a canvas that has no pixels yet fits
// its content at zoom 0, and the unbounded quads that follow are drawn for
// nobody. A contract here would abort the editor on its way up.
namespace aoui::render {

// An overlay's text and where its centre goes, in virtual units. The canvas
// draws these after the overlay's lines, at a constant size on screen.
using OverlayLabel = std::pair<QString, QPointF>;

// Offsets that keep an overlay label clear of its line/cursor (device px).
inline constexpr float kLabelAboveCursorPx = 14.0f;
inline constexpr float kLabelRightOfCursorPx = 24.0f;
inline constexpr float kLabelBesideLinePx = 16.0f;
inline constexpr float kLabelAboveLinePx = 10.0f;

// The furniture's palette and its sizes in device pixels.
inline constexpr QColor kCheckerLight(120, 120, 120);
inline constexpr QColor kCheckerDark(90, 90, 90);
inline constexpr float kCheckerCell = 32.0f; // virtual units: the backdrop zooms with the content
inline constexpr QColor kAnchorTieColor(255, 190, 40, 220); // amber
inline constexpr float kAnchorTiePx = 1.5f;
inline constexpr float kAnchorTickPx = 4.0f; // half length of a tie's end tick
inline constexpr QColor kSnapLineColor(255, 80, 255, 200); // magenta
// Far enough to cross any canvas at any pan: a snap line has no ends.
inline constexpr float kSnapLineReach = 100000.0f;
inline constexpr QColor kMarqueeFill(100, 160, 255, 50);
inline constexpr QColor kMarqueeOutline(100, 160, 255, 200);
inline constexpr QColor kGridMajorColor(255, 255, 255, 60);
inline constexpr QColor kGridMinorColor(255, 255, 255, 26);
inline constexpr float kHairlinePx = 1.0f; // grid lines and guides
inline constexpr QColor kGuideColor(0, 190, 255, 190);
inline constexpr QColor kMeasureColor(255, 90, 90, 230);
inline constexpr QColor kMeasureExtensionColor(255, 90, 90, 90); // faint edge extensions
inline constexpr float kMeasureLinePx = 1.5f;
inline constexpr float kMeasureCapPx = 3.5f; // half length of a dimension line's end tick

// Two-tone checker: real contrast check for translucent game art.
inline void appendCheckerBackdrop(std::vector<float>& verts, float vw, float vh) {
    constexpr float kCell = kCheckerCell;
    // Counted on the cell index, not on a float that accumulates: the last
    // column/row is the one whose left/top edge still falls inside.
    const int cols = static_cast<int>(std::ceil(vw / kCell));
    const int rows = static_cast<int>(std::ceil(vh / kCell));
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < cols; ++col) {
            const float cx = static_cast<float>(col) * kCell;
            const float cy = static_cast<float>(row) * kCell;
            const bool odd = (col + row) % 2 != 0;
            appendQuad(verts, cx, cy, std::min(kCell, vw - cx), std::min(kCell, vh - cy),
                       odd ? kCheckerLight : kCheckerDark);
        }
}

// Anchor ties: the selection's per-axis Align made visible — amber lines
// from the anchored edge (or center) to the parent edge it hangs from,
// with tick marks at both ends. Answers "why did it land there".
inline void appendAnchorTies(std::vector<float>& verts, const Rect& wr, const Rect& pr,
                             const model::WidgetPlacementXY& pl, float zoom) {
    const QColor tie = kAnchorTieColor;
    const float thinTie = kAnchorTiePx / zoom;
    const float tick = kAnchorTickPx / zoom;
    const float midX = wr.x + wr.w / 2;
    const float midY = wr.y + wr.h / 2;
    const auto hTie = [&](float x0, float x1, float y) {
        if (x1 < x0)
            std::swap(x0, x1);
        appendQuad(verts, x0, y - thinTie / 2, std::max(x1 - x0, thinTie), thinTie, tie);
        appendQuad(verts, x0 - thinTie / 2, y - tick, thinTie, 2 * tick, tie);
        appendQuad(verts, x1 - thinTie / 2, y - tick, thinTie, 2 * tick, tie);
    };
    const auto vTie = [&](float y0, float y1, float x) {
        if (y1 < y0)
            std::swap(y0, y1);
        appendQuad(verts, x - thinTie / 2, y0, thinTie, std::max(y1 - y0, thinTie), tie);
        appendQuad(verts, x - tick, y0 - thinTie / 2, 2 * tick, thinTie, tie);
        appendQuad(verts, x - tick, y1 - thinTie / 2, 2 * tick, thinTie, tie);
    };
    using A = model::WidgetAlign;
    const A ax = pl.X.Align.value_or(A::WIDGET_ALIGN_LOW);
    if (ax == A::WIDGET_ALIGN_LOW || ax == A::WIDGET_ALIGN_LOW_ABS || ax == A::WIDGET_ALIGN_BOTH)
        hTie(pr.x, wr.x, midY);
    if (ax == A::WIDGET_ALIGN_HIGH || ax == A::WIDGET_ALIGN_BOTH)
        hTie(wr.x + wr.w, pr.x + pr.w, midY);
    if (ax == A::WIDGET_ALIGN_CENTER)
        hTie(pr.x + pr.w / 2, midX, midY);
    const A ay = pl.Y.Align.value_or(A::WIDGET_ALIGN_LOW);
    if (ay == A::WIDGET_ALIGN_LOW || ay == A::WIDGET_ALIGN_LOW_ABS || ay == A::WIDGET_ALIGN_BOTH)
        vTie(pr.y, wr.y, midX);
    if (ay == A::WIDGET_ALIGN_HIGH || ay == A::WIDGET_ALIGN_BOTH)
        vTie(wr.y + wr.h, pr.y + pr.h, midX);
    if (ay == A::WIDGET_ALIGN_CENTER)
        vTie(pr.y + pr.h / 2, midY, midX);
}

// Snap guides while dragging: magenta hairlines across the whole canvas. Each
// line is {vertical?, position}.
inline void appendSnapLines(std::vector<float>& verts,
                            std::span<const std::pair<bool, float>> lines, float thin) {
    for (const auto& [vertical, pos] : lines) {
        constexpr float kReach = kSnapLineReach;
        if (vertical)
            appendQuad(verts, pos - thin / 2, -kReach, thin, 2 * kReach, kSnapLineColor);
        else
            appendQuad(verts, -kReach, pos - thin / 2, 2 * kReach, thin, kSnapLineColor);
    }
}

// Marquee: translucent fill + outline while the rubber band is dragged. The
// two corners come in the order the drag made them.
inline void appendMarquee(std::vector<float>& verts, QPointF start, QPointF end, float thin) {
    const Rect mq{.x = std::min(static_cast<float>(start.x()), static_cast<float>(end.x())),
                  .y = std::min(static_cast<float>(start.y()), static_cast<float>(end.y())),
                  .w = std::abs(static_cast<float>(end.x() - start.x())),
                  .h = std::abs(static_cast<float>(end.y() - start.y()))};
    appendQuad(verts, mq.x, mq.y, mq.w, mq.h, kMarqueeFill);
    appendOutline(verts, mq, thin, kMarqueeOutline);
}

// Grid overlay: faint hairlines every `gridStep` virtual units across the
// virtual canvas, every 5th stronger. A step that would collapse below ~6
// device px drops out (minors first), so zooming out thins the grid to the
// majors and then to nothing instead of washing the canvas solid.
//
// The step is positive: the lines are counted by it, and a zero step would
// count for ever.
inline void appendGrid(std::vector<float>& verts, int gridStep, float zoom, float vw, float vh)
    AOUI_PRE(gridStep > 0) {
    constexpr int kMajorEvery = 5;
    constexpr float kMinVisiblePx = 6.0f;
    const float minorPx = static_cast<float>(gridStep) * zoom;
    const bool minors = minorPx >= kMinVisiblePx;
    const bool majors = minorPx * static_cast<float>(kMajorEvery) >= kMinVisiblePx;
    const float t = kHairlinePx / zoom;
    // The axis rides as a type, not a bool: `lines(vw, true)` said nothing.
    enum class GridAxis : std::uint8_t { Vertical, Horizontal };
    const auto lines = [&](float extent, GridAxis axis) {
        for (int i = 0; static_cast<float>(i * gridStep) <= extent; ++i) {
            const bool major = i % kMajorEvery == 0;
            if (!(major ? majors : minors))
                continue;
            const auto pos = static_cast<float>(i * gridStep);
            const QColor c = major ? kGridMajorColor : kGridMinorColor;
            if (axis == GridAxis::Vertical)
                appendQuad(verts, pos - t / 2, 0.0f, t, vh, c);
            else
                appendQuad(verts, 0.0f, pos - t / 2, vw, t, c);
        }
    };
    if (minors || majors) {
        lines(vw, GridAxis::Vertical);
        lines(vh, GridAxis::Horizontal);
    }
}

// The user's guides: one hairline each, across the virtual canvas.
inline void appendGuides(std::vector<float>& verts, std::span<const float> vertical,
                         std::span<const float> horizontal, float zoom, float vw, float vh) {
    const float t = kHairlinePx / zoom;
    const QColor gc = kGuideColor;
    for (const float g : vertical)
        appendQuad(verts, g - t / 2, 0.0f, t, vh, gc);
    for (const float g : horizontal)
        appendQuad(verts, 0.0f, g - t / 2, vw, t, gc);
}

// Alt measurement overlay: the hovered rect outlined, the distances between it
// and the selection as dimension lines with end ticks, and a label per line.
inline void appendMeasurement(std::vector<float>& verts, std::vector<OverlayLabel>& labels,
                              const Rect& selected, const Rect& hovered, float zoom) {
    const QColor mc = kMeasureColor;
    appendOutline(verts, hovered, kMeasureLinePx / zoom, mc);
    const auto meas = measureBetween(selected, hovered);
    const float lt = kMeasureLinePx / zoom;
    const float cap = kMeasureCapPx / zoom;
    for (const MeasureLine& ln : meas.lines) {
        if (ln.vertical) {
            appendQuad(verts, ln.x - lt / 2, ln.y, lt, ln.len, mc);
            appendQuad(verts, ln.x - cap, ln.y - lt / 2, 2 * cap, lt, mc);
            appendQuad(verts, ln.x - cap, ln.y + ln.len - lt / 2, 2 * cap, lt, mc);
            labels.emplace_back(QString::number(std::lround(ln.len)),
                                QPointF(static_cast<qreal>(ln.x + kLabelBesideLinePx / zoom),
                                        static_cast<qreal>(ln.y + ln.len / 2)));
        } else {
            appendQuad(verts, ln.x, ln.y - lt / 2, ln.len, lt, mc);
            appendQuad(verts, ln.x - lt / 2, ln.y - cap, lt, 2 * cap, mc);
            appendQuad(verts, ln.x + ln.len - lt / 2, ln.y - cap, lt, 2 * cap, mc);
            labels.emplace_back(QString::number(std::lround(ln.len)),
                                QPointF(static_cast<qreal>(ln.x + ln.len / 2),
                                        static_cast<qreal>(ln.y - kLabelAboveLinePx / zoom)));
        }
    }
    const QColor ec = kMeasureExtensionColor;
    for (const MeasureExtension& ex : meas.extensions) {
        if (ex.vertical)
            appendQuad(verts, ex.x - lt / 2, ex.y, lt, ex.len, ec);
        else
            appendQuad(verts, ex.x, ex.y - lt / 2, ex.len, lt, ec);
    }
}

} // namespace aoui::render
