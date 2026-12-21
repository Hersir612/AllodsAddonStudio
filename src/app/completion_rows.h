#pragma once

#include <utility>

#include <QAbstractItemModel>
#include <QIcon>
#include <QList>
#include <QObject>
#include <QRangeModel>
#include <QString>
#include <QVariant>

#include "app/CodeEdit.h"

// The rows of the script editor's completion popup, and the model over them.
//
// The rows ARE the model (QRangeModel, Qt 6.10): a QList of plain structs with
// one function saying what a row answers to each role, instead of an item
// object allocated per row and filled role by role on every reply from the
// language server.
namespace aoui::app {

// One row: what it shows and what accepting it does. `resolveIndex` is the
// row's place in the language server's last reply, or -1 for a word of the
// editor's own vocabulary, which has nothing to resolve.
struct CompletionRow {
    QIcon icon{};
    QString label{};
    QString insertText{}; // empty: the label is what gets inserted
    QString toolTip{};
    int resolveIndex = -1;
    bool snippet = false; // insertText uses the snippet grammar
};

} // namespace aoui::app

// What a row answers to each role the completer, its popup and CodeEdit ask
// for -- QRangeModel's customisation point.
template <>
struct QRangeModel::ItemAccess<aoui::app::CompletionRow> {
    [[nodiscard]] static QVariant readRole(const aoui::app::CompletionRow& row, int role) {
        using aoui::app::CodeEdit;
        switch (role) {
            case Qt::DisplayRole:
            case Qt::EditRole: return row.label; // EditRole is what the completer matches on
            case Qt::DecorationRole: return row.icon;
            case Qt::ToolTipRole: return row.toolTip.isEmpty() ? QVariant() : QVariant(row.toolTip);
            case CodeEdit::kInsertTextRole: return row.insertText;
            case CodeEdit::kSnippetRole: return row.snippet;
            case CodeEdit::kResolveIndexRole: return row.resolveIndex;
            default: return {};
        }
    }
};

namespace aoui::app {

// The model, owned by `parent` (a QCompleter deletes the model it is given a
// replacement for when it is that model's parent).
[[nodiscard]] inline QAbstractItemModel* makeCompletionModel(QList<CompletionRow> rows,
                                                             QObject* parent) {
    return new QRangeModel(std::move(rows), parent);
}

} // namespace aoui::app
