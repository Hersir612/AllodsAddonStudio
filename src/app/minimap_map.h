#pragma once

#include <algorithm>
#include <cmath>

#include <QPointF>
#include <QRectF>
#include <QSizeF>

// The navigator's arithmetic, with no widget in it: where the form goes inside
// the map rectangle, which part of it the viewport covers, and how a zoom
// slider's travel maps onto a canvas zoom.
//
// Its own header because it is the part that can be wrong quietly. A navigator
// that draws the boxes fine but puts the viewport frame in the wrong place is
// a navigator that lies, and a screenshot of one looks exactly like a
// screenshot of a correct one -- so this is asked in a suite, not by eye.
namespace aoui::app::minimap {

// Where the form is drawn: the map rectangle in widget coordinates and the
// virtual canvas that has to fit inside it, uniformly scaled and centred.
struct Fit {
    qreal scale = 0; // widget pixels per virtual unit; 0 when nothing fits
    qreal offsetX = 0;
    qreal offsetY = 0;

    [[nodiscard]] bool valid() const { return scale > 0; }
};

[[nodiscard]] inline Fit fitInto(QRectF area, QSizeF virtualSize) {
    if (virtualSize.width() <= 0 || virtualSize.height() <= 0 || area.width() <= 0 ||
        area.height() <= 0)
        return {};
    const qreal scale =
        std::min(area.width() / virtualSize.width(), area.height() / virtualSize.height());
    return {.scale = scale,
            .offsetX = area.x() + (area.width() - virtualSize.width() * scale) / 2.0,
            .offsetY = area.y() + (area.height() - virtualSize.height() * scale) / 2.0};
}

[[nodiscard]] inline QRectF toLocal(const Fit& fit, QRectF virtualRect) {
    if (!fit.valid())
        return {};
    return {fit.offsetX + virtualRect.x() * fit.scale, fit.offsetY + virtualRect.y() * fit.scale,
            virtualRect.width() * fit.scale, virtualRect.height() * fit.scale};
}

[[nodiscard]] inline QPointF toVirtual(const Fit& fit, QPointF local) {
    if (!fit.valid())
        return {};
    return {(local.x() - fit.offsetX) / fit.scale, (local.y() - fit.offsetY) / fit.scale};
}

// What the canvas viewport covers, in virtual units. The camera maps a virtual
// point to device pixels as `px = pan + virtual * zoom`, so the visible box
// starts at -pan/zoom and is as wide as the viewport divided by the zoom.
[[nodiscard]] inline QRectF viewportInVirtual(QPointF pan, qreal zoom, QSizeF viewportPx) {
    if (zoom <= 0)
        return {};
    return {-pan.x() / zoom, -pan.y() / zoom, viewportPx.width() / zoom,
            viewportPx.height() / zoom};
}

// The zoom slider is logarithmic over [minZoom, maxZoom]: half the travel below
// 100 %, half above. Linearly, every zoom anybody actually works at would sit
// in the first few percent of the groove.
[[nodiscard]] inline qreal zoomForSlider(int value, int steps, qreal minZoom, qreal maxZoom) {
    if (steps <= 0 || minZoom <= 0 || maxZoom <= minZoom)
        return minZoom;
    const qreal t = std::clamp(static_cast<qreal>(value) / steps, qreal{0}, qreal{1});
    return std::exp(std::log(minZoom) + (std::log(maxZoom) - std::log(minZoom)) * t);
}

[[nodiscard]] inline int sliderForZoom(qreal zoom, int steps, qreal minZoom, qreal maxZoom) {
    if (steps <= 0 || minZoom <= 0 || maxZoom <= minZoom || zoom <= 0)
        return 0;
    const qreal t = (std::log(std::clamp(zoom, minZoom, maxZoom)) - std::log(minZoom)) /
                    (std::log(maxZoom) - std::log(minZoom));
    return std::clamp(static_cast<int>(std::lround(t * steps)), 0, steps);
}

} // namespace aoui::app::minimap
