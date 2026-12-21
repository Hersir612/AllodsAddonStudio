#pragma once

#include <QStyledItemDelegate>

namespace aoui::app {

// Inspector value editor: a combo box for leaves that expose a fixed choice set
// (enums, bool) via PropertyModel::Roles::EnumValues; the default line edit
// otherwise.
class PropertyDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model,
                      const QModelIndex& index) const override;
};

} // namespace aoui::app
