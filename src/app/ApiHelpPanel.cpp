#include "app/ApiHelpPanel.h"

#include <QFileInfo>
#include <QLabel>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include "io/api_docs.h"

namespace aoui::app {

ApiHelpPanel::ApiHelpPanel(QWidget* parent) : QWidget(parent), m_view(new QTextBrowser) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    m_title = new QLabel(tr("Select an inspector row and press F1, or pick an API "
                            "function in the script editor."));
    m_title->setWordWrap(true);
    m_view->setOpenLinks(false); // cross-page links resolve into the database
    m_view->setOpenExternalLinks(false);
    connect(m_view, &QTextBrowser::anchorClicked, this, &ApiHelpPanel::onLinkActivated);
    layout->addWidget(m_title);
    layout->addWidget(m_view, 1);
}

void ApiHelpPanel::showWidgetField(const QString& ownerType, const QString& field) {
    const io::ApiDocs& docs = io::ApiDocs::instance();
    QString pageType = ownerType;
    QString md = docs.widgetPage(pageType);
    if (md.isEmpty()) {
        // The field may know its page even when the type has none of its own.
        if (const auto* fd = docs.fieldDoc(ownerType, field); fd != nullptr) {
            pageType = fd->page;
            md = docs.widgetPage(pageType);
        }
    }
    if (md.isEmpty()) {
        showMarkdown(ownerType, tr("No documentation for **%1**.").arg(ownerType), {});
        return;
    }
    showMarkdown(pageType, md, field);
}

void ApiHelpPanel::showSymbol(const QString& name) {
    const io::ApiDocs& docs = io::ApiDocs::instance();
    if (const auto* sym = docs.symbol(name); sym != nullptr) {
        showMarkdown(sym->qual, sym->md, {});
        return;
    }
    showMarkdown(name, tr("No documentation for **%1**.").arg(name), {});
}

void ApiHelpPanel::showMarkdown(const QString& title, const QString& md,
                                const QString& highlight) {
    m_title->setText(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()));
    m_view->document()->setMarkdown(md);
    m_view->moveCursor(QTextCursor::Start);
    // Jump to the field's own bullet ("Name: type - ...") when asked to.
    if (!highlight.isEmpty() &&
        !m_view->find(highlight + QStringLiteral(":"), QTextDocument::FindCaseSensitively))
        m_view->find(highlight);
}

void ApiHelpPanel::onLinkActivated(const QUrl& url) {
    // In-page anchors first (setOpenLinks(false) routes those here too).
    if (url.path().isEmpty() && url.hasFragment()) {
        m_view->scrollToAnchor(url.fragment());
        return;
    }
    // Corpus-relative links ("../functions/WidgetAddChild.md", "CommonOnEvent.md")
    // resolve by their card stem; anything else is ignored (no web access).
    const QString stem = QFileInfo(url.path()).completeBaseName();
    if (!stem.isEmpty() && io::ApiDocs::instance().symbol(stem) != nullptr)
        showSymbol(stem);
}

} // namespace aoui::app
