#include "app/RulerBar.h"

#include <cmath>

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterStateGuard>

#include "app/RenderView.h"

namespace aoui::app {

namespace {

constexpr int kThicknessPx = 22;    // ruler strip thickness (logical px)
constexpr int kLabelSpacingPx = 60; // minimum logical px between labeled ticks

// The label step in virtual units: the smallest 1/2/5×10^n that keeps labels
// at least kLabelSpacingPx apart on screen.
qreal niceStep(qreal virtualPerPx) {
    const qreal raw = kLabelSpacingPx * virtualPerPx;
    const qreal step = std::pow(10.0, std::floor(std::log10(raw)));
    for (const qreal m : {1.0, 2.0, 5.0, 10.0}) {
        if (step * m >= raw)
            return step * m;
    }
    return step * 10.0;
}

} // namespace

RulerBar::RulerBar(Qt::Orientation orientation, RenderView* view, QWidget* parent)
    : QWidget(parent), m_orientation(orientation), m_view(view) {
    if (m_orientation == Qt::Horizontal)
        setFixedHeight(kThicknessPx);
    else
        setFixedWidth(kThicknessPx);
    QFont f = font();
    f.setPointSizeF(7.5);
    setFont(f);
    // Hint at the guide drag: the top ruler pulls guides down, the left right.
    setCursor(m_orientation == Qt::Horizontal ? Qt::SplitVCursor : Qt::SplitHCursor);
}

void RulerBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_guideDragging = true;
    // The top (horizontal) strip creates a horizontal guide, the left one a
    // vertical guide.
    m_view->beginGuideDrag(m_orientation == Qt::Vertical
                               ? RenderView::GuideAxis::Vertical
                               : RenderView::GuideAxis::Horizontal);
    streamGuideDrag(event->globalPosition());
}

void RulerBar::mouseMoveEvent(QMouseEvent* event) {
    if (m_guideDragging)
        streamGuideDrag(event->globalPosition());
    else
        QWidget::mouseMoveEvent(event);
}

void RulerBar::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_guideDragging) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    m_guideDragging = false;
    streamGuideDrag(event->globalPosition());
    m_view->endGuideDrag();
}

void RulerBar::streamGuideDrag(QPointF globalPos) {
    // Map through the view: the camera lives in its device pixels.
    const QPointF inView = m_view->mapFromGlobal(globalPos);
    const qreal dpr = m_view->devicePixelRatioF();
    const auto zoom = static_cast<qreal>(m_view->zoom());
    if (zoom <= 0.0)
        return;
    const QPointF cursorVirtual((inView.x() * dpr - m_view->pan().x()) / zoom,
                                (inView.y() * dpr - m_view->pan().y()) / zoom);
    const bool vertical = m_orientation == Qt::Vertical; // guide axis
    m_view->updateGuideDrag(
        static_cast<float>(vertical ? cursorVirtual.x() : cursorVirtual.y()), cursorVirtual);
}

void RulerBar::setMarker(qreal virtualPos) {
    m_marker = virtualPos;
    update();
}

void RulerBar::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    const QPalette& pal = palette();
    p.fillRect(rect(), pal.window());

    const bool horizontal = m_orientation == Qt::Horizontal;
    const int len = horizontal ? width() : height();
    const int thick = horizontal ? height() : width();

    // The camera lives in the render target's device pixels; this widget paints
    // in logical px. virtual -> logical: (v * zoom + pan) / dpr.
    const qreal dpr = m_view->devicePixelRatioF();
    const auto zoom = static_cast<qreal>(m_view->zoom());
    const qreal pan = horizontal ? m_view->pan().x() : m_view->pan().y();
    if (zoom <= 0.0 || dpr <= 0.0)
        return;
    const auto toWidget = [&](qreal v) { return (v * zoom + pan) / dpr; };
    const qreal v0 = -pan / zoom;              // virtual at the strip's start
    const qreal v1 = (len * dpr - pan) / zoom; // virtual at the strip's end

    const QColor tickC = pal.color(QPalette::WindowText);
    p.setPen(tickC);

    const qreal step = niceStep(dpr / zoom);
    const qreal minor = step / 5.0;
    const QFontMetrics fm(font());
    // Counted on the tick index rather than on a float that accumulates its
    // own step: the first tick is the last multiple of `minor` at or before v0.
    const qreal first = std::floor(v0 / minor) * minor;
    const auto tickCount = static_cast<long long>(std::floor((v1 - first) / minor)) + 1;
    for (long long i = 0; i < tickCount; ++i) {
        const qreal v = first + static_cast<qreal>(i) * minor;
        const int x = static_cast<int>(std::lround(toWidget(v)));
        if (x < 0 || x > len)
            continue;
        const bool labeled = std::abs(std::remainder(v, step)) < minor / 2.0;
        const int tick = labeled ? thick / 2 : thick / 4;
        if (horizontal)
            p.drawLine(x, thick - tick, x, thick);
        else
            p.drawLine(thick - tick, x, thick, x);
        if (!labeled)
            continue;
        const QString label = QString::number(std::llround(v));
        if (horizontal) {
            p.drawText(x + 2, fm.ascent() + 1, label);
        } else {
            // vertical ruler: labels rotated along the strip
            const QPainterStateGuard rotated{&p};
            p.translate(fm.ascent() + 1, x - 2);
            p.rotate(-90);
            p.drawText(0, 0, label);
        }
    }

    // The edge line against the canvas, then the cursor marker on top.
    p.drawLine(horizontal ? QLine(0, thick - 1, len, thick - 1)
                          : QLine(thick - 1, 0, thick - 1, len));
    if (!std::isnan(m_marker)) {
        const int x = static_cast<int>(std::lround(toWidget(m_marker)));
        if (x >= 0 && x <= len) {
            p.setPen(QColor(255, 80, 80));
            p.drawLine(horizontal ? QLine(x, 0, x, thick) : QLine(0, x, thick, x));
        }
    }
}

} // namespace aoui::app
