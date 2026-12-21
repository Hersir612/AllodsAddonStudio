#include <cmath>

#include <QtTest>

#include "app/minimap_map.h"

using namespace aoui::app;

namespace {

class TestMinimap : public QObject {
    Q_OBJECT

private slots:
    void fitCentresTheSheetInTheMap();
    void localAndVirtualRoundTrip();
    void viewportCoversTheWholeSheetAtFit();
    void viewportShrinksAndFollowsThePan();
    void sliderIsLogarithmicAndRoundTrips();
    void degenerateInputsAnswerEmpty();
};

// A wide sheet in a square map: the scale is set by the tighter axis and the
// leftover goes into equal margins. This is the arithmetic that decides where
// every box lands, so it is checked with numbers rather than by eye.
void TestMinimap::fitCentresTheSheetInTheMap() {
    const minimap::Fit fit = minimap::fitInto(QRectF(0, 0, 200, 200), QSizeF(400, 100));
    QVERIFY(fit.valid());
    QCOMPARE(fit.scale, 0.5); // 200/400 is tighter than 200/100
    QCOMPARE(fit.offsetX, 0.0);
    QCOMPARE(fit.offsetY, 75.0); // (200 - 100*0.5) / 2

    // The map rectangle's own origin is carried, not assumed to be zero: the
    // map sits below the panel's header.
    const minimap::Fit offset = minimap::fitInto(QRectF(10, 30, 200, 200), QSizeF(400, 100));
    QCOMPARE(offset.offsetX, 10.0);
    QCOMPARE(offset.offsetY, 105.0);
}

void TestMinimap::localAndVirtualRoundTrip() {
    const minimap::Fit fit = minimap::fitInto(QRectF(10, 30, 200, 200), QSizeF(400, 100));
    const QRectF box = minimap::toLocal(fit, QRectF(100, 20, 40, 30));
    QCOMPARE(box, QRectF(60, 115, 20, 15));
    // A click maps back to the point it was drawn from -- the navigator's whole
    // interaction is "centre the camera on what I clicked".
    const QPointF back = minimap::toVirtual(fit, box.topLeft());
    QCOMPARE(back, QPointF(100, 20));
}

// At zoom 1 with a viewport as big as the canvas, the frame IS the sheet: the
// person sees everything, and a navigator that drew a smaller frame would be
// telling them otherwise.
void TestMinimap::viewportCoversTheWholeSheetAtFit() {
    const QRectF frame = minimap::viewportInVirtual(QPointF(0, 0), 1.0, QSizeF(1280, 1024));
    QCOMPARE(frame, QRectF(0, 0, 1280, 1024));
}

void TestMinimap::viewportShrinksAndFollowsThePan() {
    // Zoomed to 2x, the viewport covers half the canvas in each direction...
    const QRectF zoomed = minimap::viewportInVirtual(QPointF(0, 0), 2.0, QSizeF(1280, 1024));
    QCOMPARE(zoomed, QRectF(0, 0, 640, 512));
    // ...and panning by -200 device pixels moves the box +100 virtual units,
    // because the camera maps virtual to pixels as pan + virtual*zoom.
    const QRectF panned = minimap::viewportInVirtual(QPointF(-200, -100), 2.0, QSizeF(1280, 1024));
    QCOMPARE(panned, QRectF(100, 50, 640, 512));
}

void TestMinimap::sliderIsLogarithmicAndRoundTrips() {
    constexpr int kSteps = 1000;
    constexpr qreal kMin = 0.05;
    constexpr qreal kMax = 20.0;
    QCOMPARE(minimap::zoomForSlider(0, kSteps, kMin, kMax), kMin);
    QCOMPARE(minimap::zoomForSlider(kSteps, kSteps, kMin, kMax), kMax);
    // Log-scaled over a range whose geometric middle is 1.0 -- so half the
    // groove is below 100 % and half above, which is the point of the scale.
    QCOMPARE_LT(std::abs(minimap::zoomForSlider(kSteps / 2, kSteps, kMin, kMax) - 1.0), 0.01);

    for (const qreal zoom : {0.05, 0.25, 1.0, 4.0, 20.0}) {
        const int slot = minimap::sliderForZoom(zoom, kSteps, kMin, kMax);
        QCOMPARE_LT(std::abs(minimap::zoomForSlider(slot, kSteps, kMin, kMax) - zoom), zoom * 0.01);
    }
    // Out-of-range zooms clamp to the ends rather than running off the groove.
    QCOMPARE(minimap::sliderForZoom(0.001, kSteps, kMin, kMax), 0);
    QCOMPARE(minimap::sliderForZoom(1000.0, kSteps, kMin, kMax), kSteps);
}

// Before the first frame the canvas has no size and no zoom. Every one of
// these is asked on a real repaint, and none of them may divide by zero.
void TestMinimap::degenerateInputsAnswerEmpty() {
    QVERIFY(!minimap::fitInto(QRectF(0, 0, 100, 100), QSizeF(0, 0)).valid());
    QVERIFY(!minimap::fitInto(QRectF(0, 0, 0, 0), QSizeF(100, 100)).valid());
    QCOMPARE(minimap::toLocal({}, QRectF(1, 2, 3, 4)), QRectF());
    QCOMPARE(minimap::toVirtual({}, QPointF(5, 5)), QPointF());
    QCOMPARE(minimap::viewportInVirtual(QPointF(0, 0), 0.0, QSizeF(100, 100)), QRectF());
}

} // namespace

QTEST_MAIN(TestMinimap)
#include "test_minimap.moc"
