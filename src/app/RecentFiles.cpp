#include "app/RecentFiles.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QLatin1StringView>
#include <QMenu>
#include <QSettings>
#include <QVariant>

namespace aoui::app {

namespace {
constexpr QLatin1StringView kRecentKey("recent/files");
constexpr qsizetype kMaxEntries = 10;
} // namespace

RecentFiles::RecentFiles(QMenu& menu, QObject* parent) : QObject(parent), m_menu(&menu) {}

QStringList RecentFiles::files() {
    return QSettings().value(kRecentKey).toStringList();
}

void RecentFiles::rebuild() {
    m_menu->clear();
    const QStringList recent = files();
    emit listed(recent);
    // A recent entry can be gone -- renamed, unmounted, or an archive that was
    // opened once from a download folder. Clicking one used to log a load
    // failure; a greyed row answers the question before the click. The probe is
    // a stat() per entry and the list is capped at ten, so it happens as the
    // menu is built rather than on a thread: what a background check buys is
    // paid for on the first slow path somebody actually has.
    int missing = 0;
    for (const QString& f : recent) {
        QAction* action = m_menu->addAction(QFileInfo(f).dir().dirName() + QStringLiteral("/") +
                                                QFileInfo(f).fileName(),
                                            this, [this, f] { emit openRequested(f); });
        if (QFileInfo::exists(f)) {
            action->setToolTip(f);
            continue;
        }
        ++missing;
        action->setEnabled(false);
        action->setToolTip(tr("%1 — no longer there").arg(f));
    }
    m_menu->setToolTipsVisible(true);
    m_menu->setEnabled(!recent.isEmpty());
    if (!recent.isEmpty()) {
        m_menu->addSeparator();
        if (missing > 0)
            m_menu->addAction(tr("Remove &Missing (%n)", "", missing), this, [this] {
                QSettings settings;
                QStringList kept = settings.value(kRecentKey).toStringList();
                kept.removeIf([](const QString& f) { return !QFileInfo::exists(f); });
                settings.setValue(kRecentKey, kept);
                rebuild();
            });
        m_menu->addAction(tr("&Clear List"), this, [this] {
            QSettings().remove(kRecentKey);
            rebuild();
        });
    }
}

void RecentFiles::remember(const QString& rootFile) {
    QSettings settings;
    QStringList recent = settings.value(kRecentKey).toStringList();
    recent.removeAll(rootFile);
    recent.prepend(rootFile);
    while (recent.size() > kMaxEntries)
        recent.removeLast();
    settings.setValue(kRecentKey, recent);
    rebuild();
}

} // namespace aoui::app
