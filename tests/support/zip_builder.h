#pragma once

// A hand-rolled zip writer for the suites that need a .pak to read.
//
// libarchive always deflates, but the client's resource paks store their
// entries verbatim -- the stored path has to be exercised on bytes shaped
// exactly like the ones from data/Packs, not on a deflated stand-in.
//
// In support/ rather than in one suite because two of them build archives now
// (the reader's own, and the command palette's scope over them), and a second
// copy of a zip writer is a second chance to write a subtly different zip.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <system_error>

#include <zconf.h>
#include <zlib.h>

#include <QByteArray>
#include <QFile>

#include "base/fs_util.h"
#include "le_append.h"

namespace aoui::testsupport {

class ZipBuilder {
public:
    void addStored(const QByteArray& name, const QByteArray& data) {
        add(name, data, data, kStored);
    }

    void addDeflated(const QByteArray& name, const QByteArray& data) {
        add(name, deflateRaw(data), data, kDeflated);
    }

    // The finished archive. `entryCountOverride` and `cdOffsetOverride` exist
    // so a test can hand the reader a directory that lies about itself.
    [[nodiscard]] QByteArray finish(int entryCountOverride = -1,
                                    qint64 cdOffsetOverride = -1) const {
        QByteArray out = body_;
        const auto cdOffset = static_cast<std::uint32_t>(out.size());
        out += central_;
        const auto count = static_cast<std::uint16_t>(
            entryCountOverride >= 0 ? entryCountOverride : static_cast<int>(centralCount_));
        appendLe32(out, 0x06054b50);
        appendLe16(out, 0);
        appendLe16(out, 0);
        appendLe16(out, count);
        appendLe16(out, count);
        appendLe32(out, static_cast<std::uint32_t>(central_.size()));
        appendLe32(out,
                   cdOffsetOverride >= 0 ? static_cast<std::uint32_t>(cdOffsetOverride) : cdOffset);
        appendLe16(out, 0);
        return out;
    }

private:
    static constexpr std::uint16_t kStored = 0;
    static constexpr std::uint16_t kDeflated = 8;

    static QByteArray deflateRaw(const QByteArray& in) {
        z_stream s{};
        deflateInit2(&s, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        QByteArray out(
            static_cast<qsizetype>(::deflateBound(&s, static_cast<uLong>(in.size()))) + 16,
            Qt::Uninitialized);
        // Байтовое алиасинг + неконстантный вход zlib (`next_in` объявлен
        // без const, хотя deflate вход не пишет), см. guideline-exceptions.md#14.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-type-const-cast)
        s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
        s.avail_in = static_cast<uInt>(in.size());
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        s.next_out = reinterpret_cast<Bytef*>(out.data());
        s.avail_out = static_cast<uInt>(out.size());
        ::deflate(&s, Z_FINISH);
        out.resize(static_cast<qsizetype>(s.total_out));
        ::deflateEnd(&s);
        return out;
    }

    void add(const QByteArray& name, const QByteArray& payload, const QByteArray& plain,
             std::uint16_t method) {
        const auto localAt = static_cast<std::uint32_t>(body_.size());
        // Байтовое алиасинг на C-границе zlib, см. guideline-exceptions.md#14.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const auto* const plainBytes = reinterpret_cast<const Bytef*>(plain.constData());
        const auto crc =
            static_cast<std::uint32_t>(::crc32(0, plainBytes, static_cast<uInt>(plain.size())));

        appendLe32(body_, 0x04034b50);
        appendLe16(body_, 20);
        appendLe16(body_, 0);
        appendLe16(body_, method);
        appendLe32(body_, 0); // time + date
        appendLe32(body_, crc);
        appendLe32(body_, static_cast<std::uint32_t>(payload.size()));
        appendLe32(body_, static_cast<std::uint32_t>(plain.size()));
        appendLe16(body_, static_cast<std::uint16_t>(name.size()));
        appendLe16(body_, 0);
        body_ += name;
        body_ += payload;

        appendLe32(central_, 0x02014b50);
        appendLe16(central_, 20);
        appendLe16(central_, 20);
        appendLe16(central_, 0);
        appendLe16(central_, method);
        appendLe32(central_, 0); // time + date
        appendLe32(central_, crc);
        appendLe32(central_, static_cast<std::uint32_t>(payload.size()));
        appendLe32(central_, static_cast<std::uint32_t>(plain.size()));
        appendLe16(central_, static_cast<std::uint16_t>(name.size()));
        appendLe16(central_, 0); // extra
        appendLe16(central_, 0); // comment
        appendLe16(central_, 0); // disk
        appendLe16(central_, 0); // internal attrs
        appendLe32(central_, 0); // external attrs
        appendLe32(central_, localAt);
        central_ += name;
        ++centralCount_;
    }

    QByteArray body_;
    QByteArray central_;
    std::size_t centralCount_ = 0;
};

// The bytes, on disk, with the folders they need. Returns the path so a call
// reads as "this file is now there".
[[nodiscard]] inline std::filesystem::path writeArchive(const std::filesystem::path& path,
                                                        const QByteArray& bytes) {
    std::error_code failed;
    std::filesystem::create_directories(path.parent_path(), failed);
    QFile file(aoui::io::toQString(path));
    if (file.open(QIODevice::WriteOnly))
        static_cast<void>(file.write(bytes));
    return path;
}

} // namespace aoui::testsupport
