#pragma once

#include <cstdint>

namespace aoui::render {

// Which button state's appearance the canvas previews (the rest only exist in
// the model). Normal is the resting look the game shows by default. Shared by
// the layout (which layer to draw) and the text resolver (which caption).
enum class ButtonStateSel : std::uint8_t {
    Normal,
    Highlighted,
    Pushed,
    PushedHighlighted,
    Disabled
};

} // namespace aoui::render
