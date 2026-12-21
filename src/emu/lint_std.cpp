#include "emu/lint_std.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QString>
#include <QStringTokenizer>
#include <QStringView>

#include "emu/api_coverage.h"
#include "io/api_docs.h"

namespace aoui::emu {
namespace {

// What this emulator's VM still carries but the client does not.
//
// The Allods Lua API runtime card lists coroutine.* among what the client
// removes. Stock LuaJIT opens it together with the base library and nothing in
// the sandbox closes it (kBannedGlobals is what does get closed), so the walk
// finds it. A linter that let it through would pass a script the game rejects.
// Allods Lua API, docs/api/types/LuaApiRuntime.md
constexpr std::array<std::string_view, 1> kDocumentedAbsent{"coroutine"};

// Bytes below this are control characters and go out as a decimal escape.
constexpr unsigned char kFirstPrintable = 0x20;
// Lua reads up to three digits after a backslash; writing all three means a
// digit that follows the escape can never be taken as part of it.
constexpr qsizetype kEscapeDigits = 3;
// The shortest name a card line is read as a constant by. Shorter capitalised
// words on an enum card are abbreviations in prose; the same bound the
// emulator's own list is built with (emu/api_names_gen.cpp).
constexpr qsizetype kMinConstantLength = 3;

[[nodiscard]] bool documentedAbsent(std::string_view name) {
    return std::ranges::contains(kDocumentedAbsent, name);
}

[[nodiscard]] constexpr bool isAsciiUpper(char16_t c) {
    return c >= u'A' && c <= u'Z';
}

[[nodiscard]] constexpr bool isIdentifierChar(char16_t c) {
    return isAsciiUpper(c) || (c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9') || c == u'_';
}

// The constant one line of an enum card names, if it names one.
[[nodiscard]] std::optional<std::string> constantOnLine(QStringView line) {
    line = line.trimmed();
    // The list markup a few cards wrap their values in: <ul><li> NAME - ...
    while (line.startsWith(u'<')) {
        const qsizetype close = line.indexOf(u'>');
        if (close < 0)
            return std::nullopt;
        line = line.sliced(close + 1).trimmed();
    }
    if (line.startsWith(u'-'))
        line = line.sliced(1).trimmed();

    if (line.startsWith(u'`')) {
        const qsizetype close = line.indexOf(u'`', 1);
        if (close < 0)
            return std::nullopt;
        const auto suffix = line.sliced(close + 1).trimmed();
        if (!suffix.isEmpty() && !suffix.startsWith(u'-'))
            return std::nullopt;
        line = line.sliced(1, close - 1);
    }

    const auto end =
        std::ranges::find_if_not(line, [](QChar c) { return isIdentifierChar(c.unicode()); });
    const qsizetype length = std::ranges::distance(line.begin(), end);
    if (length < kMinConstantLength || !isAsciiUpper(line.front().unicode()))
        return std::nullopt;
    const QStringView name = line.first(length);

    // After the name: nothing, a comma, a description after a dash. Anything
    // else -- "...", a stray quote, a colon -- makes it prose about constants.
    QStringView rest = line.sliced(length).trimmed();
    if (rest.startsWith(u','))
        rest = rest.sliced(1).trimmed();
    if (!rest.isEmpty() && !rest.startsWith(u'-'))
        return std::nullopt;
    if (name.endsWith(u"_XXX"))
        return std::nullopt;
    return name.toString().toStdString();
}

// A Lua string literal. The names come out of a running environment and are
// identifiers in practice, but a quote or a backslash in one must not be able
// to end the literal early and turn the rest of the name into code.
void appendQuoted(QByteArray& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < kFirstPrintable) {
            out += '\\';
            out += QByteArray::number(byte).rightJustified(kEscapeDigits, '0');
        } else {
            out += c;
        }
    }
    out += '"';
}

} // namespace

std::vector<std::string> enumConstantsInCardOrder(const io::ApiSymbolDoc& card) {
    std::vector<std::string> names;
    if (card.kind != io::ApiSymbolDoc::Kind::Enum)
        return names;
    for (const QStringView line : QStringView(card.md).tokenize(u'\n'))
        if (std::optional<std::string> name = constantOnLine(line);
            name.has_value() && !std::ranges::contains(names, *name))
            names.push_back(std::move(*name));
    return names;
}

std::vector<std::string> documentedEnumConstants(const std::vector<io::ApiSymbolDoc>& cards) {
    std::vector<std::string> names;
    for (const io::ApiSymbolDoc& card : cards)
        std::ranges::move(enumConstantsInCardOrder(card), std::back_inserter(names));
    std::ranges::sort(names);
    const auto duplicates = std::ranges::unique(names);
    names.erase(duplicates.begin(), duplicates.end());
    return names;
}

QByteArray renderLuacheckStd(const GlobalSurface& surface,
                             std::span<const std::string> documentedConstants) {
    std::set<std::string> values;
    for (const std::string& name : surface.values)
        if (!documentedAbsent(name))
            values.insert(name);
    std::size_t fromCardsOnly = 0;
    for (const std::string& name : documentedConstants)
        if (values.insert(name).second)
            ++fromCardsOnly;

    QByteArray names;
    for (const std::string& name : values) {
        names += "\t\t";
        appendQuoted(names, name);
        names += ",\n";
    }

    QByteArray libraries;
    std::size_t libraryCount = 0;
    std::size_t memberCount = 0;
    for (const GlobalSurface::Library& library : surface.libraries) {
        if (documentedAbsent(library.name))
            continue;
        ++libraryCount;
        memberCount += library.members.size();
        libraries += "\t\t[";
        appendQuoted(libraries, library.name);
        libraries += "] = {\n\t\t\tfields = {\n";
        for (const std::string& member : library.members) {
            libraries += "\t\t\t\t";
            appendQuoted(libraries, member);
            libraries += ",\n";
        }
        libraries += "\t\t\t},\n\t\t},\n";
    }

    QByteArray out;
    out += "-- The Allods client's global surface, as a luacheck std.\n"
           "-- Generated by `aas --lint-std`: regenerate it, do not edit it.\n";
    out += "-- " + QByteArray::number(values.size()) + " globals (" +
           QByteArray::number(fromCardsOnly) + " of them from the enum cards alone), " +
           QByteArray::number(libraryCount) + " libraries with " + QByteArray::number(memberCount) +
           " members.\n";
    out += "return {\n\tread_globals = {\n";
    out += names;
    out += libraries;
    out += "\t},\n}\n";
    return out;
}

} // namespace aoui::emu
