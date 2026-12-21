#pragma once

#include <cstdint>
#include <optional>
#include <utility>

// Which of several answers to "what is under the mouse" gets shown.
//
// The script editor has more than one thing to say about a position: the
// language server's hover text, a diagnostic sitting on that line, and -- when
// a run is stopped there -- the value the identifier holds. Qt Creator ranks
// its hover handlers by priority and lets the highest one that answers win
// (BaseHoverHandler: Tooltip < Help < Diagnostic < the debugger's value). The
// same here, with one more rule: answers arrive at different times (the
// server's comes back asynchronously), so every hover is numbered and a late
// answer to an earlier hover is dropped rather than shown over the new one.
namespace aoui::app {

enum class HoverPriority : std::uint8_t { Tooltip = 5, Help = 10, Diagnostic = 20, Debugger = 40 };

class HoverArbiter {
public:
    // A new hover started; everything older is stale from here on.
    [[nodiscard]] int begin() {
        ++m_serial;
        m_shown.reset();
        return m_serial;
    }

    // Whether an answer at `priority` to hover `serial` should be shown now:
    // it must be about the current hover, and nothing of equal or higher rank
    // may already be on screen for it. Saying yes records it as shown.
    [[nodiscard]] bool accept(int serial, HoverPriority priority) {
        if (serial != m_serial)
            return false;
        if (m_shown && std::to_underlying(*m_shown) >= std::to_underlying(priority))
            return false;
        m_shown = priority;
        return true;
    }

    [[nodiscard]] int serial() const noexcept { return m_serial; }

private:
    int m_serial = 0;
    std::optional<HoverPriority> m_shown;
};

} // namespace aoui::app
