#pragma once

#include <vector>

#include <QWidget>

// graph_diff.h pulls the full model::XdbObject definition; keeping it out of this
// moc-processed header avoids the QMetaTypeId-before-Q_DECLARE_METATYPE clash the
// other model-touching components hit. GraphDelta is only named by reference here.
namespace aoui::reflect {
struct GraphDelta;
}

class QLabel;
class QTreeWidget;

namespace aoui::app {

// A dock that shows the result of comparing two addon graphs (Tools ▸ Compare
// with addon…): one colour-coded row per field- or object-level difference,
// green for additions, red for removals, amber for changes. Read-only.
class DiffView : public QWidget {
    Q_OBJECT

public:
    explicit DiffView(QWidget* parent = nullptr);

    // Populate the table from a diff of `baseline` (the open addon) against
    // `compared` (the other addon); the names label the two value columns.
    void showDeltas(const QString& baseline, const QString& compared,
                    const std::vector<reflect::GraphDelta>& deltas);
    void clear();

private:
    QLabel* m_header = nullptr;
    QTreeWidget* m_tree = nullptr;
};

} // namespace aoui::app
