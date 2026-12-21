#pragma once

#include <optional>

class QApplication;

namespace aoui::app {

class MainWindow;

// What the environment asked of this launch, done once the window is up: the
// AOUI_* hooks the smoke suites (gui_* in CTest), the documentation's
// screenshots and a scripted first look are driven by. Open a document, raise a
// dock, run a scenario of the window's own, arm a screenshot timer.
//
// The answer is an exit code when a hook has finished the launch by itself -- a
// scenario that failed, or one that needs no event loop -- and nothing when the
// caller should enter it. The order of the hooks is part of what they mean: a
// later one acts on what an earlier one opened.
[[nodiscard]] std::optional<int> runStartupHooks(MainWindow& window, QApplication& app);

} // namespace aoui::app
