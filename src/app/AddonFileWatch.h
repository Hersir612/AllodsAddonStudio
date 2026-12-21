#pragma once

#include <filesystem>
#include <functional>
#include <optional>

#include <QLatin1StringView>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtTypes>

class QFileSystemWatcher;

namespace aoui::app {

// View ▸ Auto-reload on external changes, as QSettings keeps it. One key and one
// reader with its default, so the menu, the Options page and the watch itself
// cannot disagree about what "unset" means.
inline constexpr QLatin1StringView kWatchFilesKey{"ui/watchFiles"};
[[nodiscard]] bool watchFilesSetting(); // on unless turned off

// The live watch over the open addon's files: it notices that something under
// the addon changed on disk, forgets the changes the editor made itself, and
// says so ONCE per burst -- editors write in bursts, and a window in the
// background is told on its way back in rather than per file.
//
// It knows nothing of the document or of the window. What to do about a change
// (ask, reload, offer a diff) is the window's business; this only decides that
// there is something to ask about.
class AddonFileWatch final : public QObject {
    Q_OBJECT

public:
    // `documentOpen` answers whether an addon is open at all: a change that
    // lands after the addon was closed is nobody's.
    AddonFileWatch(std::function<bool()> documentOpen, QObject* parent);

    // View ▸ Auto-reload on external changes. Turning it does not touch the
    // watches by itself; rewatch() does.
    [[nodiscard]] bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled) { m_enabled = enabled; }
    // Whether anything is watched right now: what rewatch() left behind.
    [[nodiscard]] bool watching() const;

    // Drops every watch, then -- when enabled and given a root -- watches every
    // file and directory under it.
    void rewatch(const std::optional<std::filesystem::path>& addonRoot);

    // Ignore watch events for a short window: our own writes land as change
    // events too.
    void suppress();

signals:
    // A burst of changes has settled and the window is active. `removed` holds
    // the names of the watched files that vanished since the last time, sorted.
    void changedOnDisk(const QStringList& removed);

private:
    void onFilesChanged(const QString& path);
    void scheduleNotice();

    std::function<bool()> m_documentOpen;
    QFileSystemWatcher* m_watcher = nullptr;
    qint64 m_ignoreUntil = 0;            // ms-since-epoch until which changes are ours
    unsigned m_generation = 0;
    bool m_noticePending = false;        // debounce guard: one notice per change burst
    bool m_enabled = true;               // View ▸ Auto-reload on external changes
    bool m_changesWhileInactive = false; // held back until the window is active again
    QSet<QString> m_removedFiles;        // watched files that vanished since the last notice
};

} // namespace aoui::app
