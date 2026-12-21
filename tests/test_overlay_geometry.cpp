// The editor's overlay geometry (render/overlay_geometry.h) held to its
// numbers: how the grid thins out with the zoom, which anchor ties an Align
// draws, that a marquee is the same rectangle whichever way it was dragged.

#include <cstddef>
#include <utility>
#include <vector>

#include <QPointF>
#include <QString>
#include <QtTest/QtTest>

#include "model/widget_align.h"
#include "model/widget_placement.h"
#include "render/draw_common.h"
#include "render/layout.h"
#include "render/measure.h"
#include "render/overlay_geometry.h"

using aoui::model::WidgetAlign;
using aoui::model::WidgetPlacementXY;
using aoui::render::kFloatsPerVertex;
using aoui::render::OverlayLabel;
using aoui::render::Rect;

namespace {

constexpr std::size_t kVerticesPerQuad = 6;
constexpr std::size_t kFloatsPerQuad = kVerticesPerQuad * kFloatsPerVertex;

[[nodiscard]] std::size_t quadCount(const std::vector<float>& verts) {
    return verts.size() / kFloatsPerQuad;
}

// The k-th quad as the rectangle it covers: its first vertex is the top-left
// corner and its fifth the bottom-right one (render::appendQuad).
[[nodiscard]] Rect quadAt(const std::vector<float>& verts, std::size_t k) {
    const std::size_t first = k * kFloatsPerQuad;
    const std::size_t opposite = first + std::size_t{4} * kFloatsPerVertex;
    const float x = verts.at(first);
    const float y = verts.at(first + 1);
    return Rect{.x = x, .y = y, .w = verts.at(opposite) - x, .h = verts.at(opposite + 1) - y};
}

[[nodiscard]] WidgetPlacementXY placed(WidgetAlign x, WidgetAlign y) {
    WidgetPlacementXY placement;
    placement.X.Align = x;
    placement.Y.Align = y;
    return placement;
}

class TestOverlayGeometry : public QObject {
    Q_OBJECT

private slots:
    void gridDrawsMinorsAndMajorsWhenThereIsRoom();
    void gridDropsMinorsBeforeMajors();
    void gridDrawsNothingWhenEvenMajorsCollapse();
    void gridKeepsALineThatIsExactlySixPixelsApart();
    void checkerCoversTheCanvasAndClipsItsLastCells();
    void marqueeIsTheSameRectangleWhicheverWayItWasDragged();
    void snapLinesCrossTheCanvasOnTheirOwnAxis();
    void guidesAreOneHairlineEach();
    void anchorTiesFollowTheAlign();
    void measurementLabelsEveryLineWithItsRoundedLength();
};

void TestOverlayGeometry::gridDrawsMinorsAndMajorsWhenThereIsRoom() {
    std::vector<float> verts;
    // Lines at 0, 10, ..., 100 on each axis: eleven vertical, six horizontal.
    aoui::render::appendGrid(verts, 10, 1.0f, 100.0f, 50.0f);
    QCOMPARE(quadCount(verts), std::size_t{11 + 6});
    // A hairline is one device pixel wide and as long as the canvas.
    const Rect first = quadAt(verts, 0);
    QCOMPARE(first.w, 1.0f);
    QCOMPARE(first.h, 50.0f);
    QCOMPARE(first.x, -0.5f);
}

void TestOverlayGeometry::gridDropsMinorsBeforeMajors() {
    std::vector<float> verts;
    // 4 units * 0.4 = 1.6 px between minors (gone), 8 px between majors (kept):
    // majors at 0, 20, 40 across and 0, 20 down.
    aoui::render::appendGrid(verts, 4, 0.4f, 40.0f, 20.0f);
    QCOMPARE(quadCount(verts), std::size_t{3 + 2});
    QCOMPARE(quadAt(verts, 1).x, 20.0f - 1.0f / 0.4f / 2);
}

void TestOverlayGeometry::gridDrawsNothingWhenEvenMajorsCollapse() {
    std::vector<float> verts;
    // 2 units * 0.3 = 0.6 px, and five of those are 3 px: below six either way.
    aoui::render::appendGrid(verts, 2, 0.3f, 400.0f, 300.0f);
    QVERIFY(verts.empty());
}

void TestOverlayGeometry::gridKeepsALineThatIsExactlySixPixelsApart() {
    std::vector<float> verts;
    aoui::render::appendGrid(verts, 6, 1.0f, 12.0f, 0.0f);
    // Minors survive at exactly the limit: 0, 6, 12 across and 0 down.
    QCOMPARE(quadCount(verts), std::size_t{3 + 1});
}

void TestOverlayGeometry::checkerCoversTheCanvasAndClipsItsLastCells() {
    std::vector<float> verts;
    // 32-unit cells: 70 wide is three columns, 40 tall is two rows.
    aoui::render::appendCheckerBackdrop(verts, 70.0f, 40.0f);
    QCOMPARE(quadCount(verts), std::size_t{6});
    const Rect last = quadAt(verts, 5);
    QCOMPARE(last.x, 64.0f);
    QCOMPARE(last.y, 32.0f);
    QCOMPARE(last.w, 6.0f); // cut to the canvas, not a whole cell
    QCOMPARE(last.h, 8.0f);
}

void TestOverlayGeometry::marqueeIsTheSameRectangleWhicheverWayItWasDragged() {
    std::vector<float> forward;
    std::vector<float> backward;
    aoui::render::appendMarquee(forward, QPointF(10, 20), QPointF(110, 70), 1.0f);
    aoui::render::appendMarquee(backward, QPointF(110, 70), QPointF(10, 20), 1.0f);
    QCOMPARE(forward, backward);
    // The fill, then the four sides of its outline.
    QCOMPARE(quadCount(forward), std::size_t{1 + 4});
    const Rect fill = quadAt(forward, 0);
    QCOMPARE(fill.x, 10.0f);
    QCOMPARE(fill.y, 20.0f);
    QCOMPARE(fill.w, 100.0f);
    QCOMPARE(fill.h, 50.0f);
}

void TestOverlayGeometry::snapLinesCrossTheCanvasOnTheirOwnAxis() {
    std::vector<float> verts;
    const std::vector<std::pair<bool, float>> lines{{true, 128.0f}, {false, 64.0f}};
    aoui::render::appendSnapLines(verts, lines, 2.0f);
    QCOMPARE(quadCount(verts), std::size_t{2});
    const Rect vertical = quadAt(verts, 0);
    QCOMPARE(vertical.x, 127.0f);
    QCOMPARE(vertical.w, 2.0f);
    QVERIFY(vertical.h > 100000.0f);
    const Rect horizontal = quadAt(verts, 1);
    QCOMPARE(horizontal.y, 63.0f);
    QCOMPARE(horizontal.h, 2.0f);
    QVERIFY(horizontal.w > 100000.0f);
}

void TestOverlayGeometry::guidesAreOneHairlineEach() {
    std::vector<float> verts;
    const std::vector<float> vertical{100.0f, 300.0f};
    const std::vector<float> horizontal{50.0f};
    aoui::render::appendGuides(verts, vertical, horizontal, 2.0f, 800.0f, 600.0f);
    QCOMPARE(quadCount(verts), std::size_t{3});
    QCOMPARE(quadAt(verts, 0).w, 0.5f); // one device pixel at zoom 2
    QCOMPARE(quadAt(verts, 0).h, 600.0f);
    QCOMPARE(quadAt(verts, 2).w, 800.0f);
}

void TestOverlayGeometry::anchorTiesFollowTheAlign() {
    const Rect widget{.x = 100, .y = 100, .w = 50, .h = 20};
    const Rect parent{.x = 0, .y = 0, .w = 400, .h = 300};
    constexpr std::size_t kQuadsPerTie = 3; // the line and a tick at each end
    const auto ties = [&](WidgetAlign x, WidgetAlign y) {
        std::vector<float> verts;
        aoui::render::appendAnchorTies(verts, widget, parent, placed(x, y), 1.0f);
        return quadCount(verts) / kQuadsPerTie;
    };
    // One tie per anchored edge: LOW, HIGH and CENTER hang off one, BOTH off two.
    QCOMPARE(ties(WidgetAlign::WIDGET_ALIGN_LOW, WidgetAlign::WIDGET_ALIGN_LOW), std::size_t{2});
    QCOMPARE(ties(WidgetAlign::WIDGET_ALIGN_HIGH, WidgetAlign::WIDGET_ALIGN_CENTER),
             std::size_t{2});
    QCOMPARE(ties(WidgetAlign::WIDGET_ALIGN_BOTH, WidgetAlign::WIDGET_ALIGN_LOW), std::size_t{3});
    QCOMPARE(ties(WidgetAlign::WIDGET_ALIGN_BOTH, WidgetAlign::WIDGET_ALIGN_BOTH), std::size_t{4});

    // A LOW tie runs from the parent's left edge to the widget's, at mid-height.
    std::vector<float> verts;
    aoui::render::appendAnchorTies(
        verts, widget, parent, placed(WidgetAlign::WIDGET_ALIGN_LOW, WidgetAlign::WIDGET_ALIGN_LOW),
        1.0f);
    const Rect line = quadAt(verts, 0);
    QCOMPARE(line.x, 0.0f);
    QCOMPARE(line.w, 100.0f);
    QCOMPARE(line.y + line.h / 2, 110.0f);
}

void TestOverlayGeometry::measurementLabelsEveryLineWithItsRoundedLength() {
    std::vector<float> verts;
    std::vector<OverlayLabel> labels;
    // The hovered rect sits 20.4 units to the right of the selection.
    aoui::render::appendMeasurement(verts, labels, Rect{.x = 0, .y = 0, .w = 10, .h = 10},
                                    Rect{.x = 30.4f, .y = 2, .w = 10, .h = 6}, 1.0f);
    const aoui::render::Measurement measured = aoui::render::measureBetween(
        Rect{.x = 0, .y = 0, .w = 10, .h = 10}, Rect{.x = 30.4f, .y = 2, .w = 10, .h = 6});
    QCOMPARE(labels.size(), measured.lines.size());
    QVERIFY(!labels.empty());
    QCOMPARE(labels.front().first, QStringLiteral("20"));
    // The outline (four sides), three quads per line, one per extension.
    QCOMPARE(quadCount(verts), 4 + 3 * measured.lines.size() + measured.extensions.size());
}

} // namespace

QTEST_APPLESS_MAIN(TestOverlayGeometry)
#include "test_overlay_geometry.moc"
