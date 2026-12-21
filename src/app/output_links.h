#pragma once

#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QStringView>

// Links in log text: every `path:line` a line of output carries, so the pane
// can underline it and a click can land in the file. The idea is Qt Creator's
// OutputLineParser with its LinkSpec list, reduced to the one parser this
// editor needs: the loader, the validator and Lua tracebacks all print the
// same `path:line` shape.
//
// What counts as a path: an absolute POSIX path (`/…`), an absolute Windows
// path (`C:\…` or `C:/…`), or a relative path ending in an extension this
// editor opens (`Scripts/Init.lua`, `Textures/a.(UITexture).xdb`). Each must be
// followed by `:N`. Times (`12:30:05`), resolutions (`1280x1024`) and bare
// numbers do not qualify: none has a path in front of its colon. A candidate
// becomes a link only when the resolver turns it into a file that exists --
// the pane's resolver knows the open addon's folder, a test's is a table.
//
// moc reads this header through OutputPane.h, cannot parse a raw string with
// a lone parenthesis inside a macro call, and has no use for any of it.
#ifndef Q_MOC_RUN

namespace aoui::app::output {

struct LinkSpec {
    qsizetype start = 0;  // offset into the line, UTF-16 units
    qsizetype length = 0; // of the whole `path:line` text
    QString file;         // absolute path, as the resolver returned it
    int line = 0;         // 1-based
};

// Turns a path candidate into the absolute path of a file that exists, or
// nothing.
using LinkResolver = std::function<std::optional<QString>(const QString& candidate)>;

// path = drive-rooted | slash-rooted | relative-with-a-known-extension, then
// any run of characters a path may hold (lazy, so the first `:digits` wins),
// then the line number. The lookbehind keeps `y/z.lua` from being read out
// of the middle of a longer token; the lookahead keeps `:42` whole.
[[nodiscard]] inline const QRegularExpression& linkPattern() {
    static const QRegularExpression pattern(QStringLiteral(
        R"((?<![\w/\\.])(?<path>(?:[A-Za-z]:[\\/]|/|(?:[\w.\-()]+[\\/])*[\w.\-()]+\.(?:lua|xdb|txt|xml|json))[^:\n\r"'<>|*?]*?):(?<line>\d+)(?!\d))"));
    return pattern;
}

[[nodiscard]] inline std::vector<LinkSpec> findLinks(QStringView text, const LinkResolver& resolve) {
    std::vector<LinkSpec> links;
    QRegularExpressionMatchIterator it = linkPattern().globalMatchView(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        std::optional<QString> file = resolve(match.captured(u"path"));
        if (!file)
            continue;
        bool numeric = false;
        const int line = match.capturedView(u"line").toInt(&numeric);
        if (!numeric || line <= 0) // a run of digits too long for an int is not a line
            continue;
        links.push_back({.start = match.capturedStart(0),
                         .length = match.capturedLength(0),
                         .file = std::move(*file),
                         .line = line});
    }
    return links;
}

} // namespace aoui::app::output

#endif // Q_MOC_RUN
