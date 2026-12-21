#pragma once

#include <limits>

#include <QWidget>

namespace aoui::app {

class RenderView;

// A ruler strip along one canvas edge: tick marks and labels in the canvas's
// virtual coordinates (the units widget placements use), following the camera.
// A thin marker line tracks the cursor; it reads the camera from the
// RenderView it flanks and repaints on cameraChanged / hoverMoved. Dragging
// out of the strip pulls a new guide line onto the canvas (the top ruler makes
// horizontal guides, the left one vertical) — the drag streams the cursor to
// RenderView, which commits the guide on release.
class RulerBar : public QWidget {
    Q_OBJECT

public:
    RulerBar(Qt::Orientation orientation, RenderView* view, QWidget* parent = nullptr);

    // Move the cursor marker (virtual units along this ruler's axis).
    void setMarker(qreal virtualPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    // Forward the drag position to the view (virtual units on the guide axis).
    void streamGuideDrag(QPointF globalPos);

    Qt::Orientation m_orientation;
    RenderView* m_view; // not owned; lives in the same canvas host
    qreal m_marker = std::numeric_limits<qreal>::quiet_NaN();
    bool m_guideDragging = false;
};

} // namespace aoui::app
