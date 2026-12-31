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
#include "model/widget_types.h"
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

namespace {

constexpr std::initializer_list<QStringView> kWidgetCalls{u"GetChildChecked", u"GetChildUnchecked",
                                                          u"GetChildByName", u"W", u"Child"};

[[nodiscard]] bool callsStockMain(const io::lua::Tokens& tokens, qsizetype start) {
    return tokens.at(start - 1) != u"." && tokens.at(start) == u"common" &&
           tokens.at(start + 1) == u"." && tokens.at(start + 2) == u"GetAddonMainForm" &&
           tokens.at(start + 3) == u"(" &&
           io::lua::Token{.text = tokens.at(start + 4)}.literal() == u"Main" &&
           tokens.at(start + 5) == u")";
}

constexpr qsizetype kLocalWindow = 128;

// A local can be shadowed even without an initializer. In a multiple
// assignment, the receiver may precede further targets (including indexed
// expressions). A comma in a call, e.g. log(m, value), is not a write.
[[nodiscard]] bool mayRebind(const io::lua::Tokens& tokens, qsizetype at, qsizetype call) {
    const auto word = [&](qsizetype i) { return tokens.at(i); };
    if (word(at - 1) == u".")
        return false;
    if (word(at + 1) == u"=")
        return true;
    auto first = at;
    while (first >= 2 && call - first <= kLocalWindow && word(first - 1) == u",")
        first -= 2;
    if (word(first - 1) == u"local")
        return true;
    if (word(at + 1) != u",")
        return false;
    int depth = 0;
    for (auto j = at + 2; j < call; ++j) {
        const auto token = word(j);
        if (depth == 0 && token == u"=")
            return true;
        if (token == u"(" || token == u"[" || token == u"{")
            ++depth;
        if (token == u")" || token == u"]" || token == u"}") {
            if (depth == 0)
                return false;
            --depth;
        }
    }
    return false;
}

// Recognize a direct call and a nearby local, including the feature check
// used by PowerAurasReborn. Stop at a rebinding or scope boundary rather
// than guessing about a different local with the same spelling. Bound the
// work per lookup even for an incomplete script in the editor.
[[nodiscard]] bool looksUpOnStockMain(const io::lua::Tokens& tokens, qsizetype call) {
    const auto word = [&](qsizetype i) { return tokens.at(i); };
    if (word(call - 1) != u":")
        return false;
    const auto receiver = word(call - 2);
    if (receiver == u")")
        return callsStockMain(tokens, call - 7);
    if (receiver.isEmpty() || !detail::identStart(receiver.front()) || word(call - 3) == u".")
        return false;
    for (auto i = call - 3; i >= 0 && call - i <= kLocalWindow; --i) {
        const auto token = word(i);
        if (token == u"function" || token == u"end" || token == u"until" || token == u"else" ||
            token == u"elseif" || token == u"for")
            return false;
        if (token != receiver || !mayRebind(tokens, i, call))
            continue;
        if (word(i - 1) != u"local" || word(i + 1) != u"=")
            return false;
        auto start = i + 2;
        if (word(start) == u"common" && word(start + 1) == u"." &&
            word(start + 2) == u"GetAddonMainForm" && word(start + 3) == u"and")
            start += 4;
        if (!callsStockMain(tokens, start))
            return false;
        auto next = start + 6;
        if (word(next) == u"or" && word(next + 1) == u"nil")
            next += 2;
        const auto after = word(next);
        return after == u";" || (!after.isEmpty() && detail::identStart(after.front()) &&
                                 after != u"and" && after != u"or");
    }
    return false;
}

[[nodiscard]] std::vector<NameUse> scanCalls(QStringView lua,
                                             std::initializer_list<QStringView> functions,
                                             const QSet<QString>* known) {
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
            if (known && (known->contains(name) ||
                          (name == u"MainScreenControl3D" && fn.startsWith(u"GetChild") &&
                           looksUpOnStockMain(tokens, i))))
                return;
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

} // namespace

std::vector<NameUse> scanNameCalls(QStringView lua, std::initializer_list<QStringView> functions) {
    return scanCalls(lua, functions, nullptr);
}

std::vector<NameUse> scanWidgetNameUses(QStringView lua) {
    return scanNameCalls(lua, kWidgetCalls);
}

std::vector<NameUse> unknownWidgetNameUses(QStringView lua, const QSet<QString>& valid) {
    return scanCalls(lua, kWidgetCalls, &valid);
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

QSet<QString> collectWidgetNames(model::XdbObject* root, WidgetNames mode) {
    QSet<QString> names;
    QSet<model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || seen.contains(obj))
            return;
        seen.insert(obj);
        if (const auto* w = dynamic_cast<const model::Widget*>(obj); w && !w->Name.empty())
            names.insert(QString::fromStdString(w->Name));
        if (mode == WidgetNames::WithAliases) {
            // Mirror WidgetRegistry::nameEngineChildren. An unresolved href
            // does not supply a scrollbar, and neither does a plain panel.
            const auto* container = dynamic_cast<const model::WidgetScrollableContainer*>(obj);
            if (container && dynamic_cast<const model::Widget*>(container->scrollBar.target))
                names.insert(QStringLiteral("__ScrollBar"));
        }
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

bool EditedScript::matches(const fs::path& candidate) const {
    std::error_code ec;
    return !file.empty() && (candidate == file || fs::equivalent(candidate, file, ec));
}

std::vector<UnknownName> unknownNamesInScripts(model::XdbObject* root, const fs::path& addonRoot,
                                               const EditedScript& edited) {
    const std::vector<fs::path> files = luaFilesUnder(addonRoot);
    QSet<QString> valid = collectWidgetNames(root, WidgetNames::WithAliases);
    std::vector<std::pair<fs::path, QString>> sources;
    sources.reserve(files.size());
    for (const fs::path& file : files) {
        QString src = edited.matches(file) ? edited.text.toString() : readLuaSource(file);
        valid |= scanAssignedNames(src);
        sources.emplace_back(file, std::move(src));
    }
    std::vector<UnknownName> out;
    for (const auto& [file, src] : sources)
        for (NameUse& use : unknownWidgetNameUses(src, valid))
            out.push_back({.file = file, .use = std::move(use)});
    return out;
}

} // namespace aoui::app::script
