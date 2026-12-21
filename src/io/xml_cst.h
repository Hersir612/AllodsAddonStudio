#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

#include <QByteArrayView>
#include <QtTypes>

// An XDB file as its author spelled it: where each element, attribute and
// piece of content sits in the bytes of the file.
//
// The loader reads a file through QDomDocument and keeps only what the model
// has a field for; comments, tags nobody declared, the indentation and the
// spelling of every value are gone by the time the object exists. A save that
// wants to keep them needs the text itself and a way to say "this field is
// HERE" -- which is all this tree is. It holds positions, never text: whatever
// is written back is the file's own bytes with pieces replaced, so a tree
// nothing was done to gives the file back byte for byte by construction.
//
// The bytes are UTF-8 and are never decoded: every character that is markup is
// ASCII, and a byte of a longer sequence is never mistaken for one.
//
// The file is untrusted input. Anything this parser is not sure of is a
// Refusal, and the caller then writes the file the way it always has.
namespace aoui::io::xmlcst {

// [begin, end) in the bytes of the document.
struct Span {
    qsizetype begin = 0;
    qsizetype end = 0;
    [[nodiscard]] constexpr qsizetype size() const { return end - begin; }
    [[nodiscard]] constexpr bool empty() const { return end <= begin; }
};

// The bytes of `span`; nothing when the span does not lie inside `text`.
[[nodiscard]] inline QByteArrayView textOf(QByteArrayView text, Span span) {
    if (span.begin < 0 || span.end < span.begin || span.end > text.size())
        return {};
    return text.sliced(span.begin, span.size());
}

// The byte at `at`; NUL past either end, which is no byte of an XML document.
[[nodiscard]] inline char byteAt(QByteArrayView text, qsizetype at) {
    return at >= 0 && at < text.size() ? text.at(at) : '\0';
}

enum class Form : std::uint8_t { Paired, SelfClosing };

struct Attribute {
    Span name{};
    Span value{}; // between the quotes
    Span whole{}; // from the name to the closing quote
};

struct Element {
    Span whole{}; // '<' of the start tag to '>' of the end tag
    Span name{};
    Span startTag{}; // '<' to '>'
    Span content{};  // between the tags; empty, at the end, when self-closing
    Form form = Form::Paired;
    std::vector<Attribute> attributes{};
    std::vector<Element> children{}; // element children only, in file order
};

struct Document {
    Element root{};
};

enum class Refusal : std::uint8_t {
    NoRoot,         // no element at all
    Unbalanced,     // a tag that is not one, or a closer that closes something else
    Truncated,      // the text ends inside a tag, a comment or an open element
    Doctype,        // a <!DOCTYPE or other declaration: entities are not ours to expand
    TrailingMarkup, // a second element after the root
    TooDeep,        // nesting past kMaxDepth
};

// Deeper than any XDB goes by an order of magnitude; the bound is what keeps a
// hostile file from deciding how much stack the walks over this tree use.
inline constexpr std::size_t kMaxDepth = 256;

inline constexpr QByteArrayView kItemName{"Item"};

[[nodiscard]] constexpr bool isBlank(char c) {
    return c == ' ' || c == '\t';
}
[[nodiscard]] constexpr bool isSpace(char c) {
    return isBlank(c) || c == '\r' || c == '\n';
}

[[nodiscard]] inline bool allSpace(QByteArrayView text) {
    return std::ranges::all_of(text, isSpace);
}

namespace detail {

[[nodiscard]] constexpr bool isNameByte(char c) {
    // Every byte of a multi-byte UTF-8 sequence is a name byte: a tag named in
    // Cyrillic is a name, and no such byte is ever markup.
    constexpr unsigned char kFirstNonAscii = 0x80;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || c == '.' || c == ':' || static_cast<unsigned char>(c) >= kFirstNonAscii;
}

[[nodiscard]] inline qsizetype skipSpaces(QByteArrayView text, qsizetype at) {
    while (isSpace(byteAt(text, at)))
        ++at;
    return at;
}

[[nodiscard]] inline qsizetype skipName(QByteArrayView text, qsizetype at) {
    while (isNameByte(byteAt(text, at)))
        ++at;
    return at;
}

enum class Markup : std::uint8_t { Tag, Skippable, Unterminated, Declaration };

struct Special {
    Markup kind = Markup::Tag;
    qsizetype end = 0;
};

// What starts at the '<' at `lt`, when it is not a tag: a comment, a CDATA
// section or a processing instruction is skipped whole (the same three
// xml_repair.h steps over), a declaration is not ours to read.
[[nodiscard]] inline Special specialAt(QByteArrayView text, qsizetype lt) {
    const QByteArrayView rest = text.sliced(lt);
    const auto closed = [text, rest, lt](QByteArrayView opener,
                                         QByteArrayView closer) -> std::optional<Special> {
        if (!rest.startsWith(opener))
            return std::nullopt;
        const qsizetype end = text.indexOf(closer, lt + opener.size());
        if (end < 0)
            return Special{.kind = Markup::Unterminated, .end = text.size()};
        return Special{.kind = Markup::Skippable, .end = end + closer.size()};
    };
    if (const auto comment = closed("<!--", "-->"))
        return *comment;
    if (const auto cdata = closed("<![CDATA[", "]]>"))
        return *cdata;
    if (const auto instruction = closed("<?", "?>"))
        return *instruction;
    if (rest.startsWith("<!"))
        return {.kind = Markup::Declaration, .end = lt};
    return {};
}

// The start tag at `lt`: its name and attributes, and whether it closes itself.
[[nodiscard]] inline std::expected<Element, Refusal> readStartTag(QByteArrayView text,
                                                                  qsizetype lt) {
    const auto stoppedAt = [text](qsizetype at) {
        return std::unexpected(at >= text.size() ? Refusal::Truncated : Refusal::Unbalanced);
    };
    Element element;
    const qsizetype nameEnd = skipName(text, lt + 1);
    if (nameEnd == lt + 1)
        return stoppedAt(nameEnd);
    element.name = {.begin = lt + 1, .end = nameEnd};
    qsizetype at = nameEnd;
    for (;;) {
        const qsizetype next = skipSpaces(text, at);
        if (byteAt(text, next) == '>') {
            element.startTag = {.begin = lt, .end = next + 1};
            return element;
        }
        if (byteAt(text, next) == '/' && byteAt(text, next + 1) == '>') {
            element.startTag = {.begin = lt, .end = next + 2};
            element.whole = element.startTag;
            element.content = {.begin = next + 2, .end = next + 2};
            element.form = Form::SelfClosing;
            return element;
        }
        // An attribute: separated from what is before it, named, and quoted.
        const qsizetype attributeEnd = skipName(text, next);
        if (next == at || attributeEnd == next)
            return stoppedAt(next);
        const qsizetype equals = skipSpaces(text, attributeEnd);
        if (byteAt(text, equals) != '=')
            return stoppedAt(equals);
        const qsizetype opening = skipSpaces(text, equals + 1);
        const char quote = byteAt(text, opening);
        if (quote != '"' && quote != '\'')
            return stoppedAt(opening);
        const qsizetype closing = text.indexOf(quote, opening + 1);
        if (closing < 0)
            return std::unexpected(Refusal::Truncated);
        element.attributes.push_back({.name = {.begin = next, .end = attributeEnd},
                                      .value = {.begin = opening + 1, .end = closing},
                                      .whole = {.begin = next, .end = closing + 1}});
        at = closing + 1;
    }
}

} // namespace detail

[[nodiscard]] inline std::expected<Document, Refusal> parse(QByteArrayView text) {
    std::vector<Element> open; // the elements being read, outermost first
    std::optional<Element> root;
    // A finished element goes to its parent, or is the root.
    const auto finish = [&open, &root](Element&& done) {
        if (open.empty())
            root = std::move(done);
        else
            open.back().children.push_back(std::move(done));
    };
    qsizetype at = 0;
    while (at < text.size()) {
        const qsizetype lt = text.indexOf('<', at);
        if (lt < 0)
            break;
        const detail::Special special = detail::specialAt(text, lt);
        if (special.kind == detail::Markup::Skippable) {
            at = special.end;
            continue;
        }
        if (special.kind == detail::Markup::Unterminated)
            return std::unexpected(Refusal::Truncated);
        if (special.kind == detail::Markup::Declaration)
            return std::unexpected(Refusal::Doctype);

        if (byteAt(text, lt + 1) == '/') { // an end tag
            const qsizetype nameEnd = detail::skipName(text, lt + 2);
            const qsizetype gt = detail::skipSpaces(text, nameEnd);
            if (byteAt(text, gt) != '>')
                return std::unexpected(gt >= text.size() ? Refusal::Truncated
                                                         : Refusal::Unbalanced);
            if (open.empty())
                return std::unexpected(Refusal::Unbalanced);
            Element done = std::move(open.back());
            open.pop_back();
            if (textOf(text, done.name) != textOf(text, {.begin = lt + 2, .end = nameEnd}))
                return std::unexpected(Refusal::Unbalanced);
            done.content = {.begin = done.startTag.end, .end = lt};
            done.whole = {.begin = done.startTag.begin, .end = gt + 1};
            at = gt + 1;
            finish(std::move(done));
            continue;
        }

        if (root.has_value())
            return std::unexpected(Refusal::TrailingMarkup);
        std::expected<Element, Refusal> started = detail::readStartTag(text, lt);
        if (!started.has_value())
            return std::unexpected(started.error());
        at = started->startTag.end;
        if (started->form == Form::SelfClosing) {
            finish(std::move(*started));
            continue;
        }
        if (open.size() >= kMaxDepth)
            return std::unexpected(Refusal::TooDeep);
        open.push_back(std::move(*started));
    }
    if (!open.empty())
        return std::unexpected(Refusal::Truncated);
    if (!root.has_value())
        return std::unexpected(Refusal::NoRoot);
    return Document{.root = std::move(*root)};
}

// ---- what the READER sees -------------------------------------------------
//
// The two rules below are reflect::xml::readAggregate's, and must stay so: a
// field is the FIRST child of its name (firstChildElement), and a list is its
// children named Item, in order, whatever else sits between them.

[[nodiscard]] inline const Element* firstChild(QByteArrayView text, const Element& parent,
                                               QByteArrayView name) {
    const auto found = std::ranges::find_if(parent.children, [text, name](const Element& child) {
        return textOf(text, child.name) == name;
    });
    return found == parent.children.end() ? nullptr : &*found;
}

[[nodiscard]] inline std::vector<const Element*> itemsOf(QByteArrayView text, const Element& list) {
    std::vector<const Element*> items;
    for (const Element& child : list.children)
        if (textOf(text, child.name) == kItemName)
            items.push_back(&child);
    return items;
}

// A list as the serializer writes one: children, and every one an Item.
[[nodiscard]] inline bool isList(QByteArrayView text, const Element& element) {
    return !element.children.empty() &&
           std::ranges::all_of(element.children, [text](const Element& child) {
               return textOf(text, child.name) == kItemName;
           });
}

// ---- lines ----------------------------------------------------------------

// Where the line holding `at` starts.
[[nodiscard]] inline qsizetype lineStart(QByteArrayView text, qsizetype at) {
    if (at <= 0)
        return 0;
    return text.lastIndexOf('\n', std::min(at, text.size()) - 1) + 1;
}

// Where the line holding `at` ends, its line break included.
[[nodiscard]] inline qsizetype lineEnd(QByteArrayView text, qsizetype at) {
    const qsizetype newline =
        at < text.size() ? text.indexOf('\n', std::max<qsizetype>(at, 0)) : -1;
    return newline < 0 ? text.size() : newline + 1;
}

// The indentation of a span that has its lines to itself -- nothing but
// blanks before it on its first line and after it on its last. Nothing when
// it shares a line with something else, the way
// `<X><Align>...</Align><Pos>0</Pos></X>` does.
[[nodiscard]] inline std::optional<QByteArrayView> ownLineIndent(QByteArrayView text, Span span) {
    const QByteArrayView before =
        textOf(text, {.begin = lineStart(text, span.begin), .end = span.begin});
    const QByteArrayView after = textOf(text, {.begin = span.end, .end = lineEnd(text, span.end)});
    if (!std::ranges::all_of(before, isBlank) || !allSpace(after))
        return std::nullopt;
    return before;
}

// The file's line break: its first one. A file of one line has none to copy.
[[nodiscard]] inline QByteArrayView lineBreakOf(QByteArrayView text) {
    const qsizetype newline = text.indexOf('\n');
    return newline > 0 && byteAt(text, newline - 1) == '\r' ? QByteArrayView{"\r\n"}
                                                            : QByteArrayView{"\n"};
}

// ---- encoding -------------------------------------------------------------

enum class Encoding : std::uint8_t { Utf8, Other };

inline constexpr QByteArrayView kUtf8ByteOrderMark{"\xEF\xBB\xBF"};

// Whether the bytes can be read as UTF-8 without decoding them: no UTF-16/32
// (a byte-order mark of theirs, or a NUL, which no UTF-8 XML holds), and a
// declaration that names no other encoding.
[[nodiscard]] inline Encoding encodingOf(QByteArrayView text) {
    if (text.startsWith("\xFF\xFE") || text.startsWith("\xFE\xFF") || text.contains('\0'))
        return Encoding::Other;
    const QByteArrayView body =
        text.startsWith(kUtf8ByteOrderMark) ? text.sliced(kUtf8ByteOrderMark.size()) : text;
    if (!body.startsWith("<?xml"))
        return Encoding::Utf8;
    const qsizetype declarationEnd = body.indexOf("?>");
    const QByteArrayView declaration = declarationEnd < 0 ? body : body.first(declarationEnd);
    constexpr QByteArrayView kKey{"encoding"};
    const qsizetype key = declaration.indexOf(kKey);
    if (key < 0)
        return Encoding::Utf8;
    const qsizetype opening =
        detail::skipSpaces(declaration, detail::skipSpaces(declaration, key + kKey.size()) + 1);
    const char quote = byteAt(declaration, opening);
    const qsizetype closing =
        quote == '"' || quote == '\'' ? declaration.indexOf(quote, opening + 1) : -1;
    if (closing < 0)
        return Encoding::Other;
    const QByteArrayView named = textOf(declaration, {.begin = opening + 1, .end = closing});
    return named.compare("utf-8", Qt::CaseInsensitive) == 0 ||
                   named.compare("utf8", Qt::CaseInsensitive) == 0
               ? Encoding::Utf8
               : Encoding::Other;
}

} // namespace aoui::io::xmlcst
