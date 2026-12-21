// Canvas hit-testing (render/layout.h pickAt): Allods input semantics.
// TransparentInput / PickChildrenOnly widgets let the cursor fall through to
// what is behind them. Visible=false is a policy, not a rule: the editor draws
// and picks hidden widgets so they can be edited, a run does not.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include <QFont>
#include <QFontMetricsF>
#include <QtTest/QtTest>

#include "model/ref.h"
#include "model/textures.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"
#include "render/button_state.h"
#include "render/draw_common.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/quad_geometry.h"
#include "render/text.h"
#include "render/turn.h"

using namespace aoui;

namespace {

// A widget occupying an absolute box, laid out from the top-left.
std::unique_ptr<model::Widget> box(float x, float y, float w, float h) {
    auto p = std::make_unique<model::WidgetPanel>();
    p->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    p->Placement.X.Pos = x;
    p->Placement.X.Size = w;
    p->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    p->Placement.Y.Pos = y;
    p->Placement.Y.Size = h;
    return p;
}

// The fill `layer` drew, or an empty ColoredRect -- no layer, nothing carried --
// when it drew none; a test asserting what a fill LACKS checks `.layer` first,
// or the absence would hold for a fill that is not there at all.
render::ColoredRect fillOf(const render::Layout& lay, const model::WidgetLayer* layer) {
    const auto& fills = lay.draws.fills();
    const auto it = std::ranges::find(fills, layer, &render::ColoredRect::layer);
    return it == fills.end() ? render::ColoredRect{} : *it;
}

// Equal up to the rounding a turn's sine and cosine bring.
constexpr float kTurnRounding = 1e-3F;
bool near(float a, float b, float tolerance = kTurnRounding) {
    return std::abs(a - b) < tolerance;
}

const model::Widget* pickCenter(const render::Layout& lay, const model::Widget& w) {
    for (const render::Pick& p : lay.picks)
        if (p.widget == &w)
            return render::pickAt(lay.picks, p.rect.x + p.rect.w / 2, p.rect.y + p.rect.h / 2);
    return nullptr;
}

bool inPicks(const render::Layout& lay, const model::Widget* w) {
    for (const render::Pick& p : lay.picks)
        if (p.widget == w)
            return true;
    return false;
}

// The descriptor's sparse style plus a sparse override from the run, as on
// the canvas. Compare the resulting glyph texture rather than resolved flags.
[[nodiscard]] QImage textPixels(const model::WidgetTextView& view, const QString& markup, QSize box,
                                const model::WidgetTextStyle* live = nullptr) {
    render::TextContext ctx;
    ctx.styles.classes[QStringLiteral("red")].insert(QStringLiteral("color"),
                                                     QStringLiteral("0xffff0000"));
    ctx.runtimeFormat = [&](const model::Widget&) { return markup; };
    const auto text = render::resolveText(view, ctx, live);
    return render::rasterizeTextImage(text, box.width(), box.height(), 1.0F);
}

class TestLayoutPick : public QObject {
    Q_OBJECT

    std::vector<std::unique_ptr<model::Widget>> m_keep;
    model::Widget* keep(std::unique_ptr<model::Widget> p) {
        auto* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }

    // form covering the canvas, with `child` as its (only) child at the same box.
    model::Widget makeForm(model::Widget* child) {
        model::Widget form;
        form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        return form;
    }

    // A scrollable container at an absolute box, arranged and spaced.
    model::WidgetScrollableContainer* container(float x, float y, float w, float h,
                                                model::WidgetsArrangement how, int interval) {
        auto c = std::make_unique<model::WidgetScrollableContainer>();
        c->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        c->Placement.X.Pos = x;
        c->Placement.X.Size = w;
        c->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        c->Placement.Y.Pos = y;
        c->Placement.Y.Size = h;
        c->widgetsArrangement = how;
        c->elementsInterval = interval;
        auto* raw = c.get();
        m_keep.push_back(std::move(c));
        return raw;
    }

    // Lay the form out with a run's element list handed to every scrollable
    // container -- the only way the arrangement is ever switched on. With
    // `elements` empty this is exactly what the editor does on its own.
    static render::Layout layOut(model::Widget& form,
                                 const std::vector<const model::Widget*>& elements,
                                 float offset = 0.0F) {
        render::LayoutOptions opt;
        opt.run.containerState = [&elements, offset](const model::Widget& w) {
            render::RunHooks::ContainerState state;
            if (dynamic_cast<const model::WidgetScrollableContainer*>(&w) != nullptr) {
                state.elements = elements;
                state.offset = offset;
            }
            return state;
        };
        return render::layoutWidget(form, 1000, 1000, opt);
    }

    static render::Rect rectFor(const render::Layout& lay, const model::Widget* w) {
        for (const render::Pick& p : lay.picks)
            if (p.widget == w)
                return p.rect;
        return render::Rect{.x = -1, .y = -1, .w = -1, .h = -1};
    }

private slots:
    void init() { m_keep.clear(); }

    // A nine-slice whose Layout says MiddleX 0 is two caps and a gap: the game
    // draws UniverseMeter's drop-down button (LeftX 8, MiddleX 0, RightX 24 on
    // a 90-wide widget) as an 8-pixel edge and a 24-pixel gem, and the label
    // under it shows between them.
    void aNineSliceWithNoMiddleDrawsItsCapsOnly() {
        const auto same = [](const render::Rect& a, const render::Rect& b) {
            return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
        };
        const render::Rect button{.x = 10.0F, .y = 20.0F, .w = 90.0F, .h = 22.0F};
        const render::NineSliceWindows caps =
            render::nineSliceWindows(button, {.left = 8.0F,
                                              .top = 22.0F,
                                              .right = 24.0F,
                                              .bottom = 0.0F,
                                              .middleX = render::SliceMiddle::Absent,
                                              .middleY = render::SliceMiddle::Absent});
        QCOMPARE(caps.size(), std::size_t{2});
        QVERIFY(same(caps.front(), render::Rect{.x = 10.0F, .y = 20.0F, .w = 8.0F, .h = 22.0F}));
        QVERIFY(same(caps.back(), render::Rect{.x = 76.0F, .y = 20.0F, .w = 24.0F, .h = 22.0F}));

        // With a middle it is the whole widget, as it always was.
        const render::NineSliceWindows whole = render::nineSliceWindows(
            button, {.left = 8.0F, .top = 4.0F, .right = 24.0F, .bottom = 4.0F});
        QCOMPARE(whole.size(), std::size_t{1});
        QVERIFY(same(whole.front(), button));

        // Caps that already fill the widget (a 22-wide scroll button cut
        // LeftX 22, MiddleX 0) leave no gap to open.
        const render::NineSliceWindows filled =
            render::nineSliceWindows({.x = 0.0F, .y = 0.0F, .w = 22.0F, .h = 23.0F},
                                     {.left = 22.0F,
                                      .top = 23.0F,
                                      .right = 0.0F,
                                      .bottom = 0.0F,
                                      .middleX = render::SliceMiddle::Absent,
                                      .middleY = render::SliceMiddle::Absent});
        QCOMPARE(filled.size(), std::size_t{1});

        // A layout that names no caps is a layer nobody cut: drawn whole.
        const render::NineSliceWindows uncut =
            render::nineSliceWindows(button, {.middleX = render::SliceMiddle::Absent,
                                              .middleY = render::SliceMiddle::Absent});
        QCOMPARE(uncut.size(), std::size_t{1});
        QVERIFY(same(uncut.front(), button));

        // Both middles missing on a widget larger than its picture: the four
        // corners, and nothing in the cross between them.
        const render::NineSliceWindows corners =
            render::nineSliceWindows({.x = 0.0F, .y = 0.0F, .w = 100.0F, .h = 100.0F},
                                     {.left = 10.0F,
                                      .top = 20.0F,
                                      .right = 30.0F,
                                      .bottom = 40.0F,
                                      .middleX = render::SliceMiddle::Absent,
                                      .middleY = render::SliceMiddle::Absent});
        QCOMPARE(corners.size(), std::size_t{4});
        QVERIFY(same(corners.back(), render::Rect{.x = 70.0F, .y = 60.0F, .w = 30.0F, .h = 40.0F}));
    }

    // "Fit" in a run frames the game screen, not the addon's widgets: fitted
    // to a 40x40 panel, a run showed a magnified crop and hid where on the
    // screen the panel was. Editing keeps fitting the content.
    void aRunFitsTheWholeScreenAndEditingFitsTheContent() {
        auto* panel = keep(box(100, 50, 40, 40));
        const model::Widget form = makeForm(panel);
        const render::Layout lay = render::layoutWidget(form, 1920, 1080, {});
        const render::Rect screen =
            render::fitFrame(lay, 1920, 1080, render::FitFrame::WholeScreen);
        QCOMPARE(screen.x, 0.0F);
        QCOMPARE(screen.y, 0.0F);
        QCOMPARE(screen.w, 1920.0F);
        QCOMPARE(screen.h, 1080.0F);
        // The negative control: the content frame is the panel, as before.
        const render::Rect content = render::fitFrame(lay, 1920, 1080, render::FitFrame::Content);
        const render::Rect bounds = render::contentBounds(lay, 1920, 1080);
        QCOMPARE(content.x, bounds.x);
        QCOMPARE(content.w, bounds.w);
        QCOMPARE(content.w, 40.0F);
    }

    // A run's SetFade / PlayFadeEffect writes model::Widget::fade, and until
    // this landed the renderer read it nowhere: the emulator's only animated
    // effect was invisible on the canvas. It multiplies into the layer's own
    // alpha rather than replacing it, and -- per the docs, which say the engine
    // does not propagate it -- it stops at the widget that carries it.
    void fadeDimsTheWidgetsOwnLayersAndNotItsChild() {
        auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
        layer->Color = "0xff204080"; // opaque
        auto childLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
        childLayer->Color = "0xff804020";

        auto* child = keep(box(0, 0, 20, 20));
        child->BackLayer.target = childLayer.get();
        auto* panel = keep(box(10, 10, 40, 40));
        panel->BackLayer.target = layer.get();
        panel->fade = 0.5F;
        panel->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(panel);

        const render::Layout lay = render::layoutWidget(form, 1000, 1000, {});
        int dimmed = 0;
        int opaque = 0;
        for (const render::ColoredRect& fill : lay.draws.fills()) {
            if (fill.layer == layer.get()) {
                ++dimmed;
                QCOMPARE(fill.color.alpha(), 128); // 255 * 0.5, rounded by QColor
            }
            if (fill.layer == childLayer.get()) {
                ++opaque;
                QCOMPARE(fill.color.alpha(), 255);
            }
        }
        QCOMPARE(dimmed, 1);
        QCOMPARE(opaque, 1); // the negative control: 128 here would mean it recursed

        // And the text of a faded widget is tinted with it, which is how the
        // renderers dim glyphs they do not colour themselves.
        auto* label = keep(std::make_unique<model::WidgetTextView>());
        label->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        label->Placement.X.Size = 30;
        label->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        label->Placement.Y.Size = 10;
        label->fade = 0.25F;
        const model::Widget textForm = makeForm(label);
        const render::Layout textLay = render::layoutWidget(textForm, 1000, 1000, {});
        QCOMPARE(textLay.draws.texts().size(), std::size_t{1});
        QCOMPARE(textLay.draws.texts().front().fade, 0.25F);
    }

    // SetTextScale is a TextViewSafe method -- "только для TextView" -- so the
    // run's scale reaches a TextView's text and nothing else's, even when the
    // hook would answer for every widget.
    void aTextScaleReachesOnlyATextView() {
        auto* label = keep(std::make_unique<model::WidgetTextView>());
        label->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        label->Placement.X.Size = 30;
        label->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        label->Placement.Y.Size = 10;
        auto* button = keep(std::make_unique<model::WidgetButton>());
        button->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        button->Placement.X.Pos = 50;
        button->Placement.X.Size = 30;
        button->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        button->Placement.Y.Size = 10;
        model::Widget form = makeForm(label);
        form.Children.push_back(model::Ref<model::Widget>{.target = button, .href = {}});

        const render::LayoutOptions scaled{
            .run = {.textScale = [](const model::Widget&) { return 2.0F; }}};
        const render::Layout lay = render::layoutWidget(form, 1000, 1000, scaled);
        QCOMPARE(lay.draws.texts().size(), std::size_t{2});
        for (const render::TextItem& text : lay.draws.texts())
            QCOMPARE(text.scale, text.widget == label ? 2.0F : 1.0F);
        // And the editor, with no run, scales nothing.
        for (const render::TextItem& text : render::layoutWidget(form, 1000, 1000, {}).draws.texts())
            QCOMPARE(text.scale, 1.0F);
    }

    void aFixedLineSpacingMovesTheSecondLineOfGlyphs() {
        model::WidgetTextStyle style;
        style.multiline = true;
        const auto bottomInk = [&](float spacing) {
            style.lineSpacing = spacing;
            const auto text =
                render::resolveFormatMarkup(QStringLiteral("<body>I<br/>I</body>"),
                                            [](QStringView) { return QString{}; }, style, {});
            const auto image = render::rasterizeTextImage(text, 80, 100, 1.0F);
            for (int y = image.height() - 1; y >= 0; --y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y).alpha() != 0)
                        return y;
            return -1;
        };
        const int first = bottomInk(24.0F);
        QVERIFY(first >= 24);
        QCOMPARE(bottomInk(44.0F), first + 20);
    }

    void aPartlyVisibleSecondLineCanBeHidden() {
        model::WidgetTextView view;
        view.TextStyle = {.multiline = true, .wrapText = false, .lineSpacing = 24.0F};
        const QString markup = QStringLiteral("<body fontsize=\"20\"><red>FIRST LONG LINE</red>"
                                              "<br/>SECOND LINE</body>");
        const QSize box(50, 32);
        const auto partial = textPixels(view, markup, box); // showClippedLine defaults to true
        const model::WidgetTextStyle hide{.showClippedLine = false};
        const auto whole = textPixels(view, markup, box, &hide);
        QCOMPARE(whole.copy(0, 0, 50, 24), partial.copy(0, 0, 50, 24));
        QImage clear(50, 8, whole.format());
        clear.fill(Qt::transparent);
        QCOMPARE(whole.copy(0, 24, 50, 8), clear);
        QVERIFY(partial.copy(0, 24, 50, 8) != clear);
    }

    void horizontalClippingKeepsWholeClustersAndTheColourOfTheEllipsis() {
        model::WidgetTextView view;
        view.TextStyle = {
            .multiline = true, .wrapText = false, .lineSpacing = 24.0F, .ellipsis = false};
        const QString cluster = QStringLiteral("Ж\u0301"); // a letter + combining acute
        const auto markup = [](const QString& red) {
            return QStringLiteral("<body fontsize=\"20\"><red>") + red +
                   QStringLiteral("</red><br/>Я</body>");
        };
        const auto longLine = markup(cluster.repeated(8));
        QFont font;
        font.setPixelSize(20);
        const QFontMetricsF fm(font);
        const QSize cut(qRound(fm.horizontalAdvance(cluster) * 2.5), 52);
        const auto whole = textPixels(view, longLine, cut); // showClippedSymbol defaults to false
        QCOMPARE(whole, textPixels(view, markup(cluster.repeated(2)), cut));
        const model::WidgetTextStyle show{.showClippedSymbol = true};
        QVERIFY(textPixels(view, longLine, cut, &show) != whole);

        const QString marked = cluster + u'…';
        const QSize fit(static_cast<int>(std::ceil(fm.horizontalAdvance(marked))) + 1, 52);
        const model::WidgetTextStyle dots{.ellipsis = true};
        const auto elided = textPixels(view, longLine, fit, &dots);
        QCOMPARE(elided, textPixels(view, markup(marked), fit));
        QVERIFY(elided != textPixels(view, longLine, fit));
    }

    void aPlainLineThatFitsKeepsItsPixels() {
        const model::WidgetTextView view;
        const QString text = QStringLiteral("<body>Кнопка</body>");
        const model::WidgetTextStyle opposite{
            .showClippedSymbol = true, .showClippedLine = false, .ellipsis = false};
        const QSize roomy(180, 50);
        QCOMPARE(textPixels(view, text, roomy), textPixels(view, text, roomy, &opposite));
        // Without spans or fixed line spacing the default must still elide.
        const model::WidgetTextStyle noDots{.ellipsis = false};
        const QSize narrow(30, 50);
        QVERIFY(textPixels(view, text, narrow) != textPixels(view, text, narrow, &noDots));
    }

    // The turned quad's corners: counter-clockwise AS THE SCREEN SHOWS IT,
    // where y grows downwards -- a quarter turn takes the top-left corner to
    // the bottom-left, and each corner keeps the texel it samples.
    void aQuarterTurnMovesTheCornersCounterClockwise() {
        const auto quad = render::rotatedQuad({.x = 0, .y = 0, .w = 10, .h = 10}, 0.0F, 0.0F,
                                              1.0F, 1.0F, 5.0F, 5.0F,
                                              std::numbers::pi_v<float> / 2.0F);
        constexpr float kTight = 1e-4F; // one quad, one turn: no room for more
        const auto& [topLeft, topRight, bottomRight, bottomLeft] = quad;
        // top-left (uv 0,0) -> bottom-left; top-right (1,0) -> top-left
        QVERIFY(near(topLeft.x, 0.0F, kTight) && near(topLeft.y, 10.0F, kTight));
        QCOMPARE(topLeft.u, 0.0F);
        QCOMPARE(topLeft.v, 0.0F);
        QVERIFY(near(topRight.x, 0.0F, kTight) && near(topRight.y, 0.0F, kTight));
        QCOMPARE(topRight.u, 1.0F);
        QVERIFY(near(bottomRight.x, 10.0F, kTight) && near(bottomRight.y, 0.0F, kTight));
        QVERIFY(near(bottomLeft.x, 10.0F, kTight) && near(bottomLeft.y, 10.0F, kTight));
    }

    // Cut by its own box, a square turned by an eighth is an octagon: the four
    // tips that poke out are gone (each a right triangle with legs of
    // 5*sqrt(2) - 5), and every corner the cut made still samples the texel of
    // the spot it sits on.
    void aTurnedQuadCutToItsBoxIsAnOctagonThatStillSamplesRight() {
        const float angle = std::numbers::pi_v<float> / 4.0F;
        const render::Rect box{.x = 0, .y = 0, .w = 10, .h = 10};
        const auto quad = render::rotatedQuad(box, 0.0F, 0.0F, 1.0F, 1.0F, 5.0F, 5.0F, angle);
        const std::vector<render::TexPoint> cut = render::clippedPolygon(quad, box);
        QCOMPARE(cut.size(), std::size_t{8});

        float twiceArea = 0.0F; // the shoelace sum
        render::TexPoint previous = cut.back();
        for (const render::TexPoint& p : cut) {
            twiceArea += previous.x * p.y - p.x * previous.y;
            previous = p;
        }
        const float tip = 5.0F * std::numbers::sqrt2_v<float> - 5.0F;
        QCOMPARE_LT(std::abs(std::abs(twiceArea) / 2.0F - (100.0F - 4.0F * tip * tip)), 1e-3F);

        // uv is where the point came from: turn it back and read it off the box.
        const float c = std::cos(-angle);
        const float s = std::sin(-angle);
        for (const render::TexPoint& p : cut) {
            QVERIFY(p.x >= -1e-4F && p.x <= 10.0001F && p.y >= -1e-4F && p.y <= 10.0001F);
            const float dx = p.x - 5.0F;
            const float dy = p.y - 5.0F;
            const float ox = 5.0F + dx * c + dy * s;
            const float oy = 5.0F - dx * s + dy * c;
            QVERIFY2(std::abs(p.u - ox / 10.0F) < 1e-4F && std::abs(p.v - oy / 10.0F) < 1e-4F,
                     qPrintable(QStringLiteral("(%1,%2) samples (%3,%4)")
                                    .arg(p.x).arg(p.y).arg(p.u).arg(p.v)));
        }

        // A window it does not reach leaves nothing; one that holds it all,
        // the four corners as they were.
        QVERIFY(render::clippedPolygon(quad, {.x = 50, .y = 50, .w = 10, .h = 10}).empty());
        QCOMPARE(render::clippedPolygon(quad, {.x = -10, .y = -10, .w = 30, .h = 30}).size(),
                 std::size_t{4});
    }

    // Which layers turn and what cuts them. The cards name BackLayer and
    // FrontLayer and only simple textures; a turned texture is cut to its own
    // widget unless the widget says clipContent = false.
    void onlyASimpleTextureTurnsAndItsWidgetCutsIt() {
        auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
        back->Color = "0xff204080";
        auto front = std::make_unique<model::WidgetLayerTiledTexture>();
        front->Color = "0xff804020";
        auto* panel = keep(box(10, 10, 40, 40));
        panel->BackLayer.target = back.get();
        panel->FrontLayer.target = front.get();
        const model::Widget form = makeForm(panel);

        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        opt.run.turn = [](const model::Widget&) { return render::Turn{.radians = 1.0F}; };
        const render::Layout turned = render::layoutWidget(form, 1000, 1000, opt);
        QCOMPARE(fillOf(turned, back.get()).rotation, 1.0F);
        QCOMPARE(fillOf(turned, front.get()).layer,
                 static_cast<const model::WidgetLayer*>(front.get()));
        QCOMPARE(fillOf(turned, front.get()).rotation, 0.0F); // a nine-slice does not turn
        // Cut to the widget's own box: clipContent absent is the documented true.
        QVERIFY(fillOf(turned, back.get()).clip.has_value());
        QCOMPARE(fillOf(turned, back.get()).clip->w, 40.0F);

        panel->clipContent = false;
        QVERIFY(!fillOf(render::layoutWidget(form, 1000, 1000, opt), back.get()).clip.has_value());
        panel->clipContent.reset();

        // Upright, nothing changes -- not the angle, not the clip.
        opt.run.turn = [](const model::Widget&) { return render::Turn{}; };
        const render::Layout still = render::layoutWidget(form, 1000, 1000, opt);
        QCOMPARE(fillOf(still, back.get()).rotation, 0.0F);
        QVERIFY(!fillOf(still, back.get()).clip.has_value());
        // A NaN angle is no angle: drawn upright rather than not at all.
        opt.run.turn = [](const model::Widget&) {
            return render::Turn{.radians = std::numeric_limits<float>::quiet_NaN()};
        };
        QCOMPARE(fillOf(render::layoutWidget(form, 1000, 1000, opt), back.get()).rotation, 0.0F);
    }

    // RotateWithChildren / PlayRotationWithChildrenEffect: the whole subtree
    // turns about the root's centre. Only simple textures are carried
    // («вращается лишь геометрия layer-ов»; other kinds «не протянут поворот»),
    // text stays upright, and the picks keep the original rects («тесты на
    // попадания курсора в область используют оригинальный rect»).
    void aSubtreeTurnCarriesDescendantsAboutTheRootsCentre() {
        auto rootBack = std::make_unique<model::WidgetLayerSimpleTexture>();
        rootBack->Color = "0xff204080";
        auto childBack = std::make_unique<model::WidgetLayerSimpleTexture>();
        childBack->Color = "0xff804020";
        auto childFront = std::make_unique<model::WidgetLayerTiledTexture>();
        childFront->Color = "0xff208040";
        auto* root = keep(box(100, 100, 100, 100)); // centre (150, 150)
        root->BackLayer.target = rootBack.get();
        auto* child = keep(box(80, 40, 20, 20)); // at (180, 140), centre (190, 150)
        child->BackLayer.target = childBack.get();
        child->FrontLayer.target = childFront.get();
        // As the card says to: a carried layer that clips is cut to the box it
        // has left (test_offscreen shows it gone).
        root->clipContent = false;
        child->clipContent = false;
        auto* label = keep(std::make_unique<model::WidgetTextView>());
        label->Placement = box(0, 0, 50, 20)->Placement;
        root->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        root->Children.push_back(model::Ref<model::Widget>{.target = label, .href = {}});
        const model::Widget form = makeForm(root);

        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        opt.run.turn = [root](const model::Widget& w) {
            return &w == root ? render::Turn{.radians = std::numbers::pi_v<float>,
                                             .reach = render::TurnReach::Subtree}
                              : render::Turn{};
        };
        const render::Layout lay = render::layoutWidget(form, 1000, 1000, opt);

        // Half a turn about (150, 150): the child's centre lands at (110, 150).
        const render::ColoredRect childFill = fillOf(lay, childBack.get());
        QVERIFY(childFill.carried.has_value());
        QCOMPARE(childFill.rotation, 0.0F);
        const render::Point moved = render::apply(*childFill.carried, {.x = 190.0F, .y = 150.0F});
        QVERIFY2(near(moved.x, 110.0F) && near(moved.y, 150.0F),
                 qPrintable(QStringLiteral("(%1, %2)").arg(moved.x).arg(moved.y)));
        // The root's own texture turns with it, about its own centre.
        const render::ColoredRect rootFill = fillOf(lay, rootBack.get());
        QVERIFY(rootFill.carried.has_value());
        const render::Point centre = render::apply(*rootFill.carried, {.x = 150.0F, .y = 150.0F});
        QVERIFY(near(centre.x, 150.0F) && near(centre.y, 150.0F));
        // A nine-slice is drawn and not carried, the text is where it was, and
        // so are the picks.
        const render::ColoredRect nineSlice = fillOf(lay, childFront.get());
        QCOMPARE(nineSlice.layer, static_cast<const model::WidgetLayer*>(childFront.get()));
        QVERIFY(!nineSlice.carried.has_value());
        const auto text = std::ranges::find(
            lay.draws.texts(), static_cast<const model::Widget*>(label), &render::TextItem::widget);
        QCOMPARE_NE(text, lay.draws.texts().end());
        QCOMPARE(text->rect.x, 100.0F);
        const auto pick = std::ranges::find(lay.picks, child, &render::Pick::widget);
        QCOMPARE_NE(pick, lay.picks.end());
        QCOMPARE(pick->rect.x, 180.0F);
        QCOMPARE(pick->rect.y, 140.0F);

        // No run, no carrying.
        QVERIFY(!std::ranges::any_of(render::layoutWidget(form, 1000, 1000, {}).draws.fills(),
                                     [](const render::ColoredRect& fill) {
                                         return fill.carried.has_value();
                                     }));
    }

    // A button's state face is one of its layers, and it turns with the rest of
    // it: Rotate turns textures «на всех слоях» that are simple ones, and
    // RotateWithChildren was «проверен лишь на panel и button». Turned in place,
    // the face turns about the button's centre with its BackLayer; carried by a
    // subtree turn, it goes round with it -- a button inside a turning panel
    // does not come apart into a turned back and an upright face.
    void aButtonsStateFaceTurnsWithTheButton() {
        auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
        back->Color = "0xff010101";
        auto face = std::make_unique<model::WidgetLayerSimpleTexture>();
        face->Color = "0xff020202";
        auto* root = keep(box(100, 100, 100, 100)); // centre (150, 150)
        root->clipContent = false;
        auto button = std::make_unique<model::WidgetButton>();
        button->Placement = box(80, 40, 20, 20)->Placement; // centre (190, 150)
        button->clipContent = false;
        button->BackLayer.target = back.get();
        button->Variants.emplace_back();
        button->Variants.front().StateNormal.LayerMain.target = face.get();
        auto* const pressable = keep(std::move(button));
        root->Children.push_back(model::Ref<model::Widget>{.target = pressable, .href = {}});
        const model::Widget form = makeForm(root);

        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        opt.run.turn = [root](const model::Widget& w) {
            return &w == root ? render::Turn{.radians = std::numbers::pi_v<float>,
                                             .reach = render::TurnReach::Subtree}
                              : render::Turn{};
        };
        const render::Layout carried = render::layoutWidget(form, 1000, 1000, opt);
        const render::ColoredRect carriedFace = fillOf(carried, face.get());
        QCOMPARE(carriedFace.layer, static_cast<const model::WidgetLayer*>(face.get()));
        QVERIFY(carriedFace.carried.has_value());
        const render::Point moved = render::apply(*carriedFace.carried, {.x = 190.0F, .y = 150.0F});
        QVERIFY(near(moved.x, 110.0F) && near(moved.y, 150.0F));

        opt.run.turn = [pressable](const model::Widget& w) {
            return &w == pressable ? render::Turn{.radians = 1.0F} : render::Turn{};
        };
        const render::Layout own = render::layoutWidget(form, 1000, 1000, opt);
        QCOMPARE(fillOf(own, back.get()).rotation, 1.0F);
        QCOMPARE(fillOf(own, face.get()).layer, static_cast<const model::WidgetLayer*>(face.get()));
        QCOMPARE(fillOf(own, face.get()).rotation, 1.0F);
    }

    // Turns inside turns. A widget turned in place inside a turning parent turns
    // in place first and is then carried round; a subtree turn inside another
    // composes the two about their own points.
    void anOwnTurnInsideASubtreeTurnComposes() {
        auto childBack = std::make_unique<model::WidgetLayerSimpleTexture>();
        childBack->Color = "0xff804020";
        auto grandBack = std::make_unique<model::WidgetLayerSimpleTexture>();
        grandBack->Color = "0xff408020";
        auto* root = keep(box(100, 100, 100, 100));                 // centre (150, 150)
        auto* child = keep(box(80, 40, 20, 20));                    // centre (190, 150)
        auto* grandchild = keep(box(10, 0, 20, 20));                // centre (200, 150)
        child->BackLayer.target = childBack.get();
        grandchild->BackLayer.target = grandBack.get();
        child->Children.push_back(model::Ref<model::Widget>{.target = grandchild, .href = {}});
        root->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(root);
        const float quarter = std::numbers::pi_v<float> / 2.0F;

        // The child turns its own texture in place; the root carries it.
        render::LayoutOptions opt;
        opt.run.turn = [&](const model::Widget& w) {
            if (&w == root)
                return render::Turn{.radians = quarter, .reach = render::TurnReach::Subtree};
            if (&w == child)
                return render::Turn{.radians = quarter};
            return render::Turn{};
        };
        const render::ColoredRect own = fillOf(render::layoutWidget(form, 1000, 1000, opt),
                                               childBack.get());
        QCOMPARE(own.rotation, quarter);
        QVERIFY(own.carried.has_value());
        // A quarter turn counter-clockwise about (150, 150): a point to the right
        // of the pivot moves UP.
        const render::Point carriedCentre = render::apply(*own.carried, {.x = 190.0F, .y = 150.0F});
        QVERIFY(near(carriedCentre.x, 150.0F) && near(carriedCentre.y, 110.0F));

        // A subtree turn inside another: the grandchild's point (200, 150) is
        // turned about the child's centre to (190, 140), then about the root's
        // to (140, 110).
        opt.run.turn = [&](const model::Widget& w) {
            if (&w == root || &w == child)
                return render::Turn{.radians = quarter, .reach = render::TurnReach::Subtree};
            return render::Turn{};
        };
        const render::ColoredRect nested = fillOf(render::layoutWidget(form, 1000, 1000, opt),
                                                  grandBack.get());
        QVERIFY(nested.carried.has_value());
        const render::Point twice = render::apply(*nested.carried, {.x = 200.0F, .y = 150.0F});
        QVERIFY2(near(twice.x, 140.0F) && near(twice.y, 110.0F),
                 qPrintable(QStringLiteral("(%1, %2)").arg(twice.x).arg(twice.y)));
    }

    // RotateWithChildren's remembered point is a point of the SCREEN, in real
    // pixels (render::Turn): at two pixels a unit, the pixel (300, 300) is the
    // virtual (150, 150), and the subtree turns about it exactly as a window at
    // one pixel a unit turns about (150, 150). Read as virtual, it would turn
    // about (300, 300) and throw the subtree across the screen.
    void aRememberedPivotIsAPointOfTheScreen() {
        auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
        back->Color = "0xff804020";
        auto* root = keep(box(100, 100, 100, 100));
        auto* child = keep(box(80, 40, 20, 20)); // centre (190, 150)
        child->BackLayer.target = back.get();
        root->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(root);
        const float quarter = std::numbers::pi_v<float> / 2.0F;
        const auto carriedAt = [&](float ppu, render::Point screenPivot) {
            render::LayoutOptions opt;
            opt.pixelScale = render::PixelScale{.pixelsPerUnit = ppu};
            opt.run.turn = [&](const model::Widget& w) {
                return &w == root ? render::Turn{.radians = quarter,
                                                 .reach = render::TurnReach::Subtree,
                                                 .screenPivot = screenPivot}
                                  : render::Turn{};
            };
            const render::ColoredRect fill =
                fillOf(render::layoutWidget(form, 1000, 1000, opt), back.get());
            return fill.carried.has_value()
                       ? render::apply(*fill.carried, {.x = 190.0F, .y = 150.0F})
                       : render::Point{.x = -1.0F, .y = -1.0F};
        };
        const render::Point atOne = carriedAt(1.0F, {.x = 150.0F, .y = 150.0F});
        const render::Point atTwo = carriedAt(2.0F, {.x = 300.0F, .y = 300.0F});
        QVERIFY2(near(atOne.x, 150.0F) && near(atOne.y, 110.0F),
                 qPrintable(QStringLiteral("(%1, %2)").arg(atOne.x).arg(atOne.y)));
        QVERIFY2(near(atTwo.x, atOne.x) && near(atTwo.y, atOne.y),
                 qPrintable(QStringLiteral("(%1, %2)").arg(atTwo.x).arg(atTwo.y)));
    }

    // WIDGET_ALIGN_LOW_ABS: «по абсолютным координатам в пределах экрана», in
    // pixels -- the position AND the size («местоположений и размеров»,
    // GetPosConverterParams). A virtual unit is `pixelsPerUnit` pixels, and the
    // parent's edges do not enter at all. The inverse functions answer in the
    // same pixels, so a round trip lands where it started.
    void lowAbsIsMeasuredInRealPixels() {
        model::WidgetPlacement p;
        p.Align = model::WidgetAlign::WIDGET_ALIGN_LOW_ABS;
        p.Pos = 300.0F;
        p.Size = 90.0F;
        const render::PixelScale half{.pixelsPerUnit = 0.5F};
        const auto [pos, size] = render::calcAxis(p, 1000.0F, 2000.0F, half);
        QCOMPARE(pos, 600.0F);
        QCOMPARE(size, 180.0F);
        // One pixel per unit -- the editor, and a run at its starting window.
        const auto [pos1, size1] = render::calcAxis(p, 1000.0F, 2000.0F);
        QCOMPARE(pos1, 300.0F);
        QCOMPARE(size1, 90.0F);

        model::WidgetPlacement smart;
        smart.Align = model::WidgetAlign::WIDGET_ALIGN_LOW_ABS;
        render::smartAxis(smart, 600.0F, 180.0F, 1000.0F, 2000.0F, half);
        QCOMPARE(smart.Pos.value_or(-1.0F), 300.0F);
        QCOMPARE(smart.Size.value_or(-1.0F), 90.0F);
        const auto [again, againSize] = render::calcAxis(smart, 1000.0F, 2000.0F, half);
        QCOMPARE(again, 600.0F);
        QCOMPARE(againSize, 180.0F);

        model::WidgetPlacement rebased = p;
        render::rebaseAxis(rebased, 600.0F, 180.0F, 0.0F, 100.0F, half);
        QCOMPARE(rebased.Pos.value_or(-1.0F), 300.0F);
        // Every other alignment is virtual units whatever the scale.
        model::WidgetPlacement low = p;
        low.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        QCOMPARE(render::calcAxis(low, 1000.0F, 2000.0F, half).pos, 1300.0F);
    }

    // The own-centre turn, pinned bit for bit before the subtree turn joins it
    // (v0.31.0): every float appendTurnedQuad emits for one turned quad --
    // a texture smaller than its widget, turned about the WIDGET's centre and
    // cut to a window it pokes out of -- as hex floats. A change that reroutes
    // the plain Rotate path through new arithmetic, even arithmetic "equal up
    // to rounding", reads here as a different string.
    void anOwnTurnKeepsItsVertexFloats() {
        std::vector<float> vertices;
        const render::Rect texture{.x = 3.5F, .y = 7.25F, .w = 37.0F, .h = 23.0F};
        const render::Rect widget{.x = 0.0F, .y = 5.0F, .w = 50.0F, .h = 30.0F};
        render::appendTurnedQuad(vertices, texture, widget, 0.7F, std::nullopt,
                                 render::Rect{.x = 0.0F, .y = 10.0F, .w = 40.0F, .h = 20.0F},
                                 QColor(0x20, 0x40, 0x80, 0xff), 0.0F, 0.0F, 1.0F, 1.0F);
        std::string hex;
        for (const float f : vertices)
            hex += std::format("{:a} ", f);
        // Written by v0.30.0: five triangles fanned from the cut heptagon, one
        // vertex (x y u v r g b a gray) per line.
        const std::string_view pinned =
            "1.540028p+2 1.ep+4 0p+0 1.5780bp-2 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.5e54p-2 1.819544p+4 0p+0 0p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.114ba8p+4 1.4p+3 1.2ed8ap-1 0p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.540028p+2 1.ep+4 0p+0 1.5780bp-2 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.114ba8p+4 1.4p+3 1.2ed8ap-1 0p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.26bdeap+5 1.4p+3 1p+0 1.1b667ep-1 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.540028p+2 1.ep+4 0p+0 1.5780bp-2 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.26bdeap+5 1.4p+3 1p+0 1.1b667ep-1 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.4p+5 1.b7f33ap+3 1p+0 1.887fdap-1 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.540028p+2 1.ep+4 0p+0 1.5780bp-2 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.4p+5 1.b7f33ap+3 1p+0 1.887fdap-1 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.4p+5 1.4c462cp+4 1.c16e6cp-1 1p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.540028p+2 1.ep+4 0p+0 1.5780bp-2 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.4p+5 1.4c462cp+4 1.c16e6cp-1 1p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 "
            "1.d09d18p+4 1.ep+4 1.f637aap-2 1p+0 1.010102p-3 1.010102p-2 1.010102p-1 1p+0 0p+0 ";
        QCOMPARE(QString::fromStdString(hex), QString::fromUtf8(pinned));
    }

    // Where the scaled glyphs go: about the widget's centre -- the only text
    // the client supports scaling is strictly centred -- and nowhere at all for
    // a scale of zero or one no rectangle can be built from.
    void aScaledTextStaysCentredOnItsWidget() {
        render::TextItem text{.rect = {.x = 10, .y = 20, .w = 100, .h = 40}};
        QCOMPARE(render::textQuad(text)->x, 10.0F); // 1.0: the widget's own box
        QCOMPARE(render::textQuad(text)->w, 100.0F);

        text.scale = 2.0F;
        const render::Rect twice = render::textQuad(text).value();
        QCOMPARE(twice.x, -40.0F);
        QCOMPARE(twice.y, 0.0F);
        QCOMPARE(twice.w, 200.0F);
        QCOMPARE(twice.h, 80.0F);
        QCOMPARE(twice.x + twice.w / 2, 60.0F); // the centre did not move
        QCOMPARE(twice.y + twice.h / 2, 40.0F);

        text.scale = 0.5F;
        QCOMPARE(render::textQuad(text)->w, 50.0F);
        QCOMPARE(render::textQuad(text)->x, 35.0F);

        for (const float nothing : {0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN(),
                                    std::numeric_limits<float>::infinity()}) {
            text.scale = nothing;
            QVERIFY(!render::textQuad(text).has_value());
        }
    }

    // clipContent, which nothing in this project has ever read. The docs say it
    // cuts a widget's content "включая дочерние виджеты" and that it defaults to
    // TRUE -- which is why honouring it is a policy: the default would re-cut
    // every canvas at once, and 61 widgets in the corpus set it to false
    // precisely because they are fighting that default.
    void aDeclaredClipCutsTheOverflowingChild() {
        auto* const child = keep(box(80, 10, 100, 20)); // sticks out to the right
        auto* const panel = keep(box(0, 0, 100, 100));
        panel->clipContent = true;
        panel->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(panel);

        // The negative control comes first, and it is the whole compatibility
        // promise: with no policy, nothing clips and the canvas is what it was.
        const render::Layout untouched = render::layoutWidget(form, 1000, 1000, {});
        for (const render::Pick& pick : untouched.picks)
            QVERIFY(!pick.clip.has_value());

        render::LayoutOptions clipped;
        clipped.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        const render::Layout lay = render::layoutWidget(form, 1000, 1000, clipped);

        // The child keeps its honest rectangle -- GetRealRect must not lie --
        // and carries the window it is visible through beside it.
        const render::Rect rect = rectFor(lay, child);
        QCOMPARE(rect.x, 80.0F);
        QCOMPARE(rect.w, 100.0F);
        const auto pick = std::ranges::find(lay.picks, child, &render::Pick::widget);
        QCOMPARE_NE(pick, lay.picks.end());
        QVERIFY(pick->clip.has_value());
        QCOMPARE(pick->clip->x + pick->clip->w, 100.0F); // cut at the panel's edge

        // And the part hanging outside cannot be clicked, because it is not on
        // screen: 150 is inside the child's rectangle and outside the panel, so
        // the cursor falls through to the form behind it instead.
        QCOMPARE_NE(render::pickAt(lay.picks, 150.0F, 15.0F), child);
        QCOMPARE(render::pickAt(lay.picks, 90.0F, 15.0F), child);
    }

    void nestedClipsIntersectRatherThanReplaceEachOther() {
        auto* const inner = keep(box(0, 0, 400, 400));
        inner->clipContent = true;
        auto* const leaf = keep(box(0, 0, 400, 400));
        inner->Children.push_back(model::Ref<model::Widget>{.target = leaf, .href = {}});
        auto* const outer = keep(box(0, 0, 200, 300));
        outer->clipContent = true;
        outer->Children.push_back(model::Ref<model::Widget>{.target = inner, .href = {}});
        const model::Widget form = makeForm(outer);

        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        const render::Layout lay = render::layoutWidget(form, 1000, 1000, opt);
        const auto pick = std::ranges::find(lay.picks, leaf, &render::Pick::widget);
        QCOMPARE_NE(pick, lay.picks.end());
        QVERIFY(pick->clip.has_value());
        // The narrower of the two on each axis, not the nearer one.
        QCOMPARE(pick->clip->w, 200.0F);
        QCOMPARE(pick->clip->h, 300.0F);
    }

    void theDocumentedPolicyClipsWidgetsThatSayNothing() {
        auto* const child = keep(box(80, 10, 100, 20));
        auto* const panel = keep(box(0, 0, 100, 100)); // says nothing about clipping
        panel->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(panel);

        // A widget that declares nothing does not clip under Declared...
        render::LayoutOptions declared;
        declared.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        const render::Layout silent = render::layoutWidget(form, 1000, 1000, declared);
        const auto silentPick = std::ranges::find(silent.picks, child, &render::Pick::widget);
        QCOMPARE_NE(silentPick, silent.picks.end());
        QVERIFY(!silentPick->clip.has_value());

        // ...and does under Documented, which is the difference between the two.
        render::LayoutOptions documented;
        documented.clipPolicy = render::LayoutOptions::ClipPolicy::Documented;
        const render::Layout lay = render::layoutWidget(form, 1000, 1000, documented);
        const auto pick = std::ranges::find(lay.picks, child, &render::Pick::widget);
        QCOMPARE_NE(pick, lay.picks.end());
        QVERIFY2(pick->clip.has_value(), "the documented default is clipContent = true");

        QCOMPARE(pick->clip->w, 100.0F); // the panel's own bounds

        // And an explicit false still wins over the default -- that is what the
        // corpus's 61 of them are for. The child is then cut only by the form
        // above it, which under this policy clips as well: the window widens to
        // the whole canvas instead of disappearing.
        panel->clipContent = false;
        const render::Layout opted = render::layoutWidget(form, 1000, 1000, documented);
        const auto wider = std::ranges::find(opted.picks, child, &render::Pick::widget);
        QCOMPARE_NE(wider, opted.picks.end());
        QVERIFY(wider->clip.has_value());
        QCOMPARE(wider->clip->w, 1000.0F);
    }

    // Repeat preview: re-laying the selected widget into its parent rect shifted
    // one height down yields a copy directly below it (the ghost-list primitive).
    void repeatPreviewShiftsCopyDown() {
        auto* panel = keep(box(10, 10, 40, 20));
        model::Widget form;
        form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});

        const render::LayoutOptions opt{.selected = panel};
        const render::Layout lay = render::layoutWidget(form, 1000, 800, opt);
        QVERIFY(lay.selected.has_value());
        QVERIFY(lay.selectedParent.has_value());
        const float stepY = lay.selected->h;

        render::LayoutOptions ghostOpt = opt;
        ghostOpt.selected = nullptr;
        const render::Rect p = *lay.selectedParent;
        render::Layout ghost;
        render::detail::layoutInto(*panel, {.x = p.x, .y = p.y + stepY, .w = p.w, .h = p.h},
                                   ghost, ghostOpt, render::detail::SubtreeDraw::Allowed);

        QVERIFY(!ghost.picks.empty());
        const render::Rect& g = ghost.picks.at(0).rect; // the panel's own rect in the ghost
        QCOMPARE_LT(qAbs(g.x - lay.selected->x), 0.001f);         // same column
        QCOMPARE_LT(qAbs(g.y - (lay.selected->y + stepY)), 0.001f); // one height lower
        QCOMPARE_LT(qAbs(g.w - lay.selected->w), 0.001f);
    }

    // An opaque panel over a button captures the pick (control case).
    void opaqueOverlayCaptures() {
        auto* btn = keep(box(100, 100, 200, 60));
        auto* overlay = keep(box(100, 100, 200, 60)); // same box, drawn after (on top)
        model::Widget form;
        form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form.Children.push_back(model::Ref<model::Widget>{.target = btn, .href = {}});
        form.Children.push_back(model::Ref<model::Widget>{.target = overlay, .href = {}});

        const render::Layout lay = render::layoutWidget(form, 1000, 800);
        QCOMPARE(pickCenter(lay, *btn), static_cast<const model::Widget*>(overlay));
    }

    // A PickChildrenOnly or TransparentInput overlay lets the cursor fall through
    // to the button beneath it.
    void inputTransparentOverlaysPassThrough() {
        for (const bool useTransparent : {false, true}) {
            init();
            auto* btn = keep(box(100, 100, 200, 60));
            auto* overlay = keep(box(100, 100, 200, 60));
            (useTransparent ? overlay->TransparentInput : overlay->PickChildrenOnly) = true;

            model::Widget form;
            form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
            form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
            form.Children.push_back(model::Ref<model::Widget>{.target = btn, .href = {}});
            form.Children.push_back(model::Ref<model::Widget>{.target = overlay, .href = {}});

            const render::Layout lay = render::layoutWidget(form, 1000, 800);
            QVERIFY2(pickCenter(lay, *btn) == static_cast<const model::Widget*>(btn),
                     useTransparent ? "TransparentInput must pass through"
                                    : "PickChildrenOnly must pass through");
        }
    }

    // Live button interaction, as the C# original does it: EVERY button whose
    // rect contains the cursor highlights (not just the top-most pick), a held
    // left button shows PushedHighlighted, Enabled=false wins with Disabled.
    void buttonVisualStates() {
        model::WidgetButton btn;
        const render::Rect r{.x = 100, .y = 100, .w = 200, .h = 60};

        render::LayoutOptions opt; // no hover -> the globally selected state
        opt.buttonState = render::ButtonStateSel::Normal;
        QCOMPARE(render::buttonVisualState(btn, r, opt), render::ButtonStateSel::Normal);

        opt.hoverValid = true; // cursor inside -> Highlighted
        opt.hoverX = 200;
        opt.hoverY = 130;
        QCOMPARE(render::buttonVisualState(btn, r, opt), render::ButtonStateSel::Highlighted);

        opt.hoverPressed = true; // + held LMB -> PushedHighlighted
        QCOMPARE(render::buttonVisualState(btn, r, opt),
                 render::ButtonStateSel::PushedHighlighted);

        opt.hoverX = 500; // cursor outside -> back to the global state
        QCOMPARE(render::buttonVisualState(btn, r, opt), render::ButtonStateSel::Normal);

        btn.Enabled = false; // disabled wins over everything
        opt.hoverX = 200;
        QCOMPARE(render::buttonVisualState(btn, r, opt), render::ButtonStateSel::Disabled);
    }

    // The original's fallback chain: a PushedHighlighted preview without its own
    // layer degrades to StatePushed before falling back to StateNormal.
    void pushedHighlightedFallsBackToPushed() {
        const auto pushedLayer = std::make_unique<model::WidgetLayer>();
        const auto normalLayer = std::make_unique<model::WidgetLayer>();
        model::WidgetButton btn;
        btn.Variants.emplace_back();
        btn.Variants.front().StateNormal.LayerMain.target = normalLayer.get();
        btn.Variants.front().StatePushed.LayerMain.target = pushedLayer.get();
        QCOMPARE(render::effectiveButtonLayer(btn, render::ButtonStateSel::PushedHighlighted),
                 static_cast<const model::WidgetLayer*>(pushedLayer.get()));
        QCOMPARE(render::effectiveButtonLayer(btn, render::ButtonStateSel::Highlighted),
                 static_cast<const model::WidgetLayer*>(normalLayer.get()));
    }

    // The draw order is the tree's, and within one button: its BackLayer, its
    // state, its caption, its FrontLayer -- then its children. A caption the
    // renderers drew in a pass of their own ended up under every nine-slice.
    void drawOrderPutsTheCaptionBetweenStateAndFront() {
        auto back = std::make_unique<model::WidgetLayerSimpleTexture>();
        back->Color = "0xff010101";
        auto state = std::make_unique<model::WidgetLayerSimpleTexture>();
        state->Color = "0xff020202";
        auto front = std::make_unique<model::WidgetLayerSimpleTexture>();
        front->Color = "0xff030303";
        auto childLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
        childLayer->Color = "0xff040404";

        auto button = std::make_unique<model::WidgetButton>();
        button->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        button->Placement.X.Size = 200;
        button->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        button->Placement.Y.Size = 60;
        button->BackLayer.target = back.get();
        button->FrontLayer.target = front.get();
        button->Variants.emplace_back();
        button->Variants.front().StateNormal.LayerMain.target = state.get();
        auto* child = keep(box(10, 10, 20, 20));
        child->BackLayer.target = childLayer.get();
        button->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(button.get());

        const render::Layout lay = render::layoutWidget(form, 1000, 800);
        QCOMPARE(lay.draws.order().size(), lay.draws.fills().size() + lay.draws.texts().size());
        // What each step draws, by the layer's colour or "text".
        std::vector<QString> seen;
        for (const render::DrawStep& step : lay.draws.order()) {
            if (const auto* const fs = std::get_if<render::FillStep>(&step))
                seen.push_back(lay.draws.fills().at(fs->index).color.name());
            else
                seen.push_back(QStringLiteral("text"));
        }
        const std::vector<QString> expected = {QStringLiteral("#010101"), QStringLiteral("#020202"),
                                               QStringLiteral("text"), QStringLiteral("#030303"),
                                               QStringLiteral("#040404")};
        QCOMPARE(seen, expected);
    }

    // Visible=false widgets stay shown and pickable in the editor (unlike the
    // game) so they can be seen and edited -- many addon roots start hidden.
    void hiddenWidgetStaysEditable() {
        auto* hidden = keep(box(100, 100, 200, 60));
        hidden->Visible = false;
        const model::Widget form = makeForm(hidden);

        const render::Layout lay = render::layoutWidget(form, 1000, 800);
        QVERIFY(inPicks(lay, hidden));
        QCOMPARE(pickCenter(lay, *hidden), static_cast<const model::Widget*>(hidden));
    }

    // ...and a run asks for the opposite, because the game does not draw a
    // window the addon has not shown. The whole subtree goes quiet -- no picks,
    // no layers -- while everything around it renders exactly as before.
    void honouringVisibilityHidesTheSubtree() {
        auto hiddenLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
        hiddenLayer->Color = "0xff112233";
        auto childLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
        childLayer->Color = "0xff445566";
        auto siblingLayer = std::make_unique<model::WidgetLayerSimpleTexture>();
        siblingLayer->Color = "0xff778899";

        auto* child = keep(box(10, 10, 20, 20));
        child->BackLayer.target = childLayer.get();
        auto* hidden = keep(box(100, 100, 200, 60));
        hidden->Visible = false;
        hidden->BackLayer.target = hiddenLayer.get();
        hidden->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        auto* sibling = keep(box(400, 100, 50, 50));
        sibling->BackLayer.target = siblingLayer.get();

        model::Widget form = makeForm(hidden);
        form.Children.push_back(model::Ref<model::Widget>{.target = sibling, .href = {}});

        const render::LayoutOptions honour{
            .visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour};
        const render::Layout run = render::layoutWidget(form, 1000, 800, honour);
        QVERIFY(!inPicks(run, hidden));
        QVERIFY(!inPicks(run, child)); // the subtree went with it
        QVERIFY(inPicks(run, sibling));
        QCOMPARE(pickCenter(run, *sibling), static_cast<const model::Widget*>(sibling));

        // The editor's default keeps drawing all three, so the difference is
        // exactly the two layers the run stopped painting.
        const render::Layout editor = render::layoutWidget(form, 1000, 800, {});
        QVERIFY(inPicks(editor, hidden));
        QVERIFY(inPicks(editor, child));
        QCOMPARE(editor.draws.fills().size(), run.draws.fills().size() + 2);
    }

    // The flag is inherited like every other one, and in the corpus it sits on
    // the prototype at least as often as on the widget. Reading w.Visible
    // directly instead of effectiveFlag would pass every other test here.
    void honouredVisibilityFollowsThePrototype() {
        auto* prototype = keep(box(0, 0, 10, 10));
        prototype->Visible = false;
        auto* panel = keep(box(100, 100, 200, 60));
        panel->Header.Prototype.target = prototype;
        auto* plain = keep(box(400, 100, 50, 50)); // Visible unset: shown by default

        model::Widget form = makeForm(panel);
        form.Children.push_back(model::Ref<model::Widget>{.target = plain, .href = {}});

        const render::LayoutOptions honour{
            .visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour};
        const render::Layout run = render::layoutWidget(form, 1000, 800, honour);
        QVERIFY(!inPicks(run, panel));
        QVERIFY(inPicks(run, plain));
    }

    // The tree's eye toggle removes the whole subtree from the layout; the
    // padlock keeps it rendered but transparent to picking, children included.
    // rebaseAxis: for every alignment, calcAxis over the NEW frame reproduces
    // the absolute span the widget had before the reparent.
    void rebaseAxisKeepsAbsoluteRect() {
        using A = model::WidgetAlign;
        const float absPos = 130.0f;
        const float absSize = 40.0f;
        const float oldS = 0.0f, oldE = 500.0f;   // old parent frame (unused by rebase)
        const float newS = 100.0f, newE = 300.0f; // new parent frame
        Q_UNUSED(oldS); Q_UNUSED(oldE);
        for (const A align : {A::WIDGET_ALIGN_LOW, A::WIDGET_ALIGN_LOW_ABS,
                              A::WIDGET_ALIGN_HIGH, A::WIDGET_ALIGN_CENTER,
                              A::WIDGET_ALIGN_BOTH}) {
            model::WidgetPlacement p;
            p.Align = align;
            p.Size = absSize;
            render::rebaseAxis(p, absPos, absSize, newS, newE);
            const auto [pos, size] = render::calcAxis(p, newS, newE);
            QVERIFY2(std::abs(pos - absPos) < 0.01f,
                     qPrintable(QStringLiteral("align %1 pos %2").arg(int(align)).arg(pos)));
            QVERIFY2(std::abs(size - absSize) < 0.01f,
                     qPrintable(QStringLiteral("align %1 size %2").arg(int(align)).arg(size)));
        }
    }

    void rebaseAxisKeepsUnsetSizeUnset() {
        model::WidgetPlacement p;
        p.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        // Size deliberately unset: it inherits from the prototype chain.
        render::rebaseAxis(p, 130.0f, 40.0f, 100.0f, 300.0f);
        QVERIFY(!p.Size.has_value());
        QCOMPARE_LT(std::abs(p.Pos.value_or(-1.0f) - 30.0f), 0.01f);
    }

    // pickReparentTarget: topmost hit wins; locked and excluded (self +
    // descendants) are skipped; unpickable widgets still count as parents.
    void reparentTargetPicking() {
        auto root = box(0, 0, 500, 500);
        auto child = box(10, 10, 200, 200);
        auto inner = box(20, 20, 50, 50); // child of `child` — excluded with it
        auto other = box(300, 300, 100, 100);
        other->TransparentInput = true; // unpickable, still a valid parent
        model::Widget* c = child.get();
        model::Widget* in = inner.get();
        c->Children.push_back(model::Ref<model::Widget>{.target = in, .href = {}});
        root->Children.push_back(model::Ref<model::Widget>{.target = c, .href = {}});
        root->Children.push_back(model::Ref<model::Widget>{.target = other.get(), .href = {}});
        const render::Layout lay = render::layoutWidget(*root, 500, 500);

        const std::unordered_set<const model::Widget*> exclude{c, in};
        // Over the dragged widget's own subtree: falls through to the root.
        const render::Pick* t = render::pickReparentTarget(lay.picks, 30.0f, 30.0f, exclude);
        QVERIFY(t != nullptr);
        QCOMPARE(t->widget, root.get());
        // Over the transparent-input widget: it IS the candidate (as in the tree).
        t = render::pickReparentTarget(lay.picks, 350.0f, 350.0f, exclude);
        QVERIFY(t != nullptr);
        QCOMPARE(t->widget, other.get());
        // Outside everything: no candidate.
        QVERIFY(render::pickReparentTarget(lay.picks, 600.0f, 600.0f, exclude) == nullptr);

        m_keep.push_back(std::move(root));
        m_keep.push_back(std::move(child));
        m_keep.push_back(std::move(inner));
        m_keep.push_back(std::move(other));
    }

    void editorHiddenAndLocked() {
        auto* child = keep(box(10, 10, 20, 20));
        auto* panel = keep(box(0, 0, 200, 100));
        panel->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});
        const model::Widget form = makeForm(panel);

        const QSet<const model::Widget*> hidden{panel};
        const render::LayoutOptions hideOpt{.editorHidden = &hidden};
        const render::Layout hiddenLay = render::layoutWidget(form, 1000, 800, hideOpt);
        QVERIFY(!inPicks(hiddenLay, panel));
        QVERIFY(!inPicks(hiddenLay, child)); // the subtree went with it

        const QSet<const model::Widget*> locked{panel};
        const render::LayoutOptions lockOpt{.editorLocked = &locked};
        const render::Layout lockedLay = render::layoutWidget(form, 1000, 800, lockOpt);
        QVERIFY(inPicks(lockedLay, panel)); // still rendered…
        QCOMPARE(pickCenter(lockedLay, *child),
                 static_cast<const model::Widget*>(&form)); // …but picks fall through
    }

    // The game's own placeholder layer -- SampleCommon's EmptyScalingLayer, which
    // names neither a texture nor a colour -- is a slot a running addon fills in,
    // and the corpus hangs it on 176 widgets. Painting it would turn those white
    // the moment in-game references resolve.
    void ingamePlaceholderLayerDrawsNothing() {
        auto* panel = keep(box(0, 0, 100, 50));
        model::WidgetLayerSimpleTexture layer;
        layer.isIngame = true;
        panel->BackLayer.target = &layer;
        const model::Widget form = makeForm(panel);

        QVERIFY(render::layoutWidget(form, 1000, 800, {}).draws.fills().empty());

        // A colour of its own is a decision, in-game or not: it gets painted.
        layer.Color = "0x88404040";
        QCOMPARE(render::layoutWidget(form, 1000, 800, {}).draws.fills().size(),
                 static_cast<std::size_t>(1));

        // So is naming a texture -- a layer whose file is merely missing still
        // shows the editor's solid-colour stand-in.
        layer.Color.clear();
        layer.textureItem.href = "Some.(UITextureItem).xdb";
        QCOMPARE(render::layoutWidget(form, 1000, 800, {}).draws.fills().size(),
                 static_cast<std::size_t>(1));

        // And so is a picture a run put in the slot -- the icon of a spell or
        // a buff, which is exactly what such a slot is for. A run that CLEARED
        // it (a null picture) has filled nothing, and it stays empty.
        layer.textureItem.href.clear();
        const model::UITexture icon;
        const render::LayoutOptions painted{
            .run = {.backgroundTexture = [&icon](const model::Widget&) {
                return std::optional<const model::UITexture*>(&icon);
            }}};
        const render::Layout withIcon = render::layoutWidget(form, 1000, 800, painted);
        QCOMPARE(withIcon.draws.fills().size(), static_cast<std::size_t>(1));
        QCOMPARE(withIcon.draws.fills().front().textureOverride,
                 std::optional<const model::UITexture*>(&icon));
        const render::LayoutOptions cleared{
            .run = {.backgroundTexture = [](const model::Widget&) {
                return std::optional<const model::UITexture*>(nullptr);
            }}};
        QVERIFY(render::layoutWidget(form, 1000, 800, cleared).draws.fills().empty());
    }

    // The addon's own textureless layers are untouched: eighteen of ModernUI's
    // carry a colour and no texture on purpose, and one carries neither.
    void addonLayerWithoutTextureStillPaints() {
        auto* panel = keep(box(0, 0, 100, 50));
        model::WidgetLayerSimpleTexture layer; // isIngame stays false
        panel->BackLayer.target = &layer;
        const model::Widget form = makeForm(panel);

        QCOMPARE(render::layoutWidget(form, 1000, 800, {}).draws.fills().size(),
                 static_cast<std::size_t>(1));
    }

    // ---- container elements ------------------------------------------------

    // The compatibility guard. A container whose XDB spells out an arrangement
    // and an interval must lay its children out exactly as it always has --
    // the C# original never read either field, and neither does the editor.
    // Only a run, by handing over an element list, switches the flow on.
    void aContainerWithoutAHookLaysChildrenOutAsTheOriginalDid() {
        auto* list = container(100, 100, 200, 100,
                               model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B, 2);
        auto* a = keep(box(0, 0, 200, 20));
        auto* b = keep(box(0, 0, 200, 20));
        list->Children.push_back(model::Ref<model::Widget>{.target = a, .href = {}});
        list->Children.push_back(model::Ref<model::Widget>{.target = b, .href = {}});
        model::Widget form = makeForm(list);

        const render::Layout bare = render::layoutWidget(form, 1000, 1000, {});
        // Both children sit at their own placement, one on top of the other.
        QCOMPARE(rectFor(bare, a).y, 100.0F);
        QCOMPARE(rectFor(bare, b).y, 100.0F);

        // A hook that reports no elements changes nothing at all.
        const render::Layout hooked = layOut(form, {});
        QCOMPARE(rectFor(hooked, a).y, rectFor(bare, a).y);
        QCOMPARE(rectFor(hooked, b).y, rectFor(bare, b).y);
    }

    void pushedElementsStackAlongTheArrangement() {
        auto* list = container(100, 100, 200, 100,
                               model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B, 2);
        auto* a = keep(box(0, 0, 200, 20));
        auto* b = keep(box(0, 0, 200, 20));
        auto* c = keep(box(0, 0, 200, 20));
        for (model::Widget* w : {a, b, c})
            list->Children.push_back(model::Ref<model::Widget>{.target = w, .href = {}});
        model::Widget form = makeForm(list);

        const render::Layout lay = layOut(form, {a, b, c});
        QCOMPARE(rectFor(lay, a).y, 100.0F);
        QCOMPARE(rectFor(lay, b).y, 122.0F); // 20 tall + a 2 gap
        QCOMPARE(rectFor(lay, c).y, 144.0F);
        // Across the growth axis an element keeps its own placement.
        QCOMPARE(rectFor(lay, b).x, 100.0F);
        QCOMPARE(rectFor(lay, b).w, 200.0F);
        QCOMPARE(rectFor(lay, b).h, 20.0F);
    }

    // "border -- окно, в котором отображаются добавленные элементы".
    void theBorderIsTheWindowTheElementsLiveIn() {
        auto* list = container(100, 100, 200, 100,
                               model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B, 0);
        auto* frame = keep(box(10, 5, 100, 50));
        list->border.target = dynamic_cast<model::WidgetPanel*>(frame);
        auto* a = keep(box(0, 0, 100, 20));
        list->Children.push_back(model::Ref<model::Widget>{.target = a, .href = {}});
        model::Widget form = makeForm(list);

        const render::Layout lay = layOut(form, {a});
        QCOMPARE(rectFor(lay, a).x, 110.0F); // the border's box, not the container's
        QCOMPARE(rectFor(lay, a).y, 105.0F);
    }

    void scrollingShiftsTheWholeFlow() {
        auto* list = container(100, 100, 200, 50,
                               model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B, 0);
        auto* a = keep(box(0, 0, 200, 40));
        auto* b = keep(box(0, 0, 200, 40));
        auto* c = keep(box(0, 0, 200, 40));
        for (model::Widget* w : {a, b, c})
            list->Children.push_back(model::Ref<model::Widget>{.target = w, .href = {}});
        model::Widget form = makeForm(list);

        const render::Layout scrolled = layOut(form, {a, b, c}, 30.0F);
        QCOMPARE(rectFor(scrolled, a).y, 70.0F);  // 100 - 30
        QCOMPARE(rectFor(scrolled, b).y, 110.0F);
        // Past the end the offset is clamped to the content (120 - 50 = 70).
        const render::Layout far = layOut(form, {a, b, c}, 5000.0F);
        QCOMPARE(rectFor(far, a).y, 30.0F);
    }

    // Only the elements are arranged. A container's border, its scrollbar and
    // any child the script did not push stay where their placement puts them.
    void everythingElseUnderAContainerIsUnaffected() {
        auto* list = container(100, 100, 200, 100,
                               model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B, 2);
        auto scrollBar = std::make_unique<model::WidgetGlideScrollBar>();
        scrollBar->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        scrollBar->Placement.X.Pos = 180;
        scrollBar->Placement.X.Size = 20;
        scrollBar->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        scrollBar->Placement.Y.Size = 100;
        auto* bar = scrollBar.get();
        list->scrollBar.target = bar;
        m_keep.push_back(std::move(scrollBar));
        auto* plain = keep(box(0, 60, 50, 10));
        auto* a = keep(box(0, 0, 200, 20));
        list->Children.push_back(model::Ref<model::Widget>{.target = plain, .href = {}});
        list->Children.push_back(model::Ref<model::Widget>{.target = a, .href = {}});
        model::Widget form = makeForm(list);

        const render::Layout lay = layOut(form, {a});
        QCOMPARE(rectFor(lay, a).y, 100.0F);   // arranged
        QCOMPARE(rectFor(lay, plain).y, 160.0F); // its own Pos, untouched
        QCOMPARE(rectFor(lay, plain).x, 100.0F);
        QCOMPARE(rectFor(lay, bar).x, 280.0F);
    }

    void theFourArrangementsGrowInFourDirections() {
        using A = model::WidgetsArrangement;
        struct Case {
            A how;
            float firstX, firstY, secondX, secondY;
        };
        // A 200x100 window at (100,100); two 30x30 elements, 2 apart.
        const std::vector<Case> cases{
            {.how = A::WIDGETS_ARRANGEMENT_T2B,
             .firstX = 100, .firstY = 100, .secondX = 100, .secondY = 132},
            {.how = A::WIDGETS_ARRANGEMENT_B2T,
             .firstX = 100, .firstY = 170, .secondX = 100, .secondY = 138},
            {.how = A::WIDGETS_ARRANGEMENT_L2R,
             .firstX = 100, .firstY = 100, .secondX = 132, .secondY = 100},
            {.how = A::WIDGETS_ARRANGEMENT_R2L,
             .firstX = 270, .firstY = 100, .secondX = 238, .secondY = 100},
        };
        for (const Case& one : cases) {
            m_keep.clear();
            auto* list = container(100, 100, 200, 100, one.how, 2);
            auto* a = keep(box(0, 0, 30, 30));
            auto* b = keep(box(0, 0, 30, 30));
            list->Children.push_back(model::Ref<model::Widget>{.target = a, .href = {}});
            list->Children.push_back(model::Ref<model::Widget>{.target = b, .href = {}});
            model::Widget form = makeForm(list);

            const render::Layout lay = layOut(form, {a, b});
            QCOMPARE(rectFor(lay, a).x, one.firstX);
            QCOMPARE(rectFor(lay, a).y, one.firstY);
            QCOMPARE(rectFor(lay, b).x, one.secondX);
            QCOMPARE(rectFor(lay, b).y, one.secondY);
        }
    }
};

} // namespace

QTEST_MAIN(TestLayoutPick)
#include "test_layout_pick.moc"
