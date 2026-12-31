#pragma once

#include <cstdint>

#include <QString>
#include <QWidget>

class QLabel;
class QProgressBar;
class QTimer;
class QToolButton;

namespace aoui::app {

// Non-modal task progress, owned and updated by the GUI thread.
class ProgressToast : public QWidget {
    Q_OBJECT

public:
    explicit ProgressToast(QWidget* parent);

    enum class Cancelable : std::uint8_t { No, Yes };
    void begin(const QString& title, int max,
               Cancelable cancelable = Cancelable::No); // max 0 = indeterminate
    void setProgress(int value, int maximum, const QString& detail);
    void setValue(int value, const QString& detail = {});
    [[nodiscard]] bool wasCanceled() const { return m_canceled; }
    void finish(const QString& message = {});
    void fail(const QString& message);
    void dismissFailure();

signals:
    void cancelRequested();
    void operationFailed(const QString& message);

public:
    // QObject declares eventFilter() public; the override keeps that visibility.
    bool eventFilter(QObject* watched, QEvent* event) override; // parent resizes

private:
    void relayout(); // anchor to the parent window's bottom-right corner
    // The Windows taskbar button: showing the progress, or back to no progress.
    enum class Taskbar : std::uint8_t { Progress, Clear };
    void updateTaskbar(int value, int max, Taskbar state);

    QLabel* m_title = nullptr;
    QLabel* m_detail = nullptr;
    QProgressBar* m_bar = nullptr;
    QToolButton* m_cancel = nullptr;
    QTimer* m_hideTimer = nullptr;
    QWidget* m_host = nullptr; // the main window (this toast is a top-level Tool)
    bool m_canceled = false;
    bool m_failed = false;
};

} // namespace aoui::app
