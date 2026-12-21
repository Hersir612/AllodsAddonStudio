#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <QSet>
#include <QString>
#include <QWidget>

class QVBoxLayout;

namespace aoui::app {

// A non-modal notification strip (Qt Creator's InfoBar concept), overlaid on
// the top edge of its parent widget. Entries are keyed by a stable id and
// carry buttons; suppression has three tiers — dismiss (may come back),
// this-session, or persistent ("Don't show again", stored in QSettings under
// infobar/suppressed). A producer checks canShow(id) before nagging again.
class InfoBar : public QWidget {
    Q_OBJECT

public:
    struct Button {
        QString text;
        std::function<void()> onClick; // runs after the entry row is removed
    };

    explicit InfoBar(QWidget* parent);

    enum class Suppressible : std::uint8_t { No, Yes }; // Yes adds the persistent "Don't show again"

    // Show an entry (replacing one with the same id); no-op while the id is
    // suppressed.
    void show(const QString& id, const QString& text, const std::vector<Button>& buttons,
              Suppressible suppressible = Suppressible::No);
    void dismiss(const QString& id);
    void suppressForSession(const QString& id);
    [[nodiscard]] bool canShow(const QString& id) const;
    [[nodiscard]] bool isActive(const QString& id) const;

public:
    // QObject declares eventFilter() public; the override keeps that visibility.
    bool eventFilter(QObject* watched, QEvent* event) override; // parent resize

private:
    void relayout(); // pin to the parent's top edge, height by content

    struct Entry {
        QString id;
        QWidget* row = nullptr;
    };
    std::vector<Entry> m_entries;
    QSet<QString> m_sessionSuppressed;
    QVBoxLayout* m_box = nullptr;
};

} // namespace aoui::app
