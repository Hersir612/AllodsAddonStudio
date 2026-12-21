#include "app/CanvasMinimap.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <QEvent>
#include <QHBoxLayout>
#include <QHashFunctions>
#include <QHideEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QSettings>
#include <QShowEvent>
#include <QSizeGrip>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/RenderView.h"
#include "app/minimap_map.h"
#include "render/layout.h"

namespace aoui::app {

namespace {

constexpr int kHeaderPx = 20;
constexpr int kSliderPx = 18;
constexpr int kMarginPx = 5;
constexpr int kDefaultW = 220;
constexpr int kDefaultH = 176;
constexpr int kEdgeGapPx = 12; // gap to the canvas corner when placed by default

constexpr int kSliderSteps = 1000;
constexpr auto kMinZoom = static_cast<qreal>(RenderView::kMinZoom);
constexpr auto kMaxZoom = static_cast<qreal>(RenderView::kMaxZoom);

[[nodiscard]] QString settingsKey() {
    return QStringLiteral("canvas/navigatorGeometry");
}

// The layout works in float, QPainter in qreal; the widening is spelled out
// because -Wdouble-promotion is an error in this tree.
[[nodiscard]] QRectF asRectF(const render::Rect& r) {
    return {static_cast<qreal>(r.x), static_cast<qreal>(r.y), static_cast<qreal>(r.w),
            static_cast<qreal>(r.h)};
}

} // namespace

CanvasMinimap::CanvasMinimap(RenderView* view)
    : QWidget(view), m_view(view), m_title(new QLabel(this)),
      m_zoom(new QSlider(Qt::Horizontal, this)), m_close(new QToolButton(this)) {
    setObjectName(QStringLiteral("canvasNavigator"));
    setMinimumSize(140, 110);
    resize(kDefaultW, kDefaultH);
    setCursor(Qt::ArrowCursor); // the canvas under it sets its own

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(kMarginPx, 2, kMarginPx, 2);
    box->setSpacing(2);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(2);
    // The header is the panel's drag handle, so nothing in it may swallow the
    // press -- the label included.
    m_title->setAttribute(Qt::WA_TransparentForMouseEvents);
    QFont small = m_title->font();
    small.setPointSizeF(small.pointSizeF() * 0.85);
    m_title->setFont(small);
    header->addWidget(m_title, 1);
    m_close->setText(QStringLiteral("×"));
    m_close->setAutoRaise(true);
    m_close->setFixedSize(kHeaderPx, kHeaderPx);
    m_close->setToolTip(tr("Hide the navigator"));
    connect(m_close, &QToolButton::clicked, this, [this] {
        hide();
        emit closed();
    });
    header->addWidget(m_close);
    box->addLayout(header);

    box->addStretch(1); // the map itself is painted, not a child widget

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(0, 0, 0, 0);
    footer->setSpacing(2);
    m_zoom->setRange(0, kSliderSteps);
    m_zoom->setFixedHeight(kSliderPx);
    m_zoom->setToolTip(tr("Canvas zoom"));
    connect(m_zoom, &QSlider::valueChanged, this, [this](int value) {
        if (m_syncingSlider)
            return;
        m_view->setZoom(
            static_cast<float>(minimap::zoomForSlider(value, kSliderSteps, kMinZoom, kMaxZoom)));
    });
    footer->addWidget(m_zoom, 1);
    // The grip resizes us behind our back, so the decision it represents is
    // read off its own mouse release rather than guessed from a resize event
    // (a plain show() produces one of those too).
    auto* grip = new QSizeGrip(this);
    grip->installEventFilter(this);
    footer->addWidget(grip, 0, Qt::AlignBottom);
    box->addLayout(footer);

    connect(m_view, &RenderView::cameraChanged, this, &CanvasMinimap::refreshIfChanged);
    connect(m_view, &RenderView::contentPainted, this, &CanvasMinimap::refreshIfChanged);
    m_view->installEventFilter(this);
    syncSliderFromCamera();
    hide();
}

QRectF CanvasMinimap::mapArea() const {
    return QRectF(rect()).adjusted(kMarginPx, kHeaderPx + 4, -kMarginPx, -(kSliderPx + 4));
}

minimap::Fit CanvasMinimap::fit() const {
    return minimap::fitInto(mapArea(), m_view->currentVirtualSize());
}

QRectF CanvasMinimap::toLocal(QRectF virtualRect) const {
    return minimap::toLocal(fit(), virtualRect);
}

QPointF CanvasMinimap::toVirtual(QPointF local) const {
    return minimap::toVirtual(fit(), local);
}

QRectF CanvasMinimap::viewportFrame() const {
    return toLocal(minimap::viewportInVirtual(m_view->pan(), static_cast<qreal>(m_view->zoom()),
                                              m_view->viewportPixelSize()));
}

void CanvasMinimap::refreshIfChanged() {
    if (!isVisible())
        return;
    // Everything the map draws, folded into one number: the boxes, the canvas
    // extent and the camera. contentPainted arrives once per frame and a form
    // with an animated layer never stops producing frames -- without this the
    // navigator would repaint sixty times a second to show the same picture.
    std::size_t sig = qHash(m_view->picks().size());
    for (const render::Pick& p : m_view->picks())
        sig = qHashMulti(sig, p.rect.x, p.rect.y, p.rect.w, p.rect.h);
    for (const render::Rect& r : m_view->selectionRects())
        sig = qHashMulti(sig, r.x, r.y, r.w, r.h);
    const QSizeF vs = m_view->currentVirtualSize();
    sig = qHashMulti(sig, vs.width(), vs.height(), m_view->zoom(), m_view->pan().x(),
                     m_view->pan().y(), m_view->viewportPixelSize().width(),
                     m_view->viewportPixelSize().height());
    if (sig == m_signature)
        return;
    m_signature = sig;
    syncSliderFromCamera();
    update();
}

void CanvasMinimap::syncSliderFromCamera() {
    const float zoom = m_view->zoom();
    m_syncingSlider = true;
    m_zoom->setValue(
        minimap::sliderForZoom(static_cast<qreal>(zoom), kSliderSteps, kMinZoom, kMaxZoom));
    m_syncingSlider = false;
    m_title->setText(tr("Navigator — %1%").arg(std::lround(zoom * 100.0f)));
}

void CanvasMinimap::paintEvent(QPaintEvent* event) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QPalette& pal = palette();

    // The panel itself: opaque, because it is read against whatever the addon
    // happens to draw underneath it.
    painter.fillRect(rect(), pal.color(QPalette::Window));
    painter.setPen(pal.color(QPalette::Mid));
    painter.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));

    const QSizeF vs = m_view->currentVirtualSize();
    m_boxCount = 0;
    if (vs.width() <= 0 || vs.height() <= 0) {
        QWidget::paintEvent(event);
        return;
    }

    // The virtual canvas: the sheet the form is placed on.
    const QRectF sheet = toLocal(QRectF(0, 0, vs.width(), vs.height()));
    painter.fillRect(sheet, pal.color(QPalette::Base));
    painter.setPen(pal.color(QPalette::Mid));
    painter.drawRect(sheet);

    // Every widget box, hairline. Boxes below a pixel are dropped rather than
    // drawn as dots: at navigator scale a whole panel of tiny widgets would
    // otherwise turn into a grey smear that hides the shape of the form.
    QColor box = pal.color(QPalette::Text);
    box.setAlpha(90);
    painter.setPen(box);
    for (const render::Pick& p : m_view->picks()) {
        const QRectF r = toLocal(asRectF(p.rect));
        if (r.width() < 1.0 || r.height() < 1.0)
            continue;
        painter.drawRect(r);
        ++m_boxCount;
    }

    // The selection, filled, so it is findable on a busy form.
    QColor hi = pal.color(QPalette::Highlight);
    painter.setPen(hi);
    hi.setAlpha(110);
    for (const render::Rect& r : m_view->selectionRects()) {
        const QRectF local = toLocal(asRectF(r));
        painter.fillRect(local, hi);
        painter.drawRect(local);
    }

    // The viewport, last and on top of everything: it is what the panel is for.
    const QRectF frame = viewportFrame();
    if (frame.isValid()) {
        painter.setPen(QPen(QColor(255, 160, 0), 2));
        painter.drawRect(frame.intersected(sheet.adjusted(-1, -1, 1, 1)));
    }
    QWidget::paintEvent(event);
}

void CanvasMinimap::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (event->position().y() <= kHeaderPx) { // the header is the drag handle
        m_draggingPanel = true;
        m_dragOffset = event->globalPosition().toPoint() - pos();
        return;
    }
    if (mapArea().contains(event->position())) {
        m_draggingView = true;
        m_view->centerOn(toVirtual(event->position()));
        return;
    }
    QWidget::mousePressEvent(event);
}

void CanvasMinimap::mouseMoveEvent(QMouseEvent* event) {
    if (m_draggingPanel) {
        move(event->globalPosition().toPoint() - m_dragOffset);
        clampIntoParent();
        return;
    }
    if (m_draggingView) {
        m_view->centerOn(toVirtual(event->position()));
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void CanvasMinimap::mouseReleaseEvent(QMouseEvent* event) {
    if (m_draggingPanel || m_draggingView) {
        if (m_draggingPanel)
            m_placed = true; // it is where somebody put it now, not where it fell
        m_draggingPanel = false;
        m_draggingView = false;
        saveGeometrySetting();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void CanvasMinimap::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    // Deliberately NOT marking the panel "placed" here. A show() alone
    // produces a resize (the layout settles the panel to its own idea of a
    // size), and taking that for a decision pinned the navigator to the
    // top-left corner: it stopped following the canvas before the canvas had
    // ever had a size. Only a move by hand, or a restored geometry, counts.
    m_signature = 0; // the map is laid out against the panel size
    update();
}

void CanvasMinimap::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (m_placed)
        clampIntoParent();
    else
        placeByDefault();
    refreshIfChanged();
}

void CanvasMinimap::hideEvent(QHideEvent* event) {
    saveGeometrySetting();
    QWidget::hideEvent(event);
}

bool CanvasMinimap::eventFilter(QObject* watched, QEvent* event) {
    // Not gated on isVisible(): while the window is still coming up the canvas
    // gets its real size BEFORE this panel counts as visible (an ancestor is
    // not shown yet), and skipping that resize is exactly how the navigator
    // ends up in the top-left corner of a canvas that was zero-sized when it
    // was placed.
    if (watched == m_view && event->type() == QEvent::Resize) {
        // A panel nobody has placed yet keeps following the corner: the canvas
        // has no size at all while the window is still being built, and a
        // default placement computed against a zero-sized parent would pin the
        // navigator to the top-left forever.
        if (m_placed)
            clampIntoParent();
        else
            placeByDefault();
    }
    if (event->type() == QEvent::MouseButtonRelease &&
        qobject_cast<QSizeGrip*>(watched) != nullptr) {
        m_placed = true; // this size is a decision; remember it
        clampIntoParent();
        saveGeometrySetting();
    }
    return QWidget::eventFilter(watched, event);
}

void CanvasMinimap::placeByDefault() {
    const auto* host = parentWidget();
    if (host == nullptr)
        return;
    move(std::max(0, host->width() - width() - kEdgeGapPx),
         std::max(0, host->height() - height() - kEdgeGapPx));
}

void CanvasMinimap::clampIntoParent() {
    const auto* host = parentWidget();
    if (host == nullptr)
        return;
    const int x = std::clamp(pos().x(), 0, std::max(0, host->width() - width()));
    const int y = std::clamp(pos().y(), 0, std::max(0, host->height() - height()));
    move(x, y);
}

void CanvasMinimap::showAndRestore() {
    const QSettings settings;
    const QRect stored = settings.value(settingsKey()).toRect();
    if (stored.isValid() && stored.width() >= minimumWidth() &&
        stored.height() >= minimumHeight()) {
        setGeometry(stored);
        m_placed = true;
        clampIntoParent();
    } else {
        placeByDefault();
    }
    m_signature = 0;
    show();
    raise();
    refreshIfChanged();
}

void CanvasMinimap::saveGeometrySetting() const {
    // Only a geometry somebody chose is worth storing. This guard is not
    // hygiene, it is the fix for a real defect: the constructor's hide() sends
    // a QHideEvent (Qt sends one whether or not the widget was on screen), so
    // an unguarded save wrote the panel's birth geometry -- 0,0 and the default
    // size -- into the settings BEFORE showAndRestore read them back. The
    // stored top-left corner then won every time, and the navigator could never
    // reach the corner of the canvas it is supposed to sit in.
    if (!m_placed)
        return;
    QSettings().setValue(settingsKey(), geometry());
}

} // namespace aoui::app
