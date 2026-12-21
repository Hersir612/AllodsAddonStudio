#pragma once

#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QTextBrowser;
class QUrl;
QT_END_NAMESPACE

namespace aoui::app {

// The "API Help" dock: renders a page of the embedded Allods API docs
// (io::ApiDocs). Fed by the inspector's F1 / context menu (widget resource
// fields) and by the script editor (function/event cards). Cross-page
// Markdown links resolve back into the database, so the docs browse in place.
class ApiHelpPanel : public QWidget {
    Q_OBJECT

public:
    explicit ApiHelpPanel(QWidget* parent = nullptr);

    // The widget page documenting `ownerType`, scrolled to `field` (which may
    // be empty). Shows a placeholder when the database knows neither.
    void showWidgetField(const QString& ownerType, const QString& field);
    // A function/event/enum/type card by name, qualified name, or card stem.
    void showSymbol(const QString& name);

private:
    void showMarkdown(const QString& title, const QString& md, const QString& highlight);
    void onLinkActivated(const QUrl& url);

    QLabel* m_title = nullptr;
    QTextBrowser* m_view = nullptr;
};

} // namespace aoui::app
