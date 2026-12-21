#include "io/pak.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <zconf.h>

#include <QFile>
#include <QSaveFile>
#include <QStringDecoder>
#include <zlib.h>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/le_bytes.h"
#include "io/zlib_inflate.h"

namespace aoui::io {

namespace {

// ---- zip on-disk constants ------------------------------------------------
// Names and sizes from APPNOTE.TXT; spelled out so no offset below is a bare
// number the reader has to decode.

constexpr std::uint32_t kEocdSignature = 0x06054b50;
constexpr std::uint32_t kZip64LocatorSignature = 0x07064b50;
constexpr std::uint32_t kZip64EocdSignature = 0x06064b50;
constexpr std::uint32_t kCentralHeaderSignature = 0x02014b50;
constexpr std::uint32_t kLocalHeaderSignature = 0x04034b50;

constexpr qsizetype kEocdFixedSize = 22;
constexpr qsizetype kZip64LocatorSize = 20;
constexpr qsizetype kZip64EocdFixedSize = 56;
constexpr qsizetype kCentralHeaderFixedSize = 46;
constexpr qsizetype kLocalHeaderFixedSize = 30;

// The zip comment is a 16-bit length, so the EOCD starts no further back than
// this from the end of the file.
constexpr qsizetype kMaxEocdSearch = kEocdFixedSize + 0xffff;

// A 32-bit field set to all-ones means "the real value is in the zip64 extra".
constexpr std::uint32_t kZip64Marker = 0xffffffffU;
constexpr std::uint16_t kZip64Marker16 = 0xffffU;
constexpr std::uint16_t kZip64ExtraId = 0x0001;

// General-purpose bit 11: the entry name is UTF-8 rather than the legacy OEM
// code page. Bit 0: the entry is encrypted, which nothing here can read and
// which must be refused rather than handed to the inflater as if it were data.
constexpr std::uint16_t kUtf8NameFlag = 0x0800;
constexpr std::uint16_t kEncryptedFlag = 0x0001;

// Streaming chunk for extractTo. Large enough that a 300 MB video is not a
// million syscalls, small enough to stay off the radar of any allocator.
constexpr qsizetype kStreamChunk = qsizetype{64} * 1024;

// The unit the "too large to load in memory" message reports sizes in. Typed
// 64-bit so the division stays in the size's own width.
constexpr std::uint64_t kBytesPerMiB = 1024ULL * 1024ULL;

// ---- little-endian field access -------------------------------------------
// Every caller has already bounds-checked `at`; the two-byte window below is
// where that check lands -- the wider fields are composed out of it, so there
// is exactly one place that turns an offset into an address.

// byte-type aliasing: the same storage, spelled unsigned
// (см. docs/guideline-exceptions.md#14).
[[nodiscard]] std::span<const std::uint8_t> bytesOf(QByteArrayView buf) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const std::uint8_t*>(buf.data()),
            static_cast<std::size_t>(buf.size())};
}

// A field at an offset the caller has already checked against the buffer. The
// byte order itself is io/le_bytes.h's; these only say where the field is.
[[nodiscard]] std::uint16_t readU16(QByteArrayView buf, qsizetype at) {
    return le::get16(bytesOf(buf).subspan(static_cast<std::size_t>(at)).first<2>());
}

[[nodiscard]] std::uint32_t readU32(QByteArrayView buf, qsizetype at) {
    return le::get32(bytesOf(buf).subspan(static_cast<std::size_t>(at)).first<4>());
}

[[nodiscard]] std::uint64_t readU64(QByteArrayView buf, qsizetype at) {
    return le::get64(bytesOf(buf).subspan(static_cast<std::size_t>(at)).first<8>());
}

[[nodiscard]] std::uint32_t crc32Of(QByteArrayView bytes) {
    return static_cast<std::uint32_t>(
        // char -> Bytef, the sanctioned byte-type aliasing (реестр #14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        ::crc32(0, reinterpret_cast<const Bytef*>(bytes.data()), // byte aliasing
                static_cast<uInt>(bytes.size())));
}

[[nodiscard]] QString openError(const QFile& f) {
    return QStringLiteral("cannot read %1: %2").arg(f.fileName(), f.errorString());
}

[[nodiscard]] QString malformed(const fs::path& path, const QString& what) {
    return QStringLiteral("%1 is not a readable pak: %2").arg(toQString(path), what);
}

// Read exactly `size` bytes at `at`, or fail. QFile::read can come up short on
// a truncated file, and a short read here would otherwise be parsed as data.
[[nodiscard]] std::expected<QByteArray, QString> readExactly(QFile& f, qint64 at, qint64 size) {
    if (!f.seek(at))
        return std::unexpected(openError(f));
    QByteArray out = f.read(size);
    if (out.size() != size)
        return std::unexpected(openError(f));
    return out;
}

// Entry names are UTF-8 when the archive says so. When it does not, they are
// nominally CP437 -- but everything the game ships is ASCII, so valid UTF-8 is
// taken at face value and only genuinely non-UTF-8 bytes fall back to Latin-1
// (which is exactly CP437 over the ASCII range and never fails).
[[nodiscard]] std::string decodeName(QByteArrayView raw, std::uint16_t flags) {
    QString text;
    if ((flags & kUtf8NameFlag) != 0) {
        text = QString::fromUtf8(raw);
    } else {
        QStringDecoder utf8(QStringConverter::Utf8, QStringConverter::Flag::Stateless);
        text = utf8.decode(raw);
        if (utf8.hasError())
            text = QString::fromLatin1(raw);
    }
    text.replace(u'\\', u'/'); // some writers store Windows separators
    const QByteArray u8 = text.toUtf8();
    return std::string{u8.constData(), static_cast<std::size_t>(u8.size())};
}

// Inflate a raw DEFLATE stream that declares exactly `outSize` bytes,
// refusing to produce more than declared, so a corrupt or hostile entry cannot
// grow past the size its own header promised.
[[nodiscard]] std::expected<QByteArray, QString> inflateExact(QByteArrayView in,
                                                              std::uint64_t outSize) {
    if (outSize > static_cast<std::uint64_t>(std::numeric_limits<qsizetype>::max()))
        return std::unexpected(QStringLiteral("entry too large to inflate"));
    if (outSize == 0)
        return QByteArray{};
    auto out =
        inflateAll<QByteArray>(zlibBytes(in), ZlibFraming::Raw, static_cast<std::size_t>(outSize));
    if (!out && out.error() == InflateError::CannotStart)
        return std::unexpected(QStringLiteral("cannot start decompression"));
    if (!out || std::cmp_not_equal(out->size(), outSize))
        return std::unexpected(QStringLiteral("corrupt compressed entry"));
    return std::move(*out);
}

} // namespace

bool isSafeEntryName(std::string_view name) {
    if (name.empty())
        return false;
    if (name.front() == '/' || name.front() == '\\')
        return false;
    if (name.size() >= 2 && name.substr(1).front() == ':') // "C:\..."
        return false;
    for (std::size_t start = 0; start <= name.size();) {
        const std::size_t end = std::min(name.find('/', start), name.size());
        if (name.substr(start, end - start) == "..")
            return false;
        start = end + 1;
    }
    return true;
}

std::expected<PakArchive, QString> PakArchive::open(fs::path path) {
    QFile f(toQString(path));
    if (!f.open(QIODevice::ReadOnly))
        return std::unexpected(openError(f));
    const qint64 fileSize = f.size();
    if (fileSize < kEocdFixedSize)
        return std::unexpected(malformed(path, QStringLiteral("too small to be a zip")));

    // ---- End Of Central Directory -----------------------------------------
    const qint64 tailSize = std::min<qint64>(fileSize, kMaxEocdSearch);
    const auto tail = readExactly(f, fileSize - tailSize, tailSize);
    if (!tail)
        return std::unexpected(tail.error());
    qsizetype eocd = -1;
    for (qsizetype i = tail->size() - kEocdFixedSize; i >= 0; --i)
        if (readU32(*tail, i) == kEocdSignature) {
            eocd = i;
            break;
        }
    if (eocd < 0)
        return std::unexpected(malformed(path, QStringLiteral("no end-of-central-directory")));

    std::uint64_t entryCount = readU16(*tail, eocd + 10);
    std::uint64_t cdSize = readU32(*tail, eocd + 12);
    std::uint64_t cdOffset = readU32(*tail, eocd + 16);

    // ---- zip64, when any of the three overflowed its 32-bit field ----------
    const bool needsZip64 = entryCount == kZip64Marker16 || cdSize == kZip64Marker ||
                            cdOffset == kZip64Marker;
    if (needsZip64) {
        const qsizetype locator = eocd - kZip64LocatorSize;
        if (locator < 0 || readU32(*tail, locator) != kZip64LocatorSignature)
            return std::unexpected(malformed(path, QStringLiteral("missing zip64 locator")));
        const std::uint64_t z64At = readU64(*tail, locator + 8);
        if (z64At > static_cast<std::uint64_t>(fileSize) -
                        static_cast<std::uint64_t>(kZip64EocdFixedSize))
            return std::unexpected(malformed(path, QStringLiteral("zip64 record out of range")));
        const auto z64 = readExactly(f, static_cast<qint64>(z64At), kZip64EocdFixedSize);
        if (!z64)
            return std::unexpected(z64.error());
        if (readU32(*z64, 0) != kZip64EocdSignature)
            return std::unexpected(malformed(path, QStringLiteral("bad zip64 record")));
        entryCount = readU64(*z64, 32);
        cdSize = readU64(*z64, 40);
        cdOffset = readU64(*z64, 48);
    }

    if (std::cmp_greater(cdSize, fileSize) ||
        cdOffset > static_cast<std::uint64_t>(fileSize) - cdSize)
        return std::unexpected(malformed(path, QStringLiteral("central directory out of range")));

    // ---- the central directory itself --------------------------------------
    const auto cd = readExactly(f, static_cast<qint64>(cdOffset), static_cast<qint64>(cdSize));
    if (!cd)
        return std::unexpected(cd.error());

    PakArchive pak;
    pak.path_ = std::move(path);
    pak.fileSize_ = static_cast<std::uint64_t>(fileSize);
    pak.entries_.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(entryCount, 1U << 20U)));

    qsizetype at = 0;
    for (std::uint64_t i = 0; i < entryCount; ++i) {
        if (base::canceled())
            return std::unexpected(QString{});
        if (at > cd->size() - kCentralHeaderFixedSize)
            return std::unexpected(malformed(pak.path_, QStringLiteral("truncated directory")));
        if (readU32(*cd, at) != kCentralHeaderSignature)
            return std::unexpected(malformed(pak.path_, QStringLiteral("bad directory entry")));

        const std::uint16_t flags = readU16(*cd, at + 8);
        if ((flags & kEncryptedFlag) != 0)
            return std::unexpected(malformed(pak.path_, QStringLiteral("entries are encrypted")));
        const std::uint16_t method = readU16(*cd, at + 10);
        const std::uint32_t crc = readU32(*cd, at + 16);
        std::uint64_t compressed = readU32(*cd, at + 20);
        std::uint64_t uncompressed = readU32(*cd, at + 24);
        const qsizetype nameLen = readU16(*cd, at + 28);
        const qsizetype extraLen = readU16(*cd, at + 30);
        const qsizetype commentLen = readU16(*cd, at + 32);
        std::uint64_t localAt = readU32(*cd, at + 42);

        const qsizetype variable = nameLen + extraLen + commentLen;
        if (variable > cd->size() - at - kCentralHeaderFixedSize)
            return std::unexpected(malformed(pak.path_, QStringLiteral("truncated directory")));
        const qsizetype nameAt = at + kCentralHeaderFixedSize;

        // The zip64 extra restates only the fields that overflowed, in a fixed
        // order, so consume them in that order and only when marked.
        if (compressed == kZip64Marker || uncompressed == kZip64Marker ||
            localAt == kZip64Marker) {
            const QByteArrayView extra = cd->sliced(nameAt + nameLen, extraLen);
            qsizetype ex = 0;
            while (ex + 4 <= extra.size()) {
                const std::uint16_t id = readU16(extra, ex);
                const qsizetype len = readU16(extra, ex + 2);
                if (len > extra.size() - ex - 4)
                    break;
                if (id == kZip64ExtraId) {
                    const QByteArrayView body = extra.sliced(ex + 4, len);
                    qsizetype b = 0;
                    const auto take = [&](std::uint64_t& field) {
                        if (field == kZip64Marker && b + 8 <= body.size()) {
                            field = readU64(body, b);
                            b += 8;
                        }
                    };
                    take(uncompressed);
                    take(compressed);
                    take(localAt);
                    break;
                }
                ex += 4 + len;
            }
        }

        std::string name = decodeName(cd->sliced(nameAt, nameLen), flags);
        // Bounds: the entry's data must live inside the file. The local header
        // is variable-length, so only its start can be checked here -- read()
        // rechecks once it knows the real header size.
        if (localAt > pak.fileSize_ - static_cast<std::uint64_t>(kLocalHeaderFixedSize) ||
            compressed > pak.fileSize_ - localAt)
            return std::unexpected(
                malformed(pak.path_, QStringLiteral("entry %1 points outside the file")
                                         .arg(QString::fromStdString(name))));

        pak.byLowerName_.emplace(lowerAscii(name), pak.entries_.size());
        pak.entries_.push_back(Entry{.name = std::move(name),
                                     .uncompressedSize = uncompressed,
                                     .compressedSize = compressed,
                                     .localHeaderOffset = localAt,
                                     .crc32 = crc,
                                     .method = static_cast<Method>(method)});
        at = nameAt + variable;
    }
    return pak;
}

const PakArchive::Entry* PakArchive::find(std::string_view name) const {
    std::string key{name};
    for (char& c : key)
        if (c == '\\')
            c = '/';
    if (!key.empty() && key.front() == '/')
        key.erase(0, 1);
    const auto it = byLowerName_.find(lowerAscii(std::move(key)));
    // The map is built from entries_ in the same pass, so a hit names a row;
    // subspan().data() is the address of that row without a subscript.
    return it == byLowerName_.end() ? nullptr
                                    : std::span{entries_}.subspan(it->second).data();
}

namespace {

// Where an entry's payload starts, given its local header. Separate from
// read/extractTo because both need the same validation and neither may guess:
// the local header's name and extra lengths are allowed to differ from the
// central directory's.
[[nodiscard]] std::expected<qint64, QString> dataOffsetOf(QFile& f, const fs::path& path,
                                                          std::uint64_t fileSize,
                                                          const PakArchive::Entry& entry) {
    const auto header =
        readExactly(f, static_cast<qint64>(entry.localHeaderOffset), kLocalHeaderFixedSize);
    if (!header)
        return std::unexpected(header.error());
    if (readU32(*header, 0) != kLocalHeaderSignature)
        return std::unexpected(malformed(path, QStringLiteral("bad local header for %1")
                                                   .arg(QString::fromStdString(entry.name))));
    const std::uint64_t variable =
        static_cast<std::uint64_t>(readU16(*header, 26)) + readU16(*header, 28);
    const std::uint64_t start =
        entry.localHeaderOffset + static_cast<std::uint64_t>(kLocalHeaderFixedSize) + variable;
    if (start > fileSize || entry.compressedSize > fileSize - start)
        return std::unexpected(malformed(path, QStringLiteral("%1 runs past the end of the file")
                                                   .arg(QString::fromStdString(entry.name))));
    return static_cast<qint64>(start);
}

} // namespace

std::expected<QByteArray, QString> PakArchive::read(const Entry& entry) const {
    if (entry.uncompressedSize > kMaxInMemoryEntry)
        return std::unexpected(QStringLiteral("%1 is %2 MB — too large to load in memory")
                                   .arg(QString::fromStdString(entry.name))
                                   .arg(entry.uncompressedSize / kBytesPerMiB));
    QFile f(toQString(path_));
    if (!f.open(QIODevice::ReadOnly))
        return std::unexpected(openError(f));
    const auto start = dataOffsetOf(f, path_, fileSize_, entry);
    if (!start)
        return std::unexpected(start.error());
    const auto raw = readExactly(f, *start, static_cast<qint64>(entry.compressedSize));
    if (!raw)
        return std::unexpected(raw.error());

    std::expected<QByteArray, QString> plain;
    switch (entry.method) {
    case Method::Stored:
        if (std::cmp_not_equal(raw->size(), entry.uncompressedSize))
            return std::unexpected(malformed(path_, QStringLiteral("stored entry %1 has the wrong size")
                                                        .arg(QString::fromStdString(entry.name))));
        plain = *raw;
        break;
    case Method::Deflated:
        plain = inflateExact(*raw, entry.uncompressedSize);
        break;
    default:
        return std::unexpected(QStringLiteral("%1 uses unsupported compression method %2")
                                   .arg(QString::fromStdString(entry.name))
                                   .arg(std::to_underlying(entry.method)));
    }
    if (!plain)
        return plain;
    // These bytes come out of a 17 GB tree the editor did not write, so take
    // the archive's own checksum at its word and check it.
    if (crc32Of(*plain) != entry.crc32)
        return std::unexpected(malformed(path_, QStringLiteral("%1 fails its checksum")
                                                    .arg(QString::fromStdString(entry.name))));
    return plain;
}

std::expected<void, QString> PakArchive::extractTo(const Entry& entry,
                                                   const fs::path& dest) const {
    QFile f(toQString(path_));
    if (!f.open(QIODevice::ReadOnly))
        return std::unexpected(openError(f));
    const auto start = dataOffsetOf(f, path_, fileSize_, entry);
    if (!start)
        return std::unexpected(start.error());
    if (!f.seek(*start))
        return std::unexpected(openError(f));

    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    // A cache hit is recognized by size. Never expose a full-sized file
    // before its checksum succeeds, or a partial one on cancellation.
    QSaveFile out(toQString(dest));
    if (!out.open(QIODevice::WriteOnly))
        return std::unexpected(
            QStringLiteral("cannot write %1: %2").arg(out.fileName(), out.errorString()));

    // The checksum is accumulated as the bytes stream past, so a corrupt entry
    // is caught here too and not only on the in-memory path.
    uLong running = ::crc32(0, nullptr, 0);
    const auto writeAll = [&out, &running,
                           &entry](QByteArrayView chunk) -> std::expected<void, QString> {
        if (base::canceled())
            return std::unexpected(QString{});
        if (base::currentJob() && entry.uncompressedSize >= kBytesPerMiB)
            base::progress(QString::fromStdString(entry.name), static_cast<int>(out.pos() / 1024),
                           static_cast<int>(entry.uncompressedSize / 1024));
        if (chunk.isEmpty())
            return {};
        // char -> Bytef, the sanctioned byte-type aliasing (реестр #14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        running = ::crc32(running, reinterpret_cast<const Bytef*>(chunk.data()), // byte aliasing
                          static_cast<uInt>(chunk.size()));
        if (out.write(chunk.data(), chunk.size()) != chunk.size())
            return std::unexpected(QStringLiteral("short write to %1").arg(out.fileName()));
        return {};
    };
    const auto finish = [&running, &entry, &out, this]() -> std::expected<void, QString> {
        if (static_cast<std::uint32_t>(running) != entry.crc32)
            return std::unexpected(malformed(path_, QStringLiteral("%1 fails its checksum")
                                                        .arg(QString::fromStdString(entry.name))));
        if (base::canceled())
            return std::unexpected(QString{});
        if (!out.commit())
            return std::unexpected(out.errorString());
        return {};
    };

    if (entry.method == Method::Stored) {
        for (std::uint64_t left = entry.compressedSize; left > 0;) {
            const QByteArray chunk =
                f.read(std::min<qint64>(kStreamChunk, static_cast<qint64>(left)));
            if (chunk.isEmpty())
                return std::unexpected(openError(f));
            if (const auto w = writeAll(chunk); !w)
                return std::unexpected(w.error());
            left -= static_cast<std::uint64_t>(chunk.size());
        }
        return finish();
    }
    if (entry.method != Method::Deflated)
        return std::unexpected(QStringLiteral("%1 uses unsupported compression method %2")
                                   .arg(QString::fromStdString(entry.name))
                                   .arg(std::to_underlying(entry.method)));

    InflateStream stream(ZlibFraming::Raw);
    if (!stream.started())
        return std::unexpected(QStringLiteral("cannot start decompression"));

    QByteArray inBuf;
    std::vector<Bytef> outBuf(static_cast<std::size_t>(kStreamChunk), Bytef{0});
    std::uint64_t left = entry.compressedSize;
    std::uint64_t written = 0;
    for (bool ended = false; !ended;) {
        // Out of input is not the end of the entry: zlib can hold the last of
        // its output in its own window after taking every input byte, and only
        // a pump with no input left says whether the stream is really cut
        // short.
        if (stream.hungry() && left > 0) {
            inBuf = f.read(std::min<qint64>(kStreamChunk, static_cast<qint64>(left)));
            if (inBuf.isEmpty())
                return std::unexpected(openError(f));
            left -= static_cast<std::uint64_t>(inBuf.size());
            stream.feed(zlibBytes(inBuf));
        }
        const auto step = stream.pump(outBuf);
        if (!step && step.error() == InflateError::Truncated)
            return std::unexpected(malformed(path_, QStringLiteral("truncated entry %1")
                                                        .arg(QString::fromStdString(entry.name))));
        if (!step)
            return std::unexpected(malformed(path_, QStringLiteral("corrupt entry %1")
                                                        .arg(QString::fromStdString(entry.name))));
        ended = step->ended;
        const auto produced = static_cast<qsizetype>(step->produced);
        written += step->produced;
        if (written > entry.uncompressedSize)
            return std::unexpected(malformed(path_, QStringLiteral("%1 inflates past its declared size")
                                                        .arg(QString::fromStdString(entry.name))));
        if (const auto w = writeAll(QByteArrayView{outBuf.data(), produced}); !w)
            return std::unexpected(w.error());
    }
    if (written != entry.uncompressedSize)
        return std::unexpected(malformed(path_, QStringLiteral("%1 is shorter than declared")
                                                    .arg(QString::fromStdString(entry.name))));
    return finish();
}

bool pakHoldsAddonDesc(const fs::path& pak) {
    constexpr std::string_view kDesc = "addondesc.(uiaddon).xdb";
    const auto opened = PakArchive::open(pak);
    if (!opened)
        return false;
    for (const PakArchive::Entry& e : opened->entries()) {
        const std::string lower = lowerAscii(e.name);
        const std::size_t slash = lower.rfind('/');
        if (std::string_view{lower}.substr(slash == std::string::npos ? 0 : slash + 1) == kDesc)
            return true;
    }
    return false;
}

std::expected<void, QString> extractPak(const fs::path& pak, const fs::path& destDir) {
    const auto opened = PakArchive::open(pak);
    if (!opened)
        return std::unexpected(opened.error());
    std::error_code ec;
    fs::create_directories(destDir, ec);
    if (ec)
        return std::unexpected(QStringLiteral("cannot create %1").arg(toQString(destDir)));
    int done = 0;
    for (const PakArchive::Entry& e : opened->entries()) {
        if (base::canceled())
            return std::unexpected(QString{});
        if (base::currentJob())
            base::progress(QString::fromStdString(e.name), done++,
                           static_cast<int>(opened->entries().size()));
        if (e.isDirectory() || !isSafeEntryName(e.name))
            continue; // hostile or degenerate entry: skip, keep extracting
        if (const auto res = opened->extractTo(e, destDir / utf8ToPath(e.name)); !res)
            return std::unexpected(res.error());
    }
    return {};
}

} // namespace aoui::io
