#pragma once

#include <filesystem>

#include <QHash>
#include <QWidget>

#include "io/text_file.h"

class QTableWidget;
class QTableWidgetItem;
class QLabel;

// Forward-declared (pointer only) to keep the full model out of this moc-processed
// header -- the QMetaTypeId-before-Q_DECLARE_METATYPE trap the other model docks
// avoid the same way.
namespace aoui::model {
class UIAddon;
}

namespace aoui::app {

// A dock that lays out every localized string of the addon as a matrix: one row
// per string key, one column per textsGroups locale. Cells show each locale's
// value; a key missing from a locale is highlighted so coverage gaps are obvious.
// Editing an existing cell writes its .txt back with the original encoding.
class LocaleMatrix : public QWidget {
    Q_OBJECT

public:
    explicit LocaleMatrix(QWidget* parent = nullptr);

    // Rebuild the matrix from the addon's textsGroups (null clears it).
    void setAddon(model::UIAddon* addon);

signals:
    void edited(); // suppress the watcher before and after the write
    void fileSaved();

private:
    void onCellChanged(QTableWidgetItem* item);

    // The .txt behind an editable cell, remembered so an edit writes it back.
    struct Cell {
        std::filesystem::path path;
        io::TextEncoding encoding = io::TextEncoding::Utf8;
    };
    QHash<QTableWidgetItem*, Cell> m_cells;
    QTableWidget* m_table = nullptr;
    QLabel* m_header = nullptr;
    unsigned m_generation = 0;
    bool m_populating = false; // guard: itemChanged fires while we fill the table
};

} // namespace aoui::app
