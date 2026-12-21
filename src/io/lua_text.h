#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <utility>

#include <QByteArray>
#include <QByteArrayView>
#include <QFile>
#include <QSaveFile>
#include <QString>
#include <QStringConverter>
#include <QStringDecoder>
#include <QStringView>

#include "base/fs_util.h"
#include "io/cp1251.h"

// Reading/writing the addon's .lua sources with everything the file already
// decided preserved: its encoding, its line endings and its BOM. The game reads
// scripts as cp1251 (ANSI), but many are plain UTF-8, so the encoding is
// detected rather than assumed -- a file authored in the Russian client decodes
// to mojibake under UTF-8, and one authored in UTF-8 does the same under cp1251.
//
// This lives here, and not in the script editor that first needed it, because a
// SECOND copy of these rules is a second chance to disagree: the editor writes
// the file, the global search rewrites the same file, and a text found under one
// set of rules must be replaceable under the other.
namespace aoui::io {

enum class LuaEncoding : std::uint8_t { Utf8, Cp1251 };
enum class LineEndings : std::uint8_t { Lf, Crlf };
enum class ByteOrderMark : std::uint8_t { Absent, Present };

// What a save does to the text's newlines. `Verbatim` writes them as they are --
// which is what a caller that edited the STRING readLuaText returned wants,
// since that string still carries the file's own \r\n. `ToCrlf` is for a caller
// whose text went through a widget that normalized them away (QPlainTextEdit
// hands back '\n' whatever it was given); converting a verbatim text would
// double every carriage return.
enum class EndingConversion : std::uint8_t { Verbatim, ToCrlf };

inline constexpr QByteArrayView kUtf8Bom("\xEF\xBB\xBF", 3);

struct LuaDecoded {
    QString text;
    LuaEncoding encoding = LuaEncoding::Utf8;
};

// A .lua as the editor sees it: the decoded text plus the three facts a save
// has to put back. `raw` is the file's bytes with the BOM already stripped, so
// a caller switching the encoding by hand can re-decode without re-reading.
struct LuaText {
    QString text;
    QByteArray raw;
    LuaEncoding encoding = LuaEncoding::Utf8;
    LineEndings endings = LineEndings::Lf;
    ByteOrderMark bom = ByteOrderMark::Absent;
    bool ok = false;
};

// Valid UTF-8 stays UTF-8; anything else is cp1251 (the game's ANSI). Decoding
// happens once: the UTF-8 attempt is also the detection.
[[nodiscard]] inline LuaDecoded decodeLuaBytes(QByteArrayView raw) {
    QStringDecoder utf8(QStringConverter::Utf8, QStringConverter::Flag::Stateless);
    QString text = utf8(raw);
    if (!utf8.hasError())
        return {.text = std::move(text), .encoding = LuaEncoding::Utf8};
    return {.text = decodeCp1251(raw), .encoding = LuaEncoding::Cp1251};
}

// Decode under an encoding the caller picked (the editor's toolbar switch).
[[nodiscard]] inline QString decodeLuaBytesAs(QByteArrayView raw, LuaEncoding enc) {
    return enc == LuaEncoding::Utf8 ? QString::fromUtf8(raw) : decodeCp1251(raw);
}

[[nodiscard]] inline LuaText readLuaText(const std::filesystem::path& path) {
    QFile f(toQString(path));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QByteArray raw = f.readAll();
    LuaText out;
    out.bom = raw.startsWith(kUtf8Bom) ? ByteOrderMark::Present : ByteOrderMark::Absent;
    if (out.bom == ByteOrderMark::Present)
        raw.remove(0, kUtf8Bom.size());
    out.endings = raw.contains("\r\n") ? LineEndings::Crlf : LineEndings::Lf;
    LuaDecoded decoded = decodeLuaBytes(raw);
    out.text = std::move(decoded.text);
    out.encoding = decoded.encoding;
    out.raw = std::move(raw);
    out.ok = true;
    return out;
}

// The bytes `text` becomes under those three facts. Nullopt when the text holds
// a character cp1251 has no byte for -- the caller then refuses to save instead
// of writing a file the game would read as something else.
[[nodiscard]] inline std::optional<QByteArray> encodeLuaText(QStringView text, LuaEncoding enc,
                                                             EndingConversion endings,
                                                             ByteOrderMark bom) {
    QString body = text.toString();
    if (endings == EndingConversion::ToCrlf)
        body.replace(QLatin1Char('\n'), QLatin1String("\r\n"));
    QByteArray out;
    if (enc == LuaEncoding::Utf8) {
        out = body.toUtf8();
    } else if (const std::optional<QByteArray> encoded = encodeCp1251(body)) {
        out = *encoded;
    } else {
        return std::nullopt;
    }
    if (bom == ByteOrderMark::Present && enc == LuaEncoding::Utf8) // a BOM is a UTF-8 thing
        out.prepend(kUtf8Bom);
    return out;
}

// Atomic write: a crash mid-write must never leave a truncated .lua.
[[nodiscard]] inline bool writeLuaBytes(const std::filesystem::path& path, QByteArrayView bytes) {
    QSaveFile f(toQString(path));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(bytes.data(), bytes.size()) == bytes.size() && f.commit();
}

} // namespace aoui::io
