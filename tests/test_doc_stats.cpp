#include <QtTest>

#include "app/doc_stats.h"
#include "model/widget_types.h"

using namespace aoui;

namespace {

class TestDocStats : public QObject {
    Q_OBJECT

private slots:
    void emptyDocumentCountsNothing();
    void countsWidgetsClassesAndDepth();
    void findsNamesUsedTwice();
    void aSharedWidgetIsCountedOnce();
};

// A null root is not an error and not a zero-widget document with mysterious
// contents: it is nothing, and every number is zero.
void TestDocStats::emptyDocumentCountsNothing() {
    const app::stats::DocumentStats counted = app::stats::collect(nullptr);
    QCOMPARE(counted.objects, 0);
    QCOMPARE(counted.widgets, 0);
    QCOMPARE(counted.maxDepth, 0);
    QVERIFY(counted.byClass.empty());
    QVERIFY(counted.duplicateNames.empty());
}

void TestDocStats::countsWidgetsClassesAndDepth() {
    model::WidgetForm form;
    form.Name = "Form";
    model::WidgetPanel outer;
    outer.Name = "Outer";
    model::WidgetPanel inner;
    inner.Name = "Inner";
    model::WidgetButton button;
    button.Name = "Go";

    outer.Children.push_back({.target = &inner, .href = {}});
    inner.Children.push_back({.target = &button, .href = {}});
    form.Children.push_back({.target = &outer, .href = {}});

    const app::stats::DocumentStats counted = app::stats::collect(&form);
    QCOMPARE(counted.widgets, 4);
    // Form → Outer → Inner → Go: four levels, and the deepest is the button.
    QCOMPARE(counted.maxDepth, 4);
    QCOMPARE(counted.unnamed, 0);

    // Two panels lead the histogram; the form and the button have one each.
    QVERIFY(!counted.byClass.empty());
    QCOMPARE(counted.byClass.front().type, QStringLiteral("WidgetPanel"));
    QCOMPARE(counted.byClass.front().count, 2);

    // An unnamed widget is counted as such -- the game addresses widgets by
    // name, so "how many have none" is a number worth having.
    model::WidgetPanel nameless;
    form.Children.push_back({.target = &nameless, .href = {}});
    QCOMPARE(app::stats::collect(&form).unnamed, 1);
}

void TestDocStats::findsNamesUsedTwice() {
    model::WidgetForm form;
    form.Name = "Form";
    model::WidgetPanel a;
    a.Name = "Panel";
    model::WidgetPanel b;
    b.Name = "Panel";
    model::WidgetPanel c;
    c.Name = "Other";
    form.Children.push_back({.target = &a, .href = {}});
    form.Children.push_back({.target = &b, .href = {}});
    form.Children.push_back({.target = &c, .href = {}});

    const app::stats::DocumentStats counted = app::stats::collect(&form);
    QCOMPARE(counted.duplicateNames.size(), 1U);
    QCOMPARE(counted.duplicateNames.front().name, QStringLiteral("Panel"));
    QCOMPARE(counted.duplicateNames.front().count, 2);

    // The duplicates are found across the WHOLE tree, not among siblings: two
    // widgets with one name collide in the game wherever they sit.
    model::WidgetPanel deep;
    deep.Name = "Other";
    a.Children.push_back({.target = &deep, .href = {}});
    QCOMPARE(app::stats::collect(&form).duplicateNames.size(), 2U);
}

// A widget referenced from two parents is one widget. The tree shows it twice
// (both places are real), but a count that said two would be a count of
// references, not of the thing being counted.
void TestDocStats::aSharedWidgetIsCountedOnce() {
    model::WidgetForm form;
    form.Name = "Form";
    model::WidgetPanel left;
    left.Name = "Left";
    model::WidgetPanel right;
    right.Name = "Right";
    model::WidgetPanel shared;
    shared.Name = "Shared";
    left.Children.push_back({.target = &shared, .href = {}});
    right.Children.push_back({.target = &shared, .href = {}});
    form.Children.push_back({.target = &left, .href = {}});
    form.Children.push_back({.target = &right, .href = {}});

    const app::stats::DocumentStats counted = app::stats::collect(&form);
    QCOMPARE(counted.widgets, 4);
    QVERIFY(counted.duplicateNames.empty()); // "Shared" is one widget, not two
}

} // namespace

QTEST_MAIN(TestDocStats)
#include "test_doc_stats.moc"
