#include "app/AddonFileWatch.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QSettings>
#include <QTimer>

#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// How long after one of the editor's own writes a change event is taken for
// its echo.
constexpr qint64 kOwnWriteEchoMs = 1500;
// Editors write in bursts; this long without another change ends one.
constexpr std::chrono::milliseconds kBurstSettle{300};

} // namespace

bool watchFilesSetting() {
    return QSettings().value(kWatchFilesKey, true).toBool();
}

AddonFileWatch::AddonFileWatch(std::function<bool()> documentOpen, QObject* parent)
    : QObject(parent), m_documentOpen(std::move(documentOpen)),
      m_watcher(new QFileSystemWatcher(this)) {
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &AddonFileWatch::onFilesChanged);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this,
            &AddonFileWatch::onFilesChanged);
    // Changes that land while the window is in the background wait for it to
    // come back: one question on return, not one per file (Qt Creator's
    // GlobalFileChangeBlocker).
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive || !m_changesWhileInactive)
                    return;
                m_changesWhileInactive = false;
                scheduleNotice();
            });
}

void AddonFileWatch::suppress() {
    // Our own writes land as change events too; ignore anything for a short window.
    m_ignoreUntil = QDateTime::currentMSecsSinceEpoch() + kOwnWriteEchoMs;
}

bool AddonFileWatch::watching() const {
    return !m_watcher->files().isEmpty() || !m_watcher->directories().isEmpty();
}

void AddonFileWatch::rewatch(const std::optional<fs::path>& addonRoot) {
    if (const QStringList old = m_watcher->files() + m_watcher->directories(); !old.isEmpty())
        m_watcher->removePaths(old);
    m_removedFiles.clear(); // they were the previous watch's files
    ++m_generation;
    if (!m_enabled || !addonRoot.has_value())
        return;
    // Watch every file (modify events) and directory (add/remove events) under the
    // addon root, capped so a huge addon can't exhaust the OS watch budget.
    constexpr int kMaxWatches = 4000;
    const auto list = std::make_shared<QStringList>();
    const unsigned generation = m_generation;
    schedule(this, {.title = tr("Scanning addon files…"),
                    .work =
                        [addonRoot, list](base::Job& job) {
                            auto& paths = *list;
                            paths << io::toQString(*addonRoot);
                            std::error_code ec;
                            for (fs::recursive_directory_iterator it(*addonRoot, ec), end;
                                 it != end && paths.size() < kMaxWatches; it.increment(ec)) {
                                if (ec || job.canceled())
                                    break;
                                paths << io::toQString(it->path());
                            }
                        },
                    .ready =
                        [this, list, generation] {
                            if (m_enabled && generation == m_generation)
                                m_watcher->addPaths(*list);
                        },
                    .key = QStringLiteral("watch")});
}

void AddonFileWatch::onFilesChanged(const QString& path) {
    // A rename-replace save (many editors, the editor's own included) drops
    // the watch; re-arm it whoever wrote.
    const bool exists = QFile::exists(path);
    if (exists && !m_watcher->files().contains(path) && !m_watcher->directories().contains(path))
        m_watcher->addPath(path);

    if (Tasks::writing() || !m_enabled || QDateTime::currentMSecsSinceEpoch() < m_ignoreUntil)
        return; // disabled, or an echo of our own save
    if (!m_documentOpen())
        return;
    // Only now is a vanished file news. Taken before the checks above, the
    // editor's own removals and those of a watch that was off waited in the
    // set and turned up in the next notice about something else.
    if (!exists && !QFileInfo(path).suffix().isEmpty())
        m_removedFiles.insert(path); // a file, not a folder, and it is gone
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
        m_changesWhileInactive = true; // asked once, on the way back in
        return;
    }
    scheduleNotice();
}

void AddonFileWatch::scheduleNotice() {
    if (m_noticePending)
        return;
    m_noticePending = true;
    // Editors write in bursts; coalesce them into one notice.
    QTimer::singleShot(kBurstSettle, this, [this] {
        m_noticePending = false;
        if (!m_enabled || !m_documentOpen())
            return;
        QStringList removed;
        for (const QString& file : m_removedFiles)
            removed.append(QFileInfo(file).fileName());
        m_removedFiles.clear();
        removed.sort();
        emit changedOnDisk(removed);
    });
}

} // namespace aoui::app
