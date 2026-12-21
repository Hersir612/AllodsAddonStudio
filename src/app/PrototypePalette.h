#pragma once

#include <QWidget>

class QLineEdit;
class QTreeWidget;

namespace aoui::app {

// The mime type a palette drag carries: UTF-8 "<type>\n<variant>". The canvas
// accepts it and asks the window to stamp the prototype at the drop point.
inline constexpr const char* kPrototypeMime = "application/x-aoui-prototype";

// A palette dock listing the stock widget prototypes from the embedded
// catalog, grouped by widget type with the catalog's icons, over a filter
// field (matching variants keep their category visible and expanded).
// Double-clicking a variant asks the window to stamp it under the current
// selection; dragging one onto the canvas — with its icon as the drag
// thumbnail — stamps it at the drop point. It carries no model state.
class PrototypePalette : public QWidget {
    Q_OBJECT

public:
    explicit PrototypePalette(QWidget* parent = nullptr);

signals:
    // Insert the named template variant of `type` (resolved against the catalog
    // by the window, which owns the addon graph).
    void insertRequested(const QString& type, const QString& variantName);

private:
    void applyFilter(const QString& needle);

    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
};

} // namespace aoui::app
