#pragma once

#include <cstdint>

// How a breakpoint's dot is drawn in the gutter: a plain dot, one with a
// condition (a hollow centre), one switched off (a grey ring), one the run
// refused (a red ring with a bar through it). What a person reads off the
// gutter without opening the table. Its own header because both the widget
// that draws them and the dock that owns them speak it.
namespace aoui::app {

enum class BreakpointLook : std::uint8_t { Plain, Conditional, Disabled, Refused };

struct BreakpointMark {
    int line = 0; // 1-based
    BreakpointLook look = BreakpointLook::Plain;
};

} // namespace aoui::app
