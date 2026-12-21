#pragma once

// Every entry of every .pak under one folder, in one table.
//
// The client's data/Packs holds 711 archives and 365 626 entries between them.
// A std::string per entry name would be a third of a million small
// allocations, and the browser this feeds is built around scanning that whole
// set on every keystroke -- so names live in one contiguous blob and entries
// index into it. A single permutation, sorted case-insensitively by name,
// serves both jobs the UI needs: binary search for an exact virtual path, and
// the contiguous [begin, end) slice of one folder's children for the lazy
// tree. Resident cost is about 45 MB, which is the price of the feature.
//
// Building it reads only central directories -- 43 MB of the 17 GB shelf,
// about half a second warm. That is fast enough to do synchronously (this
// application has no threads anywhere, and its idiom for long work is a loop
// under ProgressToast), and slow enough on a cold cache to be worth
// persisting, which `save`/`load` do.
//
// Version/DataPacksInfo.bin, the client's own manifest of every pak, is
// deliberately not used: it records an entry's ordinal within its pak but no
// byte offset, so it cannot serve a read without a central directory anyway,
// and it drifts from the paks across patches.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <QString>

#include "base/contracts.h"

namespace aoui::io {

namespace fs = std::filesystem;

class PakIndex {
public:
    // One archive, and the slice of entries() that came out of it.
    struct Source {
        fs::path path;
        std::uint64_t size = 0;   // with mtimeMs, decides whether a cache is stale
        std::int64_t mtimeMs = 0;
        std::uint32_t firstEntry = 0;
        std::uint32_t entryCount = 0;
    };

    struct Entry {
        std::uint32_t pak = 0; // index into paks()
        std::uint32_t nameOffset = 0;
        std::uint32_t nameLength = 0;
        std::uint64_t localHeaderOffset = 0;
        std::uint64_t compressedSize = 0;
        std::uint64_t uncompressedSize = 0;
        std::uint32_t crc32 = 0;
        std::uint16_t method = 0;
    };

    // Whether to keep going, so a long build stays cancellable.
    enum class Step : std::uint8_t { Continue, Abort };
    using Progress = std::function<Step(int done, int total, const fs::path& pak)>;

    // Read every *.pak directly under `packsDir`. An archive that cannot be
    // read is skipped rather than failing the build: a 17 GB tree is allowed
    // to contain one bad file, and its name goes into `skipped()`.
    [[nodiscard]] static PakIndex build(const fs::path& packsDir, const Progress& progress = {});

    [[nodiscard]] std::span<const Source> paks() const noexcept { return sources_; }
    [[nodiscard]] std::span<const Entry> entries() const noexcept { return entries_; }
    [[nodiscard]] std::span<const QString> skipped() const noexcept { return skipped_; }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }

    [[nodiscard]] std::string_view nameOf(const Entry& e) const noexcept {
        return std::string_view{names_}.substr(e.nameOffset, e.nameLength);
    }
    // The archive an entry came out of. `pak` is an index this class assigns
    // while building, and `load` refuses a cache whose entries point past
    // sources_ -- so the lookup is an invariant of the index, not of input.
    [[nodiscard]] const Source& pakOf(const Entry& e) const noexcept
        AOUI_PRE(e.pak < sources_.size()) {
        // почему это безопасно: единственный производитель Entry::pak —
        // build() (там это индекс уже уложенного sources_), а load() отвергает
        // кэш с `e.pak >= sources_.size()` до того, как индекс станет виден;
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        return sources_[e.pak];
    }
    // Entry indices in case-insensitive name order. The tree walks slices of
    // this; nothing else defines the browser's ordering.
    [[nodiscard]] std::span<const std::uint32_t> order() const noexcept { return order_; }

    // The entry a virtual path names, case-insensitively, with a leading '/'
    // and backslashes tolerated. When several paks carry the path, the one
    // whose archive sorts first wins -- and findAll reports the rest.
    [[nodiscard]] const Entry* find(std::string_view virtualPath) const;
    [[nodiscard]] std::vector<const Entry*> findAll(std::string_view virtualPath) const;

    // Case-insensitive substring search, capped. Hits in the file-name part
    // rank above hits that only match somewhere in the folders.
    struct Hit {
        const Entry* entry = nullptr;
        bool inNamePart = false;
    };
    [[nodiscard]] std::vector<Hit> search(std::string_view needle, std::size_t max) const;

    // The half-open slice of order() whose names start with `prefix` (which
    // must end with '/', or be empty for the root).
    [[nodiscard]] std::pair<std::size_t, std::size_t> folderRange(std::string_view prefix) const;

    // The entry a value of order() names. order_ is a permutation of entries_'s
    // own indices (iota, then sorted), so the index is this class's invariant;
    // the browser's hot paths walk it a third of a million times per keystroke,
    // which is why it is not a checked lookup. Public because the browser walks
    // order() itself -- doing that lookup out there would mean repeating an
    // unchecked subscript the class can vouch for once.
    [[nodiscard]] const Entry& entryAt(std::uint32_t i) const noexcept
        AOUI_PRE(i < entries_.size()) {
        // почему это безопасно: order_ заполняется std::iota по entries_ и
        // только переставляется сортировкой — значения остаются ровно
        // множеством индексов entries_; других источников i у аксессора нет;
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        return entries_[i];
    }

    // Persist / restore. `load` returns nothing when the file is absent,
    // written by another version, or no longer describes `packsDir` (any pak
    // added, removed, resized or retouched) -- the caller then rebuilds.
    [[nodiscard]] bool save(const fs::path& cacheFile) const;
    [[nodiscard]] static std::optional<PakIndex> load(const fs::path& cacheFile,
                                                      const fs::path& packsDir);

private:
    std::vector<Source> sources_;
    std::vector<Entry> entries_;
    std::vector<std::uint32_t> order_;
    std::string names_;
    std::vector<QString> skipped_;
};

} // namespace aoui::io
