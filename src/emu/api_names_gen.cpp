#include "emu/api_names_gen.h"

#include <algorithm>
#include <concepts>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "emu/lint_std.h"
#include "io/api_docs.h"

namespace aoui::emu {
namespace {

using Kind = io::ApiSymbolDoc::Kind;
using Cards = std::vector<io::ApiSymbolDoc>;

// The two patterns the Python generator read constants with, as it wrote them.
// Unicode properties on, because Python's `\s` and `\b` are Unicode-aware on
// str and PCRE's are not by default: a Cyrillic letter right before a name is a
// word character to Python, and without this the prose pattern would find a
// "constant" inside a Russian word that the committed list does not have.
//
// A bullet line of an enum card ("- ADDON_STATE_LOADED - описание") or a bare
// line inside a ```text block.
const QRegularExpression& constantLine() {
    static const QRegularExpression pattern(
        QStringLiteral(R"(^(?:-\s*)?([A-Z][A-Z0-9_]{2,})\s*(?:-.*)?$)"),
        QRegularExpression::UseUnicodePropertiesOption);
    return pattern;
}

// SHOUTY_WITH_UNDERSCORES in prose: TOOLTIP_* is only ever spelled out in the
// CallTooltip card, and scripts read those names as globals.
const QRegularExpression& proseConstant() {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\b([A-Z][A-Z0-9]*(?:_[A-Z0-9]+)+)\b)"),
        QRegularExpression::UseUnicodePropertiesOption);
    return pattern;
}

// Python's str.splitlines(): every line boundary it knows, not only '\n'.
const QRegularExpression& lineBreak() {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\r\n|[\n\r\x0B\x0C\x1C\x1D\x1E\x{85}\x{2028}\x{2029}])"));
    return pattern;
}

// Python's str.isidentifier(), for the names the cards carry.
[[nodiscard]] bool isIdentifier(QStringView text) {
    if (text.isEmpty() || !(text.front().isLetter() || text.front() == u'_'))
        return false;
    return std::ranges::all_of(text, [](QChar c) { return c.isLetterOrNumber() || c == u'_'; });
}

// "ButtonSafe:SetVal" split at the first colon, like str.partition(":").
struct Qualified {
    QStringView owner;
    bool split = false;
    QStringView member;
};

[[nodiscard]] Qualified partitionAtColon(QStringView text) {
    const qsizetype at = text.indexOf(u':');
    if (at < 0)
        return Qualified{.owner = text, .split = false, .member = {}};
    return Qualified{.owner = text.first(at), .split = true, .member = text.sliced(at + 1)};
}

[[nodiscard]] QString asSafe(const QString& klass) {
    return klass.endsWith(u"Safe") ? klass : klass + u"Safe";
}

// Whether a function card's page stem is its name with something in front of
// it ("WidgetSetBackgroundColor" for "SetBackgroundColor") -- the bare-method
// spelling most widget cards use. Library cards never are.
[[nodiscard]] bool isBareMethodCard(const io::ApiSymbolDoc& card) {
    return card.lib.isEmpty() && !card.name.isEmpty() && card.file.endsWith(card.name);
}

[[nodiscard]] std::set<QString> libraryFunctions(const Cards& cards) {
    std::set<QString> names;
    for (const io::ApiSymbolDoc& card : cards)
        if (card.kind == Kind::Function && !card.lib.isEmpty() &&
            card.qual.startsWith(card.lib + u'.') && card.qual.count(u'.') == 1)
            names.insert(card.qual);
    return names;
}

// The widget classes the docs describe. Two spellings say so: a qualified card
// ("ButtonSafe:SetVal"), and a bare card whose page prefixes the method with
// the class and whose signature takes self. Collected first so the third
// spelling -- neither class nor self, like the drag-and-drop methods -- can be
// recognised by its page prefix naming a class seen here.
[[nodiscard]] std::set<QString> knownClasses(const Cards& cards) {
    std::set<QString> classes;
    for (const io::ApiSymbolDoc& card : cards) {
        if (card.kind != Kind::Function)
            continue;
        if (const Qualified q = partitionAtColon(card.qual);
            q.split && (q.owner.endsWith(u"Safe") || q.owner == u"Widget") &&
            isIdentifier(q.member)) {
            classes.insert(asSafe(q.owner.toString()));
            continue;
        }
        if (!isBareMethodCard(card) || !card.sig.contains(u"( self"))
            continue;
        const QString prefix = card.file.chopped(card.name.size());
        if (!prefix.isEmpty() && prefix.front().isUpper())
            classes.insert(asSafe(prefix));
    }
    return classes;
}

[[nodiscard]] std::set<QString> widgetMethods(const Cards& cards) {
    const std::set<QString> classes = knownClasses(cards);
    std::set<QString> names;
    for (const io::ApiSymbolDoc& card : cards) {
        if (card.kind != Kind::Function)
            continue;
        if (const Qualified q = partitionAtColon(card.qual);
            q.split && (q.owner.endsWith(u"Safe") || q.owner == u"Widget") &&
            isIdentifier(q.member)) {
            names.insert(asSafe(q.owner.toString()) + u':' + q.member);
            continue;
        }
        if (!isBareMethodCard(card))
            continue;
        const QString klass = card.file.chopped(card.name.size());
        if (klass.isEmpty() || !klass.front().isUpper())
            continue;
        const QString safe = asSafe(klass);
        if (classes.contains(safe))
            names.insert(safe + u':' + card.name);
    }
    return names;
}

// The enum cards' own lists plus the names only prose spells out. Events are a
// column of their own, and the docs' placeholders ("ACTION_TYPE_XXX", "any of
// them") are not constants at all.
[[nodiscard]] std::set<QString> patternConstants(const Cards& cards) {
    std::set<QString> names;
    for (const io::ApiSymbolDoc& card : cards) {
        if (card.kind == Kind::Enum)
            for (const QString& line : card.md.split(lineBreak()))
                if (const QRegularExpressionMatch match = constantLine().match(line.trimmed());
                    match.hasMatch())
                    names.insert(match.captured(1));
        for (const QRegularExpressionMatch& match : proseConstant().globalMatch(card.md))
            names.insert(match.captured(1));
    }
    std::erase_if(names, [](const QString& name) {
        return name.startsWith(u"EVENT_") || name.endsWith(u"_XXX");
    });
    return names;
}

[[nodiscard]] std::set<QString> eventNames(const Cards& cards) {
    std::set<QString> names;
    for (const io::ApiSymbolDoc& card : cards)
        if (card.kind == Kind::Event && isIdentifier(card.name))
            names.insert(card.name);
    return names;
}

// Names already spelled as QString, in whatever container the section keeps
// them (a sorted set for the pattern sections, card order for the tail).
template <typename R>
concept QStringRange = std::ranges::input_range<R> &&
                       std::convertible_to<std::ranges::range_reference_t<R>, const QString&>;
static_assert(QStringRange<std::set<QString>> && QStringRange<std::vector<QString>>);
static_assert(!QStringRange<std::vector<std::string>>, "a std::string row would need a spelling");

void appendRows(QStringList& lines, char kind, const QStringRange auto& names) {
    for (const QString& name : names)
        lines << QString(QLatin1Char(kind)) + u'\t' + name;
}

} // namespace

QByteArray renderApiNames(const Cards& cards) {
    QStringList lines{
        QStringLiteral("# Generated by `aas --api-names` from resources/apidocs/api.json."),
        QStringLiteral("# f = library function, m = widget method, c = enum constant, "
                       "e = event name.")};
    const std::set<QString> constants = patternConstants(cards);
    appendRows(lines, 'f', libraryFunctions(cards));
    appendRows(lines, 'm', widgetMethods(cards));
    appendRows(lines, 'c', constants);
    appendRows(lines, 'e', eventNames(cards));

    // What the card lines list and the two patterns above miss: the mixed-case
    // constants, mostly. Last, so that every constant above keeps its number;
    // and card by card in the order each card lists them, because the wall
    // numbers them in THAT order and some cards promise it ("ENUM_UIBuffPriority
    // ... можно сравнивать как числа", Low to Absolute).
    std::vector<QString> missed;
    std::set<QString> taken = constants;
    for (const io::ApiSymbolDoc& card : cards)
        for (const std::string& name : enumConstantsInCardOrder(card))
            if (QString constant = QString::fromStdString(name); taken.insert(constant).second)
                missed.push_back(std::move(constant));
    if (!missed.empty()) {
        lines << QStringLiteral("# Enum constants the card lines list that the patterns above "
                                "miss (the mixed-case ones), card by card in card order.");
        lines << QStringLiteral("# Appended rather than sorted in: the wall numbers a constant "
                                "by its place in this list.");
        appendRows(lines, 'c', missed);
    }
    return (lines.join(u'\n') + u'\n').toUtf8();
}

} // namespace aoui::emu
