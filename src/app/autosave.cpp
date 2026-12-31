#include "app/autosave.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>

#include "app/file_batch.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "base/narrow_number.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/xdb_object.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// Keyed by a hash of the addon's location, the same way every other per-addon
// store in this program is keyed (guides, tree flags, breakpoints, the pak
// cache): a path makes a poor folder name, and two addons of the same name in
// different places must not share one draft.
[[nodiscard]] fs::path draftDirFor(const fs::path& addonLocation) {
    constexpr qsizetype kKeyChars = 16;
    const QByteArray key =
        QCryptographicHash::hash(io::toQString(addonLocation.lexically_normal()).toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex()
            .left(kKeyChars);
    return io::toPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)) /
           "autosave" / io::toPath(QString::fromLatin1(key));
}

// Every .xdb under `root`, relative to it. The draft's own file list -- a
// restore must touch what the draft holds and nothing else.
[[nodiscard]] std::vector<fs::path> xdbFilesUnder(const fs::path& root) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return out;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root, ec)) {
        if (entry.is_symlink(ec) || !entry.is_regular_file(ec))
            continue;
        if (!io::hasExtension(entry.path(), ".xdb"))
            continue;
        out.push_back(entry.path().lexically_relative(root));
    }
    return out;
}

[[nodiscard]] std::optional<QByteArray> readBytes(const fs::path& path) {
    QFile file(io::toQString(path));
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return std::nullopt;
    return bytes;
}

void removeTree(const fs::path& dir) {
    std::error_code ec;
    fs::remove_all(dir, ec);
}

} // namespace

DraftStore::DraftStore(fs::path addonLocation)
    : m_addon(std::move(addonLocation)), m_dir(draftDirFor(m_addon)) {}

Draft DraftStore::peek() const {
    Draft draft;
    QFile file(io::toQString(manifestFile()));
    if (!file.open(QIODevice::ReadOnly))
        return draft;
    const QJsonObject manifest = QJsonDocument::fromJson(file.readAll()).object();
    if (manifest.isEmpty())
        return draft;
    draft.exists = true;
    draft.written = QDateTime::fromMSecsSinceEpoch(
        base::saturateToInteger<qint64>(manifest.value(QStringLiteral("writtenAt")).toDouble()));
    draft.xdbFiles = manifest.value(QStringLiteral("xdbFiles")).toInt();
    draft.scriptPath = manifest.value(QStringLiteral("scriptPath")).toString();
    draft.addonLocation = manifest.value(QStringLiteral("addon")).toString();
    std::error_code ec;
    draft.hasBackup = fs::is_directory(backupDir(), ec);
    return draft;
}

DraftStore::Written DraftStore::write(io::Project* project, model::XdbObject* root,
                                      const QString& scriptPath, const QString& scriptText) const {
    const bool wantGraph = project != nullptr && root != nullptr;
    const bool wantScript = !scriptPath.isEmpty();
    if (!wantGraph && !wantScript) {
        discard(); // a draft of nothing is what a saved document has
        return {.ok = true};
    }

    if (auto* job = base::currentJob()) {
        FileBatch batch(*job);
        DraftStore next = *this;
        next.m_dir = batch.folder(m_dir.parent_path()) / "draft";
        if (fs::exists(backupDir())) {
            fs::create_directories(next.m_dir);
            fs::copy(backupDir(), next.backupDir(), fs::copy_options::recursive);
        }
        const auto saved = next.writeContents(project, root, scriptPath, scriptText);
        if (saved.ok && !job->canceled()) {
            batch.replaceDirectory(next.m_dir, m_dir);
            batch.commit();
        }
        return saved;
    }
    return writeContents(project, root, scriptPath, scriptText);
}

DraftStore::Written DraftStore::writeContents(io::Project* project, model::XdbObject* root,
                                              const QString& scriptPath,
                                              const QString& scriptText) const {
    const bool wantGraph = project != nullptr && root != nullptr;
    const bool wantScript = !scriptPath.isEmpty();
    std::error_code ec;
    fs::create_directories(m_dir, ec);
    if (ec)
        return {};
    // The manifest is what says "there is a draft here", and from here on the
    // one that was there is being taken apart. It goes first, and a new one is
    // written last, only when everything it names is on disk: a pass that
    // fails in between must not leave the old manifest vouching for a mirror
    // that is half the new draft and none of the old.
    QFile::remove(io::toQString(manifestFile()));

    Written written;
    if (wantGraph) {
        // The mirror is rebuilt, not merged into: an object deleted since the
        // last draft must not come back from it.
        removeTree(graphDir());
        fs::create_directories(graphDir(), ec);
        const io::SaveResult snapshot = project->snapshotTree(*root, graphDir());
        written.xdbFiles = snapshot.written;
        if (!snapshot.ok())
            return written;
    } else {
        removeTree(graphDir());
    }

    if (wantScript) {
        // QSaveFile, because a draft half-written by the crash it is meant to
        // survive is worse than no draft: it would be offered and be wrong.
        QSaveFile file(io::toQString(scriptFile()));
        if (!file.open(QIODevice::WriteOnly))
            return written;
        file.write(scriptText.toUtf8());
        if (!file.commit())
            return written;
        written.script = true;
    } else {
        QFile::remove(io::toQString(scriptFile()));
    }

    const QJsonObject manifest{
        {QStringLiteral("addon"), io::toQString(m_addon)},
        {QStringLiteral("writtenAt"), static_cast<double>(QDateTime::currentMSecsSinceEpoch())},
        {QStringLiteral("xdbFiles"), written.xdbFiles},
        {QStringLiteral("scriptPath"), wantScript ? scriptPath : QString()},
    };
    QSaveFile file(io::toQString(manifestFile()));
    if (!file.open(QIODevice::WriteOnly))
        return written;
    file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
    written.ok = file.commit();
    return written;
}

std::optional<QString> DraftStore::scriptText() const {
    QFile file(io::toQString(scriptFile()));
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    return QString::fromUtf8(file.readAll());
}

DraftStore::Restored DraftStore::restoreGraph(std::function_ref<void()> verify) const {
    const std::vector<fs::path> held = xdbFilesUnder(graphDir());
    if (held.empty())
        return {};
    base::Job local;
    auto& job = base::currentJob() ? *base::currentJob() : local;
    FileBatch batch(job);
    const auto backup = batch.folder(m_dir) / "before";
    int files = 0;
    int same = 0;
    for (const fs::path& rel : held) {
        if (job.canceled())
            return {};
        const auto file = m_addon / rel;
        const auto after = readBytes(graphDir() / rel);
        const bool existed = fs::exists(file);
        const auto before = existed ? readBytes(file) : std::nullopt;
        if (!after || (existed && !before))
            return {};
        if (before == after) {
            ++same;
            continue;
        }
        // The next autosave can replace the entire graph mirror. Keep the
        // exact installed bytes separately so undo never removes later edits.
        const auto installed = backup / (existed ? "updated" : "created") / rel;
        fs::create_directories(installed.parent_path());
        if (!io::writeBytes(io::toQString(installed), *after, job.error()))
            return {};
        if (before) {
            const auto previous = backup / "previous" / rel;
            fs::create_directories(previous.parent_path());
            if (!io::writeBytes(io::toQString(previous), *before, job.error()))
                return {};
        }
        const auto staged =
            before ? batch.replace(file, *before, *after) : batch.create(file, *after);
        if (!staged) {
            job.error() = staged.error();
            return {};
        }
        ++files;
    }
    // Nothing to put in place: nothing is backed up either, and the backup of
    // an earlier restore stays what it is.
    if (files == 0)
        return {.files = 0, .same = same, .ok = true};
    batch.replaceDirectory(backup, backupDir());
    batch.commit(verify);
    return {.files = files, .same = same, .ok = !job.canceled() && job.error().isEmpty()};
}

DraftStore::Restored DraftStore::undoRestore(std::function_ref<void()> verify) const {
    const auto updated = xdbFilesUnder(backupDir() / "updated");
    const auto created = xdbFilesUnder(backupDir() / "created");
    if (updated.empty() && created.empty())
        return {};
    base::Job local;
    auto& job = base::currentJob() ? *base::currentJob() : local;
    FileBatch batch(job);
    for (const auto& file : updated) {
        if (job.canceled())
            return {};
        const auto installed = readBytes(backupDir() / "updated" / file);
        const auto previous = readBytes(backupDir() / "previous" / file);
        if (!installed || !previous)
            return {};
        if (auto staged = batch.replace(m_addon / file, *installed, *previous); !staged) {
            job.error() = staged.error();
            return {};
        }
    }
    for (const auto& file : created) {
        if (job.canceled())
            return {};
        const auto installed = readBytes(backupDir() / "created" / file);
        if (!installed)
            return {};
        batch.remove(m_addon / file, *installed);
    }
    batch.commit(verify);
    return {.files = base::castSaturating<int>(updated.size() + created.size()),
            .ok = !job.canceled() && job.error().isEmpty()};
}

void DraftStore::discard() const {
    removeTree(m_dir);
}

QDateTime addonNewestWrite(const fs::path& addonLocation) {
    QDateTime newest;
    std::error_code ec;
    if (!fs::is_directory(addonLocation, ec))
        return newest;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(addonLocation, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        if (!io::hasExtension(entry.path(), ".xdb"))
            continue;
        const QDateTime when = QFileInfo(io::toQString(entry.path())).lastModified();
        if (!newest.isValid() || when > newest)
            newest = when;
    }
    return newest;
}

} // namespace aoui::app
