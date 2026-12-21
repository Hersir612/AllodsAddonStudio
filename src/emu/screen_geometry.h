#pragma once

#include <algorithm>
#include <cmath>

// The game window as the client describes it to an addon
// (common.GetPosConverterParams).
//
// Three sizes, and the card is explicit about how they relate. The REFERENCE
// size is the interface scale's ("Масштаб интерфейса", 1920x1080 by default).
// The REAL size is the window in operating-system pixels. The virtual size a
// run lays out in is derived from the two: "по одной из осей равен базовому
// размеру окна, а по другой варьируется, в зависимости от пропорций окна ...
// Виртуальный размер экрана никогда не может быть меньше референсного."
//
// A run used to hold all three equal. It still starts that way -- a run starts
// one-to-one at whatever size it was given, and nothing an addon reads changes
// -- but a window that is resized part-way through now has a real size of its
// own, a virtual size the rule gives, and a scale between them that
// GetRealRect and the cursor positions events carry are measured in.
namespace aoui::emu {

struct ScreenGeometry {
    float referenceWidth = 1920.0F;
    float referenceHeight = 1080.0F;
    float realWidth = 1920.0F;
    float realHeight = 1080.0F;

    // One size for all three: how every run starts.
    [[nodiscard]] static constexpr ScreenGeometry oneToOne(float width, float height) {
        return ScreenGeometry{.referenceWidth = width,
                              .referenceHeight = height,
                              .realWidth = width,
                              .realHeight = height};
    }

    // Whether a window of this size can be meant at all. The card's own range
    // for a custom reference is [800:3840] x [600:2160]; a real window is only
    // held to being a window -- positive, finite, and not beyond what a texture
    // could cover.
    [[nodiscard]] static constexpr bool isWindowSize(float width, float height) {
        constexpr float kLargest = 16384.0F;
        return std::isfinite(width) && std::isfinite(height) && width >= 1.0F &&
               height >= 1.0F && width <= kLargest && height <= kLargest;
    }

    // Wider than the reference proportions: the height is the reference's and
    // the width follows the window; narrower: the other way round.
    [[nodiscard]] bool widerThanReference() const {
        return realWidth * referenceHeight > referenceWidth * realHeight;
    }
    [[nodiscard]] float fullVirtualWidth() const {
        return widerThanReference() ? referenceHeight * realWidth / realHeight : referenceWidth;
    }
    [[nodiscard]] float fullVirtualHeight() const {
        return widerThanReference() ? referenceHeight : referenceWidth * realHeight / realWidth;
    }

    // Real pixels per virtual unit -- the same on both axes by construction,
    // because the virtual size keeps the window's proportions.
    [[nodiscard]] float pixelsPerUnit() const { return realWidth / fullVirtualWidth(); }

    // A game window in real pixels, the unit a monitor is measured in.
    struct WindowSize {
        float width = 0.0F;
        float height = 0.0F;
        friend bool operator==(const WindowSize&, const WindowSize&) = default;
    };
    // The window a run starts in when nobody chose one: the reference size,
    // which is what the interface is drawn for, whenever the monitor has room
    // for it; on a smaller monitor as much of it as the monitor holds, never
    // below the smallest window the game supports.
    static constexpr WindowSize kPreferredWindow{.width = 1920.0F, .height = 1080.0F};
    static constexpr WindowSize kMinimumWindow{.width = 1366.0F, .height = 768.0F};
    // Each axis on its own: a 1280x1024 monitor gets 1366x1024, the widest it
    // is allowed and the tallest it has. A monitor that is not one (headless,
    // or a size nothing reported) gets the preferred window.
    [[nodiscard]] static constexpr WindowSize startWindowFor(float monitorWidth,
                                                             float monitorHeight) {
        if (!isWindowSize(monitorWidth, monitorHeight))
            return kPreferredWindow;
        return WindowSize{
            .width = std::clamp(monitorWidth, kMinimumWindow.width, kPreferredWindow.width),
            .height = std::clamp(monitorHeight, kMinimumWindow.height, kPreferredWindow.height)};
    }
};

// The rule's corners, proven where it is defined (test_emu_runtime keeps the
// whole table): a large monitor is capped, a small one floored, each axis on
// its own, and no monitor at all is the preferred window.
static_assert(ScreenGeometry::startWindowFor(3840.0F, 2160.0F) == ScreenGeometry::kPreferredWindow);
static_assert(ScreenGeometry::startWindowFor(1280.0F, 720.0F) == ScreenGeometry::kMinimumWindow);
static_assert(ScreenGeometry::startWindowFor(1280.0F, 1024.0F) ==
              ScreenGeometry::WindowSize{.width = 1366.0F, .height = 1024.0F});
static_assert(ScreenGeometry::startWindowFor(0.0F, 0.0F) == ScreenGeometry::kPreferredWindow);

} // namespace aoui::emu
