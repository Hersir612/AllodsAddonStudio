#pragma once

#include <algorithm>
#include <cstdint>

#include <QColor>

#include "render/layout.h"

// The canvas' shared look and camera: one definition for the window renderer
// (RenderView) and the offscreen one. These used to live twice — named
// constants in offscreen.h admitting in a comment that they "mirror
// RenderView's", and bare literals in RenderView.cpp that grep could not tie
// to them.
namespace aoui::render {

// Fraction of the viewport the fitted content occupies (the rest is breathing
// room around the addon).
inline constexpr float kFitMargin = 0.92F;
// The virtual canvas (CornflowerBlue, as the C# original painted it).
inline constexpr QColor kBackdropColor{100, 149, 237};
// Outside the canvas.
inline constexpr QColor kClearColor{47, 47, 79};
// The editor's wireframe: a thin rectangle round every widget's bounds, so an
// empty panel or a text view with nothing in it can still be seen and picked
// while editing. The game draws no such thing, so a run never shows it and
// neither does the --screenshot CLI; while editing it is the user's choice.
enum class Wireframe : std::uint8_t { Shown, Hidden };
inline constexpr QColor kWireframeColor{40, 40, 40, 160};
// Its line, in device pixels whatever the zoom.
inline constexpr float kWireframePx = 1.5F;
// Dynamic vertex buffer size of either renderer; uploads and draws clamp to it.
inline constexpr quint32 kVertexBytes = 1U << 22U;

struct Camera {
    float zoom = 1.0F;
    float panX = 0.0F;
    float panY = 0.0F;
};

// Fit `box` into a pxW x pxH viewport, centred, with the shared margin — the
// one formula behind RenderView::fitView and the offscreen capture. A
// degenerate box keeps the default camera.
[[nodiscard]] inline Camera fitCamera(const Rect& box, float pxW, float pxH) {
    if (box.w <= 0 || box.h <= 0)
        return {};
    Camera cam;
    cam.zoom = std::min(pxW / box.w, pxH / box.h) * kFitMargin;
    // Centre the box: a virtual point p maps to pan + p*zoom (see the mvp).
    cam.panX = (pxW - box.w * cam.zoom) * 0.5F - box.x * cam.zoom;
    cam.panY = (pxH - box.h * cam.zoom) * 0.5F - box.y * cam.zoom;
    return cam;
}

} // namespace aoui::render
