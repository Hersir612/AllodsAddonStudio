#pragma once

#include <functional>

#include <QHash>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include "emu/debugger.h"

// Where a stopped frame's values are written in the editor: each local on the
// line that introduced it (Qt Creator's "use annotations in main editor when
// debugging"). The debugger knows a local's name and value but not its line --
// lua_getlocal has no line -- so the declaration is found in the text, between
// the line the function was defined on and the line the run is stopped at:
// `local x`, `local a, x`, `for x`, `for k, v in`, or a parameter on the
// `function(...)` line. A local the text does not declare that way (a
// vararg, something the compiler made) lands on the stop line itself rather
// than nowhere.
namespace aoui::app {

// How long one line's note may grow before it is cut: a frame with forty
// locals must not push the code off the screen.
constexpr qsizetype kMaxAnnotationLength = 120;

// Whether `text` declares `name` as a local, a loop variable or a parameter.
[[nodiscard]] inline bool declaresLocal(const QString& text, const QString& name) {
    const QString escaped = QRegularExpression::escape(name);
    // `local a, b, c =` -- the name anywhere in the list before `=` or EOL.
    const QRegularExpression local(
        QStringLiteral("\\blocal\\s+(?:function\\s+)?(?:[\\w_]+\\s*,\\s*)*%1\\b").arg(escaped));
    // `for i =` / `for k, v in`
    const QRegularExpression loop(
        QStringLiteral("\\bfor\\s+(?:[\\w_]+\\s*,\\s*)*%1\\b").arg(escaped));
    // `function name(a, b)` / `function(a, b)` with the name in the list.
    const QRegularExpression parameter(QStringLiteral("\\bfunction\\b[^(]*\\(([^)]*)\\)"));
    if (local.match(text).hasMatch() || loop.match(text).hasMatch())
        return true;
    const QRegularExpressionMatch params = parameter.match(text);
    if (!params.hasMatch())
        return false;
    for (const QString& param : params.captured(1).split(u','))
        if (param.trimmed() == name)
            return true;
    return false;
}

// EOL notes for `frame`, keyed by 0-based block number of `lines` (the text of
// the file the frame is in). `render` turns a value into its text.
[[nodiscard]] inline QHash<int, QString>
debugValueAnnotations(const emu::StackFrame& frame, const QStringList& lines,
                      std::function_ref<QString(const emu::Variable&)> render) {
    QHash<int, QString> notes;
    if (frame.line <= 0 || lines.isEmpty())
        return notes;
    const int stopLine = std::min(frame.line, static_cast<int>(lines.size()));
    const int from = std::clamp(frame.definedLine > 0 ? frame.definedLine : 1, 1, stopLine);
    const auto append = [&notes](int block, const QString& piece) {
        QString& note = notes[block];
        if (note.size() >= kMaxAnnotationLength)
            return; // already cut
        if (!note.isEmpty())
            note += QStringLiteral(", ");
        note += piece;
        if (note.size() > kMaxAnnotationLength) {
            note.truncate(kMaxAnnotationLength);
            note += u'…';
        }
    };
    for (const emu::Variable& local : frame.locals) {
        const QString name = QString::fromStdString(local.name);
        int declaredAt = stopLine; // the fallback: the stop line itself
        // Nearest declaration BELOW the top of the function wins: a name
        // shadowed in an inner block is the one the frame is holding.
        for (int line = stopLine; line >= from; --line) {
            if (declaresLocal(lines.at(line - 1), name)) {
                declaredAt = line;
                break;
            }
        }
        append(declaredAt - 1, QStringLiteral("%1 = %2").arg(name, render(local)));
    }
    return notes;
}

} // namespace aoui::app
