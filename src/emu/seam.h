#pragma once

#include <string_view>

#include "emu/debugger.h"
#include "emu/lua_vm.h"
#include "emu/profiler.h"

namespace aoui::emu {

// One entry into the addon's Lua: measured and watched at once.
//
// There are exactly five of these in the whole emulator -- a script being
// loaded, an event, a reaction, a DelayedCall, the frame handler -- and both
// instruments want the same five. One scope rather than two side by side,
// because a second marking of the same places is a second chance for them to
// drift apart, and because the nesting has to be exact: a debugger's stop
// happens INSIDE the measurement, so a person who steps through a handler still
// sees that handler's cost charged to it.
//
// All three watchers are optional, and a seam with none costs three predicted
// branches. They are taken from the VM rather than passed in one by one: every
// site had written `vm_->profiler(), vm_->debugger()` by hand, so the third
// watcher would have been a third thing for seven sites to remember.
class SeamScope {
public:
    SeamScope(LuaVm& vm, SiteKind kind, std::string_view subject,
              SeamOrigin origin = SeamOrigin::Other)
        : input_(vm.state(), origin), measured_(vm.profiler(), kind, subject),
          debugger_(vm.debugger()) {
        if (debugger_ != nullptr)
            debugger_->enterSeam(kind, subject);
        // Last, and only recording: an observer that did work here would do it
        // with the addon's own Lua frames still on the C++ stack.
        if (const SeamObserver& observer = vm.seamObserver(); observer)
            observer(kind, subject);
    }

    ~SeamScope() {
        if (debugger_ != nullptr)
            debugger_->leaveSeam();
    }

    SeamScope(const SeamScope&) = delete("a scope guard ends once, where it was made");
    SeamScope& operator=(const SeamScope&) = delete("a scope guard ends once, where it was made");
    SeamScope(SeamScope&&) = delete("a scope guard ends once, where it was made");
    SeamScope& operator=(SeamScope&&) = delete("a scope guard ends once, where it was made");

private:
    // Nested events, frame handlers and console evaluations are independent entries.
    LuaInputScope input_;
    Profiler::Scope measured_;
    Debugger* debugger_ = nullptr;
};

} // namespace aoui::emu
