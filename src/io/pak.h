#pragma once

// Random access into a game `.pak`.
//
// A pak is a plain zip -- the modding documentation says so for addon paks
// ("Архив представляет собой zip-архив и должен иметь расширение *.pak"), and
// the client's own resource paks in data/Packs are the same container. What
// they are NOT is small: the largest ships at 1.8 GB and the interface one at
// 229 MB, and there are 711 of them. So this reader deliberately does not go
// through io::extractArchive -- that one slurps the whole file into memory and
// walks entries in order, which is right for a hand-made addon zip and wrong
// for a shelf of multi-gigabyte archives where the editor wants the central
// directory and then one entry out of the middle.
//
// Instead: parse the End Of Central Directory record, read the central
// directory once, and serve any entry by seeking to its local header. Client
// paks store their entries uncompressed, so that is usually a seek and a read
// with no inflate at all.
//
// Everything here treats the file as untrusted input: every offset and length
// is validated against the file size before it is used, names that would
// escape a destination directory are rejected, and an entry that claims to
// inflate to more than it declared fails instead of growing without bound.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <QByteArray>
#include <QString>

namespace aoui::io {

namespace fs = std::filesystem;

class PakArchive {
public:
    // Zip compression methods this reader understands. The underlying value is
    // whatever the archive said, so an unknown method survives into an honest
    // error message instead of being silently mistaken for one of these.
    // Hence the base type is the zip field's own width and not the width the
    // two known values would fit in: narrowing it would alias method 256 onto
    // Stored on a corrupt archive (guideline-exceptions.md#18).
    // NOLINTNEXTLINE(performance-enum-size)
    enum class Method : std::uint16_t {
        Stored = 0,
        Deflated = 8,
    };

    struct Entry {
        std::string name; // UTF-8, forward slashes, as stored
        std::uint64_t uncompressedSize{};
        std::uint64_t compressedSize{};
        std::uint64_t localHeaderOffset{};
        std::uint32_t crc32{};
        Method method{};

        // Zip marks folders with a trailing slash; they carry no data.
        [[nodiscard]] bool isDirectory() const { return name.ends_with('/'); }
    };

    // The most a single entry may be read into memory by `read`. Textures,
    // scripts and descriptors are kilobytes; the multi-hundred-megabyte videos
    // in Video.pak are what this refuses, and `extractTo` streams those.
    static constexpr std::uint64_t kMaxInMemoryEntry = 64ULL * 1024 * 1024;

    // Read the central directory of the pak at `path`. Fails with a message
    // when the file is missing, is not a zip, or is structurally inconsistent.
    [[nodiscard]] static std::expected<PakArchive, QString> open(fs::path path);

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }
    [[nodiscard]] std::span<const Entry> entries() const noexcept { return entries_; }

    // The entry named `name`, or nullptr. Case-insensitive and slash-agnostic,
    // because hrefs are Windows-authored and disagree with the archive on both.
    [[nodiscard]] const Entry* find(std::string_view name) const;

    // The entry's bytes, decompressed. Refuses entries over kMaxInMemoryEntry.
    [[nodiscard]] std::expected<QByteArray, QString> read(const Entry& entry) const;

    // The same, streamed straight to `dest` (parent directories created), with
    // no size limit: this is what "save the raw file" and extracting a whole
    // addon pak use.
    [[nodiscard]] std::expected<void, QString> extractTo(const Entry& entry,
                                                         const fs::path& dest) const;

private:
    PakArchive() = default;

    fs::path path_;
    std::uint64_t fileSize_{};
    std::vector<Entry> entries_;
    // Lowercased name -> index into entries_, so find() is a hash lookup
    // instead of a scan over the 45 915 entries the biggest pak holds.
    std::unordered_map<std::string, std::size_t> byLowerName_;
};

// True if `name` is safe to join onto a destination directory: not empty, not
// absolute, no ".." component (the zip-slip attack). Shared with the
// libarchive-based extractor so both readers refuse the same names.
[[nodiscard]] bool isSafeEntryName(std::string_view name);

// Whether the pak carries an AddonDesc.(UIAddon).xdb -- answered from the
// central directory alone. This is what tells an addon pak from one of the
// client's resource paks, and it has to be answerable without unpacking:
// Interface.Mini.pak would otherwise spill 13 557 files into a temp folder
// before anyone noticed it is not an addon.
[[nodiscard]] bool pakHoldsAddonDesc(const fs::path& pak);

// Extract every entry into `destDir`. Entries that would escape it are
// skipped, the way extractArchive skips them: one hostile name does not
// abandon the rest of the archive.
[[nodiscard]] std::expected<void, QString> extractPak(const fs::path& pak, const fs::path& destDir);

} // namespace aoui::io
