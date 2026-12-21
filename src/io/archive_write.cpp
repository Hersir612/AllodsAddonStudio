#include "io/archive_write.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <system_error>
#include <vector>

#include <archive.h>
#include <archive_entry.h>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryDir>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"

namespace aoui::io {

namespace fs = std::filesystem;

namespace {

QString archiveError(struct archive* a) {
    const char* msg = archive_error_string(a);
    return msg != nullptr ? QString::fromUtf8(msg) : QStringLiteral("archive error");
}

// libarchive sink: stream the archive bytes into the open QFile. Mirrors
// archive_extract's memory-source approach — no platform filename encoding.
la_ssize_t writeCallback(struct archive* /*a*/, void* client, const void* buffer,
                         std::size_t length) {
    auto* file = static_cast<QFile*>(client);
    const qint64 written = file->write(static_cast<const char*>(buffer),
                                       static_cast<qint64>(length));
    return written < 0 ? -1 : static_cast<la_ssize_t>(written);
}

// Read the directory and every payload through the same CRC-checking reader
// used to open game packages. Keep large files out of memory.
[[nodiscard]] std::expected<void, QString> verifyPak(const fs::path& path,
                                                     std::span<const ZipEntry> entries) {
    const auto pak = PakArchive::open(path);
    if (!pak)
        return std::unexpected(pak.error());
    if (pak->entries().size() != entries.size())
        return std::unexpected(QStringLiteral("unexpected package entry count"));
    for (const auto& expected : entries) {
        if (base::canceled())
            return std::unexpected(QString{});
        const auto* entry = pak->find(expected.entryName);
        if (!entry || entry->name != expected.entryName)
            return std::unexpected(QStringLiteral("missing or ambiguous package entry: %1")
                                       .arg(QString::fromStdString(expected.entryName)));
        if (entry->isDirectory())
            continue;
        if (entry->uncompressedSize > PakArchive::kMaxInMemoryEntry) {
            if (const auto check = pak->extractTo(*entry, path.parent_path() / "check"); !check)
                return std::unexpected(check.error());
        } else if (const auto check = pak->read(*entry); !check) {
            return std::unexpected(check.error());
        }
    }
    return {};
}

} // namespace

std::expected<void, QString> writeZipArchive(const fs::path& outZip,
                                             std::span<const ZipEntry> entries) {
    std::error_code ec;
    if (outZip.has_parent_path())
        fs::create_directories(outZip.parent_path(), ec);
    const QTemporaryDir scratch;
    if (!scratch.isValid())
        return std::unexpected(scratch.errorString());
    QFile out(scratch.filePath(QStringLiteral("export.zip")));
    if (!out.open(QIODevice::WriteOnly))
        return std::unexpected(
            QStringLiteral("cannot write %1: %2").arg(toQString(outZip), out.errorString()));

    const std::unique_ptr<struct archive, int (*)(struct archive*)> a{archive_write_new(),
                                                                      archive_write_free};
    archive_write_set_format_zip(a.get());
    if (archive_write_open2(a.get(), &out, nullptr, writeCallback, nullptr, nullptr) !=
        ARCHIVE_OK)
        return std::unexpected(archiveError(a.get()));

    const std::unique_ptr<struct archive_entry, void (*)(struct archive_entry*)> entry{
        archive_entry_new(), archive_entry_free};
    std::vector<char> buf(std::size_t{1} << 16u);
    int done = 0;
    for (const ZipEntry& ze : entries) {
        if (base::canceled())
            return std::unexpected(QString{});
        if (base::currentJob())
            base::progress(QString::fromStdString(ze.entryName), ++done,
                           static_cast<int>(entries.size()));
        archive_entry_clear(entry.get());
        archive_entry_set_pathname_utf8(entry.get(), ze.entryName.c_str());
        if (ze.entryName.ends_with('/')) {
            archive_entry_set_size(entry.get(), 0);
            archive_entry_set_filetype(entry.get(), AE_IFDIR);
            archive_entry_set_perm(entry.get(), 0755);
            if (archive_write_header(a.get(), entry.get()) != ARCHIVE_OK)
                return std::unexpected(archiveError(a.get()));
            continue;
        }
        QFile in(toQString(ze.source));
        if (!ze.payload && !in.open(QIODevice::ReadOnly))
            return std::unexpected(QStringLiteral("cannot read %1: %2")
                                       .arg(toQString(ze.source), in.errorString()));
        archive_entry_set_size(entry.get(), ze.payload ? ze.payload->size() : in.size());
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        archive_entry_set_mtime(
            entry.get(), QFileInfo(in).lastModified().toSecsSinceEpoch(), 0);
        if (archive_write_header(a.get(), entry.get()) != ARCHIVE_OK)
            return std::unexpected(archiveError(a.get()));
        if (ze.payload) {
            const auto& data = *ze.payload;
            if (archive_write_data(a.get(), data.constData(),
                                   static_cast<std::size_t>(data.size())) != data.size())
                return std::unexpected(archiveError(a.get()));
            continue;
        }
        for (qint64 n = in.read(buf.data(), static_cast<qint64>(buf.size())); n != 0;
             n = in.read(buf.data(), static_cast<qint64>(buf.size()))) {
            if (base::canceled())
                return std::unexpected(QString{});
            if (n < 0)
                return std::unexpected(
                    QStringLiteral("read failed on %1").arg(toQString(ze.source)));
            if (archive_write_data(a.get(), buf.data(), static_cast<std::size_t>(n)) != n)
                return std::unexpected(archiveError(a.get()));
        }
    }
    if (archive_write_close(a.get()) != ARCHIVE_OK)
        return std::unexpected(archiveError(a.get()));
    if (!out.flush())
        return std::unexpected(out.errorString());
    out.close();
    if (hasExtension(outZip, ".pak")) {
        const auto verified = verifyPak(toPath(out.fileName()), entries);
        if (!verified)
            return verified;
    }
    QSaveFile target(toQString(outZip));
    if (!out.open(QIODevice::ReadOnly))
        return std::unexpected(out.errorString());
    if (!target.open(QIODevice::WriteOnly))
        return std::unexpected(target.errorString());
    for (;;) {
        if (base::canceled())
            return std::unexpected(QString{});
        const qint64 n = out.read(buf.data(), static_cast<qint64>(buf.size()));
        if (n < 0)
            return std::unexpected(out.errorString());
        if (n == 0)
            break;
        if (target.write(buf.data(), n) != n)
            return std::unexpected(target.errorString());
    }
    if (!target.commit())
        return std::unexpected(target.errorString());
    return {};
}

} // namespace aoui::io
