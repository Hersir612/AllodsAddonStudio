#include "app/InlineTextOverlay.h"

#include <filesystem>

#include <QEvent>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QRect>
#include <QWidget>

#include "app/output_filter.h"
#include "base/fs_util.h"
#include "io/text_file.h"

namespace aoui::app {

InlineTextOverlay::InlineTextOverlay(QWidget& canvas, QObject* parent)
    : QObject(parent), m_canvas(&canvas) {}

void InlineTextOverlay::open(const QString& tag, const std::filesystem::path& file,
                             const QRect& geometry) {
    const io::TextContent content = io::readTextFile(file);
    if (!content.ok) {
        emit said(tr("Cannot read %1.").arg(io::toQString(file)), output::Level::Error);
        return;
    }
    cancel(); // one editor at a time: an earlier one would be left deaf on the canvas
    m_file = file;
    m_encoding = content.encoding;
    m_edit = new QPlainTextEdit(m_canvas);
    m_edit->setObjectName(QStringLiteral("inlineTextEdit"));
    m_edit->setPlainText(content.text);
    m_edit->setToolTip(tr("%1 — Enter saves, Esc cancels.").arg(tag));
    m_edit->setGeometry(geometry);
    m_edit->installEventFilter(this);
    m_edit->selectAll();
    m_edit->show();
    m_edit->setFocus();
}

void InlineTextOverlay::commit() {
    if (m_edit == nullptr)
        return;
    const QString text = m_edit->toPlainText();
    cancel();
    emit aboutToWrite(); // our own write must not trigger the reload prompt
    if (!io::writeTextFile(m_file, text, m_encoding)) {
        emit said(tr("Could not write %1.").arg(io::toQString(m_file)), output::Level::Error);
        return;
    }
    emit fileSaved();
    m_canvas->update(); // the canvas re-resolves text from disk every frame
    emit said(tr("Text saved to %1.").arg(io::toQString(m_file.filename())), output::Level::Info);
}

void InlineTextOverlay::cancel() {
    if (m_edit == nullptr)
        return;
    m_edit->deleteLater();
    m_edit = nullptr;
}

bool InlineTextOverlay::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_edit) {
        if (const auto* key = dynamic_cast<const QKeyEvent*>(event);
            key != nullptr && event->type() == QEvent::KeyPress) {
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
                !(key->modifiers() & Qt::ShiftModifier)) {
                commit(); // Shift+Enter inserts a newline instead
                return true;
            }
            if (key->key() == Qt::Key_Escape) {
                cancel();
                return true;
            }
        } else if (event->type() == QEvent::FocusOut) {
            commit();
        }
    }
    return QObject::eventFilter(watched, event);
}

} // namespace aoui::app
