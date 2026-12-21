#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <QString>

#include <expected>

// Text search and replace over the files of one addon: the machinery behind
// Edit ▸ Find in Files (the dock) and the script editor's find bar.
//
// Deliberately LINE-ORIENTED, like grep: a pattern never spans a newline, and
// every hit is reported with the line it sits on. That is what a result list
// can show and what a per-line checkbox can select; a match crossing lines
// could be neither.
//
// Encodings are the point of this living in io/: a .lua is cp1251 or UTF-8
// (io/lua_text.h decides which), a .txt is usually UTF-16 (io/text_file.h) and
// an .xdb is UTF-8. Searching the raw bytes would find Cyrillic in none of
// them, and replacing without re-encoding would corrupt two of the three.
namespace aoui::io::search {

namespace fs = std::filesystem;

enum class MatchKind : std::uint8_t { Substring, WholeWords, Regex };
enum class CaseSensitivity : std::uint8_t { Insensitive, Sensitive };

struct Query {
    QString pattern;
    MatchKind kind = MatchKind::Substring;
    CaseSensitivity caseSensitivity = CaseSensitivity::Insensitive;
    // ';'-separated wildcards ("*.lua;Scripts/*"). Empty = every searchable
    // kind. A pattern without a slash matches the file NAME, one with a slash
    // the path relative to the addon root.
    QString fileMask;
};

// One hit. `column` and `length` are in QChar units within the line, so the
// replace can address it without searching the line again by eye.
struct Match {
    fs::path file;
    QString relative; // display path, relative to the addon root
    int line = 1;     // 1-based
    int column = 0;   // 0-based
    int length = 0;
    QString context;  // the whole line, trimmed
};

// Offsets inside a line are reported as int, because that is what every
// consumer speaks (QTextBlock positions, tree columns). A line longer than
// this cannot be addressed that way, so it is skipped rather than truncated
// into a wrong offset -- no real script or descriptor has one.
inline constexpr qsizetype kLongestAddressableLine = qsizetype{16} * 1024 * 1024; // 16M characters

// Which kinds of file this addon offers to a text search, and how each one is
// decoded. An extension not listed here is not text as far as we know.
enum class FileKind : std::uint8_t { Lua, Xdb, Txt };
[[nodiscard]] std::optional<FileKind> fileKindOf(const fs::path& path);

// Read one file as text, under the rules of its kind. Nullopt = unreadable or
// not a searchable kind.
[[nodiscard]] std::optional<QString> readAsText(const fs::path& path);

// What a progress hook says back: a bare bool at the call site reads as
// neither "keep going" nor "stop".
enum class Progress : std::uint8_t { Continue, Cancel };

// Hooks the caller may supply. `buffer` answers with the UNSAVED text of a file
// open in an editor (searching the disk copy would report lines the user
// cannot see); `progress` is called once per file.
struct Hooks {
    std::function<std::optional<QString>(const fs::path&)> buffer;
    std::function<Progress(int filesDone, int filesTotal)> progress;
};

// Hits inside one already-decoded text. `file`/`relative` of each Match are
// left empty — this is the form the find bar uses over an editor buffer.
// The error is the regular expression's own message; an unparsable pattern is
// a different state from "nothing found" and must not read as one.
[[nodiscard]] std::expected<std::vector<Match>, QString> findInText(const QString& text,
                                                                    const Query& query);

// Hits across every searchable file under `root` that the mask admits.
[[nodiscard]] std::expected<std::vector<Match>, QString> findInAddon(const fs::path& root,
                                                                     const Query& query,
                                                                     const Hooks& hooks = {});

// Hits in a single file (the dock's "current file only" scope).
[[nodiscard]] std::expected<std::vector<Match>, QString> findInFile(const fs::path& file,
                                                                    const fs::path& root,
                                                                    const Query& query,
                                                                    const Hooks& hooks = {});

struct ReplaceResult {
    int files = 0;        // files actually rewritten
    int replacements = 0; // occurrences replaced across them
    int stale = 0;        // matches no longer there (the file changed since the search)
    int failed = 0;       // files that could not be read back or written
};

// Rewrite the given matches with `replacement`. The matches are re-found in the
// file before anything is written, so a file edited between the search and the
// replace loses its stale hits instead of getting them applied at the wrong
// offset. With MatchKind::Regex the replacement expands \1..\9 (and \\ for a
// literal backslash) against the hit's capture groups.
//
// Every file is written back in the encoding, line endings and BOM it was read
// with, atomically (a crash mid-write must not leave a truncated script).
[[nodiscard]] std::expected<ReplaceResult, QString> applyReplacements(
    std::span<const Match> matches, const QString& replacement, const Query& query);

// What each of `matches` is replaced BY, in the same order: with
// MatchKind::Regex the \1..\9 of `replacement` expand against that hit's own
// capture groups, with the other kinds it is `replacement` itself. Split out of
// applyReplacements because the find bar edits a live buffer instead of a file
// and would otherwise expand nothing -- the same query would then mean two
// different replacements in two places of the interface.
//
// Computed against `text` in one pass on purpose: a caller that rewrites its
// buffer as it goes no longer has the text the second hit was found in.
[[nodiscard]] std::expected<std::vector<QString>, QString> replacementsFor(
    const QString& text, std::span<const Match> matches, const QString& replacement,
    const Query& query);

// The files a search would visit, in the order it would visit them.
[[nodiscard]] std::vector<fs::path> searchableFiles(const fs::path& root, const Query& query);

// Whether `relative` (an addon-root-relative path with '/' separators) is
// admitted by `mask`; an empty mask admits everything.
[[nodiscard]] bool maskAdmits(const QString& relative, const QString& mask);

} // namespace aoui::io::search
