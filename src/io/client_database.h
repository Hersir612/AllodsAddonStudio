#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <QFile>
#include <QtEndian>

#include "io/pak.h"

namespace aoui::io::client {

using Offset = qsizetype;
inline constexpr Offset kWordBytes = sizeof(quint64);
inline constexpr int kHexBase = 16;
inline constexpr Offset kMaxWidgetChildren = 4096;
inline constexpr Offset kMaxIdentifierBytes = 1024;
inline constexpr Offset kMaxDatabaseBytes = Offset{1024} * 1024 * 1024;

[[nodiscard]] inline bool covers(QByteArrayView data, Offset at, Offset size) {
    return at >= 0 && size >= 0 && at <= data.size() && size <= data.size() - at;
}

template <typename T>
concept CtsInteger =
    std::same_as<T, quint8> || std::same_as<T, qint32> || std::same_as<T, quint32> ||
    std::same_as<T, qint64> || std::same_as<T, quint64>;
static_assert(!CtsInteger<bool> && !CtsInteger<float>);

template <CtsInteger T>
[[nodiscard]] inline T read(QByteArrayView data, Offset at, T fallback = {}) {
    if (!covers(data, at, sizeof(T)))
        return fallback;
    return qFromLittleEndian<T>(data.sliced(at).data());
}

[[nodiscard]] inline std::string_view stringOf(QByteArrayView view) {
    if (view.isEmpty() || view.size() > kMaxIdentifierBytes)
        return {};
    return {view.data(), static_cast<std::size_t>(view.size())};
}

[[nodiscard]] inline QString error(QStringView message) {
    return QStringLiteral("Stock UI: %1").arg(message);
}

struct ClientDatabase {
    enum class Kind : std::uint8_t { Local, Main, Localized, Data, Object, Nested };
    struct Fix {
        // The aligned address leaves its low bits free for the relocation kind.
        static constexpr std::uint32_t kindMask = kWordBytes - 1;
        std::uint32_t key;
        std::int32_t value;

        [[nodiscard]] Kind kind() const { return static_cast<Kind>(key & kindMask); }
        [[nodiscard]] std::uint32_t offset() const { return key & ~kindMask; }
    };

    quint64 schema{};
    quint32 build{};
    QFile file;
    QByteArrayView data;
    std::vector<std::string_view> types;
    std::vector<std::string> packs;
    std::vector<Fix> fixes;
    std::map<std::string_view, std::vector<Offset>> objects;
    std::vector<std::uint32_t> files;
    std::vector<std::uint32_t> boundaries;

    [[nodiscard]] std::expected<void, QString> parse();
    [[nodiscard]] std::span<const Offset> instances(std::string_view tag) const;
    [[nodiscard]] Offset extent(Offset at) const;
    [[nodiscard]] std::optional<Fix> fix(Offset offset) const;
    [[nodiscard]] std::string_view type(Offset offset) const;
    [[nodiscard]] Offset ref(Offset field) const;
    [[nodiscard]] QByteArrayView bytes(Offset field) const;
    [[nodiscard]] std::string string(Offset field) const {
        return std::string(stringOf(bytes(field)));
    }
    [[nodiscard]] std::vector<Offset> records(Offset field, Offset stride) const;
};

[[nodiscard]] std::expected<QByteArray, QString>
inflateDatabase(const PakArchive& pak, const PakArchive::Entry& entry, const fs::path& target);

} // namespace aoui::io::client
