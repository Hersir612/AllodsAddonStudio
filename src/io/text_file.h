#pragma once

#include <cstdint>
#include <filesystem>

#include <QByteArray>
#include <QFile>
#include <QSaveFile>
#include <QString>
#include <QStringDecoder>
#include <QStringEncoder>

#include "base/fs_util.h"

// Reading/writing the localized .txt / format files with their original
// encoding preserved -- the Allods convention is UTF-16 LE with a BOM, but some
// files are big-endian or plain UTF-8. Shared by the text editor dock and the
// localization matrix so both round-trip encodings identically.
namespace aoui::io {

enum class TextEncoding : std::uint8_t { Utf8, Utf16LE, Utf16BE };

struct TextContent {
    QString text;
    TextEncoding encoding = TextEncoding::Utf8;
    bool ok = false;
};

[[nodiscard]] inline TextEncoding detectEncoding(const QByteArray& raw) {
    // The BOM is a two-byte prefix, so ask for it as one: startsWith carries
    // the short-file case itself and leaves no index to get wrong.
    if (raw.startsWith(QByteArrayView("\xFF\xFE", 2)))
        return TextEncoding::Utf16LE;
    if (raw.startsWith(QByteArrayView("\xFE\xFF", 2)))
        return TextEncoding::Utf16BE;
    return TextEncoding::Utf8;
}

[[nodiscard]] inline TextContent readTextFile(const std::filesystem::path& path) {
    QFile f(toQString(path));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray raw = f.readAll();
    const TextEncoding enc = detectEncoding(raw);
    QStringDecoder decode(enc == TextEncoding::Utf16LE   ? QStringDecoder::Utf16LE
                          : enc == TextEncoding::Utf16BE ? QStringDecoder::Utf16BE
                                                         : QStringDecoder::Utf8);
    QString text = decode(raw);
    if (text.startsWith(QChar(0xFEFF))) // drop a decoded BOM; writeTextFile re-adds it
        text.remove(0, 1);
    return {.text = text, .encoding = enc, .ok = true};
}

// Atomic: a crash mid-write must not leave a half-encoded UTF-16 file behind
// (the global search rewrites these files too, in batches).
[[nodiscard]] inline bool writeTextFile(const std::filesystem::path& path, const QString& text,
                                        TextEncoding enc) {
    QSaveFile f(toQString(path));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (enc == TextEncoding::Utf16LE) {
        f.write("\xFF\xFE", 2); // BOM
        // reinterpret_cast: canonical QString UTF-16 byte access for
        // QIODevice::write (см. docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        f.write(reinterpret_cast<const char*>(text.utf16()),
                static_cast<qint64>(text.size()) * 2);
    } else if (enc == TextEncoding::Utf16BE) {
        QStringEncoder encode(QStringEncoder::Utf16BE, QStringConverter::Flag::WriteBom);
        f.write(encode(text));
    } else {
        f.write(text.toUtf8());
    }
    return f.commit(); // nothing reaches the file until this succeeds
}

} // namespace aoui::io
