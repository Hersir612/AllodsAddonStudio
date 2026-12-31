#pragma once

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <vector>

#include <QSet>
#include <QString>
#include <QStringView>

#include "model/xdb_object.h"

namespace aoui::app::script {

namespace fs = std::filesystem;

// Scanning Lua sources for the widget names an addon script asks the game
// for: string literals passed to GetChildChecked / GetChildUnchecked /
// GetChildByName. Shared by the script editor's live underlines and the
// validator's cross-check; a name is valid when some widget in the XDB graph
// carries it, a script assigns it via SetName, or the engine provides it.

struct NameUse {
    int line = 1;      // 1-based line of the literal
    int offset = 0;    // index of the literal's first char (UTF-16 units)
    int length = 0;    // literal length
    QString name;      // the literal itself
    QString function;  // which lookup call used it
};

namespace detail {

// Kept header-inline: the script editor uses these two directly (CodeEdit's
// word boundaries, LuaHighlighter's identifier scan). The heavier skip
// helpers live in script_check.cpp.
[[nodiscard]] constexpr bool identStart(QChar c) {
    return c == u'_' || (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
}

[[nodiscard]] constexpr bool identChar(QChar c) {
    return identStart(c) || (c >= u'0' && c <= u'9');
}

} // namespace detail

// Every string literal passed as the first argument of one of `functions`
// (word-boundary identifiers) outside comments and unrelated strings.
// Expand literal concatenations and bounded numeric loops. Skip unresolved names.
[[nodiscard]] std::vector<NameUse> scanNameCalls(QStringView lua,
                                                 std::initializer_list<QStringView> functions);

// The child-lookup calls whose literal names must exist in the widget tree.
[[nodiscard]] std::vector<NameUse> scanWidgetNameUses(QStringView lua);

// Names scripts assign at runtime (:SetName("...")) — they extend the valid set.
[[nodiscard]] QSet<QString> scanAssignedNames(QStringView lua);

// The lexical context at offset `pos` in Lua source — used by the editor's
// auto-pairing (no bracket/quote pairs inside strings or comments). Applies
// the same comment / short-string / long-bracket rules as scanNameCalls from
// the top of the source. Unterminated constructs extend to EOF. Known
// heuristic: a trailing backslash-escaped quote at EOF reads as terminated.
enum class LuaContext : std::uint8_t { Code, String, Comment };

[[nodiscard]] LuaContext luaContextAt(QStringView lua, qsizetype pos);

// Per-character mask over Lua source: true where the character sits inside a
// string or comment — one pass with luaContextAt's rules, for callers that
// probe many positions (the editor's bracket matcher).
[[nodiscard]] std::vector<bool> luaQuietMask(QStringView lua);

// Completion only needs declared Widget::Name values. Diagnostics also
// recognize runtime aliases backed by the graph (including prototypes).
enum class WidgetNames : std::uint8_t { Declared, WithAliases };
[[nodiscard]] QSet<QString> collectWidgetNames(model::XdbObject* root,
                                               WidgetNames names = WidgetNames::Declared);

// Keep receiver-specific engine names local to the lookup that uses them.
[[nodiscard]] std::vector<NameUse> unknownWidgetNameUses(QStringView lua,
                                                         const QSet<QString>& valid);

// Read a Lua source for scanning: the game treats .lua as bytes (ANSI); the
// names the scanner cares about are ASCII, so a permissive UTF-8 decode is
// lossless where it matters. An unreadable file reads as empty — the check
// then simply has nothing to flag there (a missing listed script is already
// an Error from checkScripts, so no diagnostic is lost).
[[nodiscard]] QString readLuaSource(const fs::path& file);

// The addon's .lua files on disk (recursive, sorted for stable reports).
[[nodiscard]] std::vector<fs::path> luaFilesUnder(const fs::path& addonRoot);

// Borrows the validation request's text for the duration of a scan. An
// empty path means no edit, while an empty buffer is a valid replacement.
struct EditedScript {
    fs::path file;
    QStringView text;
    [[nodiscard]] bool matches(const fs::path& candidate) const;
};

struct UnknownName {
    fs::path file;
    NameUse use;
};

// Cross-check every literal widget-name lookup in the addon's scripts against
// the graph, script-assigned names and built-in children.
[[nodiscard]] std::vector<UnknownName> unknownNamesInScripts(model::XdbObject* root,
                                                             const fs::path& addonRoot,
                                                             const EditedScript& edited = {});

} // namespace aoui::app::script
