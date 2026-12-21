#include "app/file_batch.h"

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#include <QFile>
#include <QObject>
#include <QScopeGuard>

#include "base/fs_util.h"
#include "base/narrow_number.h"

namespace aoui::app {
namespace fs = std::filesystem;

FileBatch::Path FileBatch::folder(const Path& destination) {
    auto parent = fs::absolute(destination).lexically_normal();
    while (!fs::exists(parent)) {
        if (parent == parent.parent_path())
            throw std::runtime_error(io::pathToUtf8(parent));
        parent = parent.parent_path();
    }
    auto dir = std::make_unique<QTemporaryDir>(io::toQString(parent / ".aoui-work-XXXXXX"));
    if (!dir->isValid())
        throw std::runtime_error(dir->errorString().toStdString());
    auto path = io::toPath(dir->path());
    temporary_.push_back(std::move(dir));
    return path;
}

FileBatch::Path FileBatch::stage(const Path& file) {
    if (const auto it = files_.find(file); it != files_.end())
        return it->second.staged;
    const auto staged = folder(file.parent_path()) / file.filename();
    include(staged, file);
    return staged;
}

void FileBatch::include(const Path& staged, const Path& final, std::optional<QByteArray> original) {
    files_.insert_or_assign(final,
                            Entry{.staged = staged, .backup = {}, .original = std::move(original)});
}

void FileBatch::replaceDirectory(const Path& staged, const Path& final) {
    files_.insert_or_assign(final, Entry{.staged = staged, .backup = {}, .directory = true});
}

void FileBatch::includeTree(const Path& staged, const Path& final) {
    for (const auto& entry : fs::recursive_directory_iterator(staged)) {
        if (job_->canceled())
            return;
        if (!entry.is_symlink() && entry.is_regular_file())
            include(entry.path(), final / entry.path().lexically_relative(staged));
    }
}

std::expected<void, QString> FileBatch::write(const Path& file, const QByteArray& bytes) {
    QFile f(io::toQString(stage(file)));
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.flush())
        return std::unexpected(f.errorString());
    return {};
}

std::expected<void, QString> FileBatch::replace(const Path& file, const QByteArray& before,
                                                const QByteArray& after) {
    auto result = write(file, after);
    if (result)
        files_.at(file).original = before;
    return result;
}

void FileBatch::remove(const Path& file, const QByteArray& before) {
    include({}, file, before);
}

std::expected<void, QString> FileBatch::create(const Path& file, const QByteArray& bytes) {
    auto result = write(file, bytes);
    if (result)
        files_.at(file).exclusive = true;
    return result;
}

void FileBatch::commit(std::function_ref<void()> verify) {
    if (!job_->error().isEmpty() || job_->canceled())
        return;
    auto undo = qScopeGuard([this] { rollback(); });
    for (auto&& [done, pair] : std::views::enumerate(files_)) {
        auto& [file, entry] = pair;
        if (job_->canceled())
            return;
        job_->report(io::toQString(file.filename()), base::castSaturating<int>(done),
                     base::castSaturating<int>(files_.size()));
        const auto valid = [&entry](const Path& path) {
            return entry.directory ? fs::is_directory(path) : fs::is_regular_file(path);
        };
        if (!entry.staged.empty() && (!valid(entry.staged) || fs::is_symlink(entry.staged)))
            throw std::runtime_error(io::pathToUtf8(file));
        std::vector<Path> parents;
        for (auto dir = file.parent_path(); !dir.empty() && !fs::exists(dir);
             dir = dir.parent_path())
            parents.push_back(dir);
        for (const auto& dir : parents | std::views::reverse) {
            if (fs::create_directory(dir))
                created_.push_back(dir);
        }
        if (fs::is_symlink(file) || (fs::exists(file) && (entry.exclusive || !valid(file))))
            throw std::runtime_error(io::pathToUtf8(file));
        if (fs::exists(file)) {
            entry.backup = folder(file.parent_path()) / "original";
            if (!entry.staged.empty())
                fs::permissions(entry.staged, fs::status(file).permissions());
            fs::rename(file, entry.backup);
            entry.moved = true;
        }
        if (entry.original) {
            QFile original(io::toQString(entry.backup));
            if (!entry.moved || !original.open(QIODevice::ReadOnly) ||
                original.readAll() != *entry.original || original.error() != QFileDevice::NoError) {
                job_->error() = QObject::tr("%1 changed on disk. No files were replaced.")
                                    .arg(io::toQString(file));
                return;
            }
        }
        if (entry.staged.empty())
            continue;
        fs::rename(entry.staged, file);
        entry.installed = true;
    }
    if (!job_->canceled())
        verify();
    if (job_->error().isEmpty() && job_->seal())
        undo.dismiss();
}

void FileBatch::rollback() noexcept {
    // Roll back before formatting diagnostics. An exception while allocating
    // the message must never prevent restoration or delete the only backup.
    bool failed = false;
    for (auto& [file, entry] : files_ | std::views::reverse) {
        std::error_code ec;
        if (entry.installed)
            fs::rename(file, entry.staged, ec);
        if (!ec && entry.moved)
            fs::rename(entry.backup, file, ec);
        if (ec)
            failed = true;
    }
    for (const auto& dir : created_ | std::views::reverse) {
        std::error_code ec;
        fs::remove(dir, ec);
        if (ec)
            failed = true;
    }
    if (!failed)
        return;
    for (const auto& dir : temporary_)
        dir->setAutoRemove(false);
    try {
        job_->error() = QObject::tr("Recovery incomplete. Backups retained in");
        for (const auto& dir : temporary_)
            job_->error() += u'\n' + dir->path();
    } catch (...) {
        job_->error() = QStringLiteral("Recovery incomplete. Backups retained.");
    }
}

} // namespace aoui::app
