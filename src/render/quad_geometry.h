#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <inplace_vector>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "render/layout.h"
#include "render/turn.h"

// The geometry of a turned textured quad, kept apart from the GPU so it can be
// checked by arithmetic alone.
//
// WidgetSafe:Rotate and PlayRotationEffect turn a widget's BackLayer and
// FrontLayer textures "относительно центра виджета против часовой стрелки",
// and a widget that clips cuts whatever pokes out of it ("для предотвращения
// обрезания текстур виджет должен иметь флаг clipContent = false"). A turned
// quad cut by an upright window is no longer a quad: it is a convex polygon of
// up to eight corners, each of which must still sample the texel it would
// have. That polygon is what these functions build; draw_common.h fans it into
// the renderers' triangles.
namespace aoui::render {

// One corner of a textured polygon: where it is, and which texel it samples.
struct TexPoint {
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
};

// `dst` and its uv window, turned `radians` counter-clockwise AS THE SCREEN
// SHOWS IT about (pivotX, pivotY). Screen y grows downwards, so the visual
// counter-clockwise turn is the mathematical one with y flipped: a point to the
// right of the pivot moves UP. Corners in drawing order: top-left, top-right,
// bottom-right, bottom-left of the untouched quad.
[[nodiscard]] inline std::array<TexPoint, 4> rotatedQuad(const Rect& dst, float u0, float v0,
                                                         float u1, float v1, float pivotX,
                                                         float pivotY, float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const auto turn = [&](float x, float y, float u, float v) {
        const float dx = x - pivotX;
        const float dy = y - pivotY;
        return TexPoint{.x = pivotX + dx * c + dy * s, .y = pivotY - dx * s + dy * c, .u = u, .v = v};
    };
    return {turn(dst.x, dst.y, u0, v0), turn(dst.x + dst.w, dst.y, u1, v0),
            turn(dst.x + dst.w, dst.y + dst.h, u1, v1), turn(dst.x, dst.y + dst.h, u0, v1)};
}

// The part of a convex `polygon` inside `window` (Sutherland--Hodgman, one
// window edge at a time). Every corner an edge creates is interpolated from
// the two it cuts between -- position AND uv, in the same proportion -- which
// is what keeps the visible part sampling the texels it would have. Empty when
// nothing of the polygon is inside.
[[nodiscard]] inline std::vector<TexPoint> clippedPolygon(std::span<const TexPoint> polygon,
                                                          const Rect& window) {
    enum class Edge : std::uint8_t { Left, Right, Top, Bottom };
    // How far inside the edge a point is; negative outside.
    const auto inside = [&window](Edge edge, const TexPoint& p) {
        switch (edge) {
            case Edge::Left: return p.x - window.x;
            case Edge::Right: return window.x + window.w - p.x;
            case Edge::Top: return p.y - window.y;
            case Edge::Bottom: return window.y + window.h - p.y;
        }
        return 0.0F;
    };
    const auto between = [](const TexPoint& a, const TexPoint& b, float t) {
        return TexPoint{.x = a.x + (b.x - a.x) * t,
                        .y = a.y + (b.y - a.y) * t,
                        .u = a.u + (b.u - a.u) * t,
                        .v = a.v + (b.v - a.v) * t};
    };
    std::vector<TexPoint> current(polygon.begin(), polygon.end());
    for (const Edge edge : {Edge::Left, Edge::Right, Edge::Top, Edge::Bottom}) {
        if (current.empty())
            break;
        std::vector<TexPoint> next;
        next.reserve(current.size() + 1);
        TexPoint previous = current.back();
        float previousDepth = inside(edge, previous);
        for (const TexPoint& point : current) {
            const float depth = inside(edge, point);
            // The crossing is only computed where the signs differ, so the
            // denominator is never zero.
            if ((depth >= 0.0F) != (previousDepth >= 0.0F))
                next.push_back(between(previous, point, previousDepth / (previousDepth - depth)));
            if (depth >= 0.0F)
                next.push_back(point);
            previous = point;
            previousDepth = depth;
        }
        current = std::move(next);
    }
    // A sliver cut down to a line or a point covers nothing.
    if (current.size() < 3)
        current.clear();
    return current;
}

// The upright box around `polygon`: what the layout asks of a turned quad
// before drawing it ("is any of it inside the window at all?").
[[nodiscard]] inline Rect boundsOf(std::span<const TexPoint> polygon) {
    if (polygon.empty())
        return Rect{};
    float left = std::numeric_limits<float>::max();
    float top = std::numeric_limits<float>::max();
    float right = std::numeric_limits<float>::lowest();
    float bottom = std::numeric_limits<float>::lowest();
    for (const TexPoint& p : polygon) {
        left = std::min(left, p.x);
        top = std::min(top, p.y);
        right = std::max(right, p.x);
        bottom = std::max(bottom, p.y);
    }
    return Rect{.x = left, .y = top, .w = right - left, .h = bottom - top};
}

// A quad carried by a subtree turn (render/turn.h): every corner moved by
// `carried`, each still sampling the texel it did. Applied after the quad's own
// turn, so a widget turned in place inside a turning parent turns in place
// first and is then carried round with the rest.
[[nodiscard]] inline std::array<TexPoint, 4> carriedQuad(std::array<TexPoint, 4> quad,
                                                         const Affine2& carried) {
    for (TexPoint& corner : quad) {
        const Point moved = apply(carried, Point{.x = corner.x, .y = corner.y});
        corner.x = moved.x;
        corner.y = moved.y;
    }
    return quad;
}

// A layer's quad as it is drawn: turned `radians` counter-clockwise about the
// centre of `pivotBox` (the widget's own box -- a texture that does not fill
// its widget still turns about the widget's centre), then carried by a subtree
// turn when there is one. The one spelling of that chain: the renderers draw
// it (draw_common.h), and the layout culls a layer by where it reaches -- two
// copies could disagree, and the cull would drop a quad that is on screen.
[[nodiscard]] inline std::array<TexPoint, 4> turnedQuad(const Rect& r, const Rect& pivotBox,
                                                        float radians,
                                                        const std::optional<Affine2>& carried,
                                                        float u0 = 0.0F, float v0 = 0.0F,
                                                        float u1 = 0.0F, float v1 = 0.0F) {
    const Point pivot = centreOf(pivotBox);
    const std::array<TexPoint, 4> turned =
        rotatedQuad(r, u0, v0, u1, v1, pivot.x, pivot.y, radians);
    return carried.has_value() ? carriedQuad(turned, *carried) : turned;
}

// Where a nine-slice is drawn at all.
//
// A WidgetLayerTiledTexture's Layout names three parts along each axis: the
// low cap, the middle, the high cap. A middle of ZERO is a texture with no
// middle -- two caps cut from one picture -- and the game then draws the caps
// and nothing between them. UniverseMeter's drop-down is exactly that: a
// 32-pixel picture, LeftX 8, MiddleX 0, RightX 24, on a button as wide as the
// label beside it; the label shows through the gap, and a renderer that
// stretches "the middle" anyway paints the picture's seam column over it.
//
// One axis: the stretch [start, start + size) with caps `lo` and `hi`.
struct AxisStrip {
    float at = 0.0F;
    float size = 0.0F;
};

// What Layout.MiddleX / MiddleY says about the part between the caps.
enum class SliceMiddle : std::uint8_t { Stretched, Absent };

[[nodiscard]] constexpr SliceMiddle sliceMiddle(int layoutMiddle) {
    return layoutMiddle != 0 ? SliceMiddle::Stretched : SliceMiddle::Absent;
}

// At most the two caps. (Not constexpr: libstdc++ 16's inplace_vector is a
// constant expression only for a type with no member initializers.)
using AxisStrips = std::inplace_vector<AxisStrip, 2>;

[[nodiscard]] inline AxisStrips nineSliceStrips(float start, float size, float lo, float hi,
                                                SliceMiddle middle) {
    AxisStrips out;
    const auto add = [&out](float at, float length) {
        if (length > 0.0F)
            out.push_back(AxisStrip{.at = at, .size = length});
    };
    // With a middle, or with caps that already meet, the whole stretch is
    // drawn. So is a layout that names no caps on this axis at all: that is a
    // layer nobody cut into parts, not one whose middle was cut out.
    if (middle == SliceMiddle::Stretched || lo + hi >= size || lo + hi <= 0.0F) {
        add(start, size);
        return out;
    }
    add(start, lo);
    add(start + size - hi, hi);
    return out;
}

// The windows of `r` a nine-slice with these caps covers: `r` itself in the
// ordinary case, up to four corner pieces when both middles are missing, none
// when there is nothing to draw.
using NineSliceWindows = std::inplace_vector<Rect, 4>;

struct NineSliceCaps {
    float left = 0.0F;
    float top = 0.0F;
    float right = 0.0F;
    float bottom = 0.0F;
    SliceMiddle middleX = SliceMiddle::Stretched; // Absent: Layout.MiddleX is zero
    SliceMiddle middleY = SliceMiddle::Stretched;
};

[[nodiscard]] inline NineSliceWindows nineSliceWindows(const Rect& r, const NineSliceCaps& caps) {
    NineSliceWindows out;
    const AxisStrips xs = nineSliceStrips(r.x, r.w, caps.left, caps.right, caps.middleX);
    const AxisStrips ys = nineSliceStrips(r.y, r.h, caps.top, caps.bottom, caps.middleY);
    for (const AxisStrip& y : ys)
        for (const AxisStrip& x : xs)
            out.push_back(Rect{.x = x.at, .y = y.at, .w = x.size, .h = y.size});
    return out;
}

} // namespace aoui::render
