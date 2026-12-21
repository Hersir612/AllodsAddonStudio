#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>

#include <QByteArray>
#include <QChar>
#include <QString>

// Windows-1251 (Cyrillic ANSI) codec. QStringConverter only ships UTF-8/16/32 +
// Latin-1, but the game reads .lua sources as cp1251, so a file authored in the
// Russian client decodes to mojibake under both UTF-8 and Latin-1. This is the
// minimal table-driven codec the script editor uses for its "Windows-1251" mode.
namespace aoui::io {

// Unicode code point for each high byte 0x80..0xFF (low half is ASCII-identity).
// 0x98 is the single unassigned byte in cp1251 -> U+FFFD on decode.
inline constexpr std::array<char16_t, 128> kCp1251High = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, // 80-87
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F, // 88-8F
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, // 90-97
    0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, // 98-9F
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, // A0-A7
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, // A8-AF
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, // B0-B7
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457, // B8-BF
    0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417, // C0-C7 А..З
    0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, // C8-CF И..П
    0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, // D0-D7 Р..Ч
    0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F, // D8-DF Ш..Я
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, // E0-E7 а..з
    0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F, // E8-EF и..п
    0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, // F0-F7 р..ч
    0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F, // F8-FF ш..я
};

// Code unit for one cp1251 byte. Total over every byte value there is, so no
// caller has to compute a table index of its own.
[[nodiscard]] inline constexpr char16_t cp1251ToUnicode(std::uint8_t b) {
    if (b < 0x80)
        return static_cast<char16_t>(b);
    // почему это безопасно: b >= 0x80 по ветке выше и b <= 0xFF по типу, значит
    // b - 0x80 лежит в [0, 128) — ровно размер kCp1251High; вывести индекс из
    // таблицы не может ни один байт файла, проверять в цикле нечего;
    // см. docs/guideline-exceptions.md#13.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index,cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return kCp1251High[b - 0x80];
}

[[nodiscard]] inline QString decodeCp1251(QByteArrayView raw) {
    QString out;
    out.reserve(raw.size());
    for (const char c : raw)
        out.append(QChar(cp1251ToUnicode(static_cast<std::uint8_t>(c))));
    return out;
}

// The cp1251 byte for one code unit, or nullopt when cp1251 has none.
[[nodiscard]] inline std::optional<char> unicodeToCp1251(char16_t u) {
    if (u < 0x80)
        return static_cast<char>(u);
    // U+FFFD is the decode result of the one unassigned byte (0x98), not a
    // character anybody may encode back, so it never matches.
    const auto hit = u == 0xFFFD ? kCp1251High.end() : std::ranges::find(kCp1251High, u);
    if (hit == kCp1251High.end())
        return std::nullopt;
    return static_cast<char>(0x80 + std::ranges::distance(kCp1251High.begin(), hit));
}

// Encode to cp1251. Returns nullopt if any character has no cp1251 byte (the
// caller then refuses to save, as the editor does for its other ANSI files).
[[nodiscard]] inline std::optional<QByteArray> encodeCp1251(QStringView text) {
    QByteArray out;
    out.reserve(text.size());
    for (const QChar qc : text) {
        const std::optional<char> byte = unicodeToCp1251(qc.unicode());
        if (!byte)
            return std::nullopt;
        out.append(*byte);
    }
    return out;
}

// Encode to cp1251, a character it has no byte for becoming '?' -- what the
// Windows ANSI conversion the client goes through does with one. For text a
// run hands a script, which cannot refuse the way a save can.
[[nodiscard]] inline QByteArray encodeCp1251Lossy(QStringView text) {
    QByteArray out;
    out.reserve(text.size());
    for (const QChar qc : text)
        out.append(unicodeToCp1251(qc.unicode()).value_or('?'));
    return out;
}

} // namespace aoui::io
