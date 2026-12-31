#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <QString>
#include <QStringView>

#include "emu/spell_input.h"

struct lua_State;

namespace aoui::emu {
class Debugger;
class AddonRuntime;
class GlobalConstants;
class Profiler;
}

// The addon emulator's Lua machine: one sandboxed LuaJIT state per addon, as
// in the game ("Каждое игровое дополнение использует собственный экземпляр
// Lua-машины"). This layer knows nothing about Allods -- it only provides the
// sandbox the client documents, the global-declaration rule, a watchdog and
// chunk loading that accepts the game's bytecode.
namespace aoui::emu {

// A failure from loading or running a chunk.
struct ScriptError {
    std::string chunk;  // chunk name as passed to run() (normally an absolute path)
    int line = 0;       // 1-based; 0 when unknown -- stripped bytecode carries no lines
    QString message;
    QString traceback; // empty for load (syntax/bytecode) failures
};

// How a chunk's bytes are meant to be read. Auto covers every real addon;
// the explicit values exist for tests and for diagnosing a mislabelled file.
enum class ChunkKind : std::uint8_t { Auto, Source, Bytecode };

// The "file:line:" an error message opens with, when it opens with one.
// LuaJIT truncates a long path to LUA_IDSIZE and keeps the TAIL, so `file` may
// be a fragment of a real name; anyone acting on it resolves it by suffix.
// One parser for every reader of that text -- the two location policies below
// differ in what they ACCEPT, not in how the text is read, and a second parser
// is how the '2:14:1'-in-a-message bug happened.
struct RaisedAt {
    QString file; // as LuaJIT spelled it, leading "..." stripped
    int line = 0;
    qsizetype messageFrom = 0; // index of the ':' that ends the location
};

[[nodiscard]] std::optional<RaisedAt> parseLocation(const QString& head);

// LuaJIT prefixes a script-encoded error with its UTF-8 chunk location.
[[nodiscard]] QString luaErrorText(lua_State* state, int index, QStringView fallback);

// Which file an error's location is allowed to name.
//
// OwnChunk -- a chunk being LOADED. An error raised deep inside the client's
//   shared scripts arrives as "WidgetCoreUserMods.lua:297: Assertion failed"
//   while the chunk being run is the addon's own file, and taking that 297
//   would point the editor at line 297 of the wrong file. A location naming
//   anybody else is therefore dropped and the message kept whole.
// Wherever -- a HANDLER. There is no "own file" here at all: the seam is an
//   event name, a reaction name or "DelayedCall", so the file that raised is
//   exactly the answer, and the one a person wants to open.
enum class ErrorLocation : std::uint8_t { OwnChunk, Wherever };

// Whether a piece of source is a whole chunk yet. Incomplete is what a console
// asks before deciding to wait for another line: LuaJIT's parser says so by
// ending its message with '<eof>', as Lua's own REPL has always read it.
enum class ChunkStatus : std::uint8_t { Complete, Incomplete, Error };

// Whether the state refuses writes to undeclared globals. The game enforces
// this ("Все глобальные переменные (исключая функции) перед использованием
// должны быть явно объявлены" -- Global(name, value)), so Strict is the
// faithful setting; Off exists for host-side test fixtures.
enum class GlobalGuard : std::uint8_t { Strict, Off };

// Which set of names the fresh state is denied.
//
// Client is the game's sandbox and is faithful to it: everything the client
// does not provide is nil'd out, so an addon that works here works there.
// Editor is for Lua the EDITOR itself runs -- extension plugins -- where
// `print` and `require` are not the client's to forbid but ours to define:
// the plugin host installs its own, confined to the plugin's own folder. The
// library set is the same five either way, and `load`/`loadstring`/`dofile`/
// `loadfile` stay denied in both: a plugin splits itself with `require`, and
// nothing in this editor loads a chunk of bytecode from an arbitrary path.
enum class Sandbox : std::uint8_t { Client, Editor };

// Where installRegistryModule() runs its chunk. See the method for which is
// which and why the choice exists.
enum class ModuleEnv : std::uint8_t { Private, Globals };

// Abort policy for a runaway script. The budget is counted in VM instructions
// so headless suites stay deterministic; `shouldAbort` lets the GUI add a
// wall-clock deadline without dragging a clock into this layer.
struct Watchdog {
    std::uint64_t instructionBudget = 0; // 0 = unlimited
    std::function<bool()> shouldAbort;   // consulted at every check point; null = never
};

// What the VM's single debug hook has to do, in one object with a stable
// address (the hook reads it back out of the registry). LuaJIT allows exactly
// one hook per state, so the watchdog, the profiler and the debugger cannot
// each install their own -- all three share this. Defined in the .cpp: nothing
// outside needs its shape, and Watchdog's own fields must stay exactly as
// callers write them
// (this tree makes -Wmissing-field-initializers an error, so a field added to
// an aggregate breaks every designated initializer of it).
struct HookState;

// What a seam observer is told: which of the five entries into addon Lua this
// is, and what it is about (an event name, a chunk path). SiteKind belongs to
// the profiler, which this header does not want to include -- it is an
// enum with a fixed underlying type, so naming it here is enough.
enum class SiteKind : std::uint8_t;
using SeamObserver = std::function<void(SiteKind kind, std::string_view subject)>;

// The current host-to-Lua entry, including debugger evaluations. Lua threads
// share a registry; a resumed coroutine isn't the mouse callback's thread.
class LuaInputScope {
public:
    explicit LuaInputScope(lua_State* L, SeamOrigin origin = SeamOrigin::Other);
    ~LuaInputScope();
    LuaInputScope(const LuaInputScope&) = delete ("an input scope restores its caller once");
    LuaInputScope&
    operator=(const LuaInputScope&) = delete ("an input scope restores its caller once");
    LuaInputScope(LuaInputScope&&) = delete ("an input scope restores its caller once");
    LuaInputScope& operator=(LuaInputScope&&) = delete ("an input scope restores its caller once");

    [[nodiscard]] static bool insideMouseButton(lua_State* L);
    [[nodiscard]] static SeamOrigin origin(lua_State* L);
    enum class Activity : std::uint8_t { Ordinary, PvP };
    [[nodiscard]] static bool allowsSpell(lua_State* L, Activity activity);

private:
    HookState* hooks_ = nullptr;
    lua_State* previous_ = nullptr;
    SeamOrigin previousOrigin_ = SeamOrigin::Other;
};

class LuaVm {
public:
    // Fails only if LuaJIT cannot allocate a state.
    [[nodiscard]] static std::expected<std::unique_ptr<LuaVm>, QString>
    create(GlobalGuard guard = GlobalGuard::Strict, Sandbox sandbox = Sandbox::Client);

    ~LuaVm();

    LuaVm(const LuaVm&) = delete("one lua_State, and its registry holds this object by address");
    LuaVm& operator=(const LuaVm&) = delete("one lua_State, and its registry holds this object by address");
    LuaVm(LuaVm&&) = delete("one lua_State, and its registry holds this object by address");
    LuaVm& operator=(LuaVm&&) = delete("one lua_State, and its registry holds this object by address");

    // Not const on purpose: every call of the Lua C API moves the stack, a
    // read included, so the state is handed out by a handle that may change
    // the machine. A `const LuaVm&` promises the machine is left alone.
    [[nodiscard]] lua_State* state() noexcept { return state_; }

    // Load `bytes` and call it. `chunkName` is reported back in errors and is
    // shown to scripts, so pass the absolute file path.
    [[nodiscard]] std::expected<void, ScriptError>
    run(std::span<const char> bytes, const std::string& chunkName,
        ChunkKind kind = ChunkKind::Auto);

    // Compile a chunk without running it: proves a source parses or a dump
    // loads, in the client's own dialect, with nothing executed.
    [[nodiscard]] std::expected<void, ScriptError>
    compile(std::span<const char> bytes, const std::string& chunkName,
            ChunkKind kind = ChunkKind::Auto);

    // Parses `source` without running it and says whether it is a whole chunk,
    // wants more lines, or is wrong as it stands.
    [[nodiscard]] ChunkStatus chunkStatus(std::span<const char> source) const;

    // Runs `source` like run(), with `extras` added to an environment of the
    // chunk's own: names `extras` sets are visible to this chunk and to nothing
    // else, reads fall through to the globals, and writes go to the globals as
    // they always did (a console statement still declares what it declares).
    // `extras` gets the state with the environment table at stack index `env`
    // and must leave the stack as it found it.
    [[nodiscard]] std::expected<void, ScriptError>
    runWithExtras(std::span<const char> source, const std::string& chunkName,
                  std::function_ref<void(lua_State*, int env)> extras);

    // Loads and runs `source`, keeping its single result in the registry under
    // `key` -- how a host-side Lua module (the console's pretty-printer, a
    // plugin's spec table) is reachable from C++ without ever entering _G.
    //
    // `where` says what the chunk runs in. `Private` gives it an environment of
    // its own that reads the globals RAW: a module's lookups of `require` or
    // `_VERSION` must not register as the ADDON reaching for names, which is
    // what the read guards would otherwise report. `Globals` runs it in _G like
    // any script -- the reading for a state that belongs to the chunk anyway
    // (an editor plugin), where a private environment would only surprise the
    // author whose top-level function is missing from the file it required.
    [[nodiscard]] std::expected<void, ScriptError>
    installRegistryModule(const char* key, std::span<const char> source,
                          const std::string& chunkName, ModuleEnv where = ModuleEnv::Private);

    void setWatchdog(Watchdog watchdog);
    void setSpellInputPolicy(SpellInputPolicy policy) noexcept;
    [[nodiscard]] std::optional<SpellInputCheck> lastSpellInput() const noexcept;

    // Measure this state's runs, or stop measuring (nullptr). The profiler is
    // borrowed: it must outlive the VM's use of it, which is why the runtime
    // owns both and detaches this one first.
    //
    // Setting it re-arms the hook, because the two modes want different hooks:
    // Count needs a tick often enough to attribute cheap handlers, while Time
    // wants NO hook at all where the watchdog does not need one -- any debug
    // hook keeps LuaJIT in the interpreter, and interpreter nanoseconds are not
    // the number a Time profile is asked for.
    void setProfiler(Profiler* profiler);
    [[nodiscard]] Profiler* profiler() const noexcept;

    // Watch this state's runs, or stop watching (nullptr). Borrowed on the same
    // terms as the profiler, and re-arms the hook for the same reason: a line
    // breakpoint needs LUA_MASKLINE, which no other user of the hook ever asks
    // for. The debugger is also given a way to ask for a re-arm of its own,
    // because what it needs changes while the run is going -- a breakpoint is
    // armed mid-run, and a step is asked for at a stop.
    void setDebugger(Debugger* debugger);
    [[nodiscard]] Debugger* debugger() const noexcept;

    // Told about every entry into the addon's Lua -- a third watcher beside the
    // profiler and the debugger, for something that only wants to know THAT a
    // handler ran.
    //
    // It is called from INSIDE the run, with the addon's frames on the C++
    // stack, so it may only RECORD. The editor's plugins are woken from the
    // tick, after step() has returned: plugin Lua running from here would be a
    // second Lua state entered from inside the first, and a breakpoint in it
    // would park the addon's own run in a nested event loop.
    void setSeamObserver(SeamObserver observer) { seams_ = std::move(observer); }
    [[nodiscard]] const SeamObserver& seamObserver() const noexcept { return seams_; }

    // Declare a global the way the client's Global() does (a plain rawset that
    // bypasses the guard). Values are pushed by the caller-supplied writer,
    // which must leave exactly one value on the stack.
    void declareGlobal(const char* name, std::function_ref<void(lua_State*)> push);

    // The bytecode dump version this VM emits, i.e. the byte an Allods dump's
    // header must be rewritten to. Probed from the VM itself rather than
    // hardcoded, so a LuaJIT bump cannot silently desynchronize the loader.
    [[nodiscard]] std::uint8_t bytecodeVersion() const noexcept { return bytecodeVersion_; }

private:
    friend class AddonRuntime;
    // Only installed on a freshly created, strict client VM.
    void installGlobalConstants(std::shared_ptr<GlobalConstants> scope);
    LuaVm() = default;

    // Pushes the compiled chunk on success; leaves the stack clean on failure.
    [[nodiscard]] std::expected<void, ScriptError>
    loadChunk(std::span<const char> bytes, const std::string& chunkName, ChunkKind kind);

    // Re-installs the debug hook for what the watchdog, the profiler and the
    // debugger currently need. Called whenever any of them changes.
    void applyHook();

    lua_State* state_ = nullptr;
    std::shared_ptr<GlobalConstants> constants_;
    std::uint8_t bytecodeVersion_ = 0;
    std::unique_ptr<HookState> hooks_; // stable address: the hook reads it
    SeamObserver seams_{};
};

// Records that `name` is a declared global, so the sandbox's guard lets later
// assignments to it through. Declaring is not the same as having a value:
// `Global( "muiData", nil )` leaves no key in _G, and the addon assigns the
// real value from another script later.
void markGlobalDeclared(lua_State* L, const char* name);

// Whether `name` went through that declaration path. Asking _G is not the same
// question: a name declared as nil leaves no key there, and a key can also be
// there because a host installed it directly. Read guards need the declaration,
// not the key, or `Global( "muiData", nil )` would be reported as a gap.
[[nodiscard]] bool isGlobalDeclared(lua_State* L, std::string_view name);

// __index for debugger expressions and private host modules: read a real
// global or a shared constant, without invoking the addon's metamethods.
int readGlobalWithoutGuards(lua_State* L);

// Calls the function that sits `arguments` values below the top of the stack,
// with the message handler every seam shares. Pops the function and its
// arguments; returns nothing when the call succeeded.
//
// The handler is the whole point. A pcall without one loses the raising stack:
// by the time it returns, the stack has been unwound, so the error carries
// neither a line nor a traceback -- which is what EVERY handler error in this
// emulator looked like until the three seams started sharing this.
// `results` is how many values the call is expected to leave; they are left
// where lua_pcall put them, above the caller's own base.
[[nodiscard]] std::optional<ScriptError> callWithHandler(lua_State* L, int arguments,
                                                         const std::string& chunk,
                                                         ErrorLocation policy, int results = 0);

// True when `bytes` opens with LuaJIT's dump signature (ESC 'L' 'J').
[[nodiscard]] bool isBytecode(std::span<const char> bytes) noexcept;

// True when `bytes` is a dump whose debug information was stripped: no line
// table and no local names. Every published Allods addon ships this way --
// measured, not assumed: the flags byte of Universe's and UniverseMeter's dumps
// is 0x0a (BCDUMP_F_STRIP | BCDUMP_F_FR2). It matters because a stripped
// prototype makes lj_debug_line answer 0 for every instruction, so a line
// breakpoint in such a chunk can never match and has to say so rather than
// wait forever.
[[nodiscard]] bool bytecodeIsStripped(std::span<const char> bytes) noexcept;

// The dump's version byte, or nullopt when `bytes` is not a dump.
[[nodiscard]] std::optional<std::uint8_t> bytecodeVersionOf(std::span<const char> bytes) noexcept;

} // namespace aoui::emu
