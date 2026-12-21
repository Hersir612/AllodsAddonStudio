#include "app/OutputLog.h"

#include <cstdio>
#include <cstdlib>

#include <DockWidget.h>

#include <QByteArray>
#include <QLatin1String>
#include <QSettings>
#include <QVariant>

#include "app/OutputPane.h"
#include "app/output_filter.h"

namespace aoui::app {

OutputLog::OutputLog(OutputPane& pane, ads::CDockWidget& dock, QObject* parent)
    : QObject(parent), m_pane(&pane), m_dock(&dock) {
    // The unread-errors badge on the tab clears the moment the dock is seen.
    connect(m_dock, &ads::CDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible && m_unreadErrors > 0) {
            m_unreadErrors = 0;
            m_dock->setWindowTitle(tr("Output"));
        }
    });
}

void OutputLog::reloadPopupSetting() {
    const QString value =
        QSettings().value(QStringLiteral("output/popup"), QStringLiteral("never")).toString();
    m_popup = value == QLatin1String("always")       ? Popup::Always
              : value == QLatin1String("firstError") ? Popup::FirstError
                                                     : Popup::Never;
}

void OutputLog::append(const QString& message, output::Level level, output::Category category) {
    // The pane stamps the time and colours the level, as the C# Logger did.
    m_pane->append({.text = message, .level = level, .category = category});
    if (level == output::Level::Error) {
        // An error nobody is looking at shows on the dock's tab until they
        // do; whether the dock also comes forward is their setting.
        if (m_dock->isClosed() || !m_dock->isCurrentTab()) {
            ++m_unreadErrors;
            m_dock->setWindowTitle(tr("Output (%1)").arg(m_unreadErrors));
        }
        const bool raise = m_popup == Popup::Always ||
                           (m_popup == Popup::FirstError && !m_errorRaisedThisRun);
        if (raise) {
            m_errorRaisedThisRun = true;
            emit raiseRequested();
        }
    }
    if (std::getenv("AOUI_SELFTEST") != nullptr) {
        std::fputs(message.toUtf8().constData(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    }
}

} // namespace aoui::app
