#pragma once

// Open addons straight from archives (.zip / .rar / .7z): extract into a
// managed directory (libarchive, all read formats + filters enabled) and
// locate the AddonDesc inside. Entry names are treated as UTF-8 and go through
// io::utf8ToPath, so Cyrillic names inside the archive survive on Windows too.

#include <expected>
#include <filesystem>
#include <optional>

#include <QString>

namespace aoui::io {

// True if `p` looks like an addon archive the extractor handles.
[[nodiscard]] bool isAddonArchive(const std::filesystem::path& p);

// Extract every entry of the archive at `archivePath` into `destDir` (created
// if missing). Entries that would escape destDir (absolute paths, ".." — the
// zip-slip attack) are skipped. Returns the libarchive error text on failure.
[[nodiscard]] std::expected<void, QString>
extractArchive(const QString& archivePath, const std::filesystem::path& destDir);

// Where the addon archive at `archive` is unpacked inside the scratch folder
// `scratch`: a folder named after the archive, not the scratch folder itself.
// The folder is what the client calls a user addon by -- common.GetAddonSysName
// is "UserAddon/" + FOLDER_NAME -- and an addon packed with its descriptor at
// the archive's root would otherwise be named after a random temp folder. An
// archive that wraps the addon's own folder keeps that name one level down.
// A stem that is no folder name -- "...zip" has the stem "..", "..zip" the
// stem "." -- would climb out of the scratch folder or stay put under another
// spelling, so it unpacks into the scratch folder itself.
[[nodiscard]] inline std::filesystem::path
addonExtractionDir(const std::filesystem::path& scratch, const std::filesystem::path& archive) {
    const std::filesystem::path stem = archive.stem();
    const bool aFolderName = !stem.empty() && stem != "." && stem != "..";
    return aFolderName ? scratch / stem : scratch;
}

// The addon descriptor inside an extracted tree: an AddonDesc.(UIAddon).xdb at
// the root or nested (archives usually wrap the addon folder); the shallowest
// match wins. Case-insensitive, as everywhere else.
[[nodiscard]] std::optional<std::filesystem::path>
findAddonDesc(const std::filesystem::path& root);

} // namespace aoui::io
