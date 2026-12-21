#include "app/demo_scenes.h"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <zconf.h>

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QStringConverter>
#include <zlib.h>

#include "base/fs_util.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/blend_effect.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_types.h"

namespace aoui::app {

namespace fs = std::filesystem;

// Build a small demo addon (a Form with coloured child panels) on disk so the
// renderer has something to show. Returns the descriptor path, or why the
// addon is not there whole.
std::expected<fs::path, QString> buildDemoAddon(const fs::path& root) {
    using namespace aoui::model;
    const fs::path widgets = root / "Widgets";
    const fs::path layers = widgets / "Layers";

    const auto layer = [&](const char* file, const char* color) {
        auto l = std::make_unique<WidgetLayerSimpleTexture>();
        l->file = file;
        l->directory = layers;
        l->Color = color;
        return l;
    };
    const auto panel = [&](const char* file, float x, float y, float w, float h, WidgetAlign ax) {
        auto p = std::make_unique<WidgetPanel>();
        p->file = file;
        p->directory = widgets;
        p->Placement.X.Align = ax;
        p->Placement.X.Pos = x;
        p->Placement.X.HighPos = x;
        p->Placement.X.Size = w;
        p->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
        p->Placement.Y.Pos = y;
        p->Placement.Y.Size = h;
        return p;
    };

    const auto backL = layer("back.(WidgetLayerSimpleTexture).xdb", "0x80202850");
    const auto aL = layer("a.(WidgetLayerSimpleTexture).xdb", "0xffcc5533");
    const auto bL = layer("b.(WidgetLayerSimpleTexture).xdb", "0xff3388cc");
    const auto cL = layer("c.(WidgetLayerSimpleTexture).xdb", "0xfff0c040");

    auto form = std::make_unique<WidgetForm>();
    form->file = "MainForm.(WidgetForm).xdb";
    form->directory = widgets;
    form->Name = "Demo";
    form->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_BOTH;
    form->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_BOTH;
    // The flags a MainForm must set so its children render and stay clickable
    // (a full-screen, opaque-to-input surface that passes clicks to its widgets).
    form->Visible = true;
    form->Enabled = true;
    form->TransparentInput = false;
    form->PickChildrenOnly = true;
    form->BackLayer.target = backL.get();

    auto a = panel("PanelA.(WidgetPanel).xdb", 60, 60, 420, 320, WidgetAlign::WIDGET_ALIGN_LOW);
    a->BackLayer.target = aL.get();
    auto b = panel("PanelB.(WidgetPanel).xdb", 60, 60, 420, 320, WidgetAlign::WIDGET_ALIGN_HIGH);
    b->BackLayer.target = bL.get();
    auto c = panel("PanelC.(WidgetPanel).xdb", 30, 30, 180, 90, WidgetAlign::WIDGET_ALIGN_LOW);
    c->BackLayer.target = cL.get();
    a->Children.push_back(Ref<Widget>{.target = c.get(), .href = {}});

    // A button, so the tree has an interactive widget and the inspector shows a
    // Variants row. One (empty) Variant keeps the validator quiet.
    auto button = std::make_unique<WidgetButton>();
    button->file = "DemoButton.(WidgetButton).xdb";
    button->directory = widgets;
    button->Name = "DemoButton";
    button->Visible = true;
    button->Enabled = true;
    button->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    button->Placement.X.Pos = 30;
    button->Placement.X.Size = 160;
    button->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_HIGH;
    button->Placement.Y.HighPos = 20;
    button->Placement.Y.Size = 48;
    button->Variants.push_back({});
    a->Children.push_back(Ref<Widget>{.target = button.get(), .href = {}});

    form->Children.push_back(Ref<Widget>{.target = a.get(), .href = {}});
    form->Children.push_back(Ref<Widget>{.target = b.get(), .href = {}});

    auto addon = std::make_unique<UIAddon>();
    addon->file = "AddonDesc.(UIAddon).xdb";
    addon->directory = root;
    addon->Name = "Demo";
    addon->Form.target = form.get();

    // A script with a cp1251 (game-ANSI) Cyrillic comment, so the Scripts dock
    // has something to show and exercises the encoding auto-detect + UTF-8 /
    // Windows-1251 toolbar switch. Written as raw cp1251 bytes on purpose.
    const fs::path scripts = root / "Scripts";
    std::error_code ec;
    fs::create_directories(scripts, ec);
    static constexpr std::string_view kDemoLua =
        "-------------------\nlocal indSmesh=0 -- \xe0""\xed""\xe8""\xec""\xe0""\xf6""\xe8""\xff"
        " \xef""\xee"" \xea""\xf0""\xf3""\xe3""\xf3"" 0 -\xe2""\xe2""\xe5""\xf0""\xf5"" 1 "
        "\xe2""\xed""\xe8""\xe7""\nlocal TargetSmesh=30 -- \xed""\xe0"" \xf1""\xea""\xee""\xeb"
        "\xfc""\xea""\xee"" \xe1""\xf3""\xe4""\xe5""\xf2"" \xef""\xf0""\xee""\xe8""\xf1""\xf5"
        "\xee""\xe4""\xe8""\xf2""\xfc"" \xf1""\xec""\xe5""\xf9""\xe5""\xed""\xe8""\xe5""\nlocal "
        "TimeS=500 -- \xe2""\xf0""\xe5""\xec""\xff"" \xe0""\xed""\xe8""\xec""\xe0""\xf6""\xe8"
        "\xe8"" \xe2"" \xec""\xf1""\nlocal TipTarget=1 -- \xf2""\xe8""\xef"" \xf1""\xf2""\xf0"
        "\xe5""\xeb""\xea""\xe8""\n-------------------\nfunction OnInitialize() end\n"
        "function OnDeinitialize() end\n";
    QString scriptError;
    if (!aoui::io::writeBytes(aoui::io::toQString(scripts / "Demo.lua"), kDemoLua, scriptError))
        return std::unexpected(scriptError);
    TextRef script;
    script.directory = scripts;
    script.file = "Demo.lua";
    addon->ScriptFileRefs.push_back(script);

    aoui::io::Project project{root};
    if (const aoui::io::SaveResult saved =
            project.saveTree(*addon, aoui::io::SaveScope::Everything);
        !saved.ok())
        return std::unexpected(
            QStringLiteral("cannot write %1").arg(QString::fromStdString(saved.firstError)));
    return addon->fullPath();
}

namespace {

// ---- textured demo (in-memory; writes a real DXT1 .bin to disk) ------------

std::uint16_t rgb565(int r, int g, int b) {
    const unsigned r5 = static_cast<unsigned>(r) >> 3u;
    const unsigned g6 = static_cast<unsigned>(g) >> 2u;
    const unsigned b5 = static_cast<unsigned>(b) >> 3u;
    return static_cast<std::uint16_t>((r5 << 11u) | (g6 << 5u) | b5);
}

QByteArray rawDeflate(const QByteArray& in) {
    z_stream s{};
    if (deflateInit2(&s, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    // zlib types next_in as non-const but never modifies the input; the
    // const_cast is the standard, safe way to feed it a read-only buffer (ES.50,
    // см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-type-const-cast)
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
    s.avail_in = static_cast<uInt>(in.size());
    QByteArray out;
    constexpr std::size_t kChunk = 4096;
    std::array<char, kChunk> buf{};
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        // byte aliasing: zlib speaks in unsigned bytes over the same storage
        // (см. docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        s.next_out = reinterpret_cast<Bytef*>(buf.data());
        s.avail_out = static_cast<uInt>(buf.size());
        ret = deflate(&s, Z_FINISH);
        out.append(buf.data(), static_cast<qsizetype>(buf.size() - s.avail_out));
    }
    deflateEnd(&s);
    return out;
}

// T.10: a block's colour by its (column, row), as the RGB565 word DXT1 stores.
template <typename F>
concept BlockColor = std::is_invocable_r_v<std::uint16_t, F&, int, int>;

static_assert(BlockColor<std::uint16_t (*)(int, int)>);
static_assert(!BlockColor<std::uint16_t (*)(int)>, "a block has a column AND a row");
static_assert(!BlockColor<int>, "a colour is not a function of nothing");

// Write a DXT1 texture (per-4x4-block solid colors from `blockColor`) in the
// Allods .bin container: 2-byte zlib header + raw deflate of
// [8-byte mip header + DXT1 blocks].
template <BlockColor ColorFn>
void writeDxtBin(const fs::path& path, int w, int h, ColorFn blockColor) {
    QByteArray dxt;
    for (int by = 0; by < (h + 3) / 4; ++by) {
        for (int bx = 0; bx < (w + 3) / 4; ++bx) {
            const std::uint16_t col = blockColor(bx, by);
            const std::array<char, 8> block = {
                static_cast<char>(col & 0xffu), static_cast<char>(col >> 8u),
                static_cast<char>(col & 0xffu), static_cast<char>(col >> 8u),
                0, 0, 0, 0};
            dxt.append(block.data(), static_cast<qsizetype>(block.size()));
        }
    }
    QByteArray uncompressed(8, '\0');
    uncompressed.append(dxt);
    QByteArray file("\x78\x9C", 2);
    file.append(rawDeflate(uncompressed));
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (QFile f(aoui::io::toQString(path)); f.open(QIODevice::WriteOnly))
        f.write(file);
}

// Write a UTF-16LE text file with a BOM (the game's .txt format).
void writeUtf16(const fs::path& path, const QString& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    QFile f(aoui::io::toQString(path));
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write("\xff\xfe", 2); // UTF-16LE BOM
    QStringEncoder enc(QStringConverter::Utf16LE);
    f.write(enc(text));
}

} // namespace

aoui::model::XdbObject*
buildTexturedScene(const fs::path& dir, std::vector<std::unique_ptr<aoui::model::XdbObject>>& keep) {
    using namespace aoui::model;
    const fs::path widgets = dir / "Widgets";
    const fs::path layers = widgets / "Layers";
    const fs::path texts = widgets / "Texts";
    // Owned from the moment it is made: the scene hands out raw pointers into
    // `keep`, never a `new` that an exception could leave with nobody.
    const auto keepOf = [&]<std::derived_from<XdbObject> T>(std::unique_ptr<T> p) -> T* {
        T* const raw = p.get();
        keep.emplace_back(std::move(p));
        return raw;
    };

    const auto checker = [](int bx, int by) {
        return (bx + by) % 2 != 0 ? rgb565(40, 180, 170) : rgb565(230, 150, 40);
    };
    const auto frame = [](int bx, int by) {
        const bool edge = bx < 4 || by < 4 || bx >= 12 || by >= 12; // 16px border on 64px
        return edge ? rgb565(235, 170, 60) : rgb565(70, 200, 90);
    };
    // 64x64 atlas: four 32x32 quadrants in distinct colors. The animated layer's
    // four frames each sample one quadrant, so it cycles TL->TR->BR->BL.
    const auto atlas = [](int bx, int by) {
        const bool right = bx >= 8, bottom = by >= 8; // 32px split = block 8
        if (!right && !bottom) return rgb565(220, 50, 50);  // TL red
        if (right && !bottom)  return rgb565(235, 215, 50); // TR yellow
        if (right && bottom)   return rgb565(50, 200, 210); // BR cyan
        return rgb565(150, 70, 200);                        // BL purple
    };
    writeDxtBin(layers / "checker.bin", 64, 64, checker);
    writeDxtBin(layers / "frame.bin", 64, 64, frame);
    writeDxtBin(layers / "anim.bin", 64, 64, atlas);

    const auto makeTexture = [&](const char* bin) {
        auto* t = keepOf(std::make_unique<UITexture>());
        t->directory = layers;
        t->binaryFile = bin;
        t->type = "DXT1";
        t->width = 64;
        t->height = 64;
        t->realWidth = 64;
        t->realHeight = 64;
        auto* it = keepOf(std::make_unique<UISingleTexture>());
        it->singleTexture.target = t;
        return it;
    };

    auto* texLayer = keepOf(std::make_unique<WidgetLayerSimpleTexture>());
    texLayer->Color = "0xffffffff";
    texLayer->textureItem.target = makeTexture("checker.bin");

    auto* tiledLayer = keepOf(std::make_unique<WidgetLayerTiledTexture>());
    tiledLayer->Color = "0xffffffff";
    tiledLayer->textureItem.target = makeTexture("frame.bin");
    tiledLayer->Layout.LeftX = 16;
    tiledLayer->Layout.TopY = 16;
    tiledLayer->Layout.RightX = 16;
    tiledLayer->Layout.BottomY = 16;

    // Animated layer: one shared atlas, four frames each a 32x32 sub-rect.
    auto* atlasTex = keepOf(std::make_unique<UITexture>());
    atlasTex->directory = layers;
    atlasTex->binaryFile = "anim.bin";
    atlasTex->type = "DXT1";
    atlasTex->width = 64;
    atlasTex->height = 64;
    atlasTex->realWidth = 64;
    atlasTex->realHeight = 64;
    auto* animLayer = keepOf(std::make_unique<WidgetLayerAnimatedTexture>());
    animLayer->Color = "0xffffffff";
    animLayer->delayMs = 150;
    animLayer->repeatForever = true;
    // TL, TR, BR, BL
    const std::array<std::array<int, 2>, 4> quad = {{{0, 0}, {32, 0}, {32, 32}, {0, 32}}};
    for (const auto& [offsetX, offsetY] : quad) {
        auto* item = keepOf(std::make_unique<UISingleTexture>());
        item->singleTexture.target = atlasTex;
        TextureFrame fr;
        fr.textureItem.target = item;
        FrameRect rc;
        rc.offsetX = offsetX;
        rc.offsetY = offsetY;
        rc.sizeX = 32;
        rc.sizeY = 32;
        fr.rects.push_back(rc);
        animLayer->frames.push_back(fr);
    }

    auto* formLayer = keepOf(std::make_unique<WidgetLayerSimpleTexture>());
    formLayer->Color = "0xff204880";

    auto* panel = keepOf(std::make_unique<WidgetPanel>());
    panel->Name = "Textured";
    panel->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.X.Pos = 80;
    panel->Placement.X.Size = 360;
    panel->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    panel->Placement.Y.Pos = 80;
    panel->Placement.Y.Size = 360;
    panel->BackLayer.target = texLayer;

    auto* btnLayer = keepOf(std::make_unique<WidgetLayerSimpleTexture>());
    btnLayer->Color = "0xffd0a030";
    auto* button = keepOf(std::make_unique<WidgetButton>());
    button->Name = "Button";
    button->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    button->Placement.X.Pos = 80;
    button->Placement.X.Size = 220;
    button->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    button->Placement.Y.Pos = 480;
    button->Placement.Y.Size = 70;
    writeUtf16(texts / "btn.txt",
               QStringLiteral("<button alignx=\"center\" color=\"0xff202020\"><r name=\"cap\"/></button>"));
    button->TextTag = "Жми";
    button->TextStyle.Align = WidgetTextStyleAlign::ALIGNY_MIDDLE;
    WidgetButtonVariant variant;
    variant.StateNormal.LayerMain.target = btnLayer;
    variant.StateNormal.FormatFileRef.directory = texts;
    variant.StateNormal.FormatFileRef.file = "btn.txt";
    variant.StateNormal.FormatFileRef.href = "btn.txt";
    button->Variants.push_back(variant);

    auto* tiledPanel = keepOf(std::make_unique<WidgetPanel>());
    tiledPanel->Name = "Tiled (nine-slice)";
    tiledPanel->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    tiledPanel->Placement.X.Pos = 480;
    tiledPanel->Placement.X.Size = 520;
    tiledPanel->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    tiledPanel->Placement.Y.Pos = 80;
    tiledPanel->Placement.Y.Size = 200;
    tiledPanel->BackLayer.target = tiledLayer;

    auto* animPanel = keepOf(std::make_unique<WidgetPanel>());
    animPanel->Name = "Animated (frames)";
    animPanel->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    animPanel->Placement.X.Pos = 480;
    animPanel->Placement.X.Size = 200;
    animPanel->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    animPanel->Placement.Y.Pos = 320;
    animPanel->Placement.Y.Size = 200;
    animPanel->BackLayer.target = animLayer;

    const auto textRef = [&](const char* file) {
        TextRef r;
        r.directory = texts;
        r.file = file;
        r.href = file;
        return r;
    };

    // Localized strings live in textsGroups; placeholders resolve by name. Each
    // string is a UTF-16 file referenced by a UITextResource.
    writeUtf16(texts / "title_text.txt", QStringLiteral("Аллоды · Allods Addon Studio"));
    writeUtf16(texts / "info_text.txt",
               QStringLiteral("Контейнер: длинный текст переносится по словам внутри виджета."));
    auto* relatedTexts = keepOf(std::make_unique<UIRelatedTexts>());
    relatedTexts->items.push_back({.name = "title_text", .resource = textRef("title_text.txt")});
    relatedTexts->items.push_back({.name = "info_text", .resource = textRef("info_text.txt")});

    // A text view: its <body> carries a CSS class (font/size/colour/outline/
    // shadow from the stylesheet) and its placeholder resolves from textsGroups.
    writeUtf16(texts / "label.txt",
               QStringLiteral("<body class=\"title\"><r name=\"title_text\"/></body>"));
    auto* textView = keepOf(std::make_unique<WidgetTextView>());
    textView->Name = "Label";
    textView->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    textView->Placement.X.Pos = 80;
    textView->Placement.X.Size = 360;
    textView->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    textView->Placement.Y.Pos = 600;
    textView->Placement.Y.Size = 80;
    textView->FormatFileRef = textRef("label.txt");
    textView->TextStyle.Align = WidgetTextStyleAlign::ALIGNY_MIDDLE;

    // A scrollable text container: multiline, word-wrapped; its value comes from
    // textsGroups via defaultTag.
    writeUtf16(texts / "container.txt",
               QStringLiteral("<body color=\"0xffe0e0e0\"><r name=\"x\"/></body>"));
    auto* textContainer = keepOf(std::make_unique<WidgetTextContainer>());
    textContainer->Name = "Description";
    textContainer->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    textContainer->Placement.X.Pos = 720;
    textContainer->Placement.X.Size = 280;
    textContainer->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_LOW;
    textContainer->Placement.Y.Pos = 320;
    textContainer->Placement.Y.Size = 200;
    textContainer->formatFileRef = textRef("container.txt");
    textContainer->defaultTag = "info_text";

    auto* form = keepOf(std::make_unique<WidgetForm>());
    form->Name = "TexDemo";
    form->Placement.X.Align = WidgetAlign::WIDGET_ALIGN_BOTH;
    form->Placement.Y.Align = WidgetAlign::WIDGET_ALIGN_BOTH;
    form->BackLayer.target = formLayer;
    form->Children.push_back(Ref<Widget>{.target = panel, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = button, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = tiledPanel, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = animPanel, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = textView, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = textContainer, .href = {}});

    // A stylesheet: the "title" class drives the label's font/size/colour.
    auto* css = keepOf(std::make_unique<WidgetCss>());
    css->Id = "demo";
    WidgetCssSelector titleSel;
    titleSel.Name = "title";
    titleSel.Items.push_back({.Key = "fontname", .Value = "AllodsFantasy"});
    titleSel.Items.push_back({.Key = "fontsize", .Value = "26"});
    titleSel.Items.push_back({.Key = "color", .Value = "0xff5ee6ff"}); // cyan
    titleSel.Items.push_back({.Key = "alignx", .Value = "center"});
    titleSel.Items.push_back({.Key = "outline", .Value = "1"});
    titleSel.Items.push_back({.Key = "shadow", .Value = "1"});
    css->Selectors.push_back(titleSel);

    auto* addon = keepOf(std::make_unique<UIAddon>());
    addon->Name = "TexDemo";
    addon->Form.target = form;
    addon->styleSheets.push_back(Ref<WidgetCss>{.target = css, .href = {}});
    addon->textsGroups.push_back(
        {.groupName = "main", .texts = Ref<UIRelatedTexts>{.target = relatedTexts, .href = {}}});
    return addon;
}

// ---- canvas-aids demo (in-memory; color layers only, no textures) ----------
// Exercises X-Ray (overlapping panels), additive blending (an ADD "glow"
// layer), and the button-state preview (a button with a distinct layer per
// state).
aoui::model::XdbObject*
buildAidsScene(std::vector<std::unique_ptr<aoui::model::XdbObject>>& keep) {
    using namespace aoui::model;
    using A = WidgetAlign;
    // Owned from the moment it is made: the scene hands out raw pointers into
    // `keep`, never a `new` that an exception could leave with nobody.
    const auto keepOf = [&]<std::derived_from<XdbObject> T>(std::unique_ptr<T> p) -> T* {
        T* const raw = p.get();
        keep.emplace_back(std::move(p));
        return raw;
    };
    const auto simple = [&](const char* color,
                            std::optional<BlendEffectType> blend = {}) -> WidgetLayerSimpleTexture* {
        auto* l = keepOf(std::make_unique<WidgetLayerSimpleTexture>());
        l->Color = color;
        l->BlendEffect = blend;
        return l;
    };
    const auto panel = [&](const char* name, float x, float y, float w, float h) -> WidgetPanel* {
        auto* p = keepOf(std::make_unique<WidgetPanel>());
        p->Name = name;
        p->Placement.X.Align = A::WIDGET_ALIGN_LOW;
        p->Placement.X.Pos = x;
        p->Placement.X.Size = w;
        p->Placement.Y.Align = A::WIDGET_ALIGN_LOW;
        p->Placement.Y.Pos = y;
        p->Placement.Y.Size = h;
        return p;
    };

    auto* form = keepOf(std::make_unique<WidgetForm>());
    form->Name = "AidsDemo";
    form->Placement.X.Align = A::WIDGET_ALIGN_BOTH;
    form->Placement.Y.Align = A::WIDGET_ALIGN_BOTH;
    form->BackLayer.target = simple("0xff202840");

    // Two overlapping opaque panels: X-Ray makes the lower show through the upper.
    auto* base = panel("Base", 80, 80, 360, 300);
    base->BackLayer.target = simple("0xff3366cc"); // blue
    auto* over = panel("Overlap", 240, 180, 360, 300);
    over->BackLayer.target = simple("0xffcc5533"); // orange, drawn over the blue

    // An additive "glow" panel (ADD blend) layered over the others.
    auto* glow = panel("Glow (ADD)", 160, 150, 260, 200);
    glow->BackLayer.target = simple("0x80ffd060", BlendEffectType::BLEND_EFFECT_ADD);

    // A button with a distinct layer per state (Normal/Highlighted/Pushed/Disabled).
    auto* button = keepOf(std::make_unique<WidgetButton>());
    button->Name = "Button";
    button->Placement.X.Align = A::WIDGET_ALIGN_LOW;
    button->Placement.X.Pos = 80;
    button->Placement.X.Size = 260;
    button->Placement.Y.Align = A::WIDGET_ALIGN_LOW;
    button->Placement.Y.Pos = 460;
    button->Placement.Y.Size = 90;
    WidgetButtonVariant var;
    var.StateNormal.LayerMain.target = simple("0xff4a4a4a");      // grey
    var.StateHighlighted.LayerMain.target = simple("0xff6fa8dc"); // light blue
    var.StatePushed.LayerMain.target = simple("0xffe0a030");      // amber
    var.StateDisabled.LayerMain.target = simple("0xff303030");    // dark
    var.PushedOffset.x = 3.0f;
    var.PushedOffset.y = 3.0f;
    button->Variants.push_back(var);

    form->Children.push_back(Ref<Widget>{.target = base, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = over, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = glow, .href = {}});
    form->Children.push_back(Ref<Widget>{.target = button, .href = {}});

    auto* addon = keepOf(std::make_unique<UIAddon>());
    addon->Name = "AidsDemo";
    addon->Form.target = form;
    return addon;
}

} // namespace aoui::app
