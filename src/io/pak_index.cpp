#include "io/pak_index.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <QFile>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"

namespace aoui::io {

namespace {

// The cache format. The magic changes with the layout so an old file is
// rejected rather than misread; nothing here is forward-compatible on purpose.
constexpr std::array<char, 8> kCacheMagic = {'A', 'O', 'U', 'I', 'P', 'A', 'K', '\x02'};

[[nodiscard]] int compareNoCase(std::string_view a, std::string_view b) {
    // Lexicographic with the prefix rule -- the shorter of two names that
    // agree so far sorts first -- which is exactly what the three-way
    // algorithm does, so the comparison needs no index of its own.
    const auto lower = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    const auto order = std::lexicographical_compare_three_way(
        a.begin(), a.end(), b.begin(), b.end(),
        [&lower](char x, char y) { return lower(x) <=> lower(y); });
    if (order == std::strong_ordering::equal)
        return 0;
    return order == std::strong_ordering::less ? -1 : 1;
}

// A virtual path as the index stores it: no leading slash, forward slashes.
[[nodiscard]] std::string normalizePath(std::string_view path) {
    std::string out{path};
    for (char& c : out)
        if (c == '\\')
            c = '/';
    if (!out.empty() && out.front() == '/')
        out.erase(0, 1);
    return out;
}

[[nodiscard]] std::int64_t mtimeMsOf(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec)
        return 0;
    return std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count();
}

// Every *.pak directly under `dir`, in a stable order so two builds of the
// same folder agree on which pak wins a duplicate path.
[[nodiscard]] std::vector<fs::path> pakFilesIn(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        if (lowerAscii(pathToUtf8(it->path().extension())) == ".pak")
            out.push_back(it->path());
    }
    std::ranges::sort(out);
    return out;
}

// T.10: what may cross the cache file as its bytes. Trivially copyable is the
// line memcpy itself draws; a pointer is copyable too, but its bytes are an
// address in THIS process, which the next run would read back as garbage.
template <typename T>
concept CachePod = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>;

static_assert(CachePod<std::uint32_t> && CachePod<std::array<char, 4>>);
static_assert(!CachePod<QString>, "a string owns a heap buffer, not its bytes");
static_assert(!CachePod<const char*>, "a pointer's bytes are an address, not data");

template <CachePod T> void appendPod(QByteArray& out, const T& value) {
    // byte-type aliasing (см. docs/guideline-exceptions.md#14)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    out.append(reinterpret_cast<const char*>(&value), static_cast<qsizetype>(sizeof(T)));
}

template <CachePod T> [[nodiscard]] bool takePod(QByteArrayView in, qsizetype& at, T& value) {
    if (at > in.size() - static_cast<qsizetype>(sizeof(T)))
        return false;
    // sliced() carries the offset, so the pointer handed to memcpy is the
    // start of a view whose length the view itself knows.
    std::memcpy(&value, in.sliced(at, static_cast<qsizetype>(sizeof(T))).data(), sizeof(T));
    at += static_cast<qsizetype>(sizeof(T));
    return true;
}

// The next `n` bytes of the cache as a view, or nothing when the file is too
// short for them. Every variable-length field of `load` is read through this,
// so a truncated or edited cache costs a refusal instead of a walk past the
// end of the buffer.
[[nodiscard]] std::optional<QByteArrayView> takeBytes(QByteArrayView in, qsizetype& at,
                                                      qsizetype n) {
    if (n < 0 || n > in.size() - at)
        return std::nullopt;
    const QByteArrayView out = in.sliced(at, n);
    at += n;
    return out;
}

} // namespace

PakIndex PakIndex::build(const fs::path& packsDir, const Progress& progress) {
    PakIndex index;
    const std::vector<fs::path> files = pakFilesIn(packsDir);
    const int total = static_cast<int>(files.size());
    int done = 0;
    for (const fs::path& file : files) {
        if (base::currentJob())
            base::progress(toQString(file.filename()), done, total);
        if (base::canceled() || (progress && progress(done, total, file) == Step::Abort))
            return {};
        ++done;

        const auto pak = PakArchive::open(file);
        if (!pak) {
            index.skipped_.push_back(pak.error());
            continue;
        }
        std::error_code ec;
        Source source{.path = file,
                      .size = fs::file_size(file, ec),
                      .mtimeMs = mtimeMsOf(file),
                      .firstEntry = static_cast<std::uint32_t>(index.entries_.size()),
                      .entryCount = 0};
        const auto pakIndex = static_cast<std::uint32_t>(index.sources_.size());
        for (const PakArchive::Entry& e : pak->entries()) {
            if (e.isDirectory())
                continue; // a folder marker carries no data and no meaning here
            index.entries_.push_back(Entry{
                .pak = pakIndex,
                .nameOffset = static_cast<std::uint32_t>(index.names_.size()),
                .nameLength = static_cast<std::uint32_t>(e.name.size()),
                .localHeaderOffset = e.localHeaderOffset,
                .compressedSize = e.compressedSize,
                .uncompressedSize = e.uncompressedSize,
                .crc32 = e.crc32,
                .method = std::to_underlying(e.method),
            });
            index.names_ += e.name;
            ++source.entryCount;
        }
        index.sources_.push_back(std::move(source));
    }
    if (progress && progress(total, total, {}) == Step::Abort)
        return {};
    base::progress(QObject::tr("Sorting game resources…"));

    index.order_.resize(index.entries_.size());
    std::ranges::iota(index.order_, std::uint32_t{0});
    std::ranges::sort(index.order_, [&index](std::uint32_t a, std::uint32_t b) {
        const int cmp =
            compareNoCase(index.nameOf(index.entryAt(a)), index.nameOf(index.entryAt(b)));
        // Equal names come from different paks; order them by pak so which one
        // find() picks is a property of the folder, not of iteration luck.
        return cmp != 0 ? cmp < 0 : index.entryAt(a).pak < index.entryAt(b).pak;
    });
    return index;
}

std::pair<std::size_t, std::size_t> PakIndex::folderRange(std::string_view prefix) const {
    if (prefix.empty())
        return {0, order_.size()};
    const auto lower = std::ranges::lower_bound(
        order_, prefix, [](std::string_view a, std::string_view b) { return compareNoCase(a, b) < 0; },
        [this](std::uint32_t i) { return nameOf(entryAt(i)); });
    // The upper bound is the first name that no longer starts with `prefix`.
    // Scanning from `lower` would be linear in the folder; comparing against
    // the prefix with its last character bumped keeps it a binary search.
    std::string after{prefix};
    after.back() = static_cast<char>(after.back() + 1);
    const auto upper = std::ranges::lower_bound(
        order_, std::string_view{after},
        [](std::string_view a, std::string_view b) { return compareNoCase(a, b) < 0; },
        [this](std::uint32_t i) { return nameOf(entryAt(i)); });
    return {static_cast<std::size_t>(lower - order_.begin()),
            static_cast<std::size_t>(upper - order_.begin())};
}

const PakIndex::Entry* PakIndex::find(std::string_view virtualPath) const {
    const std::vector<const Entry*> all = findAll(virtualPath);
    return all.empty() ? nullptr : all.front();
}

std::vector<const PakIndex::Entry*> PakIndex::findAll(std::string_view virtualPath) const {
    const std::string wanted = normalizePath(virtualPath);
    std::vector<const Entry*> out;
    if (wanted.empty())
        return out;
    auto it = std::ranges::lower_bound(
        order_, std::string_view{wanted},
        [](std::string_view a, std::string_view b) { return compareNoCase(a, b) < 0; },
        [this](std::uint32_t i) { return nameOf(entryAt(i)); });
    for (; it != order_.end(); ++it) {
        const Entry& e = entryAt(*it);
        if (compareNoCase(nameOf(e), wanted) != 0)
            break;
        out.push_back(&e);
    }
    return out;
}

std::vector<PakIndex::Hit> PakIndex::search(std::string_view needle, std::size_t max) const {
    std::vector<Hit> named;
    std::vector<Hit> foldered;
    if (needle.empty() || max == 0)
        return named;
    const std::string wanted = lowerAscii(std::string{needle});

    for (const std::uint32_t i : order_) {
        const Entry& e = entryAt(i);
        const std::string lower = lowerAscii(std::string{nameOf(e)});
        const std::size_t at = lower.find(wanted);
        if (at == std::string::npos)
            continue;
        const std::size_t slash = lower.rfind('/');
        const bool inName = slash == std::string::npos || at > slash;
        if (inName)
            named.push_back(Hit{.entry = &e, .inNamePart = true});
        else if (foldered.size() < max) // capped: a folder-wide match must not
            foldered.push_back(Hit{.entry = &e, .inNamePart = false}); // outgrow the real hits
        if (named.size() >= max)
            break;
    }
    for (const Hit& h : foldered) {
        if (named.size() >= max)
            break;
        named.push_back(h);
    }
    return named;
}

bool PakIndex::save(const fs::path& cacheFile) const {
    QByteArray out;
    out.append(kCacheMagic.data(), static_cast<qsizetype>(kCacheMagic.size()));
    appendPod(out, static_cast<std::uint64_t>(sources_.size()));
    for (const Source& s : sources_) {
        const std::string path = pathToUtf8Generic(s.path);
        appendPod(out, static_cast<std::uint32_t>(path.size()));
        out.append(path.data(), static_cast<qsizetype>(path.size()));
        appendPod(out, s.size);
        appendPod(out, s.mtimeMs);
        appendPod(out, s.firstEntry);
        appendPod(out, s.entryCount);
    }
    appendPod(out, static_cast<std::uint64_t>(entries_.size()));
    // byte-type aliasing over a trivially copyable run (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    out.append(reinterpret_cast<const char*>(entries_.data()), // trivially copyable POD run
               static_cast<qsizetype>(entries_.size()) * static_cast<qsizetype>(sizeof(Entry)));
    appendPod(out, static_cast<std::uint64_t>(names_.size()));
    out.append(names_.data(), static_cast<qsizetype>(names_.size()));

    std::error_code ec;
    fs::create_directories(cacheFile.parent_path(), ec);
    QString err;
    return writeBytes(toQString(cacheFile), out, err);
}

std::optional<PakIndex> PakIndex::load(const fs::path& cacheFile, const fs::path& packsDir) {
    QFile f(toQString(cacheFile));
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray in = f.readAll();
    auto at = static_cast<qsizetype>(kCacheMagic.size());
    if (in.size() < at ||
        std::memcmp(in.constData(), kCacheMagic.data(), kCacheMagic.size()) != 0)
        return std::nullopt;

    PakIndex index;
    std::uint64_t sourceCount = 0;
    if (!takePod(in, at, sourceCount) || sourceCount > (1U << 20U))
        return std::nullopt;
    for (std::uint64_t i = 0; i < sourceCount; ++i) {
        std::uint32_t pathLength = 0;
        if (!takePod(in, at, pathLength))
            return std::nullopt;
        const auto pathBytes = takeBytes(in, at, static_cast<qsizetype>(pathLength));
        if (!pathBytes)
            return std::nullopt;
        Source s;
        s.path = utf8ToPath(
            std::string_view{pathBytes->data(), static_cast<std::size_t>(pathBytes->size())});
        if (!takePod(in, at, s.size) || !takePod(in, at, s.mtimeMs) ||
            !takePod(in, at, s.firstEntry) || !takePod(in, at, s.entryCount))
            return std::nullopt;
        index.sources_.push_back(std::move(s));
    }

    std::uint64_t entryCount = 0;
    if (!takePod(in, at, entryCount))
        return std::nullopt;
    if (entryCount > (1U << 26U)) // cap first: the byte count below would overflow
        return std::nullopt;
    const auto entryBytes =
        static_cast<qsizetype>(entryCount) * static_cast<qsizetype>(sizeof(Entry));
    const auto entryData = takeBytes(in, at, entryBytes);
    if (!entryData)
        return std::nullopt;
    index.entries_.resize(static_cast<std::size_t>(entryCount));
    std::memcpy(index.entries_.data(), entryData->data(), static_cast<std::size_t>(entryBytes));

    std::uint64_t nameBytes = 0;
    if (!takePod(in, at, nameBytes))
        return std::nullopt;
    const auto nameData = takeBytes(in, at, static_cast<qsizetype>(nameBytes));
    if (!nameData)
        return std::nullopt;
    index.names_.assign(nameData->data(), static_cast<std::size_t>(nameData->size()));

    // Every name slice must sit inside the blob: the cache is a file on disk
    // like any other, and a truncated or edited one must not become an
    // out-of-bounds read the first time the tree is expanded.
    for (const Entry& e : index.entries_)
        if (static_cast<std::uint64_t>(e.nameOffset) + e.nameLength > nameBytes ||
            e.pak >= index.sources_.size())
            return std::nullopt;

    // Still describing the same folder? Any pak added, removed, resized or
    // retouched invalidates the whole thing -- rebuilding is half a second.
    const std::vector<fs::path> files = pakFilesIn(packsDir);
    if (files.size() != index.sources_.size())
        return std::nullopt;
    std::error_code ec;
    for (const auto& [s, file] : std::views::zip(index.sources_, files))
        if (s.path != file || s.size != fs::file_size(file, ec) || s.mtimeMs != mtimeMsOf(file))
            return std::nullopt;

    index.order_.resize(index.entries_.size());
    std::ranges::iota(index.order_, std::uint32_t{0});
    std::ranges::sort(index.order_, [&index](std::uint32_t a, std::uint32_t b) {
        const int cmp =
            compareNoCase(index.nameOf(index.entryAt(a)), index.nameOf(index.entryAt(b)));
        return cmp != 0 ? cmp < 0 : index.entryAt(a).pak < index.entryAt(b).pak;
    });
    return index;
}

} // namespace aoui::io
