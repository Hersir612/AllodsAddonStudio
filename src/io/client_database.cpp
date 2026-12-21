#include "io/client_database.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QFile>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTemporaryDir>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"
#include "io/zlib_inflate.h"

namespace aoui::io::client {
namespace {
constexpr Offset kMaxPacks = 4096;
constexpr Offset kMaxTypeNames = 4096;
constexpr Offset kMaxRelocations = Offset{16} * 1024 * 1024;
constexpr quint64 kMaxPackedDatabaseBytes = 256ULL * 1024 * 1024;
constexpr Offset kMaxPackNameBytes = 1024;
constexpr Offset kMetadataHeaderBytes = 32;
constexpr Offset kDatabaseHeaderBytes = sizeof(quint64) + sizeof(quint32);
constexpr Offset kChunkHeaderBytes = sizeof(quint32) + sizeof(qint64);
enum class Chunk : std::uint8_t { Unknown, Metadata = 2, Data, Relocations, Files, Packs };
constexpr auto kChunkSlots = std::to_underlying(Chunk::Packs) + 1;
constexpr Offset kFixBytes = 16;
} // namespace

// The decompressed database is cached and memory-mapped. Only the indexed
// relocations and the descriptors reached in a run need private memory.
[[nodiscard]] std::expected<QByteArray, QString>
inflateDatabase(const PakArchive& pak, const PakArchive::Entry& entry, const fs::path& target) {
    if (entry.uncompressedSize > kMaxPackedDatabaseBytes)
        return std::unexpected(error(u"client database entry is too large"));
    // extractTo atomically replaces its destination. QTemporaryFile can reopen
    // the old handle even after close(), so open the published path afresh.
    const QTemporaryDir staging;
    if (!staging.isValid())
        return std::unexpected(staging.errorString());
    const auto path = toPath(staging.path()) / "pack.bin";
    if (auto result = pak.extractTo(entry, path); !result)
        return std::unexpected(result.error());
    QFile packed(toQString(path));
    if (!packed.open(QIODevice::ReadOnly))
        return std::unexpected(packed.errorString());
    QSaveFile result(toQString(target));
    if (!result.open(QIODevice::WriteOnly))
        return std::unexpected(result.errorString());

    QCryptographicHash digest(QCryptographicHash::Sha256);
    InflateStream inflater(ZlibFraming::Zlib);
    constexpr qsizetype kBufferBytes = qsizetype{128} * 1024;
    QByteArray in;
    std::array<std::uint8_t, kBufferBytes> out{};
    while (true) {
        if (base::canceled())
            return std::unexpected(QObject::tr("Canceled"));
        if (base::currentJob())
            base::progress(toQString(target.filename()), static_cast<int>(packed.pos() / 1024),
                           static_cast<int>(packed.size() / 1024));
        if (inflater.hungry()) {
            in = packed.read(kBufferBytes);
            inflater.feed(zlibBytes(in));
        }
        const auto step = inflater.pump(out);
        if (!step || std::cmp_greater(step->produced, kMaxDatabaseBytes - result.pos()))
            return std::unexpected(error(u"invalid compressed client database"));
        const auto made = static_cast<qsizetype>(step->produced);
        // QIODevice writes chars. These are the same zlib bytes (docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const QByteArrayView bytes(reinterpret_cast<const char*>(out.data()), made);
        digest.addData(bytes);
        if (result.write(bytes.data(), bytes.size()) != bytes.size())
            return std::unexpected(result.errorString());
        if (step->ended)
            break;
    }
    if (!result.commit())
        return std::unexpected(result.errorString());
    return digest.result().toHex();
}

std::optional<ClientDatabase::Fix> ClientDatabase::fix(Offset offset) const {
    if (!covers(data, offset, kWordBytes) || offset % kWordBytes != 0)
        return std::nullopt;
    const auto key = static_cast<std::uint32_t>(offset);
    const auto found = std::ranges::lower_bound(fixes, key, {}, &Fix::key);
    if (found == fixes.end() || found->offset() != key)
        return std::nullopt;
    return *found;
}

std::string_view ClientDatabase::type(Offset at) const {
    const auto f = fix(at);
    if (!f || std::cmp_greater_equal(f->value, types.size()) || f->value < 0)
        return {};
    const auto kind = f->kind();
    if (kind != Kind::Object && kind != Kind::Nested)
        return {};
    return types.at(static_cast<std::size_t>(f->value));
}

Offset ClientDatabase::ref(Offset field) const {
    const auto f = fix(field);
    if (!f || f->value <= 0 || !covers(data, f->value, kWordBytes))
        return 0;
    const auto kind = f->kind();
    return kind == Kind::Local || kind == Kind::Main ? f->value : 0;
}

QByteArrayView ClientDatabase::bytes(Offset field) const {
    const auto f = fix(field);
    if (!f || f->kind() != Kind::Data)
        return {};
    const auto size = read<qint64>(data, field + kWordBytes);
    return covers(data, f->value, size) ? data.sliced(f->value, size) : QByteArrayView{};
}

std::vector<Offset> ClientDatabase::records(Offset field, Offset stride) const {
    const auto block = bytes(field);
    if (stride <= 0 || block.isEmpty() || block.size() % stride != 0 ||
        block.size() / stride > kMaxWidgetChildren)
        return {};
    const Offset start = block.data() - data.data();
    std::vector<Offset> out;
    out.reserve(static_cast<std::size_t>(block.size() / stride));
    for (Offset rel = 0; rel < block.size(); rel += stride)
        out.push_back(start + rel);
    return out;
}

std::expected<void, QString> ClientDatabase::parse() {
    base::progress(QObject::tr("Parsing %1").arg(file.fileName()));
    if (!file.open(QIODevice::ReadOnly) || file.size() < kDatabaseHeaderBytes ||
        file.size() > kMaxDatabaseBytes)
        return std::unexpected(error(u"invalid cached client database"));
    const uchar* const mapped = file.map(0, file.size());
    if (mapped == nullptr)
        return std::unexpected(file.errorString());
    // View the mapped bytes with Qt's endian helpers (docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const QByteArrayView all(reinterpret_cast<const char*>(mapped), file.size());
    schema = read<quint64>(all, 0);
    build = read<quint32>(all, sizeof(schema));
    QByteArrayView fileTable;
    std::array<bool, kChunkSlots> seen{};
    QByteArrayView metadata;
    QByteArrayView relocations;
    for (Offset at = kDatabaseHeaderBytes; at < all.size();) {
        if (!covers(all, at, kChunkHeaderBytes))
            return std::unexpected(error(u"truncated database chunk header"));
        const auto tag = read<quint32>(all, at);
        const auto kind =
            tag >= std::to_underlying(Chunk::Metadata) && tag <= std::to_underlying(Chunk::Packs)
                ? static_cast<Chunk>(tag)
                : Chunk::Unknown;
        const auto count = read<qint64>(all, at + 4);
        at += kChunkHeaderBytes;
        if (kind != Chunk::Unknown && std::exchange(seen.at(static_cast<std::size_t>(kind)), true))
            return std::unexpected(error(u"duplicate database chunk"));
        if (kind == Chunk::Packs) {
            if (count < 0 || count > kMaxPacks - std::ssize(packs))
                return std::unexpected(error(u"invalid database pack list"));
            for (qint64 index = 0; index < count; ++index) {
                const auto size = read<qint64>(all, at, -1);
                at += kWordBytes;
                if (!covers(all, at, size) || size % 2 != 0 || size > kMaxPackNameBytes)
                    return std::unexpected(error(u"invalid database pack name"));
                QStringDecoder decode(QStringConverter::Utf16LE);
                const QString name = decode(all.sliced(at, size));
                if (decode.hasError() || !isSafeEntryName(name.toStdString()) ||
                    name.contains(u'/') || name.contains(u'\\') || name.contains(QChar::Null))
                    return std::unexpected(error(u"unsafe database pack name"));
                packs.push_back(name.toStdString());
                at += size;
            }
            continue;
        }
        const Offset stride =
            kind == Chunk::Relocations ? kFixBytes : (kind == Chunk::Files ? kWordBytes : 1);
        if (count < 0 || count > (all.size() - at) / stride)
            return std::unexpected(error(u"invalid database chunk size"));
        const QByteArrayView chunk = all.sliced(at, count * stride);
        if (kind == Chunk::Metadata)
            metadata = chunk;
        if (kind == Chunk::Data)
            data = chunk;
        if (kind == Chunk::Files)
            fileTable = chunk;
        if (kind == Chunk::Relocations)
            relocations = chunk;
        at += chunk.size();
    }
    if (data.isEmpty() || relocations.isEmpty() || metadata.size() < kMetadataHeaderBytes ||
        packs.empty())
        return std::unexpected(error(u"database is missing interface tables"));
    if (relocations.size() / kFixBytes > kMaxRelocations)
        return std::unexpected(error(u"too many database relocations"));

    constexpr Offset kTypeDirectory = 8; // CTS does not carry the named DbId table
    const Offset typeStart = kTypeDirectory + read<qint32>(metadata, kTypeDirectory);
    const auto typeCount = read<qint32>(metadata, kTypeDirectory + 4);
    if (typeCount <= 0 || typeCount > kMaxTypeNames ||
        !covers(metadata, typeStart, typeCount * kFixBytes))
        return std::unexpected(error(u"invalid database type table"));
    types.reserve(static_cast<std::size_t>(typeCount));
    for (Offset i = 0; i < typeCount; ++i) {
        const Offset at = typeStart + i * kFixBytes;
        const Offset name = at + read<qint32>(metadata, at);
        const auto size = read<qint32>(metadata, at + 4);
        if (size <= 0 || size > kMaxIdentifierBytes || !covers(metadata, name, size))
            return std::unexpected(error(u"invalid database type name"));
        auto text = stringOf(metadata.sliced(name, size));
        if (text.ends_with('\0'))
            text.remove_suffix(1);
        if (text.starts_with("struct NDb::"))
            text.remove_prefix(std::string_view("struct NDb::").size());
        types.push_back(text);
    }

    fixes.reserve(static_cast<std::size_t>(relocations.size() / kFixBytes));
    for (Offset at = 0; at < relocations.size(); at += kFixBytes) {
        const auto key = read<quint64>(relocations, at);
        const auto value = read<qint64>(relocations, at + kWordBytes);
        if (std::cmp_greater_equal(key, data.size()) ||
            (key & Fix::kindMask) > std::to_underlying(Kind::Nested) ||
            !std::in_range<std::int32_t>(value))
            return std::unexpected(error(u"invalid database relocation"));
        fixes.push_back(
            Fix{.key = static_cast<std::uint32_t>(key), .value = static_cast<std::int32_t>(value)});
        const auto kind = fixes.back().kind();
        const Offset offset = fixes.back().offset();
        if (!covers(data, offset, kWordBytes) || value < 0)
            return std::unexpected(error(u"invalid relocation address"));
        if (kind == Kind::Object || kind == Kind::Nested) {
            if (std::cmp_greater_equal(value, types.size()))
                return std::unexpected(error(u"invalid object type"));
            const auto tag = types.at(static_cast<std::size_t>(value));
            objects[tag].push_back(offset);
            boundaries.push_back(static_cast<std::uint32_t>(offset));
        } else if (kind == Kind::Data) {
            if (!covers(data, value, read<qint64>(data, offset + kWordBytes, -1)))
                return std::unexpected(error(u"invalid data relocation length"));
            boundaries.push_back(static_cast<std::uint32_t>(value));
        } else if (kind == Kind::Local &&
                   (value == 0 || value % kWordBytes != 0 || !covers(data, value, kWordBytes))) {
            return std::unexpected(error(u"invalid local reference"));
        }
    }
    std::ranges::sort(fixes, {}, &Fix::key);
    if (std::ranges::adjacent_find(fixes, {}, &Fix::offset) != fixes.end())
        return std::unexpected(error(u"duplicate database relocation"));
    // The following object or out-of-line payload bounds every record, even
    // when an optional field at its end has no relocation.
    boundaries.push_back(static_cast<std::uint32_t>(data.size()));
    std::ranges::sort(boundaries);
    if (fileTable.size() / kWordBytes > kMaxRelocations)
        return std::unexpected(error(u"too many database file references"));
    for (Offset i = 0; i < fileTable.size(); i += kWordBytes) {
        const auto word = read<qint64>(fileTable, i);
        if (word < 0 || word > data.size() / kWordBytes - 2)
            return std::unexpected(error(u"file reference outside database"));
        const Offset at = word * kWordBytes;
        const auto pack = read<qint64>(data, at);
        if (pack < 0 || std::cmp_greater_equal(pack, packs.size()) ||
            read<qint64>(data, at + kWordBytes) < 0)
            return std::unexpected(error(u"invalid file reference"));
        files.push_back(static_cast<std::uint32_t>(at));
    }
    std::ranges::sort(files);
    if (std::ranges::adjacent_find(files) != files.end())
        return std::unexpected(error(u"duplicate file reference"));
    return {};
}

std::span<const Offset> ClientDatabase::instances(std::string_view tag) const {
    if (const auto it = objects.find(tag); it != objects.end())
        return it->second;
    return {};
}

Offset ClientDatabase::extent(Offset at) const {
    const auto end = std::ranges::upper_bound(boundaries, at);
    return end == boundaries.end() ? 0 : *end - at;
}

} // namespace aoui::io::client
