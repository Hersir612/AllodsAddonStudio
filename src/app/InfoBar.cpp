#include "app/InfoBar.h"
#include <algorithm>
#include <vector>

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace aoui::app {

namespace {
constexpr auto kSuppressedKey = "infobar/suppressed";

[[nodiscard]] QStringList suppressedIds() {
    return QSettings().value(kSuppressedKey).toStringList();
}
} // namespace

InfoBar::InfoBar(QWidget* parent) : QWidget(parent), m_box(new QVBoxLayout(this)) {
    m_box->setContentsMargins(0, 0, 0, 0);
    m_box->setSpacing(1);
    parent->installEventFilter(this);
    hide();
}

bool InfoBar::canShow(const QString& id) const {
    return !isActive(id) && !m_sessionSuppressed.contains(id) &&
           !suppressedIds().contains(id);
}

bool InfoBar::isActive(const QString& id) const {
    return std::ranges::any_of(m_entries, [&](const Entry& e) { return e.id == id; });
}

void InfoBar::show(const QString& id, const QString& text, const std::vector<Button>& buttons,
                   Suppressible suppressible) {
    if (m_sessionSuppressed.contains(id) || suppressedIds().contains(id))
        return;
    dismiss(id); // replace an already-showing entry with the same id

    auto* row = new QFrame(this);
    row->setFrameShape(QFrame::StyledPanel);
    row->setAutoFillBackground(true);
    QPalette pal = row->palette();
    pal.setColor(QPalette::Window, pal.color(QPalette::ToolTipBase));
    pal.setColor(QPalette::WindowText, pal.color(QPalette::ToolTipText));
    row->setPalette(pal);

    auto* rowBox = new QHBoxLayout(row);
    rowBox->setContentsMargins(8, 4, 4, 4);
    auto* icon = new QLabel(row);
    icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxInformation).pixmap(16, 16));
    rowBox->addWidget(icon);
    auto* label = new QLabel(text, row);
    label->setWordWrap(true);
    rowBox->addWidget(label, 1);

    for (const Button& button : buttons) {
        auto* btn = new QPushButton(button.text, row);
        connect(btn, &QPushButton::clicked, this, [this, id, onClick = button.onClick] {
            dismiss(id);
            if (onClick)
                onClick();
        });
        rowBox->addWidget(btn);
    }
    if (suppressible == Suppressible::Yes) {
        auto* never = new QPushButton(tr("Don't show again"), row);
        connect(never, &QPushButton::clicked, this, [this, id] {
            QSettings settings;
            QStringList ids = settings.value(kSuppressedKey).toStringList();
            if (!ids.contains(id))
                ids.append(id);
            settings.setValue(kSuppressedKey, ids);
            dismiss(id);
        });
        rowBox->addWidget(never);
    }
    auto* close = new QToolButton(row);
    close->setText(QStringLiteral("✕"));
    close->setAutoRaise(true);
    close->setToolTip(tr("Dismiss"));
    connect(close, &QToolButton::clicked, this, [this, id] { dismiss(id); });
    rowBox->addWidget(close);

    m_box->addWidget(row);
    m_entries.push_back({.id = id, .row = row});
    relayout();
    QWidget::show();
    raise();
}

void InfoBar::dismiss(const QString& id) {
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
        if (it->id == id) {
            it->row->deleteLater();
            m_box->removeWidget(it->row);
            m_entries.erase(it);
            break;
        }
    if (m_entries.empty())
        hide();
    else
        relayout();
}

void InfoBar::suppressForSession(const QString& id) {
    m_sessionSuppressed.insert(id);
    dismiss(id);
}

void InfoBar::relayout() {
    if (parentWidget() == nullptr)
        return;
    const int width = parentWidget()->width();
    setGeometry(0, 0, width, sizeHint().height());
}

bool InfoBar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        relayout();
    return QWidget::eventFilter(watched, event);
}

} // namespace aoui::app
