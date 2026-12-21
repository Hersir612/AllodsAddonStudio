#pragma once

#include <optional>

// The headless side of the binary: every mode that answers on stdout and exits
// instead of opening the editor. main() asks here first.
namespace aoui::cli {

// Runs the mode the command line names. The answer is that mode's exit code;
// nothing means the launch is the editor's (no mode, or a switch that only
// changes how the window comes up). `argc` is taken as Qt takes it -- by
// reference, because a QCoreApplication built from it may consume arguments.
[[nodiscard]] std::optional<int> runHeadless(int& argc, char** argv);

} // namespace aoui::cli
