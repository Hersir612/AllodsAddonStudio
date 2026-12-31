#include "emu/lua_vm.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QByteArrayView>
#include <QStringView>
#include <lua.hpp>

#include "emu/debugger.h"
#include "emu/global_constants.h"
#include "emu/lua_string.h"
#include "emu/profiler.h"
#include "emu/sandbox_surface.h"
#include "emu/spell_input.h"
#include "io/lua_text.h"

namespace aoui::emu {

// What the one hook this state is allowed has to do. All three users are
// optional and all three are consulted from the same callback, because LuaJIT
// keeps one hook per state and a second lua_sethook would silently evict the
// first.
struct HookState {
    lua_State* inputThread = nullptr;
    SeamOrigin inputOrigin = SeamOrigin::Other;
    SpellInputPolicy spellPolicy = SpellInputPolicy::Compatible;
    std::optional<SpellInputCheck> lastSpellInput{};
    Watchdog watchdog;
    Profiler* profiler = nullptr;
    Debugger* debugger = nullptr;
    // Instructions between count hooks, as currently installed. Read back by
    // the hook: the budget is spent in INSTRUCTIONS, so subtracting a constant
    // while the interval moves would make the budget drain at the wrong rate
    // (fifty times too fast under a profiler, which would abort addons for the
    // sole reason that someone measured them).
    int interval = 0;
};

namespace {

// LuaJIT dump signature; see lj_bcdump.h (BCDUMP_HEAD1..3 + version byte).
constexpr std::array<char, 3> kDumpSignature{'\x1b', 'L', 'J'};
constexpr std::size_t kDumpVersionOffset = 3;
constexpr std::size_t kDumpFlagsOffset = 4;
// The dump version the game stamps. LuaJIT reserves 0x80 and up for private
// formats (lj_bcdump.h), and Allods took 0xa1 -- but its payload is stock, so
// the byte alone separates its dumps from ours. Older client-era dumps carry
// version 1 (LuaJIT 2.0, no FR2) and are genuinely unloadable here, which is
// why only this one value is rewritten and everything else is refused by name.
constexpr std::uint8_t kAllodsDumpVersion = 0xa1;
constexpr std::size_t kDumpHeaderMin = 5; // signature + version + flags
// BCDUMP_F_STRIP (lj_bcdump.h): the dump carries no line table and no local
// names. Every published Allods addon is stamped with it.
constexpr std::uint8_t kDumpFlagStrip = 0x02;

// One byte of a dump's header, or nothing when this is not a dump at all.
//
// Total by construction, which matters because `bytes` is a file an addon
// shipped: the signature test decides whether there is a header to read, and
// the assert pins that the offset asked for is inside the header it proved --
// so the read below cannot walk off the end whatever the file says.
template <std::size_t Offset>
[[nodiscard]] std::optional<std::uint8_t> headerByteOf(std::span<const char> bytes) noexcept {
    static_assert(Offset < kDumpHeaderMin, "a header offset must lie inside the dump header");
    if (!isBytecode(bytes))
        return std::nullopt;
    return static_cast<std::uint8_t>(bytes.subspan(Offset).front());
}

// Instructions between watchdog checks: small enough that a tight loop is cut
// promptly, large enough that the hook is not a measurable tax.
constexpr int kHookInterval = 10000;

// Registry table of names Global() has declared, whatever their value.
constexpr const char* kDeclaredGlobalsKey = "aoui.globals.declared";

// The two of kBannedGlobals (emu/sandbox_surface.h) the EDITOR's own Lua keeps -- not because they
// are safe as LuaJIT ships them, but because the plugin host replaces both before a plugin runs:
// `print` becomes a line in the Output dock, `require` a loader confined to the plugin's own
// folder. Leaving them nil'd would make the host's own definitions look like the client's forbidden
// names coming back.
constexpr std::array kEditorKeeps{"print", "require"};

[[nodiscard]] bool deniedIn(const char* name, Sandbox sandbox) {
    if (sandbox == Sandbox::Client)
        return true;
    return !std::ranges::any_of(
        kEditorKeeps, [name](const char* kept) { return std::string_view{kept} == name; });
}

[[nodiscard]] HookState* hooksOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "aoui.watchdog");
    auto* const state = static_cast<HookState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return state;
}

void watchdogHook(lua_State* L, lua_Debug* ar) {
    HookState* const hooks = hooksOf(L);
    if (hooks == nullptr || ar == nullptr)
        return;

    // A line arrives only when the debugger asked for lines -- nobody else ever
    // does, and any hook at all costs the JIT. The raise is here rather than
    // inside the debugger because luaL_error longjmps: doing it down there would
    // jump straight past the destructors of the stack snapshot it had just
    // built.
    if (ar->event == LUA_HOOKLINE) {
        if (hooks->debugger != nullptr && hooks->debugger->onLine(L, ar) == StopOutcome::Abort)
            luaL_error(L, "run stopped by the debugger");
        return;
    }
    // Call and return arrive when the profiler asked to follow them, or when
    // the debugger is watching for a call into the API; the watchdog has no
    // business with either.
    if (ar->event == LUA_HOOKCALL) {
        // The debugger goes first: the profiler's onCall reads the callee out
        // of `ar` and leaves the stack as it found it, but a stop is a place
        // the run may never come back from, and a call the run never made
        // should not be counted as one it did.
        if (hooks->debugger != nullptr && hooks->debugger->onCall(L, ar) == StopOutcome::Abort)
            luaL_error(L, "run stopped by the debugger");
        if (hooks->profiler != nullptr)
            hooks->profiler->onCall(L, ar);
        return;
    }
    // A proper tail call reuses its caller's slot, and LuaJIT reports the
    // collapsed return as TAILRET rather than RET -- one of each per call
    // either way, so both close exactly one frame. Measured, not assumed:
    // `tailCallsKeepTheShadowStackBalanced` runs five hundred tail calls and
    // then checks that the functions' self-ticks still add up to the seam's,
    // which an unbalanced stack could not do.
    if (ar->event == LUA_HOOKRET || ar->event == LUA_HOOKTAILRET) {
        if (hooks->profiler != nullptr)
            hooks->profiler->onReturn();
        return;
    }
    if (ar->event != LUA_HOOKCOUNT)
        return;

    // A stop asked for where raising was unsafe -- at a seam scope, or inside a
    // message handler, both of which sit between C++ frames that own memory --
    // is honoured here, at the first point where a longjmp costs nothing.
    if (hooks->debugger != nullptr && hooks->debugger->pending() == StopOutcome::Abort)
        luaL_error(L, "run stopped by the debugger");

    // The profiler is charged before the watchdog can raise: work the addon
    // did is work it did, whether or not this tick is the one that stops it.
    if (hooks->profiler != nullptr)
        hooks->profiler->onTick();

    Watchdog& watchdog = hooks->watchdog;
    if (watchdog.instructionBudget != 0) {
        const auto step = static_cast<std::uint64_t>(hooks->interval);
        watchdog.instructionBudget =
            watchdog.instructionBudget > step ? watchdog.instructionBudget - step : 0;
        if (watchdog.instructionBudget == 0) {
            luaL_error(L, "script aborted: instruction budget exhausted");
            return;
        }
    }
    if (watchdog.shouldAbort && watchdog.shouldAbort())
        luaL_error(L, "script aborted: time budget exhausted");
}

// __newindex on _G: the client allows implicit global FUNCTION definitions but
// rejects implicit global VARIABLES, which is why every addon calls Global().
//
// Declared names are tracked in their own registry table rather than by looking
// for the key in _G: `Global( "muiData", nil )` declares a name whose value is
// nil, which leaves no key behind -- and ModernUI does exactly that, then
// assigns the real table later from another script.
int guardNewIndex(lua_State* L) {
    if (userGlobalConstant(L, 2).has_value())
        return luaL_error(L, "cannot assign to global constant '%s'", lua_tostring(L, 2));
    if (lua_type(L, 3) == LUA_TFUNCTION) {
        lua_rawset(L, 1);
        return 0;
    }
    lua_getfield(L, LUA_REGISTRYINDEX, kDeclaredGlobalsKey);
    if (lua_istable(L, -1)) {
        lua_pushvalue(L, 2);
        lua_rawget(L, -2);
        const bool declared = !lua_isnil(L, -1);
        lua_pop(L, 2);
        if (declared) {
            lua_rawset(L, 1);
            return 0;
        }
    } else {
        lua_pop(L, 1);
    }
    const char* const name = lua_tostring(L, 2);
    return luaL_error(L, "undeclared global '%s' -- declare it with Global(name, value)",
                      name != nullptr ? name : "?");
}

// Collects a call stack without the debug library (which the sandbox omits).
[[nodiscard]] QString buildTraceback(lua_State* L) {
    QString out;
    lua_Debug ar;
    for (int level = 1; lua_getstack(L, level, &ar) != 0; ++level) {
        if (lua_getinfo(L, "Sln", &ar) == 0)
            break;
        if (!out.isEmpty())
            out += u'\n';
        out += QStringLiteral("  %1:%2")
                   .arg(QString::fromUtf8(ar.short_src))
                   .arg(ar.currentline > 0 ? QString::number(ar.currentline)
                                           : QStringLiteral("?"));
        if (ar.name != nullptr)
            out += QStringLiteral(" in %1 '%2'")
                       .arg(QString::fromUtf8(ar.namewhat), textFromLuaBytes(L, ar.name));
    }
    return out;
}

// Lua 5.1 keeps exactly one value from a message handler, so the traceback is
// stashed in the registry instead of returned alongside the message.
//
// This is also the one place where an error can be looked at with the raising
// stack still standing: by the time pcall returns, it has been unwound. That is
// why every seam now installs this handler, and why "break on error" lives
// here.
int messageHandler(lua_State* L) {
    if (const HookState* const hooks = hooksOf(L); hooks != nullptr && hooks->debugger != nullptr) {
        const auto raised = luaErrorText(L, 1, u"(non-string error)");
        hooks->debugger->onError(L, raised.toStdString());
    }
    const QString trace = buildTraceback(L);
    lua_pushstring(L, trace.toUtf8().constData());
    lua_setfield(L, LUA_REGISTRYINDEX, "aoui.traceback");
    if (lua_tostring(L, 1) == nullptr)
        lua_pushstring(L, "(non-string error)");
    else
        lua_pushvalue(L, 1);
    return 1;
}

} // namespace

std::optional<RaisedAt> parseLocation(const QString& head) {
    // Lua writes a location as "%s:%d: " (luaL_where), so the colon that ends
    // one is followed by a SPACE. That single character is what tells a
    // location from a ":12:" inside the message itself, and messages do carry
    // them: "no child named '2:14:1' in 'Devices'" made this parser read the
    // location as everything up to the '2', so the chunk stopped matching, the
    // line stayed 0 and the message kept the path LuaJIT had cut -- which put
    // a fragment of this machine's absolute path into the corpus baseline.
    //
    // First such match, not the last: a nested error ("a.lua:5: b.lua:7: boom")
    // opens with the outermost location, which is the one this reports. The
    // last-match fallback stays for a message that is nothing but a location.
    qsizetype bestLine = -1;
    qsizetype bestEnd = -1;
    qsizetype lastLine = -1;
    qsizetype lastEnd = -1;
    for (qsizetype i = head.indexOf(u':'); i >= 0; i = head.indexOf(u':', i + 1)) {
        qsizetype j = i + 1;
        while (j < head.size() && head.at(j).isDigit())
            ++j;
        if (j == i + 1 || j >= head.size() || head.at(j) != u':')
            continue;
        lastLine = i;
        lastEnd = j;
        if (bestLine < 0 && (j + 1 >= head.size() || head.at(j + 1) == u' ')) {
            bestLine = i;
            bestEnd = j;
        }
    }
    if (bestLine < 0) {
        bestLine = lastLine;
        bestEnd = lastEnd;
    }
    if (bestLine < 0)
        return std::nullopt;
    QString named = head.left(bestLine);
    while (named.startsWith(u'.'))
        named.remove(0, 1);
    if (named.isEmpty())
        return std::nullopt;
    bool ok = false;
    const int line = head.mid(bestLine + 1, bestEnd - bestLine - 1).toInt(&ok);
    if (!ok)
        return std::nullopt;
    return RaisedAt{.file = named, .line = line, .messageFrom = bestEnd};
}

// The loader names the chunk in UTF-8. LuaJIT prefixes that path and a line
// number to messages whose own bytes belong to the script's encoding.
QString luaErrorText(lua_State* state, int index, QStringView fallback) {
    std::size_t length = 0;
    const char* const text = lua_tolstring(state, index, &length);
    if (text == nullptr)
        return fallback.toString();
    const QByteArrayView bytes(text, static_cast<qsizetype>(length));
    const auto encoding = scriptEncoding(state);
    if (encoding == io::LuaEncoding::Utf8)
        return QString::fromUtf8(bytes);
    // One code unit per byte keeps the location offset valid for the raw bytes.
    const auto location = parseLocation(QString::fromLatin1(bytes).section(u'\n', 0, 0));
    if (!location || !bytes.first(location->messageFrom + 1).isValidUtf8())
        return io::decodeLuaBytesAs(bytes, encoding);
    const auto start = location->messageFrom + 1;
    return QString::fromUtf8(bytes.first(start)) +
           io::decodeLuaBytesAs(bytes.sliced(start), encoding);
}

namespace {

// Splits "chunk:12: message" into its line and its message, under one of the
// two policies ErrorLocation names (lua_vm.h says why there are two). Stripped
// bytecode carries no line information at all; then line stays 0 and the
// message is kept whole.
void splitLocation(const QString& raw, const std::string& chunkName, ScriptError& out,
                   ErrorLocation policy) {
    out.message = raw;
    const qsizetype firstBreak = raw.indexOf(u'\n');
    const QString head = firstBreak < 0 ? raw : raw.left(firstBreak);
    const std::optional<RaisedAt> at = parseLocation(head);
    if (!at)
        return;
    // LuaJIT truncates short_src for long paths ("...mmon/CoreScripts/
    // WidgetCoreUserMods.lua"), so the comparison is by suffix.
    if (policy == ErrorLocation::OwnChunk &&
        !QString::fromStdString(chunkName).endsWith(at->file))
        return; // raised somewhere else: keep the message, claim no line
    if (policy == ErrorLocation::Wherever)
        out.chunk = at->file.toStdString();
    out.line = at->line;
    out.message = raw.mid(at->messageFrom + 1).trimmed();
}

} // namespace

bool isBytecode(std::span<const char> bytes) noexcept {
    return bytes.size() >= kDumpHeaderMin &&
           std::equal(kDumpSignature.begin(), kDumpSignature.end(), bytes.begin());
}

std::optional<std::uint8_t> bytecodeVersionOf(std::span<const char> bytes) noexcept {
    return headerByteOf<kDumpVersionOffset>(bytes);
}

bool bytecodeIsStripped(std::span<const char> bytes) noexcept {
    const std::optional<std::uint8_t> flags = headerByteOf<kDumpFlagsOffset>(bytes);
    return flags.has_value() && (*flags & kDumpFlagStrip) != 0;
}

std::expected<std::unique_ptr<LuaVm>, QString> LuaVm::create(GlobalGuard guard, Sandbox sandbox) {
    std::unique_ptr<LuaVm> vm{new LuaVm};
    vm->state_ = luaL_newstate();
    if (vm->state_ == nullptr)
        return std::unexpected(QStringLiteral("out of memory: cannot create a Lua state"));
    lua_State* const L = vm->state_;

    // The libraries the client's sandbox exposes -- and only those. io/os/
    // package/debug are never opened, so they cannot be reached at all.
    static constexpr std::array<luaL_Reg, 5> kLibs{
        {{.name = "", .func = luaopen_base},
         {.name = LUA_TABLIBNAME, .func = luaopen_table},
         {.name = LUA_STRLIBNAME, .func = luaopen_string},
         {.name = LUA_MATHLIBNAME, .func = luaopen_math},
         {.name = LUA_BITLIBNAME, .func = luaopen_bit}}};
    for (const luaL_Reg& lib : kLibs) {
        lua_pushcfunction(L, lib.func);
        lua_pushstring(L, lib.name);
        lua_call(L, 1, 0);
    }
    for (const char* const name : kBannedGlobals) {
        if (!deniedIn(name, sandbox))
            continue;
        lua_pushnil(L);
        lua_setglobal(L, name);
    }

    vm->hooks_ = std::make_unique<HookState>();
    lua_pushlightuserdata(L, vm->hooks_.get());
    lua_setfield(L, LUA_REGISTRYINDEX, "aoui.watchdog");
    vm->applyHook();

    // Probe the dump version this build emits instead of hardcoding it.
    if (luaL_loadstring(L, "return 0") == 0) {
        std::vector<char> dump;
        const auto writer = [](lua_State*, const void* p, std::size_t sz, void* ud) {
            auto* const out = static_cast<std::vector<char>*>(ud);
            const std::span<const char> chunk{static_cast<const char*>(p), sz};
            out->insert(out->end(), chunk.begin(), chunk.end());
            return 0;
        };
        if (lua_dump(L, writer, &dump) == 0)
            if (const auto version = bytecodeVersionOf(dump))
                vm->bytecodeVersion_ = *version;
    }
    lua_settop(L, 0);

    if (guard == GlobalGuard::Strict) {
        lua_pushvalue(L, LUA_GLOBALSINDEX);
        lua_newtable(L);
        lua_pushcfunction(L, guardNewIndex);
        lua_setfield(L, -2, "__newindex");
        lua_setmetatable(L, -2);
        lua_pop(L, 1);
    }
    return vm;
}

LuaVm::~LuaVm() {
    if (constants_)
        std::erase(constants_->members_, state_);
    if (state_ != nullptr)
        lua_close(state_);
}

void LuaVm::setWatchdog(Watchdog watchdog) {
    hooks_->watchdog = std::move(watchdog);
    applyHook();
}

void LuaVm::setProfiler(Profiler* profiler) {
    hooks_->profiler = profiler;
    applyHook();
}

Profiler* LuaVm::profiler() const noexcept { return hooks_->profiler; }

LuaInputScope::LuaInputScope(lua_State* L, SeamOrigin origin) : hooks_(hooksOf(L)) {
    if (hooks_ != nullptr) {
        previous_ = std::exchange(hooks_->inputThread, L);
        previousOrigin_ = std::exchange(hooks_->inputOrigin, origin);
    }
}

LuaInputScope::~LuaInputScope() {
    if (hooks_ != nullptr) {
        hooks_->inputThread = previous_;
        hooks_->inputOrigin = previousOrigin_;
    }
}

SeamOrigin LuaInputScope::origin(lua_State* L) {
    const auto* hooks = hooksOf(L);
    return hooks != nullptr && hooks->inputThread == L ? hooks->inputOrigin : SeamOrigin::Other;
}

bool LuaInputScope::insideMouseButton(lua_State* L) {
    return origin(L) == SeamOrigin::MouseButton;
}

void LuaVm::setSpellInputPolicy(SpellInputPolicy policy) noexcept {
    hooks_->spellPolicy = policy;
}

std::optional<SpellInputCheck> LuaVm::lastSpellInput() const noexcept {
    return hooks_->lastSpellInput;
}

bool LuaInputScope::allowsSpell(lua_State* L, Activity activity) {
    auto* hooks = hooksOf(L);
    if (hooks == nullptr)
        return true;
    SpellInputCheck check{.origin = origin(L)};
    if (hooks->spellPolicy == SpellInputPolicy::Strict) {
        if (activity == Activity::PvP)
            check.decision = SpellInputDecision::PvPActivity;
        // A button activated by a bind is still a keyboard input. This
        // conservative rule is provisional until the client probe is complete.
        else if (check.origin != SeamOrigin::MouseButton)
            check.decision = SpellInputDecision::RequiresMouse;
    }
    hooks->lastSpellInput = check;
    return check.decision == SpellInputDecision::Allowed;
}

void LuaVm::setDebugger(Debugger* debugger) {
    hooks_->debugger = debugger;
    if (debugger != nullptr)
        debugger->setRearm([this] { applyHook(); });
    applyHook();
}

Debugger* LuaVm::debugger() const noexcept { return hooks_->debugger; }

void LuaVm::applyHook() {
    // A count profile needs ticks often enough to attribute a handler that
    // runs a few hundred instructions; the watchdog is happy with a coarse
    // one, because it only has to cut a runaway promptly.
    const bool counting = hooks_->profiler != nullptr &&
                          hooks_->profiler->mode() == ProfileMode::Count;
    const bool timing =
        hooks_->profiler != nullptr && hooks_->profiler->mode() == ProfileMode::Time;
    const bool guarding =
        hooks_->watchdog.instructionBudget != 0 || static_cast<bool>(hooks_->watchdog.shouldAbort);
    // What the debugger needs changes DURING a run -- a breakpoint armed while
    // the addon is going, a step asked for at a stop -- which is why it can ask
    // for this to be recomputed at any moment, and why the two questions are
    // asked here rather than remembered.
    const bool watchingLines = hooks_->debugger != nullptr && hooks_->debugger->wantsLineHook();
    const bool watchingCalls = hooks_->debugger != nullptr && hooks_->debugger->wantsCallHook();

    // ANY debug hook keeps LuaJIT in its interpreter, so a hook installed with
    // nothing to do still costs the JIT. It is dropped for a TIME profile and
    // only there: that mode exists to answer "how long does this take", and
    // interpreter nanoseconds are not that answer. Every other run keeps the
    // hook exactly as it has always been installed -- an emulator that started
    // JIT-compiling addons on an unrelated change would be a different
    // measurement wearing the same corpus numbers.
    if (timing && !guarding && !watchingLines && !watchingCalls &&
        (hooks_->debugger == nullptr || hooks_->debugger->pending() == StopOutcome::Resume)) {
        hooks_->interval = 0;
        lua_sethook(state_, watchdogHook, 0, 0);
        return;
    }
    if (timing)
        hooks_->profiler->warn("watchdog hook active: LuaJIT stays in its interpreter, "
                               "so these nanoseconds are interpreter timings");
    hooks_->interval = counting ? hooks_->profiler->tickInstructions() : kHookInterval;
    // Following calls is a hook per CALL and per RETURN, against one per few
    // hundred instructions for the ticks -- a different order of tax, which is
    // why it is a switch of its own and not implied by the mode.
    const bool following = counting && hooks_->profiler->detail() == CallDetail::Functions;
    auto mask = static_cast<unsigned>(LUA_MASKCOUNT);
    if (following)
        mask |= static_cast<unsigned>(LUA_MASKCALL | LUA_MASKRET);
    // A line hook fires on every line the addon executes -- the dearest hook
    // there is -- so it goes on only while somebody is actually watching for a
    // line, and comes back off the moment they stop.
    if (watchingLines)
        mask |= static_cast<unsigned>(LUA_MASKLINE);
    if (watchingCalls)
        mask |= static_cast<unsigned>(LUA_MASKCALL);
    lua_sethook(state_, watchdogHook, static_cast<int>(mask), hooks_->interval);
}

void LuaVm::declareGlobal(const char* name, std::function_ref<void(lua_State*)> push) {
    lua_pushvalue(state_, LUA_GLOBALSINDEX);
    lua_pushstring(state_, name);
    push(state_);
    lua_rawset(state_, -3);
    lua_pop(state_, 1);
    markGlobalDeclared(state_, name);
}

void markGlobalDeclared(lua_State* L, const char* name) {
    lua_getfield(L, LUA_REGISTRYINDEX, kDeclaredGlobalsKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kDeclaredGlobalsKey);
    }
    lua_pushstring(L, name);
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

bool isGlobalDeclared(lua_State* L, std::string_view name) {
    lua_getfield(L, LUA_REGISTRYINDEX, kDeclaredGlobalsKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    lua_pushlstring(L, name.data(), name.size());
    lua_rawget(L, -2);
    const bool declared = !lua_isnil(L, -1);
    lua_pop(L, 2);
    return declared;
}

int readGlobalWithoutGuards(lua_State* L) {
    lua_pushvalue(L, 2);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isnil(L, -1))
        if (const auto constant = userGlobalConstant(L, 2)) {
            lua_pop(L, 1);
            lua_pushinteger(L, *constant);
        }
    return 1;
}

std::expected<void, ScriptError> LuaVm::loadChunk(std::span<const char> bytes,
                                                 const std::string& chunkName, ChunkKind kind) {
    lua_State* const L = state_;

    // The game's dumps declare a private format version (0xa1) per LuaJIT's own
    // "set BCDUMP_VERSION to 0x80 or higher" rule, but the payload is stock --
    // every chunk of the published bytecode addons loads once the byte matches
    // what this VM emits. Rewrite it in our copy; never touch the file.
    std::vector<char> patched;
    std::optional<std::uint8_t> dumped;
    if (kind != ChunkKind::Source)
        dumped = bytecodeVersionOf(bytes);
    if (dumped.has_value()) {
        const std::uint8_t version = *dumped;
        if (version == kAllodsDumpVersion) {
            patched.assign(bytes.begin(), bytes.end());
            // Same proof as the read: the signature test that produced `version`
            // is what says the header byte is there to be overwritten.
            std::span{patched}.subspan(kDumpVersionOffset).front() =
                static_cast<char>(bytecodeVersion_);
            bytes = patched;
        } else if (version != bytecodeVersion_) {
            return std::unexpected(ScriptError{
                .chunk = chunkName,
                .line = 0,
                .message = QStringLiteral(
                               "unsupported bytecode version 0x%1 (this VM loads 0x%2, and the "
                               "game's 0x%3); LuaJIT 2.0-era dumps cannot be loaded by 2.1")
                               .arg(version, 0, 16)
                               .arg(bytecodeVersion_, 0, 16)
                               .arg(kAllodsDumpVersion, 0, 16),
                .traceback = {}});
        }
    } else if (kind == ChunkKind::Bytecode) {
        return std::unexpected(ScriptError{.chunk = chunkName,
                                           .line = 0,
                                           .message = QStringLiteral("not a LuaJIT bytecode dump"),
                                           .traceback = {}});
    }

    const std::string name = "@" + chunkName;
    if (luaL_loadbuffer(L, bytes.data(), bytes.size(), name.c_str()) == 0)
        return {};

    ScriptError err{.chunk = chunkName, .line = 0, .message = {}, .traceback = {}};
    splitLocation(luaErrorText(L, -1, u"load failed"), chunkName, err, ErrorLocation::OwnChunk);
    if (const std::optional<std::uint8_t> flags = headerByteOf<kDumpFlagsOffset>(bytes))
        err.message +=
            QStringLiteral(" (bytecode flags 0x%1)").arg(static_cast<unsigned>(*flags), 0, 16);
    lua_pop(L, 1);
    return std::unexpected(err);
}

std::expected<void, ScriptError> LuaVm::compile(std::span<const char> bytes,
                                                const std::string& chunkName, ChunkKind kind) {
    const int base = lua_gettop(state_);
    auto loaded = loadChunk(bytes, chunkName, kind);
    lua_settop(state_, base);
    return loaded;
}

std::expected<void, ScriptError> LuaVm::run(std::span<const char> bytes,
                                            const std::string& chunkName, ChunkKind kind) {
    lua_State* const L = state_;
    const int base = lua_gettop(L);

    if (auto loaded = loadChunk(bytes, chunkName, kind); !loaded) {
        lua_settop(L, base);
        return loaded;
    }

    // A loaded chunk is a function with no arguments: the same call every seam
    // makes, through the same helper.
    if (auto failed = callWithHandler(L, 0, chunkName, ErrorLocation::OwnChunk)) {
        lua_settop(L, base);
        return std::unexpected(std::move(*failed));
    }
    lua_settop(L, base);
    return {};
}

ChunkStatus LuaVm::chunkStatus(std::span<const char> source) const {
    lua_State* const L = state_;
    const int base = lua_gettop(L);
    if (luaL_loadbuffer(L, source.data(), source.size(), "=(console)") == 0) {
        lua_settop(L, base);
        return ChunkStatus::Complete;
    }
    // "… near '<eof>'" is the parser running out of text, which is a statement
    // that has not ended yet; anything else is wrong as written.
    const char* const message = lua_tostring(L, -1);
    const bool wantsMore = message != nullptr && std::string_view(message).ends_with("'<eof>'");
    lua_settop(L, base);
    return wantsMore ? ChunkStatus::Incomplete : ChunkStatus::Error;
}

std::expected<void, ScriptError>
LuaVm::runWithExtras(std::span<const char> source, const std::string& chunkName,
                     std::function_ref<void(lua_State*, int env)> extras) {
    lua_State* const L = state_;
    const int base = lua_gettop(L);
    if (auto loaded = loadChunk(source, chunkName, ChunkKind::Source); !loaded) {
        lua_settop(L, base);
        return loaded;
    }
    const int function = base + 1;
    lua_newtable(L);
    const int env = lua_gettop(L);
    extras(L, env);
    // Reads not answered by the extras fall through to the globals with their
    // guards intact; writes go to the globals too (as a TABLE __newindex, so
    // the strict-global guard on _G still has its say).
    lua_newtable(L);
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, env);
    lua_setfenv(L, function); // pops env
    if (auto failed = callWithHandler(L, 0, chunkName, ErrorLocation::OwnChunk)) {
        lua_settop(L, base);
        return std::unexpected(std::move(*failed));
    }
    lua_settop(L, base);
    return {};
}

std::expected<void, ScriptError> LuaVm::installRegistryModule(const char* key,
                                                              std::span<const char> source,
                                                              const std::string& chunkName,
                                                              ModuleEnv where) {
    lua_State* const L = state_;
    const int base = lua_gettop(L);
    if (auto loaded = loadChunk(source, chunkName, ChunkKind::Source); !loaded) {
        lua_settop(L, base);
        return loaded;
    }
    const int function = base + 1;
    if (where == ModuleEnv::Private) {
        // An environment that reads _G raw: the module's own global lookups
        // never touch the read guards, so nothing it does is charged to the
        // addon.
        lua_newtable(L);
        lua_newtable(L);
        lua_pushcfunction(L, readGlobalWithoutGuards);
        lua_setfield(L, -2, "__index");
        lua_setmetatable(L, -2);
        lua_setfenv(L, function);
    }
    // Through the shared message handler, so a module that fails brings its
    // traceback with it -- a bare pcall unwinds first and answers with a line
    // and nothing else, which is exactly the shape every handler error in this
    // emulator had before the seams started sharing this.
    if (auto failed = callWithHandler(L, 0, chunkName, ErrorLocation::OwnChunk, 1)) {
        lua_settop(L, base);
        return std::unexpected(std::move(*failed));
    }
    lua_setfield(L, LUA_REGISTRYINDEX, key); // pops the module's result
    lua_settop(L, base);
    return {};
}

std::optional<ScriptError> callWithHandler(lua_State* L, int arguments, const std::string& chunk,
                                           ErrorLocation policy, int results) {
    // Asked before anything is called: this is the one door every seam goes
    // through, so it is the one place that can keep a stopped run stopped.
    if (const HookState* const hooks = hooksOf(L); hooks != nullptr && hooks->debugger != nullptr) {
        if (const std::optional<std::string_view> refused = hooks->debugger->entryRefusal()) {
            lua_pop(L, arguments + 1); // the function and what it was to be called with
            return ScriptError{.chunk = chunk,
                               .line = 0,
                               .message = QString::fromUtf8(QByteArrayView(*refused)),
                               .traceback = {}};
        }
    }
    lua_pushcfunction(L, messageHandler);
    // The handler has to sit BELOW the function and its arguments, which are
    // already on the stack: pcall names it by absolute index.
    lua_insert(L, -(arguments + 2));
    const int handler = lua_gettop(L) - arguments - 1;
    if (lua_pcall(L, arguments, results, handler) == 0) {
        lua_remove(L, handler);
        return std::nullopt;
    }
    const auto message = luaErrorText(L, -1, u"(non-string error)");
    lua_getfield(L, LUA_REGISTRYINDEX, "aoui.traceback");
    const char* const trace = lua_tostring(L, -1);
    ScriptError failed{.chunk = chunk, .line = 0, .message = {}, .traceback = {}};
    splitLocation(message, chunk, failed, policy);
    if (trace != nullptr)
        failed.traceback = QString::fromUtf8(trace);
    lua_pop(L, 2); // the traceback string, then the error value
    lua_remove(L, handler);
    return failed;
}

} // namespace aoui::emu
