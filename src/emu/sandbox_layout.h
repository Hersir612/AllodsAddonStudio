#pragma once

#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "emu/reaction_map.h"
#include "emu/screen_geometry.h"
#include "emu/widget_registry.h"
#include "model/widget.h"
#include "render/layout.h"

// The running addon's geometry: the same layout pass the canvas draws, kept for
// the questions scripts and input ask of it -- where a widget ended up
// (GetRealRect) and which widget is under the cursor.
//
// It is rebuilt lazily, and only when the registry's revision moved, because a
// script that never touches geometry should not pay for a layout per call while
// one that moves a window every frame must not read stale rectangles.
namespace aoui::emu {

enum class RepositionScope : std::uint8_t { Widget, WithContainers };

class SandboxLayout {
public:
    // The emulator's window. The game distinguishes virtual units (what
    // placements are written in) from real pixels (what GetRealRect reports);
    // a run starts with them 1:1 and keeps the scale between them in its
    // ScreenGeometry once the window is resized, so an addon's own arithmetic
    // on the two agrees with what GetPosConverterParams reports.
    static constexpr float kDefaultScreenWidth = 1920.0F;
    static constexpr float kDefaultScreenHeight = 1080.0F;

    explicit SandboxLayout(const WidgetRegistry& registry) : registry_(&registry) {}

    // Copying would duplicate the cache, and the copy would answer with a
    // layout the run has already moved past; moving would take the cache out
    // from under the run that is reading it.
    SandboxLayout(const SandboxLayout&) = delete("the layout belongs to one run");
    SandboxLayout& operator=(const SandboxLayout&) = delete("the layout belongs to one run");
    SandboxLayout(SandboxLayout&&) = delete("the layout belongs to one run");
    SandboxLayout& operator=(SandboxLayout&&) = delete("the layout belongs to one run");
    ~SandboxLayout() = default;

    void setRoot(model::Widget* root) {
        root_ = root;
        built_ = false;
        flushRepositions();
    }

    // One-to-one at `width` x `height`: how a run starts (screen_geometry.h).
    void setScreen(float width, float height) {
        setScreen(ScreenGeometry::oneToOne(width, height));
    }
    // The window resized, or its interface scale changed: the virtual size the
    // run lays out in follows the card's rule, and the layout is rebuilt.
    void setScreen(const ScreenGeometry& geometry) {
        geometry_ = geometry;
        width_ = geometry.fullVirtualWidth();
        height_ = geometry.fullVirtualHeight();
        built_ = false;
        flushRepositions();
    }

    void deferReposition(const model::Widget& widget, std::optional<render::Rect> previous) {
        if (deferredRects_.try_emplace(&widget, previous).second)
            built_ = false;
    }

    void reposition(const model::Widget& widget, RepositionScope scope = RepositionScope::Widget) {
        if (deferredRects_.erase(&widget) != 0)
            built_ = false;
        if (scope == RepositionScope::WithContainers) {
            for (auto* parent = parentOf(widget); parent != nullptr; parent = parentOf(*parent)) {
                if (dynamic_cast<const model::WidgetContainer*>(parent) != nullptr &&
                    deferredRects_.erase(parent) != 0)
                    built_ = false;
            }
        }
    }

    void flushRepositions() {
        if (!deferredRects_.empty()) {
            deferredRects_.clear();
            built_ = false;
        }
    }

    [[nodiscard]] std::optional<render::Rect> positionedRect(const model::Widget& widget,
                                                             render::Rect calculated) const {
        const auto pending = deferredRects_.find(&widget);
        return pending == deferredRects_.end() ? std::optional{calculated} : pending->second;
    }

    // Shared with the canvas. A measurement must not re-enter this layout.
    void setIntrinsicHeight(render::RunHooks::IntrinsicHeight measure) {
        intrinsicHeight_ = std::move(measure);
        built_ = false;
    }
    [[nodiscard]] const render::RunHooks::IntrinsicHeight& intrinsicHeight() const {
        return intrinsicHeight_;
    }

    // The VIRTUAL screen: what placements are measured against.
    [[nodiscard]] float screenWidth() const { return width_; }
    [[nodiscard]] float screenHeight() const { return height_; }
    // All three sizes, and the scale from virtual units to real pixels.
    [[nodiscard]] const ScreenGeometry& geometry() const { return geometry_; }
    // That scale as the layout takes it: WIDGET_ALIGN_LOW_ABS is laid out in
    // real pixels (render::PixelScale).
    [[nodiscard]] render::PixelScale pixelScale() const {
        return render::PixelScale{.pixelsPerUnit = geometry_.pixelsPerUnit()};
    }

    [[nodiscard]] const render::Layout& layout() {
        rebuildIfStale();
        return layout_;
    }

    // The scroll geometry of a running container: the window its elements live
    // in, the flow they form and the offset the run is actually showing. The
    // ONE place that turns an element list into lengths, so the container's six
    // scroll methods and the canvas can never disagree about where the content
    // is. Nullopt when the container is not laid out at all.
    struct ContainerGeometry {
        render::Rect viewport;
        render::ContainerFlow flow;
        float offset = 0.0F; // clamped to the content
    };

    [[nodiscard]] std::optional<ContainerGeometry> containerGeometry(
        const model::Widget& container) {
        const std::optional<render::Rect> own = rectOf(container); // also rebuilds
        if (!own.has_value())
            return std::nullopt;
        const render::Rect viewport = render::containerViewport(container, *own, pixelScale());
        const render::Growth growth = render::growthOf(render::effectiveArrangement(container));
        const std::span<model::Widget* const> elements = registry_->elementsOf(container);
        std::vector<float> extents;
        extents.reserve(elements.size());
        for (const model::Widget* element : elements)
            extents.push_back(
                element == nullptr
                    ? 0.0F
                    : render::elementExtent(*element, viewport, growth.axis, pixelScale()));
        render::ContainerFlow flow = render::containerFlow(
            extents, growth.axis == render::GrowthAxis::Vertical ? viewport.h : viewport.w,
            render::effectiveElementsInterval(container), render::fixedExtent(container));
        const float offset = flow.clamp(registry_->requestedOffset(container));
        return ContainerGeometry{
            .viewport = viewport, .flow = std::move(flow), .offset = offset};
    }

    // Where `widget` is on screen, or nullopt when it is not laid out at all --
    // a hidden widget and everything under it produce no rectangle, which is
    // also why a script must not treat this as "the widget is gone".
    [[nodiscard]] std::optional<render::Rect> rectOf(const model::Widget& widget) {
        rebuildIfStale();
        const auto it = rects_.find(&widget);
        return it == rects_.end() ? std::nullopt : std::optional{it->second};
    }

    // Both GetRealRect and GetActiveChildrenRects report absolute pixels.
    [[nodiscard]] render::Rect realRectOf(const model::Widget& widget) {
        const auto box = rectOf(widget).value_or(render::Rect{});
        const float scale = geometry_.pixelsPerUnit();
        return {.x = box.x * scale, .y = box.y * scale, .w = box.w * scale, .h = box.h * scale};
    }

    // The topmost input-capturing widget at the point, as a click would find it.
    // Drawn last wins, so the search runs back to front.
    [[nodiscard]] const model::Widget* pickAt(float vx, float vy) {
        rebuildIfStale();
        for (const render::Pick& pick : std::ranges::reverse_view(layout_.picks))
            if (pick.pickable && pick.widget != nullptr &&
                render::containsPoint(pick.rect, pick.clip, vx, vy) && isShown(*pick.widget))
                return pick.widget;
        return nullptr;
    }

    // Which widgets a cursor at this point is "over" as far as reactions are
    // concerned, in draw order: the widget a click would hit (or the nearest
    // ancestor that asked to be told about pointing, since a button's own text
    // child captures nothing), plus every widget whose forceReactionOnPointing
    // asks to be told regardless of whether it takes clicks at all.
    [[nodiscard]] std::vector<const model::Widget*> pointingTargets(float vx, float vy) {
        rebuildIfStale();
        std::vector<const model::Widget*> out;
        const model::Widget* const picked = pickAt(vx, vy);
        const model::Widget* announcing = nullptr;
        for (const model::Widget* step = picked; step != nullptr; step = parentOf(*step))
            if (!reactionFor(*step, ReactionTrigger::Pointing).empty()) {
                announcing = step;
                break;
            }
        for (const render::Pick& pick : layout_.picks) {
            if (pick.widget == nullptr)
                continue;
            const bool forced = pointingIgnoresPicking(*pick.widget) &&
                                render::containsPoint(pick.rect, pick.clip, vx, vy) &&
                                isShown(*pick.widget);
            if (forced || pick.widget == announcing)
                out.push_back(pick.widget);
        }
        return out;
    }

    // Whether a run honours the documented default (clipContent absent meaning
    // true) as well as explicit declarations. Off by default even inside a run:
    // the honest default re-cuts every addon at once, so it is a decision, not
    // a side effect of starting the emulator.
    void setClipPolicy(render::LayoutOptions::ClipPolicy policy) {
        if (clipPolicy_ == policy)
            return;
        clipPolicy_ = policy;
        built_ = false;
        flushRepositions();
    }
    [[nodiscard]] render::LayoutOptions::ClipPolicy clipPolicy() const { return clipPolicy_; }

    // Whether `widget` is actually on screen: itself shown, and nothing above it
    // hidden. A widget answers the cursor only while this holds, and so does a
    // drag it started.
    //
    // This layout is GEOMETRY, and it lays hidden widgets out on purpose: a
    // script routinely places a window while it is still hidden and shows it
    // afterwards, and GetRealRect / EnsureVisible / a drag all read that
    // rectangle. So having a rectangle is NOT the same question, and everything
    // in a run that means "the player can see this" has to ask this one.
    //
    // Which is also why this class has no visibility policy of its own: what a
    // run DRAWS is the canvas's business (render::LayoutOptions::VisibilityPolicy,
    // set from the emulator dock), and giving rectOf the same treatment would
    // take the geometry away from every script that legitimately asks for it.
    [[nodiscard]] bool shownHere(const model::Widget& widget) const {
        return registry_->worldWidgetVisible(widget) &&
               render::effectiveFlag(widget, &model::Widget::Visible, render::WhenUnset::On);
    }
    [[nodiscard]] bool isShown(const model::Widget& widget) const {
        for (const model::Widget* step = &widget; step != nullptr; step = parentOf(*step))
            if (!shownHere(*step))
                return false;
        return true;
    }

private:
    // NB there is deliberately no private "is the point inside this rectangle"
    // here any more: render::containsPoint answers it WITH the clip window, and
    // a second one that forgot about clipping is how a row scrolled out of its
    // container stayed hoverable.

    [[nodiscard]] const model::Widget* parentOf(const model::Widget& widget) const {
        const WidgetRegistry::Record* const record = registry_->find(widget);
        return record == nullptr ? nullptr : record->parent;
    }

    void rebuildIfStale() {
        if (built_ && revision_ == registry_->revision())
            return;
        // The knobs a run sets for itself: what its containers hold, that a
        // widget which declares clipContent actually clips, and how many real
        // pixels its window gives a virtual unit (for LOW_ABS). The editor's
        // canvas clips nothing (a run is where the game's behaviour belongs),
        // and everything else in LayoutOptions is the editor's business.
        render::LayoutOptions options;
        options.clipPolicy = clipPolicy_;
        options.pixelScale = pixelScale();
        options.run.containerState = [this](const model::Widget& widget) {
            render::RunHooks::ContainerState state;
            const std::span<model::Widget* const> elements = registry_->elementsOf(widget);
            state.elements.assign(elements.begin(), elements.end());
            state.offset = registry_->requestedOffset(widget);
            return state;
        };
        options.run.intrinsicHeight = intrinsicHeight_;
        options.run.position = [this](const model::Widget& widget, render::Rect calculated) {
            return positionedRect(widget, calculated);
        };
        layout_ = root_ != nullptr ? render::layoutWidget(*root_, width_, height_, options)
                                   : render::Layout{};
        rects_.clear();
        // Draw order puts parents first, so a later entry for the same widget
        // (a prototype-sourced duplicate) is the one the canvas shows.
        for (const render::Pick& pick : layout_.picks)
            if (pick.widget != nullptr)
                rects_[pick.widget] = pick.rect;
        revision_ = registry_->revision();
        built_ = true;
    }

    render::RunHooks::IntrinsicHeight intrinsicHeight_{};
    const WidgetRegistry* registry_;
    model::Widget* root_ = nullptr;
    ScreenGeometry geometry_ = ScreenGeometry::oneToOne(kDefaultScreenWidth, kDefaultScreenHeight);
    float width_ = kDefaultScreenWidth;
    float height_ = kDefaultScreenHeight;
    render::Layout layout_;
    std::unordered_map<const model::Widget*, render::Rect> rects_;
    std::unordered_map<const model::Widget*, std::optional<render::Rect>> deferredRects_;
    std::uint64_t revision_ = 0;
    bool built_ = false;
    render::LayoutOptions::ClipPolicy clipPolicy_ =
        render::LayoutOptions::ClipPolicy::Declared;
};

} // namespace aoui::emu
