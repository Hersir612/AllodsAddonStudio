#include "app/PrototypePalette.h"

#include <QDrag>
#include <QLineEdit>
#include <QMimeData>
#include <QPixmap>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "io/prototypes.h"

namespace aoui::app {

namespace {
constexpr int kTypeRole = Qt::UserRole;
constexpr int kVariantRole = Qt::UserRole + 1;
constexpr int kThumbSide = 48; // drag thumbnail box

// The tree exports drags as the compact kPrototypeMime payload and shows the
// variant's catalog icon as the drag thumbnail, so the user sees WHAT they
// are about to drop, not a generic cursor.
class PaletteTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

protected:
    void startDrag(Qt::DropActions) override {
        const QTreeWidgetItem* item = currentItem();
        if (item == nullptr || item->parent() == nullptr)
            return; // categories don't drag
        auto* mime = new QMimeData;
        mime->setData(QString::fromLatin1(kPrototypeMime),
                      (item->data(0, kTypeRole).toString() + QChar(u'\n') +
                       item->data(0, kVariantRole).toString())
                          .toUtf8());
        auto* drag = new QDrag(this);
        drag->setMimeData(mime);
        const QPixmap icon = item->icon(0).pixmap(kThumbSide, kThumbSide);
        if (!icon.isNull()) {
            drag->setPixmap(icon);
            drag->setHotSpot(QPoint(icon.width() / 2, icon.height() / 2));
        }
        drag->exec(Qt::CopyAction);
    }
};

} // namespace

PrototypePalette::PrototypePalette(QWidget* parent)
    : QWidget(parent), m_search(new QLineEdit(this)), m_tree(new PaletteTree) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    m_search->setPlaceholderText(tr("Filter prototypes…"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &PrototypePalette::applyFilter);
    layout->addWidget(m_search);

    m_tree->setHeaderHidden(true);
    m_tree->setToolTip(tr("Double-click to insert under the selected widget, "
                          "or drag onto the canvas"));
    m_tree->setDragEnabled(true);
    m_tree->setIconSize(QSize(24, 24));
    layout->addWidget(m_tree, 1);

    // Every template variant (skip the blank "Empty" default) of every type,
    // grouped by type, with the catalog's own icons.
    const io::PrototypeCatalog& cat = io::PrototypeCatalog::instance();
    QStringList types = cat.types();
    types.sort();
    for (const QString& type : types) {
        const QList<io::PrototypeVariant>* variants = cat.variantsFor(type);
        if (variants == nullptr)
            continue;
        QTreeWidgetItem* group = nullptr;
        for (const io::PrototypeVariant& v : *variants) {
            if (!v.isTemplate())
                continue;
            if (group == nullptr) {
                group = new QTreeWidgetItem(m_tree, {type});
                group->setFlags(group->flags() & ~Qt::ItemIsDragEnabled &
                                ~Qt::ItemIsSelectable);
                QFont bold = group->font(0);
                bold.setBold(true);
                group->setFont(0, bold);
            }
            auto* item = new QTreeWidgetItem(group, {v.name});
            if (!v.description.isEmpty())
                item->setToolTip(0, v.description);
            if (!v.icon.isEmpty())
                item->setIcon(0, QIcon(QStringLiteral(":/templates/") + v.icon));
            item->setData(0, kTypeRole, type);
            item->setData(0, kVariantRole, v.name);
        }
    }
    m_tree->expandAll();

    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (item->parent() != nullptr)
            emit insertRequested(item->data(0, kTypeRole).toString(),
                                 item->data(0, kVariantRole).toString());
    });
}

void PrototypePalette::applyFilter(const QString& needle) {
    const QString n = needle.trimmed();
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem* group = m_tree->topLevelItem(g);
        bool anyVisible = false;
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem* item = group->child(i);
            const bool matches = n.isEmpty() ||
                                 item->text(0).contains(n, Qt::CaseInsensitive) ||
                                 group->text(0).contains(n, Qt::CaseInsensitive);
            item->setHidden(!matches);
            anyVisible = anyVisible || matches;
        }
        group->setHidden(!anyVisible);
        if (anyVisible && !n.isEmpty())
            group->setExpanded(true);
    }
}

} // namespace aoui::app
