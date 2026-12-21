#pragma once

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#include <QByteArrayView>
#include <QFile>
#include <QString>

// Lives in src/base/, not src/io/: these are neutral filesystem/text helpers
// that model/, reflect/ and render/ all use, and while the file sat in io/ it
// was the single edge closing three dependency cycles (io <-> model, io <->
// reflect, io <-> render). The namespace stays aoui::io — renaming it would
// churn hundreds of call sites for no structural gain; the DIRECTORY is what
// declares the layer.
namespace aoui::io {

namespace fs = std::filesystem;

// ---- path <-> text conversions -------------------------------------------
//
// Every std::string path payload in the model (file / binaryFile / hrefs) is
// UTF-8 by convention, and QString is UTF-16. fs::path's narrow-string ctor
// and .string() go through the ANSI code page on Windows, NOT UTF-8 — feeding
// them UTF-8 mangles any non-ASCII (Cyrillic) path into mojibake or throws.
// ALL conversions must go through these four helpers (char8_t forces the
// UTF-8 codecvt on every platform; the char <-> char8_t reinterpret_casts are
// the sanctioned byte-type aliasing — см. docs/guideline-exceptions.md#14).

// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
[[nodiscard]] inline fs::path utf8ToPath(std::string_view utf8) {
    return fs::path{std::u8string_view{reinterpret_cast<const char8_t*>(utf8.data()),
                                       utf8.size()}};
}

[[nodiscard]] inline std::string pathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string{reinterpret_cast<const char*>(u8.data()), u8.size()};
}

// Forward slashes on every platform — the game-ready href form.
[[nodiscard]] inline std::string pathToUtf8Generic(const fs::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string{reinterpret_cast<const char*>(u8.data()), u8.size()};
}

[[nodiscard]] inline fs::path toPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return utf8ToPath(std::string_view{u8.constData(), static_cast<std::size_t>(u8.size())});
}

[[nodiscard]] inline QString toQString(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

[[nodiscard]] inline std::string lowerAscii(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Case-insensitive extension test: addons are Windows-authored, so .LUA / .XDB
// occur alongside the lowercase forms. `lowerExt` must be lowercase, dot
// included (e.g. ".lua"). Goes through pathToUtf8 rather than path::string():
// on Windows the latter transcodes through the ANSI locale and THROWS for a
// path it cannot represent, and addon paths carry Cyrillic.
[[nodiscard]] inline bool hasExtension(const fs::path& p, std::string_view lowerExt) {
    return lowerAscii(pathToUtf8(p.extension())) == lowerExt;
}

// If `p` doesn't exist but an entry with the same name modulo ASCII case
// does, return that (Windows-authored hrefs vs a case-sensitive FS). Hrefs
// can disagree in case at ANY component ("widgets/" vs "Widgets/"), so walk
// the path from the deepest existing ancestor and fix each missing component
// against a case-insensitive directory scan, one at a time.
[[nodiscard]] inline fs::path resolveCaseInsensitive(const fs::path& p) {
    std::error_code ec;
    if (fs::exists(p, ec))
        return p; // fast path: exact-case match on disk
    fs::path cur = p.root_path();
    for (const fs::path& comp : p.relative_path()) {
        fs::path next = cur / comp;
        if (!fs::exists(next, ec)) {
            const std::string want = lowerAscii(pathToUtf8(comp));
            bool found = false;
            for (const auto& entry :
                 fs::directory_iterator(cur.empty() ? fs::path{"."} : cur, ec))
                if (lowerAscii(pathToUtf8(entry.path().filename())) == want) {
                    next = cur / entry.path().filename();
                    found = true;
                    break;
                }
            if (!found)
                return p; // genuinely missing -- caller reports the failure
        }
        cur = std::move(next);
    }
    return cur;
}

// Write `data` to `path` (truncating, binary so line endings are preserved --
// XDB/game files are LF/no-BOM); false with `err` set when the file could not
// be opened or the bytes did not all reach it (the flush is what answers that:
// a short write lands in QFile's buffer and reports success).
// The one place the open/write/error-string dance lives, replacing the copies
// scattered across the texture / sound importers.
[[nodiscard]] inline bool writeBytes(const QString& path, QByteArrayView data, QString& err) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        err = QStringLiteral("cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    if (!data.isEmpty() && (f.write(data.data(), data.size()) != data.size() || !f.flush())) {
        err = QStringLiteral("short write to %1: %2").arg(path, f.errorString());
        return false;
    }
    return true;
}

// Write `text` as UTF-8 (binary, LF) to `path`; false with `err` set on failure.
[[nodiscard]] inline bool writeText(const QString& path, const QString& text, QString& err) {
    return writeBytes(path, text.toUtf8(), err);
}

} // namespace aoui::io
