#include "app/RenderView.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include <QApplication>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMatrix4x4>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QStringList>
#include <QStringView>
#include <QTextLayout>
#include <QTextOption>
#include <QToolButton>
#include <QWheelEvent>
#include <rhi/qrhi.h>

#include "app/PakBrowserPanel.h"  // kPakEntryMime (the pak browser's drag payload)
#include "app/PrototypePalette.h" // kPrototypeMime (the palette drag payload)
#include "app/fading_indicator.h" // the zoom percentage, flashed over the canvas
#include "app/play_keys.h"        // controlKeyOf: Enter/Esc/Tab for a run
#include "app/tasks.h"
#include "base/job.h"
#include "emu/dnd.h"
#include "emu/input_journal.h"
#include "io/texture_dims.h" // the geometry that drag carries
#include "model/textures.h"
#include "model/widget.h"
#include "model/widget_layer_animated.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "render/arrange.h"
#include "render/button_state.h"
#include "render/canvas_style.h"
#include "render/draw_common.h"
#include "render/draw_pipes.h"
#include "render/draw_runs.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/overlay_geometry.h"
#include "render/scene_build.h"
#include "render/stylesheet.h"
#include "render/text.h"
#include "render/texture_image.h"

namespace aoui::app {

namespace {

// The vertex packing / pipeline / layer-resolution vocabulary is shared with
// the offscreen renderer (render/draw_common.h) so captures match the canvas.
using render::appendOutline;
using render::appendQuad;
using render::kFloatsPerVertex;
using render::kTiledFloatsPerVertex;
using render::LayerTexture;
using render::layerTexture;
using render::loadShader;

[[nodiscard]] int overlayFontPixels(qreal deviceScale) {
    constexpr double kLabelFontPx = 11.0;
    return std::max(8, static_cast<int>(std::lround(kLabelFontPx * deviceScale)));
}

[[nodiscard]] int overlayLabelHeight(const QFontMetrics& metrics) {
    constexpr int kLabelPadY = 4;
    constexpr int kLabelMaxH = 256;
    return std::clamp(metrics.height() + kLabelPadY, 1, kLabelMaxH);
}

constexpr qsizetype kTooltipMaxCodeUnits = 4096;

[[nodiscard]] QStringList tooltipLines(QStringView title, QStringView text, const QFont& font,
                                       qreal wrapWidth, qsizetype maxLines) {
    QStringList lines;
    QTextOption wrap;
    wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    auto remaining = kTooltipMaxCodeUnits;
    bool truncated = false;
    for (const auto source : {title, text}) {
        auto input = source.first(std::min(source.size(), remaining));
        const bool inputTruncated = input.size() < source.size();
        remaining -= input.size();
        if (inputTruncated && !input.isEmpty() && input.back().isHighSurrogate())
            input.chop(1);
        for (const auto paragraph : input.split(u'\n', Qt::SkipEmptyParts)) {
            if (paragraph.trimmed().isEmpty())
                continue;
            QTextLayout layout(paragraph.toString(), font);
            layout.setTextOption(wrap);
            layout.beginLayout();
            for (auto line = layout.createLine(); line.isValid(); line = layout.createLine()) {
                if (lines.size() == maxLines) {
                    truncated = true;
                    break;
                }
                line.setLineWidth(wrapWidth);
                lines.append(
                    paragraph.mid(line.textStart(), line.textLength()).trimmed().toString());
            }
            layout.endLayout();
            if (truncated)
                break;
        }
        if (truncated || inputTruncated) {
            truncated = true;
            break;
        }
    }
    if (truncated) {
        if (lines.size() == maxLines)
            lines.removeLast();
        lines.append(QStringLiteral("…"));
    }
    return lines;
}

// Resize handles around a selected widget: 8 around the bounds, each tagged with
// the edges it moves (left=1, right=2, top=4, bottom=8). The mask travels as an
// int because RenderView keeps the in-flight one in a member declared in the
// header, where this file-local enum is not visible.
enum class ResizeEdge : std::uint8_t { Left = 1, Right = 2, Top = 4, Bottom = 8 };

[[nodiscard]] constexpr int operator|(ResizeEdge a, ResizeEdge b) noexcept {
    return std::to_underlying(a) | std::to_underlying(b);
}
// Does an edge mask move this edge?
[[nodiscard]] constexpr bool carries(int mask, ResizeEdge e) noexcept {
    return (static_cast<unsigned>(mask) & std::to_underlying(e)) != 0;
}

struct Handle {
    int edges;
    float vx, vy; // centre in virtual coords
};
std::array<Handle, 8> handlesFor(const render::Rect& r) {
    const float xl = r.x, xm = r.x + r.w * 0.5f, xr = r.x + r.w;
    const float yt = r.y, ym = r.y + r.h * 0.5f, yb = r.y + r.h;
    return {{{.edges = ResizeEdge::Left | ResizeEdge::Top, .vx = xl, .vy = yt},
             {.edges = std::to_underlying(ResizeEdge::Top), .vx = xm, .vy = yt},
             {.edges = ResizeEdge::Right | ResizeEdge::Top, .vx = xr, .vy = yt},
             {.edges = std::to_underlying(ResizeEdge::Left), .vx = xl, .vy = ym},
             {.edges = std::to_underlying(ResizeEdge::Right), .vx = xr, .vy = ym},
             {.edges = ResizeEdge::Left | ResizeEdge::Bottom, .vx = xl, .vy = yb},
             {.edges = std::to_underlying(ResizeEdge::Bottom), .vx = xm, .vy = yb},
             {.edges = ResizeEdge::Right | ResizeEdge::Bottom, .vx = xr, .vy = yb}}};
}
} // namespace

RenderView::RenderView(QWidget* parent)
    : QRhiWidget(parent) {
    // Graphics backend: the AOUI_RHI env override (testing) wins, then the
    // persisted user choice (View ▸ Graphics backend; also set automatically
    // when the previous session crashed inside the driver — a real-world D3D11
    // in-driver crash is on record). "auto" keeps the QRhiWidget platform
    // default (D3D11 on Windows, OpenGL/Metal elsewhere).
    QByteArray api = qgetenv("AOUI_RHI");
    if (api.isEmpty())
        api = QSettings()
                  .value(QStringLiteral("ui/rhiBackend"), QStringLiteral("auto"))
                  .toString()
                  .toLatin1();
    if (api == "vulkan") setApi(QRhiWidget::Api::Vulkan);
    else if (api == "d3d11") setApi(QRhiWidget::Api::Direct3D11);
    else if (api == "d3d12") setApi(QRhiWidget::Api::Direct3D12);
    else if (api == "metal") setApi(QRhiWidget::Api::Metal);
    else if (api == "gl" || api == "opengl") setApi(QRhiWidget::Api::OpenGL);

    setSampleCount(4); // 4x MSAA -- smooth widget outlines / handles (clamps if unsupported)
    setFocusPolicy(Qt::ClickFocus); // clicking the canvas enables arrow-key nudging
    // Deliver mouseMoveEvent on a bare hover (no button held) so the live button
    // highlight tracks the cursor continuously -- the way the original redraws it
    // every frame. Without this, idle hover never fires: buttons only lit while
    // dragging and the highlight stuck where the cursor was last seen.
    setMouseTracking(true);
    setAcceptDrops(true); // palette prototypes drop onto the canvas

    // The floating selection pill: widget name + reorder buttons, hovering at
    // the selection's top-left in screen space (repositioned every frame).
    m_pill = new QWidget(this);
    m_pill->setAutoFillBackground(true);
    {
        QPalette pillPal = m_pill->palette();
        pillPal.setColor(QPalette::Window, pillPal.color(QPalette::ToolTipBase));
        pillPal.setColor(QPalette::WindowText, pillPal.color(QPalette::ToolTipText));
        m_pill->setPalette(pillPal);
        auto* box = new QHBoxLayout(m_pill);
        box->setContentsMargins(8, 1, 2, 1);
        box->setSpacing(2);
        m_pillLabel = new QLabel(m_pill);
        box->addWidget(m_pillLabel);
        const auto addButton = [&](const QString& text, const QString& tip, int delta) {
            auto* btn = new QToolButton(m_pill);
            btn->setText(text);
            btn->setAutoRaise(true);
            btn->setToolTip(tip);
            btn->setFocusPolicy(Qt::NoFocus);
            connect(btn, &QToolButton::clicked, this,
                    [this, delta] { emit reorderRequested(delta); });
            box->addWidget(btn);
        };
        addButton(QStringLiteral("↓"), tr("Move down among siblings (declaration order; stacking when priorities tie)"), -1);
        addButton(QStringLiteral("↑"), tr("Move up among siblings (declaration order; stacking when priorities tie)"), +1);
        m_pill->hide();
    }

    // Headless aids hooks (for verification screenshots).
    if (qEnvironmentVariableIsSet("AOUI_XRAY"))
        m_xray = true;
    // AOUI_MEASURE=1 holds the Alt measurement overlay on (with AOUI_SELECT +
    // AOUI_HOVER it screenshots the selection<->hover distances headlessly).
    if (qEnvironmentVariableIsSet("AOUI_MEASURE"))
        m_measureHeld = true;
    const QByteArray bs = qgetenv("AOUI_BUTTONSTATE");
    if (bs == "highlighted") m_buttonState = render::ButtonStateSel::Highlighted;
    else if (bs == "pushed") m_buttonState = render::ButtonStateSel::Pushed;
    else if (bs == "pushedhl") m_buttonState = render::ButtonStateSel::PushedHighlighted;
    else if (bs == "disabled") m_buttonState = render::ButtonStateSel::Disabled;
    if (const QByteArray res = qgetenv("AOUI_RES"); res.contains('x')) {
        const qsizetype sep = res.indexOf('x');
        const int w = res.left(sep).toInt();
        const int h = res.mid(sep + 1).toInt();
        if (w > 0 && h > 0)
            m_forcedRes = QSize(w, h);
    }

    m_clock.start();
    m_animTimer.setInterval(std::chrono::milliseconds{33}); // ~30 fps while animated layers play
    connect(&m_animTimer, &QTimer::timeout, this, [this] { update(); });
}

RenderView::~RenderView() = default;

QPointF RenderView::toVirtual(QPointF logicalPos) const {
    const QPointF p = logicalPos * devicePixelRatioF();
    return {(p.x() - static_cast<double>(m_panX)) / static_cast<double>(m_zoom),
            (p.y() - static_cast<double>(m_panY)) / static_cast<double>(m_zoom)};
}

emu::CursorOutside RenderView::cursorOutside(QPointF logicalPos) const {
    const bool inside = logicalPos.x() >= 0.0 && logicalPos.x() < width() &&
                        logicalPos.y() >= 0.0 && logicalPos.y() < height();
    return inside ? emu::CursorOutside::No : emu::CursorOutside::Yes;
}

void RenderView::setInputMode(InputMode mode) {
    if (m_inputMode == mode)
        return;
    // Both the gesture and the hover belong to the mode being left.
    if (std::exchange(m_inputMode, mode) == InputMode::Play) {
        emit playPointerCancelled();
        emit playCursorLeft();
    }
    // Any gesture in flight belonged to the mode being left: a half-finished
    // drag would otherwise commit a placement change into a run, or a
    // marquee rectangle would linger over the running addon.
    cancelGesture();
    applyCursor();
    update();
}

void RenderView::cancelGesture() {
    // A drag moves the widgets live and files its undo command on release.
    // One cut short never gets there, so leaving them moved would be an edit
    // the undo stack never heard of: they go back to where the press found
    // them. A guide in hand is put down, as a release would put it.
    if (m_dragWidget != nullptr && m_dragMoved) {
        if (m_resizeEdges == 0)
            for (const DragItem& item : m_dragItems)
                item.widget->Placement = item.start;
        m_dragWidget->Placement = m_dragStart;
    }
    m_dragWidget = nullptr;
    m_dragItems.clear();
    m_dragExclude.clear();
    m_dragOrigRect.reset();
    m_dragMoved = false;
    m_resizeEdges = 0;
    m_reparentCandidate = nullptr;
    m_reparentRect.reset();
    m_marqueeActive = false;
    m_hoverPressed = false;
    m_snapLines.clear();
    endGuideDrag();
}

bool RenderView::gestureInFlight() const {
    return m_dragWidget != nullptr || m_guideDrag.has_value() || m_marqueeActive ||
           m_reparentRect.has_value();
}

std::optional<QPointF> RenderView::pickPointOf(const model::Widget* target) const {
    for (const render::Pick& pick : m_picks) {
        if (pick.widget != target)
            continue;
        const auto [cx, cy] = render::centreOf(pick.rect);
        if (render::pickAt(m_picks, cx, cy) != target)
            return std::nullopt; // something lies over its centre
        const QPointF device(static_cast<qreal>(m_panX + cx * m_zoom),
                             static_cast<qreal>(m_panY + cy * m_zoom));
        return device / devicePixelRatioF();
    }
    return std::nullopt;
}

void RenderView::setRunCursor(std::optional<QCursor> cursor) {
    m_runCursor = std::move(cursor);
    applyCursor();
}

void RenderView::applyCursor() {
    if (m_inputMode == InputMode::Play && m_runCursor.has_value())
        setCursor(*m_runCursor);
    else
        unsetCursor();
}

void RenderView::setRoot(model::Widget* root) {
    // A root swap means the previous document's object graph is destroyed, so
    // EVERY pointer into it must go. The texture caches are keyed by the old
    // graph's addresses (a new object reusing a freed address would silently
    // hit a stale entry), and the selection/pick/drag state is dereferenced by
    // the next paint and the mouse handlers -- a widget selected in the
    // previous addon surviving here was the field-reported crash at address 0
    // (dynamic_cast on the freed object -> call through garbage).
    for (auto& [w, tt] : m_textTextures)
        m_texSrbs.erase(tt.tex.get());
    m_textTextures.clear();
    for (auto& [tex, qtex] : m_textures)
        m_texSrbs.erase(qtex.get());
    m_textures.clear();
    m_failed.clear();
    ++m_textureGeneration;
    m_pendingTextures.clear();
    m_decoded.clear();
    m_decoding = false;

    m_selected = nullptr;
    m_selectedRect.reset();
    m_extraSelected.clear();
    m_keepExtrasOnce = false;
    m_picks.clear();
    m_dragWidget = nullptr;
    m_dragItems.clear();
    m_dragExclude.clear();
    m_dragOrigRect.reset();
    m_dragMoved = false;
    m_resizeEdges = 0;
    m_snapLines.clear();
    m_marqueeActive = false;
    m_guideDrag.reset();
    m_hoverPressed = false;
    m_reparentCandidate = nullptr;
    m_reparentRect.reset();

    m_root = root;
    m_fitPending = true;
    update();
}

void RenderView::setSelected(model::XdbObject* object) {
    m_selected = object;
    // A fresh primary selection normally drops the multi-select set -- except
    // right after a marquee, which sets extras and then picks the primary.
    if (m_keepExtrasOnce)
        m_keepExtrasOnce = false;
    else
        m_extraSelected.clear();
    if (auto* w = dynamic_cast<model::Widget*>(object))
        std::erase(m_extraSelected, w);
    update();
    // Unconditionally, even when the set was already empty: the primary has
    // just changed, and the multi-selection a listener holds is (primary +
    // extras) -- an unchanged extras set with a new primary is a new selection.
    emit selectionSetChanged();
}

void RenderView::setTextContext(render::TextContext context) {
    m_textContext = std::move(context);
    update();
}

void RenderView::setTextStyles(const render::StyleSheet& styles) {
    m_textContext.styles = styles;
    update();
}

void RenderView::arrangeSelection(render::ArrangeOp op) {
    // Collect the selected widgets that were actually laid out this frame, in a
    // stable order (primary first), and note the primary's index as the same-size
    // anchor. The rect comes from the last layout's picks (first occurrence).
    const auto rectOf = [&](const model::Widget* w) -> const render::Rect* {
        for (const render::Pick& p : m_picks)
            if (p.widget == w)
                return &p.rect;
        return nullptr;
    };
    std::vector<model::Widget*> widgets;
    std::vector<render::Rect> rects;
    int anchor = -1;
    auto* primary = dynamic_cast<model::Widget*>(m_selected);
    const auto consider = [&](model::Widget* w) {
        if (!canTransform(w) || std::ranges::find(widgets, w) != widgets.end())
            return;
        const render::Rect* r = rectOf(w);
        if (r == nullptr)
            return;
        if (w == primary)
            anchor = static_cast<int>(widgets.size());
        widgets.push_back(w);
        rects.push_back(*r);
    };
    consider(primary);
    for (model::Widget* w : m_extraSelected)
        consider(w);
    if (widgets.size() < 2)
        return;
    if (anchor < 0)
        anchor = 0;

    const std::vector<render::ArrangeDelta> deltas = render::arrangeDeltas(rects, op, anchor);
    constexpr float kEps = 0.01f; // ignore sub-hundredth-pixel deltas (no-op undo noise)
    std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>> before;
    // arrangeDeltas answers one delta per rect, and the rects were pushed
    // alongside the widgets -- zip is that pairing without a shared index.
    for (const auto& [d, widget] : std::views::zip(deltas, widgets)) {
        if (std::abs(d.dx) < kEps && std::abs(d.dy) < kEps && std::abs(d.dw) < kEps &&
            std::abs(d.dh) < kEps)
            continue;
        before.emplace_back(widget, widget->Placement);
        if (std::abs(d.dx) >= kEps)
            render::moveAxis(widget->Placement.X, d.dx);
        if (std::abs(d.dy) >= kEps)
            render::moveAxis(widget->Placement.Y, d.dy);
        if (std::abs(d.dw) >= kEps)
            render::resizeHighEdge(widget->Placement.X, d.dw);
        if (std::abs(d.dh) >= kEps)
            render::resizeHighEdge(widget->Placement.Y, d.dh);
    }
    if (before.empty())
        return;
    emit placementsChanged(before); // one undo step for the whole selection
    update();
}

void RenderView::setRepeatPreview(bool on, int count) {
    m_repeatPreview = on;
    m_repeatCount = count;
    update();
}

void RenderView::setXRay(bool on) {
    m_xray = on;
    update();
}

void RenderView::setIsolate(bool on) {
    m_isolate = on;
    update();
}

void RenderView::setVirtualResolution(QSize size) {
    m_forcedRes = size;
    m_fitPending = true; // re-fit to the new canvas
    update();
}

void RenderView::setRunScreen(std::optional<RunScreen> screen) {
    m_runScreen = screen;
    m_fitPending = true;
    update();
}

void RenderView::setButtonState(render::ButtonStateSel s) {
    m_buttonState = s;
    update();
}

void RenderView::setRunHooks(render::RunHooks hooks) {
    m_runHooks = std::move(hooks);
    update();
}

void RenderView::setClipPolicy(render::LayoutOptions::ClipPolicy policy) {
    if (m_clipPolicy == policy)
        return;
    m_clipPolicy = policy;
    update();
}

void RenderView::setVisibilityPolicy(render::LayoutOptions::VisibilityPolicy policy) {
    if (m_visibilityPolicy == policy)
        return;
    m_visibilityPolicy = policy;
    update();
}

void RenderView::setTooltipSource(std::function<RunTooltip()> source) {
    m_tooltip = std::move(source);
    update();
}

void RenderView::setGridVisible(bool on) {
    m_gridVisible = on;
    update();
}

void RenderView::setGridStep(int step) {
    m_gridStep = std::max(1, step);
    update();
}

void RenderView::setGuidesVisible(bool on) {
    m_guidesVisible = on;
    update();
}

void RenderView::setEditorFlags(QSet<const model::Widget*> hidden,
                                QSet<const model::Widget*> locked) {
    // Arrow keys and resize handles work on the selection directly, even
    // between frames or when drilling into a subtree below a locked parent.
    // Resolve the inherited locks once per change, including prototypes.
    std::vector<const model::Widget*> pending(locked.cbegin(), locked.cend());
    while (!pending.empty()) {
        const auto* parent = pending.back();
        pending.pop_back();
        for (const auto& child : render::effectiveChildren(*parent))
            if (!locked.contains(child.widget)) {
                locked.insert(child.widget);
                pending.push_back(child.widget);
            }
    }
    if (m_editorHidden != hidden || m_editorLocked != locked) {
        m_picks.clear(); // the next frame will pick with the new flags
        m_selectedRect.reset();
    }
    m_editorHidden = std::move(hidden);
    m_editorLocked = std::move(locked);
    update();
}

bool RenderView::canTransform(const model::Widget* widget) const {
    return m_inputMode == InputMode::Edit && widget != nullptr && !widget->isIngame &&
           !m_editorLocked.contains(widget);
}

void RenderView::fitAll() {
    m_fitPending = true;
    update();
}

void RenderView::fitSelection() {
    m_fitSelectionPending = true;
    update();
}

void RenderView::setWireframe(render::Wireframe wireframe) {
    m_wireframe = wireframe;
    update();
}

void RenderView::setCheckerBackground(bool on) {
    m_checkerBackground = on;
    update();
}

std::vector<render::Rect> RenderView::selectionRects() const {
    std::vector<render::Rect> out;
    const auto* primary = dynamic_cast<const model::Widget*>(m_selected);
    for (const render::Pick& p : m_picks)
        if (p.widget == primary) {
            out.push_back(p.rect);
            break;
        }
    for (const render::Pick& p : m_picks)
        if (p.widget != primary && isExtraSelected(p.widget))
            out.push_back(p.rect);
    return out;
}

const std::vector<model::Widget*>& RenderView::extraSelection() const {
    // The set as it stands, in the order the widgets joined it. NOT ordered by
    // the last frame's picks: headless there is no frame at all, and an answer
    // derived from the picks would come back empty exactly where the canvas
    // has not painted yet -- which is every probe, and every moment between
    // loading an addon and the first frame.
    return m_extraSelected;
}

void RenderView::setExtraSelection(const std::vector<model::Widget*>& extras) {
    m_extraSelected.clear();
    const auto* primary = dynamic_cast<const model::Widget*>(m_selected);
    // `w` stays a pointer-to-mutable for the same reason as in the marquee
    // below: it is going into a vector<model::Widget*>
    // (см. docs/guideline-exceptions.md#20).
    // NOLINTNEXTLINE(misc-const-correctness)
    for (model::Widget* const w : extras)
        if (w != nullptr && w != primary && !isExtraSelected(w))
            m_extraSelected.push_back(w);
    update();
    emit selectionSetChanged();
}

void RenderView::setZoom(float zoom) {
    const float nz = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (nz == m_zoom)
        return;
    // Anchor on the middle of the viewport. Before the first frame there is no
    // measured viewport yet; the widget's own size in device pixels is the same
    // thing the frame will measure.
    const QSizeF vp =
        m_lastViewportPx.isEmpty() ? QSizeF(size()) * devicePixelRatioF() : m_lastViewportPx;
    const auto cx = static_cast<float>(vp.width() / 2.0);
    const auto cy = static_cast<float>(vp.height() / 2.0);
    m_panX = cx - (cx - m_panX) * (nz / m_zoom);
    m_panY = cy - (cy - m_panY) * (nz / m_zoom);
    m_zoom = nz;
    m_fitPending = false; // an explicit zoom outranks a pending fit
    m_fitFollowsViewport = false;
    flashZoom();
    update();
}

void RenderView::flashZoom() {
    // Percent, and no decimals: the number is read at a glance while it fades,
    // and 150 says what 150.0 says.
    fading::showText(this, tr("Zoom: %1%").arg(std::lround(m_zoom * 100.0f)),
                     QStringLiteral("zoomIndicator"));
}

void RenderView::centerOn(QPointF virtualPos) {
    const QSizeF vp =
        m_lastViewportPx.isEmpty() ? QSizeF(size()) * devicePixelRatioF() : m_lastViewportPx;
    m_panX = static_cast<float>(vp.width() / 2.0 - virtualPos.x() * static_cast<double>(m_zoom));
    m_panY = static_cast<float>(vp.height() / 2.0 - virtualPos.y() * static_cast<double>(m_zoom));
    m_fitPending = false;
    m_fitFollowsViewport = false;
    update();
}

void RenderView::updateSelectionPill(const render::Layout& lay) {
    const auto* w = dynamic_cast<const model::Widget*>(m_selected);
    // The pill is a real child widget, not painted geometry, so it has to be
    // hidden rather than skipped -- and during a run it must be, for the same
    // reason as the rest of the chrome: it names a widget of the DOCUMENT, and
    // its two arrows reorder that widget. A run's canvas shows neither.
    if (!canTransform(w) || !lay.selected.has_value()) {
        if (m_pill->isVisible())
            QMetaObject::invokeMethod(m_pill, &QWidget::hide, Qt::QueuedConnection);
        return;
    }
    const auto sv = w->xdbType();
    const QString type = QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
    const QString text = w->Name.empty()
                             ? type
                             : QStringLiteral("%1 — %2").arg(
                                   QString::fromStdString(w->Name), type);
    const auto dpr = static_cast<float>(devicePixelRatioF());
    const render::Rect r = *lay.selected;
    const int x = static_cast<int>((m_panX + r.x * m_zoom) / dpr);
    int y = static_cast<int>((m_panY + r.y * m_zoom) / dpr) - m_pill->height() - 2;
    if (y < 0) // flip below when clipped
        y = static_cast<int>((m_panY + (r.y + r.h) * m_zoom) / dpr) + 2;
    const QRect geometry(QPoint(x, y), m_pill->sizeHint());
    if (geometry == m_pillLastGeometry && text == m_pillLastText && m_pill->isVisible())
        return;
    m_pillLastGeometry = geometry;
    m_pillLastText = text;
    // Queued: render() runs inside the paint cycle — widget moves wait it out.
    QMetaObject::invokeMethod(
        this,
        [this, geometry, text] {
            m_pillLabel->setText(text);
            m_pill->setGeometry(geometry);
            m_pill->show();
            m_pill->raise();
        },
        Qt::QueuedConnection);
}

void RenderView::setGuides(std::vector<float> vertical, std::vector<float> horizontal) {
    m_guidesV = std::move(vertical);
    m_guidesH = std::move(horizontal);
    update();
}

void RenderView::clearGuides() {
    if (m_guidesV.empty() && m_guidesH.empty())
        return;
    m_guidesV.clear();
    m_guidesH.clear();
    emit guidesEdited();
    update();
}

void RenderView::beginGuideDrag(GuideAxis axis) {
    if (!m_guidesVisible)
        return; // hidden guides would commit invisibly — refuse the drag
    m_guideDrag = GuideDrag{.vertical = axis == GuideAxis::Vertical,
                            .pos = std::numeric_limits<float>::quiet_NaN()};
    update();
}

void RenderView::updateGuideDrag(float virtualPos, QPointF cursorVirtual) {
    if (!m_guideDrag)
        return;
    m_guideDrag->pos = virtualPos;
    m_hoverVirtual = cursorVirtual; // the coordinate label follows the cursor
    update();
}

void RenderView::endGuideDrag() {
    if (!m_guideDrag)
        return;
    const GuideDrag drag = *m_guideDrag;
    m_guideDrag.reset();
    // Commit only when the guide lands inside the virtual canvas; a drag back
    // over the ruler (or off the far edge) drops it.
    const float extent = drag.vertical ? m_lastVw : m_lastVh;
    if (!std::isnan(drag.pos) && drag.pos >= 0.0f && drag.pos <= extent)
        (drag.vertical ? m_guidesV : m_guidesH).push_back(drag.pos);
    emit guidesEdited();
    update();
}

const model::Widget* RenderView::simulateHoverOnWidget(const model::Widget* target) {
    for (const render::Pick& p : m_picks) {
        if (p.widget != target)
            continue;
        const auto [cx, cy] = render::centreOf(p.rect);
        const model::Widget* hit = render::pickAt(m_picks, cx, cy);
        m_hoverVirtual = QPointF(static_cast<qreal>(cx), static_cast<qreal>(cy));
        m_hoverInside = true;
        m_hoverPressed = false;
        update();
        return hit;
    }
    return nullptr;
}

void RenderView::releaseResources() {
    releaseRhiResources();
}

void RenderView::releaseRhiResources() {
    // Pipelines and shader-resource-bindings first, then the buffers/textures
    // they reference. Everything frees while the (still-live) QRhi is current.
    m_pipelines = {};
    m_texSrbs.clear();
    m_retiredSrbs.clear();
    m_srb.reset();
    m_texSrbTpl.reset();
    m_vbuf.reset();
    m_ubuf.reset();
    m_tiledVbuf.reset();
    m_sampler.reset();
    m_textures.clear();
    m_textTextures.clear();
    m_labelTextures.clear();
    m_retiredTextures.clear();
    m_dummyTex.reset();
    m_failed.clear();
    ++m_textureGeneration;
    m_pendingTextures.clear();
    m_decoded.clear();
    m_decoding = false;
    m_rhi = nullptr;
}

void RenderView::initialize(QRhiCommandBuffer*) {
    if (m_rhi != rhi()) {
        releaseRhiResources(); // drop the old QRhi's resources, then rebuild below
        m_rhi = rhi();
    }
    if (m_rhi == nullptr || renderTarget() == nullptr)
        return; // mid-reparent: nothing to build against yet
    if (m_pipelines.at(std::to_underlying(render::DrawPipe::Color)) != nullptr)
        return;

    const int sampleCount = renderTarget()->sampleCount(); // the widget's MSAA count

    m_vbuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, render::kVertexBytes));
    m_vbuf->create();
    m_ubuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    m_ubuf->create();
    m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_sampler->create();
    m_dummyTex.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    m_dummyTex->create();

    m_srb.reset(m_rhi->newShaderResourceBindings());
    m_srb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
        0, QRhiShaderResourceBinding::VertexStage, m_ubuf.get())});
    m_srb->create();

    m_texSrbTpl.reset(m_rhi->newShaderResourceBindings());
    m_texSrbTpl->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, m_ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                  m_dummyTex.get(), m_sampler.get()),
    });
    m_texSrbTpl->create();

    m_tiledVbuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, render::kVertexBytes));
    m_tiledVbuf->create();

    // Every quad kind in every blend mode; the tiled pipelines reuse the
    // per-texture tex SRBs (same binding layout, params come in as attributes).
    m_pipelines = render::makeDrawPipelines({
        .rhi = m_rhi,
        .vert = loadShader(QStringLiteral(":/shaders/shape.vert.qsb")),
        .colorFrag = loadShader(QStringLiteral(":/shaders/color.frag.qsb")),
        .texFrag = loadShader(QStringLiteral(":/shaders/tex.frag.qsb")),
        .colorSrb = m_srb.get(),
        .texSrbTemplate = m_texSrbTpl.get(),
        .renderPass = renderTarget()->renderPassDescriptor(),
        .sampleCount = sampleCount,
    });
}

std::unique_ptr<QRhiTexture> RenderView::newCreatedTexture(QSize size) {
    std::unique_ptr<QRhiTexture> texture{m_rhi->newTexture(QRhiTexture::RGBA8, size)};
    if (!texture->create())
        return nullptr;
    return texture;
}

// Batch the misses from a single frame. Only the GUI thread sees the keys
// (identities inside the live graph) or touches QRhi.
void RenderView::decodeTextures(unsigned generation) {
    if (generation != m_textureGeneration)
        return;
    const auto decoded = std::make_shared<std::vector<QImage>>();
    std::vector<std::shared_ptr<model::UITexture>> sources;
    std::vector<const model::UITexture*> keys;
    for (const auto& [key, source] : m_pendingTextures) {
        keys.push_back(key);
        sources.push_back(source);
    }
    schedule(this,
             {.title = tr("Loading textures…"),
              .work =
                  [decoded, sources = std::move(sources)](base::Job& job) {
                      for (const auto& source : sources) {
                          if (job.canceled())
                              return;
                          job.report(QString::fromStdString(source->binaryFile),
                                     static_cast<int>(decoded->size()),
                                     static_cast<int>(sources.size()));
                          auto image = render::loadTextureImage(*source);
                          decoded->push_back(image ? image->convertToFormat(QImage::Format_RGBA8888)
                                                   : QImage{});
                      }
                  },
              .ready =
                  [this, decoded, keys, generation] {
                      if (generation != m_textureGeneration)
                          return;
                      for (auto&& [key, image] : std::views::zip(keys, *decoded)) {
                          if (image.isNull())
                              m_failed.insert(key);
                          else
                              m_decoded.emplace(key, std::move(image));
                      }
                      m_decoding = false;
                      m_pendingTextures.clear();
                      update();
                  },
              .aborted =
                  [this, generation] {
                      if (generation == m_textureGeneration) {
                          for (const auto& [key, _] : m_pendingTextures)
                              m_failed.insert(key);
                          m_decoding = false;
                          m_pendingTextures.clear();
                      }
                  },
              .key = QStringLiteral("canvasTextures")});
}

QRhiTexture* RenderView::textureFor(const model::UITexture* tex, QRhiResourceUpdateBatch* batch) {
    if (tex == nullptr)
        return nullptr;
    if (const auto it = m_textures.find(tex); it != m_textures.end())
        return it->second.get();
    if (m_failed.count(tex) != 0)
        return nullptr;
    // Throttle first-frame floods: a texture-heavy addon (Cartographer: 326)
    // otherwise lands hundreds of uploads in ONE update batch, which real
    // drivers choke on. The widget draws as a colored quad this frame and the
    // texture arrives on one of the next frames (render() reschedules itself).
    if (m_uploadsThisFrame >= kMaxTextureUploadsPerFrame) {
        m_uploadsPending = true;
        return nullptr;
    }
    std::optional<QImage> img;
    if (Tasks::current() && !dynamic_cast<const render::ImageTexture*>(tex)) {
        const auto ready = m_decoded.extract(tex);
        if (ready.empty()) {
            if (!m_decoding && !m_pendingTextures.contains(tex) && m_pendingTextures.size() < 64) {
                if (m_pendingTextures.empty()) {
                    QTimer::singleShot(0, this, [this, generation = m_textureGeneration] {
                        if (generation == m_textureGeneration) {
                            m_decoding = true;
                            decodeTextures(generation);
                        }
                    });
                }
                m_pendingTextures.emplace(tex, std::make_shared<model::UITexture>(*tex));
            }
            return nullptr;
        }
        img = std::move(ready.mapped());
    } else {
        img = render::loadTextureImage(*tex);
    }
    ++m_uploadsThisFrame;
    if (!img) {
        m_failed.insert(tex);
        return nullptr;
    }

    const QImage rgba = img->convertToFormat(QImage::Format_RGBA8888);
    // A texture the backend refused is marked failed and falls back to a quad.
    std::unique_ptr<QRhiTexture> owned = newCreatedTexture(rgba.size());
    if (!owned) {
        m_failed.insert(tex);
        return nullptr;
    }
    QRhiTexture* const qtex = owned.get();
    batch->uploadTexture(qtex, rgba);

    m_texSrbs.emplace(qtex, render::makeTextureSrb(m_rhi, m_ubuf.get(), m_sampler.get(), qtex));
    m_textures.emplace(tex, std::move(owned));
    return qtex;
}

// Rasterize a text widget's resolved text into a glyph texture (QPainter does
// the layout/wrapping/alignment), cached per widget and rebuilt only when the
// text, style, or target size changes. Its SRB joins m_texSrbs so the textured
// pass can draw it like any other texture.
QRhiTexture* RenderView::textTextureFor(const model::Widget* widget,
                                        const render::ResolvedText& text, float rectW, float rectH,
                                        float scale, QRhiResourceUpdateBatch* batch) {
    // Rasterize at device resolution (size and font scaled by the zoom) so the
    // glyphs land 1:1 on screen and stay crisp instead of being a downscaled
    // virtual-size bitmap.
    const int wPx = std::clamp(static_cast<int>(std::lround(rectW * scale)), 1, 4096);
    const int hPx = std::clamp(static_cast<int>(std::lround(rectH * scale)), 1, 4096);
    const int fontPx = std::max(
        1, static_cast<int>(std::lround(static_cast<float>(text.style.pixelSize) * scale)));
    // Row boundaries and styles can change while joined text stays identical.
    const auto hashBlock = [](std::size_t seed, const render::ResolvedText& block) {
        const auto& style = block.style;
        seed = qHashMulti(seed, block.text, style.families.join(u','), style.pixelSize,
                          style.color.rgba(), static_cast<int>(style.alignX | style.alignY),
                          style.wrap, style.outline, style.shadow, style.bold, style.italic,
                          style.lineSpacing, style.showClippedSymbol, style.showClippedLine,
                          style.ellipsis);
        for (const auto& span : block.spans)
            seed = qHashMulti(seed, span.start, span.length, span.style.families.join(u','),
                              span.style.pixelSize, span.style.color.rgba(), span.style.bold,
                              span.style.italic);
        return seed;
    };
    auto key = hashBlock(
        qHashMulti(0, wPx, hPx, scale, text.rowInterval, text.rowExtent.value_or(-1.0F)), text);
    for (const auto& row : text.rows)
        key = hashBlock(key, row);
    const auto it = m_textTextures.find(TextKey{.widget = widget, .wPx = wPx, .hPx = hPx});
    if (it != m_textTextures.end()) {
        it->second.lastUsedFrame = m_frameIndex;
        if (it->second.key == key && it->second.text == text.text &&
            it->second.fontPx == fontPx)
            return it->second.tex.get();
    }

    // New glyph textures count against the same per-frame upload cap as layer
    // textures (see textureFor) — a text-heavy first frame floods drivers too.
    if (m_uploadsThisFrame >= kMaxTextureUploadsPerFrame) {
        m_uploadsPending = true;
        return it != m_textTextures.end() ? it->second.tex.get() : nullptr;
    }
    ++m_uploadsThisFrame;

    const QImage rgba = render::rasterizeTextImage(text, wPx, hPx, scale);

    // RETIRE the previous texture/SRB for this instance instead of destroying
    // them: this frame's update batch may already reference them (that dangling
    // entry is exactly the driver crash the field reports symbolized to).
    if (it != m_textTextures.end()) {
        if (const auto srbIt = m_texSrbs.find(it->second.tex.get()); srbIt != m_texSrbs.end()) {
            m_retiredSrbs.push_back(std::move(srbIt->second));
            m_texSrbs.erase(srbIt);
        }
        m_retiredTextures.push_back(std::move(it->second.tex));
        m_textTextures.erase(it);
    }
    std::unique_ptr<QRhiTexture> owned = newCreatedTexture(rgba.size());
    if (!owned) // strict backends reject an over-large glyph texture
        return nullptr;
    QRhiTexture* const qtex = owned.get();
    batch->uploadTexture(qtex, rgba);
    m_texSrbs.emplace(qtex, render::makeTextureSrb(m_rhi, m_ubuf.get(), m_sampler.get(), qtex));
    TextTexture tt;
    tt.tex = std::move(owned);
    tt.key = key;
    tt.text = text.text;
    tt.fontPx = fontPx;
    tt.lastUsedFrame = m_frameIndex;
    return m_textTextures.emplace(TextKey{.widget = widget, .wPx = wPx, .hPx = hPx}, std::move(tt))
        .first->second.tex.get();
}

QRhiTexture* RenderView::labelTextureFor(const QString& label, QRhiResourceUpdateBatch* batch) {
    // Overlay labels keep a constant on-screen size: rasterized at device
    // resolution (dpr only, zoom-independent) and drawn as a quad whose
    // virtual size is the pixel size divided by the zoom.
    const int fontPx = overlayFontPixels(devicePixelRatioF());
    const auto it = m_labelTextures.find(label);
    if (it != m_labelTextures.end()) {
        it->second.lastUsedFrame = m_frameIndex;
        if (it->second.fontPx == fontPx)
            return it->second.tex.get();
    }
    if (m_uploadsThisFrame >= kMaxTextureUploadsPerFrame) {
        m_uploadsPending = true;
        return it != m_labelTextures.end() ? it->second.tex.get() : nullptr;
    }
    ++m_uploadsThisFrame;

    render::ResolvedText rt;
    rt.text = label;
    rt.valid = true;
    rt.style.pixelSize = fontPx;
    rt.style.color = QColor(255, 235, 235);
    rt.style.alignX = Qt::AlignHCenter;
    rt.style.alignY = Qt::AlignVCenter;
    rt.style.shadow = true;
    constexpr int kLabelPadX = 8; // breathing room around the glyphs (device px)
    constexpr int kLabelMaxW = 1024; // sanity clamp; labels are short numbers
    QFont f = font();
    f.setPixelSize(fontPx);
    const QFontMetrics fm(f);
    const int wPx = std::clamp(fm.horizontalAdvance(label) + kLabelPadX, 1, kLabelMaxW);
    const int hPx = overlayLabelHeight(fm);
    const QImage rgba = render::rasterizeTextImage(rt, wPx, hPx, 1.0f);

    // Same retire discipline as textTextureFor: the replaced texture may
    // still sit in the current frame's not-yet-consumed update batch.
    if (it != m_labelTextures.end()) {
        if (const auto srbIt = m_texSrbs.find(it->second.tex.get()); srbIt != m_texSrbs.end()) {
            m_retiredSrbs.push_back(std::move(srbIt->second));
            m_texSrbs.erase(srbIt);
        }
        m_retiredTextures.push_back(std::move(it->second.tex));
        m_labelTextures.erase(it);
    }
    std::unique_ptr<QRhiTexture> owned = newCreatedTexture(rgba.size());
    if (!owned)
        return nullptr;
    QRhiTexture* const qtex = owned.get();
    batch->uploadTexture(qtex, rgba);
    m_texSrbs.emplace(qtex, render::makeTextureSrb(m_rhi, m_ubuf.get(), m_sampler.get(), qtex));
    TextTexture tt;
    tt.tex = std::move(owned);
    tt.text = label;
    tt.fontPx = fontPx;
    tt.lastUsedFrame = m_frameIndex;
    return m_labelTextures.emplace(label, std::move(tt)).first->second.tex.get();
}

void RenderView::fitView(const render::Rect& box, float pxW, float pxH) {
    if (box.w <= 0 || box.h <= 0)
        return;
    const render::Camera cam = render::fitCamera(box, pxW, pxH);
    m_zoom = cam.zoom;
    m_panX = cam.panX;
    m_panY = cam.panY;
    m_fitPending = false;
}

QSizeF RenderView::virtualSize(QSize px) const {
    // A run lays its graph out in its own virtual screen and picks clicks in
    // it; the canvas drawing the same graph in a different one put every
    // right- or bottom-anchored window somewhere other than where its clicks
    // landed. While a run is shown, its screen is the only one.
    if (m_runScreen.has_value())
        return m_runScreen->virtualSize;
    const auto pxW = static_cast<float>(px.width());
    const auto pxH = static_cast<float>(px.height());
    if (m_forcedRes.width() > 0 && m_forcedRes.height() > 0)
        return {static_cast<qreal>(m_forcedRes.width()), static_cast<qreal>(m_forcedRes.height())};
    const float ratio = pxH > 0 ? pxW / pxH : 1.0f;
    // The canvas extent is float arithmetic; QSizeF widens the result, not the
    // operands (the explicit cast keeps that promotion where it happens).
    if (ratio > 1.25f)
        return {static_cast<qreal>(1024.0f * ratio), 1024.0};
    return {1280.0, static_cast<qreal>(1280.0f / ratio)};
}

void RenderView::recycleFrameResources() {
    // Previous frame's batch is consumed by now: textures retired during it can
    // finally die, and glyph textures unused for a couple of frames (stale zoom
    // levels after wheel zooming) are collected the same way.
    m_retiredTextures.clear();
    m_retiredSrbs.clear();
    for (auto it = m_textTextures.begin(); it != m_textTextures.end();) {
        if (it->second.lastUsedFrame + 2 <= m_frameIndex) {
            m_texSrbs.erase(it->second.tex.get());
            it = m_textTextures.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_labelTextures.begin(); it != m_labelTextures.end();) {
        if (it->second.lastUsedFrame + 2 <= m_frameIndex) {
            m_texSrbs.erase(it->second.tex.get());
            it = m_labelTextures.erase(it);
        } else {
            ++it;
        }
    }
}

// One frame while it is being built: what render() used to keep in locals, so
// that its phases can be named functions. Lives for one call of render().
struct RenderView::FrameBuild {
    QRhiResourceUpdateBatch* batch = nullptr;
    float pxW = 0.0f; // the target, in device pixels
    float pxH = 0.0f;
    float vw = 0.0f; // the virtual canvas
    float vh = 0.0f;
    bool forcedRes = false;
    // Whether the editor's own furniture is drawn (never during a run), and
    // whether X-Ray applies -- see beginFrame.
    bool chrome = false;
    bool xray = false;
    qint64 elapsedMs = 0;
    bool sawAnimated = false;
    // One run list in the widget tree's order (render/draw_runs.h), exactly as
    // OffscreenRenderer builds it: the backdrop and the wireframe beneath, every
    // fill and text as the layout ordered them, then the editor's overlays.
    render::FrameVertices frame;
    render::LayoutOptions layoutOpt;
    render::Layout lay;
    // The hairline of the wireframe and of the overlays; set once the camera
    // has settled (settleCamera), because it is a device pixel over the zoom.
    float thin = 0.0f;
    quint32 chromeFirst = 0; // where the overlay run starts in frame.plain
    std::vector<std::pair<QString, QPointF>> pendingLabels; // text + centre (virtual)
};

void RenderView::layOutForTest(QSize px) {
    FrameBuild fb;
    sizeFrame(fb, px);
    layOutFrame(fb);
    settleCamera(fb);
}

void RenderView::beginFrame(FrameBuild& fb, QSize px) {
    m_uploadsThisFrame = 0;
    ++m_frameIndex;
    recycleFrameResources();
    sizeFrame(fb, px);

    fb.batch = m_rhi->nextResourceUpdateBatch();

    if (m_checkerBackground)
        render::appendCheckerBackdrop(fb.frame.plain, fb.vw, fb.vh);
    else
        appendQuad(fb.frame.plain, 0, 0, fb.vw, fb.vh, render::kBackdropColor);
}

void RenderView::sizeFrame(FrameBuild& fb, QSize px) const {
    fb.pxW = static_cast<float>(px.width());
    fb.pxH = static_cast<float>(px.height());
    fb.forcedRes = m_forcedRes.width() > 0 && m_forcedRes.height() > 0;
    const QSizeF vs = virtualSize(px);
    fb.vw = static_cast<float>(vs.width());
    fb.vh = static_cast<float>(vs.height());

    // The editor's own furniture: the grid, the guides, X-Ray, the selection
    // outline with its handles, the snap hairlines, the marquee, the Alt
    // measurements and the name pill. Every one of them describes the DOCUMENT
    // to the person editing it, and none of them exists in the game -- so a run
    // draws none of them, because the whole promise of Play is that what is on
    // the canvas is what the player would see. (Input already knew this: every
    // handler in this file branches on InputMode. Painting never asked.)
    //
    // The user's flags are not touched. This hides the furniture for the
    // duration of a run; it does not switch anything off behind their back, and
    // Stop brings back exactly what they had.
    fb.chrome = m_inputMode == InputMode::Edit;
    fb.xray = m_xray && fb.chrome;
}

void RenderView::layOutFrame(FrameBuild& fb) {
    fb.elapsedMs = m_clock.isValid() ? m_clock.elapsed() : 0;

    // Live cursor interaction, as the original does it: every button whose
    // rect contains the cursor highlights; a held left button shows it pushed.
    fb.layoutOpt = render::LayoutOptions{
        .selected = m_selected,
        .buttonState = m_buttonState,
        .isolate = m_isolate ? dynamic_cast<const model::Widget*>(m_selected) : nullptr,
        .hoverValid = m_hoverInside,
        .hoverX = static_cast<float>(m_hoverVirtual.x()),
        .hoverY = static_cast<float>(m_hoverVirtual.y()),
        .hoverPressed = m_hoverPressed,
        .editorHidden = &m_editorHidden,
        .editorLocked = &m_editorLocked,
        .run = m_runHooks,
        .pixelScale = m_runScreen.has_value() ? m_runScreen->scale : render::PixelScale{},
        .clipPolicy = m_clipPolicy,
        .visibilityPolicy = m_visibilityPolicy,
    };

    if (m_root != nullptr)
        fb.lay = render::layoutWidget(*m_root, fb.vw, fb.vh, fb.layoutOpt);
    m_selectedRect = fb.lay.selected;
    m_picks = fb.lay.picks; // keep the widget bounds for canvas hit-testing (before ghosts)
    updateSelectionPill(fb.lay);
}

void RenderView::foldRepeatGhosts(FrameBuild& fb) const {
    const render::LayoutOptions& layoutOpt = fb.layoutOpt;
    render::Layout& lay = fb.lay;
    // Repeat preview: lay the selected widget out again N-1 times, each shifted a
    // widget-height down, and fold the ghost sub-layouts into `lay` so the normal
    // fill/text/outline loops draw them (with full content) -- dimmed to read as
    // copies. The ghosts are NOT added to m_picks, so they are not interactive.
    if (m_repeatPreview && m_repeatCount > 1 && lay.selected && lay.selectedParent) {
        if (const auto* sel = dynamic_cast<const model::Widget*>(m_selected)) {
            render::LayoutOptions ghostOpt = layoutOpt;
            ghostOpt.selected = nullptr; // ghosts carry no selection markers
            const render::Rect parent = *lay.selectedParent;
            const float stepY = lay.selected->h; // one widget height apart == a list
            for (int k = 1; k < m_repeatCount; ++k) {
                const render::Rect shifted{.x = parent.x,
                                           .y = parent.y + stepY * static_cast<float>(k),
                                           .w = parent.w,
                                           .h = parent.h};
                render::Layout ghost;
                render::detail::layoutInto(*sel, shifted, ghost, ghostOpt,
                                           render::detail::SubtreeDraw::Allowed);
                // In the ghost's own draw order, after the tree it copies.
                for (const render::DrawStep& step : ghost.draws.order()) {
                    if (const auto* const fs = std::get_if<render::FillStep>(&step)) {
                        render::ColoredRect cr = ghost.draws.fills().at(fs->index);
                        cr.color.setAlpha(cr.color.alpha() / 2); // dim to read as a copy
                        lay.draws.addFill(cr);
                    } else {
                        lay.draws.addText(
                            ghost.draws.texts().at(std::get<render::TextStep>(step).index));
                    }
                }
                for (const render::Rect& o : ghost.outlines)
                    lay.outlines.push_back(o);
            }
        }
    }
}

void RenderView::settleCamera(FrameBuild& fb) {
    const float pxW = fb.pxW;
    const float pxH = fb.pxH;
    const float vw = fb.vw;
    const float vh = fb.vh;
    const bool forcedRes = fb.forcedRes;
    const render::Layout& lay = fb.lay;
    // Fit to the content (the widgets) by default, or the whole screen when a
    // fixed resolution is forced or a run is shown (render::FitFrame says why).
    // A run's fit also follows the canvas being resized, until the camera is
    // moved by hand. Done before rasterizing text (scaled by zoom).
    const QSizeF viewport(static_cast<qreal>(pxW), static_cast<qreal>(pxH));
    if (m_fitFollowsViewport && viewport != m_lastViewportPx)
        m_fitPending = true;
    if (m_fitPending) {
        fitView(render::fitFrame(lay, vw, vh,
                                 forcedRes || m_runScreen.has_value()
                                     ? render::FitFrame::WholeScreen
                                     : render::FitFrame::Content),
                pxW, pxH);
        m_fitFollowsViewport = m_runScreen.has_value();
    }
    if (m_fitSelectionPending) {
        m_fitSelectionPending = false;
        m_fitFollowsViewport = false;
        render::Rect box{};
        bool hasBox = false;
        const auto include = [&](const model::Widget* w) {
            for (const render::Pick& pk : m_picks)
                if (pk.widget == w) {
                    if (!hasBox) {
                        box = pk.rect;
                        hasBox = true;
                    } else {
                        const float x1 = std::max(box.x + box.w, pk.rect.x + pk.rect.w);
                        const float y1 = std::max(box.y + box.h, pk.rect.y + pk.rect.h);
                        box.x = std::min(box.x, pk.rect.x);
                        box.y = std::min(box.y, pk.rect.y);
                        box.w = x1 - box.x;
                        box.h = y1 - box.y;
                    }
                }
        };
        if (const auto* w = dynamic_cast<const model::Widget*>(m_selected))
            include(w);
        for (const model::Widget* w : m_extraSelected)
            include(w);
        if (hasBox)
            fitView(box, pxW, pxH);
    }
}

void RenderView::appendContent(FrameBuild& fb) {
    std::vector<float>& verts = fb.frame.plain;
    render::FrameVertices& frame = fb.frame;
    QRhiResourceUpdateBatch* const batch = fb.batch;
    const bool chrome = fb.chrome;
    const bool xray = fb.xray;
    const qint64 elapsedMs = fb.elapsedMs;
    const render::LayoutOptions& layoutOpt = fb.layoutOpt;
    const render::Layout& lay = fb.lay;
    // Beneath the content: the backdrop (appended above) and the wireframe --
    // which is the editor's, like the rest of the furniture, so a run has none.
    // `thin` is also the hairline of the overlays further down.
    fb.thin = render::kWireframePx / m_zoom;
    const float thin = fb.thin;
    if (chrome && m_wireframe == render::Wireframe::Shown)
        for (const auto& o : lay.outlines)
            appendOutline(verts, o, thin, render::kWireframeColor);
    frame.runs.add(render::DrawPipe::Color, nullptr, 0,
                   static_cast<quint32>(verts.size() / kFloatsPerVertex));

    for (const render::DrawStep& step : lay.draws.order()) {
        if (const auto* const fs = std::get_if<render::FillStep>(&step)) {
            const render::ColoredRect& f = lay.draws.fills().at(fs->index);
            if (dynamic_cast<const model::WidgetLayerAnimatedTexture*>(f.layer))
                fb.sawAnimated = true;
            // X-Ray halves every layer's alpha so stacked widgets show through;
            // the layer Color tints the texture, so the halved alpha carries.
            QColor color = f.color;
            if (xray)
                color.setAlpha(color.alpha() / 2);
            const LayerTexture lt = f.textureOverride ? LayerTexture{.tex = *f.textureOverride}
                                                      : layerTexture(f.layer, elapsedMs);
            render::appendFillRun(frame, f, color, lt, textureFor(lt.tex, batch));
            continue;
        }
        // Text widgets: resolve to a string + style, rasterize to a glyph
        // texture, and draw it as a white-tinted textured quad over the widget.
        const render::TextItem& ti = lay.draws.texts().at(std::get<render::TextStep>(step).index);
        const render::ResolvedText rt =
            render::resolveTextFor(*ti.widget, m_textContext, ti.rect, layoutOpt);
        if (!rt.valid)
            continue;
        QRhiTexture* tex = textTextureFor(ti.widget, rt, ti.rect.w, ti.rect.h, m_zoom, batch);
        if (tex == nullptr)
            continue; // glyph texture creation failed -> draw no text (never bind null)
        render::appendTextRun(frame, ti, tex);
    }
}

void RenderView::appendSelectionChrome(FrameBuild& fb) {
    std::vector<float>& verts = fb.frame.plain;
    const bool chrome = fb.chrome;
    const float thin = fb.thin;
    const render::Layout& lay = fb.lay;
    // The editor's overlays go over the content: the selection must not hide
    // under the art it selects.
    fb.chromeFirst = static_cast<quint32>(verts.size() / kFloatsPerVertex);
    // The selected widget's parent gets an orange border (skipped when the root
    // itself is selected -- its "parent" is the canvas).
    if (chrome && lay.selectedParent && m_selected != static_cast<model::XdbObject*>(m_root))
        appendOutline(verts, *lay.selectedParent, 2.0f / m_zoom, QColor(255, 140, 0));
    // Anchor ties: why the selection landed where it did (render/overlay_geometry.h).
    if (chrome && lay.selected && lay.selectedParent &&
        m_selected != static_cast<model::XdbObject*>(m_root))
        if (const auto* w = dynamic_cast<const model::Widget*>(m_selected))
            render::appendAnchorTies(verts, *lay.selected, *lay.selectedParent,
                                     render::effectivePlacement(*w), m_zoom);
    if (chrome && lay.selected)
        appendOutline(verts, *lay.selected, 2.5f / m_zoom, QColor(80, 220, 80));
    if (chrome && lay.selected && canTransform(dynamic_cast<const model::Widget*>(m_selected))) {
        // Resize handles: small white squares at the eight bound positions.
        const float hv = 4.0f / m_zoom; // ~8 device px regardless of zoom
        for (const Handle& h : handlesFor(*lay.selected))
            appendQuad(verts, h.vx - hv, h.vy - hv, 2 * hv, 2 * hv, QColor(255, 255, 255));
    }
    // Extra multi-selected widgets: a cyan outline (no handles -- the primary
    // selection owns resize).
    if (chrome && !m_extraSelected.empty())
        for (const render::Pick& pk : lay.picks)
            if (isExtraSelected(pk.widget))
                appendOutline(verts, pk.rect, 2.0f / m_zoom, QColor(80, 180, 220));
    // Shift-drag reparent: the prospective parent gets an orange outline.
    if (chrome && m_reparentRect)
        appendOutline(verts, *m_reparentRect, 3.0f / m_zoom, QColor(255, 165, 0));
    // Snap guides while dragging: magenta hairlines across the whole canvas.
    if (chrome)
        render::appendSnapLines(verts, m_snapLines, thin);
    // Marquee: translucent fill + outline while the rubber band is dragged.
    if (chrome && m_marqueeActive)
        render::appendMarquee(verts, m_marqueeStart, m_marqueeEnd, thin);
}

void RenderView::syncAnimationTimer(const FrameBuild& fb) {
    const bool sawAnimated = fb.sawAnimated;
    // Run the repaint timer exactly while animated layers are on screen.
    if (sawAnimated && !m_animTimer.isActive())
        m_animTimer.start();
    else if (!sawAnimated && m_animTimer.isActive())
        m_animTimer.stop();
}

void RenderView::appendGridAndGuides(FrameBuild& fb) const {
    std::vector<float>& verts = fb.frame.plain;
    std::vector<std::pair<QString, QPointF>>& pendingLabels = fb.pendingLabels;
    const bool chrome = fb.chrome;
    const float vw = fb.vw;
    const float vh = fb.vh;
    // Grid overlay, appended after everything so its draw lands on top of the
    // fills (render/overlay_geometry.h says how it thins out with the zoom).
    if (chrome && m_gridVisible && m_gridStep > 0)
        render::appendGrid(verts, m_gridStep, m_zoom, vw, vh);

    // User guides (and the one mid-drag) draw in the same on-top overlay range.
    if (chrome && m_guidesVisible)
        render::appendGuides(verts, m_guidesV, m_guidesH, m_zoom, vw, vh);
    if (chrome && m_guideDrag && !std::isnan(m_guideDrag->pos)) {
        const float t = 2.0f / m_zoom;
        const QColor gc(80, 220, 255, 230);
        const float pos = m_guideDrag->pos;
        const auto hoverX = static_cast<float>(m_hoverVirtual.x());
        const auto hoverY = static_cast<float>(m_hoverVirtual.y());
        if (m_guideDrag->vertical) {
            appendQuad(verts, pos - t / 2, 0.0f, t, vh, gc);
            pendingLabels.emplace_back(
                QString::number(std::lround(pos)),
                QPointF(static_cast<qreal>(pos),
                        static_cast<qreal>(hoverY - render::kLabelAboveCursorPx / m_zoom)));
        } else {
            appendQuad(verts, 0.0f, pos - t / 2, vw, t, gc);
            pendingLabels.emplace_back(
                QString::number(std::lround(pos)),
                QPointF(static_cast<qreal>(hoverX + render::kLabelRightOfCursorPx / m_zoom),
                        static_cast<qreal>(pos)));
        }
    }
}

void RenderView::appendAltMeasurement(FrameBuild& fb) const {
    std::vector<float>& verts = fb.frame.plain;
    std::vector<std::pair<QString, QPointF>>& pendingLabels = fb.pendingLabels;
    const bool chrome = fb.chrome;
    // Alt measurement overlay: distances between the selection and the widget
    // under the cursor (idle hover only -- dragging keeps Alt as snap-off).
    if (chrome && m_measureHeld && m_hoverInside && !m_hoverPressed && m_dragWidget == nullptr &&
        m_selectedRect) {
        const auto* selWidget = dynamic_cast<const model::Widget*>(m_selected);
        const model::Widget* hw =
            render::pickAt(m_picks, static_cast<float>(m_hoverVirtual.x()),
                           static_cast<float>(m_hoverVirtual.y()));
        if (hw != nullptr && hw != selWidget) {
            std::optional<render::Rect> hoverRect;
            for (const render::Pick& pk : m_picks)
                if (pk.widget == hw)
                    hoverRect = pk.rect; // last-drawn = topmost entry wins
            if (hoverRect)
                render::appendMeasurement(verts, pendingLabels, *m_selectedRect, *hoverRect,
                                          m_zoom);
        }
    }
}

void RenderView::appendRunTooltip(FrameBuild& fb) {
    if (fb.chrome || m_root == nullptr || !m_tooltip)
        return;
    const RunTooltip tip = m_tooltip();
    if (!tip.active)
        return;

    constexpr qreal kTooltipWidth = 360.0;
    constexpr float kTooltipPaddingPx = 6.0F;
    const qreal wrapWidth =
        std::max(1.0, std::min(kTooltipWidth * devicePixelRatioF(),
                               static_cast<qreal>(fb.pxW - 4 * kTooltipPaddingPx)));
    QFont lineFont = font();
    lineFont.setPixelSize(overlayFontPixels(devicePixelRatioF()));
    const auto lineHeight = static_cast<float>(overlayLabelHeight(QFontMetrics(lineFont)));
    const auto maxLines =
        static_cast<qsizetype>(std::clamp((fb.pxH - 2 * kTooltipPaddingPx) / lineHeight, 0.0F,
                                          static_cast<float>(kTooltipMaxCodeUnits)));
    if (maxLines == 0)
        return;

    struct TipLine {
        QString text{};
        float w = 0.0F;
        float h = 0.0F;
    };
    std::vector<TipLine> lines;
    float boxW = 0.0F;
    float boxH = 0.0F;
    for (auto& line : tooltipLines(tip.title, tip.text, lineFont, wrapWidth, maxLines)) {
        const QRhiTexture* const texture = labelTextureFor(line, fb.batch);
        if (texture == nullptr)
            continue; // the upload budget is renewed on the next frame
        const QSize size = texture->pixelSize();
        const float width = static_cast<float>(size.width()) / m_zoom;
        const float height = static_cast<float>(size.height()) / m_zoom;
        boxW = std::max(boxW, width);
        boxH += height;
        lines.push_back({.text = std::move(line), .w = width, .h = height});
    }
    if (lines.empty())
        return;

    const float pad = kTooltipPaddingPx / m_zoom;
    const float minX = -m_panX / m_zoom + pad;
    const float minY = -m_panY / m_zoom + pad;
    const float maxX = std::max(minX, (fb.pxW - m_panX) / m_zoom - boxW - pad);
    const float maxY = std::max(minY, (fb.pxH - m_panY) / m_zoom - boxH - pad);
    const float anchorX = tip.placed ? tip.over.x : static_cast<float>(m_hoverVirtual.x());
    const float anchorY = tip.placed ? tip.over.y : static_cast<float>(m_hoverVirtual.y());
    const float below = anchorY + (tip.placed ? tip.over.h : 0.0F) + pad;
    const float top = std::clamp(below <= maxY ? below : anchorY - boxH - pad, minY, maxY);
    const float left = std::clamp(anchorX, minX, maxX);
    const render::Rect box{
        .x = left - pad, .y = top - pad, .w = boxW + 2 * pad, .h = boxH + 2 * pad};
    appendQuad(fb.frame.plain, box.x, box.y, box.w, box.h, QColor(18, 18, 22, 230));
    appendOutline(fb.frame.plain, box, fb.thin, QColor(120, 120, 140, 220));
    float y = top;
    for (const auto& line : lines) {
        fb.pendingLabels.emplace_back(line.text, QPointF(static_cast<qreal>(left + line.w / 2),
                                                         static_cast<qreal>(y + line.h / 2)));
        y += line.h;
    }
}

void RenderView::appendLabels(FrameBuild& fb) {
    std::vector<float>& verts = fb.frame.plain;
    render::FrameVertices& frame = fb.frame;
    QRhiResourceUpdateBatch* const batch = fb.batch;
    const quint32 chromeFirst = fb.chromeFirst;
    const std::vector<std::pair<QString, QPointF>>& pendingLabels = fb.pendingLabels;
    // Everything from the selection outline to here is one flat overlay run.
    frame.runs.add(render::DrawPipe::Color, nullptr, chromeFirst,
                   static_cast<quint32>(verts.size() / kFloatsPerVertex) - chromeFirst);

    // Overlay labels: constant-screen-size glyph textures drawn after the
    // overlay lines (textured pipeline).
    for (const auto& [text, centre] : pendingLabels) {
        QRhiTexture* tex = labelTextureFor(text, batch);
        if (tex == nullptr)
            continue;
        const QSize ts = tex->pixelSize();
        const float lw = static_cast<float>(ts.width()) / m_zoom;
        const float lh = static_cast<float>(ts.height()) / m_zoom;
        render::appendRun(frame.runs, verts, kFloatsPerVertex, render::DrawPipe::Tex, tex,
                          [&](std::vector<float>& v) {
                              appendQuad(v, static_cast<float>(centre.x()) - lw / 2,
                                         static_cast<float>(centre.y()) - lh / 2, lw, lh,
                                         QColor(255, 255, 255), 0.0f, 0.0f, 1.0f, 1.0f);
                          });
    }
}

void RenderView::appendRunDragPreview(FrameBuild& fb) {
    if (fb.chrome || m_root == nullptr || !m_runHooks.dragPreview)
        return;
    const auto preview = m_runHooks.dragPreview();
    if (!preview)
        return;

    const auto& bounds = preview->bounds;
    const float px = (bounds.x + bounds.w / 2.0F) * m_zoom + m_panX;
    const float py = (bounds.y + bounds.h / 2.0F) * m_zoom + m_panY;
    // Qt keeps sending mouse moves after the pointer crosses the edge during a grab.
    if (px < 0.0F || px >= fb.pxW || py < 0.0F || py >= fb.pxH)
        return;
    if (QRhiTexture* const texture = textureFor(preview->texture, fb.batch)) {
        render::appendRun(fb.frame.runs, fb.frame.plain, kFloatsPerVertex,
                          render::DrawPipe::Tex, texture, [&](std::vector<float>& vertices) {
                              appendQuad(vertices, bounds.x, bounds.y, bounds.w, bounds.h,
                                         QColor(Qt::white), 0.0F, 0.0F, 1.0F, 1.0F);
                          });
    }
}

void RenderView::submitFrame(QRhiCommandBuffer* cb, FrameBuild& fb) {
    const std::vector<float>& verts = fb.frame.plain;
    const render::FrameVertices& frame = fb.frame;
    QRhiResourceUpdateBatch* const batch = fb.batch;
    const float pxW = fb.pxW;
    const float pxH = fb.pxH;
    const std::vector<float>& tiledVerts = frame.tiled;

    QMatrix4x4 mvp = m_rhi->clipSpaceCorrMatrix();
    mvp.ortho(0, pxW, pxH, 0, -1, 1);
    mvp.translate(m_panX, m_panY);
    mvp.scale(m_zoom, m_zoom);
    batch->updateDynamicBuffer(m_ubuf.get(), 0, 64, mvp.constData());

    const quint32 byteCount = std::min<quint32>(
        static_cast<quint32>(verts.size() * sizeof(float)), render::kVertexBytes);
    if (byteCount > 0)
        batch->updateDynamicBuffer(m_vbuf.get(), 0, byteCount, verts.data());
    const quint32 tiledByteCount = std::min<quint32>(
        static_cast<quint32>(tiledVerts.size() * sizeof(float)), render::kVertexBytes);
    if (tiledByteCount > 0)
        batch->updateDynamicBuffer(m_tiledVbuf.get(), 0, tiledByteCount, tiledVerts.data());
    // The uploads are clamped to the buffer size; clamp the draw ranges to the
    // same limit -- geometry beyond the buffer is dropped, never read past it.
    const auto maxVerts =
        static_cast<quint32>(render::kVertexBytes / (kFloatsPerVertex * sizeof(float)));
    const auto maxTiledVerts =
        static_cast<quint32>(render::kVertexBytes / (kTiledFloatsPerVertex * sizeof(float)));

    cb->beginPass(renderTarget(), render::kClearColor, {1.0f, 0}, batch);
    // The tiled pipeline reuses each texture's tex-SRB (ubuf @0 + sampler @1):
    // same binding layout as the tex pipeline, params come in via attributes.
    render::issueDrawRuns(cb, frame.runs.runs(),
                          {.pipelines = render::pipelinePointers(m_pipelines),
                           .colorSrb = m_srb.get(),
                           .texSrbs = &m_texSrbs,
                           .vbuf = m_vbuf.get(),
                           .tiledVbuf = m_tiledVbuf.get(),
                           .maxVerts = maxVerts,
                           .maxTiledVerts = maxTiledVerts,
                           .viewport = QRhiViewport(0, 0, pxW, pxH)});
    cb->endPass();
}

void RenderView::finishFrame(const FrameBuild& fb) {
    const float pxW = fb.pxW;
    const float pxH = fb.pxH;
    const float vw = fb.vw;
    const float vh = fb.vh;
    // Textures deferred by the per-frame upload cap arrive on the next frames.
    if (m_uploadsPending) {
        m_uploadsPending = false;
        update();
    }

    // Let the scrollbars follow the camera (pan/zoom/viewport/virtual canvas).
    if (m_panX != m_lastPanX || m_panY != m_lastPanY || m_zoom != m_lastZoom || vw != m_lastVw ||
        vh != m_lastVh ||
        QSizeF(static_cast<qreal>(pxW), static_cast<qreal>(pxH)) != m_lastViewportPx) {
        m_lastPanX = m_panX;
        m_lastPanY = m_panY;
        m_lastZoom = m_zoom;
        m_lastVw = vw;
        m_lastVh = vh;
        m_lastViewportPx = QSizeF(static_cast<qreal>(pxW), static_cast<qreal>(pxH));
        emit cameraChanged();
    }
    // The picks behind picks() are this frame's. Whoever draws from them (the
    // navigator) decides for itself whether anything it cares about moved --
    // this fires on every frame, and an animated layer paints them endlessly.
    emit contentPainted();
}

void RenderView::render(QRhiCommandBuffer* cb) {
    // A hidden/mid-reparent widget can be asked to paint with a degenerate
    // target (field crash reports fault inside the driver on exactly such
    // frames) — skip the frame entirely before touching any QRhi state.
    if (m_rhi == nullptr || renderTarget() == nullptr)
        return;
    const QSize px = renderTarget()->pixelSize();
    if (px.isEmpty())
        return;

    FrameBuild fb;
    beginFrame(fb, px);
    layOutFrame(fb);
    foldRepeatGhosts(fb);
    // Before anything below reads m_zoom: the hairlines, every overlay sized in
    // device pixels and the glyph rasters are all divided or scaled by it.
    settleCamera(fb);

    appendContent(fb);
    // The editor's overlays go over the content, as one flat run that
    // appendLabels closes: the selection must not hide under the art it selects.
    appendSelectionChrome(fb);
    syncAnimationTimer(fb);
    appendGridAndGuides(fb);
    appendAltMeasurement(fb);
    appendRunTooltip(fb);
    appendLabels(fb);
    appendRunDragPreview(fb);

    submitFrame(cb, fb);
    finishFrame(fb);
}

bool RenderView::event(QEvent* e) {
    if (m_inputMode == InputMode::Play &&
        (e->type() == QEvent::UngrabMouse || e->type() == QEvent::Hide ||
         e->type() == QEvent::WindowDeactivate))
        emit playPointerCancelled();
    // ADS re-docks/floats reparent the widget: the QRhi (and every resource on
    // it) is about to be swapped — drop our caches while the old QRhi is still
    // current, and rebuild lazily on the first frame under the new one.
    if (e->type() == QEvent::ParentAboutToChange)
        releaseRhiResources();
    // In Play the canvas is the keyboard: Esc and Enter must reach the run
    // rather than whatever window shortcut claims them first.
    if (e->type() == QEvent::ShortcutOverride && m_inputMode == InputMode::Play)
        if (const auto* const key = dynamic_cast<const QKeyEvent*>(e);
            key != nullptr && (controlKeyOf(*key).has_value() ||
                               (m_playKeyClaim && m_playKeyClaim(playKeyOf(*key))))) {
            e->accept();
            return true;
        }
    return QRhiWidget::event(e);
}

bool RenderView::focusNextPrevChild(bool next) {
    // Returning false keeps Tab as a key press, which keyPressEvent hands to
    // the run's tab ring.
    if (m_inputMode == InputMode::Play)
        return false;
    return QRhiWidget::focusNextPrevChild(next);
}

void RenderView::mousePressEvent(QMouseEvent* event) {
    // Work in device pixels: the camera (pan/zoom) lives in the render target's
    // pixel space, while event positions are logical.
    m_lastMouse = event->position() * devicePixelRatioF();
    if (m_inputMode == InputMode::Play) {
        if (const auto pos = event->position(); cursorOutside(pos) == emu::CursorOutside::No)
            emit playPressed(toVirtual(pos), event->button(), event->modifiers());
        return;
    }
    m_resizeEdges = 0;
    if (event->button() == Qt::RightButton) {
        // The right button both pans (held and moved) and asks for the menu
        // (pressed and let go). Which one this is, only the release knows.
        m_rightPress = event->position();
        m_rightDragged = false;
    }
    if (event->button() != Qt::LeftButton)
        return;

    // A held left button previews the Pushed state of the button(s) under the
    // cursor (the layout decides per button, as the original does).
    m_hoverPressed = true;
    update();

    // An existing guide within a few device px grabs before any widget picking;
    // the drag continues in mouseMove and commits (or deletes) on release.
    if (!Tasks::writing() && m_guidesVisible && (!m_guidesV.empty() || !m_guidesH.empty())) {
        constexpr float kGuideGrabTolPx = 4.0f;
        const float gvx = (static_cast<float>(m_lastMouse.x()) - m_panX) / m_zoom;
        const float gvy = (static_cast<float>(m_lastMouse.y()) - m_panY) / m_zoom;
        const float gtol = kGuideGrabTolPx / m_zoom;
        // The axis picks its own list and coordinate, so the two cannot be
        // paired up wrong at the call.
        const auto grab = [&](GuideAxis axis) {
            const bool vertical = axis == GuideAxis::Vertical;
            std::vector<float>& gs = vertical ? m_guidesV : m_guidesH;
            const float at = vertical ? gvx : gvy;
            const auto best = std::ranges::min_element(
                gs, {}, [at](float g) { return std::abs(g - at); });
            if (best == gs.end() || std::abs(*best - at) >= gtol)
                return false;
            m_guideDrag = GuideDrag{.vertical = vertical, .pos = *best};
            gs.erase(best);
            update();
            return true;
        };
        if (grab(GuideAxis::Vertical) || grab(GuideAxis::Horizontal))
            return;
    }

    // A resize handle of the selected widget takes priority over picking.
    if (auto* sel = dynamic_cast<model::Widget*>(m_selected);
        canTransform(sel) && m_selectedRect && !Tasks::writing()) {
        constexpr float tol = 7.0f;
        for (const Handle& h : handlesFor(*m_selectedRect)) {
            const float sx = m_panX + h.vx * m_zoom;
            const float sy = m_panY + h.vy * m_zoom;
            if (std::abs(static_cast<float>(m_lastMouse.x()) - sx) <= tol &&
                std::abs(static_cast<float>(m_lastMouse.y()) - sy) <= tol) {
                m_resizeEdges = h.edges;
                m_dragWidget = sel;
                m_dragStart = sel->Placement;
                m_dragMoved = false;
                return;
            }
        }
    }

    // Otherwise pick the widget under the cursor and begin a move.
    const float vx = (static_cast<float>(m_lastMouse.x()) - m_panX) / m_zoom;
    const float vy = (static_cast<float>(m_lastMouse.y()) - m_panY) / m_zoom;
    if (const model::Widget* w = render::pickAt(m_picks, vx, vy)) {
        // The layout is const-in (a renderer must not mutate); recover the
        // mutable widget we genuinely own (set via the non-const setRoot) so the
        // editor can select and drag it. Safe: the object is not actually const
        // (см. docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto* mw = const_cast<model::Widget*>(w);

        // Ctrl+click toggles multi-select membership (the primary stays put).
        if ((event->modifiers() & Qt::ControlModifier) != 0) {
            if (mw != dynamic_cast<model::Widget*>(m_selected)) {
                if (std::erase(m_extraSelected, mw) == 0)
                    m_extraSelected.push_back(mw);
                update();
                // No objectPicked here -- the primary did not move -- so this is
                // the only notice the inspector gets that the set grew or shrank.
                emit selectionSetChanged();
            }
            return;
        }

        // Clicking outside the current multi-set collapses it to the new pick.
        const auto* primary = dynamic_cast<model::Widget*>(m_selected);
        if (mw != primary && !isExtraSelected(mw))
            m_extraSelected.clear();
        emit objectPicked(mw);
        if (Tasks::writing() || !canTransform(mw))
            return;
        m_dragWidget = mw;
        m_dragStart = mw->Placement;
        m_dragMoved = false;

        // The drag moves the anchor plus every extra-selected widget together.
        m_dragItems.clear();
        m_dragItems.push_back({.widget = mw, .start = mw->Placement});
        for (model::Widget* e : m_extraSelected)
            if (e != mw && canTransform(e))
                m_dragItems.push_back({.widget = e, .start = e->Placement});
        // Snapping must ignore the dragged widgets and their subtrees.
        m_dragExclude.clear();
        const auto exclude = [&](this auto&& self, const model::Widget* x) -> void {
            if (x == nullptr || !m_dragExclude.insert(x).second)
                return;
            for (const auto& ref : x->Children)
                self(dynamic_cast<const model::Widget*>(ref.target));
        };
        for (const DragItem& it : m_dragItems)
            exclude(it.widget);
        m_dragTotalX = 0.0f;
        m_dragTotalY = 0.0f;
        m_dragOrigRect.reset();
        for (const render::Pick& p : m_picks)
            if (p.widget == mw)
                m_dragOrigRect = p.rect; // last-drawn = topmost entry wins
    } else {
        // Empty space: start a marquee selection.
        m_marqueeActive = true;
        m_marqueeStart = m_marqueeEnd = QPointF(static_cast<qreal>(vx), static_cast<qreal>(vy));
        update();
    }
}

void RenderView::mouseMoveEvent(QMouseEvent* event) {
    if (m_inputMode == InputMode::Play) {
        const auto pos = event->position();
        emit playCursorMoved(toVirtual(pos), event->buttons(), event->modifiers(),
                             cursorOutside(pos));
        return;
    }
    const QPointF p = event->position() * devicePixelRatioF();
    const QPointF d = p - m_lastMouse;
    if ((event->buttons() & Qt::LeftButton) != 0 && m_guideDrag) {
        const float vx = (static_cast<float>(p.x()) - m_panX) / m_zoom;
        const float vy = (static_cast<float>(p.y()) - m_panY) / m_zoom;
        updateGuideDrag(m_guideDrag->vertical ? vx : vy,
                        QPointF(static_cast<qreal>(vx), static_cast<qreal>(vy)));
    } else if ((event->buttons() & Qt::LeftButton) != 0 && m_marqueeActive) {
        m_marqueeEnd = QPointF(static_cast<qreal>((static_cast<float>(p.x()) - m_panX) / m_zoom),
                               static_cast<qreal>((static_cast<float>(p.y()) - m_panY) / m_zoom));
        update();
    } else if ((event->buttons() & Qt::LeftButton) != 0 && m_dragWidget != nullptr) {
        const float dvx = static_cast<float>(d.x()) / m_zoom;
        const float dvy = static_cast<float>(d.y()) / m_zoom;
        if (m_resizeEdges != 0) {
            if (carries(m_resizeEdges, ResizeEdge::Left))
                render::resizeLowEdge(m_dragWidget->Placement.X, dvx);
            if (carries(m_resizeEdges, ResizeEdge::Right))
                render::resizeHighEdge(m_dragWidget->Placement.X, dvx);
            if (carries(m_resizeEdges, ResizeEdge::Top))
                render::resizeLowEdge(m_dragWidget->Placement.Y, dvy);
            if (carries(m_resizeEdges, ResizeEdge::Bottom))
                render::resizeHighEdge(m_dragWidget->Placement.Y, dvy);
        } else {
            // Move as a delta from the drag start so edge/centre snapping can
            // adjust the whole gesture, not just this frame's step.
            m_dragTotalX += dvx;
            m_dragTotalY += dvy;
            float sx = m_dragTotalX;
            float sy = m_dragTotalY;
            m_snapLines.clear();
            if (m_dragOrigRect && !(event->modifiers() & Qt::AltModifier)) {
                const float tol = 6.0f / m_zoom; // ~6 device px regardless of zoom
                const render::Rect want{.x = m_dragOrigRect->x + m_dragTotalX,
                                        .y = m_dragOrigRect->y + m_dragTotalY,
                                        .w = m_dragOrigRect->w,
                                        .h = m_dragOrigRect->h};
                float bestX = tol;
                float bestY = tol;
                std::optional<float> lineX;
                std::optional<float> lineY;
                const std::array<float, 3> tx{want.x, want.x + want.w / 2, want.x + want.w};
                const std::array<float, 3> ty{want.y, want.y + want.h / 2, want.y + want.h};
                const auto snapX = [&](float c) {
                    for (const float t : tx)
                        if (std::abs(c - t) < bestX) {
                            bestX = std::abs(c - t);
                            sx = m_dragTotalX + (c - t);
                            lineX = c;
                        }
                };
                const auto snapY = [&](float c) {
                    for (const float t : ty)
                        if (std::abs(c - t) < bestY) {
                            bestY = std::abs(c - t);
                            sy = m_dragTotalY + (c - t);
                            lineY = c;
                        }
                };
                for (const render::Pick& pk : m_picks) {
                    if (m_dragExclude.contains(pk.widget))
                        continue;
                    snapX(pk.rect.x);
                    snapX(pk.rect.x + pk.rect.w / 2);
                    snapX(pk.rect.x + pk.rect.w);
                    snapY(pk.rect.y);
                    snapY(pk.rect.y + pk.rect.h / 2);
                    snapY(pk.rect.y + pk.rect.h);
                }
                // User guides join the same best-distance competition.
                if (m_guidesVisible) {
                    for (const float g : m_guidesV)
                        snapX(g);
                    for (const float g : m_guidesH)
                        snapY(g);
                }

                // Equal-spacing candidates (QmlDesigner's "magic margins"):
                // O(picks²) per move-frame, bounded by the row/column-overlap
                // prefilter; if a huge addon ever stutters, the neighbor map
                // only depends on the static picks — cache it per gesture.
                // dropping next to A snaps so the gap to A reproduces the gap
                // A keeps to ITS neighbor on the far side — rows/columns get
                // consistent gutters without the Distribute button. Candidates
                // bind a SPECIFIC edge of the dragged rect, so they get their
                // own comparators.
                const auto snapXEdge = [&](float c, float edge) {
                    if (std::abs(c - edge) < bestX) {
                        bestX = std::abs(c - edge);
                        sx = m_dragTotalX + (c - edge);
                        lineX = c;
                    }
                };
                const auto snapYEdge = [&](float c, float edge) {
                    if (std::abs(c - edge) < bestY) {
                        bestY = std::abs(c - edge);
                        sy = m_dragTotalY + (c - edge);
                        lineY = c;
                    }
                };
                const auto overlapsY = [](const render::Rect& a, const render::Rect& b) {
                    return a.y < b.y + b.h && a.y + a.h > b.y;
                };
                const auto overlapsX = [](const render::Rect& a, const render::Rect& b) {
                    return a.x < b.x + b.w && a.x + a.w > b.x;
                };
                const auto containsRect = [](const render::Rect& outer,
                                             const render::Rect& inner) {
                    return inner.x >= outer.x && inner.y >= outer.y &&
                           inner.x + inner.w <= outer.x + outer.w &&
                           inner.y + inner.h <= outer.y + outer.h;
                };
                const auto rowMate = [&](const render::Pick& pk) {
                    return !m_dragExclude.contains(pk.widget) && pk.widget != m_root &&
                           pk.rect.w > 0 && pk.rect.h > 0 && !containsRect(pk.rect, want);
                };
                for (const render::Pick& a : m_picks) {
                    if (!rowMate(a))
                        continue;
                    if (overlapsY(a.rect, want)) {
                        // a's nearest neighbors along X (overlapping a's row).
                        const render::Pick* leftOf = nullptr;
                        const render::Pick* rightOf = nullptr;
                        for (const render::Pick& b : m_picks) {
                            if (&b == &a || !rowMate(b) || !overlapsY(b.rect, a.rect))
                                continue;
                            if (b.rect.x + b.rect.w <= a.rect.x &&
                                (leftOf == nullptr ||
                                 b.rect.x + b.rect.w > leftOf->rect.x + leftOf->rect.w))
                                leftOf = &b;
                            if (b.rect.x >= a.rect.x + a.rect.w &&
                                (rightOf == nullptr || b.rect.x < rightOf->rect.x))
                                rightOf = &b;
                        }
                        if (leftOf != nullptr) {
                            const float gap = a.rect.x - (leftOf->rect.x + leftOf->rect.w);
                            if (gap > 0)
                                snapXEdge(a.rect.x + a.rect.w + gap, want.x);
                        }
                        if (rightOf != nullptr) {
                            const float gap = rightOf->rect.x - (a.rect.x + a.rect.w);
                            if (gap > 0)
                                snapXEdge(a.rect.x - gap, want.x + want.w);
                        }
                    }
                    if (overlapsX(a.rect, want)) {
                        const render::Pick* above = nullptr;
                        const render::Pick* below = nullptr;
                        for (const render::Pick& b : m_picks) {
                            if (&b == &a || !rowMate(b) || !overlapsX(b.rect, a.rect))
                                continue;
                            if (b.rect.y + b.rect.h <= a.rect.y &&
                                (above == nullptr ||
                                 b.rect.y + b.rect.h > above->rect.y + above->rect.h))
                                above = &b;
                            if (b.rect.y >= a.rect.y + a.rect.h &&
                                (below == nullptr || b.rect.y < below->rect.y))
                                below = &b;
                        }
                        if (above != nullptr) {
                            const float gap = a.rect.y - (above->rect.y + above->rect.h);
                            if (gap > 0)
                                snapYEdge(a.rect.y + a.rect.h + gap, want.y);
                        }
                        if (below != nullptr) {
                            const float gap = below->rect.y - (a.rect.y + a.rect.h);
                            if (gap > 0)
                                snapYEdge(a.rect.y - gap, want.y + want.h);
                        }
                    }
                }
                if (lineX)
                    m_snapLines.emplace_back(true, *lineX);
                if (lineY)
                    m_snapLines.emplace_back(false, *lineY);
            }
            for (const DragItem& it : m_dragItems) {
                it.widget->Placement = it.start;
                render::moveAxis(it.widget->Placement.X, sx);
                render::moveAxis(it.widget->Placement.Y, sy);
            }
            // Shift while dragging a single widget: preview the reparent target
            // under the cursor (release with Shift held performs it).
            m_reparentCandidate = nullptr;
            m_reparentRect.reset();
            if ((event->modifiers() & Qt::ShiftModifier) != 0 && m_dragItems.size() == 1) {
                const float vx = (static_cast<float>(p.x()) - m_panX) / m_zoom;
                const float vy = (static_cast<float>(p.y()) - m_panY) / m_zoom;
                if (const render::Pick* t =
                        render::pickReparentTarget(m_picks, vx, vy, m_dragExclude)) {
                    m_reparentCandidate = t->widget;
                    m_reparentRect = t->rect;
                }
            }
        }
        m_dragMoved = true;
        update();
    } else if ((event->buttons() & (Qt::RightButton | Qt::MiddleButton)) != 0) {
        // A right press that has not travelled a drag's distance is still a
        // click in the making: the canvas stays put under it, so the menu that
        // follows opens over the widget that was pointed at.
        if (event->buttons() == Qt::RightButton && !m_rightDragged) {
            if ((event->position() - m_rightPress).manhattanLength() <
                QApplication::startDragDistance())
                return;
            m_rightDragged = true;
        }
        m_panX += static_cast<float>(d.x());
        m_panY += static_cast<float>(d.y());
        m_fitFollowsViewport = false;
        update();
    } else if (m_dragWidget == nullptr) {
        // Idle hover: track the cursor (virtual coords) for the live button
        // state previews — the layout applies it to every button under it.
        m_hoverVirtual = QPointF(static_cast<qreal>((static_cast<float>(p.x()) - m_panX) / m_zoom),
                                 static_cast<qreal>((static_cast<float>(p.y()) - m_panY) / m_zoom));
        m_hoverInside = true;
        m_measureHeld = (event->modifiers() & Qt::AltModifier) != 0;
        update();
    }
    m_lastMouse = p;
    // The rulers' cursor marker follows every move (also mid-drag).
    emit hoverMoved(QPointF(static_cast<qreal>((static_cast<float>(p.x()) - m_panX) / m_zoom),
                            static_cast<qreal>((static_cast<float>(p.y()) - m_panY) / m_zoom)));
}

void RenderView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_inputMode == InputMode::Play) {
        // The click reaction was already delivered on press -- this is the
        // release a drag has been waiting for.
        const auto pos = event->position();
        emit playReleased(toVirtual(pos), event->button(), event->modifiers(), cursorOutside(pos));
        return;
    }
    if (event->button() == Qt::LeftButton && m_hoverPressed) {
        m_hoverPressed = false;
        update();
    }
    if (event->button() == Qt::RightButton && !m_rightDragged) {
        // A right click: the menu, for the widget under the cursor. On the
        // release and not through contextMenuEvent -- on X11 that one arrives
        // with the press, before anybody knows whether this is a pan.
        const QPointF device = event->position() * devicePixelRatioF();
        const float vx = (static_cast<float>(device.x()) - m_panX) / m_zoom;
        const float vy = (static_cast<float>(device.y()) - m_panY) / m_zoom;
        // The same recovery of the mutable widget as the left-click pick above
        // (см. docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto* const under = const_cast<model::Widget*>(render::pickAt(m_picks, vx, vy));
        // A widget outside the selection becomes the selection, as in every
        // file manager: the menu acts on what was clicked, not on what was
        // selected before. One already selected keeps the whole set.
        if (under != nullptr && under != dynamic_cast<model::Widget*>(m_selected) &&
            !isExtraSelected(under)) {
            m_extraSelected.clear();
            emit objectPicked(under);
        }
        emit contextMenuRequested(event->globalPosition().toPoint(), under);
        return;
    }
    if (event->button() == Qt::LeftButton && m_guideDrag) {
        endGuideDrag();
        return;
    }
    if (event->button() == Qt::LeftButton && m_marqueeActive) {
        // Select every pickable widget the marquee rectangle intersects.
        m_marqueeActive = false;
        const auto x0 = static_cast<float>(std::min(m_marqueeStart.x(), m_marqueeEnd.x()));
        const auto x1 = static_cast<float>(std::max(m_marqueeStart.x(), m_marqueeEnd.x()));
        const auto y0 = static_cast<float>(std::min(m_marqueeStart.y(), m_marqueeEnd.y()));
        const auto y1 = static_cast<float>(std::max(m_marqueeStart.y(), m_marqueeEnd.y()));
        std::vector<model::Widget*> hits;
        for (const render::Pick& pk : m_picks) {
            if (!pk.pickable || pk.locked || pk.widget == m_root)
                continue;
            if (pk.rect.x < x1 && pk.rect.x + pk.rect.w > x0 && pk.rect.y < y1 &&
                pk.rect.y + pk.rect.h > y0)
                // const_cast: the picked widget is one we own mutably (set via
                // non-const setRoot); the render pass stores it const by
                // convention (см. docs/guideline-exceptions.md#5).
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                hits.push_back(const_cast<model::Widget*>(pk.widget));
        }
        m_extraSelected.clear();
        if (!hits.empty()) {
            // Everything under the cursor but the front one, which is picked.
            // `extra` stays a pointer-to-mutable: m_extraSelected is a
            // vector<model::Widget*>, and push_back does not accept a
            // const model::Widget* (см. docs/guideline-exceptions.md#20).
            // NOLINTNEXTLINE(misc-const-correctness)
            for (model::Widget* const extra : std::span{hits}.subspan(1))
                m_extraSelected.push_back(extra);
            m_keepExtrasOnce = true; // the pick below must not wipe the set
            emit objectPicked(hits.front());
        } else {
            // An empty marquee cleared the set and picked nothing, so nothing
            // downstream would have said so.
            emit selectionSetChanged();
        }
        update();
        return;
    }
    if (event->button() == Qt::LeftButton && m_dragWidget != nullptr) {
        if (m_dragMoved) {
            if (m_resizeEdges == 0 && m_dragItems.size() > 1) {
                std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>> before;
                before.reserve(m_dragItems.size());
                for (const DragItem& it : m_dragItems)
                    before.emplace_back(it.widget, it.start);
                emit placementsChanged(before);
            } else if (m_reparentCandidate != nullptr && m_reparentRect &&
                       (event->modifiers() & Qt::ShiftModifier) != 0) {
                // Shift held at release: reparent into the highlighted widget.
                // The child's rect comes from the last rendered picks (layout
                // runs every drag frame, so it is current).
                std::optional<render::Rect> childRect;
                for (const render::Pick& pk : m_picks)
                    if (pk.widget == m_dragWidget)
                        childRect = pk.rect;
                if (childRect) {
                    // const_cast: the candidate is a widget we own mutably (set
                    // via non-const setRoot), stored const for the render pass
                    // (см. docs/guideline-exceptions.md#5).
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                    auto* const newParent = const_cast<model::Widget*>(m_reparentCandidate);
                    emit reparentDropRequested(m_dragWidget, newParent, *childRect, *m_reparentRect,
                                               m_dragStart);
                } else {
                    emit placementChanged(m_dragWidget, m_dragStart);
                }
            } else {
                emit placementChanged(m_dragWidget, m_dragStart);
            }
        }
        m_dragWidget = nullptr;
        m_dragItems.clear();
        m_dragMoved = false;
        m_resizeEdges = 0;
        m_snapLines.clear();
        m_reparentCandidate = nullptr;
        m_reparentRect.reset();
        update();
    }
}

void RenderView::keyPressEvent(QKeyEvent* event) {
    if (m_inputMode == InputMode::Play) {
        const QString key = playKeyOf(*event);
        if (key.isEmpty()) {
            event->ignore();
            return;
        }
        const QString typed = event->text();
        const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
        const QString text =
            !typed.isEmpty() && typed.front().isPrint() && (modifiers & ~Qt::ShiftModifier) == Qt::NoModifier
                ? typed : QString{};
        emit playKeyPressed(key, text, event->isAutoRepeat() ? emu::InputEntry::KeyRepeat::Repeat
                                                           : emu::InputEntry::KeyRepeat::First);
        event->accept();
        return;
    }
    // Alt begins measuring against the hovered widget (Alt measurement overlay).
    if (event->key() == Qt::Key_Alt) {
        if (m_hoverInside && !m_measureHeld) {
            m_measureHeld = true;
            update();
        }
        QRhiWidget::keyPressEvent(event);
        return;
    }
    if (Tasks::writing())
        return;
    // Arrow keys nudge the selection by 1 virtual pixel (Shift = 10).
    float dx = 0.0f;
    float dy = 0.0f;
    const float step = (event->modifiers() & Qt::ShiftModifier) != 0 ? 10.0f : 1.0f;
    switch (event->key()) {
        case Qt::Key_Left: dx = -step; break;
        case Qt::Key_Right: dx = step; break;
        case Qt::Key_Up: dy = -step; break;
        case Qt::Key_Down: dy = step; break;
        default:
            QRhiWidget::keyPressEvent(event);
            return;
    }
    std::vector<std::pair<model::Widget*, model::WidgetPlacementXY>> before;
    const auto include = [&](model::Widget* w) {
        if (canTransform(w))
            before.emplace_back(w, w->Placement);
    };
    include(dynamic_cast<model::Widget*>(m_selected));
    for (model::Widget* e : m_extraSelected)
        include(e);
    if (before.empty()) {
        QRhiWidget::keyPressEvent(event);
        return;
    }
    for (auto& [w, _] : before) {
        if (dx != 0.0F)
            render::moveAxis(w->Placement.X, dx);
        if (dy != 0.0F)
            render::moveAxis(w->Placement.Y, dy);
    }
    emit placementsChanged(before);
    update();
}

void RenderView::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Alt && m_measureHeld) {
        m_measureHeld = false;
        update();
    }
    QRhiWidget::keyReleaseEvent(event);
}

void RenderView::leaveEvent(QEvent*) {
    if (m_inputMode == InputMode::Play)
        emit playCursorLeft(); // the run ends whatever hover it was tracking
    if (m_hoverInside || m_hoverPressed || m_measureHeld) {
        m_hoverInside = false;
        m_hoverPressed = false;
        m_measureHeld = false;
        update();
    }
}

void RenderView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (m_inputMode == InputMode::Play) {
        if (const auto pos = event->position(); cursorOutside(pos) == emu::CursorOutside::No)
            emit playDoublePressed(toVirtual(pos), event->button(), event->modifiers());
        return;
    }
    // Over a text view the double-click edits its text; anywhere else it keeps
    // the fit-all gesture. Topmost hit wins; TransparentInput does not exempt
    // a text view (the Empty template sets it), locked widgets do.
    const QPointF p = event->position() * devicePixelRatioF();
    const float vx = (static_cast<float>(p.x()) - m_panX) / m_zoom;
    const float vy = (static_cast<float>(p.y()) - m_panY) / m_zoom;
    for (const render::Pick& pk : std::ranges::reverse_view(m_picks)) {
        if (pk.locked)
            continue;
        if (vx < pk.rect.x || vx > pk.rect.x + pk.rect.w || vy < pk.rect.y ||
            vy > pk.rect.y + pk.rect.h)
            continue;
        if (const auto* tv = dynamic_cast<const model::WidgetTextView*>(pk.widget)) {
            // const_cast: the picked widget is one we own mutably (set via
            // non-const setRoot), stored const for the render pass
            // (см. docs/guideline-exceptions.md#5).
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            emit textEditRequested(const_cast<model::WidgetTextView*>(tv), pk.rect);
            return;
        }
    }
    m_fitPending = true;
    update();
}

QRect RenderView::virtualToWidget(const render::Rect& r) const {
    const auto dpr = static_cast<float>(devicePixelRatioF());
    const int x = static_cast<int>((m_panX + r.x * m_zoom) / dpr);
    const int y = static_cast<int>((m_panY + r.y * m_zoom) / dpr);
    const int w = static_cast<int>(r.w * m_zoom / dpr);
    const int h = static_cast<int>(r.h * m_zoom / dpr);
    return {x, y, w, h};
}

void RenderView::dragEnterEvent(QDragEnterEvent* event) {
    // A run shows a private copy of the graph; stamping a prototype into it
    // would edit something the user cannot save.
    if (m_inputMode == InputMode::Play)
        return;
    if (event->mimeData()->hasFormat(QString::fromLatin1(kPrototypeMime)) ||
        event->mimeData()->hasFormat(QString::fromLatin1(kPakEntryMime)))
        event->acceptProposedAction();
}

void RenderView::dragMoveEvent(QDragMoveEvent* event) {
    if (event->mimeData()->hasFormat(QString::fromLatin1(kPrototypeMime)) ||
        event->mimeData()->hasFormat(QString::fromLatin1(kPakEntryMime)))
        event->acceptProposedAction();
}

void RenderView::dropEvent(QDropEvent* event) {
    // Two things can land here: a prototype from the palette, and a stock
    // texture from the pak browser. They are told apart by their mime type
    // rather than by the shape of the text, so a payload that grows a field
    // cannot be mistaken for the other kind.
    const bool fromPaks = event->mimeData()->hasFormat(QString::fromLatin1(kPakEntryMime));
    const QByteArray payload = event->mimeData()->data(
        QString::fromLatin1(fromPaks ? kPakEntryMime : kPrototypeMime));
    const QStringList parts = QString::fromUtf8(payload).split(QChar(u'\n'));
    if (parts.size() != (fromPaks ? 4 : 2))
        return;
    const QPointF p = event->position() * devicePixelRatioF();
    const float vx = (static_cast<float>(p.x()) - m_panX) / m_zoom;
    const float vy = (static_cast<float>(p.y()) - m_panY) / m_zoom;
    // The widget under the drop point becomes the parent; the drop position is
    // stamped relative to its rect (empty space -> canvas coords, the window
    // falls back to the form, which spans the canvas).
    const model::Widget* hit = render::pickAt(m_picks, vx, vy);
    QPointF local(static_cast<qreal>(vx), static_cast<qreal>(vy));
    if (hit != nullptr)
        for (const render::Pick& pk : m_picks)
            if (pk.widget == hit) {
                local =
                    QPointF(static_cast<qreal>(vx - pk.rect.x), static_cast<qreal>(vy - pk.rect.y));
                break;
            }
    event->acceptProposedAction();
    // const_cast: the picked widget is one we own mutably (set via the
    // non-const setRoot); the layout API is const-in by design
    // (см. docs/guideline-exceptions.md#5).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* const parent = const_cast<model::Widget*>(hit);
    if (fromPaks) {
        emit pakTextureDropped(parts.at(0),
                               io::TextureDims{.width = parts.at(2).toInt(),
                                               .height = parts.at(3).toInt(),
                                               .type = parts.at(1),
                                               .from = io::TextureDims::From::User},
                               parent, local);
        return;
    }
    emit prototypeDropped(parts.at(0), parts.at(1), parent, local);
}

void RenderView::wheelEvent(QWheelEvent* event) {
    // In a run the wheel is the addon's (widgets declare reactionWheelUp /
    // Down); zooming the canvas stays available on Ctrl+wheel.
    if (m_inputMode == InputMode::Play && !(event->modifiers() & Qt::ControlModifier)) {
        constexpr int kAngleStepPerNotch = 120; // Qt's standard notch
        emit playWheel(toVirtual(event->position()),
                       event->angleDelta().y() / kAngleStepPerNotch);
        return;
    }
    const float factor = event->angleDelta().y() > 0 ? 1.1f : 1.0f / 1.1f;
    const float nz = std::clamp(m_zoom * factor, 0.05f, 20.0f);
    const QPointF c = event->position() * devicePixelRatioF();
    m_panX = static_cast<float>(c.x()) - (static_cast<float>(c.x()) - m_panX) * (nz / m_zoom);
    m_panY = static_cast<float>(c.y()) - (static_cast<float>(c.y()) - m_panY) * (nz / m_zoom);
    m_zoom = nz;
    m_fitFollowsViewport = false;
    flashZoom();
    update();
}

QString RenderView::graphicsDescription() const {
    if (m_rhi == nullptr)
        return {};
    const QByteArray device = m_rhi->driverInfo().deviceName;
    return QString::fromLatin1(m_rhi->backendName()) + QStringLiteral(", ") +
           (device.isEmpty() ? tr("unnamed device") : QString::fromUtf8(device));
}

} // namespace aoui::app
