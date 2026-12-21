#pragma once

#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "app/script_check.h"

// The notes people leave themselves in a script -- TODO, FIXME and their
// relatives -- collected into the Problems dock so they stop being invisible
// until somebody happens to scroll past them.
//
// Only inside COMMENTS. A string that says "TODO" is data the addon shows to
// a player, not a note to the author, and a scanner that cannot tell the two
// apart quickly becomes a scanner people switch off.
namespace aoui::app::todo {

struct Finding {
    int line = 0; // 1-based
    QString keyword{};
    QString text{}; // the rest of the comment, trimmed
};

// What the scan looks for unless the Options ▸ Editor page says otherwise.
[[nodiscard]] inline QStringList defaultKeywords() {
    return {QStringLiteral("TODO"), QStringLiteral("FIXME"), QStringLiteral("HACK"),
            QStringLiteral("XXX"), QStringLiteral("NOTE")};
}

// Every note in `lua`, in document order. Keywords are matched whole, and
// only when followed by a colon or space -- `TODOS` is a word, not a note.
[[nodiscard]] inline std::vector<Finding> scan(QStringView lua, const QStringList& keywords) {
    std::vector<Finding> found;
    QStringList escaped;
    for (const QString& keyword : keywords)
        if (const QString bare = keyword.trimmed(); !bare.isEmpty())
            escaped << QRegularExpression::escape(bare);
    if (escaped.isEmpty())
        return found;
    const QRegularExpression pattern(QStringLiteral("\\b(%1)\\b[:\\s]").arg(escaped.join(u'|')));
    const QString text = lua.toString();
    // One mask pass instead of one context walk per candidate: most hits in a
    // big file are in code, and those are thrown away for the price of a
    // lookup.
    const std::vector<bool> quiet = script::luaQuietMask(text);
    int line = 1;
    qsizetype scanned = 0; // how far the newline count has got
    for (QRegularExpressionMatchIterator it = pattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const qsizetype at = match.capturedStart(1);
        // почему это безопасно: маска строится ровно на text.size() элементов,
        // а `at` -- смещение совпадения в той же text,
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        if (!quiet[static_cast<std::size_t>(at)])
            continue; // plain code: `TODO` as an identifier is not a note
        if (script::luaContextAt(text, at) != script::LuaContext::Comment)
            continue; // a string that happens to say TODO belongs to the addon
        for (; scanned < at; ++scanned)
            if (text.at(scanned) == u'\n')
                ++line;
        const qsizetype eol = text.indexOf(u'\n', at);
        const QString rest =
            text.mid(at, eol < 0 ? -1 : eol - at).mid(match.captured(1).size()).trimmed();
        found.push_back({.line = line,
                         .keyword = match.captured(1),
                         .text = rest.startsWith(u':') ? rest.mid(1).trimmed() : rest});
    }
    return found;
}

} // namespace aoui::app::todo
