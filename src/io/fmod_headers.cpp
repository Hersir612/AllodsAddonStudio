#include "io/fmod_headers.h"

#include <cstdint>
#include <cstddef>
#include <optional>
#include <ranges>
#include <span>

#include <QFile>
#include <QHash>

#include "io/sound_container.h"

// Q_INIT_RESOURCE must live outside any namespace; in a static library the
// call is also what keeps the linker from dropping the qrc object file. An
// unnamed namespace would give the macro's block-scope `extern` declaration
// internal linkage and the link would fail (docs/guideline-exceptions.md#17).
// NOLINTNEXTLINE(misc-use-anonymous-namespace)
static void aouiInitFmodHeadersResource() {
    Q_INIT_RESOURCE(fsb5_headers);
}

namespace aoui::io {

namespace {

// Parse the vendored blob: zlib( { u32le crc, u32le len, byte[len] }* ).
[[nodiscard]] QHash<quint32, QByteArray> loadTable() {
    aouiInitFmodHeadersResource();
    QFile f(QStringLiteral(":/fmod/setup_headers.zbin"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray z = f.readAll();
    // Byte view of the QByteArray: char -> uint8_t is the sanctioned aliasing
    // case (both are byte types), same pattern the other io readers use
    // (см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto raw = zlibInflate({reinterpret_cast<const std::uint8_t*>(z.constData()),
                                  static_cast<std::size_t>(z.size())});
    if (!raw)
        return {};

    QHash<quint32, QByteArray> table;
    // The blob is a vendored resource, but it is still a file: every window cut
    // out of this span is guarded by the length test that precedes it.
    const std::span<const std::uint8_t> blob{*raw};
    // A four-byte little-endian field, folded over its own bytes -- the loop
    // condition below is what says those four bytes exist.
    const auto u32 = [blob](std::size_t at) {
        quint32 v = 0;
        for (const auto [i, b] : std::views::enumerate(blob.subspan(at, 4)))
            v |= static_cast<quint32>(b) << static_cast<unsigned>(8 * i);
        return v;
    };
    std::size_t pos = 0;
    while (pos + 8 <= blob.size()) {
        const quint32 crc = u32(pos);
        const quint32 len = u32(pos + 4);
        pos += 8;
        if (pos + len > blob.size())
            return {}; // truncated blob: treat the whole table as unusable
        // uint8_t -> char, the same byte seen the other way round
        // (см. docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        table.insert(crc, QByteArray(reinterpret_cast<const char*>(blob.subspan(pos).data()),
                                     static_cast<qsizetype>(len)));
        pos += len;
    }
    return table;
}

} // namespace

std::optional<QByteArray> fmodSetupHeader(std::uint32_t crc32) {
    static const QHash<quint32, QByteArray> table = loadTable();
    const auto it = table.constFind(crc32);
    if (it == table.constEnd())
        return std::nullopt;
    return *it;
}

} // namespace aoui::io
