// A save that keeps the author's text: the parser that says where things are
// in a file, the plan that turns "the object changed here" into splices of
// that file, and the check that refuses a patched text which does not read as
// the object.
//
// The rule under test is that NOTHING is rewritten that the change did not
// touch -- comments, tags the model has no field for, indentation, line
// breaks, the spelling of values -- and that whatever the plan gets wrong is
// caught by reading the result back, not trusted.
//
// The serializer is stood in for by canonical() below: one tab per level,
// " />" for an element without content, first child of a name wins, comments
// dropped. That is the shape of the real one's output, and the plan relies on
// nothing else of it.

#include <cstddef>
#include <expected>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QDomDocument>
#include <QDomElement>
#include <QDomNode>
#include <QString>
#include <QStringList>
#include <QtTest/QtTest>

#include "io/xml_cst.h"
#include "io/xml_patch.h"

using namespace aoui;
using io::applySplices;
using io::keepSpelling;
using io::planPatch;

namespace {

// What the stand-in "model" has no field for: read past, never written.
bool isForeign(const QString& name) {
    return name == QStringLiteral("Author") || name == QStringLiteral("Legacy");
}

void writeCanonical(const QDomElement& element, int depth, QByteArray& out) {
    const QByteArray indent(depth, '\t');
    out += indent + "<" + element.tagName().toUtf8();
    const QDomNamedNodeMap attributes = element.attributes();
    for (int i = 0; i < attributes.count(); ++i) {
        const QDomAttr attribute = attributes.item(i).toAttr();
        out += " " + attribute.name().toUtf8() + "=\"" +
               attribute.value().toHtmlEscaped().toUtf8() + "\"";
    }
    QStringList seen;
    std::vector<QDomElement> children;
    for (QDomElement child = element.firstChildElement(); !child.isNull();
         child = child.nextSiblingElement()) {
        const QString name = child.tagName();
        if (isForeign(name))
            continue;
        if (name != QStringLiteral("Item") && seen.contains(name))
            continue; // the reader takes the first of a name
        seen.push_back(name);
        children.push_back(child);
    }
    if (children.empty()) {
        const QString text = element.text();
        if (text.isEmpty()) {
            out += " />\n";
            return;
        }
        out += ">" + text.toHtmlEscaped().toUtf8() + "</" + element.tagName().toUtf8() + ">\n";
        return;
    }
    out += ">\n";
    for (const QDomElement& child : children)
        writeCanonical(child, depth + 1, out);
    out += indent + "</" + element.tagName().toUtf8() + ">\n";
}

// The stand-in for load-then-serialize.
std::optional<QByteArray> canonical(const QByteArray& xml) {
    QDomDocument document;
    if (!document.setContent(xml))
        return std::nullopt;
    QByteArray out{"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"};
    writeCanonical(document.documentElement(), 0, out);
    return out;
}

// `base` after a save of an object that now serializes to canonical(`wanted`).
QByteArray saved(const QByteArray& base, const QByteArray& wanted) {
    const std::optional<QByteArray> target = canonical(wanted);
    if (!target.has_value())
        return "<wanted is not XML>";
    const std::expected<io::Kept, io::NotKept> kept = keepSpelling(base, *target, canonical);
    return kept.has_value() ? kept->text : QByteArray{"<not kept>"};
}

class TestXmlPatch : public QObject {
    Q_OBJECT

private slots:
    void theParserSaysWhereThingsAre();
    void commentsCdataAndInstructionsAreNotElements();
    void whatIsNotAnXdbIsRefused();
    void noSplicesGiveTheFileBack();
    void anUnchangedObjectPlansNothing();
    void aChangedValueChangesOnlyItsText();
    void theSpellingOfUntouchedValuesStays();
    void aNewFieldGoesNextToItsNeighbours();
    void aNewFieldTakesTheFilesIndentAndLineBreaks();
    void aNewFieldInAOneLineElementStaysOnThatLine();
    void aNewSubtreeIsPrintedTheFilesWay();
    void aClearedFieldGoesWithItsLineAndItsDuplicates();
    void anEmptyElementOpensUp();
    void attributesAreReplacedAddedAndRemoved();
    void anUntouchedHrefKeepsItsFragment();
    void whatTheModelDoesNotKnowIsNotTouched();
    void aListKeepsTheCommentsOfTheItemsThatStay();
    void anItemEditedInPlaceKeepsItsComments();
    void aMovedItemTakesItsOwnTextAlong();
    void aListWhoseItemsCannotBeToldApartIsRespelled();
    void aListTooLongToAlignIsRespelledNotGuessedAt();
    void escapingComesFromTheSerializer();
    void aFileWithoutALastLineBreakKeepsNone();
    void otherEncodingsAreNotPatched();
    void aPatchThatDoesNotReadAsTheTargetIsRefused();
    void aBrokenPlanIsCaughtByReadingBack();
    void splicesThatDoNotFitAreNotMade();
};

void TestXmlPatch::theParserSaysWhereThingsAre() {
    const QByteArray text{"<?xml version=\"1.0\"?>\n<W a=\"1\" b='two'>\n  <Name>x</Name>\n"
                          "  <Ref href=\"f.xdb\" />\n</W>\n"};
    const auto parsed = io::xmlcst::parse(text);
    QVERIFY(parsed.has_value());
    const io::xmlcst::Element& root = parsed->root;
    QCOMPARE(io::xmlcst::textOf(text, root.name), QByteArrayView{"W"});
    QCOMPARE(io::xmlcst::textOf(text, root.startTag), QByteArrayView{"<W a=\"1\" b='two'>"});
    QCOMPARE(root.attributes.size(), std::size_t{2});
    QCOMPARE(io::xmlcst::textOf(text, root.attributes.back().value), QByteArrayView{"two"});
    QCOMPARE(io::xmlcst::textOf(text, root.attributes.back().whole), QByteArrayView{"b='two'"});
    QCOMPARE(root.children.size(), std::size_t{2});

    const io::xmlcst::Element* const name = io::xmlcst::firstChild(text, root, "Name");
    QVERIFY(name != nullptr);
    QCOMPARE(io::xmlcst::textOf(text, name->content), QByteArrayView{"x"});
    QCOMPARE(io::xmlcst::textOf(text, name->whole), QByteArrayView{"<Name>x</Name>"});
    QCOMPARE(io::xmlcst::ownLineIndent(text, name->whole), std::optional<QByteArrayView>{"  "});

    const io::xmlcst::Element* const ref = io::xmlcst::firstChild(text, root, "Ref");
    QVERIFY(ref != nullptr);
    QCOMPARE(ref->form, io::xmlcst::Form::SelfClosing);
    QVERIFY(ref->content.empty());
    QCOMPARE(io::xmlcst::firstChild(text, root, "Nope"), nullptr);
}

void TestXmlPatch::commentsCdataAndInstructionsAreNotElements() {
    // The same three xml_repair.h steps over: a tag inside any of them is text.
    const QByteArray text{"<!-- <Before/> -->\n<x><!-- </x> <y> --><![CDATA[ </x> ]]>"
                          "<?pi </x> ?><y>1</y></x>\n<!-- <After/> -->"};
    const auto parsed = io::xmlcst::parse(text);
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->root.children.size(), std::size_t{1});
    QCOMPARE(io::xmlcst::textOf(text, parsed->root.children.front().name), QByteArrayView{"y"});
}

void TestXmlPatch::whatIsNotAnXdbIsRefused() {
    using io::xmlcst::parse;
    using io::xmlcst::Refusal;
    QCOMPARE(parse("").error(), Refusal::NoRoot);
    QCOMPARE(parse("just text").error(), Refusal::NoRoot);
    QCOMPARE(parse("<a><b></a></b>").error(), Refusal::Unbalanced);
    QCOMPARE(parse("</a>").error(), Refusal::Unbalanced);
    QCOMPARE(parse("<a x=1></a>").error(), Refusal::Unbalanced);
    QCOMPARE(parse("<a><b>").error(), Refusal::Truncated);
    QCOMPARE(parse("<a x=\"1").error(), Refusal::Truncated);
    QCOMPARE(parse("<a><!-- never closed </a>").error(), Refusal::Truncated);
    QCOMPARE(parse("<!DOCTYPE a><a/>").error(), Refusal::Doctype);
    QCOMPARE(parse("<a/><b/>").error(), Refusal::TrailingMarkup);
    QByteArray deep;
    for (std::size_t i = 0; i <= io::xmlcst::kMaxDepth; ++i)
        deep += "<a>";
    QCOMPARE(parse(deep).error(), Refusal::TooDeep);
}

void TestXmlPatch::noSplicesGiveTheFileBack() {
    for (const QByteArray& text :
         {QByteArray{}, QByteArray{"<<>>\x01\xff </"},
          QByteArray{"\xEF\xBB\xBF<a>\r\n  <b/>\r\n</a>"}, QByteArray{"<a>\n\t<b>1</b>\n</a>"}})
        QCOMPARE(applySplices(text, {}), text);
}

void TestXmlPatch::anUnchangedObjectPlansNothing() {
    const QByteArray base{"<!-- mine -->\r\n<W>\r\n    <Name>x</Name>   <!-- c -->\r\n"
                          "    <Author>me</Author>\r\n</W>"};
    const QByteArray same = canonical(base).value_or({});
    const auto plan = planPatch(base, same, same);
    QVERIFY(plan.has_value());
    QVERIFY(plan->splices.empty());
    QCOMPARE(saved(base, base), base);
}

void TestXmlPatch::aChangedValueChangesOnlyItsText() {
    const QByteArray base{"<W>\n  <!-- the name -->\n  <Name>old</Name>\n  <Priority>1</Priority>\n"
                          "</W>\n"};
    QCOMPARE(saved(base, "<W><Name>new</Name><Priority>1</Priority></W>"),
             QByteArray{"<W>\n  <!-- the name -->\n  <Name>new</Name>\n  <Priority>1</Priority>\n"
                        "</W>\n"});
}

void TestXmlPatch::theSpellingOfUntouchedValuesStays() {
    // The order of the fields, blank lines and the way a tag or a value is
    // written are the author's; the serializer has one order and one way.
    const QByteArray base{"<W>\n\n\t<Priority>1</Priority>\n\t<Name >x</Name >\n</W>\n"};
    const QByteArray readsAs{"<W>\n\t<Name>x</Name>\n\t<Priority>1</Priority>\n</W>\n"};
    const QByteArray target{"<W>\n\t<Name>x</Name>\n\t<Priority>2</Priority>\n</W>\n"};
    const auto plan = planPatch(base, readsAs, target);
    QVERIFY(plan.has_value());
    QCOMPARE(applySplices(base, plan->splices),
             QByteArray{"<W>\n\n\t<Priority>2</Priority>\n\t<Name >x</Name >\n</W>\n"});
}

void TestXmlPatch::aNewFieldGoesNextToItsNeighbours() {
    const QByteArray base{"<W>\n\t<A>1</A>\n\t<!-- about D -->\n\t<D>4</D>\n</W>\n"};
    // After the field before it in the serializer's order...
    QCOMPARE(saved(base, "<W><A>1</A><B>2</B><C>3</C><D>4</D></W>"),
             QByteArray{"<W>\n\t<A>1</A>\n\t<B>2</B>\n\t<C>3</C>\n\t<!-- about D -->\n\t<D>4</D>\n"
                        "</W>\n"});
    // ...before the one after it when nothing precedes...
    const QByteArray tail{"<W>\n\t<D>4</D>\n</W>\n"};
    QCOMPARE(saved(tail, "<W><A>1</A><B>2</B><D>4</D></W>"),
             QByteArray{"<W>\n\t<A>1</A>\n\t<B>2</B>\n\t<D>4</D>\n</W>\n"});
    // ...and last when the file has none of its neighbours.
    const QByteArray foreign{"<W>\n\t<!-- only this -->\n\t<Author>me</Author>\n</W>\n"};
    QCOMPARE(saved(foreign, "<W><A>1</A></W>"),
             QByteArray{"<W>\n\t<!-- only this -->\n\t<Author>me</Author>\n\t<A>1</A>\n</W>\n"});
}

void TestXmlPatch::aNewFieldTakesTheFilesIndentAndLineBreaks() {
    const QByteArray base{"<W>\r\n    <A>1</A>\r\n</W>\r\n"};
    QCOMPARE(saved(base, "<W><A>1</A><B>2</B></W>"),
             QByteArray{"<W>\r\n    <A>1</A>\r\n    <B>2</B>\r\n</W>\r\n"});
}

void TestXmlPatch::aNewFieldInAOneLineElementStaysOnThatLine() {
    const QByteArray base{"<W>\n\t<X><Align>L</Align><Pos>0</Pos></X>\n</W>\n"};
    QCOMPARE(saved(base, "<W><X><Align>L</Align><Pos>0</Pos><Size>5</Size></X></W>"),
             QByteArray{"<W>\n\t<X><Align>L</Align><Pos>0</Pos><Size>5</Size></X>\n</W>\n"});
    QCOMPARE(saved(base, "<W><X><Align>L</Align></X></W>"),
             QByteArray{"<W>\n\t<X><Align>L</Align></X>\n</W>\n"});
}

void TestXmlPatch::aNewSubtreeIsPrintedTheFilesWay() {
    const QByteArray base{"<W>\r\n  <A>1</A>\r\n</W>\r\n"};
    QCOMPARE(
        saved(base, "<W><A>1</A><P><X><Pos>3</Pos></X></P></W>"),
        QByteArray{"<W>\r\n  <A>1</A>\r\n  <P>\r\n    <X>\r\n      <Pos>3</Pos>\r\n    </X>\r\n"
                   "  </P>\r\n</W>\r\n"});
}

void TestXmlPatch::aClearedFieldGoesWithItsLineAndItsDuplicates() {
    const QByteArray base{
        "<W>\n\t<A>1</A>\n\t<!-- why B -->\n\t<B>2</B>\n\t<C>3</C>\n\t<B>again</B>\n"
        "</W>\n"};
    QCOMPARE(saved(base, "<W><A>1</A><C>3</C></W>"),
             QByteArray{"<W>\n\t<A>1</A>\n\t<!-- why B -->\n\t<C>3</C>\n</W>\n"});
}

void TestXmlPatch::anEmptyElementOpensUp() {
    const QByteArray base{"<W>\n\t<Name />\n\t<Text></Text>\n\t<P/>\n</W>\n"};
    QCOMPARE(saved(base, "<W><Name>n</Name><Text>t</Text><P><Pos>1</Pos></P></W>"),
             QByteArray{"<W>\n\t<Name>n</Name>\n\t<Text>t</Text>\n\t<P>\n\t\t<Pos>1</Pos>\n\t</P>\n"
                        "</W>\n"});
}

void TestXmlPatch::attributesAreReplacedAddedAndRemoved() {
    const QByteArray base{"<W>\n\t<V x='1'  y=\"2\" />\n\t<R href=\"a.xdb\"/>\n</W>\n"};
    QCOMPARE(saved(base, "<W><V x=\"5\" y=\"2\" /><R href=\"b.xdb\" /></W>"),
             QByteArray{"<W>\n\t<V x=\"5\"  y=\"2\" />\n\t<R href=\"b.xdb\"/>\n</W>\n"});
    QCOMPARE(saved(base, "<W><V x=\"1\" y=\"2\" z=\"3\" /><R href=\"a.xdb\" /></W>"),
             QByteArray{"<W>\n\t<V x='1'  y=\"2\" z=\"3\" />\n\t<R href=\"a.xdb\"/>\n</W>\n"});
    QCOMPARE(saved(base, "<W><V x=\"1\" /><R href=\"a.xdb\" /></W>"),
             QByteArray{"<W>\n\t<V x='1' />\n\t<R href=\"a.xdb\"/>\n</W>\n"});
}

void TestXmlPatch::anUntouchedHrefKeepsItsFragment() {
    // The reader drops the fragment and turns the slashes; the serializer
    // writes neither back. Here the three texts are given as they would be.
    const QByteArray base{
        "<W>\n\t<T href=\"Tex\\a.xdb#xpointer(/UITexture)\" />\n\t<N>1</N>\n</W>\n"};
    const QByteArray readsAs{"<W>\n\t<T href=\"Tex/a.xdb\" />\n\t<N>1</N>\n</W>\n"};
    const QByteArray target{"<W>\n\t<T href=\"Tex/a.xdb\" />\n\t<N>2</N>\n</W>\n"};
    const auto plan = planPatch(base, readsAs, target);
    QVERIFY(plan.has_value());
    QCOMPARE(
        applySplices(base, plan->splices),
        QByteArray{"<W>\n\t<T href=\"Tex\\a.xdb#xpointer(/UITexture)\" />\n\t<N>2</N>\n</W>\n"});
}

void TestXmlPatch::whatTheModelDoesNotKnowIsNotTouched() {
    const QByteArray base{
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<!-- hand-written -->\n<W>\n"
        "  <Author>someone</Author>\n  <Name>a</Name>\n"
        "  <!--<Visible>false</Visible>-->\n  <Legacy><Deep x=\"1\"/></Legacy>\n"
        "</W>\n<!-- the end -->\n"};
    QByteArray expected = base;
    expected.replace("<Name>a</Name>", "<Name>b</Name>");
    QCOMPARE(saved(base, "<W><Name>b</Name></W>"), expected);
}

void TestXmlPatch::aListKeepsTheCommentsOfTheItemsThatStay() {
    const QByteArray base{
        "<W>\n\t<L>\n\t\t<Item>a</Item>\n\t\t<!-- about b -->\n\t\t<Item>b</Item>\n"
        "\t\t<!--<Item>off</Item>-->\n\t\t<Item>c</Item>\n\t</L>\n</W>\n"};
    // One Item out of the middle, one in at each end.
    QCOMPARE(
        saved(base, "<W><L><Item>z</Item><Item>a</Item><Item>c</Item><Item>d</Item></L></W>"),
        QByteArray{"<W>\n\t<L>\n\t\t<Item>z</Item>\n\t\t<Item>a</Item>\n\t\t<!-- about b -->\n"
                   "\t\t<!--<Item>off</Item>-->\n\t\t<Item>c</Item>\n\t\t<Item>d</Item>\n\t</L>\n"
                   "</W>\n"});
    // Every Item gone: the list goes, as the serializer writes no empty one.
    QCOMPARE(saved(base, "<W></W>"), QByteArray{"<W>\n</W>\n"});
}

void TestXmlPatch::anItemEditedInPlaceKeepsItsComments() {
    const QByteArray base{"<W>\n  <L>\n    <Item>\n      <!-- inside -->\n      <K>1</K>\n"
                          "      <V>one</V>\n    </Item>\n    <Item>\n      <K>2</K>\n    </Item>\n"
                          "  </L>\n</W>\n"};
    QByteArray expected = base;
    expected.replace("<V>one</V>", "<V>uno</V>");
    QCOMPARE(saved(base, "<W><L><Item><K>1</K><V>uno</V></Item><Item><K>2</K></Item></L></W>"),
             expected);
}

void TestXmlPatch::aMovedItemTakesItsOwnTextAlong() {
    const QByteArray base{"<W>\n\t<L>\n\t\t<Item><K>1</K><!-- one --></Item>\n"
                          "\t\t<Item><K>2</K><!-- two --></Item>\n\t</L>\n</W>\n"};
    QCOMPARE(saved(base, "<W><L><Item><K>2</K></Item><Item><K>1</K></Item></L></W>"),
             QByteArray{"<W>\n\t<L>\n\t\t<Item><K>2</K><!-- two --></Item>\n"
                        "\t\t<Item><K>1</K><!-- one --></Item>\n\t</L>\n</W>\n"});
}

void TestXmlPatch::aListWhoseItemsCannotBeToldApartIsRespelled() {
    // The reader saw two Items where the file has three (an empty one reads
    // into nothing and is not written back): which is which is anyone's guess.
    const QByteArray base{"<W>\n  <L>\n    <Item>a</Item>\n    <Item></Item>\n    <Item>b</Item>\n"
                          "  </L>\n</W>\n"};
    const QByteArray readsAs{"<W>\n\t<L>\n\t\t<Item>a</Item>\n\t\t<Item>b</Item>\n\t</L>\n</W>\n"};
    const QByteArray target{"<W>\n\t<L>\n\t\t<Item>a</Item>\n\t\t<Item>c</Item>\n\t</L>\n</W>\n"};
    const auto plan = planPatch(base, readsAs, target);
    QVERIFY(plan.has_value());
    QCOMPARE(plan->listsRespelled, 1);
    QCOMPARE(applySplices(base, plan->splices),
             QByteArray{"<W>\n  <L>\n    <Item>a</Item>\n    <Item>c</Item>\n  </L>\n</W>\n"});
}

void TestXmlPatch::aListTooLongToAlignIsRespelledNotGuessedAt() {
    // Edited at both ends, so that neither the common head nor the common
    // tail shortens it: past a million cells the Items are not aligned, and
    // an Item that stayed is not passed off as one that moved.
    constexpr int kItems = 1100;
    QByteArray items;
    for (int i = 0; i < kItems; ++i)
        items += "\t\t<Item>" + QByteArray::number(i) + "</Item>\n";
    const QByteArray readsAs = "<W>\n\t<L>\n" + items + "\t</L>\n</W>\n";
    QByteArray base = readsAs;
    base.replace("\t\t<Item>500</Item>\n", "\t\t<!-- half way -->\n\t\t<Item>500</Item>\n");
    QByteArray target = readsAs;
    target.replace("<Item>0</Item>", "<Item>first</Item>");
    target.replace("<Item>1099</Item>", "<Item>last</Item>");
    const auto plan = planPatch(base, readsAs, target);
    QVERIFY(plan.has_value());
    QCOMPARE(plan->listsRespelled, 1);
    QCOMPARE(applySplices(base, plan->splices), target);

    // One end only, and the same list is patched in place, comment and all.
    QByteArray oneEnd = readsAs;
    oneEnd.replace("<Item>1099</Item>", "<Item>last</Item>");
    const auto small = planPatch(base, readsAs, oneEnd);
    QVERIFY(small.has_value());
    QCOMPARE(small->listsRespelled, 0);
    QByteArray expected = base;
    expected.replace("<Item>1099</Item>", "<Item>last</Item>");
    QCOMPARE(applySplices(base, small->splices), expected);
}

void TestXmlPatch::escapingComesFromTheSerializer() {
    const QByteArray base{"<W>\n\t<Name>x</Name>\n\t<R href=\"a\" />\n</W>\n"};
    QCOMPARE(saved(base, "<W><Name>a &lt; b &amp; \"c\"</Name><R href=\"q&quot;&amp;\" /></W>"),
             QByteArray{"<W>\n\t<Name>a &lt; b &amp; &quot;c&quot;</Name>\n"
                        "\t<R href=\"q&quot;&amp;\" />\n</W>\n"});
}

void TestXmlPatch::aFileWithoutALastLineBreakKeepsNone() {
    const QByteArray base{"<W>\n\t<A>1</A>\n</W>"};
    QCOMPARE(saved(base, "<W><A>1</A><B>2</B></W>"),
             QByteArray{"<W>\n\t<A>1</A>\n\t<B>2</B>\n</W>"});
    // Even when the element the new one follows IS the unbroken last line.
    const QByteArray oneLine{"<W><A>1</A></W>"};
    QCOMPARE(saved(oneLine, "<W><A>1</A><B>2</B></W>"), QByteArray{"<W><A>1</A><B>2</B></W>"});
}

void TestXmlPatch::otherEncodingsAreNotPatched() {
    using io::PatchRefusal;
    const QByteArray target{"<W>\n\t<A>2</A>\n</W>\n"};
    const QByteArray cp{"<?xml version=\"1.0\" encoding=\"windows-1251\"?>\n<W><A>1</A></W>"};
    QCOMPARE(planPatch(cp, target, target).error(), PatchRefusal::Encoding);
    const QByteArray utf16{"\xFF\xFE<\0W\0>\0", 8};
    QCOMPARE(planPatch(utf16, target, target).error(), PatchRefusal::Encoding);
    // A UTF-8 byte-order mark is no other encoding, and stays where it is.
    const QByteArray marked{"\xEF\xBB\xBF<?xml version='1.0' encoding='UTF-8'?>\n<W><A>1</A></W>"};
    QCOMPARE(saved(marked, "<W><A>2</A></W>"),
             QByteArray{"\xEF\xBB\xBF<?xml version='1.0' encoding='UTF-8'?>\n<W><A>2</A></W>"});
    QCOMPARE(planPatch("<W><A>1</A>", target, target).error(), PatchRefusal::BaseNotXml);
    QCOMPARE(planPatch("<V><A>1</A></V>", target, target).error(), PatchRefusal::RootDiffers);
    QCOMPARE(planPatch("<W><A>1</A></W>", "nonsense", target).error(), PatchRefusal::TargetNotXml);
}

void TestXmlPatch::aPatchThatDoesNotReadAsTheTargetIsRefused() {
    const QByteArray base{"<W>\n\t<A>1</A>\n</W>\n"};
    const QByteArray target = canonical("<W><A>2</A></W>").value_or({});
    // The honest candidate passes...
    QVERIFY(io::readsLike("<W>\n\t<A>2</A>\n</W>\n", target, canonical));
    // ...the file as it was does not, nor one that is no document at all.
    QVERIFY(!io::readsLike(base, target, canonical));
    QVERIFY(!io::readsLike("<W>\n\t<A>2</A>\n", target, canonical));
    // A base the loader does not read is said to be that, not patched blind.
    const auto unread = keepSpelling("<W><A>1</W>", target, canonical);
    QVERIFY(!unread.has_value());
    QCOMPARE(unread.error().why, io::KeepRefusal::BaseNotRead);
    // And a reader that disagrees with the plan about what the patched file
    // says wins: this one reads it as the file it was.
    const auto stubborn = [&base, &target](const QByteArray& text) {
        return text == target ? std::optional<QByteArray>{target} : canonical(base);
    };
    const auto refused = keepSpelling(base, target, stubborn);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().why, io::KeepRefusal::Unverified);
}

void TestXmlPatch::aBrokenPlanIsCaughtByReadingBack() {
    // The mutation control for the check itself: take a good plan, damage it
    // the ways a bug in the planner would, and see each damage refused.
    const QByteArray base{"<W>\n\t<A>1</A>\n\t<B>2</B>\n\t<B>dup</B>\n\t<L>\n\t\t<Item>a</Item>\n"
                          "\t</L>\n</W>\n"};
    const QByteArray readsAs = canonical(base).value_or({});
    const QByteArray target =
        canonical("<W><A>9</A><C>3</C><L><Item>a</Item><Item>b</Item></L></W>").value_or({});
    const auto plan = planPatch(base, readsAs, target);
    QVERIFY(plan.has_value());
    QVERIFY(plan->splices.size() >= 4);
    QVERIFY(io::readsLike(applySplices(base, plan->splices), target, canonical));

    for (std::size_t dropped = 0; dropped < plan->splices.size(); ++dropped) {
        std::vector<io::Splice> damaged = plan->splices;
        damaged.erase(damaged.begin() + static_cast<std::ptrdiff_t>(dropped));
        QVERIFY2(!io::readsLike(applySplices(base, damaged), target, canonical),
                 "a plan with a splice left out passed for the target");
    }
    // The reader takes the FIRST <B>; a plan that cleared the second instead
    // leaves the field in the file.
    QVERIFY(!io::readsLike("<W>\n\t<A>9</A>\n\t<B>2</B>\n\t<C>3</C>\n\t<L>\n\t\t<Item>a</Item>\n"
                           "\t\t<Item>b</Item>\n\t</L>\n</W>\n",
                           target, canonical));
}

void TestXmlPatch::splicesThatDoNotFitAreNotMade() {
    // Splices out of order or past the end are simply not made.
    const QByteArray base{"0123456789"};
    const std::vector<io::Splice> wild{{.at = 4, .remove = 2, .insert = "x"},
                                       {.at = 5, .remove = 1, .insert = "y"},
                                       {.at = 8, .remove = 9, .insert = "z"},
                                       {.at = 9, .remove = 1, .insert = "!"}};
    QCOMPARE(applySplices(base, wild), QByteArray{"0123x678!"});
}

} // namespace

QTEST_GUILESS_MAIN(TestXmlPatch)
#include "test_xml_patch.moc"
