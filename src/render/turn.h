#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

// How far a run has turned a widget, and the one piece of geometry a turn of a
// whole SUBTREE needs: a map of the screen that composes.
//
// Rotate and PlayRotationEffect turn a widget's own BackLayer and FrontLayer
// textures about its centre; the layout carries that as ColoredRect::rotation
// and the renderers turn the quad with rotatedQuad, exactly as they always
// have. RotateWithChildren and PlayRotationWithChildrenEffect turn the widget
// «со всеми его дочерними виджетами» -- «вращается лишь геометрия layer-ов»,
// «вокруг "запомненной" точки на экране (центра основного виджета)». A child's
// layers then turn about its ANCESTOR's point, possibly on top of a turn of
// its own and inside another subtree turn above that, and two turns about
// different points compose into a turn about a third point -- or, when the
// angles cancel, into no turn at all but a shift. Only an affine map closes
// under that, so the subtree turn travels down the layout as an Affine2.
namespace aoui::render {

// Whether a run's turn reaches the widget's own textures only, or its whole
// subtree's.
enum class TurnReach : std::uint8_t { Widget, Subtree };

// A point of the virtual screen: the pivot a turn is about, and any point a
// turn is applied to.
struct Point {
    float x = 0.0F;
    float y = 0.0F;
};

// A run's turn of one widget. `radians` is what WidgetSafe:GetRotation reads
// back, counter-clockwise as the screen shows it. `screenPivot` is the point
// RotateWithChildren remembered when it was called -- «запомненной точки на
// экране», so in the screen's REAL pixels: the window changing size moves the
// virtual layout under it, not the point, and a pivot kept in virtual units
// drifted with the layout. The layout divides by its PixelScale to use it.
// Absent, a subtree turns about the widget's centre as it is laid out now.
struct Turn {
    float radians = 0.0F;
    TurnReach reach = TurnReach::Widget;
    std::optional<Point> screenPivot{};
};

// x' = a*x + c*y + tx, y' = b*x + d*y + ty. The identity by default.
struct Affine2 {
    float a = 1.0F;
    float b = 0.0F;
    float c = 0.0F;
    float d = 1.0F;
    float tx = 0.0F;
    float ty = 0.0F;
};

// The turn by `radians` about `pivot`, counter-clockwise AS THE SCREEN SHOWS
// IT -- the convention of rotatedQuad (render/quad_geometry.h): screen y grows
// downwards, so a point to the right of the pivot moves UP.
[[nodiscard]] inline Affine2 turnAbout(Point pivot, float radians) {
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return Affine2{.a = cosine,
                   .b = -sine,
                   .c = sine,
                   .d = cosine,
                   .tx = pivot.x - pivot.x * cosine - pivot.y * sine,
                   .ty = pivot.y + pivot.x * sine - pivot.y * cosine};
}

// `inner` first, then `outer`: apply(compose(outer, inner), p) is
// apply(outer, apply(inner, p)).
[[nodiscard]] inline Affine2 compose(const Affine2& outer, const Affine2& inner) {
    return Affine2{.a = outer.a * inner.a + outer.c * inner.b,
                   .b = outer.b * inner.a + outer.d * inner.b,
                   .c = outer.a * inner.c + outer.c * inner.d,
                   .d = outer.b * inner.c + outer.d * inner.d,
                   .tx = outer.a * inner.tx + outer.c * inner.ty + outer.tx,
                   .ty = outer.b * inner.tx + outer.d * inner.ty + outer.ty};
}

[[nodiscard]] inline Point apply(const Affine2& m, Point p) {
    return Point{.x = m.a * p.x + m.c * p.y + m.tx, .y = m.b * p.x + m.d * p.y + m.ty};
}

// Whether every entry is a number. A turn about a point that is none -- the
// centre of a box whose float arithmetic ran off to an infinity -- would carry
// NaN into every layer below it, drawn as nothing; such a turn is not made.
[[nodiscard]] inline bool isFinite(const Affine2& m) {
    return std::isfinite(m.a) && std::isfinite(m.b) && std::isfinite(m.c) && std::isfinite(m.d) &&
           std::isfinite(m.tx) && std::isfinite(m.ty);
}

} // namespace aoui::render
