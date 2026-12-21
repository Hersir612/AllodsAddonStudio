#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QtTypes>

#include "io/xml_cst.h"

// A save that changes what was changed and leaves the rest of the file as its
// author wrote it.
//
// The serializer writes a document from the model alone, so a file written by
// it has lost everything the model has no field for: comments, tags nobody
// declared, the author's indentation, the order of the fields, the spelling of
// every value. Three texts are enough to do better:
//
//   base     the file as it stands -- the author's spelling;
//   readsAs  what the serializer writes for the object that file reads into;
//   target   what the serializer writes for the object now.
//
// readsAs and target are the same serializer's output, so they differ exactly
// where the object changed, and each difference names a place in base: a field
// is the first child of its name, a list is its Items in order (the reader's
// own rules, xml_cst.h). The plan is those differences as splices of base.
// Everything else in base is not looked at, let alone rewritten.
//
// Every byte a splice puts in is a raw piece of target or of base -- already
// escaped by whoever wrote it. There is no escaping code here to get wrong.
//
// None of this is trusted. The patched text is read back the way a load would
// read it, and unless it serializes to target the caller writes target itself,
// which is what a save has always done (keepSpelling).
namespace aoui::io {

// Replace `remove` bytes of the base at `at` with `insert`.
struct Splice {
    qsizetype at = 0;
    qsizetype remove = 0;
    QByteArray insert{};
};

struct PatchPlan {
    std::vector<Splice> splices{}; // ascending, not overlapping
    // Lists whose Items in the file could not be told apart from the ones the
    // reader saw, and were written whole in the serializer's spelling.
    int listsRespelled = 0;
};

enum class PatchRefusal : std::uint8_t {
    Encoding,     // the base is not UTF-8
    BaseNotXml,   // the base is not something this parser will take apart
    TargetNotXml, // readsAs or target is not: not the serializer's output
    RootDiffers,  // three documents of different types
    Conflict,     // two splices want the same bytes
};

namespace detail {

enum class Layout : std::uint8_t { OwnLines, Inline };
enum class Source : std::uint8_t { Base, Target };

// Something to put into the base: an element of the target, printed, or an
// element of the base itself, moved.
struct Piece {
    const xmlcst::Element* element = nullptr;
    Source source = Source::Target;
};

// What became of an Item the reader saw.
enum class Fate : std::uint8_t { Dropped, Kept, Changed, Moved };
// Where a wanted Item comes from.
enum class Origin : std::uint8_t { New, Kept, Changed, Moved };

// For each Item of the target, the Item of readsAs it is -- byte for byte --
// with the order of both kept: the common head and tail, and the longest
// common subsequence of what is between them. Nothing when what is between
// them is too much to align: the caller then has no way to tell an Item that
// stayed from one that moved, and does not guess.
[[nodiscard]] inline std::optional<std::vector<std::optional<std::size_t>>>
alignItems(std::span<const QByteArrayView> was, std::span<const QByteArrayView> now) {
    std::vector<std::optional<std::size_t>> match(now.size());
    const std::size_t shorter = std::min(was.size(), now.size());
    std::size_t head = 0;
    while (head < shorter && was.at(head) == now.at(head))
        ++head;
    std::size_t tail = 0;
    while (tail < shorter - head && was.at(was.size() - 1 - tail) == now.at(now.size() - 1 - tail))
        ++tail;
    for (std::size_t i = 0; i < head; ++i)
        match.at(i) = i;
    for (std::size_t i = 0; i < tail; ++i)
        match.at(now.size() - 1 - i) = was.size() - 1 - i;

    const std::span<const QByteArrayView> a = was.subspan(head, was.size() - head - tail);
    const std::span<const QByteArrayView> b = now.subspan(head, now.size() - head - tail);
    if (a.empty() || b.empty())
        return match;
    // A list of thousands of Items edited at both ends is not worth a table
    // of millions of cells (the table has a row and a column more than this
    // counts, which is the same order).
    constexpr std::size_t kMaxCells = 1'000'000;
    if (a.size() > kMaxCells / b.size())
        return std::nullopt;
    const std::size_t width = b.size() + 1;
    std::vector<std::uint32_t> length((a.size() + 1) * width, 0);
    for (std::size_t i = a.size(); i-- > 0;)
        for (std::size_t j = b.size(); j-- > 0;)
            length.at((i * width) + j) =
                a.at(i) == b.at(j)
                    ? length.at(((i + 1) * width) + j + 1) + 1
                    : std::max(length.at(((i + 1) * width) + j), length.at((i * width) + j + 1));
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (a.at(i) == b.at(j)) {
            match.at(head + j) = head + i;
            ++i;
            ++j;
        } else if (length.at(((i + 1) * width) + j) >= length.at((i * width) + j + 1)) {
            ++i;
        } else {
            ++j;
        }
    }
    return match;
}

class Patcher {
public:
    Patcher(QByteArrayView base, QByteArrayView readsAs, QByteArrayView target,
            const xmlcst::Element& baseRoot)
        : base_{base}, readsAs_{readsAs}, target_{target},
          lineBreak_{xmlcst::lineBreakOf(base).toByteArray()}, unit_{indentUnitOf(base, baseRoot)} {
    }

    // Make `s` (of the base) say what `b` (of the target) says, given that it
    // read as `a` (of readsAs; null when the serializer wrote nothing for it).
    void element(const xmlcst::Element& s, const xmlcst::Element* a, const xmlcst::Element& b) {
        if (a != nullptr && was(a->whole) == now(b.whole))
            return; // the object says here what it said: not ours to touch
        const bool wasParent = a != nullptr && !a->children.empty();
        if (b.children.empty() && !now(b.content).isEmpty()) {
            if (wasParent || !s.children.empty()) {
                replaceWhole(s, b);
                return;
            }
            attributes(s, a, b);
            leafText(s, a, b);
            return;
        }
        if (b.children.empty()) {
            // Nothing but attributes now: the fields it read with go -- or the
            // text it read with -- and whatever else the file keeps in it
            // stays.
            attributes(s, a, b);
            if (a != nullptr && !wasParent && !was(a->content).isEmpty() && s.children.empty())
                splice(s.content.begin, s.content.size(), {});
            aggregate(s, a, b);
            return;
        }
        // An element with nothing in it has no spelling to keep.
        if (s.children.empty() &&
            (s.form == xmlcst::Form::SelfClosing || xmlcst::allSpace(there(s.content)))) {
            replaceWhole(s, b);
            return;
        }
        if (xmlcst::isList(target_, b)) {
            if (wasParent && !xmlcst::isList(readsAs_, *a)) {
                replaceWhole(s, b);
                return;
            }
            list(s, a, b);
            return;
        }
        attributes(s, a, b);
        aggregate(s, a, b);
    }

    [[nodiscard]] std::expected<PatchPlan, PatchRefusal> finish() && {
        std::erase_if(plan_.splices, [this](const Splice& splice) {
            return there({.begin = splice.at, .end = splice.at + splice.remove}) == splice.insert;
        });
        // An insertion goes before a replacement that starts where it lands,
        // and insertions at one place keep the order they were made in.
        std::ranges::stable_sort(plan_.splices, [](const Splice& l, const Splice& r) {
            return std::pair{l.at, l.remove != 0} < std::pair{r.at, r.remove != 0};
        });
        const auto overlap = std::ranges::adjacent_find(
            plan_.splices, [](const Splice& l, const Splice& r) { return r.at < l.at + l.remove; });
        if (overlap != plan_.splices.end())
            return std::unexpected(PatchRefusal::Conflict);
        return std::move(plan_);
    }

private:
    using Element = xmlcst::Element;

    [[nodiscard]] QByteArrayView there(xmlcst::Span span) const {
        return xmlcst::textOf(base_, span);
    }
    [[nodiscard]] QByteArrayView was(xmlcst::Span span) const {
        return xmlcst::textOf(readsAs_, span);
    }
    [[nodiscard]] QByteArrayView now(xmlcst::Span span) const {
        return xmlcst::textOf(target_, span);
    }

    void splice(qsizetype at, qsizetype remove, QByteArray insert) {
        plan_.splices.push_back({.at = at, .remove = remove, .insert = std::move(insert)});
    }

    // One step of the file's indentation: what the root's first child on a
    // line of its own is indented by. A tab where the file does not say.
    [[nodiscard]] static QByteArray indentUnitOf(QByteArrayView base, const Element& root) {
        const QByteArrayView rootIndent =
            xmlcst::ownLineIndent(base, root.startTag).value_or(QByteArrayView{});
        for (const Element& child : root.children) {
            const std::optional<QByteArrayView> indent = xmlcst::ownLineIndent(base, child.whole);
            if (indent.has_value() && indent->size() > rootIndent.size() &&
                indent->startsWith(rootIndent))
                return indent->sliced(rootIndent.size()).toByteArray();
        }
        return QByteArrayLiteral("\t");
    }

    // ---- printing what goes in --------------------------------------------

    // An element of the target in the file's layout: its tags and text as the
    // serializer spelled them, its lines indented the file's way.
    void print(const Element& b, const QByteArray& indent, Layout layout, QByteArray& out) const {
        out += now(b.startTag);
        if (b.form == xmlcst::Form::SelfClosing)
            return;
        if (b.children.empty()) {
            out += now(b.content);
        } else {
            const QByteArray inner = indent + unit_;
            for (const Element& child : b.children) {
                if (layout == Layout::OwnLines)
                    out += lineBreak_ + inner;
                print(child, inner, layout, out);
            }
            if (layout == Layout::OwnLines)
                out += lineBreak_ + indent;
        }
        out += "</" + now(b.name) + ">";
    }

    [[nodiscard]] QByteArray rendered(Piece piece, QByteArrayView indent, Layout layout) const {
        if (piece.source == Source::Base)
            return there(piece.element->whole).toByteArray();
        QByteArray out;
        print(*piece.element, indent.toByteArray(), layout, out);
        return out;
    }

    // ---- putting it in, taking it out -------------------------------------

    void insertAfter(const Element& anchor, Piece piece) {
        const std::optional<QByteArrayView> indent = xmlcst::ownLineIndent(base_, anchor.whole);
        if (!indent.has_value()) {
            splice(anchor.whole.end, 0, rendered(piece, {}, Layout::Inline));
            return;
        }
        // The anchor is inside the root, so its line is not the last one and
        // ends in a line break of its own.
        splice(xmlcst::lineEnd(base_, anchor.whole.end), 0,
               *indent + rendered(piece, *indent, Layout::OwnLines) + lineBreak_);
    }

    void insertBefore(const Element& anchor, Piece piece) {
        const std::optional<QByteArrayView> indent = xmlcst::ownLineIndent(base_, anchor.whole);
        if (!indent.has_value()) {
            splice(anchor.whole.begin, 0, rendered(piece, {}, Layout::Inline));
            return;
        }
        splice(xmlcst::lineStart(base_, anchor.whole.begin), 0,
               *indent + rendered(piece, *indent, Layout::OwnLines) + lineBreak_);
    }

    // As the last thing inside `parent`, which has nothing to go next to.
    void insertInto(const Element& parent, Piece piece) {
        const qsizetype closer = parent.content.end;
        const qsizetype closerLine = xmlcst::lineStart(base_, closer);
        const QByteArrayView closerIndent = there({.begin = closerLine, .end = closer});
        if (closerLine >= parent.content.begin &&
            std::ranges::all_of(closerIndent, xmlcst::isBlank)) {
            const QByteArray indent = closerIndent + unit_;
            splice(closerLine, 0, indent + rendered(piece, indent, Layout::OwnLines) + lineBreak_);
            return;
        }
        splice(closer, 0, rendered(piece, {}, Layout::Inline));
    }

    void remove(const Element& s) {
        if (xmlcst::ownLineIndent(base_, s.whole).has_value()) {
            const qsizetype from = xmlcst::lineStart(base_, s.whole.begin);
            splice(from, xmlcst::lineEnd(base_, s.whole.end) - from, {});
            return;
        }
        splice(s.whole.begin, s.whole.size(), {});
    }

    // The serializer's spelling of `b` in place of `s`, when the two are not
    // the same kind of thing and there is nothing to carry over.
    void replaceWhole(const Element& s, const Element& b) {
        const std::optional<QByteArrayView> indent = xmlcst::ownLineIndent(base_, s.whole);
        const Piece piece{.element = &b, .source = Source::Target};
        splice(s.whole.begin, s.whole.size(),
               indent.has_value() ? rendered(piece, *indent, Layout::OwnLines)
                                  : rendered(piece, {}, Layout::Inline));
    }

    // ---- the three kinds of element ---------------------------------------

    [[nodiscard]] static const xmlcst::Attribute*
    attributeOf(QByteArrayView text, const Element& element, QByteArrayView name) {
        const auto found =
            std::ranges::find_if(element.attributes, [text, name](const xmlcst::Attribute& a) {
                return xmlcst::textOf(text, a.name) == name;
            });
        return found == element.attributes.end() ? nullptr : &*found;
    }

    void attributes(const Element& s, const Element* a, const Element& b) {
        for (const xmlcst::Attribute& wanted : b.attributes) {
            const QByteArrayView name = now(wanted.name);
            if (a != nullptr) {
                const xmlcst::Attribute* const read = attributeOf(readsAs_, *a, name);
                if (read != nullptr && was(read->value) == now(wanted.value))
                    continue;
            }
            // Whole, quotes and all: the value is escaped for the quotes the
            // serializer put around it, not for the ones in the file.
            if (const xmlcst::Attribute* const here = attributeOf(base_, s, name);
                here != nullptr) {
                splice(here->whole.begin, here->whole.size(), now(wanted.whole).toByteArray());
            } else {
                const qsizetype at =
                    s.attributes.empty() ? s.name.end : s.attributes.back().whole.end;
                splice(at, 0, " " + now(wanted.whole));
            }
        }
        if (a == nullptr)
            return;
        for (const xmlcst::Attribute& read : a->attributes) {
            const QByteArrayView name = was(read.name);
            if (attributeOf(target_, b, name) != nullptr)
                continue;
            // With the space before it: from the end of whatever precedes.
            qsizetype from = s.name.end;
            for (const xmlcst::Attribute& here : s.attributes) {
                if (there(here.name) == name) {
                    splice(from, here.whole.end - from, {});
                    break;
                }
                from = here.whole.end;
            }
        }
    }

    void leafText(const Element& s, const Element* a, const Element& b) {
        const QByteArrayView text = now(b.content);
        if (a != nullptr && was(a->content) == text)
            return;
        if (s.form == xmlcst::Form::Paired) {
            splice(s.content.begin, s.content.size(), text.toByteArray());
            return;
        }
        if (text.isEmpty())
            return;
        // "<X ... />" opens up: from the end of the name or of the last
        // attribute, over the blanks and the slash.
        const qsizetype from = s.attributes.empty() ? s.name.end : s.attributes.back().whole.end;
        splice(from, s.startTag.end - from, ">" + text + "</" + there(s.name) + ">");
    }

    void aggregate(const Element& s, const Element* a, const Element& b) {
        const std::span<const Element> fields{b.children};
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const Element& wanted = fields.at(i);
            const QByteArrayView name = now(wanted.name);
            const Element* const read =
                a != nullptr ? xmlcst::firstChild(readsAs_, *a, name) : nullptr;
            if (read != nullptr && was(read->whole) == now(wanted.whole))
                continue;
            if (const Element* const here = xmlcst::firstChild(base_, s, name); here != nullptr)
                element(*here, read, wanted);
            else
                insertField(s, fields.first(i), wanted, fields.subspan(i + 1));
        }
        if (a == nullptr)
            return;
        for (const Element& read : a->children) {
            const QByteArrayView name = was(read.name);
            // Once per name, however many of that name the reading holds.
            if (xmlcst::firstChild(target_, b, name) != nullptr ||
                xmlcst::firstChild(readsAs_, *a, name) != &read)
                continue;
            // Every one of that name: the reader takes the first, and with it
            // gone would take the next for the field that was just cleared.
            for (const Element& here : s.children)
                if (there(here.name) == name)
                    remove(here);
        }
    }

    // A field the file does not have, next to the nearest field it does have
    // in the serializer's order: after the one before it, or before the one
    // after it, or last.
    void insertField(const Element& s, std::span<const Element> before, const Element& field,
                     std::span<const Element> after) {
        const Piece piece{.element = &field, .source = Source::Target};
        for (const Element& earlier : std::views::reverse(before)) {
            if (const Element* const anchor = xmlcst::firstChild(base_, s, now(earlier.name));
                anchor != nullptr) {
                insertAfter(*anchor, piece);
                return;
            }
        }
        for (const Element& later : after) {
            if (const Element* const anchor = xmlcst::firstChild(base_, s, now(later.name));
                anchor != nullptr) {
                insertBefore(*anchor, piece);
                return;
            }
        }
        insertInto(s, piece);
    }

    void list(const Element& s, const Element* a, const Element& b) {
        const std::vector<const Element*> here = xmlcst::itemsOf(base_, s);
        const std::vector<const Element*> read =
            a != nullptr ? xmlcst::itemsOf(readsAs_, *a) : std::vector<const Element*>{};
        const std::vector<const Element*> wanted = xmlcst::itemsOf(target_, b);
        // The Items of the file are told apart by what the reader made of
        // them, one for one. An Item it read into nothing was not written
        // back, and from there on nobody knows which is which.
        if (here.size() != read.size()) {
            replaceWhole(s, b);
            ++plan_.listsRespelled;
            return;
        }

        std::vector<QByteArrayView> wasText;
        wasText.reserve(read.size());
        for (const Element* const item : read)
            wasText.push_back(was(item->whole));
        std::vector<QByteArrayView> nowText;
        nowText.reserve(wanted.size());
        for (const Element* const item : wanted)
            nowText.push_back(now(item->whole));

        // Which Item of the file each wanted Item is: the same one, the same
        // one from elsewhere in the list, or the one that stood in its place.
        std::optional<std::vector<std::optional<std::size_t>>> aligned =
            alignItems(wasText, nowText);
        if (!aligned.has_value()) {
            replaceWhole(s, b);
            ++plan_.listsRespelled;
            return;
        }
        attributes(s, a, b);
        std::vector<std::optional<std::size_t>>& origin = *aligned;
        std::vector<Fate> fate(read.size(), Fate::Dropped);
        std::vector<Origin> how(wanted.size(), Origin::New);
        for (std::size_t j = 0; j < wanted.size(); ++j) {
            if (origin.at(j).has_value()) {
                fate.at(*origin.at(j)) = Fate::Kept;
                how.at(j) = Origin::Kept;
            }
        }
        // An Item that is wanted where it was not, and is no longer where it
        // was, moved: it goes as its own text. The dropped Items by their
        // text, each list in file order, so that the first wanted takes the
        // first dropped.
        std::map<QByteArrayView, std::vector<std::size_t>> dropped;
        for (std::size_t i = read.size(); i-- > 0;)
            if (fate.at(i) == Fate::Dropped)
                dropped[wasText.at(i)].push_back(i);
        for (std::size_t j = 0; j < wanted.size(); ++j) {
            if (how.at(j) != Origin::New)
                continue;
            const auto same = dropped.find(nowText.at(j));
            if (same == dropped.end() || same->second.empty())
                continue;
            const std::size_t i = same->second.back();
            same->second.pop_back();
            fate.at(i) = Fate::Moved;
            how.at(j) = Origin::Moved;
            origin.at(j) = i;
        }
        // What is left between two Items that stayed pairs up in order: an
        // Item edited in place is the same Item, comments inside and all.
        std::vector<std::size_t> limit(wanted.size(), read.size());
        for (std::size_t j = wanted.size(); j-- > 0;) {
            if (how.at(j) == Origin::Kept)
                limit.at(j) = *origin.at(j);
            else if (j + 1 < wanted.size())
                limit.at(j) = limit.at(j + 1);
        }
        std::size_t next = 0;
        for (std::size_t j = 0; j < wanted.size(); ++j) {
            if (how.at(j) == Origin::Kept) {
                next = *origin.at(j) + 1;
                continue;
            }
            if (how.at(j) == Origin::Moved)
                continue;
            while (next < limit.at(j) && fate.at(next) != Fate::Dropped)
                ++next;
            if (next < limit.at(j)) {
                fate.at(next) = Fate::Changed;
                how.at(j) = Origin::Changed;
                origin.at(j) = next;
                ++next;
            }
        }

        const Element* anchor = nullptr; // the last Item that stays where it is
        std::vector<Piece> leading;      // what goes before the first of those
        for (std::size_t j = 0; j < wanted.size(); ++j) {
            if (how.at(j) == Origin::Kept || how.at(j) == Origin::Changed) {
                const Element& stays = *here.at(*origin.at(j));
                if (how.at(j) == Origin::Changed)
                    element(stays, read.at(*origin.at(j)), *wanted.at(j));
                for (const Piece piece : std::exchange(leading, {}))
                    insertBefore(stays, piece);
                anchor = &stays;
                continue;
            }
            const Piece piece =
                how.at(j) == Origin::Moved
                    ? Piece{.element = here.at(*origin.at(j)), .source = Source::Base}
                    : Piece{.element = wanted.at(j), .source = Source::Target};
            if (anchor != nullptr)
                insertAfter(*anchor, piece);
            else
                leading.push_back(piece);
        }
        for (const Piece piece : leading)
            insertInto(s, piece);
        for (std::size_t i = 0; i < read.size(); ++i)
            if (fate.at(i) == Fate::Dropped || fate.at(i) == Fate::Moved)
                remove(*here.at(i));
    }

    QByteArrayView base_;
    QByteArrayView readsAs_;
    QByteArrayView target_;
    QByteArray lineBreak_;
    QByteArray unit_;
    PatchPlan plan_;
};

} // namespace detail

// The splices that make `base` say what `target` says, given that it reads as
// `readsAs`. An empty plan when the two say the same.
[[nodiscard]] inline std::expected<PatchPlan, PatchRefusal>
planPatch(QByteArrayView base, QByteArrayView readsAs, QByteArrayView target) {
    if (xmlcst::encodingOf(base) != xmlcst::Encoding::Utf8)
        return std::unexpected(PatchRefusal::Encoding);
    const std::expected<xmlcst::Document, xmlcst::Refusal> s = xmlcst::parse(base);
    if (!s.has_value())
        return std::unexpected(PatchRefusal::BaseNotXml);
    const std::expected<xmlcst::Document, xmlcst::Refusal> a = xmlcst::parse(readsAs);
    const std::expected<xmlcst::Document, xmlcst::Refusal> b = xmlcst::parse(target);
    if (!a.has_value() || !b.has_value())
        return std::unexpected(PatchRefusal::TargetNotXml);
    const QByteArrayView type = xmlcst::textOf(target, b->root.name);
    if (xmlcst::textOf(base, s->root.name) != type || xmlcst::textOf(readsAs, a->root.name) != type)
        return std::unexpected(PatchRefusal::RootDiffers);
    detail::Patcher patcher{base, readsAs, target, s->root};
    patcher.element(s->root, &a->root, b->root);
    return std::move(patcher).finish();
}

// `base` with the splices made. Splices that are not ascending or reach past
// the end are not made: a plan from planPatch has none.
[[nodiscard]] inline QByteArray applySplices(QByteArrayView base, std::span<const Splice> splices) {
    QByteArray out;
    qsizetype copied = 0;
    for (const Splice& splice : splices) {
        if (splice.at < copied || splice.remove < 0 || splice.at > base.size() ||
            splice.remove > base.size() - splice.at)
            continue;
        out += base.sliced(copied, splice.at - copied);
        out += splice.insert;
        copied = splice.at + splice.remove;
    }
    out += base.sliced(copied);
    return out;
}

// ---- the check, and the whole of it ---------------------------------------

// What the serializer writes for the object a document reads into, or nothing
// when it does not read. The caller's: it knows the model and the loader.
using Reading = std::function_ref<std::optional<QByteArray>(const QByteArray&)>;

// Whether `candidate` is a file a load would make `target`'s object from.
// Either it serializes to target itself, or to what target serializes to once
// read -- for a target that is not its own reading (a reference nothing was
// found for keeps the fragment of its href until the first time it is read),
// where writing target instead would read back no differently.
[[nodiscard]] inline bool readsLike(const QByteArray& candidate, const QByteArray& target,
                                    Reading reading) {
    const std::optional<QByteArray> read = reading(candidate);
    if (!read.has_value())
        return false;
    if (*read == target)
        return true;
    const std::optional<QByteArray> again = reading(target);
    return again.has_value() && *read == *again;
}

enum class KeepRefusal : std::uint8_t {
    BaseNotRead, // the file as it stands is not a document the loader reads
    NoPlan,      // planPatch refused (its reason is in `plan`)
    Unverified,  // the patched text does not read as the target
};

struct NotKept {
    KeepRefusal why = KeepRefusal::NoPlan;
    std::optional<PatchRefusal> plan{};
};

struct Kept {
    QByteArray text{};
    int listsRespelled = 0;
};

// `base` made to say `target`, in the author's spelling -- or why not, and the
// caller then writes `target`.
[[nodiscard]] inline std::expected<Kept, NotKept>
keepSpelling(const QByteArray& base, const QByteArray& target, Reading reading) {
    if (xmlcst::encodingOf(base) != xmlcst::Encoding::Utf8)
        return std::unexpected(NotKept{.why = KeepRefusal::NoPlan, .plan = PatchRefusal::Encoding});
    const std::optional<QByteArray> readsAs = reading(base);
    if (!readsAs.has_value())
        return std::unexpected(NotKept{.why = KeepRefusal::BaseNotRead});
    const std::expected<PatchPlan, PatchRefusal> plan = planPatch(base, *readsAs, target);
    if (!plan.has_value())
        return std::unexpected(NotKept{.why = KeepRefusal::NoPlan, .plan = plan.error()});
    Kept kept{.text = applySplices(base, plan->splices), .listsRespelled = plan->listsRespelled};
    if (!readsLike(kept.text, target, reading))
        return std::unexpected(NotKept{.why = KeepRefusal::Unverified});
    return kept;
}

} // namespace aoui::io
