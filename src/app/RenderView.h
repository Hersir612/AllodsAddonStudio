#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QCursor>
#include <QElapsedTimer>
#include <QHashFunctions>
#include <QImage>
#include <QPointF>
#include <QRhiWidget>
#include <QSet>
#include <QSize>
#include <QSizeF>
#include <QTimer>

#include "emu/dnd.h"
#include "emu/input_journal.h" // the editing keys a run is told about
#include "io/texture_dims.h"   // what a pak drop carries besides the path
#include "model/widget_placement.h"
#include "render/arrange.h"
#include "render/canvas_style.h"
#include "render/draw_pipes.h"
#include "render/layout.h"
#include "render/stylesheet.h"
#include "render/text.h"

namespace aoui::model {
class Widget;
class XdbObject;
class UITexture;
}

namespace aoui::render {
struct Rect;
struct ResolvedText;
}

QT_BEGIN_NAMESPACE
class QRhiBuffer;
class QRhiGraphicsPipeline;
class QRhiShaderResourceBindings;
class QRhiTexture;
class QRhiSampler;
class QRhiResourceUpdateBatch;
class QLabel;
QT_END_NAMESPACE

namespace aoui::app {

// QRhi-backed view of the widget layout: each layer is a colored quad (the
// game's textureless fallback) or, when its UITexture resolves on disk, a
// decoded DXT texture. Pan/zoom camera. Fed by render::layoutWidget.
class RenderView : public QRhiWidget {
    Q_OBJECT

public:
    explicit RenderView(QWidget* parent = nullptr);
    ~RenderView() override;

    // A QRhiWidget owning GPU resources: copying/moving is meaningless.
    RenderView(const RenderView&) = delete("widgets are not copyable");
    RenderView& operator=(const RenderView&) = delete("widgets are not copyable");
    RenderView(RenderView&&) = delete("widgets are not copyable");
    RenderView& operator=(RenderView&&) = delete("widgets are not copyable");

    void setRoot(model::Widget* root);
    // What the canvas is currently drawing -- the document's form, a drilled-in
    // subtree, or an emulator run's sandbox copy.
    [[nodiscard]] const model::Widget* root() const { return m_root; }
    // "OpenGL, llvmpipe" -- the backend and the device the canvas draws with,
    // for the About box; empty until the first frame has made a device.
    [[nodiscard]] QString graphicsDescription() const;

    // Who the mouse belongs to. While an emulator run owns the canvas the
    // addon does: the editor's own picking, dragging, marquee, guides and
    // drops stand down, and the gestures are forwarded in virtual coordinates
    // for the run to resolve into reactions.
    enum class InputMode : std::uint8_t { Edit, Play };
    void setInputMode(InputMode mode);
    void setPlayKeyClaim(std::function<bool(const QString&)> claim) {
        m_playKeyClaim = std::move(claim);
    }
    [[nodiscard]] InputMode inputMode() const { return m_inputMode; }
    // The cursor the running addon asked for (common.SetCursor, app/run_cursor.h),
    // worn in Play only: editing shows the editor's own pointer. nullopt drops it.
    void setRunCursor(std::optional<QCursor> cursor);
    void setSelected(model::XdbObject* object);
    void setTextContext(render::TextContext context);
    void setTextStyles(const render::StyleSheet& styles);

    // Canvas aids.
    // Align / distribute / same-size the current multi-selection (primary +
    // Ctrl/marquee extras) in one undoable step; a no-op below two selected
    // widgets (three for a distribute).
    void arrangeSelection(render::ArrangeOp op);

    void setXRay(bool on);                       // halve every layer's alpha
    void setIsolate(bool on);                    // draw only the selected subtree
    // Preview N dimmed copies of the selected widget stacked below it -- a static
    // approximation of a list the addon builds at runtime (CreateChildByDesc).
    void setRepeatPreview(bool on, int count);
    void setVirtualResolution(QSize size);       // fixed canvas size; (0,0) = auto by aspect
    // The run's screen while a run is on the canvas, overriding the above: the
    // canvas must lay the graph out where the run picks in it -- the virtual
    // size, and the pixels a virtual unit is (for LOW_ABS), as one value.
    // nullopt hands the canvas back to the editor's resolution.
    struct RunScreen {
        QSizeF virtualSize{};
        render::PixelScale scale{};
    };
    void setRunScreen(std::optional<RunScreen> screen);
    void setButtonState(render::ButtonStateSel s); // which button state to preview
    // What a run knows about its widgets -- button variants, painted colours
    // and textures, container contents (render::RunHooks). Empty while the
    // canvas belongs to the document. Every hook borrows the run, so they
    // arrive and leave together: the window sets `{}` when a run ends.
    void setRunHooks(render::RunHooks hooks);
    // Whether widgets that declare clipContent cut their content on the canvas.
    // Ignore while editing -- the canvas shows what is there, including what
    // the game would hide -- and Declared (or Documented) during a run.
    void setClipPolicy(render::LayoutOptions::ClipPolicy policy);
    [[nodiscard]] render::LayoutOptions::ClipPolicy clipPolicy() const { return m_clipPolicy; }
    // Whether a widget the addon has not shown (Visible=false) is drawn.
    // Ignore while editing -- a window that starts hidden still has to be
    // visible to whoever is editing it -- and Honour during a run, where the
    // canvas owes the author what the game would put on screen.
    void setVisibilityPolicy(render::LayoutOptions::VisibilityPolicy policy);
    [[nodiscard]] render::LayoutOptions::VisibilityPolicy visibilityPolicy() const {
        return m_visibilityPolicy;
    }
    // The tooltip the running addon asked the client to show, if it asked for
    // one. A run already computes it (common.CallTooltip) and knows which
    // widget it belongs to; without this nobody drew it, so the one piece of
    // interface the addon puts on screen through the client rather than through
    // its own widgets was invisible in Play and visible in the game.
    //
    // A plain record rather than the emulator's own type: this header is moc'd,
    // and the run's types belong to the run (the metatype note in
    // ObjectTreePanel.h says why that matters here).
    struct RunTooltip {
        QString title;
        QString text;
        render::Rect over{}; // the widget it hangs off, in virtual units
        bool active = false;
        bool placed = false; // false when the run named no widget to hang it off
    };
    void setTooltipSource(std::function<RunTooltip()> source);
    void setGridVisible(bool on);                // overlay grid across the virtual canvas
    void setGridStep(int step);                  // grid pitch in virtual units

    // User guide lines (virtual units). Widgets snap to them while dragging;
    // MainWindow persists them per addon and reloads them via setGuides.
    void setGuidesVisible(bool on);
    void setGuides(std::vector<float> vertical, std::vector<float> horizontal);

    // Editor-only eye/padlock flags from the object tree: hidden subtrees are
    // skipped by the layout entirely, locked ones render but the canvas won't
    // pick them (selection, drag, marquee, drops fall through).
    void setEditorFlags(QSet<const model::Widget*> hidden, QSet<const model::Widget*> locked);

    // The zoom range the canvas allows: the wheel clamps to it, and the
    // navigator's slider spans exactly it.
    static constexpr float kMinZoom = 0.05f;
    static constexpr float kMaxZoom = 20.0f;

    // What the last frame laid out: every widget's bounds in virtual units, in
    // draw order. The navigator draws THESE rather than laying the form out a
    // second time -- a second layout would disagree with the canvas about
    // everything the canvas takes into account (the tree's eye and padlock,
    // Isolate, the previewed button state, a run's containers).
    [[nodiscard]] const std::vector<render::Pick>& picks() const { return m_picks; }
    // The selected widgets' bounds, primary first, from those same picks.
    [[nodiscard]] std::vector<render::Rect> selectionRects() const;
    // The widgets selected beyond the primary one (Ctrl+click / marquee) --
    // the set the inspector edits together, in the order they joined it.
    [[nodiscard]] const std::vector<model::Widget*>& extraSelection() const;
    // Put the multi-selection where a Ctrl+click would have put it. The canvas
    // picks out of the LAST FRAME's layout, so headless -- where no frame is
    // ever painted -- there is nothing to click into; this is how a probe (and
    // any future "select all children" command) builds the same set.
    void setExtraSelection(const std::vector<model::Widget*>& extras);

    // Zoom to `zoom` (clamped), keeping the viewport centre where it is: what
    // a slider and the menu's zoom steps want. The wheel anchors on the cursor
    // instead and stays where it is.
    void setZoom(float zoom);
    // Put `virtualPos` in the middle of the viewport (the navigator's click).
    void centerOn(QPointF virtualPos);

    void fitAll();       // re-fit the view to the content (the double-click action)
    void fitSelection(); // zoom onto the selected widget(s); no-op without one
    void setCheckerBackground(bool on); // checkerboard instead of the flat backdrop
    // The outline round every widget while editing (a run never draws it).
    void setWireframe(render::Wireframe wireframe);
    [[nodiscard]] render::Wireframe wireframe() const { return m_wireframe; }
    // Map a virtual-space rect to this widget's logical coordinates (pan/zoom/
    // dpr applied) — for overlay child widgets (inline text editor).
    [[nodiscard]] QRect virtualToWidget(const render::Rect& r) const;
    void clearGuides();
    [[nodiscard]] const std::vector<float>& verticalGuides() const { return m_guidesV; }
    [[nodiscard]] const std::vector<float>& horizontalGuides() const { return m_guidesH; }
    // A guide being placed: the rulers stream the cursor here while the user
    // drags a new guide out of a RulerBar strip (the canvas drives its own
    // drags for existing guides). `cursorVirtual` positions the coordinate
    // label. endGuideDrag commits the guide when it lands inside the virtual
    // canvas and drops it otherwise (drag back onto the ruler to delete); a
    // no-op while guides are hidden.
    enum class GuideAxis : std::uint8_t { Vertical, Horizontal };
    void beginGuideDrag(GuideAxis axis);
    void updateGuideDrag(float virtualPos, QPointF cursorVirtual);
    void endGuideDrag();

    // Testing helper: simulate hovering the cursor over `target`'s centre (using
    // the same pick logic as a real hover) and preview its live state. Returns
    // the widget the pick actually resolved to (null if `target` isn't laid out).
    [[nodiscard]] const model::Widget* simulateHoverOnWidget(const model::Widget* target);

    // Testing helper (AOUI_GESTURE): the CPU half of a frame for a canvas of
    // `px` device pixels -- layout, picks and camera, no GPU -- so that mouse
    // events have something to hit in an offscreen run, which paints nothing.
    void layOutForTest(QSize px);
    // Testing helper: `target`'s centre in this widget's logical coordinates
    // (what a QMouseEvent carries), when a press there would pick `target`.
    [[nodiscard]] std::optional<QPointF> pickPointOf(const model::Widget* target) const;
    // Whether a gesture is in flight: a widget drag or resize, a guide in
    // hand, a marquee, a reparent preview.
    [[nodiscard]] bool gestureInFlight() const;

    // A gesture cut short before its release: what it moved goes back to where
    // the press found it (only the release files an undo command), a guide in
    // hand is put down. Call it while the graph the gesture moved is still the
    // canvas' root -- before a run copies the document, and before setRoot,
    // which forgets the gesture without undoing it (its graph may be gone).
    void cancelGesture();

    // Testing helper (AOUI_ZOOMSTRESS): scale the zoom as the mouse wheel would
    // — every zoom step re-rasterizes the glyph textures, the crash-prone path.
    void zoomBy(float factor) {
        m_zoom *= factor;
        update();
    }

    // Camera state for the Editor dock's scrollbars and rulers (device pixels).
    [[nodiscard]] QSizeF contentPixelSize() const {
        return {static_cast<qreal>(m_lastVw * m_zoom), static_cast<qreal>(m_lastVh * m_zoom)};
    }
    [[nodiscard]] QSizeF viewportPixelSize() const { return m_lastViewportPx; }
    [[nodiscard]] QPointF pan() const {
        return {static_cast<qreal>(m_panX), static_cast<qreal>(m_panY)};
    }
    [[nodiscard]] float zoom() const { return m_zoom; }
    // The last frame's virtual canvas size (zero before the first frame) — the
    // offscreen PNG export renders at exactly this layout size.
    [[nodiscard]] QSizeF currentVirtualSize() const {
        return {static_cast<qreal>(m_lastVw), static_cast<qreal>(m_lastVh)};
    }
    void setPan(QPointF pan) {
        const auto x = static_cast<float>(pan.x());
        const auto y = static_cast<float>(pan.y());
        // The scrollbars hand the pan back after every camera change; only a
        // pan that MOVES the camera is somebody panning.
        if (x == m_panX && y == m_panY)
            return;
        m_panX = x;
        m_panY = y;
        m_fitFollowsViewport = false;
        update();
    }

signals:
    // Pan/zoom/viewport/virtual-canvas changed — the scrollbars re-sync on it.
    void cameraChanged();
    // A frame was painted, so the picks behind picks() may be new ones. The
    // navigator repaints off this instead of a timer -- and guards itself with
    // a signature, because a form with animated layers paints continuously.
    void contentPainted();
    // The multi-selection set changed: Ctrl+click toggled a widget, a marquee
    // replaced the set, or a plain pick collapsed it. The primary selection
    // travels separately (objectPicked / setSelected), so a listener that wants
    // the whole set reads it back rather than taking it from here.
    void selectionSetChanged();
    // The cursor moved over the canvas (virtual coords) — the rulers' marker.
    void hoverMoved(QPointF virtualPos);
    // A widget was left-clicked on the canvas (for the tree/inspector to select).
    void objectPicked(model::XdbObject* object);
    // A right click (pressed and released without a drag's worth of travel --
    // a right drag pans) outside a run. `under` is the widget pointed at, null
    // over empty canvas; it has already been picked if it was not selected.
    void contextMenuRequested(QPoint globalPos, model::XdbObject* under);
    // A left-drag finished moving a widget; `before` is its pre-drag placement
    // (for the undo command -- the widget already holds the new placement).
    void placementChanged(model::Widget* widget, model::WidgetPlacementXY before);
    // A drag/nudge moved several widgets at once (multi-select); one undo step.
    void placementsChanged(
        const std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>>& before);
    // A drag was released with Shift held over another widget: reparent `widget`
    // into `newParent`. The rects (child as dragged, new parent) let the window
    // rebase the placement so the widget keeps its on-screen position;
    // `dragStart` is the pre-drag placement for undo.
    void reparentDropRequested(model::Widget* widget, model::Widget* newParent,
                               render::Rect childRect, render::Rect parentRect,
                               model::WidgetPlacementXY dragStart);
    // The selection pill's ↑/↓: move the selected widget among its siblings.
    void reorderRequested(int delta);
    // A prototype from the palette was dropped on the canvas. `parent` is the
    // widget under the drop point (null = empty space; the window falls back to
    // the form); `localPos` is the drop point relative to that parent's rect.
    void prototypeDropped(const QString& type, const QString& variantName,
                          model::Widget* parent, QPointF localPos);
    // A stock texture from the pak browser was dropped on the canvas, with the
    // geometry the person settled on for it. `parent` and `localPos` mean what
    // they mean above.
    void pakTextureDropped(const QString& virtualPath, io::TextureDims dims,
                           model::Widget* parent, QPointF localPos);
    // A guide was added, moved, or deleted — MainWindow re-saves the set.
    void guidesEdited();
    // Double-click landed on a text view: the window opens the inline text
    // editor (or the Text dock) over `rect` (virtual coords).
    void textEditRequested(model::WidgetTextView* textView, render::Rect rect);

    // Play mode only: the player's gestures, in virtual coordinates, for the
    // running addon. The canvas itself resolves nothing -- the run owns the
    // hit-testing, because only it knows which widgets are alive.
    void playPressed(QPointF virtualPos, Qt::MouseButton button,
                     Qt::KeyboardModifiers modifiers);
    // The other half of the press. A click needs only the one notification, but
    // a drag lives entirely between the two -- the run cannot know a gesture
    // ended until the button comes back up.
    void playReleased(QPointF virtualPos, Qt::MouseButton button,
                      Qt::KeyboardModifiers modifiers, emu::CursorOutside outside);
    // Qt delivers a double click as the second press of the sequence.
    void playDoublePressed(QPointF virtualPos, Qt::MouseButton button,
                           Qt::KeyboardModifiers modifiers);
    void playCursorMoved(QPointF virtualPos, Qt::MouseButtons buttons,
                         Qt::KeyboardModifiers modifiers, emu::CursorOutside outside);
    void playPointerCancelled();
    void playCursorLeft();
    void playWheel(QPointF virtualPos, int notches);
    // And the keyboard, which the canvas used to throw away entirely: what was
    // typed, and the keys that edit rather than insert. Where it lands is the
    // run's business -- it holds the focus -- so nothing is resolved here.
    // Enter, Esc, Tab and Shift+Tab: the keys a field, the Esc manager and the
    // tab ring answer. Qt would otherwise take Tab for its own focus chain and
    // the window's shortcuts would take the rest.
    void playKeyPressed(const QString& key, const QString& text, emu::InputEntry::KeyRepeat repeat);

protected:
    // In Play, Tab belongs to the run's tab ring, not to Qt's widget chain.
    bool focusNextPrevChild(bool next) override;
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    // Release every QRhi-owned resource before the QRhi goes away (reparenting
    // between top-level windows -- e.g. floating/redocking an ADS dock -- swaps
    // the QRhi instance). Without this the old resources would be freed against
    // a dead QRhi.
    void releaseResources() override;

    // Drops the QRhi caches on ParentAboutToChange (ADS float/re-dock swaps the
    // QRhi; the field crash reports fault exactly on those frames).
    bool event(QEvent* e) override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;   // arrow-key nudge (Shift = ×10)
    void keyReleaseEvent(QKeyEvent* event) override; // Alt release ends measuring
    void leaveEvent(QEvent* event) override;
    // Palette drag-and-drop: a kPrototypeMime drop stamps the prototype at the
    // drop point (emitted as prototypeDropped; the window owns the graph).
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void releaseRhiResources(); // reset all QRhi-owned members (resize/reparent/dtor)
    // Flash the current zoom over the canvas. Only deliberate zoom gestures
    // call it (wheel, slider, the menu's steps) -- a fit that happens because
    // an addon was just opened is not the user asking about the zoom.
    void flashZoom();
    // A mouse position (logical widget coordinates) in virtual canvas units --
    // the camera works in device pixels, so the dpr comes in here.
    [[nodiscard]] QPointF toVirtual(QPointF logicalPos) const;
    [[nodiscard]] emu::CursorOutside cursorOutside(QPointF logicalPos) const;
    // The virtual-canvas size for a device pixel size: forced resolution if set,
    // else 1280- or 1024-based to match the viewport aspect (UpdateResolution).
    [[nodiscard]] QSizeF virtualSize(QSize px) const;
    // Free the previous frame's retired GPU resources and drop glyph textures
    // unused for a couple of frames (stale zoom levels). Called once per frame.
    void recycleFrameResources();
    void fitView(const render::Rect& box, float pxW, float pxH);

    // render(), phase by phase (RenderView.cpp): the frame being built rides in
    // FrameBuild from one to the next, and render() itself is the order.
    struct FrameBuild;
    void beginFrame(FrameBuild& fb, QSize px);
    // The frame's size and mode, the part of beginFrame that needs no GPU.
    void sizeFrame(FrameBuild& fb, QSize px) const;
    void layOutFrame(FrameBuild& fb);
    void foldRepeatGhosts(FrameBuild& fb) const;
    void settleCamera(FrameBuild& fb);
    void appendContent(FrameBuild& fb);
    void appendSelectionChrome(FrameBuild& fb);
    void syncAnimationTimer(const FrameBuild& fb);
    void appendGridAndGuides(FrameBuild& fb) const;
    void appendAltMeasurement(FrameBuild& fb) const;
    void appendRunTooltip(FrameBuild& fb);
    void appendLabels(FrameBuild& fb);
    void appendRunDragPreview(FrameBuild& fb);
    void submitFrame(QRhiCommandBuffer* cb, FrameBuild& fb);
    void finishFrame(const FrameBuild& fb);
    // An RGBA8 texture that the backend accepted, or null: strict backends
    // (Direct3D 11) reject an over-large one (e.g. > 16384px), and binding a
    // texture whose create() failed faults the GPU device.
    [[nodiscard]] std::unique_ptr<QRhiTexture> newCreatedTexture(QSize size);
    QRhiTexture* textureFor(const model::UITexture* tex, QRhiResourceUpdateBatch* batch);
    QRhiTexture* textTextureFor(const model::Widget* widget, const render::ResolvedText& text,
                                float rectW, float rectH, float scale,
                                QRhiResourceUpdateBatch* batch);
    // A small glyph texture for an overlay label (measurement distances, the
    // dragged guide's coordinate), rasterized at device resolution and cached
    // by text. Null when the per-frame upload cap is hit.
    QRhiTexture* labelTextureFor(const QString& label, QRhiResourceUpdateBatch* batch);

    QRhi* m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_vbuf;
    std::unique_ptr<QRhiBuffer> m_ubuf;      // mvp
    std::unique_ptr<QRhiBuffer> m_tiledVbuf; // tiled quads: pos/uv/color + nine-slice params
    std::unique_ptr<QRhiShaderResourceBindings> m_srb;       // ubuf only (color pipeline)
    std::unique_ptr<QRhiShaderResourceBindings> m_texSrbTpl; // ubuf + sampler (tex/tiled template)
    render::DrawPipelines m_pipelines; // one per DrawPipe: every quad kind x blend mode
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_dummyTex;

    std::unordered_map<const model::UITexture*, std::unique_ptr<QRhiTexture>> m_textures;
    std::unordered_map<QRhiTexture*, std::unique_ptr<QRhiShaderResourceBindings>> m_texSrbs;
    std::unordered_set<const model::UITexture*> m_failed;
    unsigned m_textureGeneration = 0;
    std::unordered_map<const model::UITexture*, QImage> m_decoded;
    std::unordered_map<const model::UITexture*, std::shared_ptr<model::UITexture>>
        m_pendingTextures;
    bool m_decoding = false;
    void decodeTextures(unsigned generation);

    // Per-frame texture-upload cap: texture-heavy addons otherwise put hundreds
    // of uploads into one update batch, which real drivers choke on. Deferred
    // textures arrive over the following frames (render() reschedules itself).
    static constexpr int kMaxTextureUploadsPerFrame = 32;
    int m_uploadsThisFrame = 0;
    bool m_uploadsPending = false;

    // Rasterized text glyph textures, one per (text widget, device size)
    // instance — a widget shared by several parents is laid out more than once
    // per frame with different sizes, so the size belongs in the MAP key (a
    // per-widget key made the two instances destroy each other's texture every
    // frame — with one of them already uploaded in the CURRENT update batch,
    // which is the dangling-texture driver crash of the field reports). Their
    // SRBs live in m_texSrbs. The content hash is only a fast path -- the
    // stored inputs guard against a collision silently keeping a stale texture.
    struct TextKey {
        const model::Widget* widget = nullptr;
        int wPx = 0, hPx = 0;
        [[nodiscard]] bool operator==(const TextKey&) const = default;
    };
    struct TextKeyHash {
        [[nodiscard]] std::size_t operator()(const TextKey& k) const {
            return qHashMulti(0, k.widget, k.wPx, k.hPx);
        }
    };
    struct TextTexture {
        std::unique_ptr<QRhiTexture> tex;
        std::size_t key = 0;
        QString text;
        int fontPx = 0;
        std::uint64_t lastUsedFrame = 0;
    };
    std::unordered_map<TextKey, TextTexture, TextKeyHash> m_textTextures;
    std::unordered_map<QString, TextTexture> m_labelTextures; // overlay labels, keyed by text

    // Replaced/expired text textures are RETIRED here instead of destroyed
    // mid-frame: an entry may still sit in the not-yet-consumed resource-update
    // batch of the frame being built. The retire list is freed at the start of
    // the NEXT frame, when the previous batch has long been consumed.
    std::vector<std::unique_ptr<QRhiTexture>> m_retiredTextures;
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> m_retiredSrbs;
    std::uint64_t m_frameIndex = 0;

    model::Widget* m_root = nullptr;
    InputMode m_inputMode = InputMode::Edit; // Play while an emulator run owns the canvas
    std::function<bool(const QString&)> m_playKeyClaim;
    model::XdbObject* m_selected = nullptr;
    render::TextContext m_textContext; // addon CSS + localized strings for text
    std::vector<render::Pick> m_picks; // widget bounds from the last layout, for hit-testing
    QSet<const model::Widget*> m_editorHidden; // tree's eye toggles (layout skips these)
    QSet<const model::Widget*> m_editorLocked; // tree's padlocks (picks pass through)

    bool m_xray = false;                     // halve layer alpha to see through stacks
    bool m_isolate = false;                  // draw only the selected widget's subtree
    bool m_repeatPreview = false;            // ghost N copies of the selection (list preview)
    int m_repeatCount = 3;
    QSize m_forcedRes{0, 0};                 // fixed virtual canvas; (0,0) = auto by aspect
    std::optional<RunScreen> m_runScreen;    // a run's screen, while one is shown
    std::optional<QCursor> m_runCursor;      // the run's cursor, worn in Play
    // Puts on the run's cursor in Play and takes it off otherwise.
    void applyCursor();
    render::ButtonStateSel m_buttonState = render::ButtonStateSel::Normal;
    render::RunHooks m_runHooks;           // set by an emulator run
    std::function<RunTooltip()> m_tooltip; // ditto: what the addon asked to show
    render::LayoutOptions::ClipPolicy m_clipPolicy = render::LayoutOptions::ClipPolicy::Ignore;
    render::LayoutOptions::VisibilityPolicy m_visibilityPolicy =
        render::LayoutOptions::VisibilityPolicy::Ignore;
    bool m_gridVisible = false;              // overlay grid across the virtual canvas
    int m_gridStep = 10;                     // grid pitch in virtual units

    bool m_guidesVisible = true;             // draw + snap to the user guides
    std::vector<float> m_guidesV;            // vertical guides (virtual X)
    std::vector<float> m_guidesH;            // horizontal guides (virtual Y)
    struct GuideDrag {
        bool vertical = false;
        float pos = 0.0f;
    };
    std::optional<GuideDrag> m_guideDrag;    // guide being placed or moved

    QPointF m_hoverVirtual;                    // cursor in virtual coords (live previews)
    bool m_hoverInside = false;                // cursor inside the canvas
    bool m_hoverPressed = false;               // left mouse button held
    bool m_measureHeld = false;                // Alt held: measure selection<->hover

    // Last frame's camera snapshot: render() emits cameraChanged() on any delta
    // so the Editor dock's scrollbars follow the pan/zoom.
    float m_lastVw = 0.0f, m_lastVh = 0.0f;
    QSizeF m_lastViewportPx;
    float m_lastPanX = 0.0f, m_lastPanY = 0.0f, m_lastZoom = 0.0f;
    model::Widget* m_dragWidget = nullptr;     // widget being moved/resized by a left-drag
    model::WidgetPlacementXY m_dragStart;      // its placement when the drag began
    bool m_dragMoved = false;                  // did the drag actually change it?
    int m_resizeEdges = 0;                     // active resize-handle edge mask, 0 = move
    std::optional<render::Rect> m_selectedRect; // selected bounds (virtual), for handles

    // Multi-select: extra widgets beyond the primary selection (Ctrl+click /
    // marquee). They move with the drag and get their own outline.
    //
    // A vector, not a set: the order the widgets were added is the order the
    // inspector and the undo text report, and it has to be the same on two
    // runs. Sets are small (a person's selection), so the linear membership
    // test below costs nothing next to a layout pass.
    std::vector<model::Widget*> m_extraSelected;
    [[nodiscard]] bool canTransform(const model::Widget* widget) const;
    [[nodiscard]] bool isExtraSelected(const model::Widget* w) const {
        return std::ranges::find(m_extraSelected, w) != m_extraSelected.end();
    }
    bool m_keepExtrasOnce = false; // marquee just set extras: next setSelected keeps them
    struct DragItem {
        model::Widget* widget = nullptr;
        model::WidgetPlacementXY start;
    };
    std::vector<DragItem> m_dragItems;               // everything the current drag moves
    std::unordered_set<const model::Widget*> m_dragExclude; // drag set + descendants (no self-snap)
    // Shift-drag reparent: the widget under the cursor that would become the
    // new parent on release (orange outline while held).
    const model::Widget* m_reparentCandidate = nullptr;
    std::optional<render::Rect> m_reparentRect;
    float m_dragTotalX = 0.0f;                       // accumulated drag delta (virtual)
    float m_dragTotalY = 0.0f;
    std::optional<render::Rect> m_dragOrigRect;      // anchor bounds at drag start (snapping)
    std::vector<std::pair<bool, float>> m_snapLines; // active guides: {vertical?, position}
    bool m_marqueeActive = false;                    // left-drag on empty space
    QPointF m_marqueeStart;                          // virtual coords
    QPointF m_marqueeEnd;

    float m_zoom = 1.0f;
    float m_panX = 0.0f;
    float m_panY = 0.0f;
    bool m_fitPending = true;
    // A run's fit keeps fitting while the canvas is resized (a dock opening
    // under it, the window maximised), until the camera is moved by hand.
    bool m_fitFollowsViewport = false;
    bool m_fitSelectionPending = false; // resolved in render() once picks exist
    bool m_checkerBackground = false;   // View ▸ checkerboard canvas backdrop
    render::Wireframe m_wireframe = render::Wireframe::Shown; // View ▸ widget outlines

    // The floating selection pill (name + reorder buttons), a real QWidget in
    // screen space over the canvas; repositioned from render() via the queue.
    QWidget* m_pill = nullptr;
    QLabel* m_pillLabel = nullptr;
    QRect m_pillLastGeometry;
    QString m_pillLastText;
    void updateSelectionPill(const render::Layout& lay);
    QPointF m_lastMouse;
    QPointF m_rightPress;        // where the right button went down (logical px)
    bool m_rightDragged = false; // it has since travelled far enough to be a pan

    QElapsedTimer m_clock;  // drives animated-layer frame selection
    QTimer m_animTimer;     // repaints while animated layers are present
};

} // namespace aoui::app
