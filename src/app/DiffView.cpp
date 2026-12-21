#include "app/DiffView.h"

#include "model/graph_diff.h"

#include <QBrush>
#include <QColor>
#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace aoui::app {

namespace {

// The three delta families map to add / remove / change colours.
struct Style {
    QColor colour;
    QString kindLabel;
};

Style styleFor(reflect::GraphDelta::Kind kind) {
    using K = reflect::GraphDelta::Kind;
    switch (kind) {
        case K::FieldAdded:
            return {.colour = QColor(80, 170, 80), .kindLabel = QObject::tr("added")};
        case K::ObjectAdded:
            return {.colour = QColor(80, 170, 80), .kindLabel = QObject::tr("object added")};
        case K::FieldRemoved:
            return {.colour = QColor(200, 90, 90), .kindLabel = QObject::tr("removed")};
        case K::ObjectRemoved:
            return {.colour = QColor(200, 90, 90), .kindLabel = QObject::tr("object removed")};
        case K::TypeChanged:
            return {.colour = QColor(210, 160, 60), .kindLabel = QObject::tr("type changed")};
        case K::FieldChanged: break;
    }
    return {.colour = QColor(210, 190, 70), .kindLabel = QObject::tr("changed")};
}

} // namespace

DiffView::DiffView(QWidget* parent)
    : QWidget(parent), m_header(new QLabel(tr("No comparison run yet."))),
      m_tree(new QTreeWidget) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_header->setStyleSheet(QStringLiteral("padding: 2px; font-weight: bold;"));
    layout->addWidget(m_header);

    m_tree->setRootIsDecorated(false);
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({tr("Object"), tr("Field / Change"), tr("Baseline"), tr("Compared")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    layout->addWidget(m_tree, 1);
}

void DiffView::clear() {
    m_tree->clear();
    m_header->setText(tr("No comparison run yet."));
}

void DiffView::showDeltas(const QString& baseline, const QString& compared,
                          const std::vector<reflect::GraphDelta>& deltas) {
    m_tree->clear();
    if (deltas.empty()) {
        m_header->setText(tr("“%1” and “%2” are identical.").arg(baseline, compared));
        return;
    }
    m_header->setText(tr("%1 difference(s): “%2” (baseline) vs “%3” (compared)")
                          .arg(deltas.size())
                          .arg(baseline, compared));

    for (const reflect::GraphDelta& d : deltas) {
        const Style s = styleFor(d.kind);
        const QString field = d.field.isEmpty() ? QStringLiteral("(%1)").arg(s.kindLabel)
                                                : d.field;
        auto* item = new QTreeWidgetItem(m_tree);
        item->setText(0, d.path);
        item->setText(1, field);
        item->setText(2, d.before);
        item->setText(3, d.after);
        const QBrush brush(s.colour);
        for (int col = 0; col < 4; ++col)
            item->setForeground(col, brush);
    }
    for (int col = 0; col < 4; ++col)
        m_tree->resizeColumnToContents(col);
}

} // namespace aoui::app
