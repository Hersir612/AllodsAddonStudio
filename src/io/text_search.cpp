#include "io/text_search.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <QByteArray>
#include <QChar>
#include <QFile>
#include <QRegularExpression>
#include <QRegularExpressionMatch>
#include <QRegularExpressionMatchIterator>
#include <QSaveFile>
#include <QStringList>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/lua_text.h"
#include "io/text_file.h"

namespace aoui::io::search {

namespace {

// The addon's own idea of an identifier character — the one find-usages has
// always used, kept identical so "whole words" means the same thing in the
// dock, in the find bar and in Edit ▸ Find Usages.
[[nodiscard]] bool wordChar(QChar c) {
    return c.isLetterOrNumber() || c == QChar(u'_');
}

// A file read for replacing: the text plus everything needed to write it back
// as the same kind of file it was.
struct LoadedFile {
    QString text;
    FileKind kind = FileKind::Xdb;
    LuaEncoding luaEncoding = LuaEncoding::Utf8;
    ByteOrderMark bom = ByteOrderMark::Absent;
    TextEncoding txtEncoding = TextEncoding::Utf8;
    bool ok = false;
};

[[nodiscard]] LoadedFile loadFile(const fs::path& path) {
    const std::optional<FileKind> kind = fileKindOf(path);
    if (!kind)
        return {};
    LoadedFile out;
    out.kind = *kind;
    switch (*kind) {
    case FileKind::Lua: {
        const LuaText lua = readLuaText(path);
        if (!lua.ok)
            return {};
        out.text = lua.text;
        out.luaEncoding = lua.encoding;
        out.bom = lua.bom;
        break;
    }
    case FileKind::Txt: {
        const TextContent txt = readTextFile(path);
        if (!txt.ok)
            return {};
        out.text = txt.text;
        out.txtEncoding = txt.encoding;
        break;
    }
    case FileKind::Xdb: {
        QFile f(toQString(path));
        if (!f.open(QIODevice::ReadOnly))
            return {};
        out.text = QString::fromUtf8(f.readAll()); // XDB is XML, always UTF-8
        break;
    }
    }
    out.ok = true;
    return out;
}

// Write `text` back as the same kind of file `file` was read as. Atomic in
// every branch: a crash mid-write must not leave a truncated script or
// descriptor behind.
[[nodiscard]] bool storeFile(const fs::path& path, const LoadedFile& file, const QString& text) {
    switch (file.kind) {
    case FileKind::Lua: {
        // Verbatim: `text` came out of readLuaText and still carries the file's
        // own line endings — converting them again would double every CR.
        const std::optional<QByteArray> bytes =
            encodeLuaText(text, file.luaEncoding, EndingConversion::Verbatim, file.bom);
        return bytes && writeLuaBytes(path, *bytes);
    }
    case FileKind::Txt:
        return writeTextFile(path, text, file.txtEncoding);
    case FileKind::Xdb: {
        QSaveFile f(toQString(path));
        if (!f.open(QIODevice::WriteOnly))
            return false;
        const QByteArray bytes = text.toUtf8();
        return f.write(bytes) == bytes.size() && f.commit();
    }
    }
    return false;
}

// The query compiled once per search rather than once per line.
struct Prepared {
    MatchKind kind = MatchKind::Substring;
    QString needle;
    Qt::CaseSensitivity caseSensitivity = Qt::CaseInsensitive;
    QRegularExpression regex;
};

[[nodiscard]] std::expected<Prepared, QString> prepare(const Query& query) {
    Prepared out;
    out.kind = query.kind;
    out.needle = query.pattern;
    out.caseSensitivity = query.caseSensitivity == CaseSensitivity::Sensitive
                              ? Qt::CaseSensitive
                              : Qt::CaseInsensitive;
    if (query.kind != MatchKind::Regex)
        return out;
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    if (query.caseSensitivity == CaseSensitivity::Insensitive)
        options |= QRegularExpression::CaseInsensitiveOption;
    out.regex = QRegularExpression(query.pattern, options);
    if (!out.regex.isValid()) // a broken pattern is not "no results"
        return std::unexpected(out.regex.errorString());
    return out;
}

// Expand \1..\9 (and \\ for a literal backslash) in a regex replacement against
// the groups the hit actually captured. Qt has no public expander for a
// replacement string outside QString::replace, and doing it here keeps the
// replacement honest: a group that did not participate expands to nothing,
// not to the literal "\2".
[[nodiscard]] QString expandCaptures(const QString& replacement,
                                     const QRegularExpressionMatch& match) {
    QString out;
    out.reserve(replacement.size());
    for (qsizetype i = 0; i < replacement.size(); ++i) {
        const QChar c = replacement.at(i);
        if (c != QChar(u'\\') || i + 1 >= replacement.size()) {
            out.append(c);
            continue;
        }
        const QChar next = replacement.at(i + 1);
        if (next == QChar(u'\\')) {
            out.append(next);
            ++i;
            continue;
        }
        if (next.isDigit()) {
            out.append(match.captured(next.digitValue()));
            ++i;
            continue;
        }
        out.append(c); // a backslash before anything else stays literal
    }
    return out;
}

// One occurrence inside a line, with the text that replaces it already worked
// out (capture groups can only be expanded where the match still exists).
struct LineHit {
    int column = 0;
    int length = 0;
    QString replacement;
};

// Occurrences of the prepared query in one line. `replacement` may be null when
// the caller only wants positions.
[[nodiscard]] std::vector<LineHit> hitsInLine(const QString& line, const Prepared& prepared,
                                              const QString* replacement) {
    std::vector<LineHit> hits;
    if (prepared.kind == MatchKind::Regex) {
        QRegularExpressionMatchIterator it = prepared.regex.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0) // an empty match has nothing to show or replace
                continue;
            hits.push_back({.column = static_cast<int>(m.capturedStart()),
                            .length = static_cast<int>(m.capturedLength()),
                            .replacement = replacement == nullptr
                                               ? QString()
                                               : expandCaptures(*replacement, m)});
        }
        return hits;
    }
    const QString& needle = prepared.needle;
    for (qsizetype i = line.indexOf(needle, 0, prepared.caseSensitivity); i >= 0;
         i = line.indexOf(needle, i + 1, prepared.caseSensitivity)) {
        if (prepared.kind == MatchKind::WholeWords) {
            const bool joinedLeft = i > 0 && wordChar(line.at(i - 1));
            const bool joinedRight =
                i + needle.size() < line.size() && wordChar(line.at(i + needle.size()));
            if (joinedLeft || joinedRight)
                continue;
        }
        hits.push_back({.column = static_cast<int>(i),
                        .length = static_cast<int>(needle.size()),
                        .replacement = replacement == nullptr ? QString() : *replacement});
    }
    return hits;
}

[[nodiscard]] std::vector<Match> matchesInText(const QString& text, const Prepared& prepared,
                                               const fs::path& file, const QString& relative) {
    std::vector<Match> out;
    int lineNo = 1;
    for (const QString& line : text.split(QChar(u'\n'))) {
        // A line whose offsets do not fit an int is skipped, not truncated:
        // a wrong column would put a replacement in the wrong place.
        if (line.size() > kLongestAddressableLine) {
            ++lineNo;
            continue;
        }
        for (const LineHit& hit : hitsInLine(line, prepared, nullptr))
            out.push_back({.file = file,
                           .relative = relative,
                           .line = lineNo,
                           .column = hit.column,
                           .length = hit.length,
                           .context = line.trimmed()});
        ++lineNo;
    }
    return out;
}

[[nodiscard]] QString relativeTo(const fs::path& file, const fs::path& root) {
    return QString::fromStdString(pathToUtf8Generic(file.lexically_relative(root)));
}

} // namespace

std::optional<FileKind> fileKindOf(const fs::path& path) {
    if (hasExtension(path, ".lua"))
        return FileKind::Lua;
    if (hasExtension(path, ".xdb"))
        return FileKind::Xdb;
    if (hasExtension(path, ".txt"))
        return FileKind::Txt;
    return std::nullopt;
}

std::optional<QString> readAsText(const fs::path& path) {
    const LoadedFile file = loadFile(path);
    if (!file.ok)
        return std::nullopt;
    return file.text;
}

bool maskAdmits(const QString& relative, const QString& mask) {
    const QString trimmedMask = mask.trimmed();
    if (trimmedMask.isEmpty())
        return true;
    const QString name = relative.section(QChar(u'/'), -1);
    for (const QString& part : trimmedMask.split(QChar(u';'), Qt::SkipEmptyParts)) {
        const QString glob = part.trimmed();
        if (glob.isEmpty())
            continue;
        // A glob naming no directory is about the file name; one that does is
        // matched against the whole addon-relative path.
        const QString subject = glob.contains(QChar(u'/')) ? relative : name;
        if (QRegularExpression::fromWildcard(glob, Qt::CaseInsensitive)
                .match(subject)
                .hasMatch())
            return true;
    }
    return false;
}

std::vector<fs::path> searchableFiles(const fs::path& root, const Query& query) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        const fs::path& path = it->path();
        // Editor sidecars and hidden directories are not the addon's text (the
        // locator's file filter skips them for the same reason).
        if (const std::string name = path.filename().string();
            !name.empty() && name.front() == '.') {
            if (it->is_directory(ec))
                it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || !fileKindOf(path))
            continue;
        if (!maskAdmits(relativeTo(path, root), query.fileMask))
            continue;
        out.push_back(path);
    }
    // Directory order is filesystem-dependent; the result list is not.
    std::ranges::sort(out);
    return out;
}

std::expected<std::vector<Match>, QString> findInText(const QString& text, const Query& query) {
    if (query.pattern.isEmpty())
        return std::vector<Match>{};
    const std::expected<Prepared, QString> prepared = prepare(query);
    if (!prepared)
        return std::unexpected(prepared.error());
    return matchesInText(text, *prepared, {}, {});
}

std::expected<std::vector<Match>, QString> findInFile(const fs::path& file, const fs::path& root,
                                                      const Query& query, const Hooks& hooks) {
    if (query.pattern.isEmpty())
        return std::vector<Match>{};
    const std::expected<Prepared, QString> prepared = prepare(query);
    if (!prepared)
        return std::unexpected(prepared.error());
    if (!fileKindOf(file))
        return std::vector<Match>{};
    std::optional<QString> text = hooks.buffer ? hooks.buffer(file) : std::nullopt;
    if (!text)
        text = readAsText(file);
    if (!text)
        return std::vector<Match>{};
    return matchesInText(*text, *prepared, file, relativeTo(file, root));
}

std::expected<std::vector<Match>, QString> findInAddon(const fs::path& root, const Query& query,
                                                       const Hooks& hooks) {
    if (query.pattern.isEmpty())
        return std::vector<Match>{};
    const std::expected<Prepared, QString> prepared = prepare(query);
    if (!prepared)
        return std::unexpected(prepared.error());

    const std::vector<fs::path> files = searchableFiles(root, query);
    std::vector<Match> out;
    // The progress hook counts in int because that is what a progress bar
    // takes; an addon with more files than that does not exist, and clamping
    // keeps the count honest rather than negative if one ever did.
    const int total = static_cast<int>(
        std::min<std::size_t>(files.size(), std::numeric_limits<int>::max()));
    int done = 0;
    for (const fs::path& file : files) {
        if (base::canceled())
            break;
        if (!hooks.progress && base::currentJob())
            base::progress(toQString(file.filename()), done, total);
        // An unsaved buffer is what the user sees; the disk copy is not.
        std::optional<QString> text = hooks.buffer ? hooks.buffer(file) : std::nullopt;
        if (!text)
            text = readAsText(file);
        if (text) {
            std::vector<Match> hits = matchesInText(*text, *prepared, file, relativeTo(file, root));
            out.insert(out.end(), std::make_move_iterator(hits.begin()),
                       std::make_move_iterator(hits.end()));
        }
        if (done < total)
            ++done;
        // Cancelling keeps what was found so far: a partial answer is more use
        // than none, and the caller knows it asked to stop.
        if (hooks.progress && hooks.progress(done, total) == Progress::Cancel)
            break;
    }
    return out;
}

std::expected<ReplaceResult, QString> applyReplacements(std::span<const Match> matches,
                                                        const QString& replacement,
                                                        const Query& query) {
    const std::expected<Prepared, QString> prepared = prepare(query);
    if (!prepared)
        return std::unexpected(prepared.error());

    // Group by file, and by line within it: one read and one write per file,
    // and the offsets inside a line stay valid because they are applied from
    // the right edge leftwards.
    std::map<fs::path, std::vector<const Match*>> byFile;
    for (const Match& m : matches)
        byFile[m.file].push_back(&m);

    ReplaceResult result;
    for (auto& [path, hits] : byFile) {
        const LoadedFile file = loadFile(path);
        if (!file.ok) {
            ++result.failed;
            continue;
        }
        QStringList lines = file.text.split(QChar(u'\n'));
        std::ranges::sort(hits, [](const Match* a, const Match* b) {
            return a->line != b->line ? a->line < b->line : a->column > b->column;
        });
        int replaced = 0;
        for (const Match* hit : hits) {
            const int index = hit->line - 1;
            if (index < 0 || index >= lines.size()) {
                ++result.stale; // the file lost lines since the search
                continue;
            }
            // Re-find in the CURRENT line: the file may have changed since the
            // search, and applying an old offset would edit the wrong text.
            if (lines.at(index).size() > kLongestAddressableLine) {
                ++result.stale; // the line grew past what an offset can name
                continue;
            }
            const std::vector<LineHit> present =
                hitsInLine(lines.at(index), *prepared, &replacement);
            const auto it = std::ranges::find_if(present, [hit](const LineHit& h) {
                return h.column == hit->column && h.length == hit->length;
            });
            if (it == present.end()) {
                ++result.stale;
                continue;
            }
            // at() + replace(): QList::operator[] is the unchecked door, and
            // the index came from a Match, not from this file's current shape.
            QString line = lines.at(index);
            line.replace(it->column, it->length, it->replacement);
            lines.replace(index, line);
            ++replaced;
        }
        if (replaced == 0)
            continue;
        if (!storeFile(path, file, lines.join(QChar(u'\n')))) {
            ++result.failed;
            continue;
        }
        ++result.files;
        result.replacements += replaced;
    }
    return result;
}

std::expected<std::vector<QString>, QString> replacementsFor(const QString& text,
                                                             std::span<const Match> matches,
                                                             const QString& replacement,
                                                             const Query& query) {
    const std::expected<Prepared, QString> prepared = prepare(query);
    if (!prepared)
        return std::unexpected(prepared.error());

    std::vector<QString> out;
    out.reserve(matches.size());
    if (prepared->kind != MatchKind::Regex) {
        // Nothing to expand: every other kind replaces with the text as typed.
        out.assign(matches.size(), replacement);
        return out;
    }

    const QStringList lines = text.split(QChar(u'\n'));
    // One line carries several hits far more often than several lines carry
    // one, so the line the last hit came from is worth keeping.
    int cachedLine = 0;
    std::vector<LineHit> cached;
    for (const Match& match : matches) {
        const int index = match.line - 1;
        if (index < 0 || index >= lines.size() ||
            lines.at(index).size() > kLongestAddressableLine) {
            out.push_back(replacement); // no line to expand against
            continue;
        }
        if (match.line != cachedLine) {
            cached = hitsInLine(lines.at(index), *prepared, &replacement);
            cachedLine = match.line;
        }
        const auto it = std::ranges::find_if(cached, [&match](const LineHit& h) {
            return h.column == match.column && h.length == match.length;
        });
        // A hit that is no longer where it was found expands to the replacement
        // as typed. In a live buffer that cannot happen -- the bar re-finds on
        // every change -- and a caller that lets its text drift gets the same
        // literal text it got before this function existed.
        out.push_back(it == cached.end() ? replacement : it->replacement);
    }
    return out;
}

} // namespace aoui::io::search
