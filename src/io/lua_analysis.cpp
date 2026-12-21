#include "io/lua_analysis.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <limits>
#include <system_error>
#include <vector>

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>

#include "base/fs_util.h"

namespace aoui::io::lua {
namespace fs = std::filesystem;

namespace {

// Token offsets and editor line numbers are int. Even an all-newline buffer
// needs one final line, so reserve that value before scanning.
constexpr qsizetype kMaxSourceSize = std::numeric_limits<int>::max() - 1;

[[nodiscard]] qsizetype longEnd(QStringView s, qsizetype start) {
    if (start >= s.size() || s.at(start) != u'[')
        return start;
    auto i = start + 1;
    while (i < s.size() && s.at(i) == u'=')
        ++i;
    if (i == s.size() || s.at(i) != u'[')
        return start;
    const auto close = u']' + QString(i - start - 1, u'=') + u']';
    const auto end = s.indexOf(close, i + 1);
    return end < 0 ? s.size() : end + close.size();
}

[[nodiscard]] QString readText(const fs::path& path) {
    QFile f(toQString(path));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

[[nodiscard]] fs::path settingsRoot(const fs::path& file) {
    std::error_code ec;
    auto dir = fs::absolute(file, ec).lexically_normal().parent_path();
    while (!dir.empty()) {
        if (fs::exists(dir / ".allods-lint", ec) ||
            fs::exists(dir / "docs/lua-exceptions.md", ec) || fs::exists(dir / ".git", ec))
            return dir;
        if (dir == dir.parent_path())
            break;
        dir = dir.parent_path();
    }
    return {};
}

[[nodiscard]] QSet<QString> activeExceptions(const fs::path& root) {
    const auto text = readText(root / "docs/lua-exceptions.md");
    static const QRegularExpression header(QStringLiteral(R"((?m)^##\s+(\d+)\.([^\n]*))"));
    static const QRegularExpression rule(QStringLiteral(R"(\bE\.1\b)"));
    QSet<QString> ids;
    auto matches = header.globalMatch(text);
    while (matches.hasNext()) {
        const auto m = matches.next();
        const auto end = matches.hasNext() ? matches.peekNext().capturedStart() : text.size();
        if (!m.captured(2).contains(QStringLiteral("(снят"), Qt::CaseInsensitive) &&
            text.mid(m.capturedStart(), end - m.capturedStart()).contains(rule))
            ids.insert(m.captured(1));
    }
    return ids;
}

// E.1 explicitly registers the two personal-event probes and Deserialize.
// These published LibAce copies predate inline directives. Pin the reviewed
// contents (LF normalized) so a filename or an extra call cannot opt out.
// LibAce-Allods f662221 and the earlier versions in ModernActionBars cc0effe.
[[nodiscard]] bool registeredAceCopy(const fs::path& file, QStringView source) {
    if (source.isEmpty() ||
        (file.filename() != "AceEvent-3.0.lua" && file.filename() != "AceSerializer-3.0.lua"))
        return false;
    const auto digest =
        QCryptographicHash::hash(source.toUtf8().replace("\r\n", "\n"), QCryptographicHash::Sha256)
            .toHex();
    return digest == "1e1cb8e523c148daf2b3e74113d0bd0ace356535b11ebb8a0117693cc01fac62" ||
           digest == "294d9be0bd37fd64763abff142da13e6e32debc889dea6236fc0272e7929601d" ||
           digest == "f27ce096e6e0d2d760f4cba6cafbc1a3b5292042c9e4ca85aaf873449f3a8f52" ||
           digest == "eb530686d39be8a13730a94906fbdee98407654ad927e6606e925d1f9d7a52fa";
}

} // namespace

QStringView Token::literal() const {
    if (text.size() >= 2 && (text.front() == u'"' || text.front() == u'\'') &&
        text.back() == text.front())
        return text.sliced(1, text.size() - 2);
    if (text.startsWith(u'[')) {
        qsizetype level = 1;
        while (level < text.size() && text.at(level) == u'=')
            ++level;
        const auto delimiter = level + 1;
        if (delimiter <= text.size() / 2 && text.at(level) == u'[' &&
            text.at(text.size() - delimiter) == u']' && text.endsWith(u']') &&
            text.sliced(1, level - 1) == text.sliced(text.size() - level, level - 1)) {
            const auto value = text.sliced(delimiter, text.size() - 2 * delimiter);
            if (value.startsWith(u"\r\n") || value.startsWith(u"\n\r"))
                return value.sliced(2);
            if (value.startsWith(u'\n') || value.startsWith(u'\r'))
                return value.sliced(1);
            return value;
        }
    }
    return {};
}

QStringView Tokens::at(qsizetype index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= code.size())
        return {};
    return code.at(static_cast<std::size_t>(index)).text;
}

Tokens tokenize(QStringView s) {
    Tokens result;
    if (s.size() > kMaxSourceSize)
        return result;
    int line = 1;
    for (qsizetype i = 0; i < s.size();) {
        const auto start = i;
        const auto c = s.at(i++);
        if (c.isSpace() || c == QChar::ByteOrderMark) {
            if (c == u'\n')
                ++line;
            continue;
        }
        const bool comment = c == u'-' && i < s.size() && s.at(i) == u'-';
        if (comment) {
            ++i;
            const auto end = longEnd(s, i);
            if (end != i)
                i = end;
            else
                while (i < s.size() && s.at(i) != u'\n')
                    ++i;
        } else if (c == u'"' || c == u'\'') {
            while (i < s.size()) {
                const auto ch = s.at(i++);
                if (ch == c)
                    break;
                if (ch == u'\\' && i < s.size())
                    ++i;
            }
        } else if (c == u'[') {
            i = std::max(i, longEnd(s, start));
        } else if (c.isLetterOrNumber() || c == u'_') {
            while (i < s.size() && (s.at(i).isLetterOrNumber() || s.at(i) == u'_'))
                ++i;
        } else if (i < s.size() && (c == u'.' || c == u'=') && s.at(i) == c) {
            ++i;
        }
        const auto text = s.sliced(start, i - start);
        (comment ? result.comments : result.code)
            .push_back({.text = text, .offset = static_cast<int>(start), .line = line});
        line += static_cast<int>(text.count(u'\n'));
    }
    return result;
}

bool Policy::permits(QStringView name, int line) const {
    return !game || (name == u"pcall" ? pcallLines : xpcallLines).contains(line);
}

Policy policyFor(const fs::path& file, QStringView source) {
    Policy result;
    if (file.empty())
        return result;
    if (registeredAceCopy(file, source)) {
        result.game = false;
        return result;
    }
    const auto root = settingsRoot(file);
    if (root.empty())
        return result;
    std::error_code ec;
    const auto relative = fs::absolute(file, ec).lexically_normal().lexically_relative(root);
    const auto path = QString::fromStdString(pathToUtf8Generic(relative));
    if (path.startsWith(u"tools/allods-lua/"))
        result.game = false; // lint.sh excludes the gate's own Lua
    for (const auto& line : readText(root / ".allods-lint").split(u'\n')) {
        const auto parts = line.section(u'#', 0, 0).simplified().split(u' ');
        if (parts.size() == 2 &&
            (parts.front() == u"tests" || parts.front() == u"probe" ||
             parts.front() == u"exclude") &&
            path.startsWith(parts.last()))
            result.game = false;
    }
    if (!result.game || !source.contains(u"lua-exceptions.md#"))
        return result;
    const auto active = activeExceptions(root);
    static const QRegularExpression directive(QStringLiteral(
        R"(^--\s*luacheck:\s*read\s+globals\s+(x?pcall)\s+\(docs/lua-exceptions\.md#(\d+)(?:;[^\n]*)?\)\s*$)"));
    for (const auto& comment : tokenize(source).comments) {
        const auto m = directive.matchView(comment.text);
        if (m.hasMatch() && active.contains(m.captured(2)))
            (m.captured(1) == u"pcall" ? result.pcallLines : result.xpcallLines)
                .insert(comment.line);
    }
    return result;
}

QString explanation(QStringView name) {
    return QObject::tr("E.1: %1 is forbidden in game code. It hides widget errors and cannot catch "
                       "full API errors.")
        .arg(name);
}

// Resolve only the three names that affect E.1. A local is invisible to its
// own initializer. A named local function, in contrast, can recurse.
std::vector<Token> violations(QStringView source, const Policy& policy) {
    std::vector<Token> result;
    if (!policy.game || !source.contains(u"pcall"))
        return result;
    const auto tokens = tokenize(source);
    const auto word = [&](qsizetype i) { return tokens.at(i); };
    const auto count = static_cast<qsizetype>(tokens.code.size());
    struct Scope {
        QSet<QStringView> locals;
        QSet<QStringView> pending;
        int depth = 0;
    };
    std::vector<Scope> scopes(1);
    QSet<QStringView> globals;
    QSet<QStringView> loop;
    const auto local = [&](QStringView name) {
        return std::ranges::any_of(scopes,
                                   [name](const Scope& s) { return s.locals.contains(name); });
    };
    int depth = 0;
    for (qsizetype i = 0; i < count; ++i) {
        const auto w = word(i);
        const auto prev = word(i - 1);
        auto& scope = scopes.back();
        if (!scope.pending.empty() && depth == scope.depth && prev != u"=" && prev != u"," &&
            prev != u"." && prev != u"and" && prev != u"or" && prev != u"not" && prev != u".." &&
            (w == u";" || w == u"local" || w == u"return" || w == u"if" ||
             (!w.isEmpty() && (w.front().isLetter() || w.front() == u'_') && w != u"and" &&
              w != u"or"))) {
            scope.locals.unite(scope.pending);
            scope.pending.clear();
        }
        if (w == u"local" || w == u"const" || w == u"for") {
            if (word(i + 1) == u"function")
                continue;
            QSet<QStringView> names;
            while (i + 1 < count) {
                names.insert(word(++i));
                if (word(i + 1) != u",")
                    break;
                ++i;
            }
            if (w == u"for")
                loop = names;
            else if (word(i + 1) != u"=")
                scope.locals.unite(names);
            else {
                scope.pending = names;
                scope.depth = depth;
            }
            continue;
        }
        if (w == u"function") {
            if (word(i + 2) == u"(" && word(i + 1) != u"(") {
                const auto name = word(i + 1);
                if (prev == u"local")
                    scope.locals.insert(name);
                else if (!local(name))
                    globals.insert(name);
            }
            if (word(i + 1) == u"_G" && word(i + 2) == u"." && word(i + 4) == u"(" && !local(u"_G"))
                globals.insert(word(i + 3));
            scopes.emplace_back();
            while (i + 1 < count && word(i + 1) != u"(")
                ++i;
            if (i + 1 < count)
                ++i;
            while (i + 1 < count && word(i + 1) != u")")
                scopes.back().locals.insert(word(++i));
            if (i + 1 < count)
                ++i;
            continue;
        }
        if (w == u"end" || w == u"until" || w == u"else" || w == u"elseif") {
            if (scopes.size() > 1)
                scopes.pop_back();
        }
        if (w == u"do" || w == u"then" || w == u"repeat" || w == u"else") {
            scopes.emplace_back();
            if (w == u"do")
                scopes.back().locals.swap(loop);
        }
        if (w == u"(" || w == u"{" || w == u"[")
            ++depth;
        if (w == u")" || w == u"}" || w == u"]")
            --depth;

        auto token = tokens.code.at(static_cast<std::size_t>(i));
        const bool indexed = prev == u"[" && word(i + 1) == u"]";
        const bool viaGlobal = (indexed || prev == u"." || prev == u":") && word(i - 2) == u"_G" &&
                               word(i - 3) != u"." && !local(u"_G");
        if (viaGlobal && indexed && !token.literal().isNull()) {
            token.text = token.literal();
            token.offset += static_cast<int>((w.size() - token.text.size()) / 2);
        } else if (prev == u"." || prev == u":") {
            if (!viaGlobal)
                continue;
        } else if (local(w)) {
            continue;
        }
        if (token.text != u"pcall" && token.text != u"xpcall")
            continue;
        const auto after = i + (indexed && viaGlobal ? 2 : 1);
        if (word(after) == u"=") {
            if (word(after + 1) == u"function" && prev != u"{" && prev != u",")
                globals.insert(token.text);
            continue;
        }
        if (!globals.contains(token.text) && !policy.permits(token.text, token.line))
            result.push_back(token);
    }
    return result;
}

std::expected<QByteArray, QString> releaseSource(const QByteArray& bytes) {
    if (bytes.size() > kMaxSourceSize)
        return std::unexpected(QObject::tr("Lua source is too large to analyze"));
    if (!bytes.contains("--@debug") && !bytes.contains("--@end"))
        return bytes;
    // Latin-1 maps one byte to one unit even for CP1251 and invalid UTF-8.
    const auto text = QString::fromLatin1(bytes);
    const auto tokens = tokenize(text);
    const qsizetype offset = bytes.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    QByteArray result = bytes.first(offset);
    int level = 0;
    std::size_t comment = 0;
    for (qsizetype start = offset; start < bytes.size();) {
        auto end = bytes.indexOf('\n', start);
        if (end < 0)
            end = bytes.size();
        bool remove = level > 0;
        while (comment < tokens.comments.size() && tokens.comments.at(comment).offset < end) {
            const auto& t = tokens.comments.at(comment++);
            const auto body = t.text.trimmed();
            if (body.contains(u'\n') || body.startsWith(u"--["))
                continue;
            const auto prefix = QStringView(text).sliced(start, t.offset - start).trimmed();
            if (body == u"--@debug" && prefix.isEmpty()) {
                ++level;
                remove = true;
            } else if (body == u"--@end" && prefix.isEmpty()) {
                if (--level < 0)
                    return std::unexpected(QObject::tr("Unexpected --@end at line %1").arg(t.line));
                remove = true;
            } else if (body.endsWith(u"--@debug")) {
                remove = true;
            }
        }
        if (!remove)
            result += bytes.sliced(start, end - start);
        else if (end > start && bytes.at(end - 1) == '\r')
            result += '\r';
        if (end < bytes.size())
            result += '\n';
        start = end + 1;
    }
    if (level != 0)
        return std::unexpected(QObject::tr("Missing --@end for --@debug"));
    return result;
}

} // namespace aoui::io::lua
