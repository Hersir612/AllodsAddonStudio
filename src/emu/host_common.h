#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

#include <QString>

struct lua_State;
using lua_CFunction = int (*)(lua_State*);

// The host half of the addon environment: the handful of engine functions that
// are C in the client and therefore cannot come from its Lua libraries. Kept
// separate from the VM so the sandbox stays a pure Lua concern.
namespace aoui::emu {

class LuaVm;

// One line an addon wrote through common.Log*. Structured rather than
// pre-formatted so tests assert on records and the UI can colour them.
struct LogLine {
    enum class Level : std::uint8_t { Info, Warning, Error };

    // What kind of line this is, beside how loud it is. Everything an addon
    // writes is a Message; the rest are the emulator talking about itself, and
    // a reader that wants to count gaps should not have to parse prose to find
    // them -- neither the CLI's report nor a translated UI would survive that.
    enum class Kind : std::uint8_t {
        Message,       // the addon said this through common.Log*
        Unimplemented, // the emulator has no model for `subject`
        StandIn,       // it answered with something plausible instead of the real thing
        // The addon reached into the CLIENT's own interface and the map of it
        // (stock_interface.h) knew what it was reaching for. Its own kind, and
        // not a warning at all: a stand-in that stands where the client really
        // has a widget is no longer a guess, and counting it with the guesses
        // would leave the list of guesses never able to reach zero.
        StockInterface,
        // The addon subscribed to an EVENT_* name no documentation knows. Not
        // a gap of the emulator's -- the client would not send it either -- but
        // the one mistake a run could not see at all: a misspelt event is
        // registered, fired by nobody, and silent in the game as well. The
        // subject is the name.
        UndocumentedEvent,
        // The emulator pointing at something the addon did that the game
        // would punish or quietly ignore -- a personal event nobody claimed, a
        // call a frame handler may not make, a claim over the limit. Neither a
        // gap nor a stand-in, and not the addon's own words either: these used
        // to go out as Message and read as if the addon had said them.
        Remark,
    };

    Level level = Level::Info;
    Kind kind = Kind::Message;
    // The name the line is about ("avatar.GetPos", "Plates"), when it is about
    // one. Empty for Message.
    QString subject{};
    QString text{};
};

// Where an addon's log output goes. The runtime keeps its own transcript; a
// host may additionally forward lines to the editor's Output dock.
using LogSink = std::function<void(const LogLine&)>;

// Installs the globals every addon touches before anything else exists:
// Global() (the sanctioned way to declare a global), apitype(), and the
// common.Log* family. Everything else arrives in later layers.
void installCommonHost(LuaVm& vm, LogSink sink);

// The name common.GetAddonName reports -- the descriptor's. Known only once an
// addon is loaded, which is after the host is installed.
void setAddonName(LuaVm& vm, const QString& name);

// The name common.GetAddonSysName reports and common.GetAddonInfo is asked
// by: "UserAddon/" + the addon's folder (emu/addon_identity.h).
void setAddonSysName(LuaVm& vm, const QString& sysName);

// Whether this run loaded the client's CoreScripts, which is what
// common.GetAddonInfo reports back as `useCommonScripts`.
void setCommonScriptsUsed(LuaVm& vm, bool used);

// What common.GetAddonInfo answers "только для пользовательских аддонов": the
// descriptor's userAddonInfo block, read by the runtime at load, the texts out
// of the addon's own .txt files. A field the descriptor leaves out is an empty
// text or a zero rather than an absent key -- the card lists all nine with no
// "or nil", and an addon that concatenates `info.author` would otherwise die
// here and not in the client.
struct UserAddonFacts {
    QString name{};        // WString
    QString description{}; // WString
    QString license{};     // WString
    QString sourceUrl{};   // WString
    QString supportUrl{};  // WString
    QString author{};      // string
    QString version{};     // string
    std::int64_t apiVersion = 0;
    std::int64_t buildTime = 0; // unix ms, as the packer stamps it
};
void setUserAddonFacts(LuaVm& vm, const UserAddonFacts& facts);

// The cursor the addon last asked for with common.SetCursor, or empty when it
// never asked: what the dock shows, the report carries and the canvas wears in
// Play (app/run_cursor.h). Reads the registry through the Lua stack, hence the
// mutable machine.
[[nodiscard]] QString cursorAlias(LuaVm& vm);

class RunStyles;
void bindAddonStyles(LuaVm& vm, RunStyles& styles);

// Writes one line into the run's log, from a host function that has something
// to say (the API wall's "not implemented", a host that answered with a stand-in
// rather than the real thing). Silent when no sink is installed.
void logLine(lua_State* L, LogLine::Level level, const QString& text);

// The same, for a line that is about a named thing: the kind and the subject
// are what a report counts, so they must not have to be recovered from prose.
void logLine(lua_State* L, const LogLine& line);

// True the first time `subject` is seen in this run. Every "the emulator does
// not have this" report goes through it, because the interesting fact is that a
// gap exists, not that a loop hit it four hundred times.
[[nodiscard]] bool firstSighting(lua_State* L, const QString& subject);

// Pushes a stub for `qualifiedName` ("avatar.GetId"): a function that names
// itself once in the log and then returns nil quietly. Shared with the API
// wall, which installs one for every documented function the emulator has no
// implementation for -- a missing function would kill the addon on the call,
// and a silent no-op would hide the gap.
void pushUnimplementedStub(lua_State* L, const QString& qualifiedName);

// Whether the value at `index` is the stub `pushUnimplementedStub` pushes.
//
// Named for what it is rather than for "a library gap": the same closure stands
// in for unmodelled widget methods (widget_binding.cpp) and ValuedText methods
// (valued_text.cpp) too, and the coverage counter measures all three.
//
// Identity by C-function address is exact here. LuaJIT's lua_pushcclosure goes
// through lj_func_newC, which sets pc to bc_cfunc_ext, and lua_tocfunction
// accepts both BC_FUNCC and BC_FUNCCW and returns c.f -- the upvalue count does
// not matter, and neither does whether a debug hook is armed. Every stub shares
// one `unimplemented`, which is what makes this a test of KIND, not of instance.
[[nodiscard]] bool isUnimplementedStub(lua_State* L, int index);

// The two shared no-ops, for a documented name whose honest answer is "there is
// nothing" -- an empty list, or no record at all. Not stubs: the emulator is not
// missing these, it is answering them, and every caller in the corpus handles an
// empty walk where a gap would send it down a "something is missing" detour.
//
// Shared and exported rather than written afresh in each host file, and that is
// load-bearing: isPlaceholder recognises a no-op by its ADDRESS, so a private
// copy in a domain file would score as a real implementation and quietly
// overstate coverage. Every "answers nothing on purpose" registration must use
// one of these two.
[[nodiscard]] int answerNothing(lua_State* L);
[[nodiscard]] int answerEmptyTable(lua_State* L);

// Whether the value at `index` is one of those two.
//
// This is why the coverage counter has three states instead of two. A no-op is
// installed, so it is not the API wall's stub -- and a two-state counter would
// score it as implemented, making "register a no-op for every documented name"
// the cheapest route to 100%. Answering "placeholder" keeps that route visible.
[[nodiscard]] bool isPlaceholder(lua_State* L, int index);

// A number from an addon, read as the integer the host wants.
//
// Lua has one number type, so `1e300`, `math.huge` and `0/0` are ordinary
// arguments wherever an index, a priority or a money sum is expected, and a
// double outside the target's range has no conversion at all: the cast is
// undefined behaviour ([conv.fpint]), not a big number (base/narrow_number.h
// says what that has cost). Every reader below therefore takes the value as
// the double it is and narrows it in C++. None of them goes through
// lua_tointeger / luaL_checkinteger / luaL_optinteger: LuaJIT ends all three in
// `lj_num2int_type(n, lua_Integer)` -- the very cast being avoided, spelled
// inside the library -- and those three names are banned outside this file's
// implementation (tools/check_conventions.sh).
//
// Shared rather than repeated: the trap is subtle enough that a second copy of
// the reasoning is a second chance to get it wrong.
//
// *Argument checks an argument position (a missing or non-numeric argument is
// an error, as luaL_checknumber decides); *ArgumentOr answers `fallback` for
// an absent or nil one, as luaL_optnumber decides; *FromStack reads a value
// already on the stack (a table field, a global), where a non-number reads as
// 0 exactly as lua_tonumber has always answered.

// An index: a value that does not fit an int -- or is negative, or is no
// number at all (NaN) -- comes back as -1, which every range check already
// rejects, so the bounds test stays the only place that decides and the only
// place that words the error. Saturating would not do here: 2^32 must not fold
// onto 0, and 0 is a valid index of almost everything (a portrait slot, a
// button variant).
[[nodiscard]] int indexArgument(lua_State* L, int at);

// A value that may legitimately be negative (a priority, a registry ref, a
// flag word, a money sum, a delay), where -1 is not free to mean "did not
// fit": the narrowing saturates at the target's own range, so a preposterous
// magnitude stays preposterous rather than folding onto an innocent value.
// NaN reads as 0, as base::saturateToInteger explains.
[[nodiscard]] int intArgument(lua_State* L, int at);
[[nodiscard]] int intArgumentOr(lua_State* L, int at, int fallback);
[[nodiscard]] int intFromStack(lua_State* L, int at);
[[nodiscard]] std::int64_t int64Argument(lua_State* L, int at);
[[nodiscard]] std::int64_t int64ArgumentOr(lua_State* L, int at, std::int64_t fallback);
[[nodiscard]] std::int64_t int64FromStack(lua_State* L, int at);

// Installs `functions` into the global table `library`, replacing whatever the
// API wall left there. Does nothing when the wall never declared the library --
// which means the name is not in the API database, and inventing it here would
// be inventing a library.
//
// Shared by every host file, because every one of them registers this way and
// three copies of a loop is three places for the "and pop the table" step to go
// missing.
void installLibrary(lua_State* L, const char* library,
                    std::initializer_list<std::pair<const char*, lua_CFunction>> functions);

} // namespace aoui::emu
