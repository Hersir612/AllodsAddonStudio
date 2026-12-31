#pragma once

#include <QToolBar>

#include "model/widget_placement.h" // WidgetPlacementXY passed by value in the signal

class QComboBox;
class QDoubleSpinBox;

namespace aoui::model {
class Widget;
}

namespace aoui::app {

// The Placement quick-toolbar: Align + Sizing + Pos/Size/HighPos per axis for the
// selected widget. It only knows how to read a widget's placement into its
// controls and turn edited controls back into a placement; it does not own undo
// or the canvas. On an edit it emits `placementCommitted(widget, before, after)`
// and the window pushes the undoable change / repaints. Values inherited from a
// prototype (own field null) are tinted, matching the C# MistyRose cue.
class PlacementToolbar : public QToolBar {
    Q_OBJECT

public:
    explicit PlacementToolbar(QWidget* parent = nullptr);

    // Sync the controls from `w` (null disables the bar). Also used to refresh
    // after an external change so the inherited-value tints stay correct.
    void setWidget(model::Widget* w);
    void refresh() { setWidget(m_widget); }

signals:
    // The user edited a field: `before` is the widget's placement prior to this
    // edit, `after` the new values. The owner turns this into one undo step.
    void placementCommitted(model::Widget* w, model::WidgetPlacementXY before,
                            model::WidgetPlacementXY after);

private:
    model::Widget* m_widget = nullptr; // the widget the toolbar edits
    bool m_syncing = false;            // guard while populating from a widget

    struct Controls {
        QComboBox* align = nullptr;
        QComboBox* sizing = nullptr;
        QDoubleSpinBox* pos = nullptr;
        QDoubleSpinBox* size = nullptr;
        QDoubleSpinBox* high = nullptr;
    };
    Controls m_x;
    Controls m_y;
};

} // namespace aoui::app
