#include "app/script_check.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <ranges>
#include <system_error>
#include <utility>
#include <vector>

#include <QFile>

#include "app/path_util.h"
#include "base/contracts.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/lua_analysis.h"
#include "model/widget.h"
#include "model/xdb_object.h"

namespace aoui::app::script {

namespace {

// The one door every scanner in this file reads a character through. All of
// them compare the index with size() in the very expression that reads (Lua
// scanning is a walk of guarded look-aheads), so the bound is the caller's
// precondition and belongs on this declaration.
[[nodiscard]] QChar charAt(QStringView s, qsizetype i) noexcept
    AOUI_PRE(i >= 0 && i < s.size()) {
    // почему это безопасно: предусловие на объявлении; вызывающие — только
    // сканеры этого файла, и каждый сравнивает индекс с size() рядом
    // (короткое замыкание `&&`), см. docs/guideline-exceptions.md#13.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return s[i];
}

} // namespace

namespace detail {
namespace {

// A Lua long-bracket opener "[==[" at `i`: its level, or -1 when none.
[[nodiscard]] int longBracketLevel(QStringView s, qsizetype i) {
    if (i >= s.size() || charAt(s, i) != u'[')
        return -1;
    qsizetype j = i + 1;
    while (j < s.size() && charAt(s, j) == u'=')
        ++j;
    return j < s.size() && charAt(s, j) == u'[' ? static_cast<int>(j - i - 1) : -1;
}

// Advance past a long-bracket body to just after its "]==]"; counts lines.
void skipLongBracket(QStringView s, qsizetype& i, int level, int& line) {
    const QString close = QStringLiteral("]") + QString(level, u'=') + QStringLiteral("]");
    while (i < s.size()) {
        if (charAt(s, i) == u'\n')
            ++line;
        if (charAt(s, i) == u']' && QStringView(s).sliced(i).startsWith(close)) {
            i += close.size();
            return;
        }
        ++i;
    }
}

// Advance past a short string starting at the opening quote at `i`; counts
// lines (unterminated strings just run to EOF).
void skipShortString(QStringView s, qsizetype& i, int& line) {
    const QChar quote = charAt(s, i);
    for (++i; i < s.size(); ++i) {
        if (charAt(s, i) == u'\\') {
            ++i; // the escaped char may itself be a newline ("a\<LF>b" is valid Lua)
            if (i < s.size() && charAt(s, i) == u'\n')
                ++line;
            continue;
        }
        if (charAt(s, i) == u'\n')
            ++line;
        if (charAt(s, i) == quote) {
            ++i;
            return;
        }
    }
}

} // namespace
} // namespace detail

std::vector<NameUse> scanNameCalls(QStringView lua, std::initializer_list<QStringView> functions) {
    std::vector<NameUse> out;
    const auto tokens = io::lua::tokenize(lua);
    const auto word = [&](qsizetype i) { return tokens.at(i); };
    const auto count = static_cast<qsizetype>(tokens.code.size());
    struct Loop {
        QStringView variable;
        int first = 0;
        int last = -1;
    };
    std::vector<Loop> blocks;
    Loop pending;
    for (qsizetype i = 0; i < count; ++i) {
        const auto fn = word(i);
        // Expand simple numeric loops only. Unknown bounds (or a step)
        // must never turn a partial name into a missing literal.
        if (fn == u"for" && word(i + 2) == u"=" && word(i + 4) == u"," && word(i + 6) == u"do") {
            bool firstOk = false;
            bool lastOk = false;
            const int first = word(i + 3).toInt(&firstOk);
            const int last = word(i + 5).toInt(&lastOk);
            constexpr int maxNames = 256;
            if (firstOk && lastOk && first >= 0 && last >= first && last - first < maxNames)
                pending = {.variable = word(i + 1), .first = first, .last = last};
        }
        if (fn == u"do")
            blocks.push_back(std::exchange(pending, Loop{}));
        else if (fn == u"function" || fn == u"repeat" || fn == u"if")
            blocks.emplace_back();
        else if ((fn == u"end" || fn == u"until") && !blocks.empty())
            blocks.pop_back();

        if (!std::ranges::contains(functions, fn) || word(i + 1) != u"(")
            continue;
        qsizetype start = i + 2;
        if (fn == u"Child" || (fn.startsWith(u"GetChild") && word(i - 1) == u".")) {
            int depth = 0;
            while (start < count) {
                const auto t = word(start++);
                if (depth == 0 && (t == u"," || t == u")"))
                    break;
                if (t == u"(" || t == u"[" || t == u"{")
                    ++depth;
                if (t == u")" || t == u"]" || t == u"}")
                    --depth;
            }
            if (word(start - 1) != u",")
                continue;
        }
        if (start >= count)
            continue;
        const auto& token = tokens.code.at(static_cast<std::size_t>(start));
        auto end = start;
        QString prefix;
        QString suffix;
        const Loop* loop = nullptr;
        bool valid = true;
        while (end < count) {
            const auto& part = tokens.code.at(static_cast<std::size_t>(end));
            const auto literal = part.literal();
            if (!literal.isNull() && !literal.contains(u'\\')) {
                (loop ? suffix : prefix) += literal;
            } else if (word(end + 1) == u".." || end != start) {
                bool numeric = false;
                static_cast<void>(part.text.toInt(&numeric));
                if (numeric)
                    (loop ? suffix : prefix) += part.text;
                else {
                    const auto it =
                        std::ranges::find(blocks | std::views::reverse, part.text, &Loop::variable);
                    if (loop || it == blocks.rend()) {
                        valid = false;
                        break;
                    }
                    loop = &*it;
                }
            } else {
                valid = false;
                break;
            }
            if (word(end + 1) != u"..")
                break;
            end += 2;
        }
        if (!valid || end >= count || (word(end + 1) != u"," && word(end + 1) != u")"))
            continue;
        const auto& last = tokens.code.at(static_cast<std::size_t>(end));
        const int trim =
            start == end ? static_cast<int>((token.text.size() - token.literal().size()) / 2) : 0;
        const auto add = [&](const QString& name) {
            out.push_back({.line = token.line,
                           .offset = token.offset + trim,
                           .length = last.offset + static_cast<int>(last.text.size()) -
                                     token.offset - trim * 2,
                           .name = name,
                           .function = fn.toString()});
        };
        if (loop) {
            for (int n = 0; n <= loop->last - loop->first; ++n)
                add(prefix + QString::number(loop->first + n) + suffix);
        } else {
            add(prefix);
        }
    }
    return out;
}

QSet<QString> scanAssignedNames(QStringView lua) {
    QSet<QString> out;
    for (const NameUse& use : scanNameCalls(lua, {u"SetName"}))
        out.insert(use.name);
    return out;
}

LuaContext luaContextAt(QStringView lua, qsizetype pos) {
    pos = std::min(pos, lua.size());
    int line = 1; // the skip helpers count lines; unused here
    for (qsizetype i = 0; i < pos;) {
        const QChar c = charAt(lua, i);
        if (c == u'\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == u'-' && i + 1 < lua.size() && charAt(lua, i + 1) == u'-') {
            i += 2;
            if (const int level = detail::longBracketLevel(lua, i); level >= 0) {
                i += level + 2;
                detail::skipLongBracket(lua, i, level, line);
                if (pos < i || i >= lua.size())
                    return LuaContext::Comment;
            } else {
                while (i < lua.size() && charAt(lua, i) != u'\n')
                    ++i;
                if (pos <= i) // the cursor on the comment line itself
                    return LuaContext::Comment;
            }
            continue;
        }
        if (c == u'"' || c == u'\'') {
            const qsizetype start = i;
            detail::skipShortString(lua, i, line);
            const bool closed = i >= start + 2 && charAt(lua, i - 1) == c;
            if (pos < i || !closed)
                return LuaContext::String;
            continue;
        }
        if (const int level = detail::longBracketLevel(lua, i); level >= 0) {
            i += level + 2;
            detail::skipLongBracket(lua, i, level, line);
            if (pos < i || i >= lua.size())
                return LuaContext::String;
            continue;
        }
        ++i;
    }
    return LuaContext::Code;
}

std::vector<bool> luaQuietMask(QStringView lua) {
    std::vector<bool> mask(static_cast<std::size_t>(lua.size()), false);
    int line = 1;
    // mask is sized to lua, and the scanner only ever hands over positions it
    // walked — clamping to [0, size] keeps that an iterator range, not an index.
    const auto fill = [&](qsizetype from, qsizetype to) {
        const qsizetype lo = std::clamp(from, qsizetype{0}, lua.size());
        const qsizetype hi = std::clamp(to, lo, lua.size());
        std::fill(mask.begin() + lo, mask.begin() + hi, true);
    };
    for (qsizetype i = 0; i < lua.size();) {
        const QChar c = charAt(lua, i);
        if (c == u'\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == u'-' && i + 1 < lua.size() && charAt(lua, i + 1) == u'-') {
            const qsizetype start = i;
            i += 2;
            if (const int level = detail::longBracketLevel(lua, i); level >= 0) {
                i += level + 2;
                detail::skipLongBracket(lua, i, level, line);
            } else {
                while (i < lua.size() && charAt(lua, i) != u'\n')
                    ++i;
            }
            fill(start, i);
            continue;
        }
        if (c == u'"' || c == u'\'') {
            const qsizetype start = i;
            detail::skipShortString(lua, i, line);
            fill(start, i);
            continue;
        }
        if (const int level = detail::longBracketLevel(lua, i); level >= 0) {
            const qsizetype start = i;
            i += level + 2;
            detail::skipLongBracket(lua, i, level, line);
            fill(start, i);
            continue;
        }
        ++i;
    }
    return mask;
}

QSet<QString> collectWidgetNames(model::XdbObject* root) {
    QSet<QString> names;
    QSet<model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || seen.contains(obj))
            return;
        seen.insert(obj);
        if (const auto* w = dynamic_cast<const model::Widget*>(obj); w && !w->Name.empty())
            names.insert(QString::fromStdString(w->Name));
        obj->collectChildren([&](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(root);
    return names;
}

QString readLuaSource(const fs::path& file) {
    QFile f(io::toQString(file));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

std::vector<fs::path> luaFilesUnder(const fs::path& addonRoot) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end; it.increment(ec)) {
        if (ec || base::canceled())
            break;
        if (it->is_directory(ec) && it->path().filename().string().starts_with(".aoui-work-")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec) && hasExtension(it->path(), ".lua"))
            files.push_back(it->path());
    }
    std::ranges::sort(files);
    return files;
}

std::vector<UnknownName> unknownNamesInScripts(model::XdbObject* root, const fs::path& addonRoot) {
    const std::vector<fs::path> files = luaFilesUnder(addonRoot);
    QSet<QString> valid = collectWidgetNames(root);
    std::vector<std::pair<fs::path, QString>> sources;
    sources.reserve(files.size());
    for (const fs::path& file : files) {
        QString src = readLuaSource(file);
        valid |= scanAssignedNames(src);
        sources.emplace_back(file, std::move(src));
    }
    std::vector<UnknownName> out;
    for (const auto& [file, src] : sources)
        for (NameUse& use : scanWidgetNameUses(src))
            if (!valid.contains(use.name))
                out.push_back({.file = file, .use = std::move(use)});
    return out;
}

} // namespace aoui::app::script
