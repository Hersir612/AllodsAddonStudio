#pragma once

namespace aoui::app {

// Install the process-wide crash trap. On Windows an unhandled SEH exception
// (access violation, stack overflow, ...) is written as a readable report —
// exception code/address plus a module+offset stack — to
// %LOCALAPPDATA%/AllodsAddonStudio/crash-<pid>.txt before the process dies, so a
// user's "it crashes" report can carry the exact location. No-op elsewhere
// (POSIX builds are debugged with sanitizers/coredumps directly).
void installCrashHandler();

} // namespace aoui::app
