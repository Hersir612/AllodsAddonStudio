#pragma once

#include <functional>

class QWidget;
class QUndoStack;

namespace aoui::model {
class Widget;
}

namespace aoui::app {
class AddonDocument;

void generateComponent(QWidget* window, AddonDocument& doc, model::Widget& parent, QUndoStack& undo,
                       std::function<void(model::Widget*)> refresh);
void manageIcons(QWidget* window, AddonDocument& doc, QUndoStack& undo,
                 std::function<void(model::Widget*)> refresh);
} // namespace aoui::app
