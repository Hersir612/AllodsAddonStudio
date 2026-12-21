#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "render/inherit.h" // render::Axis
#include "render/layout.h"

namespace aoui::render {

// One dimension line of the Alt-hover measurement overlay: starts at (x, y)
// and runs `len` virtual units along its axis. The renderer draws the rounded
// distance as a label next to each line.
struct MeasureLine {
    bool vertical = false;
    float x = 0, y = 0, len = 0;
};

// A faint helper line extending a dimension line's b-side end sideways to the
// rect it measures against (drawn when the rects do not overlap on the
// perpendicular axis, so the dimension line would otherwise end in space).
struct MeasureExtension {
    bool vertical = false;
    float x = 0, y = 0, len = 0;
};

struct Measurement {
    std::vector<MeasureLine> lines;
    std::vector<MeasureExtension> extensions;
};

namespace detail {

struct Span {
    float lo = 0, hi = 0;
    [[nodiscard]] float mid() const { return (lo + hi) / 2; }
};

// Measure along ONE axis: `a`/`b` are the rects' spans on that axis, `cross`
// their spans on the perpendicular axis. An X-axis measurement emits
// horizontal lines, a Y-axis one vertical lines.
inline void measureAxis(const Span& a, const Span& b, const Span& crossA, const Span& crossB,
                        Axis axis, Measurement& out) {
    const bool vertical = axis == Axis::Y;
    const float crossLo = std::max(crossA.lo, crossB.lo);
    const float crossHi = std::min(crossA.hi, crossB.hi);
    const bool crossOverlap = crossLo < crossHi;
    // Where the dimension line sits on the perpendicular axis: centred on the
    // overlap band, else on the selection's own centre.
    const float at = crossOverlap ? (crossLo + crossHi) / 2 : crossA.mid();

    // `bEdge` is the measured b-rect edge the line leads to — the extension
    // (toward b's nearest cross edge) anchors there.
    const auto emitLine = [&](float from, float to, float bEdge) {
        if (to - from < 0.5f)
            return;
        out.lines.push_back({.vertical = vertical,
                             .x = vertical ? at : from,
                             .y = vertical ? from : at,
                             .len = to - from});
        if (!crossOverlap) {
            const float extTo = crossB.hi <= crossA.lo ? crossB.hi : crossB.lo;
            const float lo = std::min(at, extTo);
            const float len = std::abs(at - extTo);
            out.extensions.push_back({.vertical = !vertical,
                                      .x = vertical ? lo : bEdge,
                                      .y = vertical ? bEdge : lo,
                                      .len = len});
        }
    };

    if (a.hi <= b.lo) {
        emitLine(a.hi, b.lo, b.lo); // disjoint: one gap line between the nearest edges
    } else if (b.hi <= a.lo) {
        emitLine(b.hi, a.lo, b.hi);
    } else {
        // Overlapping spans: the distance between each pair of like edges
        // (reads as insets when one rect contains the other).
        emitLine(std::min(a.lo, b.lo), std::max(a.lo, b.lo), b.lo);
        emitLine(std::min(a.hi, b.hi), std::max(a.hi, b.hi), b.hi);
    }
}

} // namespace detail

// Distances between the selected rect `sel` and the hovered rect `other` for
// the Alt measurement overlay: gap lines when the rects are apart, per-edge
// distances when they overlap or contain one another.
[[nodiscard]] inline Measurement measureBetween(const Rect& sel, const Rect& other) {
    Measurement m;
    const detail::Span ax{.lo = sel.x, .hi = sel.x + sel.w};
    const detail::Span ay{.lo = sel.y, .hi = sel.y + sel.h};
    const detail::Span bx{.lo = other.x, .hi = other.x + other.w};
    const detail::Span by{.lo = other.y, .hi = other.y + other.h};
    detail::measureAxis(ax, bx, ay, by, Axis::X, m);
    detail::measureAxis(ay, by, ax, bx, Axis::Y, m);
    return m;
}

} // namespace aoui::render
