#pragma once

// Zip writing (libarchive): the addon-export counterpart of archive_extract.
// Entry names are stored as UTF-8 with forward slashes, so Cyrillic content
// survives and the archive opens the same everywhere.

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#include <QByteArray>
#include <QString>

namespace aoui::io {

struct ZipEntry {
    std::filesystem::path source; // file on disk
    std::string entryName;        // path inside the zip (UTF-8, forward slashes)
    std::optional<QByteArray> payload{}; // validated build output, when supplied
};

// Write `entries` into a zip at `outZip` (parent directories created).
[[nodiscard]] std::expected<void, QString>
writeZipArchive(const std::filesystem::path& outZip, std::span<const ZipEntry> entries);

} // namespace aoui::io
