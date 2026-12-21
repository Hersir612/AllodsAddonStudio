#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "render/layout.h"

// Align / distribute / same-size math for a canvas multi-selection. Pure and
// header-only (like the layout math), so it is unit-tested directly and the view
// only feeds the results to moveAxis / resizeHighEdge. Everything is in virtual
// pixels -- the same space the layout Rects live in.
namespace aoui::render {

enum class ArrangeOp : std::uint8_t {
    AlignLeft, AlignRight, AlignHCenter,
    AlignTop, AlignBottom, AlignVCenter,
    DistributeH, DistributeV,
    SameWidth, SameHeight,
};

// The per-item adjustment to reach the arranged state: a translation (dx, dy)
// and/or a size change (dw, dh, applied by moving the high edge).
struct ArrangeDelta {
    float dx = 0, dy = 0, dw = 0, dh = 0;
};

[[nodiscard]] inline bool isDistribute(ArrangeOp op) {
    return op == ArrangeOp::DistributeH || op == ArrangeOp::DistributeV;
}

// Per-rect deltas for `op`. `anchor` indexes the key rect (the primary
// selection) for the same-size ops; ignored otherwise. Result is the same length
// as `rects`, all-zero where nothing moves. Fewer than two rects -- or three for
// a distribute -- yields all-zero (an arrange needs at least a pair).
[[nodiscard]] inline std::vector<ArrangeDelta> arrangeDeltas(const std::vector<Rect>& rects,
                                                             ArrangeOp op, int anchor) {
    std::vector<ArrangeDelta> out(rects.size());
    const std::size_t n = rects.size();
    if (n < 2 || (isDistribute(op) && n < 3))
        return out;

    const auto cx = [](const Rect& r) { return r.x + r.w * 0.5f; };
    const auto cy = [](const Rect& r) { return r.y + r.h * 0.5f; };

    const Rect& seed = rects.front(); // n >= 2 by the guard above
    float minL = seed.x, maxR = seed.x + seed.w;
    float minT = seed.y, maxB = seed.y + seed.h;
    for (const Rect& r : rects) {
        minL = std::min(minL, r.x);
        maxR = std::max(maxR, r.x + r.w);
        minT = std::min(minT, r.y);
        maxB = std::max(maxB, r.y + r.h);
    }

    // `out` was sized from `rects`, so the two walk in step -- zip says that,
    // and the parallel index that used to say it is gone.
    const auto paired = [&] { return std::views::zip(out, rects); };

    switch (op) {
        case ArrangeOp::AlignLeft:
            for (auto&& [d, r] : paired()) d.dx = minL - r.x;
            break;
        case ArrangeOp::AlignRight:
            for (auto&& [d, r] : paired()) d.dx = maxR - (r.x + r.w);
            break;
        case ArrangeOp::AlignHCenter: {
            const float c = (minL + maxR) * 0.5f;
            for (auto&& [d, r] : paired()) d.dx = c - cx(r);
            break;
        }
        case ArrangeOp::AlignTop:
            for (auto&& [d, r] : paired()) d.dy = minT - r.y;
            break;
        case ArrangeOp::AlignBottom:
            for (auto&& [d, r] : paired()) d.dy = maxB - (r.y + r.h);
            break;
        case ArrangeOp::AlignVCenter: {
            const float c = (minT + maxB) * 0.5f;
            for (auto&& [d, r] : paired()) d.dy = c - cy(r);
            break;
        }
        case ArrangeOp::DistributeH:
        case ArrangeOp::DistributeV: {
            const bool horiz = op == ArrangeOp::DistributeH;
            // `order` is filled by iota over n == rects.size() == out.size(),
            // so every element of it is a position in both.
            const std::span<const Rect> byIndex{rects};
            const std::span<ArrangeDelta> deltaAt{out};
            const auto center = [&](std::size_t i) {
                const Rect& r = byIndex.subspan(i).front();
                return horiz ? cx(r) : cy(r);
            };
            std::vector<std::size_t> order(n);
            std::ranges::iota(order, std::size_t{0});
            std::ranges::sort(order,
                              [&](std::size_t a, std::size_t b) { return center(a) < center(b); });
            const float first = center(order.front());
            const float step = (center(order.back()) - first) / static_cast<float>(n - 1);
            for (std::size_t k = 1; k + 1 < n; ++k) { // endpoints stay put
                const std::size_t idx = std::span{order}.subspan(k).front();
                ArrangeDelta& d = deltaAt.subspan(idx).front();
                const float target = first + step * static_cast<float>(k);
                (horiz ? d.dx : d.dy) = target - center(idx);
            }
            break;
        }
        case ArrangeOp::SameWidth: {
            // `key` is `anchor` clamped into [0, n) by the very expression
            // that produces it, and n == rects.size().
            const std::size_t key =
                anchor >= 0 && std::cmp_less(anchor, n) ? static_cast<std::size_t>(anchor) : 0;
            const float w = std::span{rects}.subspan(key).front().w;
            for (auto&& [d, r] : paired()) d.dw = w - r.w;
            break;
        }
        case ArrangeOp::SameHeight: {
            const std::size_t key =
                anchor >= 0 && std::cmp_less(anchor, n) ? static_cast<std::size_t>(anchor) : 0;
            const float h = std::span{rects}.subspan(key).front().h;
            for (auto&& [d, r] : paired()) d.dh = h - r.h;
            break;
        }
    }
    return out;
}

} // namespace aoui::render
