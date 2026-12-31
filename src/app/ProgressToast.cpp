#include "app/ProgressToast.h"

#include <chrono>

#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QLabel>
#include <QProgressBar>
#include <QRegularExpression>
#include <QSizePolicy>
#include <QStringView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <shobjidl.h>
#include <windows.h>
#endif

namespace aoui::app {

namespace {
constexpr int kMargin = 12;     // gap to the host window's corner
constexpr int kToastWidth = 300;
constexpr int kSideInset = 10;
constexpr int kSpacing = 3;
constexpr std::chrono::milliseconds kLinger{2500};    // how long the finish() summary stays
// QLabel can wrap at path separators, but a single long component would
// disappear under the close button. Keep its start and end visible.
QString failureSummary(const QString& message, const QFontMetrics& metrics, int width) {
    static const QRegularExpression component(QStringLiteral(R"([^\s/\\]+)"));
    QString summary;
    qsizetype start = 0;
    for (const auto& match : component.globalMatch(message)) {
        summary += QStringView(message).sliced(start, match.capturedStart() - start);
        summary += metrics.elidedText(match.captured(), Qt::ElideMiddle, width);
        start = match.capturedEnd();
    }
    summary += QStringView(message).sliced(start);
    return summary;
}
} // namespace

ProgressToast::ProgressToast(QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint), m_title(new QLabel(this)),
      m_detail(new QLabel(this)), m_bar(new QProgressBar(this)), m_cancel(new QToolButton(this)),
      m_hideTimer(new QTimer(this)), m_host(parent) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowFlag(Qt::WindowDoesNotAcceptFocus);
    m_title->setTextFormat(Qt::PlainText);
    m_detail->setTextFormat(Qt::PlainText);
    // Keep the dismiss button reachable even for an unbroken file path.
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, pal.color(QPalette::ToolTipBase));
    pal.setColor(QPalette::WindowText, pal.color(QPalette::ToolTipText));
    setPalette(pal);

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(kSideInset, 6, kSideInset, 8);
    box->setSpacing(kSpacing);
    auto* headRow = new QHBoxLayout;
    headRow->setSpacing(kSpacing);
    QFont bold = m_title->font();
    bold.setBold(true);
    m_title->setFont(bold);
    m_cancel->setText(QStringLiteral("✕"));
    m_cancel->setAutoRaise(true);
    m_cancel->setToolTip(tr("Cancel"));
    connect(m_cancel, &QToolButton::clicked, this, [this] {
        if (m_failed) {
            dismissFailure();
            return;
        }
        m_canceled = true;
        emit cancelRequested();
        m_title->setText(tr("Canceling…"));
    });
    headRow->addWidget(m_title, 1);
    headRow->addWidget(m_cancel);
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(6);
    box->addLayout(headRow);
    box->addWidget(m_detail);
    box->addWidget(m_bar);

    m_hideTimer->setSingleShot(true);
    m_hideTimer->setInterval(kLinger);
    connect(m_hideTimer, &QTimer::timeout, this, &QWidget::hide);

    parent->installEventFilter(this);
    hide();
}

void ProgressToast::begin(const QString& title, int max, Cancelable cancelable) {
    m_hideTimer->stop();
    m_canceled = false;
    m_failed = false;
    m_cancel->setToolTip(tr("Cancel"));
    m_title->setToolTip({});
    m_title->setWordWrap(false);
    m_title->setText(title);
    m_title->setPalette(palette());
    m_detail->clear();
    m_detail->setVisible(false);
    m_cancel->setVisible(cancelable == Cancelable::Yes);
    m_bar->setVisible(true);
    m_bar->setRange(0, max); // (0,0) animates as indeterminate
    m_bar->setValue(0);
    relayout();
    show();
    raise();
    updateTaskbar(0, max, Taskbar::Progress);
}

void ProgressToast::setValue(int value, const QString& detail) {
    m_bar->setValue(value);
    m_detail->setText(detail);
    m_detail->setVisible(!detail.isEmpty());
    relayout();
    updateTaskbar(value, m_bar->maximum(), Taskbar::Progress);
}

void ProgressToast::setProgress(int value, int maximum, const QString& detail) {
    m_bar->setRange(0, maximum);
    const auto count =
        maximum > 0
            ? QStringLiteral("%1/%2 · %3%  ").arg(value).arg(maximum).arg(100LL * value / maximum)
        : value > 0 ? QStringLiteral("%1 · ").arg(value)
                    : QString{};
    setValue(value, count + fontMetrics().elidedText(detail, Qt::ElideMiddle,
                                                     kToastWidth - 24 -
                                                         fontMetrics().horizontalAdvance(count)));
}

void ProgressToast::dismissFailure() {
    if (m_failed)
        finish();
}

void ProgressToast::finish(const QString& message) {
    m_failed = false;
    m_title->setToolTip({});
    m_title->setPalette(palette());
    updateTaskbar(0, 0, Taskbar::Clear);
    hide();
    setWindowModality(Qt::NonModal);
    if (message.isEmpty())
        return;
    m_title->setText(message);
    m_detail->setVisible(false);
    m_cancel->setVisible(false);
    m_bar->setVisible(false);
    relayout();
    show();
    raise();
    m_hideTimer->start();
}

void ProgressToast::fail(const QString& message) {
    updateTaskbar(0, 0, Taskbar::Clear);
    hide();
    setWindowModality(Qt::NonModal);
    m_hideTimer->stop();
    m_detail->hide();
    m_title->setWordWrap(true);
    QPalette pal = palette();
    pal.setColor(QPalette::WindowText, QColor(220, 60, 60));
    m_title->setPalette(pal);
    const int available = kToastWidth - 2 * kSideInset - kSpacing - m_cancel->sizeHint().width();
    m_title->setToolTip(message);
    m_title->setText(failureSummary(message, m_title->fontMetrics(), available));
    m_failed = true;
    m_cancel->setToolTip(tr("Dismiss"));
    m_cancel->setVisible(true);
    m_bar->setVisible(false);
    // A visible toast can be reused for a different error. Let Qt refresh
    // the label and button geometry before measuring the wrapped height.
    show();
    layout()->activate();
    relayout();
    raise();
    // A successful document operation or the close button dismisses the error.
}

void ProgressToast::relayout() {
    if (m_host == nullptr)
        return;
    const int height =
        layout()->hasHeightForWidth() ? layout()->heightForWidth(kToastWidth) : sizeHint().height();
    const QSize hint(kToastWidth, height);
    const QPoint corner = m_host->mapToGlobal(
        QPoint(m_host->width() - hint.width() - kMargin,
               m_host->height() - hint.height() - kMargin));
    setGeometry(QRect(corner, hint));
}

bool ProgressToast::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_host &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Move) && isVisible())
        relayout();
    return QWidget::eventFilter(watched, event);
}

void ProgressToast::updateTaskbar([[maybe_unused]] int value, [[maybe_unused]] int max,
                                  [[maybe_unused]] Taskbar state) {
#ifdef Q_OS_WIN
    // Mirror the progress on the taskbar button (ITaskbarList3). COM may not
    // be available (old shells) — every step degrades to a silent no-op.
    // Intentionally process-lifetime (never Release'd / CoUninitialize'd):
    // the taskbar mirror lives as long as the app, the OS reclaims at exit.
    static ITaskbarList3* taskbar = [] {
        // COM's out-param is a void*; the IID is what guarantees the type it
        // comes back as.
        void* raw = nullptr;
        CoInitialize(nullptr);
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_ITaskbarList3, &raw)))
            return static_cast<ITaskbarList3*>(nullptr);
        return static_cast<ITaskbarList3*>(raw);
    }();
    if (taskbar == nullptr || m_host == nullptr)
        return;
    // reinterpret_cast: WId is the native handle by contract on Windows, kept
    // by Qt as an integer (см. docs/guideline-exceptions.md#23).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
    HWND hwnd = reinterpret_cast<HWND>(m_host->window()->winId());
    if (state == Taskbar::Clear) {
        taskbar->SetProgressState(hwnd, TBPF_NOPROGRESS);
        return;
    }
    if (max <= 0) {
        taskbar->SetProgressState(hwnd, TBPF_INDETERMINATE);
        return;
    }
    taskbar->SetProgressState(hwnd, TBPF_NORMAL);
    taskbar->SetProgressValue(hwnd, static_cast<ULONGLONG>(value),
                              static_cast<ULONGLONG>(max));
#endif
}

} // namespace aoui::app
