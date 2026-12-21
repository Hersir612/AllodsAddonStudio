#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "model/widget_enums.h"
#include "model/widget_types.h"
#include "render/inherit.h"

// Where a container puts the elements a running addon pushed into it.
//
// This is RUNTIME geometry, and that is why the C# original never read
// widgetsArrangement or elementsInterval and neither does the editor: the XDB
// declares an empty container, and only a run has elements to arrange. A
// container's ordinary XDB children -- its border, its scrollbar, anything an
// author put inside it -- keep laying themselves out from their own placement,
// exactly as before.
//
// The arithmetic below is OURS. The docs give the direction and the interval
// and nothing else: no formula for the content extent, the scroll maximum or
// how far EnsureVisible should move. What they do pin down is the shape --
// "элементы располагаются в порядке добавления", the four directions, and that
// a container that cannot scroll reports both slider ends at once -- and the
// addons that run against the real engine pin down the rest: an element's
// POSITION belongs to the container and only its size matters (ModernUI's
// AceGUI backend), the list is walked from zero (Universe, ModernDamageMeter).
namespace aoui::render {

enum class GrowthAxis : std::uint8_t { Horizontal, Vertical };
enum class GrowthDirection : std::uint8_t { Forward, Backward };

struct Growth {
    GrowthAxis axis = GrowthAxis::Vertical;
    GrowthDirection direction = GrowthDirection::Forward;
};

[[nodiscard]] constexpr Growth growthOf(model::WidgetsArrangement arrangement) {
    using A = model::WidgetsArrangement;
    switch (arrangement) {
        case A::WIDGETS_ARRANGEMENT_L2R:
            return {.axis = GrowthAxis::Horizontal, .direction = GrowthDirection::Forward};
        case A::WIDGETS_ARRANGEMENT_R2L:
            return {.axis = GrowthAxis::Horizontal, .direction = GrowthDirection::Backward};
        case A::WIDGETS_ARRANGEMENT_B2T:
            return {.axis = GrowthAxis::Vertical, .direction = GrowthDirection::Backward};
        case A::WIDGETS_ARRANGEMENT_T2B:
            break;
    }
    return {.axis = GrowthAxis::Vertical, .direction = GrowthDirection::Forward};
}

// Own value ?? prototype chain ?? the documented default (top-to-bottom).
[[nodiscard]] inline model::WidgetsArrangement effectiveArrangement(const model::Widget& w) {
    for (const model::Widget* step : prototypeChain(w))
        if (const auto* const container = dynamic_cast<const model::WidgetContainer*>(step);
            container != nullptr && container->widgetsArrangement.has_value())
            return *container->widgetsArrangement;
    return model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B;
}

// Own value ?? prototype chain ?? the documented default (0). The field sits on
// the two concrete container types rather than on their common base, so both
// are asked.
[[nodiscard]] inline float effectiveElementsInterval(const model::Widget& w) {
    for (const model::Widget* step : prototypeChain(w)) {
        if (const auto* const scroll =
                dynamic_cast<const model::WidgetScrollableContainer*>(step);
            scroll != nullptr && scroll->elementsInterval.has_value())
            return static_cast<float>(*scroll->elementsInterval);
        if (const auto* const text = dynamic_cast<const model::WidgetTextContainer*>(step);
            text != nullptr && text->elementsInterval.has_value())
            return static_cast<float>(*text->elementsInterval);
    }
    return 0.0F;
}

[[nodiscard]] inline int elementLimit(const model::Widget& w) {
    for (const auto* step : prototypeChain(w))
        if (const auto* c = dynamic_cast<const model::WidgetContainer*>(step);
            c && c->elementsLimit)
            return std::max(0, *c->elementsLimit);
    return 0;
}

[[nodiscard]] inline bool rotates(const model::Widget& w) {
    for (const auto* step : prototypeChain(w))
        if (const auto* c = dynamic_cast<const model::WidgetTextContainer*>(step);
            c && c->rotateOnLimit)
            return *c->rotateOnLimit;
    return false;
}

[[nodiscard]] inline std::optional<float> fixedExtent(const model::Widget& w) {
    for (const auto* step : prototypeChain(w))
        if (const auto* c = dynamic_cast<const model::WidgetContainer*>(step);
            c && c->elementFixedSize)
            return c->elementFixedSize;
    return {};
}

// One element's place in the flow, measured from the start edge in the growth
// direction. Kept direction-agnostic on purpose: the scroll arithmetic is then
// the same for all four arrangements, and only the final mapping to screen
// coordinates has to know which way the list grows.
struct ElementSpan {
    float start = 0.0F;
    float length = 0.0F;
};

struct ContainerFlow {
    std::vector<ElementSpan> spans; // parallel to the container's element list
    float contentLength = 0.0F;
    float viewportLength = 0.0F;

    // How far the content can be scrolled. Never negative: content shorter
    // than the window does not scroll at all, which is also the case where the
    // client reports both slider ends true.
    [[nodiscard]] float maxOffset() const {
        return std::max(0.0F, contentLength - viewportLength);
    }

    [[nodiscard]] bool scrollable() const { return maxOffset() > 0.0F; }

    [[nodiscard]] float clamp(float offset) const {
        // Written as two comparisons rather than std::clamp so a NaN offset
        // lands on 0 instead of propagating.
        if (!(offset > 0.0F))
            return 0.0F;
        return std::min(offset, maxOffset());
    }
};

// Extents in, spans out: no widgets and no rectangles, so the part that is
// easiest to get subtly wrong is the part that can be checked on its own.
[[nodiscard]] inline ContainerFlow containerFlow(std::span<const float> extents,
                                                 float viewportLength, float interval,
                                                 std::optional<float> fixed = {}) {
    ContainerFlow flow;
    flow.viewportLength = viewportLength;
    flow.spans.reserve(extents.size());
    float cursor = 0.0F;
    for (const float natural : extents) {
        const float extent = fixed.value_or(natural);
        const float length = extent > 0.0F ? extent : 0.0F; // NaN and negatives collapse
        flow.spans.push_back(ElementSpan{.start = cursor, .length = length});
        cursor += length + interval;
    }
    // The interval sits BETWEEN elements, so the last one does not add one.
    flow.contentLength = extents.empty() ? 0.0F : cursor - interval;
    return flow;
}

// The smallest offset that brings `span` fully into view, or `offset` unchanged
// when it already is ("если элемент уже полностью видим, то прокрутка не
// производится"). An element taller than the window aligns to its start, which
// is both the best that can be done and the only stable answer -- calling this
// twice must not keep moving.
[[nodiscard]] inline float offsetToReveal(const ContainerFlow& flow, const ElementSpan& span,
                                          float offset) {
    float target = offset;
    if (span.start + span.length > offset + flow.viewportLength)
        target = span.start + span.length - flow.viewportLength;
    if (span.start < target)
        target = span.start;
    return flow.clamp(target);
}

} // namespace aoui::render
