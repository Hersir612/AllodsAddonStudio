#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QTemporaryDir>

#include "base/job.h"

namespace aoui::app {

// Stage each group on the destination volume. Originals are renamed, not
// copied over, so that a full disk cannot prevent undoing a replacement.
class FileBatch {
public:
    using Path = std::filesystem::path;
    explicit FileBatch(base::Job& job) : job_(&job) {}
    [[nodiscard]] Path folder(const Path& destination);
    [[nodiscard]] Path stage(const Path& file);
    void include(const Path& staged, const Path& final, std::optional<QByteArray> original = {});
    void replaceDirectory(const Path& staged, const Path& final);
    void remove(const Path& file, const QByteArray& before);
    [[nodiscard]] std::expected<void, QString> create(const Path& file, const QByteArray& bytes);
    void includeTree(const Path& staged, const Path& final);
    [[nodiscard]] std::expected<void, QString> write(const Path& file, const QByteArray& bytes);
    // A refactoring preview must never overwrite edits made while the user
    // was reviewing it. Check the original after moving it to our backup.
    [[nodiscard]] std::expected<void, QString> replace(const Path& file, const QByteArray& before,
                                                       const QByteArray& after);
    // Optional read-back runs at the real paths with backups still available.
    void commit() {
        commit([] {});
    }
    void commit(std::function_ref<void()> verify);

private:
    struct Entry {
        Path staged;
        Path backup;
        bool directory = false;
        bool exclusive = false;
        bool installed = false;
        bool moved = false;
        std::optional<QByteArray> original{};
    };
    void rollback() noexcept;
    base::Job* job_;
    std::vector<std::unique_ptr<QTemporaryDir>> temporary_;
    std::map<Path, Entry> files_;
    std::vector<Path> created_;
};

} // namespace aoui::app
