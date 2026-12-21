// The Output dock: links out of log text, the filter with its context lines
// and categories, and the bounded document.
//
// The links are the part worth being wrong about. A log line quotes paths
// from three sources -- the loader, the validator, Lua tracebacks -- and
// also times, resolutions and bare numbers, all with colons. The parser must
// underline the first three and none of the rest.

#include <cstddef>
#include <optional>

#include <QComboBox>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include "app/OutputPane.h"
#include "app/output_filter.h"
#include "app/output_links.h"

using namespace aoui::app;
using output::Category;
using output::FilterSpec;
using output::Level;

namespace {

// A resolver that knows three files and nothing else.
std::optional<QString> knownFiles(const QString& candidate) {
    static const QStringList known = {QStringLiteral("/addons/Demo/Scripts/Init.lua"),
                                      QStringLiteral("/addons/Demo/Textures/a.(UITexture).xdb"),
                                      QStringLiteral("C:/Users/me/Demo/Scripts/Init.lua")};
    QString normalized = QString(candidate).replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (known.contains(normalized))
        return normalized;
    // Relative to the demo addon.
    QString joined = QStringLiteral("/addons/Demo/") + normalized;
    if (known.contains(joined))
        return joined;
    return std::nullopt;
}

class TestOutput : public QObject {
    Q_OBJECT

private slots:
    void tracebackLinesLink();
    void sourcesCombineWithFilters();
    void windowsAndRelativePathsLink();
    void timesAndResolutionsDoNot();
    void unknownFilesAreNotLinks();
    void blockStateRoundTrips();
    void substringFilterHidesTheRest();
    void invertedFilterShowsTheRest();
    void contextLinesSurroundAMatch();
    void hiddenCategoriesNeverShowEvenAsContext();
    void badRegexIsRefusedNotSilentlyEmpty();
    void categoriesAloneFilterWithoutAPattern();
    void aClickOnALinkOpensTheFile();
    void theDocumentIsBoundedAndSaysSo();
    void grayingOutKeepsTheText();
    void laterLinesFollowTheFilter();
};

void TestOutput::sourcesCombineWithFilters() {
    OutputPane pane;
    pane.setFilterSpec({});
    pane.append({.text = "first", .category = Category::Addon}, "One");
    pane.append({.text = "second\nthird", .category = Category::Addon}, "Two");
    auto* sources = pane.findChild<QComboBox*>("outputSources");
    QVERIFY(sources);
    QCOMPARE(sources->count(), 3);
    sources->setCurrentIndex(2);
    QCOMPARE(pane.visibleLineCount(), 2);
    pane.setFilterSpec({.pattern = "second"});
    QCOMPARE(pane.visibleLineCount(), 1);
    pane.append({.text = "second", .category = Category::Addon}, "One");
    QCOMPARE(pane.visibleLineCount(), 1);
    sources->setCurrentIndex(0);
    QCOMPARE(pane.visibleLineCount(), 2);
    pane.clear();
    QCOMPARE(sources->count(), 1);
}

void TestOutput::tracebackLinesLink() {
    const auto links = output::findLinks(
        QStringLiteral("\t/addons/Demo/Scripts/Init.lua:19: in function 'onEvent'"), knownFiles);
    QCOMPARE(links.size(), std::size_t{1});
    QCOMPARE(links.at(0).file, QStringLiteral("/addons/Demo/Scripts/Init.lua"));
    QCOMPARE(links.at(0).line, 19);
    QCOMPARE(links.at(0).start, qsizetype{1});
    QCOMPARE(links.at(0).length, qsizetype{32}); // the path plus ":19"
}

void TestOutput::windowsAndRelativePathsLink() {
    const auto win =
        output::findLinks(QStringLiteral("C:\\Users\\me\\Demo\\Scripts\\Init.lua:7: oops"), knownFiles);
    QCOMPARE(win.size(), std::size_t{1});
    QCOMPARE(win.at(0).file, QStringLiteral("C:/Users/me/Demo/Scripts/Init.lua"));
    QCOMPARE(win.at(0).line, 7);

    const auto rel = output::findLinks(
        QStringLiteral("texture Textures/a.(UITexture).xdb:3 has no .bin; see Scripts/Init.lua:40"),
        knownFiles);
    QCOMPARE(rel.size(), std::size_t{2});
    QCOMPARE(rel.at(0).file, QStringLiteral("/addons/Demo/Textures/a.(UITexture).xdb"));
    QCOMPARE(rel.at(0).line, 3);
    QCOMPARE(rel.at(1).file, QStringLiteral("/addons/Demo/Scripts/Init.lua"));
    QCOMPARE(rel.at(1).line, 40);
}

void TestOutput::timesAndResolutionsDoNot() {
    const auto none = output::findLinks(
        QStringLiteral("[12:30:05] resolution 1280x1024: 3 widgets, ratio 16:9, port :8080"),
        [](const QString&) { return std::optional<QString>(QStringLiteral("/never")); });
    QVERIFY(none.empty());
}

void TestOutput::unknownFilesAreNotLinks() {
    const auto none =
        output::findLinks(QStringLiteral("/addons/Other/Scripts/Init.lua:19: nope"), knownFiles);
    QVERIFY(none.empty());
}

void TestOutput::blockStateRoundTrips() {
    for (int level = 0; level <= 2; ++level)
        for (int category = 0; category < output::kCategoryCount; ++category) {
            const output::BlockState state{.level = static_cast<Level>(level),
                                           .category = static_cast<Category>(category)};
            const std::optional<output::BlockState> back =
                output::unpackState(output::packState(state));
            QVERIFY(back.has_value());
            QCOMPARE(back->level, state.level);
            QCOMPARE(back->category, state.category);
        }
    QVERIFY(!output::unpackState(-1).has_value()); // a block nobody stamped
}

// Lines the filter tests share: five lines, two of them errors from the emulator.
OutputPane& fill(OutputPane& pane) {
    pane.append({.text = QStringLiteral("loading addon")});
    pane.append({.text = QStringLiteral("error: widget missing"),
                 .level = Level::Error,
                 .category = Category::Emulator});
    pane.append({.text = QStringLiteral("the addon says hello"), .category = Category::Addon});
    pane.append({.text = QStringLiteral("Error in handler"),
                 .level = Level::Error,
                 .category = Category::Emulator});
    pane.append({.text = QStringLiteral("tool finished"), .category = Category::Tools});
    return pane;
}

void TestOutput::substringFilterHidesTheRest() {
    OutputPane pane;
    fill(pane);
    QCOMPARE(pane.lineCount(), 5);
    QCOMPARE(pane.visibleLineCount(), 5);
    pane.setFilterSpec({.pattern = QStringLiteral("error")});
    QCOMPARE(pane.visibleLineCount(), 2); // case-insensitive by default
    pane.setFilterSpec({.pattern = QStringLiteral("error"), .caseSensitive = true});
    QCOMPARE(pane.visibleLineCount(), 1);
    pane.setFilterSpec({});
    QCOMPARE(pane.visibleLineCount(), 5);
}

void TestOutput::invertedFilterShowsTheRest() {
    OutputPane pane;
    fill(pane);
    pane.setFilterSpec({.pattern = QStringLiteral("error"), .inverted = true});
    QCOMPARE(pane.visibleLineCount(), 3);
    // An empty pattern inverted is still everything: there is nothing to invert.
    FilterSpec emptyInverted;
    emptyInverted.inverted = true;
    pane.setFilterSpec(emptyInverted);
    QCOMPARE(pane.visibleLineCount(), 5);
}

void TestOutput::contextLinesSurroundAMatch() {
    OutputPane pane;
    fill(pane);
    pane.setFilterSpec({.pattern = QStringLiteral("hello"), .before = 1, .after = 1});
    QCOMPARE(pane.visibleLineCount(), 3); // lines 2, 3, 4
    pane.setFilterSpec({.pattern = QStringLiteral("loading"), .before = 3, .after = 0});
    QCOMPARE(pane.visibleLineCount(), 1); // context above the first line is nothing
}

void TestOutput::hiddenCategoriesNeverShowEvenAsContext() {
    OutputPane pane;
    fill(pane);
    FilterSpec spec{.pattern = QStringLiteral("hello"), .before = 1, .after = 1};
    spec.categories &= ~output::categoryBit(Category::Emulator);
    pane.setFilterSpec(spec);
    QCOMPARE(pane.visibleLineCount(), 1); // both neighbours are the emulator's
}

void TestOutput::badRegexIsRefusedNotSilentlyEmpty() {
    OutputPane pane;
    fill(pane);
    pane.setFilterSpec({.pattern = QStringLiteral("err("), .regex = true});
    QVERIFY(pane.filterError().has_value());
    QCOMPARE(pane.visibleLineCount(), 5); // the broken pattern filters nothing
    // A line starts with its time stamp, so `^` anchors to that, not to the
    // message; a word boundary is the honest anchor.
    pane.setFilterSpec({.pattern = QStringLiteral("\\berr.r\\b"), .regex = true});
    QVERIFY(!pane.filterError().has_value());
    QCOMPARE(pane.visibleLineCount(), 2);
    pane.setFilterSpec({.pattern = QStringLiteral("^error"), .regex = true});
    QCOMPARE(pane.visibleLineCount(), 0);
}

void TestOutput::categoriesAloneFilterWithoutAPattern() {
    OutputPane pane;
    fill(pane);
    FilterSpec spec;
    spec.categories = output::categoryBit(Category::Addon) | output::categoryBit(Category::Tools);
    pane.setFilterSpec(spec);
    QCOMPARE(pane.visibleLineCount(), 2);
}

void TestOutput::aClickOnALinkOpensTheFile() {
    OutputPane pane;
    pane.setLinkResolver(knownFiles);
    QSignalSpy opened(&pane, &OutputPane::linkActivated);
    pane.append({.text = QStringLiteral("boom at /addons/Demo/Scripts/Init.lua:19: nil"),
                 .level = Level::Error,
                 .category = Category::Emulator});
    // The stamp is 11 characters; the path starts after "boom at ".
    pane.activateLinkAt(0, 11 + 8 + 3);
    QCOMPARE(opened.count(), 1);
    QCOMPARE(opened.first().at(0).toString(), QStringLiteral("/addons/Demo/Scripts/Init.lua"));
    QCOMPARE(opened.first().at(1).toInt(), 19);
    // Outside the link nothing fires.
    pane.activateLinkAt(0, 2);
    QCOMPARE(opened.count(), 1);
    // A message spanning lines keeps a link on its second line.
    pane.append(
        {.text = QStringLiteral("stack traceback:\n\t/addons/Demo/Scripts/Init.lua:7: in main"),
         .level = Level::Error,
         .category = Category::Emulator});
    QCOMPARE(pane.lineCount(), 3);
    pane.activateLinkAt(2, 3);
    QCOMPARE(opened.count(), 2);
    QCOMPARE(opened.last().at(1).toInt(), 7);
}

void TestOutput::theDocumentIsBoundedAndSaysSo() {
    OutputPane pane;
    pane.setMaxLines(3);
    for (int i = 0; i < 5; ++i)
        pane.append({.text = QStringLiteral("line %1").arg(i)});
    QCOMPARE(pane.lineCount(), 3);
    QCOMPARE(pane.discardedLines(), 2);
    QVERIFY(pane.plainText().contains(QStringLiteral("line 4")));
    QVERIFY(!pane.plainText().contains(QStringLiteral("line 0")));
    pane.clear();
    QCOMPARE(pane.discardedLines(), 0);
}

void TestOutput::grayingOutKeepsTheText() {
    OutputPane pane;
    fill(pane);
    const QString before = pane.plainText();
    pane.grayOutOldContent();
    QCOMPARE(pane.plainText(), before);
    pane.append({.text = QStringLiteral("new run")});
    QCOMPARE(pane.lineCount(), 6);
}

void TestOutput::laterLinesFollowTheFilter() {
    OutputPane pane;
    fill(pane);
    pane.setFilterSpec({.pattern = QStringLiteral("error")});
    QCOMPARE(pane.visibleLineCount(), 2);
    pane.append({.text = QStringLiteral("another error"),
                 .level = Level::Error,
                 .category = Category::Emulator});
    pane.append({.text = QStringLiteral("all quiet")});
    QCOMPARE(pane.visibleLineCount(), 3);
    // With context the new match reveals its neighbour above.
    pane.setFilterSpec({.pattern = QStringLiteral("quiet"), .before = 1});
    QCOMPARE(pane.visibleLineCount(), 2);
    pane.append({.text = QStringLiteral("quiet again")});
    QCOMPARE(pane.visibleLineCount(), 3); // "all quiet" is both a match and context
}

} // namespace

QTEST_MAIN(TestOutput)
#include "test_output.moc"
