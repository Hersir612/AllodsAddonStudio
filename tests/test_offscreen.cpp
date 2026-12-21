#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <span>

#include <zconf.h>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <zlib.h>

#include "base/fs_util.h"
#include "model/blend_effect.h"
#include "model/ref.h"
#include "model/textures.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"
#include "render/canvas_style.h"
#include "render/layout.h"
#include "render/offscreen.h"
#include "render/stylesheet.h"
#include "render/text.h"
#include "render/turn.h"

using namespace aoui;

namespace {

// Author a minimal Allods DXT1 .bin: a standard zlib stream of the 8-byte mip
// header + solid-color 4x4 blocks (the encoder's inverse, enough for decode).
// Each block's 5-6-5 colour is `colourAt(blockX, blockY)`, rows top to bottom.
void writeDxt1Bin(const std::filesystem::path& path, int w, int h,
                  const std::function<std::uint16_t(int, int)>& colourAt) {
    QByteArray payload(8, '\0'); // [u32 0][u32 dxtSize] patched below
    const int blocksX = (w + 3) / 4;
    const int blocksY = (h + 3) / 4;
    for (int by = 0; by < blocksY; ++by)
        for (int bx = 0; bx < blocksX; ++bx) {
            const std::uint16_t rgb565 = colourAt(bx, by);
            const std::array<char, 8> block = {static_cast<char>(rgb565 & 0xffu),
                                               static_cast<char>(rgb565 >> 8u),
                                               static_cast<char>(rgb565 & 0xffu),
                                               static_cast<char>(rgb565 >> 8u), 0, 0, 0, 0};
            payload.append(block.data(), 8);
        }
    const auto dxtSize = static_cast<quint32>(payload.size() - 8);
    const std::span<char> head{payload.data(), static_cast<std::size_t>(payload.size())};
    memcpy(head.subspan(4, 4).data(), &dxtSize, 4);
    QByteArray packed(
        static_cast<qsizetype>(compressBound(static_cast<uLong>(payload.size()))), '\0');
    auto packedLen = static_cast<uLongf>(packed.size());
    // reinterpret_cast: zlib takes Bytef* (unsigned char) where QByteArray stores
    // char -- byte-type aliasing at a C-API boundary, см. guideline-exceptions.md#14.
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
    QCOMPARE(compress2(reinterpret_cast<Bytef*>(packed.data()), &packedLen,
                       reinterpret_cast<const Bytef*>(payload.constData()),
                       uLong(payload.size()), Z_DEFAULT_COMPRESSION),
             Z_OK);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    packed.truncate(static_cast<qsizetype>(packedLen));
    QFile f(io::toQString(path));
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(packed), packed.size());
}

void writeSolidDxt1Bin(const std::filesystem::path& path, int w, int h, std::uint16_t rgb565) {
    writeDxt1Bin(path, w, h, [rgb565](int, int) { return rgb565; });
}

class TestOffscreen : public QObject {
    Q_OBJECT

private slots:
    void rendersLayoutToImage();
    void theWireframeIsDrawnOnlyWhenAsked();
    void rendersTexturedLayer();
    void aClippedFillStopsAtItsWindow();
    void hiddenWidgetsVanishOnlyWhenAsked();
    void childrenDrawOverTheirParentsNineSlice();
    void aMultiplyLayerScalesWhatIsBeneath();
    void aReplaceLayerOverwritesEvenTheAlpha();
    void aGrayedLayerLosesItsColour();
    void aScaledTextGrowsAboutItsCentre();
    void aTurnedTextureTurnsAboutTheWidgetCentre();
    void aSubtreeTurnCarriesTheChildAboutTheRootsCentre();
    void eachSpanIsDrawnInItsOwnStyle();
};

// One layer drawn over a mid-grey backdrop, and the pixel in the middle of it.
// The backdrop is what MULTIPLY and REPLACE are about -- neither says anything
// on its own -- so every blend case reads its layer against the same one.
[[nodiscard]] QColor centreOver(render::OffscreenRenderer& renderer, model::WidgetLayer& layer) {
    model::WidgetLayerSimpleTexture backdropLayer;
    backdropLayer.Color = "0xff808080";
    model::Widget backdrop;
    backdrop.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    backdrop.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    backdrop.BackLayer.target = &backdropLayer;

    model::Widget top;
    top.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    top.Placement.X.Pos = 100.0F;
    top.Placement.X.Size = 200.0F;
    top.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    top.Placement.Y.Pos = 100.0F;
    top.Placement.Y.Size = 200.0F;
    top.BackLayer.target = &layer;
    backdrop.Children.push_back(model::Ref<model::Widget>{.target = &top, .href = {}});

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = &backdrop, .href = {}});

    const QImage img = renderer.render(render::layoutWidget(form, 400.0F, 400.0F), QSize(200, 200));
    return img.isNull() ? QColor() : img.pixelColor(100, 100);
}

// A layer's MULTIPLY scales what is beneath it rather than covering it: pure
// red over mid-grey leaves half-bright red, where the ordinary blend would
// paint full red.
void TestOffscreen::aMultiplyLayerScalesWhatIsBeneath() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    model::WidgetLayerSimpleTexture red;
    red.Color = "0xffff0000";
    const QColor over = centreOver(renderer, red);
    QVERIFY2(over.red() > 240 && over.green() < 15, qPrintable(over.name()));

    red.BlendEffect = model::BlendEffectType::BLEND_EFFECT_MULTIPLY;
    const QColor scaled = centreOver(renderer, red);
    QVERIFY2(qAbs(scaled.red() - 128) < 12 && scaled.green() < 15 && scaled.blue() < 15,
             qPrintable(scaled.name()));
}

// REPLACE writes the layer as it is, its transparency included: a quarter-
// opaque red leaves a quarter-opaque pixel, where the ordinary blend would mix
// it into the opaque backdrop.
void TestOffscreen::aReplaceLayerOverwritesEvenTheAlpha() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    model::WidgetLayerSimpleTexture faint;
    faint.Color = "0x40ff0000";
    const QColor over = centreOver(renderer, faint);
    QVERIFY2(over.alpha() == 255 && over.green() > 80, qPrintable(over.name(QColor::HexArgb)));

    faint.BlendEffect = model::BlendEffectType::BLEND_EFFECT_REPLACE;
    const QColor replaced = centreOver(renderer, faint);
    QVERIFY2(replaced.alpha() < 80 && replaced.green() < 15,
             qPrintable(replaced.name(QColor::HexArgb)));
}

// Grayed ("обесцвечивание"): a red texture comes out grey, at red's luminance.
void TestOffscreen::aGrayedLayerLosesItsColour() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured());

    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path dir = io::toPath(tmp.path());
    writeSolidDxt1Bin(dir / "red.bin", 16, 16, 0xF800); // pure red in 5-6-5
    model::UITexture tex;
    tex.directory = dir;
    tex.binaryFile = "red.bin";
    tex.type = "DXT1";
    tex.width = 16;
    tex.height = 16;
    tex.realWidth = 16;
    tex.realHeight = 16;
    model::UISingleTexture item;
    item.singleTexture.target = &tex;
    model::WidgetLayerSimpleTexture layer;
    layer.Color = "0xffffffff";
    layer.textureItem.target = &item;
    layer.Scaling = true;

    const QColor asDrawn = centreOver(renderer, layer);
    QVERIFY2(asDrawn.red() > 240 && asDrawn.green() < 15, qPrintable(asDrawn.name()));

    layer.Grayed = true;
    const QColor grey = centreOver(renderer, layer);
    // 0.299 * 255 = 76: the red channel's share of the luminance.
    QVERIFY2(qAbs(grey.red() - 76) < 8 && qAbs(grey.green() - grey.red()) < 3 &&
                 qAbs(grey.blue() - grey.red()) < 3,
             qPrintable(grey.name()));
}

// The tree's order is the only order: a child's icon and a child's text land
// on top of the nine-slice their parent draws. Both renderers used to paint in
// passes by pipeline -- every nine-slice after every texture and every text --
// so an icon on a tiled panel and a caption on a tiled button vanished under
// it; TetraMeter, built on tinted nine-slices, lost its icons and its labels.
void TestOffscreen::childrenDrawOverTheirParentsNineSlice() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured());

    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path dir = io::toPath(tmp.path());
    writeSolidDxt1Bin(dir / "blue.bin", 16, 16, 0x001F); // pure blue in 5-6-5
    writeSolidDxt1Bin(dir / "red.bin", 16, 16, 0xF800);  // pure red

    const auto texture = [&dir](const char* file) {
        model::UITexture tex;
        tex.directory = dir;
        tex.binaryFile = file;
        tex.type = "DXT1";
        tex.width = 16;
        tex.height = 16;
        tex.realWidth = 16;
        tex.realHeight = 16;
        return tex;
    };
    model::UITexture blueTex = texture("blue.bin");
    model::UITexture redTex = texture("red.bin");
    model::UISingleTexture blueItem;
    blueItem.singleTexture.target = &blueTex;
    model::UISingleTexture redItem;
    redItem.singleTexture.target = &redTex;

    auto nine = std::make_unique<model::WidgetLayerTiledTexture>();
    nine->Color = "0xffffffff";
    nine->textureItem.target = &blueItem;
    nine->Layout.LeftX = 4;
    nine->Layout.TopY = 4;
    nine->Layout.RightX = 4;
    nine->Layout.BottomY = 4;
    nine->layoutTypeX = model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED;
    nine->layoutTypeY = model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED;
    auto icon = std::make_unique<model::WidgetLayerSimpleTexture>();
    icon->Color = "0xffffffff";
    icon->textureItem.target = &redItem;
    icon->Scaling = true;

    const auto placed = [](model::Widget& w, float x, float y, float size) {
        w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.X.Pos = x;
        w.Placement.X.Size = size;
        w.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.Y.Pos = y;
        w.Placement.Y.Size = size;
    };
    // The panel's nine-slice covers everything; the icon sits in its top-left
    // quarter and the text fills it whole.
    auto iconWidget = std::make_unique<model::Widget>();
    placed(*iconWidget, 0.0f, 0.0f, 200.0f);
    iconWidget->BackLayer.target = icon.get();
    auto label = std::make_unique<model::WidgetTextView>();
    placed(*label, 0.0f, 0.0f, 400.0f);
    auto panel = std::make_unique<model::Widget>();
    placed(*panel, 100.0f, 100.0f, 400.0f);
    panel->BackLayer.target = nine.get();
    panel->Children.push_back(model::Ref<model::Widget>{.target = iconWidget.get(), .href = {}});
    panel->Children.push_back(model::Ref<model::Widget>{.target = label.get(), .href = {}});

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = panel.get(), .href = {}});

    // Green glyphs, so they are told apart from the red icon and the blue panel.
    render::TextContext ctx;
    ctx.runtimeFormat = [&label](const model::Widget& w) -> std::optional<QString> {
        if (&w != label.get())
            return std::nullopt;
        return QStringLiteral(R"(<html fontsize="120" color="0xff00ff00">)"
                              R"(<r name="value"/></html>)");
    };
    ctx.runtimeValue = [&label](const model::Widget& w,
                                QStringView name) -> std::optional<QString> {
        if (&w != label.get() || name != u"value")
            return std::nullopt;
        return QStringLiteral("WWW");
    };
    renderer.setTextContext(ctx);

    const QImage img = renderer.render(render::layoutWidget(form, 600.0f, 600.0f), QSize(256, 256));
    QVERIFY(!img.isNull());
    int red = 0;
    int green = 0;
    int blue = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.red() > 200 && c.green() < 60 && c.blue() < 60)
                ++red;
            if (c.green() > 200 && c.red() < 60 && c.blue() < 60)
                ++green;
            if (c.blue() > 200 && c.red() < 60 && c.green() < 60)
                ++blue;
        }
    QVERIFY2(blue > 0, "the parent's nine-slice is missing entirely");
    QVERIFY2(red > 0, "the child's icon is under its parent's nine-slice");
    QVERIFY2(green > 0, "the child's text is under its parent's nine-slice");
}

// The headless renderer is what --screenshot and AOUI_OFFSCREEN_SHOT go
// through, and neither of them is a run: an addon whose root form starts hidden
// must still produce a picture, or the screenshot of half the corpus would come
// back empty. Honouring visibility is something the caller asks for.
void TestOffscreen::hiddenWidgetsVanishOnlyWhenAsked() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xffff8000"; // orange, as the clip case uses

    auto panel = std::make_unique<model::WidgetPanel>();
    panel->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.X.Pos = 100;
    panel->Placement.X.Size = 200;
    panel->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.Y.Pos = 100;
    panel->Placement.Y.Size = 200;
    panel->BackLayer.target = layer.get();
    panel->Visible = false;

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = panel.get(), .href = {}});

    const auto orange = [](const QColor& c) {
        return c.red() > 150 && c.green() > 40 && c.green() < 130 && c.blue() < 110;
    };
    const auto orangePixels = [&orange](const QImage& img) {
        int count = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (orange(img.pixelColor(x, y)))
                    ++count;
        return count;
    };

    const QImage byDefault = renderer.render(render::layoutWidget(form, 1000.0f, 800.0f, {}),
                                             QSize(256, 256));
    QVERIFY(!byDefault.isNull());
    QVERIFY2(orangePixels(byDefault) > 0, "the default render dropped a hidden widget");

    render::LayoutOptions honour;
    honour.visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour;
    const QImage asTheGameDoes =
        renderer.render(render::layoutWidget(form, 1000.0f, 800.0f, honour), QSize(256, 256));
    QVERIFY(!asTheGameDoes.isNull());
    QCOMPARE(orangePixels(asTheGameDoes), 0);
}

// Clipping is computed in the layout and applied by cutting the quad, and the
// only proof that reaches all the way is pixels: a fill whose widget hangs out
// of a clipping parent must not colour anything past the parent's edge.
void TestOffscreen::aClippedFillStopsAtItsWindow() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xffcc5533"; // the same opaque orange the case above uses
    auto child = std::make_unique<model::Widget>();
    child->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.X.Pos = 0.0f;
    child->Placement.X.Size = 1000.0f; // as wide as the whole canvas
    child->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.Y.Pos = 0.0f;
    child->Placement.Y.Size = 800.0f;
    child->BackLayer.target = layer.get();

    auto panel = std::make_unique<model::Widget>();
    panel->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.X.Pos = 0.0f;
    panel->Placement.X.Size = 500.0f; // ...but the parent shows only the left half
    panel->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    panel->clipContent = true;
    panel->Children.push_back(model::Ref<model::Widget>{.target = child.get(), .href = {}});

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = panel.get(), .href = {}});

    const auto orange = [](const QColor& c) {
        return c.red() > 150 && c.green() > 40 && c.green() < 130 && c.blue() < 110;
    };
    render::LayoutOptions opt;
    opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
    const QImage clipped = renderer.render(render::layoutWidget(form, 1000.0f, 800.0f, opt),
                                           QSize(256, 256));
    QVERIFY(!clipped.isNull());

    // The capture is fit-to-content, so instead of guessing pixel columns the
    // case compares the two policies: unclipped paints strictly more.
    const QImage whole = renderer.render(render::layoutWidget(form, 1000.0f, 800.0f, {}),
                                         QSize(256, 256));
    QVERIFY(!whole.isNull());
    const auto orangePixels = [&orange](const QImage& img) {
        int count = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (orange(img.pixelColor(x, y)))
                    ++count;
        return count;
    };
    const int cut = orangePixels(clipped);
    const int full = orangePixels(whole);
    QVERIFY2(cut > 0, "the visible half of the clipped fill is missing entirely");
    QVERIFY2(cut < full / 2 + full / 10,
             "the clipped fill still covers about as much as the unclipped one");
}

// A DXT1-textured layer draws with its real texels: a solid red 16x16 texture
// on a widget shows up red in the capture (the textured pipeline + decode +
// upload path, not the colored-quad fallback).
void TestOffscreen::rendersTexturedLayer() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured()); // the test qrc ships the tex/tiled shaders

    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path dir = io::toPath(tmp.path());
    writeSolidDxt1Bin(dir / "red.bin", 16, 16, 0xF800); // pure red in 5-6-5

    model::UITexture tex;
    tex.directory = dir;
    tex.binaryFile = "red.bin";
    tex.type = "DXT1";
    tex.width = 16;
    tex.height = 16;
    tex.realWidth = 16;
    tex.realHeight = 16;
    model::UISingleTexture item;
    item.singleTexture.target = &tex;
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xffffffff";
    layer->textureItem.target = &item;
    layer->Scaling = true; // stretch across the widget so the fill dominates

    auto child = std::make_unique<model::Widget>();
    child->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.X.Pos = 100.0f;
    child->Placement.X.Size = 400.0f;
    child->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.Y.Pos = 100.0f;
    child->Placement.Y.Size = 400.0f;
    child->BackLayer.target = layer.get();

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = child.get(), .href = {}});

    const render::Layout lay = render::layoutWidget(form, 600.0f, 600.0f);
    const QImage img = renderer.render(lay, QSize(256, 256));
    QVERIFY(!img.isNull());

    bool foundRed = false;
    for (int y = 0; y < img.height() && !foundRed; y += 2)
        for (int x = 0; x < img.width() && !foundRed; x += 2) {
            const QColor c = img.pixelColor(x, y);
            if (c.red() > 200 && c.green() < 60 && c.blue() < 60)
                foundRed = true;
        }
    QVERIFY2(foundRed, "the DXT1-decoded red texture fill is missing from the capture");
}

// The offscreen QRhi renderer produces a correct image: the backdrop and a
// child widget's coloured BackLayer both show up at the expected pixels.
// Skips (rather than fails) where no QRhi backend/context is available -- e.g.
// plain offscreen QPA without a display; run under Xvfb (or anywhere Vulkan /
// surfaceless-EGL exists) to actually exercise it.
void TestOffscreen::rendersLayoutToImage() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xffcc5533"; // opaque orange (r=204 g=85 b=51)
    auto child = std::make_unique<model::Widget>();
    child->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.X.Pos = 100.0f;
    child->Placement.X.Size = 300.0f;
    child->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    child->Placement.Y.Pos = 100.0f;
    child->Placement.Y.Size = 220.0f;
    child->BackLayer.target = layer.get();

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = child.get(), .href = {}});

    const render::Layout lay = render::layoutWidget(form, 1000.0f, 800.0f);
    const QImage img = renderer.render(lay, QSize(256, 256));

    QVERIFY(!img.isNull());
    QCOMPARE(img.size(), QSize(256, 256));

    // Scan for the orange fill and the cornflower backdrop.
    bool foundOrange = false, foundBackdrop = false;
    for (int y = 0; y < img.height(); y += 3) {
        for (int x = 0; x < img.width(); x += 3) {
            const QColor c = img.pixelColor(x, y);
            if (c.red() > 150 && c.green() > 40 && c.green() < 130 && c.blue() < 110)
                foundOrange = true;
            if (c.blue() > 180 && c.green() > 110 && c.red() < 160)
                foundBackdrop = true;
        }
    }
    QVERIFY2(foundOrange, "child's orange BackLayer fill not found in the rendered image");
    QVERIFY2(foundBackdrop, "cornflower backdrop not found in the rendered image");
}

// An empty panel has nothing of its own to draw: the editor outlines it so it
// can be seen, the game shows nothing there. With the wireframe hidden the
// picture is the backdrop and the surround and not one pixel more.
void TestOffscreen::theWireframeIsDrawnOnlyWhenAsked() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    auto panel = std::make_unique<model::Widget>(); // no layer at all
    panel->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.X.Pos = 100.0f;
    panel->Placement.X.Size = 300.0f;
    panel->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.Y.Pos = 100.0f;
    panel->Placement.Y.Size = 220.0f;

    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = panel.get(), .href = {}});

    const render::Layout lay = render::layoutWidget(form, 1000.0f, 800.0f);
    // Pixels that are neither the canvas nor what is outside it.
    const auto strangers = [](const QImage& img) {
        int count = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c != render::kBackdropColor && c != render::kClearColor)
                    ++count;
            }
        return count;
    };

    const QImage outlined = renderer.render(lay, QSize(256, 256), render::Wireframe::Shown);
    QVERIFY(!outlined.isNull());
    QVERIFY2(strangers(outlined) > 0, "the wireframe is missing from an editor capture");

    const QImage bare = renderer.render(lay, QSize(256, 256), render::Wireframe::Hidden);
    QVERIFY(!bare.isNull());
    QCOMPARE(strangers(bare), 0);
}

// SetTextScale / PlayTextScaleEffect in pixels: a TextView's centred glyphs,
// twice the size about the same centre -- and gone at zero. A dark backdrop
// frames the capture (fit-to-content) identically in every render, so the
// three pictures compare pixel for pixel.
void TestOffscreen::aScaledTextGrowsAboutItsCentre() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured());

    const auto placed = [](model::Widget& w, float x, float y, float width, float height) {
        w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.X.Pos = x;
        w.Placement.X.Size = width;
        w.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.Y.Pos = y;
        w.Placement.Y.Size = height;
    };
    model::WidgetLayerSimpleTexture dark;
    dark.Color = "0xff202020";
    model::Widget backdrop;
    placed(backdrop, 0.0F, 0.0F, 600.0F, 600.0F);
    backdrop.BackLayer.target = &dark;
    model::WidgetTextView label;
    placed(label, 200.0F, 250.0F, 200.0F, 100.0F);
    backdrop.Children.push_back(model::Ref<model::Widget>{.target = &label, .href = {}});
    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = &backdrop, .href = {}});

    // Strictly centred, as the card requires of scaled text.
    render::TextContext ctx;
    ctx.runtimeFormat = [&label](const model::Widget& w) -> std::optional<QString> {
        if (&w != &label)
            return std::nullopt;
        return QStringLiteral(R"(<html fontsize="30" alignx="center" aligny="middle" )"
                              R"(color="0xff00ff00"><r name="value"/></html>)");
    };
    ctx.runtimeValue = [&label](const model::Widget& w,
                                QStringView name) -> std::optional<QString> {
        if (&w != &label || name != u"value")
            return std::nullopt;
        return QStringLiteral("WW");
    };
    renderer.setTextContext(ctx);

    struct Glyphs {
        int count = 0;
        int left = 0;
        int right = -1;
        int top = 0;
        int bottom = -1;
    };
    const auto glyphsAt = [&renderer, &form](float scale) {
        const render::LayoutOptions opt{
            .run = {.textScale = [scale](const model::Widget&) { return scale; }}};
        const QImage img =
            renderer.render(render::layoutWidget(form, 600.0F, 600.0F, opt), QSize(300, 300));
        Glyphs g{.left = img.width(), .top = img.height()};
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c.green() > 150 && c.red() < 100 && c.blue() < 100) {
                    ++g.count;
                    g.left = std::min(g.left, x);
                    g.right = std::max(g.right, x);
                    g.top = std::min(g.top, y);
                    g.bottom = std::max(g.bottom, y);
                }
            }
        return g;
    };

    const Glyphs plain = glyphsAt(1.0F);
    const Glyphs twice = glyphsAt(2.0F);
    QVERIFY2(plain.count > 0, "the unscaled text is missing entirely");
    const int plainWidth = plain.right - plain.left + 1;
    const int twiceWidth = twice.right - twice.left + 1;
    const int plainHeight = plain.bottom - plain.top + 1;
    const int twiceHeight = twice.bottom - twice.top + 1;
    // Twice the size, give or take the blur the card warns about...
    QVERIFY2(std::abs(twiceWidth - 2 * plainWidth) <= 4,
             qPrintable(QStringLiteral("%1 -> %2").arg(plainWidth).arg(twiceWidth)));
    QVERIFY2(std::abs(twiceHeight - 2 * plainHeight) <= 4,
             qPrintable(QStringLiteral("%1 -> %2").arg(plainHeight).arg(twiceHeight)));
    // ...about the same centre (doubled, to stay in whole pixels).
    QCOMPARE_LE(std::abs((twice.left + twice.right) - (plain.left + plain.right)), 2);
    QCOMPARE_LE(std::abs((twice.top + twice.bottom) - (plain.top + plain.bottom)), 2);
    QCOMPARE_GT(twice.count, 2 * plain.count);
    // And a scale of zero leaves nothing to see.
    QCOMPARE(glyphsAt(0.0F).count, 0);
}

// Rotate / PlayRotationEffect in pixels: "вращаются текстуры BackLayer и
// FrontLayer относительно центра виджета против часовой стрелки", cut to the
// widget unless it says clipContent = false; its children stay upright. The
// texture is red on top and blue below, so a quarter turn counter-clockwise
// puts red on the LEFT -- a clockwise turn would put it on the right.
void TestOffscreen::aTurnedTextureTurnsAboutTheWidgetCentre() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured());

    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path dir = io::toPath(tmp.path());
    // 16x16 is four block rows: the top two red, the bottom two blue.
    writeDxt1Bin(dir / "halves.bin", 16, 16,
                 [](int, int blockY) { return blockY < 2 ? std::uint16_t{0xF800} : std::uint16_t{0x001F}; });
    model::UITexture tex;
    tex.directory = dir;
    tex.binaryFile = "halves.bin";
    tex.type = "DXT1";
    tex.width = 16;
    tex.height = 16;
    tex.realWidth = 16;
    tex.realHeight = 16;
    model::UISingleTexture item;
    item.singleTexture.target = &tex;
    model::WidgetLayerSimpleTexture halves;
    halves.Color = "0xffffffff";
    halves.textureItem.target = &item;
    halves.Scaling = true;
    model::WidgetLayerSimpleTexture dark;
    dark.Color = "0xff202020";
    model::WidgetLayerSimpleTexture green;
    green.Color = "0xff00ff00";

    const auto placed = [](model::Widget& w, float x, float y, float size) {
        w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.X.Pos = x;
        w.Placement.X.Size = size;
        w.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.Y.Pos = y;
        w.Placement.Y.Size = size;
    };
    // A 200-unit square in the middle of a 600-unit backdrop; the capture is
    // 300 px, so the square spans pixels 100..200 and its centre is (150,150).
    model::Widget backdrop;
    placed(backdrop, 0.0F, 0.0F, 600.0F);
    backdrop.BackLayer.target = &dark;
    model::Widget turned;
    placed(turned, 200.0F, 200.0F, 200.0F);
    turned.BackLayer.target = &halves;
    // A child in the turned widget's top-left corner: children do not turn.
    model::Widget child;
    placed(child, 0.0F, 0.0F, 50.0F);
    child.BackLayer.target = &green;
    turned.Children.push_back(model::Ref<model::Widget>{.target = &child, .href = {}});
    backdrop.Children.push_back(model::Ref<model::Widget>{.target = &turned, .href = {}});
    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = &backdrop, .href = {}});

    const auto renderAt = [&](std::optional<float> angle) {
        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        if (angle.has_value())
            opt.run.turn = [&turned, a = *angle](const model::Widget& w) {
                return render::Turn{.radians = &w == &turned ? a : 0.0F};
            };
        return renderer.render(render::layoutWidget(form, 600.0F, 600.0F, opt), QSize(300, 300));
    };
    const auto red = [](const QColor& c) { return c.red() > 180 && c.green() < 70 && c.blue() < 70; };
    const auto blue = [](const QColor& c) { return c.blue() > 180 && c.red() < 70 && c.green() < 70; };
    const auto isDark = [](const QColor& c) {
        return c.red() < 60 && c.green() < 60 && c.blue() < 60;
    };
    const auto isGreen = [](const QColor& c) {
        return c.green() > 180 && c.red() < 70 && c.blue() < 70;
    };

    const QImage upright = renderAt(std::nullopt);
    QVERIFY(!upright.isNull());
    QVERIFY(red(upright.pixelColor(150, 130)));
    QVERIFY(blue(upright.pixelColor(150, 170)));
    // A turn of zero is the upright picture, pixel for pixel.
    QCOMPARE(renderAt(0.0F), upright);

    // A quarter turn counter-clockwise: the top half is now on the left.
    const QImage quarter = renderAt(std::numbers::pi_v<float> / 2.0F);
    QVERIFY2(red(quarter.pixelColor(130, 150)), "red is not on the left after a CCW quarter turn");
    QVERIFY2(blue(quarter.pixelColor(170, 150)), "blue is not on the right after a CCW quarter turn");
    // The child did not turn with it: still green in the top-left corner.
    QVERIFY(isGreen(quarter.pixelColor(106, 106)));

    // An eighth of a turn: the square stands on a corner. Its own box's
    // corner is empty now, and the tip poking out past the box's right edge is
    // cut away -- the widget clips by default.
    const QImage eighth = renderAt(std::numbers::pi_v<float> / 4.0F);
    QVERIFY(isDark(eighth.pixelColor(197, 197)));
    QVERIFY(isDark(eighth.pixelColor(210, 150)));
    // ...unless it says clipContent = false, and then the tip shows.
    turned.clipContent = false;
    const QImage uncut = renderAt(std::numbers::pi_v<float> / 4.0F);
    QVERIFY(!isDark(uncut.pixelColor(210, 150)));
    QVERIFY(isDark(uncut.pixelColor(197, 197))); // the corner is still empty
}

// RotateWithChildren in pixels: half a turn of the subtree about the root's
// centre carries a child from the top-left corner to the bottom-right one. The
// card warns that the widget «(да и у дочерних)» must drop clipContent, and the
// last half shows why: left clipping, the carried child is cut to the box it
// had, which it has left.
void TestOffscreen::aSubtreeTurnCarriesTheChildAboutTheRootsCentre() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");

    model::WidgetLayerSimpleTexture dark;
    dark.Color = "0xff202020";
    model::WidgetLayerSimpleTexture plate;
    plate.Color = "0xff2020a0";
    model::WidgetLayerSimpleTexture green;
    green.Color = "0xff00ff00";
    const auto placed = [](model::Widget& w, float x, float y, float size) {
        w.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.X.Pos = x;
        w.Placement.X.Size = size;
        w.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        w.Placement.Y.Pos = y;
        w.Placement.Y.Size = size;
    };
    // The 600-unit scene in a 300 px capture: the root spans pixels 100..200,
    // centre (150, 150); the child its top-left 25 px.
    model::Widget backdrop;
    placed(backdrop, 0.0F, 0.0F, 600.0F);
    backdrop.BackLayer.target = &dark;
    model::Widget root;
    placed(root, 200.0F, 200.0F, 200.0F);
    root.BackLayer.target = &plate;
    root.clipContent = false;
    model::Widget child;
    placed(child, 0.0F, 0.0F, 50.0F);
    child.BackLayer.target = &green;
    child.clipContent = false;
    root.Children.push_back(model::Ref<model::Widget>{.target = &child, .href = {}});
    backdrop.Children.push_back(model::Ref<model::Widget>{.target = &root, .href = {}});
    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = &backdrop, .href = {}});

    const auto draw = [&] {
        render::LayoutOptions opt;
        opt.clipPolicy = render::LayoutOptions::ClipPolicy::Declared;
        opt.run.turn = [&root](const model::Widget& w) {
            return &w == &root ? render::Turn{.radians = std::numbers::pi_v<float>,
                                              .reach = render::TurnReach::Subtree}
                               : render::Turn{};
        };
        return renderer.render(render::layoutWidget(form, 600.0F, 600.0F, opt), QSize(300, 300));
    };
    const auto isGreen = [](const QColor& c) {
        return c.green() > 180 && c.red() < 70 && c.blue() < 70;
    };
    const auto isPlate = [](const QColor& c) {
        return c.blue() > 120 && c.red() < 70 && c.green() < 70;
    };

    const QImage turned = draw();
    QVERIFY(!turned.isNull());
    QVERIFY2(isGreen(turned.pixelColor(187, 187)), "the child was not carried to the far corner");
    QVERIFY(isPlate(turned.pixelColor(112, 112)));

    child.clipContent.reset(); // the documented default: it clips
    const QImage cut = draw();
    QVERIFY(isPlate(cut.pixelColor(187, 187)));
    QVERIFY(isPlate(cut.pixelColor(112, 112)));
}

// <rs class> spans in pixels: "WW" in a red span, then "WW" in a blue one.
// The first span used to style the whole widget, which drew all four red.
void TestOffscreen::eachSpanIsDrawnInItsOwnStyle() {
    render::OffscreenRenderer renderer;
    if (!renderer.valid())
        QSKIP("no usable QRhi backend (a GL context needs a display on this host)");
    QVERIFY(renderer.textured());

    model::WidgetLayerSimpleTexture dark;
    dark.Color = "0xff202020";
    model::Widget backdrop;
    backdrop.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    backdrop.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    backdrop.BackLayer.target = &dark;
    model::WidgetTextView label;
    label.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    label.Placement.X.Pos = 50.0F;
    label.Placement.X.Size = 500.0F;
    label.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    label.Placement.Y.Pos = 250.0F;
    label.Placement.Y.Size = 100.0F;
    backdrop.Children.push_back(model::Ref<model::Widget>{.target = &label, .href = {}});
    model::Widget form;
    form.Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    form.Children.push_back(model::Ref<model::Widget>{.target = &backdrop, .href = {}});

    model::WidgetCss css;
    model::WidgetCssSelector red;
    red.Name = "red";
    red.Items.push_back({.Key = "color", .Value = "0xffff0000"});
    css.Selectors.push_back(red);
    model::WidgetCssSelector blue;
    blue.Name = "blue";
    blue.Items.push_back({.Key = "color", .Value = "0xff0000ff"});
    css.Selectors.push_back(blue);
    render::TextContext ctx;
    ctx.styles = render::buildStyleSheet({&css});
    ctx.runtimeFormat = [&label](const model::Widget& w) -> std::optional<QString> {
        if (&w != &label)
            return std::nullopt;
        return QStringLiteral(R"(<html fontsize="40" alignx="center" aligny="middle">)"
                              R"(<rs class="red">WW</rs><rs class="blue">WW</rs></html>)");
    };
    renderer.setTextContext(ctx);

    const QImage img =
        renderer.render(render::layoutWidget(form, 600.0F, 600.0F), QSize(300, 300));
    QVERIFY(!img.isNull());
    int redCount = 0;
    int blueCount = 0;
    int redRight = -1;
    int blueLeft = img.width();
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.red() > 180 && c.green() < 70 && c.blue() < 70) {
                ++redCount;
                redRight = std::max(redRight, x);
            }
            if (c.blue() > 180 && c.red() < 70 && c.green() < 70) {
                ++blueCount;
                blueLeft = std::min(blueLeft, x);
            }
        }
    QVERIFY2(redCount > 0, "the red span is missing");
    QVERIFY2(blueCount > 0, "the blue span was drawn in the first span's colour");
    QVERIFY2(redRight < blueLeft, "the spans are not in the text's order");
    // Two glyphs each in one font: about the same amount of ink.
    QVERIFY(redCount * 2 > blueCount && blueCount * 2 > redCount);
}

} // namespace

QTEST_MAIN(TestOffscreen)
#include "test_offscreen.moc"
