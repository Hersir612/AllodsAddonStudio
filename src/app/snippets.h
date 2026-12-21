#pragma once

#include <algorithm>
#include <limits>
#include <vector>

#include <QSettings>
#include <QString>
#include <QStringView>

// Snippet definitions and the placeholder parser for the script editor.
// Body syntax (a bounded subset of the LSP snippet grammar): $1..$9 are tab
// stops (Tab walks them in order; every occurrence of the SAME index becomes
// a multi-cursor mirror when the stop has no default text), ${n:default}
// inserts the default and selects it on activation, $0 is where Tab lands
// after the last stop. Backslash escapes $, } and \ itself.
// Built-ins ship here; user snippets live in a QSettings array and override
// built-ins by keyword.
namespace aoui::app::snippets {

struct SnippetDef {
    QString keyword;
    QString body;
};

inline constexpr auto kSettingsArray = "snippets";

[[nodiscard]] inline std::vector<SnippetDef> builtinSnippets() {
    return {
        {.keyword = QStringLiteral("func"), .body = QStringLiteral("function $1($2)\n\t$0\nend")},
        {.keyword = QStringLiteral("if"), .body = QStringLiteral("if $1 then\n\t$0\nend")},
        {.keyword = QStringLiteral("fori"), .body = QStringLiteral("for i = 1, $1 do\n\t$0\nend")},
        {.keyword = QStringLiteral("forp"),
         .body = QStringLiteral("for k, v in pairs($1) do\n\t$0\nend")},
    };
}

[[nodiscard]] inline std::vector<SnippetDef> loadUserSnippets() {
    std::vector<SnippetDef> out;
    QSettings settings;
    const int n = settings.beginReadArray(QLatin1String(kSettingsArray));
    for (int i = 0; i < n; ++i) {
        settings.setArrayIndex(i);
        SnippetDef def{.keyword = settings.value(QStringLiteral("keyword")).toString(),
                       .body = settings.value(QStringLiteral("body")).toString()};
        if (!def.keyword.isEmpty())
            out.push_back(std::move(def));
    }
    settings.endArray();
    return out;
}

inline void saveUserSnippets(const std::vector<SnippetDef>& defs) {
    QSettings settings;
    settings.remove(QLatin1String(kSettingsArray));
    settings.beginWriteArray(QLatin1String(kSettingsArray),
                             static_cast<int>(defs.size()));
    int slot = 0;
    for (const SnippetDef& def : defs) {
        settings.setArrayIndex(slot++);
        settings.setValue(QStringLiteral("keyword"), def.keyword);
        settings.setValue(QStringLiteral("body"), def.body);
    }
    settings.endArray();
}

// Built-ins + user snippets, the latter winning keyword clashes.
[[nodiscard]] inline std::vector<SnippetDef> effectiveSnippets() {
    std::vector<SnippetDef> out = builtinSnippets();
    for (SnippetDef& user : loadUserSnippets()) {
        bool replaced = false;
        for (SnippetDef& base : out)
            if (base.keyword == user.keyword) {
                base.body = user.body;
                replaced = true;
                break;
            }
        if (!replaced)
            out.push_back(std::move(user));
    }
    return out;
}

// --- placeholder parsing -------------------------------------------------

struct SnippetStop {
    int index = 0;  // $1..$9 in Tab order; 0 = the exit position
    int offset = 0; // position in ParsedSnippet::text
    int length = 0; // default-text length (0 for a bare $n)
};

struct ParsedSnippet {
    QString text; // the body with all markers removed, defaults kept
    std::vector<SnippetStop> stops;
};

// Parse `$n` / `${n}` / `${n:default}` markers (no nesting) out of a body.
// Unknown or malformed marker text stays literal.
[[nodiscard]] inline ParsedSnippet parseSnippetBody(QStringView body) {
    ParsedSnippet out;
    out.text.reserve(body.size());
    qsizetype i = 0;
    while (i < body.size()) {
        const QChar c = body.at(i);
        if (c == u'\\' && i + 1 < body.size() &&
            (body.at(i + 1) == u'$' || body.at(i + 1) == u'}' || body.at(i + 1) == u'\\')) {
            out.text += body.at(i + 1);
            i += 2;
            continue;
        }
        if (c != u'$' || i + 1 >= body.size()) {
            out.text += c;
            ++i;
            continue;
        }
        const QChar next = body.at(i + 1);
        if (next.isDigit()) { // $n
            out.stops.push_back({.index = next.digitValue(),
                                 .offset = static_cast<int>(out.text.size()),
                                 .length = 0});
            i += 2;
            continue;
        }
        if (next == u'{') { // ${n} or ${n:default}
            qsizetype j = i + 2;
            int index = -1;
            if (j < body.size() && body.at(j).isDigit()) {
                index = body.at(j).digitValue();
                ++j;
            }
            if (index >= 0 && j < body.size() && body.at(j) == u'}') {
                out.stops.push_back({.index = index,
                                     .offset = static_cast<int>(out.text.size()),
                                     .length = 0});
                i = j + 1;
                continue;
            }
            if (index >= 0 && j < body.size() && body.at(j) == u':') {
                const qsizetype close = body.indexOf(u'}', j + 1);
                if (close > 0) {
                    const QStringView def = body.mid(j + 1, close - j - 1);
                    out.stops.push_back({.index = index,
                                         .offset = static_cast<int>(out.text.size()),
                                         .length = static_cast<int>(def.size())});
                    out.text += def;
                    i = close + 1;
                    continue;
                }
            }
        }
        out.text += c;
        ++i;
    }
    return out;
}

// Tab-order groups of a parsed snippet: indices ascending with 0 (the exit)
// last; occurrences of one index stay in text order inside their group.
[[nodiscard]] inline std::vector<std::vector<SnippetStop>>
groupSnippetStops(const ParsedSnippet& snippet) {
    std::vector<SnippetStop> sorted = snippet.stops;
    std::ranges::stable_sort(sorted, {}, [](const SnippetStop& s) {
        return s.index == 0 ? std::numeric_limits<int>::max() : s.index;
    });
    std::vector<std::vector<SnippetStop>> groups;
    for (const SnippetStop& stop : sorted) {
        if (groups.empty() || groups.back().front().index != stop.index)
            groups.emplace_back();
        groups.back().push_back(stop);
    }
    return groups;
}

} // namespace aoui::app::snippets
