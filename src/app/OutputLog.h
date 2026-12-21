#pragma once

#include <cstdint>

#include <QObject>
#include <QString>

#include "app/output_filter.h"

namespace ads {
class CDockWidget;
} // namespace ads

namespace aoui::app {

class OutputPane;

// What reaches the Output dock, and what the dock does about an error nobody
// is looking at: the unread count on its tab, and -- by the output/popup
// setting -- a request to come forward.
//
// It knows nothing of the window; bringing the dock forward is asked for with
// a signal.
class OutputLog final : public QObject {
    Q_OBJECT

public:
    // Both must outlive this object.
    OutputLog(OutputPane& pane, ads::CDockWidget& dock, QObject* parent);

    // The pane stamps the time and colours the level.
    void append(const QString& message, output::Level level, output::Category category);

    // Read the output/popup setting again (start-up, and after Options).
    void reloadPopupSetting();

    // A run started: "first error" counts per run.
    void runStarted() { m_errorRaisedThisRun = false; }

signals:
    // An error was logged and the setting says the dock should come forward.
    void raiseRequested();

private:
    // How the Output dock comes forward on an error (the output/popup setting).
    enum class Popup : std::uint8_t { Never, Always, FirstError };

    OutputPane* m_pane = nullptr;
    ads::CDockWidget* m_dock = nullptr;
    Popup m_popup = Popup::Never;
    int m_unreadErrors = 0;            // errors logged while the Output dock was out of view
    bool m_errorRaisedThisRun = false; // Popup::FirstError bookkeeping
};

} // namespace aoui::app
