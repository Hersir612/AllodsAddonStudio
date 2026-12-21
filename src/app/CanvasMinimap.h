#pragma once

#include <cstddef>

#include <QPoint>
#include <QRectF>
#include <QWidget>

#include "app/minimap_map.h"

class QLabel;
class QSlider;
class QToolButton;

namespace aoui::app {

class RenderView;

// The canvas navigator: the whole form at a glance, with the viewport drawn on
// it as a frame, and a zoom slider under it. A floating panel over the canvas
// rather than a dock -- scxmleditor's Navigator is one, and the window already
// carries nineteen docks; a twentieth for 200x150 pixels is a bad trade.
//
// It draws RenderView's own picks, not a second layout of its own. A second
// layout would disagree with the canvas about everything the canvas takes into
// account -- the tree's eye and padlock, Isolate, the previewed button state,
// the containers a run fills -- and a navigator that disagrees with the canvas
// is worse than no navigator.
//
// Dragging inside the map centres the camera there; dragging the header moves
// the panel; the size grip at the bottom-right resizes it. Position and size
// live in QSettings (globally, not per addon: it is furniture, not a property
// of the addon being edited).
class CanvasMinimap : public QWidget {
    Q_OBJECT

public:
    // The canvas it navigates is also the widget it floats over: a CHILD of the
    // RenderView, not a sibling in the canvas host's grid. The selection pill
    // already proves a plain QWidget composites over the QRhi surface from
    // there; a sibling over a QRhiWidget is a stacking question nobody needs to
    // ask twice.
    explicit CanvasMinimap(RenderView* view);
    ~CanvasMinimap() override = default;

    // A QWidget holding live child pointers: copying/moving is meaningless.
    CanvasMinimap(const CanvasMinimap&) = delete ("widgets are not copyable");
    CanvasMinimap& operator=(const CanvasMinimap&) = delete ("widgets are not copyable");
    CanvasMinimap(CanvasMinimap&&) = delete ("widgets are not copyable");
    CanvasMinimap& operator=(CanvasMinimap&&) = delete ("widgets are not copyable");

    // Restore the stored geometry (or place it bottom-right) and show.
    void showAndRestore();
    // Store the geometry; called on hide and by the window on close.
    void saveGeometrySetting() const;

    // What the map is showing right now, in map-widget coordinates: the frame
    // the viewport occupies, and how many widget boxes were drawn. Only the
    // self-test asks -- it is the one thing about a navigator worth asserting
    // (that it agrees with the camera) and the one thing a screenshot cannot.
    [[nodiscard]] QRectF viewportFrame() const;
    [[nodiscard]] int boxCount() const { return m_boxCount; }

    // Keeps the panel inside the canvas when the canvas is resized, and reads
    // the size grip's release. Public because QObject declares it public --
    // narrowing an override's visibility is a lie to anyone holding the base.
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    // The panel was closed from its own × (the View menu's action follows it).
    void closed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    // The rectangle the form is drawn into (the panel minus header and slider).
    [[nodiscard]] QRectF mapArea() const;
    // That rectangle and the canvas's virtual size, resolved into a placement.
    [[nodiscard]] minimap::Fit fit() const;
    // Map-widget coordinates <-> the canvas's virtual units.
    [[nodiscard]] QPointF toVirtual(QPointF local) const;
    [[nodiscard]] QRectF toLocal(QRectF virtualRect) const;
    // Repaint only when something the map draws actually moved: contentPainted
    // fires on every frame, and a form with an animated layer paints for ever.
    void refreshIfChanged();
    void syncSliderFromCamera();
    void clampIntoParent();
    void placeByDefault(); // bottom-right of the canvas, with a gap

    RenderView* m_view;        // not owned; the canvas this navigates
    QLabel* m_title = nullptr; // "Navigator" + the zoom percentage
    QSlider* m_zoom = nullptr; // log-scaled over RenderView's zoom range
    QToolButton* m_close = nullptr;
    bool m_syncingSlider = false; // slider <-> camera loop guard
    bool m_draggingPanel = false; // header drag in progress
    QPoint m_dragOffset;          // cursor -> panel origin, during that drag
    bool m_draggingView = false;  // map drag in progress (camera follows)
    bool m_placed = false;        // somebody chose this geometry (see the resize filter)
    std::size_t m_signature = 0;  // what was drawn last (see refreshIfChanged)
    int m_boxCount = 0;           // widget boxes drawn in the last paint
};

} // namespace aoui::app
