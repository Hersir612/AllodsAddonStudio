#pragma once

#include <filesystem>
#include <vector>

#include <QString>
#include <QWidget>

#include "io/text_file.h"

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace aoui::model {
class XdbObject;
}

namespace aoui::app {

// A dock that edits the localized text / format files a selected object
// references: a UIRelatedTexts table (every item), or a text widget's
// FormatFileRef. Files with a UTF-16 BOM are written back with a BOM in their
// original endianness (LE is the Allods .txt convention); everything else
// round-trips as UTF-8.
class TextFileEditor : public QWidget {
    Q_OBJECT

public:
    explicit TextFileEditor(QWidget* parent = nullptr);

    // Rebuild the file list for the selection; clears the view if it has none.
    void showObject(model::XdbObject* obj);

signals:
    void fileSaved();

private:
    void loadCurrent();  // read the combo's file into the editor
    void saveCurrent();  // write the editor back (preserving the encoding)

    struct Entry {
        QString label;
        std::filesystem::path path;
    };
    std::vector<Entry> m_entries;
    io::TextEncoding m_encoding = io::TextEncoding::Utf8; // detected on load; saved back verbatim
    unsigned m_request = 0;
    bool m_loading = false; // guard: combo/model updates while loading

    QComboBox* m_files = nullptr;
    QPlainTextEdit* m_edit = nullptr;
    QPushButton* m_save = nullptr;
    QLabel* m_info = nullptr;
};

} // namespace aoui::app
