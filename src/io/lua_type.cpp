#include "io/lua_type.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

#include <QChar>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace aoui::io {
namespace {

// The words the cards use for Lua's own types, lower-cased, and what each is.
struct BuiltinSpelling {
    QStringView spelling;
    QStringView lua;
};

// The misspellings ("boolen", "num") are the cards' own. `true` and `false`
// stay literals: "FormSafe or false or nil" narrows to FormSafe once a caller
// has tested it, which "FormSafe|boolean" would not.
constexpr std::array kBuiltins{
    BuiltinSpelling{.spelling = u"any", .lua = u"any"},
    BuiltinSpelling{.spelling = u"any type", .lua = u"any"},
    BuiltinSpelling{.spelling = u"any value", .lua = u"any"},
    BuiltinSpelling{.spelling = u"bool", .lua = u"boolean"},
    BuiltinSpelling{.spelling = u"boolean", .lua = u"boolean"},
    BuiltinSpelling{.spelling = u"boolen", .lua = u"boolean"},
    BuiltinSpelling{.spelling = u"double", .lua = u"number"},
    BuiltinSpelling{.spelling = u"false", .lua = u"false"},
    BuiltinSpelling{.spelling = u"float", .lua = u"number"},
    BuiltinSpelling{.spelling = u"function", .lua = u"function"},
    BuiltinSpelling{.spelling = u"int", .lua = u"integer"},
    BuiltinSpelling{.spelling = u"int64", .lua = u"integer"},
    BuiltinSpelling{.spelling = u"integer", .lua = u"integer"},
    BuiltinSpelling{.spelling = u"nil", .lua = u"nil"},
    BuiltinSpelling{.spelling = u"num", .lua = u"number"},
    BuiltinSpelling{.spelling = u"number", .lua = u"number"},
    BuiltinSpelling{.spelling = u"string", .lua = u"string"},
    BuiltinSpelling{.spelling = u"table", .lua = u"table"},
    BuiltinSpelling{.spelling = u"true", .lua = u"true"},
    BuiltinSpelling{.spelling = u"userdata", .lua = u"userdata"},
    BuiltinSpelling{.spelling = u"любое значение", .lua = u"any"},
    BuiltinSpelling{.spelling = u"любой тип", .lua = u"any"},
    BuiltinSpelling{.spelling = u"функция", .lua = u"function"},
    BuiltinSpelling{.spelling = u"число", .lua = u"number"},
    BuiltinSpelling{.spelling = u"строка", .lua = u"string"},
    BuiltinSpelling{.spelling = u"таблица", .lua = u"table"},
};

[[nodiscard]] std::optional<QStringView> builtin(QStringView lower) {
    const auto* const found = std::ranges::find(kBuiltins, lower, &BuiltinSpelling::spelling);
    if (found == kBuiltins.end())
        return std::nullopt;
    return found->lua;
}

// What the parenthesised remarks of a type said.
struct Remarks {
    Optionality optionality = Optionality::Required;
    bool integer = false;
    bool indexed = false;
};

struct Stripped {
    QString text;
    Remarks remarks;
};

// Surrounding blanks and the punctuation a sentence leaves behind
// ("WString.", "table,", "table or nil:").
[[nodiscard]] QString trimmedType(QStringView text) {
    QString out = text.trimmed().toString();
    while (!out.isEmpty() && QStringView(u".,:;").contains(out.back())) {
        out.chop(1);
        out = out.trimmed();
    }
    return out;
}

[[nodiscard]] bool describesSequence(QStringView words) {
    static const QRegularExpression kSequence(
        QStringLiteral(R"(\b(?:индексаци|индексир|спис(?:ок|к)|массив))"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return kSequence.matchView(words).hasMatch();
}

void readRemark(QStringView remark, Remarks& into) {
    static const QRegularExpression kInteger(QStringLiteral(R"(\b(int|int64|integer|целое)\b)"),
                                             QRegularExpression::CaseInsensitiveOption |
                                                 QRegularExpression::UseUnicodePropertiesOption);
    const QString lower = remark.toString().toLower();
    const bool neverNil = lower.contains(QStringLiteral("not nil")) ||
                          lower.contains(QStringLiteral("не nil")) ||
                          lower.contains(QStringLiteral("не может быть nil"));
    if (!neverNil && lower.contains(QStringLiteral("nil")))
        into.optionality = Optionality::Optional;
    if (kInteger.match(lower).hasMatch())
        into.integer = true;
    into.indexed = into.indexed || describesSequence(remark);
}

// Takes the parenthesised remarks out of a type and reads them; a bracketed
// range ("[ 0, 1 ]") is a remark too. A group left open drops the rest of the
// text: it is prose that ran past the type. So does a comma outside a group
// ("number (int), идентификатор слота").
[[nodiscard]] Stripped withoutRemarks(QStringView text) {
    Stripped out;
    QString remark;
    int depth = 0;
    for (const QChar c : text) {
        if (depth == 0 && c == u',')
            break;
        if (c == u'(' || c == u'[') {
            if (depth++ == 0)
                remark.clear();
            else
                remark += c;
        } else if ((c == u')' || c == u']') && depth > 0) {
            if (--depth == 0) {
                readRemark(remark, out.remarks);
                // Client cards also spell a sequence as "table[1] of tables".
                const auto index = QStringView(remark).trimmed();
                if (c == u']' && (index == u"0" || index == u"1"))
                    out.remarks.indexed = true;
            } else
                remark += c;
        } else if (depth > 0) {
            remark += c;
        } else {
            out.text += c;
        }
    }
    return out;
}

[[nodiscard]] bool isIdentifier(QStringView word) {
    return !word.isEmpty() && !word.front().isDigit() && std::ranges::all_of(word, [](QChar c) {
        return (c.unicode() < 0x80 && c.isLetterOrNumber()) || c == u'_';
    });
}

// One alternative of a type: a name, `nil`, or `any`.
struct Alternative {
    enum class Kind : std::uint8_t { Name, Nil, Any };
    Kind kind = Kind::Name;
    QString name;
};

[[nodiscard]] std::expected<Alternative, TypeError>
readAlternative(QStringView token, const Remarks& remarks, const TypeVocabulary& vocabulary,
                QStringView description) {
    const QString word = trimmedType(token);
    const QString lower = word.toLower();
    if (word.isEmpty())
        return std::unexpected(TypeError{.reason = TypeError::Reason::Empty, .spelling = word});

    // "table of ObjectId", "массив number": an array of what follows.
    static const QRegularExpression kListOf(
        QStringLiteral(
            R"(^(?:(?:table|list|array|таблица|список|массив)\s+(?:of|из)|массив|список)\s+(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (const QRegularExpressionMatch list = kListOf.match(word); list.hasMatch()) {
        if (list.capturedView(1).compare(u"tables", Qt::CaseInsensitive) == 0) {
            const bool genericTable = lower.startsWith(u"table") || lower.startsWith(u"таблица");
            const bool sequence =
                !genericTable || remarks.indexed || describesSequence(description);
            return Alternative{.kind = Alternative::Kind::Name,
                               .name =
                                   sequence ? QStringLiteral("table[]") : QStringLiteral("table")};
        }
        const std::expected<LuaType, TypeError> element =
            parseLuaType(list.capturedView(1), vocabulary);
        if (element.has_value() && element->alternatives.size() == 1 &&
            element->optionality == Optionality::Required)
            return Alternative{.kind = Alternative::Kind::Name,
                               .name = element->alternatives.front() + QStringLiteral("[]")};
        return Alternative{.kind = Alternative::Kind::Name, .name = QStringLiteral("table")};
    }
    // "table with fields", "таблица с полями": a table all the same.
    if (lower.startsWith(QStringLiteral("table ")) || lower.startsWith(QStringLiteral("таблица ")))
        return Alternative{.kind = Alternative::Kind::Name, .name = QStringLiteral("table")};

    if (const std::optional<QStringView> lua = builtin(lower)) {
        if (*lua == QStringView(u"any"))
            return Alternative{.kind = Alternative::Kind::Any, .name = {}};
        if (*lua == QStringView(u"nil"))
            return Alternative{.kind = Alternative::Kind::Nil, .name = {}};
        if (*lua == QStringView(u"number") && remarks.integer)
            return Alternative{.kind = Alternative::Kind::Name, .name = QStringLiteral("integer")};
        return Alternative{.kind = Alternative::Kind::Name, .name = lua->toString()};
    }
    if (std::optional<QString> known = vocabulary.find(word))
        return Alternative{.kind = Alternative::Kind::Name, .name = std::move(*known)};
    if (isIdentifier(word) && word.front().isUpper())
        return Alternative{.kind = Alternative::Kind::Name, .name = word};
    return std::unexpected(TypeError{.reason = TypeError::Reason::Unknown, .spelling = word});
}

} // namespace

QString LuaType::render() const {
    if (alternatives.isEmpty())
        return QStringLiteral("any");
    if (optionality == Optionality::Required)
        return alternatives.join(u'|');
    const QString joined = alternatives.join(u'|');
    return alternatives.size() == 1 ? joined + u'?' : u'(' + joined + QStringLiteral(")?");
}

void TypeVocabulary::add(const QString& name) {
    const QString folded = name.toLower();
    if (!byFoldedName_.contains(folded))
        byFoldedName_.insert(folded, name);
}

std::optional<QString> TypeVocabulary::find(QStringView spelling) const {
    const auto found = byFoldedName_.constFind(spelling.toString().toLower());
    if (found == byFoldedName_.constEnd())
        return std::nullopt;
    return *found;
}

std::expected<LuaType, TypeError>
parseLuaType(QStringView spelling, const TypeVocabulary& vocabulary, QStringView description) {
    const Stripped stripped = withoutRemarks(spelling);
    const QString text = trimmedType(stripped.text);
    if (text.isEmpty())
        return std::unexpected(
            TypeError{.reason = TypeError::Reason::Empty, .spelling = spelling.toString()});

    static const QRegularExpression kSeparator(QStringLiteral(R"(\s+(?:or|или)\s+|\s*[/|]\s*)"),
                                               QRegularExpression::CaseInsensitiveOption);
    LuaType type;
    type.optionality = stripped.remarks.optionality;
    bool sawNil = false;
    for (const QString& token : text.split(kSeparator, Qt::SkipEmptyParts)) {
        const std::expected<Alternative, TypeError> alternative =
            readAlternative(token, stripped.remarks, vocabulary, description);
        if (!alternative.has_value())
            return std::unexpected(
                TypeError{.reason = alternative.error().reason, .spelling = spelling.toString()});
        switch (alternative->kind) {
        case Alternative::Kind::Any:
            return LuaType{.alternatives = {QStringLiteral("any")},
                           .optionality = Optionality::Required};
        case Alternative::Kind::Nil:
            sawNil = true;
            break;
        case Alternative::Kind::Name:
            if (!type.alternatives.contains(alternative->name))
                type.alternatives.append(alternative->name);
            break;
        }
    }
    if (sawNil) {
        if (type.alternatives.isEmpty())
            type.alternatives.append(QStringLiteral("nil"));
        else
            type.optionality = Optionality::Optional;
    }
    return type;
}

} // namespace aoui::io
