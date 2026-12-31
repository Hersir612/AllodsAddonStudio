#include "app/TextFileEditor.h"

#include <cstddef>
#include <memory>
#include <span>
#include <utility>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "app/file_batch.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/text_file.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

namespace aoui::app {

TextFileEditor::TextFileEditor(QWidget* parent)
    : QWidget(parent), m_files(new QComboBox(this)), m_edit(new QPlainTextEdit(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_save = new QPushButton(tr("Save"), this);
    m_save->setEnabled(false);
    auto* row = new QHBoxLayout;
    row->addWidget(m_files, 1);
    row->addWidget(m_save);

    m_info = new QLabel(tr("(select a text resource or a text widget)"), this);
    m_info->setWordWrap(true);
    m_edit->setEnabled(false);

    layout->addLayout(row);
    layout->addWidget(m_info);
    layout->addWidget(m_edit, 1);

    connect(m_files, &QComboBox::currentIndexChanged, this, &TextFileEditor::loadCurrent);
    connect(m_save, &QPushButton::clicked, this, &TextFileEditor::saveCurrent);
    connect(m_edit, &QPlainTextEdit::modificationChanged, this, [this](bool dirty) {
        m_save->setEnabled(dirty && m_files->currentIndex() >= 0);
    });
}

void TextFileEditor::showObject(model::XdbObject* obj) {
    ++m_request;
    m_entries.clear();
    const auto add = [&](const QString& label, const model::TextRef& ref) {
        if (!ref.empty() && !ref.isIngame)
            m_entries.push_back({.label = label, .path = ref.fullPath()});
    };
    if (const auto* texts = dynamic_cast<const model::UIRelatedTexts*>(obj)) {
        for (const model::UITextResource& item : texts->items)
            add(item.name.empty() ? QString::fromStdString(item.resource.file)
                                  : QString::fromStdString(item.name),
                item.resource);
    } else if (const auto* tv = dynamic_cast<const model::WidgetTextView*>(obj)) {
        add(tr("Format (%1)").arg(QString::fromStdString(tv->FormatFileRef.file)),
            tv->FormatFileRef);
        for (const model::WidgetTextTaggedValue& v : tv->TextValues)
            add(QString::fromStdString(v.Tag), v.TagValueFileRef);
    } else if (const auto* tc = dynamic_cast<const model::WidgetTextContainer*>(obj)) {
        add(tr("Format (%1)").arg(QString::fromStdString(tc->formatFileRef.file)),
            tc->formatFileRef);
    } else if (const auto* addon = dynamic_cast<const model::UIAddon*>(obj)) {
        add(tr("Localized name"), addon->localizedNameFileRef);
        add(tr("Localized description"), addon->localizedDescFileRef);
    }

    m_loading = true;
    m_files->clear();
    for (const Entry& e : m_entries)
        m_files->addItem(e.label);
    m_loading = false;
    if (m_entries.empty()) {
        m_info->setText(tr("(select a text resource or a text widget)"));
        m_edit->setPlainText(QString());
        m_edit->setEnabled(false);
        m_save->setEnabled(false);
        return;
    }
    m_files->setCurrentIndex(0);
    loadCurrent();
}

void TextFileEditor::loadCurrent() {
    if (m_loading)
        return;
    const int i = m_files->currentIndex();
    if (i < 0 || std::cmp_greater_equal(i, m_entries.size()))
        return;
    // The line above is the bound.
    const Entry& e = std::span{m_entries}.subspan(static_cast<std::size_t>(i)).front();
    const auto result = std::make_shared<io::TextContent>();
    m_edit->setEnabled(false);
    m_save->setEnabled(false);
    schedule(this,
             {.title = tr("Loading…"),
              .work = [result, path = e.path](base::Job&) { *result = io::readTextFile(path); },
              .ready =
                  [this, result, e, request = ++m_request] {
                      if (request != m_request)
                          return;
                      const auto& tc = *result;
                      if (!tc.ok) {
                          m_info->setText(tr("%1 — cannot open.").arg(io::toQString(e.path)));
                          m_edit->setPlainText(QString());
                          m_edit->setEnabled(false);
                          return;
                      }
                      m_encoding = tc.encoding;
                      m_edit->setPlainText(tc.text);
                      m_edit->setEnabled(true);
                      m_edit->document()->setModified(false);
                      m_info->setText(tr("%1 — %2").arg(
                          io::toQString(e.path),
                          m_encoding == io::TextEncoding::Utf16LE   ? QStringLiteral("UTF-16LE")
                          : m_encoding == io::TextEncoding::Utf16BE ? QStringLiteral("UTF-16BE")
                                                                    : QStringLiteral("UTF-8")));
                      m_save->setEnabled(false);
                  },
              .key = QStringLiteral("text")});
}

void TextFileEditor::saveCurrent() {
    const int i = m_files->currentIndex();
    if (i < 0 || std::cmp_greater_equal(i, m_entries.size()))
        return;
    // The line above is the bound.
    const Entry& e = std::span{m_entries}.subspan(static_cast<std::size_t>(i)).front();
    schedule(this, {.title = tr("Save"),
                    .work =
                        [path = e.path, text = m_edit->toPlainText(),
                         encoding = m_encoding](base::Job& job) {
                            FileBatch batch(job);
                            if (!io::writeTextFile(batch.stage(path), text, encoding)) {
                                job.error() = tr("%1 — cannot write.").arg(io::toQString(path));
                                return;
                            }
                            batch.commit();
                        },
                    .ready =
                        [this, e, request = m_request] {
                            emit fileSaved();
                            if (request != m_request)
                                return;
                            m_edit->document()->setModified(false);
                            m_save->setEnabled(false);
                            m_info->setText(tr("%1 — saved.").arg(io::toQString(e.path)));
                        },
                    .access = Access::Document});
}

} // namespace aoui::app
