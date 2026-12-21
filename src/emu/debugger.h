#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "emu/profiler.h" // SiteKind: the seams of a run are one vocabulary

struct lua_State;
struct lua_Debug;

// Stopping an addon where it is, and looking at what it is holding.
//
// A run report answers "does this addon work" and a profile answers "what does
// it cost". Neither answers "why did it do that", and the live client offers no
// debugger at all -- so the emulator is the only place the question can be
// asked. The machinery is the same three lua_pcall seams the profiler measures,
// plus LuaJIT's line hook.
//
// Two hard limits, both measured rather than assumed:
//
//   * Published addons ship STRIPPED bytecode (the flags byte of Universe's
//     dumps is 0x0a = BCDUMP_F_STRIP|BCDUMP_F_FR2). A stripped prototype has no
//     line table, so lj_debug_line answers 0 for every instruction and a line
//     breakpoint can never match. Such a breakpoint is REFUSED out loud when it
//     is armed -- a tool that silently never fires is worse than no tool.
//     Breakpoints on a seam, on an API call and on an error need no line
//     information and work on bytecode.
//   * The debugger lives on the host side only. The sandbox bans `debug`, as
//     the client's does, and nothing here gives an addon a way back in.
namespace aoui::emu {

class ApiIndex;
class Debugger;

// Whether a run is watched. Off is the default everywhere: with no debugger
// the VM's hook mask is exactly what it has always been.
enum class DebugMode : std::uint8_t { Off, On };

// What a breakpoint is armed on. Line is the classic one and the only one that
// needs line information; the other three work on stripped bytecode too.
enum class BreakKind : std::uint8_t { Line, Seam, ApiCall, Error };

// Why the run stopped. RunTo is the one-shot target of Debugger::runTo.
enum class StopReason : std::uint8_t { Breakpoint, Step, Error, Seam, ApiCall, RunTo };

// Where a step is heading. None means the run is going at full speed.
enum class StepMode : std::uint8_t { None, Into, Over, Out };

// What the person watching asked for next.
enum class DebugCommand : std::uint8_t { Continue, StepInto, StepOver, StepOut, StopRun };

// Whether a hook callback may return to Lua, or the caller must raise. Raising
// is the CALLER's job: luaL_error longjmps, and a raise from inside the code
// that built a stack snapshot would jump straight past its destructors.
enum class StopOutcome : std::uint8_t { Resume, Abort };

// Whether a loaded chunk carries line numbers at all.
enum class LineInfo : std::uint8_t { Absent, Present };

// One armed breakpoint. One record for all four kinds, because everything
// except the target itself -- condition, logpoint text, hit accounting -- is
// shared, and a hierarchy here would duplicate all of it three times.
struct Breakpoint {
    BreakKind kind = BreakKind::Line;
    // Line: the chunk, matched by SUFFIX against the absolute path the loader
    // named it with, so an author may write what they see in the editor
    // ("Scripts/Main.lua") instead of a path from the filesystem root.
    std::string chunk{};
    int line = 0;
    // Seam: which seam, and whose name. An empty subject means any subject of
    // that kind -- "stop on every reaction" is a real question.
    SiteKind seam = SiteKind::Event;
    std::string subject{};
    // ApiCall: the documented name, e.g. "avatar.GetId".
    std::string member{};
    // A Lua expression evaluated in the stopped frame; the breakpoint stops
    // only when it is true. A condition that RAISES does not stop and says so
    // once: an expression out of a command line is untrusted input, and
    // untrusted input answers with a value, never with a crash.
    std::string condition{};
    // Non-empty makes this a LOGPOINT: it writes one line and never stops.
    // `{expr}` inside is evaluated in the stopped frame and substituted.
    std::string logMessage{};
    // Hits to let through before the first stop.
    std::int64_t ignoreBefore = 0;
    enum class Armed : std::uint8_t { No, Yes } armed = Armed::Yes;

    // Measured, not configured.
    std::int64_t hits = 0;
    // Why this breakpoint can never fire, when that is knowable. Filled for a
    // line breakpoint in a chunk that turned out to carry no line numbers.
    std::string refusal{};
    // What the run actually bound the breakpoint to, when that is knowable:
    // the absolute chunk a line breakpoint's suffix matched, the number of C
    // functions an API name stands for. The fields above are what was ASKED;
    // a front shows the two side by side, which is how a breakpoint that bound
    // to the wrong file is caught.
    std::string resolved{};

    // Named rather than built with a designated initializer, and not as a
    // matter of taste: this tree makes -Wmissing-field-initializers an error,
    // so a partial aggregate initializer breaks the moment a field is added --
    // and these four say what a breakpoint of each kind actually needs, which a
    // brace list does not.
    [[nodiscard]] static Breakpoint onLine(std::string chunk, int line) {
        Breakpoint out;
        out.kind = BreakKind::Line;
        out.chunk = std::move(chunk);
        out.line = line;
        return out;
    }

    [[nodiscard]] static Breakpoint onSeam(SiteKind seam, std::string subject) {
        Breakpoint out;
        out.kind = BreakKind::Seam;
        out.seam = seam;
        out.subject = std::move(subject);
        return out;
    }

    [[nodiscard]] static Breakpoint onApi(std::string member) {
        Breakpoint out;
        out.kind = BreakKind::ApiCall;
        out.member = std::move(member);
        return out;
    }

    [[nodiscard]] static Breakpoint onError() {
        Breakpoint out;
        out.kind = BreakKind::Error;
        return out;
    }
};

// One value, as the person about to read it sees it.
struct Variable {
    std::string name{};
    // The Lua type, or the userdata's own apitype ("Widget", "ObjectId",
    // "WString"): what the addon's code calls it, not what C calls it.
    std::string type{};
    // Already rendered. Strings are the BYTES the script holds -- .lua sources
    // are loaded untranscoded, so a cp1251 literal is still cp1251 here and is
    // decoded by whoever shows it.
    std::string value{};
    // Non-zero when this is a table that can be opened, and then only until the
    // run resumes: the handle is a registry reference the resume releases.
    int ref = 0;
    // The number itself when the value is one: `value` is Lua's %.14g of it,
    // and a front that offers hexadecimal needs the value, not its text.
    std::optional<double> number{};
    // The string's own bytes when the value is one, uncut up to a bound the
    // reader sets (`value` is quoted and shortened for a table cell): for a
    // front that shows escapes or hexadecimal, and for a cp1251 literal that
    // only a decoder can make readable.
    std::string bytes{};
    // For an entry of an opened table: whether its key was a number (an array
    // slot), a string (a field), or anything else (a widget, a table).
    enum class KeyKind : std::uint8_t { Named, Index, Other } keyKind = KeyKind::Named;
};

// One frame of the stopped call stack.
struct StackFrame {
    std::string chunk{}; // absolute path, or "<console>" / "frame handler" / an event name
    int line = 0;       // 0 when unknown -- stripped bytecode carries none
    int definedLine = 0;
    std::string name{};  // what lua_getinfo could call it, which is often nothing
    std::string what{};  // "main" / "Lua" / "C"
    std::vector<Variable> locals{};
    std::vector<Variable> upvalues{};
};

// A stopped run, handed to whoever asks the person what to do next.
struct StopEvent {
    StopReason reason = StopReason::Breakpoint;
    // Which breakpoint, when one is the reason -- its index into
    // breakpoints(), or -1. An INDEX rather than a pointer on purpose: a front
    // is free to arm a breakpoint while the run is stopped, and that grows the
    // vector a pointer would have been pointing into.
    std::int64_t breakpoint = -1;
    // The error message, the API name, or the seam's subject.
    std::string detail{};
    // Innermost first.
    std::vector<StackFrame> frames{};
    std::int64_t virtualMs = 0;
    std::int64_t index = 0; // 1-based: this run's Nth stop
    // The debugger that stopped, so a front can evaluate a watch or open a
    // table. Handed over HERE rather than to the front beforehand, because
    // beforehand does not exist: the debugger is created inside loadAddon, and
    // the first stop can happen while a script is still loading.
    Debugger* debugger = nullptr;
};

// One stop as the report keeps it, after the person has moved on.
struct StopRecord {
    StopReason reason = StopReason::Breakpoint;
    std::string chunk{};
    int line = 0;
    std::string detail{};
    std::int64_t virtualMs = 0;
    // Rendered "chunk:line in name", innermost first. The report keeps text
    // rather than frames: a frame's values die with the stop.
    std::vector<std::string> frames{};
};

// Who asks the person what to do next.
//
// The debugger decides WHEN to stop and WHAT the stop looks like; how a human
// is asked belongs to whoever owns the event loop. src/app spins a nested one,
// the CLI reads a command, a suite answers from a script. That split is what
// keeps this library free of QtWidgets and of stdin alike.
class DebugFront {
public:
    DebugFront() = default;
    virtual ~DebugFront() = default;
    DebugFront(const DebugFront&) = delete("a polymorphic base: a copy would slice it");
    DebugFront& operator=(const DebugFront&) = delete("a polymorphic base: a copy would slice it");
    DebugFront(DebugFront&&) = delete("a polymorphic base: a copy would slice it");
    DebugFront& operator=(DebugFront&&) = delete("a polymorphic base: a copy would slice it");

    [[nodiscard]] virtual DebugCommand awaitCommand(const StopEvent& stop) = 0;
};

class Debugger {
public:
    Debugger(lua_State* state, DebugFront& front);
    ~Debugger();

    Debugger(const Debugger&) = delete("the Lua hook holds this object by address");
    Debugger& operator=(const Debugger&) = delete("the Lua hook holds this object by address");
    Debugger(Debugger&&) = delete("the Lua hook holds this object by address");
    Debugger& operator=(Debugger&&) = delete("the Lua hook holds this object by address");

    // --- arming -----------------------------------------------------------

    // Returns the breakpoint's index -- the handle every other call here takes,
    // and what a front shows a person. A line breakpoint in a chunk already
    // known to carry no lines comes back refused (see Breakpoint::refusal),
    // armed but honest about it.
    [[nodiscard]] std::size_t add(Breakpoint breakpoint);
    void setArmed(std::size_t index, Breakpoint::Armed armed);
    void removeAll();
    [[nodiscard]] const std::vector<Breakpoint>& breakpoints() const noexcept {
        return breakpoints_;
    }

    // Run to chunk:line and stop there once. Forgotten by the next stop of any
    // kind, so a breakpoint hit on the way cancels it. Answers the refusal for
    // a chunk already known to carry no lines (the same one a line breakpoint
    // gets), and nothing when the target is armed.
    [[nodiscard]] std::optional<std::string> runTo(std::string chunk, int line);
    [[nodiscard]] bool hasRunTarget() const noexcept { return runTo_.has_value(); }
    // Which frame of the current stop the next StepOut leaves: the run comes
    // back when THAT frame has returned, not merely the innermost one. Consumed
    // by the stop it is asked at; 0, the innermost, is what StepOut always was.
    void setStepOutFrame(int frameIndex);

    // Resolves API-call breakpoints to the addresses their names were
    // installed at. Called once the libraries are up, which is after every
    // breakpoint of a run has been armed: the list arrives with the run's
    // options, and nothing arms an API name later than that.
    void useApiIndex(const ApiIndex& index);

    // Told for every chunk the run loads, because whether a line breakpoint can
    // ever fire is a property of the chunk, not of the breakpoint.
    void noteChunk(const std::string& chunk, LineInfo lines);

    // --- what the VM's single hook needs ----------------------------------

    [[nodiscard]] bool wantsLineHook() const noexcept;
    [[nodiscard]] bool wantsCallHook() const noexcept;
    // Called whenever the answer to either of those may have changed. Set by
    // LuaVm::setDebugger; a debugger with no VM attached simply does not re-arm.
    void setRearm(std::function<void()> rearm);

    // --- hook callbacks ---------------------------------------------------

    [[nodiscard]] StopOutcome onLine(lua_State* state, lua_Debug* ar);
    [[nodiscard]] StopOutcome onCall(lua_State* state, lua_Debug* ar);
    // Consulted by the count hook so a stop asked for where raising was unsafe
    // (inside a seam scope, inside a message handler) is honoured at the next
    // safe point.
    [[nodiscard]] StopOutcome pending() const noexcept;
    // Why a NEW call into the addon's Lua must not be made right now, when
    // there is a reason. Asked by the one function every seam calls through:
    // a run somebody stopped must not start another handler (the count hook
    // that honours pending() is ten thousand instructions away, and a short
    // handler never gets there), and a run standing at a stop has frames on
    // the stack that a second handler would run on top of.
    [[nodiscard]] std::optional<std::string_view> entryRefusal() const noexcept;

    // --- seams and errors -------------------------------------------------

    // Never raises: it runs between C++ frames that own memory. A person who
    // asks to stop the run here is honoured by the next hook.
    void enterSeam(SiteKind kind, std::string_view subject);
    void leaveSeam() noexcept;

    // Called from the message handler, where the raising stack is still live --
    // which is the whole reason the seams grew one.
    void onError(lua_State* state, std::string_view message);

    // --- inspection, for a front that wants more than the snapshot ---------

    // Entries a table shows when it is opened. A widget graph reached through a
    // table has no natural end, and a debugger that walked all of it would hang
    // on the first `_G`. Named here rather than inside the walk because a front
    // that got exactly this many entries has to say the list was cut, and a
    // second copy of the number is how the two would drift apart.
    static constexpr int kMaxTableEntries = 200;

    // Opens a table handed out as Variable::ref. Empty after the run resumed.
    [[nodiscard]] std::vector<Variable> expand(int ref);
    // Evaluates `expression` in frame `frameIndex` of the current stop. The
    // frame's locals and upvalues are SNAPSHOT into the expression's
    // environment, so a read sees them and a write does not travel back.
    [[nodiscard]] Variable evaluate(int frameIndex, const std::string& expression);

    // --- what happened ----------------------------------------------------

    [[nodiscard]] const std::vector<StopRecord>& stops() const noexcept { return stops_; }
    [[nodiscard]] const std::vector<std::string>& log() const noexcept { return log_; }
    // True once anything ran Lua that the run itself did not ask for -- a watch
    // expression, a condition, a logpoint's interpolation. Such a run is no
    // longer a function of its inputs, and a report that hid that would let a
    // poked run be mistaken for a clean one.
    [[nodiscard]] bool touchedTheRun() const noexcept { return touched_; }
    // Every expression the debugger ran, in order. The runtime journals these
    // so a recorded run still replays.
    void setEvaluationRecorder(std::function<void(const std::string&)> recorder);
    // Where a stop's timestamp comes from. This library owns no clock (the tick
    // is driven from outside, which is what keeps the suites deterministic), so
    // the runtime lends its virtual one.
    void setClock(std::function<std::int64_t()> clock);

private:
    struct Seam {
        SiteKind kind = SiteKind::Event;
        std::string subject{};
    };

    // What an expression came back with. `ok` is false when it did not compile
    // or raised -- which is a value here, never a raise: an expression typed on
    // a command line is untrusted input.
    struct Evaluated {
        bool ok = false;
        bool truthy = false;
        Variable value;
    };

    [[nodiscard]] StopOutcome stop(lua_State* state, StopReason reason, std::int64_t breakpoint,
                                   std::string detail, int fromLevel = 0);
    // `fromLevel` is where the interesting stack starts. Zero everywhere except
    // an error stop: there, level 0 is the message handler itself -- a C
    // function of ours that the person watching did not write and does not want
    // to see. lua_vm.cpp's own traceback skips it for the same reason.
    [[nodiscard]] std::vector<StackFrame> captureFrames(lua_State* state, int fromLevel);
    [[nodiscard]] Variable readValue(lua_State* state, int index, std::string name);
    void releaseRefs();
    // `level` is the frame whose locals and upvalues the expression reads; none
    // means the globals alone, which is all a seam has before its handler runs.
    [[nodiscard]] Evaluated evaluateInFrame(lua_State* state, std::optional<int> level,
                                            const std::string& expression);
    // The first frame at or above `fromLevel` that was written in Lua.
    [[nodiscard]] std::optional<int> authorLevel(lua_State* state, int fromLevel) const;
    [[nodiscard]] bool conditionHolds(lua_State* state, std::size_t index,
                                      std::optional<int> level);
    void writeLogpoint(lua_State* state, const Breakpoint& breakpoint, std::optional<int> level);
    [[nodiscard]] int stackDepth(lua_State* state) const;
    void rebuildLineFilter();

    lua_State* state_ = nullptr;
    DebugFront* front_ = nullptr;
    std::function<void()> rearm_;
    std::function<void(const std::string&)> recorder_;
    std::function<std::int64_t()> clock_;

    std::vector<Breakpoint> breakpoints_;
    // Every line number any armed line breakpoint names, whatever its file.
    // The line hook tests this first: ar->currentline arrives with the hook for
    // free, while the file name costs a lua_getinfo, so the common case (a line
    // nobody armed) is one integer lookup and nothing else.
    std::vector<int> armedLines_;
    // Address of a registered C function to the breakpoint watching it.
    std::map<const void*, std::size_t> armedApi_;
    // Chunks whose line numbers are known to be absent, by the name the loader
    // gave them.
    std::map<std::string, LineInfo, std::less<>> chunks_;

    std::vector<Seam> seams_;
    StepMode step_ = StepMode::None;
    int stepDepth_ = 0;
    bool stopRequested_ = false;
    // True for exactly as long as the front is being asked what to do next.
    bool standing_ = false;
    bool touched_ = false;

    // The one-shot run-to target, while one is armed. Its line joins
    // armedLines_ so the line hook's cheap test covers it too.
    struct RunTarget {
        std::string chunk{};
        int line = 0;
    };
    std::optional<RunTarget> runTo_;
    // The frame the next StepOut leaves, asked for at the current stop.
    std::optional<int> stepOutFrame_;

    // Registry references handed out as Variable::ref, released on resume.
    std::vector<int> refs_;

    // Breakpoints whose condition has already been reported as broken. A
    // condition that raises says so ONCE: repeating it every hit would bury the
    // run's own output under the debugger's complaint about itself.
    std::vector<std::size_t> warnedConditions_;

    std::vector<StopRecord> stops_;
    std::vector<std::string> log_;
    std::int64_t stopCount_ = 0;
    // Frames of the stop being looked at right now, so a front can ask for a
    // watch expression in a frame it was shown. Cleared on resume.
    std::vector<int> frameLevels_;
};

} // namespace aoui::emu
