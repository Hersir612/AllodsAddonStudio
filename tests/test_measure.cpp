// The Alt-hover measurement overlay's geometry: gap lines between disjoint
// rects, per-edge distances for contained/overlapping rects, extensions when
// the rects do not overlap on the perpendicular axis.

#include <algorithm>
#include <array>
#include <cstddef>

#include <QtTest/QtTest>

#include "render/layout.h"
#include "render/measure.h"

using aoui::render::measureBetween;
using aoui::render::Measurement;
using aoui::render::Rect;

namespace {

int countVertical(const Measurement& m, bool vertical) {
    int n = 0;
    for (const auto& ln : m.lines)
        n += ln.vertical == vertical ? 1 : 0;
    return n;
}

class TestMeasure : public QObject {
    Q_OBJECT

private slots:
    void disjointHorizontalGap();
    void containedRectMeasuresInsets();
    void identicalRectsMeasureNothing();
    void stackedWithoutOverlapGetsExtension();
    void overlapExtensionAnchorsAtBEdge();
};

void TestMeasure::disjointHorizontalGap() {
    // b sits 20 units right of a; their vertical spans overlap on [2, 8].
    const Measurement m = measureBetween(Rect{.x = 0, .y = 0, .w = 10, .h = 10},
                                         Rect{.x = 30, .y = 2, .w = 10, .h = 6});
    QCOMPARE(countVertical(m, false), 1); // exactly one horizontal gap line
    const auto& gap = *std::ranges::find_if(m.lines, [](const auto& ln) { return !ln.vertical; });
    QCOMPARE(gap.x, 10.0f);
    QCOMPARE(gap.len, 20.0f);
    QCOMPARE(gap.y, 5.0f); // centred on the overlap band
    // The vertical spans overlap, so the horizontal gap line needs no
    // extension; only the vertical (Y-axis) lines may have grown one, and an
    // extension always runs perpendicular to its line.
    for (const auto& ex : m.extensions)
        QVERIFY(!ex.vertical);
}

void TestMeasure::containedRectMeasuresInsets() {
    const Measurement m = measureBetween(Rect{.x = 10, .y = 10, .w = 20, .h = 20},
                                         Rect{.x = 0, .y = 0, .w = 100, .h = 100});
    QCOMPARE(m.lines.size(), std::size_t(4)); // one inset per edge
    QVERIFY(m.extensions.empty());
    std::array<float, 4> insets{};
    std::size_t i = 0;
    for (const auto& ln : m.lines)
        insets.at(i++) = ln.len;
    std::ranges::sort(insets);
    QCOMPARE(insets.at(0), 10.0f); // left and top
    QCOMPARE(insets.at(1), 10.0f);
    QCOMPARE(insets.at(2), 70.0f); // right and bottom
    QCOMPARE(insets.at(3), 70.0f);
}

void TestMeasure::identicalRectsMeasureNothing() {
    const Measurement m = measureBetween(Rect{.x = 5, .y = 5, .w = 40, .h = 30},
                                         Rect{.x = 5, .y = 5, .w = 40, .h = 30});
    QVERIFY(m.lines.empty());
    QVERIFY(m.extensions.empty());
}

void TestMeasure::stackedWithoutOverlapGetsExtension() {
    // b is below and fully to the right: no overlap on either axis, so both
    // gap lines end in space and get a faint extension toward b.
    const Measurement m = measureBetween(Rect{.x = 0, .y = 0, .w = 10, .h = 10},
                                         Rect{.x = 50, .y = 40, .w = 10, .h = 10});
    QCOMPARE(countVertical(m, false), 1);
    QCOMPARE(countVertical(m, true), 1);
    QCOMPARE(m.extensions.size(), std::size_t(2));
    const auto& gapX = *std::ranges::find_if(m.lines, [](const auto& ln) { return !ln.vertical; });
    QCOMPARE(gapX.x, 10.0f);
    QCOMPARE(gapX.len, 40.0f);
    QCOMPARE(gapX.y, 5.0f); // at the selection's own centre
}

void TestMeasure::overlapExtensionAnchorsAtBEdge() {
    // X spans overlap ([0,10] vs [5,15]) while Y spans are disjoint: the two
    // X edge-distance lines end in space, so each grows an extension — and it
    // must anchor at B's edge (x=5 / x=15), not at the selection's own edge.
    const Measurement m = measureBetween(Rect{.x = 0, .y = 0, .w = 10, .h = 10},
                                         Rect{.x = 5, .y = 20, .w = 10, .h = 10});
    QCOMPARE(m.extensions.size(), std::size_t(2));
    std::array<float, 2> xs{};
    std::size_t i = 0;
    for (const auto& ex : m.extensions) {
        QVERIFY(ex.vertical);
        QCOMPARE(ex.y, 5.0f);   // from the dimension line's height...
        QCOMPARE(ex.len, 15.0f); // ...down to B's top edge (y=20)
        xs.at(i++) = ex.x;
    }
    std::ranges::sort(xs);
    QCOMPARE(xs.at(0), 5.0f);
    QCOMPARE(xs.at(1), 15.0f);
}

} // namespace

QTEST_MAIN(TestMeasure)
#include "test_measure.moc"
