#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

#include <QColor>
#include <QSet>

#include "model/blend_effect.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_layer.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "base/contracts.h"
#include "render/button_state.h"
#include "render/container_arrange.h"
#include "render/inherit.h"
#include "render/turn.h"

// Pure layout: turn a widget subtree into virtual-space rectangles, mirroring
// the C# MonoControl.CalculatePosition + DrawItem traversal. Textureless layers
// render as a solid rectangle in the layer's Color (exactly what the game does
// when a texture is absent), so this drives a colored-quad view -- with one
// exception, at addLayerPtr: a game resource that names neither texture nor
// colour is a slot a script fills at runtime, not a white rectangle.
namespace aoui::render {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};

// The middle of a box: what a widget turns about. One spelling, because the
// point RotateWithChildren remembers has to be the very point a turn about the
// live centre would use for the same box.
[[nodiscard]] inline Point centreOf(const Rect& r) {
    return Point{.x = r.x + r.w / 2.0F, .y = r.y + r.h / 2.0F};
}

// Whether a layer is drawn in its own colours or desaturated -- the layer's
// Grayed flag ("обесцвечивание, по умолчанию false"). An enum rather than a bool
// because it travels as an argument through every quad appender.
enum class Tone : std::uint8_t { AsDrawn, Grayed };

struct ColoredRect {
    Rect rect{};
    QColor color{};
    const model::WidgetLayer* layer = nullptr; // for texture lookup by the renderer
    // ALPHABLND -> over-blend; ADD / HIGHLIGHT -> additive; MULTIPLY and REPLACE
    // each their own -- see render::blendModeFor.
    model::BlendEffectType blend = model::BlendEffectType::BLEND_EFFECT_ALPHABLND;
    Tone tone = Tone::AsDrawn;
    // What a run did to this layer's texture through SetBackgroundTexture:
    // absent = the layer's own, a null pointer = the run cleared it (which is
    // how an addon drops an icon and paints a flat colour instead).
    std::optional<const model::UITexture*> textureOverride{};
    // The window an ancestor cuts this quad to, if any. Absent = draw it whole.
    std::optional<Rect> clip{};
    // How far a run has turned this layer's texture: radians counter-clockwise
    // (as the screen shows it) about the centre of `rect`, which for the two
    // layers that turn -- BackLayer and FrontLayer -- is the widget's own box.
    // 0 draws the upright quad exactly as before.
    float rotation = 0.0F;
    // Where a turn of a whole SUBTREE carries the quad -- RotateWithChildren or
    // PlayRotationWithChildrenEffect on this widget or an ancestor -- applied
    // after `rotation` (render/turn.h). Absent = nothing carries it, and the
    // quad is drawn exactly as before.
    std::optional<Affine2> carried{};
};

struct TextItem {
    Rect rect{};
    const model::Widget* widget = nullptr; // resolved + rasterized by the renderer
    float fade = 1.0F;                     // the run's opacity; 1.0 in the editor
    // The run's text scale (TextViewSafe:SetTextScale, ET_TEXT_SCALE); 1.0 in
    // the editor and for every text that is not a TextView's.
    float scale = 1.0F;
    std::optional<Rect> clip{}; // the ancestor window this is cut to
};

// Where a text's rasterized glyphs go: its widget's rectangle, scaled about
// the centre by the text scale. About the centre, because "поддерживается
// только строго центрированный текст (alignx=center, aligny=middle)" -- for
// such text this is exactly where the client puts the scaled glyphs, and the
// blur of stretching one raster is the blur the card warns about. Absent when
// there is nothing to draw: a scale of 0 (">= 0.0" is the documented range) or
// one no rectangle can be built from.
[[nodiscard]] std::optional<Rect> textQuad(const TextItem& text);

struct Pick {
    Rect rect;
    const model::Widget* widget = nullptr; // every widget, in draw order, for hit-testing
    bool pickable = true; // false for TransparentInput / PickChildrenOnly (input passes through)
    bool locked = false;  // editor-only padlock: rendered, but the canvas won't pick it
    // The clipped part of `rect`: what is actually on screen, and therefore
    // what the cursor can reach. Absent when nothing clips this widget.
    std::optional<Rect> clip;
};

// One step of the draw order: an index into Layout::fills or Layout::texts.
// Two index types rather than a tagged index, so a step cannot name the wrong
// list.
struct FillStep {
    std::size_t index = 0;
};
struct TextStep {
    std::size_t index = 0;
};
using DrawStep = std::variant<FillStep, TextStep>;

// What a layout paints: the layer fills, the texts, and the order they are
// painted in. The three are one invariant -- every fill and every text has
// exactly one step, in the widget tree's order -- so they are private and grow
// only through addFill / addText (C.2): a fill pushed past them would lay out
// fine and never be drawn.
class DrawList {
public:
    void addFill(const ColoredRect& fill) {
        m_order.emplace_back(FillStep{.index = m_fills.size()});
        m_fills.push_back(fill);
    }
    void addText(const TextItem& text) {
        m_order.emplace_back(TextStep{.index = m_texts.size()});
        m_texts.push_back(text);
    }

    [[nodiscard]] const std::vector<ColoredRect>& fills() const { return m_fills; }
    [[nodiscard]] const std::vector<TextItem>& texts() const { return m_texts; }
    // The order the renderers paint fills and texts in: the widget tree's, with
    // a widget's text above its BackLayer and button state and beneath its
    // FrontLayer. The two lists alone lose it -- the game draws a label on its
    // button's nine-slice, and two renderers that drew per list once put every
    // nine-slice over every label.
    [[nodiscard]] const std::vector<DrawStep>& order() const { return m_order; }

private:
    std::vector<ColoredRect> m_fills; // layer color fills
    std::vector<TextItem> m_texts;    // text widgets (rendered as glyph textures)
    std::vector<DrawStep> m_order;
};

struct Layout {
    DrawList draws;                     // the fills and texts, in paint order
    std::vector<Rect> outlines;         // widget bounds (editor wireframe)
    std::vector<Pick> picks;            // every widget bound, draw order (parents first)
    std::optional<Rect> selected;       // bounds of the selected object
    std::optional<Rect> selectedParent; // bounds of the selected object's parent (orange border)
    float virtualWidth = 0;
    float virtualHeight = 0;
};

// The overlap of two rectangles, empty (w or h <= 0) when they do not meet.
[[nodiscard]] inline Rect intersect(const Rect& a, const Rect& b) {
    const float x0 = std::max(a.x, b.x);
    const float y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.x + a.w, b.x + b.w);
    const float y1 = std::min(a.y + a.h, b.y + b.h);
    return Rect{.x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0};
}

[[nodiscard]] inline bool isEmptyRect(const Rect& r) { return r.w <= 0.0F || r.h <= 0.0F; }

// Whether a point is inside a rectangle, and inside the window clipping it.
[[nodiscard]] inline bool containsPoint(const Rect& r, const std::optional<Rect>& clip, float vx,
                                        float vy) {
    if (vx < r.x || vx > r.x + r.w || vy < r.y || vy > r.y + r.h)
        return false;
    return !clip.has_value() ||
           (vx >= clip->x && vx <= clip->x + clip->w && vy >= clip->y && vy <= clip->y + clip->h);
}

// The topmost input-capturing widget whose bounds contain the virtual-space
// point (drawn last wins, so iterate back to front), or null. Honours Allods
// input semantics: TransparentInput / PickChildrenOnly widgets let the cursor
// fall through to whatever is behind them. Mirrors a canvas hover / left-click.
[[nodiscard]] const model::Widget* pickAt(const std::vector<Pick>& picks, float vx, float vy);

// Parse "0xaarrggbb" (the WidgetLayer.Color format); default opaque white.
// Parsed in one go (like text.h's parseTextColor) so ANY malformed component
// falls back to white, not just the last one.
[[nodiscard]] QColor parseLayerColor(const std::string& hex);

// How many real pixels make one virtual unit. The layout works in virtual units,
// but WIDGET_ALIGN_LOW_ABS places a widget «по абсолютным координатам в пределах
// экрана», and «реальные (абсолютные) единицы используются… только для тех
// виджетов, которые позиционируются по WIDGET_ALIGN_LOW_ABS» -- for their
// «местоположений и размеров» both (GetPosConverterParams). Such a widget's Pos
// and Size are pixels, and the layout divides them by this. 1 in the editor and
// wherever the window is the reference screen; a run resized to another window
// changes it (emu/screen_geometry.h).
struct PixelScale {
    float pixelsPerUnit = 1.0F;
};

// Translate one placement axis by `d` (virtual px), honoring its alignment:
// LOW/CENTER/ABS move the low edge (Pos); HIGH moves the high edge (HighPos);
// BOTH (stretched) moves both edges so the size is preserved. The inverse of how
// calcAxis reads the field, so the rendered rect shifts by exactly `d`.
void moveAxis(model::WidgetPlacement& p, float d);

// Back-solve one axis so calcAxis(p, newStart, newEnd) reproduces the absolute
// span (absPos, absSize) — the reparent-drop rebase: the widget keeps its
// on-screen rect inside a new parent. Only the positional field the alignment
// reads is stamped (LOW/CENTER -> Pos; LOW_ABS -> absolute Pos, in pixels;
// HIGH -> HighPos; BOTH -> Pos + HighPos); Size stays untouched so an unset
// Size keeps inheriting from the prototype chain.
void rebaseAxis(model::WidgetPlacement& p, float absPos, float absSize, float newStart,
                float newEnd, PixelScale scale = {});

// Fill in one axis of a "smart" placement: the fields the alignment leaves
// implicit get the values the laid-out box actually has, so that all five are
// simultaneously true and calcAxis on the result reproduces the same box.
//
// Which field is implicit depends on the alignment, and that is the whole point
// of the smart form: LOW never reads HighPos, HIGH never reads Pos, BOTH
// computes Size rather than reading it. Size is stamped FIRST because the
// CENTER back-solve reads it.
void smartAxis(model::WidgetPlacement& p, float absPos, float absSize, float start, float end,
               PixelScale scale = {});

// "Возвращает полную таблицу WidgetPlacement с действительными значениями всех
// полей (неявные параметры будут вычислены)" -- the declared placement with
// every implicit field resolved against the box the layout produced inside
// `parent`.
[[nodiscard]] model::WidgetPlacementXY smartPlacement(model::WidgetPlacementXY declared,
                                                      const Rect& box, const Rect& parent,
                                                      PixelScale scale = {});

// The reparent-drop candidate: the topmost pick whose rect contains (vx, vy),
// skipping locked widgets and everything in `exclude` (the dragged widget plus
// its descendants — no self-parenting cycles). Pickability is ignored on
// purpose: a TransparentInput panel is a valid parent, exactly as in the tree.
[[nodiscard]] const Pick* pickReparentTarget(
    std::span<const Pick> picks, float vx, float vy,
    const std::unordered_set<const model::Widget*>& exclude);

// Move the LOW edge of an axis by `d` (virtual px), keeping the high edge fixed
// (so the size changes), back-solved per alignment from calcAxis.
void resizeLowEdge(model::WidgetPlacement& p, float d);

// Move the HIGH edge of an axis by `d`, keeping the low edge fixed.
void resizeHighEdge(model::WidgetPlacement& p, float d);

// One axis of CalculatePosition.
struct AxisResult {
    float pos = 0.0f;
    float size = 0.0f;
};
[[nodiscard]] AxisResult calcAxis(const model::WidgetPlacement& p, float start, float end,
                                  PixelScale scale = {}) AOUI_PRE(scale.pixelsPerUnit > 0.0F);

// ---- container elements ----------------------------------------------------
// Only reached when a run supplies the element list (LayoutOptions below); the
// editor on its own lays a container's children out exactly as it always did.

// A container's border is the window its elements live in ("окно, в котором
// отображаются добавленные элементы; если не задан -- создастся автоматически
// по размеру контейнера"), resolved up the prototype chain like any other
// sub-object.
[[nodiscard]] const model::Widget* containerBorder(const model::Widget& w);

[[nodiscard]] Rect containerViewport(const model::Widget& container, const Rect& own,
                                     PixelScale scale = {});

// How much room the element takes along the growth axis: it is laid out against
// the window with its own placement and only the SIZE is kept -- "a PushBack'd
// element's position is owned by the container; only its size matters".
[[nodiscard]] float elementExtent(const model::Widget& element, const Rect& viewport,
                                  GrowthAxis axis, PixelScale scale = {});

// Where the element lands: imposed along the growth axis, its own placement
// across it (so a row still honours its own left/right alignment in the
// window while the container decides how far down it sits).
[[nodiscard]] Rect elementRect(const model::Widget& element, const Rect& viewport,
                               model::WidgetsArrangement arrangement, const ElementSpan& span,
                               float offset, PixelScale scale = {});

// Whether a layer names a texture at all -- which is not the same as having one
// to draw. A layer whose texture is merely missing from disk still says which
// texture it wants; this asks whether it says anything.
[[nodiscard]] bool layerDeclaresTexture(const model::WidgetLayer& layer);

namespace detail {

// How one layer of one widget is drawn beyond what the XDB says: the state a
// run put on it. Named fields rather than a run of defaulted arguments -- two
// of them are floats and four are optionals, the transposable kind.
struct LayerDraw {
    // Replaces the layer's own Color when a run has painted the widget through
    // SetBackgroundColor -- runtime state the XDB knows nothing about, like the
    // text a script writes or the variant a button shows.
    std::optional<QColor> color{};
    float fade = 1.0F; // SetFade / PlayFadeEffect, multiplied into the layer's alpha
    // SetBackgroundTexture: absent = the layer's own, null = cleared.
    std::optional<const model::UITexture*> texture{};
    // The window the quad is cut to, if any.
    std::optional<Rect> clip{};
    // Rotate / PlayRotationEffect, radians counter-clockwise about the centre
    // of `r`. Only a WidgetLayerSimpleTexture turns ("поворот возможен только
    // для слоев с WidgetLayerSimpleTexture"); any other layer ignores it.
    float rotation = 0.0F;
    // A subtree turn carrying this widget's layers, the same simple textures
    // only: «вращается лишь геометрия layer-ов», and a nine-slice has no one
    // quad for the renderers to turn. (The card's «у других типов виджетов
    // могут быть свои layer-ы, для которых не протянут поворот» is about
    // widget TYPES it was not tried on, not layer kinds.)
    std::optional<Affine2> carried{};
};

void addLayerPtr(const model::WidgetLayer* layer, const Rect& r, Layout& out,
                 const LayerDraw& how = {});

// Draw a button's selected-state appearance: the resolved state layer (own ??
// prototype, falling back to Normal), the highlight overlay for highlighted
// states, and a PushedOffset shift for pushed states -- what the game shows.
// `how` is what the run did to the button, as its BackLayer gets it: the
// fade, the window, and a turn -- its own or its subtree's -- for a state
// drawn as a simple texture (Rotate turns textures «на всех слоях»,
// RotateWithChildren was «проверен лишь на panel и button»). Its own colour
// and texture overrides are the BackLayer's, not the state's, and stay there.
void addButtonState(const model::WidgetButton& button, const Rect& r, Layout& out,
                    ButtonStateSel sel, int variant, const LayerDraw& how = {});

} // namespace detail

// What only a RUN knows about its widgets: the state scripts put on them that
// the XDB does not carry. Every hook borrows the run that made it, so they
// travel as one value -- installed together when a run takes the canvas, and
// dropped together (`= {}`) when it gives it back. Six separate setters were
// how the front-layer texture hook once outlived its run and a repaint read a
// freed runtime; one value cannot be half-cleared. All empty in the editor.
struct RunHooks {
    // Local visibility, including runtime-only scene membership. layoutNode
    // combines this with its ancestors just as it does for the resource flag.
    std::function<bool(const model::Widget&)> shownHere{};
    std::function<const model::WidgetTextStyle*(const model::Widget&)> styleOverride{};
    // Which variant a multi-variant button shows. The descriptor carries the
    // variants; which one is live is runtime state, so an emulator run answers
    // this and the editor leaves it at the first.
    std::function<int(const model::Widget&)> buttonVariant{};
    // The colour a run has painted a widget's background with
    // (WidgetSafe:SetBackgroundColor). Runtime state, like buttonVariant: the
    // XDB carries the layer, the script carries the colour.
    std::function<std::optional<QColor>(const model::Widget&)> backgroundColor{};
    // The same for the FrontLayer (WidgetSafe:SetForegroundColor). A separate
    // hook rather than one that takes a layer, because the two are read at two
    // different points of the draw and neither caller ever wants both at once.
    std::function<std::optional<QColor>(const model::Widget&)> foregroundColor{};
    // And what it did to that layer's texture (WidgetSafe:SetBackgroundTexture).
    // Absent = the layer's own; a null pointer = the run cleared it, which is
    // how an addon drops an icon and shows a flat colour in its place.
    std::function<std::optional<const model::UITexture*>(const model::Widget&)> backgroundTexture{};
    // The same for the FrontLayer (WidgetSafe:SetForegroundTexture). Separate
    // from backgroundTexture for the reason LayerColors keeps its two apart: an
    // icon a script paints on the front must not erase the frame behind it.
    std::function<std::optional<const model::UITexture*>(const model::Widget&)> foregroundTexture{};
    // What a running container holds: its elements in list order, and how far a
    // script has scrolled it. Runtime state like buttonVariant -- the XDB
    // declares an empty container and PushBack fills it -- so the editor leaves
    // this unset and a container's children lay themselves out exactly as the
    // C# original did, which never read widgetsArrangement at all.
    struct ContainerState {
        std::vector<const model::Widget*> elements{};
        float offset = 0.0F; // as the script asked; the flow clamps it
    };
    std::function<ContainerState(const model::Widget&)> containerState{};
    // Full height at the resolved width, before clipping or MinSize/MaxSize.
    using IntrinsicHeight = std::function<std::optional<float>(const model::Widget&, float)>;
    IntrinsicHeight intrinsicHeight{};
    // A runtime can keep a previously positioned rectangle until Reposition.
    // An empty result means the widget has yet to receive its first position.
    std::function<std::optional<Rect>(const model::Widget&, Rect)> position{};
    // The factor a run has scaled a TextView's text by (SetTextScale,
    // PlayTextScaleEffect), 1.0 unscaled. "Только для TextView": the layout
    // asks it of nothing else.
    std::function<float(const model::Widget&)> textScale{};
    // How a run has turned a widget (render/turn.h): its own textures (Rotate,
    // PlayRotationEffect) or its whole subtree (RotateWithChildren,
    // PlayRotationWithChildrenEffect), radians counter-clockwise, 0 upright.
    std::function<Turn(const model::Widget&)> turn{};
    // A native HUD drag is drawn over the scene at the pointer in virtual units.
    struct DragPreview {
        const model::UITexture* texture = nullptr;
        Rect bounds{};
    };
    std::function<std::optional<DragPreview>()> dragPreview{};
};

// The editor-state knobs of a layout pass, named so call sites read as
// designated initializers instead of a run of transposable defaults.
struct LayoutOptions {
    const model::XdbObject* selected = nullptr;
    ButtonStateSel buttonState = ButtonStateSel::Normal; // View ▸ Button State (all buttons)
    const model::Widget* isolate = nullptr;
    // Live cursor interaction, as the original MonoControl.DrawItem does it:
    // EVERY button whose rect contains the cursor highlights (not just the
    // top-most pick), and a held left button shows it pushed.
    bool hoverValid = false;
    float hoverX = 0.0f, hoverY = 0.0f; // cursor in virtual coords
    bool hoverPressed = false;          // left mouse button held
    // Editor-only per-widget toggles (the object tree's eye / padlock
    // columns). A hidden widget's whole subtree is skipped — no draws, no
    // picks; a locked widget renders but its picks (and its children's) are
    // stamped locked, so canvas hit-testing passes through them.
    const QSet<const model::Widget*>* editorHidden = nullptr;
    const QSet<const model::Widget*>* editorLocked = nullptr;
    // What a run knows about its widgets; empty in the editor.
    RunHooks run{};
    // Real pixels per virtual unit, for WIDGET_ALIGN_LOW_ABS. A property of the
    // SCREEN the layout is for, not of any widget, so it is a number rather
    // than a hook: it travels with the virtual screen size it belongs to and is
    // dropped with it (RenderView::setRunScreen, SandboxLayout).
    PixelScale pixelScale{};
    // Whether a widget that says it clips its content actually does.
    //
    // The docs are unambiguous -- "Нужно ли обрезать содержимое, включая
    // дочерние виджеты, по границам данного. По умолчанию true" -- and that
    // default is why this is a policy rather than a flag: honouring it
    // everywhere would re-cut every existing canvas, and 61 widgets in the
    // corpus set clipContent=false precisely because they are fighting it.
    //   Ignore     -- nothing clips. The editor's canvas, unchanged, and what
    //                 the C# original did.
    //   Declared   -- only widgets that say clipContent=true clip. What a run
    //                 uses: the addon's own declarations, honoured.
    //   Documented -- the documented default, clipContent absent meaning true.
    //                 Closest to the game, and the loudest change; reachable
    //                 from the dock, off by default.
    enum class ClipPolicy : std::uint8_t { Ignore, Declared, Documented };
    ClipPolicy clipPolicy = ClipPolicy::Ignore;
    // Whether Visible=false actually takes a widget off the screen.
    //
    // The same shape as ClipPolicy, and for the same reason: the two consumers
    // of this layout want opposite things, so it is a decision rather than a
    // flag someone forgot to set.
    //   Ignore -- hidden widgets are laid out AND drawn. The editor: many addon
    //             windows (their root form included) start Visible=false and are
    //             shown from script, and a canvas that blanked them would leave
    //             half the corpus looking empty and uneditable.
    //   Honour -- hidden widgets are laid out but draw nothing and take no
    //             input, their whole subtree with them. What a run uses: the
    //             game does not draw a window the addon has not shown, and an
    //             emulator that showed every settings dialog at once is not
    //             showing the addon its author wrote.
    // Laid out either way: the children of a hidden widget still get their
    // rectangles, so an element that a script hides keeps its place in a
    // container's flow, exactly as the engine leaves it.
    enum class VisibilityPolicy : std::uint8_t { Ignore, Honour };
    VisibilityPolicy visibilityPolicy = VisibilityPolicy::Ignore;
};

// The state a button visually shows: Disabled wins, then the live hover/pushed
// preview when the cursor sits inside `r`, then the globally selected state.
[[nodiscard]] ButtonStateSel buttonVisualState(const model::Widget& w, const Rect& r,
                                               const LayoutOptions& opt);

namespace detail {

// The body of a layout step, with the node's own rectangle already decided.
// Split out of layoutInto because a container element does not get to choose
// where it goes: the container hands it a rectangle and everything below
// proceeds exactly as for any other widget. `parent` is carried only for
// out.selectedParent (the border the canvas draws around a selection).
// `carried` is the subtree turn of an ancestor, handed down like `clip`.
// `drawn` says whether the ancestors let this subtree draw at all -- they do
// not outside the isolated subtree, nor under a hidden widget; `inheritedLock`
// is an ancestor's editor lock. Two types, not two bools, so the pair cannot
// swap places at a call.
enum class SubtreeDraw : std::uint8_t { Suppressed, Allowed };
enum class Lock : std::uint8_t { Free, Locked };

void layoutNode(const model::Widget& w, const Rect& r, const Rect& parent, Layout& out,
                const LayoutOptions& opt, SubtreeDraw drawn, Lock inheritedLock,
                std::optional<Rect> clip = std::nullopt,
                std::optional<Affine2> carried = std::nullopt);

void layoutInto(const model::Widget& w, const Rect& parent, Layout& out, const LayoutOptions& opt,
                SubtreeDraw drawn, Lock inheritedLock = Lock::Free,
                std::optional<Rect> clip = std::nullopt,
                std::optional<Affine2> carried = std::nullopt);

// The window this widget's CONTENT is cut to: whatever its ancestors already
// impose, narrowed by its own rectangle when it declares that it clips.
[[nodiscard]] std::optional<Rect> clipForChildren(const model::Widget& w, const Rect& r,
                                                  const std::optional<Rect>& inherited,
                                                  const LayoutOptions& opt);

} // namespace detail

[[nodiscard]] Layout layoutWidget(const model::Widget& root, float virtualWidth,
                                  float virtualHeight, const LayoutOptions& opt = {});

// The bounding box to fit the view to: the union of the widget rects excluding
// the root (outlines[0], typically a full-canvas form), so the content fills the
// viewport instead of being a speck on a huge canvas. Falls back to the root,
// then the whole canvas.
[[nodiscard]] Rect contentBounds(const Layout& lay, float fallbackW, float fallbackH);

// What "fit" frames. Editing fits the content, so a small window is not a
// speck; a forced resolution and a run fit the whole screen, because there the
// screen IS the picture -- a run cropped to its widgets hides where on the
// game screen they are, and whatever the addon keeps off to the side.
enum class FitFrame : std::uint8_t { Content, WholeScreen };
[[nodiscard]] Rect fitFrame(const Layout& lay, float screenW, float screenH, FitFrame which);

} // namespace aoui::render
