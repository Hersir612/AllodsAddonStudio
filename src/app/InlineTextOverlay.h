#pragma once

#include <filesystem>

#include <QObject>
#include <QString>

#include "app/output_filter.h"
#include "io/text_file.h"

class QEvent;
class QPlainTextEdit;
class QRect;
class QWidget;

namespace aoui::app {

// The text editor that opens over a widget on the canvas: one text file of the
// addon, edited in place. Enter or losing the focus saves, Shift+Enter is a
// newline, Esc cancels.
//
// It knows nothing of the document or of the window: it reads and writes the
// one file it was given, and says what came of it.
class InlineTextOverlay final : public QObject {
    Q_OBJECT

public:
    // `canvas` parents the editor and is repainted after a save; it must
    // outlive this object.
    InlineTextOverlay(QWidget& canvas, QObject* parent);

    // Open the editor over `geometry` (canvas coordinates) on `file`; `tag`
    // names the text in the tooltip. An editor already open is dropped unsaved.
    void open(const QString& tag, const std::filesystem::path& file, const QRect& geometry);
    void commit();
    void cancel();

    // Key routing for the editor (Return commits, Esc cancels).
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    // The file is about to be written: the write is the editor's own, not a
    // change from outside.
    void aboutToWrite();
    void fileSaved();
    // What happened, for the log.
    void said(const QString& message, output::Level level);

private:
    QWidget* m_canvas = nullptr;
    QPlainTextEdit* m_edit = nullptr; // child of the canvas; null when idle
    std::filesystem::path m_file;
    io::TextEncoding m_encoding = io::TextEncoding::Utf16LE;
};

} // namespace aoui::app
