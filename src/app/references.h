#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QChar>
#include <QFile>
#include <QSaveFile>
#include <QSet>
#include <QString>

#include "app/addon_path.h"
#include "app/path_util.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/text_search.h"

// Cross-file reference search plus the script side of a widget rename. Widgets
// are wired to Lua by NAME STRINGS (GetChildChecked(parent, "Name")), so
// find-usages / rename must scan text, not the object graph: word-boundary
// matches across the addon's .lua / .xdb / .txt files, and — for a rename —
// replacements inside Lua string literals only, so identifiers and substrings
// of longer names never change.
namespace aoui::app::refs {

namespace fs = std::filesystem;

struct Usage {
    fs::path file;    // absolute
    QString relative; // display path, relative to the addon root
    int line = 1;     // 1-based
    QString context;  // the matching line, trimmed
};

struct ScriptRename {
    int files = 0;        // .lua files that would change / changed
    int replacements = 0; // quoted-literal replacements across them
};

struct ScriptChange {
    QByteArray before{};
    QByteArray after{};
};
struct RenamePreview {
    std::map<fs::path, ScriptChange> changes{};
    QString error{};
};

enum class RenameMode : std::uint8_t { DryRun, Apply };
enum class CaseMode : std::uint8_t { Exact, Preserve }; // Preserve adapts the replacement's case

namespace detail {

[[nodiscard]] inline bool wordChar(QChar c) {
    return c.isLetterOrNumber() || c == QChar(u'_');
}

// Whether `line` holds `name` with no identifier character on either side.
[[nodiscard]] inline bool containsWord(const QString& line, const QString& name) {
    for (qsizetype i = line.indexOf(name); i >= 0; i = line.indexOf(name, i + 1)) {
        const bool joinedLeft = i > 0 && wordChar(line.at(i - 1));
        const bool joinedRight =
            i + name.size() < line.size() && wordChar(line.at(i + name.size()));
        if (!joinedLeft && !joinedRight)
            return true;
    }
    return false;
}

[[nodiscard]] inline bool byteWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_';
}

// Replace word-boundary occurrences of `oldB` inside the single/double-quoted
// string literals of Lua source `src` (bytes; the client reads .lua as ANSI,
// and ASCII names byte-match under any ANSI code page). Line comments are
// copied verbatim. Returns the replacement count; `src` is rewritten only when
// it is non-zero.
// Adapt `replacement` to the case pattern of the matched `found` bytes
// (ASCII): ALLUPPER / alllower / First-upper; anything else keeps the
// replacement's own spelling. Qt Creator's preserve-case rule.
[[nodiscard]] inline QByteArray matchCase(const QByteArray& found,
                                          const QByteArray& replacement) {
    const auto isLower = [](const QByteArray& b) {
        for (const char c : b)
            if (c >= 'A' && c <= 'Z')
                return false;
        return true;
    };
    const auto isUpper = [](const QByteArray& b) {
        for (const char c : b)
            if (c >= 'a' && c <= 'z')
                return false;
        return true;
    };
    if (isUpper(found) && !isLower(found))
        return replacement.toUpper();
    if (isLower(found) && !isUpper(found))
        return replacement.toLower();
    if (!found.isEmpty() && found.front() >= 'A' && found.front() <= 'Z') {
        QByteArray r = replacement;
        if (!r.isEmpty() && r.front() >= 'a' && r.front() <= 'z')
            r.front() = static_cast<char>(r.front() - 'a' + 'A');
        return r;
    }
    return replacement;
}

[[nodiscard]] inline int replaceInLuaLiterals(QByteArray& src, const QByteArray& oldB,
                                              const QByteArray& newB,
                                              const QSet<int>* allowedLines = nullptr,
                                              CaseMode caseMode = CaseMode::Exact) {
    const auto sameByte = [caseMode](char a, char b) {
        if (a == b)
            return true;
        if (caseMode != CaseMode::Preserve)
            return false;
        const auto lower = [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        };
        return lower(a) == lower(b);
    };
    const auto matchesAt = [&](qsizetype i) {
        if (i + oldB.size() > src.size())
            return false;
        for (qsizetype k = 0; k < oldB.size(); ++k)
            if (!sameByte(src.at(i + k), oldB.at(k)))
                return false;
        return true;
    };
    QByteArray out;
    out.reserve(src.size());
    int count = 0;
    int line = 1; // 1-based, for the Usages dock's per-line checkboxes
    char quote = 0; // the open literal's quote character, 0 = outside
    bool escaped = false;
    for (qsizetype i = 0; i < src.size(); ++i) {
        const char c = src.at(i);
        if (c == '\n')
            ++line;
        if (quote != 0) {
            if (escaped) {
                escaped = false;
                out += c;
                continue;
            }
            if (c == '\\') {
                escaped = true;
                out += c;
                continue;
            }
            if (c == quote) {
                quote = 0;
                out += c;
                continue;
            }
            if (sameByte(c, oldB.at(0)) && matchesAt(i)) {
                // out's last byte is the literal's previous character (at least
                // the opening quote), so the left boundary reads off `out`.
                const char prev = out.back();
                const qsizetype after = i + oldB.size();
                const char next = after < src.size() ? src.at(after) : '\0';
                if (!byteWordChar(prev) && !byteWordChar(next) &&
                    (allowedLines == nullptr || allowedLines->contains(line))) {
                    out += caseMode == CaseMode::Preserve
                               ? matchCase(src.mid(i, oldB.size()), newB)
                               : newB;
                    i = after - 1;
                    ++count;
                    continue;
                }
            }
            out += c;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            out += c;
            continue;
        }
        if (c == '-' && i + 1 < src.size() && src.at(i + 1) == '-') {
            // A line comment: copy to end-of-line verbatim (a quote inside it
            // must not open a literal).
            const qsizetype eol = src.indexOf('\n', i);
            if (eol < 0) {
                out += src.sliced(i);
                i = src.size();
                break;
            }
            out += src.sliced(i, eol - i);
            i = eol - 1; // the loop increment lands on the newline
            continue;
        }
        out += c;
    }
    if (count > 0)
        src = std::move(out);
    return count;
}

} // namespace detail

// Word-boundary occurrences of `name` across the addon's .lua / .xdb / .txt
// files, one Usage per matching LINE (a line naming the widget twice is one
// place to look at, and the dock's checkbox is per line).
//
// The scan itself is io::search's: it decodes each file kind the way that kind
// is actually written, which is how a name sitting next to Cyrillic in a cp1251
// script is found at all.
[[nodiscard]] inline std::vector<Usage> findUsages(const fs::path& addonRoot,
                                                   const QString& name) {
    std::vector<Usage> out;
    if (name.isEmpty())
        return out;
    const std::expected<std::vector<io::search::Match>, QString> hits = io::search::findInAddon(
        addonRoot, {.pattern = name,
                    .kind = io::search::MatchKind::WholeWords,
                    .caseSensitivity = io::search::CaseSensitivity::Sensitive,
                    .fileMask = {}}); // every searchable kind

    if (!hits) // only a regex query can fail, and this one is not one
        return out;
    for (const io::search::Match& m : *hits) {
        if (!out.empty() && out.back().file == m.file && out.back().line == m.line)
            continue;
        out.push_back({.file = m.file,
                       .relative = m.relative,
                       .line = m.line,
                       .context = m.context});
    }
    return out;
}

// Rename `oldName` -> `newName` inside the string literals of every .lua under
// the addon. With dryRun the files stay untouched and the result is the count
// a real run would apply — the rename dialog's preview.
[[nodiscard]] inline ScriptRename renameInScripts(const fs::path& addonRoot, const QString& oldName,
                                                  const QString& newName, RenameMode mode,
                                                  RenamePreview* staged = nullptr) {
    ScriptRename r;
    const QByteArray oldB = oldName.toUtf8();
    const QByteArray newB = newName.toUtf8();
    if (oldB.isEmpty() || oldB == newB)
        return r;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end; it.increment(ec)) {
        if (ec || base::canceled())
            break;
        if (staged && it->is_directory(ec) &&
            io::pathToUtf8(it->path().filename()).starts_with(".aoui-work-")) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || !hasExtension(it->path(), ".lua"))
            continue;
        if (staged && !withinAddon(it->path(), addonRoot)) {
            staged->error = io::toQString(it->path());
            return {};
        }
        QByteArray src;
        {
            QFile f(io::toQString(it->path()));
            if (!f.open(QIODevice::ReadOnly)) {
                if (staged) {
                    staged->error = f.errorString();
                    return {};
                }
                continue;
            }
            src = f.readAll();
            if (f.error() != QFileDevice::NoError) {
                if (staged) {
                    staged->error = f.errorString();
                    return {};
                }
                continue;
            }
        }
        const QByteArray before = staged ? src : QByteArray{};
        const int n = detail::replaceInLuaLiterals(src, oldB, newB);
        if (n == 0)
            continue;
        r.replacements += n;
        ++r.files;
        if (staged) {
            staged->changes.emplace(it->path(),
                                    ScriptChange{.before = before, .after = std::move(src)});
            continue;
        }
        if (mode == RenameMode::DryRun)
            continue;
        // Atomic replace: a crash mid-write must never leave a truncated .lua.
        QSaveFile w(io::toQString(it->path()));
        if (!w.open(QIODevice::WriteOnly) || w.write(src) != src.size() || !w.commit()) {
            --r.files; // unwritable: report only what actually changed
            r.replacements -= n;
        }
    }
    if (ec && staged)
        staged->error = QString::fromStdString(ec.message());
    return r;
}

// The Usages dock's partial replace: change literals only on the CHECKED
// 1-based lines of each listed .lua (word-boundary, string-literals-only —
// the same rules as renameInScripts).
[[nodiscard]] inline ScriptRename
renameAtLines(const std::vector<std::pair<fs::path, QSet<int>>>& targets,
              const QString& oldName, const QString& newName) {
    ScriptRename r;
    const QByteArray oldB = oldName.toUtf8();
    const QByteArray newB = newName.toUtf8();
    if (oldB.isEmpty() || oldB == newB)
        return r;
    for (const auto& [file, lines] : targets) {
        if (lines.isEmpty() || !hasExtension(file, ".lua"))
            continue;
        QByteArray src;
        {
            QFile f(io::toQString(file));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            src = f.readAll();
        }
        const int n =
            detail::replaceInLuaLiterals(src, oldB, newB, &lines, CaseMode::Preserve);
        if (n == 0)
            continue;
        QSaveFile w(io::toQString(file)); // atomic: no truncated .lua on a crash
        if (w.open(QIODevice::WriteOnly) && w.write(src) == src.size() && w.commit()) {
            ++r.files;
            r.replacements += n;
        }
    }
    return r;
}

} // namespace aoui::app::refs
