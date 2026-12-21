#pragma once

#include <chrono>

#include <QAccessibilityHints>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QLabel>
#include <QPropertyAnimation>
#include <QString>
#include <QStyleHints>
#include <QTimer>
#include <QWidget>

// A big centered text flash that fades out — feedback for actions with no
// other visible effect (copy, paste properties). Qt Creator's FadingIndicator
// concept; the label owns its animation and deletes itself when done.
namespace aoui::app::fading {

// `key` names a slot: a second flash with the same key replaces the first
// instead of stacking on top of it. Repeated feedback (the zoom percentage,
// one flash per wheel notch) needs that; one-off feedback (a style pasted)
// does not, and passes no key.
inline void showText(QWidget* parent, const QString& text, const QString& key = {}) {
    if (parent == nullptr)
        return;
    if (!key.isEmpty())
        for (const QLabel* previous : parent->findChildren<QLabel*>(key))
            delete previous; // now, not deleteLater: the new one takes this spot
    auto* label = new QLabel(text, parent);
    label->setObjectName(key);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 2.0);
    font.setBold(true);
    label->setFont(font);
    label->setAlignment(Qt::AlignCenter);
    label->setAutoFillBackground(true);
    QPalette pal = label->palette();
    pal.setColor(QPalette::Window, pal.color(QPalette::ToolTipBase));
    pal.setColor(QPalette::WindowText, pal.color(QPalette::ToolTipText));
    label->setPalette(pal);
    label->setContentsMargins(18, 10, 18, 10);
    label->adjustSize();
    label->move((parent->width() - label->width()) / 2,
                (parent->height() - label->height()) / 2);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->show();
    label->raise();

    constexpr std::chrono::milliseconds kShown{900};
    // "Reduce motion" in the system's accessibility settings (Qt 6.12 reports
    // it): the text stays as long and then is simply gone, with no fade.
    if (QGuiApplication::styleHints()->accessibility()->motionPreference() ==
        Qt::MotionPreference::ReducedMotion) {
        QTimer::singleShot(kShown, label, &QObject::deleteLater);
        return;
    }
    auto* effect = new QGraphicsOpacityEffect(label);
    label->setGraphicsEffect(effect);
    auto* fade = new QPropertyAnimation(effect, "opacity", label);
    fade->setStartValue(1.0);
    fade->setKeyValueAt(0.4, 1.0); // hold, then fade
    fade->setEndValue(0.0);
    fade->setDuration(static_cast<int>(kShown.count()));
    QObject::connect(fade, &QPropertyAnimation::finished, label, &QObject::deleteLater);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}

} // namespace aoui::app::fading
