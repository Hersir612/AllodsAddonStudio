#pragma once

// Private helpers shared by the MainWindow_*.cpp translation units: the
// undoable canvas move / drag-reparent commands and the drill-in breadcrumb
// bar (used by buildDocks/buildMenusAndToolbar and the methods that stayed
// in MainWindow.cpp).

#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QHBoxLayout>
#include <QLabel>
#include <QStringList>
#include <QToolButton>
#include <QUndoCommand>
#include <QWidget>

#include "app/MainWindow.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/widget_ops.h"
#include "model/ref.h"
#include "model/widget.h"
#include "model/widget_placement.h"

namespace aoui::emu {
class AddonRuntime;
}

namespace aoui::app {

// The screen a run is laid out in, as the canvas takes it: the run picks
// clicks in its own layout, so the canvas must draw that one -- its virtual
// size, and the real pixels a virtual unit is (WIDGET_ALIGN_LOW_ABS). One
// definition for the two moments it is asked: the run going onto the canvas,
// and its window being resized.
[[nodiscard]] RenderView::RunScreen runScreenOf(const emu::AddonRuntime& run);

// A toolbar edit, drag or nudge. Refresh the inspector once per gesture,
// including a group move. Its reset signal also repaints the canvas.
class MoveWidgetCommand : public QUndoCommand {
public:
    MoveWidgetCommand(PropertyModel* properties, model::Widget* widget,
                      model::WidgetPlacementXY before, model::WidgetPlacementXY after)
        : m_properties(properties) {
        m_moves.push_back(
            {.widget = widget, .before = std::move(before), .after = std::move(after)});
        setText(MainWindow::tr("move widget"));
    }
    MoveWidgetCommand(
        PropertyModel* properties,
        const std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>>& before)
        : m_properties(properties) {
        m_moves.reserve(before.size());
        for (const auto& [widget, original] : before)
            m_moves.push_back({.widget = widget, .before = original, .after = widget->Placement});
        setText(before.size() > 1 ? MainWindow::tr("move %1 widgets").arg(before.size())
                                  : MainWindow::tr("move widget"));
    }
    void redo() override {
        for (const auto& move : m_moves)
            move.widget->Placement = move.after;
        m_properties->refresh();
    }
    void undo() override {
        for (const auto& move : m_moves)
            move.widget->Placement = move.before;
        m_properties->refresh();
    }

private:
    struct Move {
        model::Widget* widget = nullptr;
        model::WidgetPlacementXY before{};
        model::WidgetPlacementXY after{};
    };
    PropertyModel* m_properties;
    std::vector<Move> m_moves;
};

// Undoable drag reparent / reorder of a direct child widget: move `child` out of
// `oldParent`'s Children and into `newParent`'s at `index`. Snapshots both
// affected Children vectors so undo restores them exactly. `refresh` rebuilds the
// views without touching the shared undo stack (this command lives on it).
class ReparentCommand : public QUndoCommand {
public:
    ReparentCommand(model::Widget* child, model::Widget* oldParent, model::Widget* newParent,
                    int index, std::function<void()> refresh)
        : m_child(child), m_old(oldParent), m_new(newParent), m_index(index),
          m_refresh(std::move(refresh)), m_oldSnapshot(oldParent->Children),
          m_newSnapshot(newParent->Children) {
        setText(MainWindow::tr("reparent widget"));
    }
    void redo() override {
        applyMove();
        m_refresh();
    }
    void undo() override {
        m_old->Children = m_oldSnapshot;
        if (m_new != m_old)
            m_new->Children = m_newSnapshot;
        m_refresh();
    }

private:
    void applyMove() { ops::reparentChild(*m_child, *m_old, *m_new, m_index); }

    model::Widget* m_child;
    model::Widget* m_old;
    model::Widget* m_new;
    int m_index;
    std::function<void()> m_refresh;
    std::vector<model::Ref<model::Widget>> m_oldSnapshot;
    std::vector<model::Ref<model::Widget>> m_newSnapshot;
};

// Undoable "paste properties": apply a copied Widget-base style onto `target`.
// Snapshots the target's current style into a detached Widget so undo restores
// it exactly. `refresh` re-syncs the inspector/canvas without clearing the stack.
class PastePropertiesCommand : public QUndoCommand {
public:
    PastePropertiesCommand(model::Widget* target, const model::Widget& clip,
                           std::function<void()> refresh)
        : m_target(target), m_before(std::make_unique<model::Widget>()),
          m_after(std::make_unique<model::Widget>()), m_refresh(std::move(refresh)) {
        ops::copyWidgetStyle(*target, *m_before); // current state, for undo
        ops::copyWidgetStyle(clip, *m_after);     // the pasted style
        setText(MainWindow::tr("paste properties"));
    }
    void redo() override {
        ops::copyWidgetStyle(*m_after, *m_target);
        m_refresh();
    }
    void undo() override {
        ops::copyWidgetStyle(*m_before, *m_target);
        m_refresh();
    }

private:
    model::Widget* m_target;
    std::unique_ptr<model::Widget> m_before;
    std::unique_ptr<model::Widget> m_after;
    std::function<void()> m_refresh;
};

// The drill-in breadcrumb: flat clickable segments ("Form › Panel › Btn").
// Callback-based (no moc): MainWindow rebuilds it on every drill change.
class CrumbBar final : public QWidget {
public:
    explicit CrumbBar(QWidget* parent = nullptr)
        : QWidget(parent), m_box(new QHBoxLayout(this)) {
        m_box->setContentsMargins(6, 1, 6, 1);
        m_box->setSpacing(0);
        m_box->addStretch(1);
        hide();
    }

    void setPath(const QStringList& names, const std::function<void(int)>& onClick) {
        for (const QWidget* old : std::exchange(m_segments, {}))
            delete old;
        for (int i = 0; i < names.size(); ++i) {
            if (i > 0) {
                auto* sep = new QLabel(QStringLiteral("›"), this);
                m_box->insertWidget(m_box->count() - 1, sep);
                m_segments.push_back(sep);
            }
            auto* btn = new QToolButton(this);
            btn->setText(names.at(i));
            btn->setAutoRaise(true);
            btn->setEnabled(i + 1 < names.size()); // the tail is where we are
            QObject::connect(btn, &QToolButton::clicked, this,
                             [onClick, i] { onClick(i); });
            m_box->insertWidget(m_box->count() - 1, btn);
            m_segments.push_back(btn);
        }
        setVisible(names.size() > 1);
    }

private:
    QHBoxLayout* m_box = nullptr;
    std::vector<QWidget*> m_segments;
};

} // namespace aoui::app
