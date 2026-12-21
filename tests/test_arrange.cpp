// Align / distribute / same-size math (render/arrange.h) and the container flow
// a running addon's list forms (render/container_arrange.h): feed numbers,
// assert numbers. Pure -- no view, no GPU, no widgets.
#include <cstddef>
#include <vector>

#include <QtTest/QtTest>

#include "render/arrange.h"
#include "render/container_arrange.h"
#include "render/layout.h"

using namespace aoui;
using render::ArrangeOp;
using render::Rect;

namespace {
constexpr float kEps = 0.001f;
}

namespace {

class TestArrange : public QObject {
    Q_OBJECT

private slots:
    void alignLeftMovesAllToMinX() {
        const std::vector<Rect> r{{.x = 10, .y = 0, .w = 20, .h = 10},
                                  {.x = 40, .y = 5, .w = 30, .h = 10},
                                  {.x = 5, .y = 8, .w = 10, .h = 10}};
        const auto d = render::arrangeDeltas(r, ArrangeOp::AlignLeft, 0);
        QCOMPARE(d.size(), std::size_t{3});
        QCOMPARE_LT(qAbs(d.at(0).dx - (5 - 10)), kEps);
        QCOMPARE_LT(qAbs(d.at(1).dx - (5 - 40)), kEps);
        QCOMPARE_LT(qAbs(d.at(2).dx - (5 - 5)), kEps);
        for (const auto& e : d)
            QVERIFY(qAbs(e.dy) < kEps && qAbs(e.dw) < kEps && qAbs(e.dh) < kEps);
    }

    void alignHCenterUsesBoundingBox() {
        // widths 20 and 40; extents [0,20] and [50,90] -> bbox center = 45.
        const std::vector<Rect> r{{.x = 0, .y = 0, .w = 20, .h = 10},
                                  {.x = 50, .y = 0, .w = 40, .h = 10}};
        const auto d = render::arrangeDeltas(r, ArrangeOp::AlignHCenter, 0);
        QCOMPARE_LT(qAbs(d.at(0).dx - (45 - 10)), kEps); // center 10 -> 45
        QCOMPARE_LT(qAbs(d.at(1).dx - (45 - 70)), kEps); // center 70 -> 45
    }

    void distributeHEvensTheMiddleCenters() {
        // centers at 5, 12, 95 -> even step (95-5)/2 = 45 -> middle target 50.
        const std::vector<Rect> r{{.x = 0, .y = 0, .w = 10, .h = 10},
                                  {.x = 7, .y = 0, .w = 10, .h = 10},
                                  {.x = 90, .y = 0, .w = 10, .h = 10}};
        const auto d = render::arrangeDeltas(r, ArrangeOp::DistributeH, 0);
        QCOMPARE_LT(qAbs(d.at(0).dx), kEps);          // endpoint fixed
        QCOMPARE_LT(qAbs(d.at(2).dx), kEps);          // endpoint fixed
        QCOMPARE_LT(qAbs(d.at(1).dx - (50 - 12)), kEps); // middle center 12 -> 50
    }

    void sameWidthMatchesAnchor() {
        const std::vector<Rect> r{{.x = 0, .y = 0, .w = 20, .h = 10},
                                  {.x = 0, .y = 0, .w = 55, .h = 10},
                                  {.x = 0, .y = 0, .w = 30, .h = 10}};
        const auto d = render::arrangeDeltas(r, ArrangeOp::SameWidth, /*anchor=*/1);
        QCOMPARE_LT(qAbs(d.at(0).dw - (55 - 20)), kEps);
        QCOMPARE_LT(qAbs(d.at(1).dw), kEps); // the anchor itself does not change
        QCOMPARE_LT(qAbs(d.at(2).dw - (55 - 30)), kEps);
    }

    void needsTwoForAlignThreeForDistribute() {
        const std::vector<Rect> one{{.x = 0, .y = 0, .w = 10, .h = 10}};
        QCOMPARE_EQ(render::arrangeDeltas(one, ArrangeOp::AlignLeft, 0).size(), 1);
        for (const auto& e : render::arrangeDeltas(one, ArrangeOp::AlignLeft, 0))
            QCOMPARE_LT(qAbs(e.dx), kEps);
        const std::vector<Rect> two{{.x = 0, .y = 0, .w = 10, .h = 10},
                                    {.x = 50, .y = 0, .w = 10, .h = 10}};
        for (const auto& e : render::arrangeDeltas(two, ArrangeOp::DistributeH, 0))
            QCOMPARE_LT(qAbs(e.dx), kEps); // distribute needs 3, so no-op on 2
    }

    // ---- container flow ----------------------------------------------------

    void containerFlowStacksExtentsWithIntervals() {
        const std::vector<float> extents{20, 30, 10};
        const render::ContainerFlow flow = render::containerFlow(extents, 100, 5);
        QCOMPARE(flow.spans.size(), std::size_t{3});
        QCOMPARE_LT(qAbs(flow.spans.at(0).start - 0), kEps);
        QCOMPARE_LT(qAbs(flow.spans.at(1).start - 25), kEps);  // 20 + 5
        QCOMPARE_LT(qAbs(flow.spans.at(2).start - 60), kEps);  // 25 + 30 + 5
        // The interval sits BETWEEN elements: 60 + 60 = two gaps, not three.
        QCOMPARE_LT(qAbs(flow.contentLength - 70), kEps);
    }

    void emptyAndSingleElementFlows() {
        const render::ContainerFlow empty = render::containerFlow({}, 100, 5);
        QVERIFY(empty.spans.empty());
        QCOMPARE_LT(qAbs(empty.contentLength), kEps);
        QCOMPARE_LT(qAbs(empty.maxOffset()), kEps);

        const std::vector<float> one{40};
        const render::ContainerFlow single = render::containerFlow(one, 100, 5);
        QCOMPARE_LT(qAbs(single.contentLength - 40), kEps); // no trailing interval
    }

    void maxOffsetIsNeverNegative() {
        const std::vector<float> extents{10, 10};
        const render::ContainerFlow roomy = render::containerFlow(extents, 500, 0);
        QCOMPARE_LT(qAbs(roomy.maxOffset()), kEps);
        QVERIFY(!roomy.scrollable());
        QCOMPARE_LT(qAbs(roomy.clamp(120)), kEps); // nowhere to scroll to

        const render::ContainerFlow tight = render::containerFlow(extents, 5, 0);
        QCOMPARE_LT(qAbs(tight.maxOffset() - 15), kEps);
        QVERIFY(tight.scrollable());
        QCOMPARE_LT(qAbs(tight.clamp(120) - 15), kEps);
        QCOMPARE_LT(qAbs(tight.clamp(-4)), kEps);
    }

    // "Прокрутить контейнер так, чтобы элемент стал видимым (по возможности
    // полностью). Если элемент уже полностью видим, то прокрутка не
    // производится."
    void offsetToRevealMovesTheMinimumInEachDirection() {
        const std::vector<float> extents{30, 30, 30, 30}; // content 120
        const render::ContainerFlow flow = render::containerFlow(extents, 50, 0);

        // Below the window: scroll just far enough to show its end.
        QCOMPARE_LT(qAbs(render::offsetToReveal(flow, flow.spans.at(3), 0) - 70), kEps);
        // Above the window: scroll back to its start.
        QCOMPARE_LT(qAbs(render::offsetToReveal(flow, flow.spans.at(0), 70) - 0), kEps);
        // Already fully visible: untouched.
        QCOMPARE_LT(qAbs(render::offsetToReveal(flow, flow.spans.at(0), 0) - 0), kEps);
        QCOMPARE_LT(qAbs(render::offsetToReveal(flow, flow.spans.at(1), 10) - 10), kEps);

        // An element taller than the window aligns to its start -- and asking
        // twice must not keep moving.
        const std::vector<float> tall{200};
        const render::ContainerFlow big = render::containerFlow(tall, 50, 0);
        const float once = render::offsetToReveal(big, big.spans.at(0), 120);
        QCOMPARE_LT(qAbs(once - 0), kEps);
        QCOMPARE_LT(qAbs(render::offsetToReveal(big, big.spans.at(0), once) - once), kEps);
    }
};

} // namespace

QTEST_MAIN(TestArrange)
#include "test_arrange.moc"
