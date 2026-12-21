#include "io/archive_extract.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <archive.h>
#include <archive_entry.h>

#include <QFile>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"

namespace aoui::io {

namespace {

[[nodiscard]] QString archiveError(struct archive* a) {
    const char* msg = archive_error_string(a);
    return msg != nullptr ? QString::fromUtf8(msg) : QStringLiteral("archive error");
}

} // namespace

bool isAddonArchive(const fs::path& p) {
    const std::string ext = lowerAscii(pathToUtf8(p.extension()));
    // ".pak" is the game's own name for an addon zip; the client's resource
    // paks share the extension, which is why openArchive asks what is inside
    // before it unpacks anything.
    return ext == ".zip" || ext == ".rar" || ext == ".7z" || ext == ".pak";
}

std::expected<void, QString> extractArchive(const QString& archivePath, const fs::path& destDir) {
    // Stream from the file rather than QFile::readAll: an addon zip is small,
    // but the same extension now reaches here from data/Packs, where archives
    // run to 1.8 GB and a whole-file QByteArray would be a whole-file
    // allocation. libarchive reads the name in the local 8-bit encoding, so
    // hand it the platform-native bytes rather than UTF-8.
    const fs::path archive = toPath(archivePath);
    const std::string nativeName = archive.string();

    const std::unique_ptr<struct archive, int (*)(struct archive*)> a{archive_read_new(),
                                                                      archive_read_free};
    // All read formats (zip / rar / rar5 / 7z / tar ...) + decompression filters.
    archive_read_support_format_all(a.get());
    archive_read_support_filter_all(a.get());
    constexpr std::size_t kReadBlock = std::size_t{1} << 16u;
    if (archive_read_open_filename(a.get(), nativeName.c_str(), kReadBlock) != ARCHIVE_OK)
        return std::unexpected(archiveError(a.get()));

    std::error_code ec;
    fs::create_directories(destDir, ec);
    if (ec)
        return std::unexpected(QStringLiteral("cannot create %1").arg(toQString(destDir)));

    struct archive_entry* entry = nullptr;
    int count = 0;
    while (archive_read_next_header(a.get(), &entry) == ARCHIVE_OK) {
        if (base::canceled())
            return std::unexpected(QString{});
        const char* name = archive_entry_pathname_utf8(entry);
        if (name == nullptr)
            name = archive_entry_pathname(entry);
        if (name == nullptr)
            continue;
        if (!isSafeEntryName(name))
            continue; // hostile or degenerate entry: skip, keep extracting
        const fs::path rel = utf8ToPath(name);
        if (base::currentJob())
            base::progress(toQString(rel), ++count);

        const fs::path dst = destDir / rel;
        if (archive_entry_filetype(entry) == AE_IFDIR) {
            fs::create_directories(dst, ec);
            continue;
        }
        fs::create_directories(dst.parent_path(), ec);
        QFile out(toQString(dst));
        if (!out.open(QIODevice::WriteOnly))
            return std::unexpected(
                QStringLiteral("cannot write %1: %2").arg(toQString(dst), out.errorString()));
        std::vector<char> buf(std::size_t{1} << 16u);
        la_ssize_t n = 0;
        while ((n = archive_read_data(a.get(), buf.data(), buf.size())) > 0) {
            if (base::canceled())
                return std::unexpected(QString{});
            if (out.write(buf.data(), static_cast<qint64>(n)) != static_cast<qint64>(n))
                return std::unexpected(QStringLiteral("short write to %1").arg(toQString(dst)));
        }
        if (n < 0)
            return std::unexpected(archiveError(a.get()));
    }
    return {};
}

std::optional<fs::path> findAddonDesc(const fs::path& root) {
    constexpr std::string_view kDesc = "addondesc.(uiaddon).xdb";
    std::optional<fs::path> best;
    std::size_t bestDepth = SIZE_MAX;
    std::error_code ec;
    for (fs::recursive_directory_iterator
             it(root, fs::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        if (lowerAscii(pathToUtf8(it->path().filename())) != kDesc)
            continue;
        const auto depth = static_cast<std::size_t>(it.depth());
        if (depth < bestDepth) {
            bestDepth = depth;
            best = it->path();
        }
    }
    return best;
}

} // namespace aoui::io
