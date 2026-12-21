#include "io/api_card.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "io/api_docs.h"
#include "io/lua_type.h"

namespace aoui::io {
namespace {

// A card documents at most this many return values; past it, lines are prose.
constexpr qsizetype kMaxReturns = 4;

// The machine-readable block of a card: the first ```text fence with a
// "-- header" line in it, else the first fence (type and enum cards list
// their fields and values with no header). A fence before the one with
// headers is an illustration (unit.GetPlayerValuedObject shows what the
// object holds first); later fences are examples.
[[nodiscard]] QStringList definitionLines(const QString& markdown) {
    static const QString kFence = QStringLiteral("```text");
    static const QString kClose = QStringLiteral("```");
    std::optional<QStringList> first;
    for (qsizetype fence = markdown.indexOf(kFence); fence >= 0;) {
        const qsizetype start = markdown.indexOf(u'\n', fence);
        if (start < 0)
            break;
        const qsizetype end = markdown.indexOf(kClose, start);
        QStringList lines = markdown.mid(start + 1, end < 0 ? -1 : end - start - 1).split(u'\n');
        if (std::ranges::any_of(
                lines, [](const QString& line) { return line.startsWith(QStringLiteral("--")); }))
            return lines;
        if (!first.has_value())
            first = std::move(lines);
        if (end < 0)
            break;
        fence = markdown.indexOf(kFence, end + kClose.size());
    }
    return first.value_or(QStringList{});
}

// The block cut at its "-- header" lines.
struct Sections {
    QStringList library;
    QStringList declaration;
    QStringList owner;
    QStringList parameters;
    QStringList optionalParameters; // "-- необязательные параметры"
    QStringList returns;
    QStringList returnFields; // "-- поля возвращаемой таблицы"
    bool hasReturns = false;
    bool returnsAbsent = false; // "-- возвращаемое значение отсутствует"
};

// What a returns header says after its own words: "-- возвращаемые значения:
// table or nil (только при ошибке), поля" starts the list on the header line.
[[nodiscard]] QString returnsHeaderTail(const QString& line) {
    static const QRegularExpression kHeader(
        QStringLiteral(
            R"(^--\s*(?:(?:возвращаем|выходн)\w*\s+значени\w*|возвращает)\s*[:\-–—]*\s*(.*)$)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QRegularExpressionMatch match = kHeader.match(line);
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

[[nodiscard]] Sections sectionsOf(const QStringList& lines) {
    Sections sections;
    QStringList* current = nullptr;
    for (const QString& line : lines) {
        // "--{ часть таблицы, реализованная только для UI" ... "--}" brackets
        // lines of the section it stands in; it starts none.
        if (line.startsWith(QStringLiteral("--{")) || line.startsWith(QStringLiteral("--}")))
            continue;
        if (!line.startsWith(QStringLiteral("--"))) {
            if (current != nullptr)
                current->append(line);
            continue;
        }
        QString key = line.mid(2).trimmed().toLower();
        while (!key.isEmpty() && QStringView(u":- ").contains(key.back()))
            key.chop(1);
        current = nullptr;
        if (key.startsWith(QStringLiteral("библиотека"))) {
            current = &sections.library;
        } else if (key.startsWith(QStringLiteral("объявление")) ||
                   key.startsWith(QStringLiteral("семантика"))) {
            current = &sections.declaration;
        } else if (key.startsWith(QStringLiteral("класс"))) {
            current = &sections.owner;
        } else if (key.startsWith(QStringLiteral("необязательн"))) {
            current = &sections.optionalParameters;
        } else if (key.contains(QStringLiteral("параметр")) ||
                   key.contains(QStringLiteral("аргумент"))) {
            // "-- входные параметры отсутствуют" is followed by the one
            // value SetClipContent does take: the lines decide, not the header.
            current = &sections.parameters;
        } else if (key.startsWith(QStringLiteral("возвращ")) ||
                   key.startsWith(QStringLiteral("выходн"))) {
            sections.hasReturns = true;
            sections.returnsAbsent =
                key.contains(QStringLiteral("отсутств")) || key.endsWith(QStringLiteral(" нет"));
            current = &sections.returns;
            if (const QString tail = returnsHeaderTail(line); !tail.isEmpty())
                current->append(tail);
        } else if (key.startsWith(QStringLiteral("поля"))) {
            current = &sections.returnFields;
        }
    }
    return sections;
}

// The argument names of "function Name( a, b )" or of a title "lib.Name( a, b )".
struct Signature {
    QString name;
    QStringList arguments;
};

[[nodiscard]] std::optional<Signature> signatureIn(const QString& text) {
    static const QRegularExpression kSignature(
        QStringLiteral(R"((?:function\s+)?(?:[\w.]+[.:])?([A-Za-z_]\w*)\s*\(([^)]*)\))"));
    const QRegularExpressionMatch match = kSignature.match(text);
    if (!match.hasMatch())
        return std::nullopt;
    Signature signature{.name = match.captured(1), .arguments = {}};
    for (const QString& argument : match.captured(2).split(u',', Qt::SkipEmptyParts)) {
        const QString name = argument.trimmed();
        if (!name.isEmpty())
            signature.arguments.append(name);
    }
    return signature;
}

// "TYPE - what it is": the type and its description, cut at the first dash
// that stands between blanks (an em or en dash counts), at a "--" however it
// is spaced, or at a dash stuck to a closing remark ("number( int )- цена").
[[nodiscard]] std::pair<QString, QString> typeAndDoc(QStringView text) {
    static const QRegularExpression kSeparator(
        QStringLiteral(R"(\s*--\s*|\s+[-–—]\s+|(?<=\))\s*[-–—]\s+)"));
    const QRegularExpressionMatch match = kSeparator.matchView(text);
    if (!match.hasMatch())
        return {text.trimmed().toString(), QString()};
    return {text.first(match.capturedStart()).trimmed().toString(),
            text.sliced(match.capturedEnd()).trimmed().toString()};
}

// Reads a type; a spelling it cannot read is unknown, and is kept for the report.
[[nodiscard]] LuaType readType(QStringView spelling, QStringView doc, const TypeVocabulary& types,
                               QStringList& unread) {
    std::expected<LuaType, TypeError> type = parseLuaType(spelling, types, doc);
    if (type.has_value())
        return std::move(*type);
    if (type.error().reason == TypeError::Reason::Unknown)
        unread.append(type.error().spelling);
    return LuaType{};
}

// A description that says the value may be nil although the type column
// does not: "идентификатор цели или nil, если цели нет", "Иначе nil".
[[nodiscard]] bool describesNil(const QString& doc) {
    static const QRegularExpression kNil(
        QStringLiteral(R"((?:или|or|иначе|либо)\s+nil\b|\bnil,?\s+если\b|может\s+быть\s+nil)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return kNil.match(doc).hasMatch();
}

// A description that says the value may be left out.
[[nodiscard]] bool describesDefault(const QString& doc) {
    const QString lower = doc.toLower();
    return lower.contains(QStringLiteral("по умолчанию")) ||
           lower.contains(QStringLiteral("необязательн")) ||
           lower.contains(QStringLiteral("опционал"));
}

// A known type the description widens with nil -- unless the type column
// says "(not nil)" in so many words: avatar.GetId is "ObjectId (not nil)",
// whatever its TODO about script start says.
void widenWithDocumentedNil(LuaType& type, QStringView spelling, const QString& doc) {
    const bool promisedNotNil = spelling.contains(u"not nil", Qt::CaseInsensitive) ||
                                spelling.contains(u"не nil", Qt::CaseInsensitive);
    if (!type.isUnknown() && !promisedNotNil && describesNil(doc))
        type.optionality = Optionality::Optional;
}

[[nodiscard]] qsizetype indentOf(const QString& line) {
    qsizetype indent = 0;
    while (indent < line.size() && line.at(indent).isSpace())
        ++indent;
    return indent;
}

// One line of a parameters section. The name is empty for a line that gives
// only a type ("boolean - true, если обрезать"): it can stand for an argument
// by position alone. An indented line is a field of the value above it,
// unless it names an argument outright.
enum class Placement : std::uint8_t { TopLevel, Indented };

struct DocumentedValue {
    ApiValue value;
    Placement placement = Placement::TopLevel;
};

// A word of Lua's own types ("boolean", "number"): a class name spelled in
// lower case ("uniqueId") is a parameter's name, not its type.
[[nodiscard]] bool isBuiltinTypeWord(const QString& word) {
    const std::expected<LuaType, TypeError> type = parseLuaType(word, TypeVocabulary{});
    return type.has_value() && !word.isEmpty() && word.front().isLower();
}

void appendDocumented(std::vector<DocumentedValue>& into, const QStringList& lines,
                      Optionality optionality, const TypeVocabulary& types, QStringList& unread) {
    static const QRegularExpression kParameter(
        QStringLiteral(R"(^\s*(\.\.\.|[A-Za-z_]\w*)\s*(:|\s[-–—]+\s)\s*(.*)$)"));
    for (const QString& line : lines) {
        const QRegularExpressionMatch match = kParameter.match(line);
        if (!match.hasMatch())
            continue;
        const Placement placement = indentOf(line) > 0 ? Placement::Indented : Placement::TopLevel;
        // An indented line is prose about the value above more often than a
        // parameter: what it fails to read is not worth a report line.
        QStringList ignored;
        QStringList& unreadHere = placement == Placement::TopLevel ? unread : ignored;
        QString name = match.captured(1);
        auto [spelling, doc] = typeAndDoc(match.capturedView(3));
        LuaType type;
        if (placement == Placement::TopLevel && match.capturedView(2) != u":" &&
            isBuiltinTypeWord(name)) {
            // "boolean - true, если обрезать": the line starts with its type.
            doc = match.captured(3).trimmed();
            type = readType(name, doc, types, unreadHere);
            name.clear();
        } else {
            type = readType(spelling, doc, types, unreadHere);
        }
        if (name == u"self")
            continue;
        if (!type.isUnknown() && (optionality == Optionality::Optional || describesDefault(doc)))
            type.optionality = Optionality::Optional;
        widenWithDocumentedNil(type, spelling, doc);
        into.push_back(DocumentedValue{
            .value = ApiValue{.name = std::move(name), .type = std::move(type), .doc = doc},
            .placement = placement});
    }
}

[[nodiscard]] std::vector<DocumentedValue>
documentedParameters(const Sections& sections, const TypeVocabulary& types, QStringList& unread) {
    std::vector<DocumentedValue> documented;
    appendDocumented(documented, sections.parameters, Optionality::Required, types, unread);
    appendDocumented(documented, sections.optionalParameters, Optionality::Optional, types, unread);
    return documented;
}

// The card's own entries over the page it defers to, in the page's order:
// PlayFadeEffect types `start` and `finish`, the template documents the rest.
[[nodiscard]] std::vector<DocumentedValue> overlaid(std::vector<DocumentedValue> own,
                                                    std::vector<DocumentedValue> deferred) {
    std::vector<DocumentedValue> merged;
    merged.reserve(own.size() + deferred.size());
    for (DocumentedValue& entry : deferred) {
        const auto mine = std::ranges::find_if(own, [&entry](const DocumentedValue& candidate) {
            return !candidate.value.name.isEmpty() && candidate.value.name == entry.value.name;
        });
        if (mine != own.end()) {
            merged.push_back(std::move(*mine));
            own.erase(mine);
        } else {
            merged.push_back(std::move(entry));
        }
    }
    for (DocumentedValue& entry : own)
        merged.push_back(std::move(entry));
    return merged;
}

// The documented entry of each declared argument: by name, then by name
// ignoring case, then -- when the card documents exactly as many top-level
// values as the declaration takes -- by position (spellLib.GetCooldown(
// SpellId ) documents `id`; avatar.ArrangeContainerItems documents
// `container` for `containerType`).
[[nodiscard]] std::vector<ApiValue>
matchedParameters(const QStringList& arguments, const std::vector<DocumentedValue>& documented) {
    std::vector<const ApiValue*> positional;
    for (const DocumentedValue& entry : documented)
        if (entry.placement == Placement::TopLevel)
            positional.push_back(&entry.value);
    const bool byPosition = std::ssize(positional) == arguments.size();

    std::vector<ApiValue> params;
    params.reserve(static_cast<std::size_t>(arguments.size()));
    for (std::size_t at = 0; const QString& argument : arguments) {
        const auto named = [&argument](Qt::CaseSensitivity sensitivity) {
            return [&argument, sensitivity](const DocumentedValue& entry) {
                return !entry.value.name.isEmpty() &&
                       entry.value.name.compare(argument, sensitivity) == 0;
            };
        };
        auto found = std::ranges::find_if(documented, named(Qt::CaseSensitive));
        if (found == documented.end())
            found = std::ranges::find_if(documented, named(Qt::CaseInsensitive));
        ApiValue param{.name = argument, .type = {}, .doc = {}};
        if (found != documented.end()) {
            param.type = found->value.type;
            param.doc = found->value.doc;
        } else if (byPosition) {
            const ApiValue& entry = *positional.at(at);
            param.type = entry.type;
            param.doc = entry.doc;
        }
        params.push_back(std::move(param));
        ++at;
    }
    return params;
}

// "name: TYPE - what it is": a field of a documented table, or a named value.
const QRegularExpression& namedLine() {
    static const QRegularExpression kNamed(QStringLiteral(R"(^\s*([A-Za-z_]\w*)\s*:\s*(.+)$)"));
    return kNamed;
}

[[nodiscard]] std::optional<ApiValue> fieldOn(const QString& line, const TypeVocabulary& types,
                                              QStringList& unread) {
    const QRegularExpressionMatch match = namedLine().match(line);
    if (!match.hasMatch())
        return std::nullopt;
    const auto [spelling, doc] = typeAndDoc(match.capturedView(2));
    LuaType type = readType(spelling, doc, types, unread);
    widenWithDocumentedNil(type, spelling, doc);
    return ApiValue{.name = match.captured(1), .type = std::move(type), .doc = doc};
}

// A Lua scalar: what a value with fields of its own cannot be, whatever the
// card's type column says (unit.GetPvPFlagInfo: "timeLeft: boolean or nil
// ... Поля: h, m, s, overallMs").
[[nodiscard]] bool isScalar(const LuaType& type) {
    static const QStringList kScalars{QStringLiteral("boolean"), QStringLiteral("integer"),
                                      QStringLiteral("number"),  QStringLiteral("string"),
                                      QStringLiteral("true"),    QStringLiteral("false")};
    return !type.isUnknown() && std::ranges::all_of(type.alternatives, [](const QString& name) {
        return kScalars.contains(name);
    });
}

// The fields at the shallowest indent of `lines`. Deeper lines describe a
// field's own fields: the stubs stop one level down, and only learn from them
// that the field is a table.
void appendFields(std::vector<ApiValue>& into, const QStringList& lines,
                  const TypeVocabulary& types, QStringList& unread) {
    qsizetype fieldIndent = -1;
    std::optional<std::size_t> last;
    for (const QString& line : lines) {
        if (line.trimmed().isEmpty())
            continue;
        const qsizetype indent = indentOf(line);
        if (fieldIndent < 0)
            fieldIndent = indent;
        if (indent > fieldIndent) {
            if (last.has_value()) {
                auto& field = into.at(*last);
                if (isScalar(field.type) &&
                    !field.doc.contains(QStringLiteral("варианты"), Qt::CaseInsensitive))
                    field.type.alternatives = {QStringLiteral("table")};
            }
            continue;
        }
        if (indent < fieldIndent)
            continue;
        last.reset();
        if (std::optional<ApiValue> field = fieldOn(line, types, unread)) {
            last = into.size();
            into.push_back(std::move(*field));
        }
    }
}

[[nodiscard]] bool isOnlyNil(const LuaType& type) {
    return type.alternatives == QStringList{QStringLiteral("nil")};
}

// A card can document the fields of a record or those of each row of a list.
[[nodiscard]] bool takesRecordFields(const LuaType& type) {
    return type.alternatives.contains(QStringLiteral("table")) ||
           type.alternatives.contains(QStringLiteral("table[]"));
}

// The first comma outside brackets: "table (hash_map<buffId, buffInfo>). Ключи"
// has none, "number (int), идентификатор" has one after the type.
[[nodiscard]] qsizetype topLevelComma(QStringView text) {
    int depth = 0;
    for (qsizetype at = 0; at < text.size(); ++at) {
        const QChar c = text.at(at);
        if (c == u'(' || c == u'[' || c == u'<')
            ++depth;
        else if ((c == u')' || c == u']' || c == u'>') && depth > 0)
            --depth;
        else if (c == u',' && depth == 0)
            return at;
    }
    return -1;
}

// "id: ObjectId ... position: GamePosition" with no value line above: the
// card lists the fields of the one table the function answers
// (cartographer.GetSosInfo, avatar.GetLootBagSlots).
[[nodiscard]] bool listsFieldsOnly(const QStringList& lines) {
    qsizetype named = 0;
    for (const QString& line : lines) {
        if (line.trimmed().isEmpty() || indentOf(line) > 0)
            continue;
        if (!namedLine().match(line).hasMatch())
            return false;
        ++named;
    }
    return named >= 2;
}

[[nodiscard]] std::vector<ApiReturn>
documentedReturns(const Sections& sections, const TypeVocabulary& types, QStringList& unread) {
    std::vector<ApiReturn> returns;
    if (!sections.hasReturns || sections.returnsAbsent)
        return returns;
    if (listsFieldsOnly(sections.returns)) {
        ApiReturn table{.type = LuaType{.alternatives = {QStringLiteral("table")},
                                        .optionality = Optionality::Required},
                        .doc = {},
                        .fields = {}};
        appendFields(table.fields, sections.returns, types, unread);
        returns.push_back(std::move(table));
        return returns;
    }
    QStringList fieldLines;
    for (const QString& line : sections.returns) {
        const QString text = line.trimmed();
        if (text.isEmpty())
            continue;
        const QString lower = text.toLower();
        if (returns.empty() && (lower.startsWith(QStringLiteral("нет")) ||
                                lower.startsWith(QStringLiteral("отсутств"))))
            return returns;

        const QRegularExpressionMatch named = namedLine().match(text);
        // An indented line, or a named one under a table ("-- возвращаемые
        // значения - таблица:" then "base: number"), is a field of that table.
        if (!returns.empty() &&
            (indentOf(line) > 0 || (named.hasMatch() && takesRecordFields(returns.back().type)))) {
            fieldLines.append(line);
            continue;
        }

        // A value: "TYPE - what", "TYPE, поля:", or "name: TYPE - what".
        const QString body = named.hasMatch() ? named.captured(2) : text;
        auto [spelling, doc] = typeAndDoc(body);
        if (const qsizetype comma = topLevelComma(spelling); comma >= 0) {
            doc = spelling.mid(comma + 1).trimmed() + (doc.isEmpty() ? QString() : u' ' + doc);
            spelling.truncate(comma);
        }
        LuaType type = readType(spelling, doc, types, unread);
        widenWithDocumentedNil(type, spelling, doc);

        if (!returns.empty()) {
            ApiReturn& last = returns.back();
            if (isOnlyNil(last.type) && !type.isUnknown() && !isOnlyNil(type)) {
                // "nil, если такого умения нет" then "table, если есть": one
                // value, sometimes absent.
                type.optionality = Optionality::Optional;
                last.type = std::move(type);
                last.doc = doc;
                continue;
            }
            // "nil - если ..." after the first value is its other outcome,
            // not a second value.
            if (isOnlyNil(type) || lower.startsWith(QStringLiteral("или")) ||
                lower.startsWith(QStringLiteral("nil"))) {
                last.type.optionality = Optionality::Optional;
                continue;
            }
            if (std::ssize(returns) >= kMaxReturns)
                break;
            appendFields(last.fields, fieldLines, types, unread);
            fieldLines.clear();
        }
        returns.push_back(ApiReturn{.type = std::move(type), .doc = doc, .fields = {}});
    }
    if (returns.empty())
        return returns;
    appendFields(returns.back().fields, fieldLines, types, unread);
    // "-- поля возвращаемой таблицы" belong to the first table answered.
    const auto table = std::ranges::find_if(
        returns, [](const ApiReturn& value) { return takesRecordFields(value.type); });
    if (table != returns.end())
        appendFields(table->fields, sections.returnFields, types, unread);
    return returns;
}

// The slot card describes two outcomes of one return value. The occupied
// slot's optional fields use an asterisk instead of "or nil".
[[nodiscard]] ApiReturn slotInfoReturn(const Sections& sections, const TypeVocabulary& types,
                                       QStringList& unread) {
    ApiReturn result{.type = LuaType{.alternatives = {QStringLiteral("table")}},
                     .doc = {}, .fields = {}};
    for (const auto& line : sections.returns) {
        auto text = line.trimmed();
        if (text.startsWith(u'*'))
            text.remove(0, 1);
        auto field = fieldOn(text, types, unread);
        if (!field)
            continue;
        if (field->name == u"enabled") {
            field->type.alternatives = {QStringLiteral("boolean")};
            const auto prior = std::ranges::find(result.fields, field->name, &ApiValue::name);
            if (prior != result.fields.end()) {
                prior->doc = std::move(field->doc);
                continue;
            }
        } else {
            field->type.optionality = Optionality::Optional;
            if (field->name == u"id")
                field->type.alternatives = {QStringLiteral("ObjectId")};
        }
        result.fields.push_back(std::move(*field));
    }
    return result;
}

// "avatar" out of "Avatar", "itemLib" out of "ItemLib": the library a stem names.
[[nodiscard]] QString libraryOfStem(const QString& stem) {
    if (stem.isEmpty())
        return {};
    return stem.front().toLower() + stem.mid(1);
}

struct Owner {
    OwnerKind kind = OwnerKind::Global;
    QString name;
};

[[nodiscard]] QString classOfStem(const QString& stem, const QSet<QString>& valueClasses) {
    return valueClasses.contains(stem) ? stem : stem + QStringLiteral("Safe");
}

[[nodiscard]] Owner ownerOf(const ApiSymbolDoc& card, const Sections& sections, bool isMethod,
                            const CardContext& context) {
    if (!card.lib.isEmpty())
        return Owner{.kind = OwnerKind::Library, .name = card.lib};
    // The library the block names. "lib_Base (builtin#31)" names none: it is
    // how the base-library cards (apitype) say "a global".
    static const QRegularExpression kLibrary(QStringLiteral(R"(^[A-Za-z_]\w*$)"));
    for (const QString& line : sections.library) {
        const QString library = line.trimmed();
        if (library.isEmpty())
            continue;
        if (kLibrary.match(library).hasMatch())
            return Owner{.kind = OwnerKind::Library, .name = library};
        break;
    }

    // The file stem is <Owner><Name>: WidgetGetChildChecked, Sound2DLuaPlay.
    const QString stem =
        card.file.endsWith(card.name) ? card.file.chopped(card.name.size()) : QString();
    const bool ownedByEveryWidget =
        sections.owner.join(u' ').contains(QStringLiteral("всех типов виджетов"));
    if (isMethod || !sections.owner.isEmpty()) {
        if (ownedByEveryWidget || stem.isEmpty())
            return Owner{.kind = OwnerKind::Class, .name = QStringLiteral("WidgetSafe")};
        return Owner{.kind = OwnerKind::Class, .name = classOfStem(stem, context.valueClasses)};
    }
    if (stem.isEmpty())
        return Owner{.kind = OwnerKind::Global, .name = {}};
    if (const QString library = libraryOfStem(stem); context.libraries.contains(library))
        return Owner{.kind = OwnerKind::Library, .name = library};
    // A method whose card forgot `self` (EditBoxIsOverflow, WidgetSetTabOrder).
    return Owner{.kind = OwnerKind::Class, .name = classOfStem(stem, context.valueClasses)};
}

// The page a card defers to: the effect cards "соответствуют шаблону" of a
// widget page, the aliases are "полностью идентичны" another card.
[[nodiscard]] std::optional<Sections> deferredSections(const QString& markdown,
                                                       const CardContext& context) {
    static const QRegularExpression kDeferral(
        QStringLiteral(R"((?:шаблон|идентичн)\w*\s*\[[^\]]*\]\((?:\.\./widgets/)?(\w+)\.md\))"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QRegularExpressionMatch match = kDeferral.match(markdown);
    if (!match.hasMatch())
        return std::nullopt;
    const auto page = context.pages.constFind(match.captured(1));
    if (page == context.pages.constEnd())
        return std::nullopt;
    return sectionsOf(definitionLines(*page));
}

} // namespace

std::expected<ApiFunction, CardError> parseFunctionCard(const ApiSymbolDoc& card,
                                                        const CardContext& context) {
    if (card.name.isEmpty())
        return std::unexpected(CardError{.reason = CardError::Reason::NoName, .card = card.file});
    const Sections sections = sectionsOf(definitionLines(card.md));

    ApiFunction function;
    function.card = card.file;
    function.name = card.name;
    function.brief = card.brief;
    function.deprecated = card.md.contains(QStringLiteral("DEPRECATED"));

    std::vector<DocumentedValue> documented =
        documentedParameters(sections, context.types, function.unreadTypes);
    const std::optional<Sections> deferred = deferredSections(card.md, context);
    if (deferred.has_value())
        documented = overlaid(std::move(documented),
                              documentedParameters(*deferred, context.types, function.unreadTypes));

    const auto documentedNames = [&documented](const Signature& signature) {
        return std::ranges::count_if(signature.arguments, [&documented](const QString& argument) {
            return std::ranges::any_of(documented, [&argument](const DocumentedValue& entry) {
                return entry.value.name == argument;
            });
        });
    };
    // The declaration, unless the title names more of the documented
    // parameters: the declaration of object.GetBuffs lost `ignoreInvisible`,
    // which the title and the parameter list both have.
    std::optional<Signature> signature = signatureIn(sections.declaration.join(u' '));
    function.arity = ArityOrigin::Declaration;
    if (std::optional<Signature> titled = signatureIn(card.sig);
        titled.has_value() &&
        (!signature.has_value() || documentedNames(*titled) > documentedNames(*signature) ||
         // This card copied GlobalConst's second argument into its declaration.
         // The title, parameter list and usage example all take just the name.
         (card.file == u"HasGlobalConst" &&
          titled->arguments == QStringList{QStringLiteral("name")} && documented.size() == 1 &&
          documentedNames(*titled) == 1))) {
        signature = std::move(titled);
        function.arity = ArityOrigin::Title;
    }
    if (!signature.has_value())
        return std::unexpected(
            CardError{.reason = CardError::Reason::NoSignature, .card = card.file});
    QStringList arguments = signature->arguments;
    const bool isMethod = !arguments.isEmpty() && arguments.front() == u"self";
    if (isMethod)
        arguments.removeFirst();

    const Owner owner = ownerOf(card, sections, isMethod, context);
    function.ownerKind = owner.kind;
    function.owner = owner.name;
    function.params = matchedParameters(arguments, documented);
    if (card.file == u"ItemLibGetSlotFullInfo")
        function.returns.push_back(slotInfoReturn(sections, context.types, function.unreadTypes));
    else
        function.returns =
            documentedReturns(deferred.has_value() && !sections.hasReturns ? *deferred : sections,
                              context.types, function.unreadTypes);
    // The button card contradicts itself. Its brief distinguishes the structured
    // ValuedText from GetWString's flattened caption, as the binding does.
    if (card.file == u"ButtonGetValuedText" && card.brief.contains(u"ValuedText") &&
        function.returns.size() == 1 &&
        function.returns.front().type.alternatives == QStringList{QStringLiteral("WString")})
        function.returns.front().type.alternatives = {QStringLiteral("ValuedText")};
    return function;
}

std::vector<ApiValue> recordFields(const ApiSymbolDoc& card, const TypeVocabulary& types) {
    std::vector<ApiValue> fields;
    QStringList unread;
    for (const QString& line : definitionLines(card.md)) {
        if (line.trimmed().startsWith(QStringLiteral("Пример")))
            break;
        if (indentOf(line) == 0)
            continue;
        if (std::optional<ApiValue> field = fieldOn(line, types, unread))
            fields.push_back(std::move(*field));
    }
    return fields;
}

QStringList textEnumValues(const ApiSymbolDoc& card) {
    static const QRegularExpression kQuoted(QStringLiteral(R"re(^\s*"([^"]+)")re"));
    QStringList values;
    for (const QString& line : definitionLines(card.md))
        if (const QRegularExpressionMatch match = kQuoted.match(line); match.hasMatch())
            values.append(match.captured(1));
    return values;
}

} // namespace aoui::io
