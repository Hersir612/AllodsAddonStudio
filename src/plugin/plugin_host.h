#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QObject>
#include <QString>
#include <QStringView>

#include "emu/lua_vm.h"
#include "plugin/plugin_spec.h"

namespace aoui::plugin {

class HookRegistry;

// Pushes a call's arguments and answers how many values it left on the stack.
// A writer that leaves a different number than it returns is the one bug this
// signature cannot prevent; everything else about the call is the host's.
using PayloadWriter = std::function<int(lua_State*)>;

// Whether this plugin may run this command right now, and why not when it may
// not. Set by the editor, which is the only layer that knows about grants; the
// command layer below stays a catalog and a dispatcher.
using CommandGate = std::function<std::optional<QString>(QStringView id)>;

// What one entry into a plugin's Lua may cost before it is cut off.
//
// Qt Creator has nothing of the sort -- a Lua plugin there can spin forever and
// the IDE is simply gone. This editor already owns a watchdog (the emulator's,
// for runaway addons), so a plugin gets the same treatment for free: a budget
// in VM instructions so headless suites stay deterministic, and a wall-clock
// deadline for the loop that is slow rather than infinite.
struct Limits {
    std::uint64_t instructionBudget = 200'000'000;
    std::chrono::milliseconds deadline{2000};
    // Aborted calls in a row before the plugin is switched off. A plugin whose
    // every callback runs away is not "occasionally slow", and leaving it armed
    // means the editor stutters once per event for the rest of the session.
    int strikesBeforeDisable = 3;
};

// One plugin, loaded: its own Lua state and its own connection guard.
//
// Those two objects ARE the unload. Every signal wired on this plugin's behalf
// names `guard()` as its receiver context, so deleting the host disconnects the
// lot in one step and no callback can outlive the state it would run in. It is
// the single load-bearing idea taken from Qt Creator's Lua support, and the
// only one -- their engine opens `io`, `os`, `debug` and `package` to every
// plugin, which this one does not.
class PluginHost {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<PluginHost>, QString>
    create(PluginSpec spec, Limits limits = {});

    ~PluginHost();

    PluginHost(const PluginHost&) = delete("one Lua state per plugin, and it holds this host by address");
    PluginHost& operator=(const PluginHost&) = delete("one Lua state per plugin, and it holds this host by address");
    PluginHost(PluginHost&&) = delete("one Lua state per plugin, and it holds this host by address");
    PluginHost& operator=(PluginHost&&) = delete("one Lua state per plugin, and it holds this host by address");

    [[nodiscard]] const PluginSpec& spec() const noexcept { return spec_; }
    [[nodiscard]] emu::LuaVm& vm() noexcept { return *vm_; }
    // Not const for the reason LuaVm::state() is not: the handle changes the
    // machine.
    [[nodiscard]] lua_State* state() noexcept { return vm_->state(); }
    // The connection context for everything wired on this plugin's behalf.
    [[nodiscard]] QObject* guard() noexcept { return &guard_; }

    // Runs <dir>/<id>.lua in this state, keeps the table it returns, connects
    // what its `hooks` table asks for, then calls `setup`.
    //
    // Install the editor's API into the state BEFORE calling this: the file
    // runs as itself, and a spec whose top level reaches for `aoui` should find
    // it there.
    [[nodiscard]] std::expected<void, emu::ScriptError> start(HookRegistry& hooks);

    // Keeps the function at `index` alive in this state's registry and answers
    // the reference to call it by. The stack is left as it was found.
    [[nodiscard]] std::expected<int, QString> keepFunction(int index);

    // THE door into plugin code: arms the watchdog, calls under the shared
    // message handler (so an error arrives with its traceback rather than
    // after the stack is gone), and counts a strike against the plugin.
    [[nodiscard]] std::expected<void, emu::ScriptError> call(int ref, const PayloadWriter& payload);
    // The same, for a call that wants no arguments.
    [[nodiscard]] std::expected<void, emu::ScriptError> call(int ref);

    void setCommandGate(CommandGate gate) { gate_ = std::move(gate); }
    [[nodiscard]] const CommandGate& commandGate() const noexcept { return gate_; }

    // Where a failed call is reported. Set it before start(): a hook fires
    // from a Qt connection whose caller has no idea a plugin is involved and no
    // place to put an error, so the host carries the reporter rather than
    // handing the failure back to a caller that will drop it.
    using ErrorSink = std::function<void(const PluginSpec&, const emu::ScriptError&)>;
    void setErrorSink(ErrorSink sink) { errors_ = std::move(sink); }

    // Switched off after too many aborted calls; nothing else is invoked.
    [[nodiscard]] bool disabled() const noexcept { return disabled_; }
    [[nodiscard]] int strikes() const noexcept { return strikes_; }
    // What switched it off, for the row in Problems and the settings page.
    [[nodiscard]] const QString& disabledBecause() const noexcept { return disabledBecause_; }

private:
    PluginHost(PluginSpec spec, Limits limits);

    void armWatchdog();
    void countStrike(const emu::ScriptError& failed);

    PluginSpec spec_;
    Limits limits_;
    std::unique_ptr<emu::LuaVm> vm_;
    QObject guard_;
    // How deep into plugin code we already are. The budget is armed at the
    // outermost entry only: a hook that calls back into the plugin must not
    // hand it a fresh budget, or a runaway that recurses would never be cut.
    int depth_ = 0;
    int strikes_ = 0;
    bool disabled_ = false;
    QString disabledBecause_{};
    ErrorSink errors_{};
    CommandGate gate_{};
};

// The host whose state this is, or null. Kept as light userdata in the state's
// registry the way the emulator's world host keeps itself (host_world.cpp), so
// a C function called from Lua can find its way back to the plugin that called
// it -- which is the only way a binding can ask "may THIS plugin do that".
[[nodiscard]] PluginHost* hostOfState(lua_State* state);

} // namespace aoui::plugin
