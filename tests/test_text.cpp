#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

#include <QByteArray>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QSizeF>
#include <QString>
#include <QStringConverter>
#include <QTemporaryDir>
#include <QtTest>

#include "app/text_inline.h"
#include "io/text_file.h"
#include "model/text_ref.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_enums.h"
#include "model/widget_font_alias.h"
#include "model/widget_types.h"
#include "render/font_alias.h"
#include "render/font_alias_loader.h"
#include "render/game_stylesheet.h"
#include "render/stylesheet.h"
#include "render/text.h"
#include "render/text_line.h"

using namespace aoui;
namespace fs = std::filesystem;

namespace {

fs::path freshDir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void writeUtf16(const fs::path& path, const QString& text) {
    QFile f(QString::fromStdString(path.string()));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("\xff\xfe", 2); // UTF-16LE BOM
    QStringEncoder enc(QStringConverter::Utf16LE);
    f.write(enc(text));
}

model::TextRef refTo(const fs::path& dir, const char* file) {
    model::TextRef r;
    r.directory = dir;
    r.file = file;
    r.href = file;
    return r;
}

} // namespace

namespace {

class TestText : public QObject {
    Q_OBJECT

private slots:
    void measuredGlyphs() {
        render::ResolvedText text;
        text.text = QStringLiteral("I");
        const auto narrow = render::measureText(text, {150, 32}, 1);
        text.text = QStringLiteral("WWWWWW");
        const auto wide = render::measureText(text, {150, 32}, 1);
        QVERIFY(narrow.visible.width() > 0);
        QVERIFY(wide.visible.width() > narrow.visible.width());
        QVERIFY(wide.visible.width() < 150);
        QVERIFY(render::measureText(text, {150, 32}, 2).visible.width() > wide.visible.width());
        text.text = QStringLiteral("Длинная подпись на русском языке");
        QVERIFY(render::measureText(text, {90, 32}, 1).clippedWidth);
        text.style.wrap = true;
        QVERIFY(render::measureText(text, {90, 32}, 1).clippedHeight);
        QVERIFY(!render::measureText(text, {90, 200}, 1).clippedHeight);
    }
    void containerMeasuresEachRowInItsOwnBox();
    void resolvesPlaceholderAndInlineStyle();
    void defaultTagSubstitutesWhenNoTaggedValue();
    void invalidWhenNoFormatFile();
    void classFromStyleSheetWithInlineOverride();
    void aSpanRoundEverythingIsTheWidgetsStyle();
    void spansThatDifferKeepTheirOwnStyle();
    void aNestedSpanKeepsWhatItDoesNotSet();
    void setClassValRestylesOneSpan();
    void markupWhiteSpaceIsOneSpace();
    void aBreakElementBreaksTheLine();
    void aClassElementStylesItsSpan();
    void theRootElementsNameIsAClass();
    void everyTextStartsFromTheDefaultClass();
    void theGamesSheetIsUnderTheAddons();
    void anUnsetCaptionIsEmptyInARun();
    void utf8CaptionReference();
    void resolvesButtonCaption();
    void placeholderFromLocalizedStrings();
    void parsesOutlineAndShadow();
    void parsesAlignY();
    void mapsGameFontNames();
    void buildsTableFromFontAliasModel();
    void textFileRoundTripsEncoding();
    void inlineEditTargetsAreWidgetLocalOnly();
};

void TestText::containerMeasuresEachRowInItsOwnBox() {
    const std::array lines{
        render::TextLine{
            .text = QStringLiteral("one two three four"),
            .markup = QStringLiteral(
                R"(<html aligny="bottom"><r name="x"><html color="0xFFFF0000" fontsize="22">one two three four</html></r></html>)")},
        render::TextLine{.text = QStringLiteral("plain"),
                         .markup = QStringLiteral("<html>plain</html>")}};
    render::TextContext context;
    context.runtimeLines = [&lines](const model::Widget&) {
        return std::span<const render::TextLine>{lines};
    };
    model::WidgetTextContainer container;
    container.elementsInterval = 7;
    const auto text = render::resolveContainerText(container, context);
    QCOMPARE(text.rows.size(), lines.size());
    const auto& first = text.rows.front();
    QCOMPARE(first.style.color, QColor(Qt::red));
    QCOMPARE(first.style.pixelSize, 22);
    const QSizeF narrow{100, 400};
    const auto height = render::measureText(first, narrow, 1.0F).fullHeight;
    QVERIFY(height > render::measureText(first, {400, 400}, 1.0F).fullHeight);
    const auto all = render::measureText(text, narrow, 1.0F);
    QCOMPARE(all.fullHeight,
             height + 7.0 + render::measureText(text.rows.back(), narrow, 1.0F).fullHeight);
    QVERIFY(all.visible.top() < height);
    QVERIFY(!all.clippedHeight);
    const auto clipped = render::measureText(text, {100, height}, 1.0F);
    QVERIFY(clipped.clippedHeight);
    QVERIFY(!clipped.visible.isEmpty());
    QCOMPARE(clipped.fullHeight, all.fullHeight);
    container.elementFixedSize = 64.0F;
    const auto fixed = render::resolveContainerText(container, context);
    const auto measured = render::measureText(fixed, {400, 400}, 1.0F);
    QCOMPARE(measured.fullHeight, 135.0);
    QVERIFY(measured.visible.top() > 0.0 && measured.visible.top() < 64.0);
}

// A format file with a placeholder + inline style resolves to the substituted
// value (read from a second UTF-16 file) carrying the parsed color/size/align.
void TestText::resolvesPlaceholderAndInlineStyle() {
    const fs::path dir = freshDir("aoui_text_inline");
    writeUtf16(dir / "fmt.txt", QStringLiteral("<body color=\"0xff80b0ff\" fontsize=\"18\" "
                                               "alignx=\"right\"><r name=\"t\"/></body>"));
    writeUtf16(dir / "val.txt", QStringLiteral("Привет, мир"));

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");
    model::WidgetTextTaggedValue v;
    v.Tag = "t";
    v.TagValueFileRef = refTo(dir, "val.txt");
    tv.TextValues.push_back(v);
    tv.TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;

    const render::ResolvedText rt = render::resolveText(tv);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("Привет, мир"));
    QCOMPARE(rt.style.color, QColor(0x80, 0xb0, 0xff, 0xff));
    QCOMPARE(rt.style.pixelSize, 18);
    QVERIFY(rt.style.alignX.testFlag(Qt::AlignRight));
    QVERIFY(rt.style.alignY.testFlag(Qt::AlignVCenter));

    // The resolved text actually rasterizes to visible glyphs.
    QImage img(220, 64, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        QFont font;
        font.setPixelSize(rt.style.pixelSize);
        p.setFont(font);
        p.setPen(rt.style.color);
        p.drawText(img.rect(), static_cast<int>(rt.style.alignX | rt.style.alignY), rt.text);
    }
    int painted = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(img.pixel(x, y)) > 0)
                ++painted;
    QVERIFY2(painted > 20, "expected glyph pixels to be drawn");

    const QByteArray dump = qgetenv("AOUI_TEXT_DUMP");
    if (!dump.isEmpty())
        img.save(QString::fromUtf8(dump));
}

// With no matching tagged value, the placeholder falls back to DefaultTag.
void TestText::defaultTagSubstitutesWhenNoTaggedValue() {
    const fs::path dir = freshDir("aoui_text_default");
    writeUtf16(dir / "fmt.txt", QStringLiteral("<body><r name=\"caption\"/></body>"));

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");
    tv.DefaultTag = "Fallback";

    const render::ResolvedText rt = render::resolveText(tv);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("Fallback"));
}

void TestText::invalidWhenNoFormatFile() {
    const model::WidgetTextView tv; // FormatFileRef empty
    QVERIFY(!render::resolveText(tv).valid);
}

// The element's `class` pulls font/size/colour from the stylesheet; an inline
// attribute on the same element overrides the class value.
void TestText::classFromStyleSheetWithInlineOverride() {
    const fs::path dir = freshDir("aoui_text_css");
    writeUtf16(dir / "fmt.txt",
               QStringLiteral("<body class=\"title\" color=\"0xffff0000\">Hi</body>"));

    model::WidgetCss css;
    model::WidgetCssSelector sel;
    sel.Name = "title";
    sel.Items.push_back({.Key = "fontsize", .Value = "30"});
    sel.Items.push_back({.Key = "color", .Value = "0xff00ff00"}); // green from the class
    sel.Items.push_back({.Key = "alignx", .Value = "center"});
    css.Selectors.push_back(sel);
    render::TextContext ctx;
    ctx.styles = render::buildStyleSheet({&css});

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");

    const render::ResolvedText rt = render::resolveText(tv, ctx);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("Hi"));
    QCOMPARE(rt.style.pixelSize, 30);                       // from the class
    QVERIFY(rt.style.alignX.testFlag(Qt::AlignHCenter));    // from the class
    QCOMPARE(rt.style.color, QColor(0xff, 0x00, 0x00, 0xff)); // inline red overrides class green
}

namespace {

// Three classes for the span cases: a red one that also centres, a blue one
// that is also bigger, and a bold one to nest the others in.
[[nodiscard]] render::TextContext spanClasses() {
    model::WidgetCss css;
    model::WidgetCssSelector red;
    red.Name = "red";
    red.Items.push_back({.Key = "color", .Value = "0xffff0000"});
    red.Items.push_back({.Key = "alignx", .Value = "center"});
    css.Selectors.push_back(red);
    model::WidgetCssSelector blue;
    blue.Name = "blue";
    blue.Items.push_back({.Key = "color", .Value = "0xff0000ff"});
    blue.Items.push_back({.Key = "fontsize", .Value = "30"});
    css.Selectors.push_back(blue);
    model::WidgetCssSelector big;
    big.Name = "big";
    big.Items.push_back({.Key = "fontsize", .Value = "40"});
    css.Selectors.push_back(big);
    render::TextContext ctx;
    ctx.styles = render::buildStyleSheet({&css});
    return ctx;
}

[[nodiscard]] render::ResolvedText resolvedMarkup(const QString& markup,
                                                  const render::TextContext& ctx) {
    const fs::path dir = freshDir("aoui_text_spans");
    writeUtf16(dir / "fmt.txt", markup);
    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");
    return render::resolveText(tv, ctx);
}

} // namespace

// One <rs> round the whole text is the widget's style -- the common case, and
// drawn exactly as it always was: no spans, the class in `style`.
void TestText::aSpanRoundEverythingIsTheWidgetsStyle() {
    const render::ResolvedText rt =
        resolvedMarkup(QStringLiteral("<body> <rs class=\"red\">Hi</rs> </body>"), spanClasses());
    QCOMPARE(rt.text, QStringLiteral("Hi"));
    QVERIFY(rt.spans.empty());
    QCOMPARE(rt.style.color, QColor(255, 0, 0));
    QVERIFY(rt.style.alignX.testFlag(Qt::AlignHCenter));
}

// Spans that differ keep their own look: TargetInfoLine.txt colours each of
// its three numbers. Characters outside every span take the root's style;
// the block's alignment comes from the first classed span, as the whole
// style used to.
void TestText::spansThatDifferKeepTheirOwnStyle() {
    const render::ResolvedText rt = resolvedMarkup(
        QStringLiteral("<body color=\"0xff00ff00\"><rs class=\"red\">A</rs> "
                       "<rs class=\"blue\">B</rs>C</body>"),
        spanClasses());
    QCOMPARE(rt.text, QStringLiteral("A BC"));
    QCOMPARE(rt.spans.size(), std::size_t{2});
    const auto& [first, second] = std::pair{rt.spans.front(), rt.spans.back()};
    QCOMPARE(first.start, qsizetype{0});
    QCOMPARE(first.length, qsizetype{1});
    QCOMPARE(first.style.color, QColor(255, 0, 0));
    QCOMPARE(second.start, qsizetype{2});
    QCOMPARE(second.length, qsizetype{1});
    QCOMPARE(second.style.color, QColor(0, 0, 255));
    QCOMPARE(second.style.pixelSize, 30);
    QCOMPARE(rt.style.color, QColor(0, 255, 0)); // "C" and the space: the root's
    QVERIFY(rt.style.alignX.testFlag(Qt::AlignHCenter)); // the block: the first span's
}

// A nested span starts from the one around it; trimming the text moves the
// spans with the characters they cover.
void TestText::aNestedSpanKeepsWhatItDoesNotSet() {
    const render::ResolvedText rt = resolvedMarkup(
        QStringLiteral("<body>  <rs class=\"big\">x<rs class=\"red\">y</rs></rs>z</body>"),
        spanClasses());
    QCOMPARE(rt.text, QStringLiteral("xyz"));
    QCOMPARE(rt.spans.size(), std::size_t{2});
    QCOMPARE(rt.spans.front().start, qsizetype{0}); // "x", after the two spaces went
    QCOMPARE(rt.spans.front().style.pixelSize, 40);
    QCOMPARE(rt.spans.back().start, qsizetype{1}); // "y": big AND red
    QCOMPARE(rt.spans.back().style.pixelSize, 40);
    QCOMPARE(rt.spans.back().style.color, QColor(255, 0, 0));
}

// SetClassVal switches one span's class for the run; the rest keep theirs.
void TestText::setClassValRestylesOneSpan() {
    render::TextContext ctx = spanClasses();
    ctx.runtimeValue = [](const model::Widget&, QStringView tag) -> std::optional<QString> {
        if (tag == u"rs:red")
            return QStringLiteral("blue");
        return std::nullopt;
    };
    const render::ResolvedText rt = resolvedMarkup(
        QStringLiteral("<body><rs class=\"red\">A</rs><rs class=\"big\">B</rs></body>"), ctx);
    QCOMPARE(rt.spans.size(), std::size_t{2});
    QCOMPARE(rt.spans.front().style.color, QColor(0, 0, 255)); // red, switched to blue
    QCOMPARE(rt.spans.back().style.pixelSize, 40);
}

// A format file is laid out one tag a line, and none of that layout is text:
// the game shows UniverseMeter's row -- index, dot, line end, tabs, name -- as
// "1. Name" on one line. What a placeholder brings is data and is not touched.
void TestText::markupWhiteSpaceIsOneSpace() {
    const fs::path dir = freshDir("aoui_text_space");
    writeUtf16(dir / "fmt.txt",
               QStringLiteral("<header>\r\n\t<rs class=\"class\">\r\n\t\t<r name=\"Index\"/>. \r\n"
                              "\t\t<r name=\"Name\"/>  (\t<r name=\"Gap\"/> )\r\n\t</rs>\r\n"
                              "</header>"));
    render::TextContext ctx;
    ctx.strings.insert(QStringLiteral("Index"), QStringLiteral("1"));
    ctx.strings.insert(QStringLiteral("Name"), QStringLiteral("Two  words"));
    ctx.strings.insert(QStringLiteral("Gap"), QStringLiteral("a\nb"));
    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");

    const render::ResolvedText rt = render::resolveText(tv, ctx);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("1. Two  words ( a\nb )"));
    QVERIFY(rt.spans.empty());
}

// The one way markup breaks a line. The space the layout left on either side
// of the break belongs to neither line.
void TestText::aBreakElementBreaksTheLine() {
    const render::TextContext ctx;
    const render::ResolvedText rt =
        resolvedMarkup(QStringLiteral("<body>First \n\t<br/>\n\tSecond<br/>Third</body>"), ctx);
    QCOMPARE(rt.text, QStringLiteral("First\nSecond\nThird"));
}

// A class of the sheet used as an ELEMENT styles what it wraps -- the game's
// <tip_red>, <Neutral> and the rest. A name the sheet does not know stays
// transparent, and an <r> is never mistaken for a class.
void TestText::aClassElementStylesItsSpan() {
    render::TextContext ctx = spanClasses();
    ctx.strings.insert(QStringLiteral("red"), QStringLiteral("value"));
    const render::ResolvedText rt = resolvedMarkup(
        QStringLiteral(
            "<body>plain <red>hot</red> <unknown>same</unknown> <r name=\"red\"/></body>"),
        ctx);
    QCOMPARE(rt.text, QStringLiteral("plain hot same value"));
    QCOMPARE(rt.spans.size(), std::size_t{1});
    QCOMPARE(rt.spans.front().start, qsizetype{6});
    QCOMPARE(rt.spans.front().length, qsizetype{3});
    QCOMPARE(rt.spans.front().style.color, QColor(0xff, 0x00, 0x00));
    QCOMPARE(rt.style.color, QColor(0xff, 0xff, 0xff));

    // Round everything, it is simply the text's style -- with the attributes
    // written on the element over the class.
    const render::ResolvedText whole =
        resolvedMarkup(QStringLiteral("<body><blue fontsize=\"12\">all</blue></body>"), ctx);
    QVERIFY(whole.spans.empty());
    QCOMPARE(whole.style.color, QColor(0x00, 0x00, 0xff));
    QCOMPARE(whole.style.pixelSize, 12);
}

// <header>, <button>, <body>: the root's own name is the widest class, under
// its `class` attribute and under what is written on it.
void TestText::theRootElementsNameIsAClass() {
    const render::TextContext ctx = spanClasses();
    const render::ResolvedText named = resolvedMarkup(QStringLiteral("<blue>x</blue>"), ctx);
    QCOMPARE(named.style.color, QColor(0x00, 0x00, 0xff));
    QCOMPARE(named.style.pixelSize, 30);

    const render::ResolvedText classed =
        resolvedMarkup(QStringLiteral("<blue class=\"big\" color=\"0xff00ff00\">x</blue>"), ctx);
    QCOMPARE(classed.style.pixelSize, 40);                   // class over the name
    QCOMPARE(classed.style.color, QColor(0x00, 0xff, 0x00)); // attribute over both
}

// The sheet's `default` class is where every text begins; a sheet without one
// (a bare context) leaves the built-in look alone.
void TestText::everyTextStartsFromTheDefaultClass() {
    model::WidgetCss css;
    model::WidgetCssSelector base;
    base.Name = "default";
    base.Items.push_back({.Key = "fontsize", .Value = "22"});
    base.Items.push_back({.Key = "color", .Value = "0xff102030"});
    css.Selectors.push_back(base);
    render::TextContext ctx;
    ctx.styles = render::buildStyleSheet({&css});

    const render::ResolvedText rt =
        resolvedMarkup(QStringLiteral("<unknown fontsize=\"9\">x</unknown>"), ctx);
    QCOMPARE(rt.style.pixelSize, 9);
    QCOMPARE(rt.style.color, QColor(0x10, 0x20, 0x30));

    const render::ResolvedText bare =
        resolvedMarkup(QStringLiteral("<unknown>x</unknown>"), render::TextContext{});
    QCOMPARE(bare.style, render::TextStyle{});
}

// The bundled game sheet answers for the classes an addon never declares, and
// the addon's own sheet, laid over it, wins where the two meet.
void TestText::theGamesSheetIsUnderTheAddons() {
    const render::StyleSheet& game = render::gameStyleSheet();
    QVERIFY(game.contains(render::kDefaultTextClass));
    QCOMPARE(game.properties(u"tip_red").value(QStringLiteral("color")),
             QStringLiteral("0xffff3820"));
    QCOMPARE(game.properties(u"header").value(QStringLiteral("fontname")),
             QStringLiteral("AllodsFantasy"));
    QVERIFY(!game.contains(u"no_such_class"));

    model::WidgetCss css;
    model::WidgetCssSelector mine;
    mine.Name = "tip_red";
    mine.Items.push_back({.Key = "color", .Value = "0xff000001"});
    css.Selectors.push_back(mine);
    const render::StyleSheet both = render::buildStyleSheet({&css}, game);
    QCOMPARE(both.properties(u"tip_red").value(QStringLiteral("color")),
             QStringLiteral("0xff000001"));
    QVERIFY(both.contains(u"Neutral"));

    // A document that is not a WidgetCss, or stops half way, is no sheet -- not
    // a failure.
    QVERIFY(render::parseWidgetCss(u"<Other/>").classes.isEmpty());
    QVERIFY(render::parseWidgetCss(u"<WidgetCss><Selectors><Item><Name>a").classes.isEmpty());
}

// A caption nothing has set shows its tag to the author and nothing to the
// player: UniverseMeter's button read "button_label" in a run.
void TestText::utf8CaptionReference() {
    const fs::path dir = freshDir("aoui_text_reference");
    const auto path = dir / "title.txt";
    const auto title = QStringLiteral("Карта мира");
    QVERIFY(io::writeTextFile(path, title, io::TextEncoding::Utf8));
    model::WidgetButton button;
    button.TextTag = "title";
    model::WidgetButtonVariant variant;
    writeUtf16(dir / "format.txt", QStringLiteral("<button><r name=\"title\"/></button>"));
    variant.StateNormal.FormatFileRef = refTo(dir, "format.txt");
    variant.TextFileRef = refTo(dir, "title.txt");
    QCOMPARE(variant.TextFileRef.href, "title.txt");
    button.Variants.push_back(variant);
    QCOMPARE(render::resolveButtonText(button, render::TextContext{}).text, title);
}

void TestText::anUnsetCaptionIsEmptyInARun() {
    const fs::path dir = freshDir("aoui_text_unset");
    writeUtf16(dir / "btn.txt", QStringLiteral("<button><r name=\"button_label\"/></button>"));
    model::WidgetButton button;
    button.TextTag = "button_label";
    model::WidgetButtonVariant variant;
    variant.StateNormal.FormatFileRef = refTo(dir, "btn.txt");
    variant.TextFileRef = variant.StateNormal.FormatFileRef; // ModernUI uses one template for both
    button.Variants.push_back(variant);

    render::TextContext ctx;
    QCOMPARE(render::resolveButtonText(button, ctx).text, QStringLiteral("button_label"));

    ctx.runtimeValue = [](const model::Widget&, QStringView) -> std::optional<QString> {
        return std::nullopt;
    };
    QVERIFY(!render::resolveButtonText(button, ctx).valid);

    // A localized string by that name is still the caption, run or not.
    ctx.strings.insert(QStringLiteral("button_label"), QStringLiteral("Go"));
    QCOMPARE(render::resolveButtonText(button, ctx).text, QStringLiteral("Go"));
    writeUtf16(dir / "label.txt", QStringLiteral("Next"));
    button.Variants.front().TextFileRef = refTo(dir, "label.txt");
    QCOMPARE(render::resolveButtonText(button, ctx).text, QStringLiteral("Next"));
}

// A button resolves its Normal-state format, filling the placeholder from TextTag.
void TestText::resolvesButtonCaption() {
    const fs::path dir = freshDir("aoui_text_button");
    writeUtf16(dir / "btn.txt", QStringLiteral("<button><r name=\"cap\"/></button>"));

    model::WidgetButton button;
    button.TextTag = "cap";
    model::WidgetButtonVariant variant;
    variant.StateNormal.FormatFileRef = refTo(dir, "btn.txt");
    button.Variants.push_back(variant);

    render::TextContext ctx;
    ctx.strings.insert(QStringLiteral("cap"), QStringLiteral("OK"));
    const render::ResolvedText rt = render::resolveButtonText(button, ctx);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("OK"));
}

// A placeholder with no widget-local tagged value resolves from the addon's
// localized strings (textsGroups), keyed by the placeholder name.
void TestText::placeholderFromLocalizedStrings() {
    const fs::path dir = freshDir("aoui_text_loc");
    writeUtf16(dir / "fmt.txt", QStringLiteral("<body><r name=\"greeting\"/></body>"));

    render::TextContext ctx;
    ctx.strings.insert(QStringLiteral("greeting"), QStringLiteral("Здравствуй"));

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");

    const render::ResolvedText rt = render::resolveText(tv, ctx);
    QVERIFY(rt.valid);
    QCOMPARE(rt.text, QStringLiteral("Здравствуй"));
}

// outline (width) and shadow style attributes parse off the element.
void TestText::parsesOutlineAndShadow() {
    const fs::path dir = freshDir("aoui_text_fx");
    writeUtf16(dir / "fmt.txt", QStringLiteral("<body outline=\"2\" shadow=\"1\">Fx</body>"));

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "fmt.txt");

    const render::ResolvedText rt = render::resolveText(tv);
    QVERIFY(rt.valid);
    QCOMPARE(rt.style.outline, 2);
    QVERIFY(rt.style.shadow);
}

// aligny is the format's own vertical alignment, the sibling of alignx: it
// wins over the widget's TextStyle.Align (TetraMeter's rows declare none and
// say aligny="middle"), and a word it does not know leaves the widget's be.
void TestText::parsesAlignY() {
    const fs::path dir = freshDir("aoui_text_aligny");
    writeUtf16(dir / "middle.txt", QStringLiteral("<html aligny=\"middle\">Row</html>"));
    writeUtf16(dir / "bottom.txt", QStringLiteral("<html aligny=\"bottom\">Row</html>"));
    writeUtf16(dir / "odd.txt", QStringLiteral("<html aligny=\"sideways\">Row</html>"));

    model::WidgetTextView tv;
    tv.FormatFileRef = refTo(dir, "middle.txt");
    QVERIFY(render::resolveText(tv).style.alignY.testFlag(Qt::AlignVCenter));

    tv.TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_TOP;
    tv.FormatFileRef = refTo(dir, "bottom.txt");
    QVERIFY(render::resolveText(tv).style.alignY.testFlag(Qt::AlignBottom));

    tv.TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
    tv.FormatFileRef = refTo(dir, "odd.txt");
    QVERIFY(render::resolveText(tv).style.alignY.testFlag(Qt::AlignVCenter));
}

// The builtin alias table maps game font names to real family chains, carries
// the bold/italic flags, and passes unknown names through as literal families.
void TestText::mapsGameFontNames() {
    const render::FontAliasTable t = render::FontAliasTable::builtin();
    QCOMPARE(t.resolve(u"AllodsFantasy").families, (QStringList{QStringLiteral("AllodsWest")}));
    const render::ResolvedFont sys = t.resolve(u"AllodsSystem");
    QCOMPARE(sys.families.first(), QStringLiteral("Arial"));         // canonical: no Arial Narrow
    QCOMPARE(sys.families.last(), QStringLiteral("AllodsWest"));     // ultimate fallback
    QCOMPARE(t.resolve(u"AllodsConsole").families.first(), QStringLiteral("Consolas"));

    const render::ResolvedFont boldItalic = t.resolve(u"ContentNarrowBoldItalic");
    QVERIFY(boldItalic.bold);
    QVERIFY(boldItalic.italic);

    QCOMPARE(t.resolve(u"Whatever").families,
             (QStringList{QStringLiteral("Whatever")})); // pass-through
}

// A parsed WidgetFontAlias overrides the table: system fonts come from the .txt
// list, the bold/italic flags carry over, and the builtin aliases remain.
void TestText::buildsTableFromFontAliasModel() {
    const fs::path dir = freshDir("aoui_fontalias");
    writeUtf16(dir / "sys.txt", QStringLiteral("Foo\nBar Baz\n"));

    model::WidgetFontAlias fa;
    model::WidgetFontAliasItem item;
    item.alias = "MyAlias";
    item.systemFontsFileName = refTo(dir, "sys.txt");
    item.bold = true;
    fa.Aliases.push_back(item);

    const render::FontAliasTable t = render::buildFontTable(fa);
    const render::ResolvedFont f = t.resolve(u"MyAlias");
    QCOMPARE(f.families, (QStringList{QStringLiteral("Foo"), QStringLiteral("Bar Baz")}));
    QVERIFY(f.bold);
    QVERIFY(!t.resolve(u"AllodsFantasy").families.isEmpty()); // builtin still present
}

// The localization matrix / text editor round-trip every encoding through
// io/text_file.h: a UTF-16 LE .txt (the Allods convention) comes back as the
// same string and is written back byte-for-byte with its BOM.
void TestText::textFileRoundTripsEncoding() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path p = std::filesystem::path(tmp.path().toStdString()) / "s.txt";

    const QString original = QStringLiteral("Русский текст 123");
    QVERIFY(io::writeTextFile(p, original, io::TextEncoding::Utf16LE));

    // Raw bytes start with the LE BOM and carry no trailing NUL noise.
    QFile raw(QString::fromStdString(p.string()));
    QVERIFY(raw.open(QIODevice::ReadOnly));
    const QByteArray bytes = raw.readAll();
    QCOMPARE(quint8(bytes.at(0)), quint8(0xFF));
    QCOMPARE(quint8(bytes.at(1)), quint8(0xFE));

    const io::TextContent back = io::readTextFile(p);
    QVERIFY(back.ok);
    QCOMPARE(back.encoding, io::TextEncoding::Utf16LE);
    QCOMPARE(back.text, original);
}

// The canvas inline editor only offers widget-local TextValues whose .txt is
// really on disk — ingame refs, missing files and the shared format are out.
void TestText::inlineEditTargetsAreWidgetLocalOnly() {
    const fs::path dir = freshDir("aoui_text_targets");
    QVERIFY(io::writeTextFile(dir / "val.txt", QStringLiteral("Привет"),
                              io::TextEncoding::Utf16LE));

    model::WidgetTextView tv;
    model::WidgetTextTaggedValue good;
    good.Tag = "greeting";
    good.TagValueFileRef.directory = dir;
    good.TagValueFileRef.file = "val.txt";
    good.TagValueFileRef.href = "val.txt";
    model::WidgetTextTaggedValue missing;
    missing.Tag = "missing";
    missing.TagValueFileRef.directory = dir;
    missing.TagValueFileRef.file = "absent.txt";
    missing.TagValueFileRef.href = "absent.txt";
    model::WidgetTextTaggedValue ingame;
    ingame.Tag = "stock";
    ingame.TagValueFileRef.file = "/Interface/x.txt";
    ingame.TagValueFileRef.href = "/Interface/x.txt";
    ingame.TagValueFileRef.isIngame = true;
    tv.TextValues = {good, missing, ingame};

    const auto targets = app::inline_text::editTargets(tv);
    QCOMPARE(targets.size(), std::size_t{1});
    QCOMPARE(targets.front().tag, QStringLiteral("greeting"));
    QCOMPARE(targets.front().file, dir / "val.txt");

    // Round-trip the edit the way the overlay commits it.
    const io::TextContent before = io::readTextFile(targets.front().file);
    QVERIFY(before.ok);
    QCOMPARE(before.encoding, io::TextEncoding::Utf16LE);
    QVERIFY(io::writeTextFile(targets.front().file, QStringLiteral("Пока"), before.encoding));
    const io::TextContent after = io::readTextFile(targets.front().file);
    QCOMPARE(after.text, QStringLiteral("Пока"));
    QCOMPARE(after.encoding, io::TextEncoding::Utf16LE);
}

} // namespace

QTEST_MAIN(TestText)
#include "test_text.moc"
