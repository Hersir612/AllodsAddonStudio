#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lua_State;
struct lua_Debug;

// Where a run's cost went.
//
// A run report answers "does this addon work". It cannot answer "what does it
// cost", and the client gives an addon author no profiler at all -- so the
// question has nowhere else to be asked. The emulator is the one place that
// owns every entry into the addon's Lua: three lua_pcall sites cover script
// loading, every event, every reaction and every DelayedCall, which is what
// makes a complete accounting possible at all.
//
// Two modes, because the two honest answers are different questions:
//
//   Count -- work, in VM ticks, calls and bytes. A function of the inputs, so
//            two runs of one input agree and two VERSIONS can be diffed. The
//            unit is not a millisecond and must never be printed as one.
//   Time  -- wall-clock nanoseconds. Comparable with the game by order of
//            magnitude, and reproducible by nobody: never gated, never mixed
//            into the run report (docs/conventions.md: the report is a function
//            of its inputs).
namespace aoui::emu {

class ApiIndex;

// How a run is measured. Off is the default everywhere: with no profiler the
// seams cost one predicted branch each.
enum class ProfileMode : std::uint8_t { Off, Count, Time };

// Every way the emulator enters the addon's Lua. One kind per pcall seam, so a
// site name is never ambiguous about which of them charged it.
enum class SiteKind : std::uint8_t {
    ScriptLoad,   // a chunk of the addon (or of the client's CoreScripts)
    Event,        // an event handler, subject = the event's name
    Reaction,     // a reaction handler, subject = the reaction's name
    DelayedCall,  // a common.DelayedCall callback
    FrameHandler, // the once-per-frame handler
    Console,      // a line evaluated in the emulator's Lua console
};

// Derived from the last enumerator rather than written out: a hand-kept count
// goes stale the day a seam is added, and the table it sizes is indexed by the
// enum -- the mistake would surface as a throw from a getter, far from the
// line that caused it.
inline constexpr std::size_t kSiteKindCount = static_cast<std::size_t>(SiteKind::Console) + 1;
static_assert(static_cast<std::size_t>(SiteKind::ScriptLoad) < kSiteKindCount &&
                  static_cast<std::size_t>(SiteKind::Console) < kSiteKindCount,
              "every seam kind must index the site tables");

// The machine-readable name of a kind. English and untranslated on purpose:
// it is what the JSON, the tests and any grep read (the русский is assembled at
// the point of display, in the window).
[[nodiscard]] constexpr std::string_view siteKindName(SiteKind kind) noexcept {
    switch (kind) {
    case SiteKind::ScriptLoad:
        return "script";
    case SiteKind::Event:
        return "event";
    case SiteKind::Reaction:
        return "reaction";
    case SiteKind::DelayedCall:
        return "delayed";
    case SiteKind::FrameHandler:
        return "frame";
    case SiteKind::Console:
        return "console";
    }
    return "unknown"; // unreachable for a valid enumerator; -Wswitch guards the set
}

// What one named site cost over the whole run.
//
// Self against inclusive matters because seams nest: a script that runs at load
// time can post an event whose handler runs inside another seam later, and a
// reaction handler can evaluate a console line. Self is what THIS site did;
// inclusive adds what it caused a nested seam to do.
struct SiteCost {
    std::int64_t calls = 0;          // times the seam was entered
    std::int64_t ticks = 0;          // self, in count-hook ticks
    std::int64_t ticksInclusive = 0; // self + nested seams
    std::int64_t nanos = 0;          // self, wall clock (Time mode only)
    std::int64_t nanosInclusive = 0;
    // Net change of the Lua heap across the site, in bytes. NET, not allocated:
    // a handler that allocates a megabyte and collects it again reports about
    // zero. Allocation totals need a counting allocator, which is a separate
    // step; this is what LUA_GCCOUNT can answer for free.
    std::int64_t heapDelta = 0;
};

// What one function cost. A seam says WHICH handler is dear; this says which
// line inside it, and which API call it is making thousands of times.
struct FunctionCost {
    std::int64_t calls = 0;
    std::int64_t ticks = 0; // self: ticks charged while this frame was innermost
    // Self plus everything it called, charged once per OUTERMOST instance: a
    // recursive function's inner calls are already inside the outer one's.
    std::int64_t ticksInclusive = 0;
    // How long each call took, inclusive, as a histogram: ticks -> how many
    // calls took exactly that. Exact rather than sampled, and bounded by the
    // data itself -- a tick is a multiple of the hook interval, so a function
    // has few distinct durations however often it runs. Min, max and median
    // are read off it (perCallStats).
    std::map<std::int64_t, std::int64_t> perCall{};
};

// The per-call spread of one function, read off its histogram.
struct PerCallStats {
    std::int64_t calls = 0; // returns counted, which is what the histogram holds
    std::int64_t min = 0;
    std::int64_t max = 0;
    std::int64_t median = 0; // the lower median: what the middle call took
};

[[nodiscard]] inline PerCallStats perCallStats(const FunctionCost& cost) {
    PerCallStats out;
    if (cost.perCall.empty())
        return out;
    for (const auto& [ticks, calls] : cost.perCall)
        out.calls += calls;
    out.min = cost.perCall.begin()->first;
    out.max = cost.perCall.rbegin()->first;
    const std::int64_t middle = (out.calls + 1) / 2;
    std::int64_t seen = 0;
    for (const auto& [ticks, calls] : cost.perCall) {
        seen += calls;
        if (seen >= middle) {
            out.median = ticks;
            break;
        }
    }
    return out;
}

// Whether a profiled run also follows every call.
//
// A separate switch from the mode because it is a different tax: charging ticks
// costs one hook per few hundred instructions, while following calls costs one
// per CALL and one per RETURN. Worth it to find the dear function, not worth it
// to see which handler is dear -- so the seams answer the cheap question and
// this answers the expensive one.
enum class CallDetail : std::uint8_t { Off, Functions };

// The cost of one run, collected at the seams and by the VM hook.
//
// Not thread-safe and not meant to be: one Lua state runs on one thread, and
// the hook that charges ticks is that same thread inside that same state.
class Profiler {
public:
    // VM instructions between ticks in Count mode. Small enough that a handler
    // doing a few hundred instructions is not rounded to nothing, large enough
    // that the hook is a tax on profiling runs only. Reported in the profile,
    // because a tick count means nothing without it.
    static constexpr int kDefaultTickInstructions = 200;

    // `state` is the state whose heap is sampled; it must outlive the profiler
    // (the runtime owns both, and drops the profiler first).
    Profiler(ProfileMode mode, int tickInstructions, lua_State* state,
             CallDetail detail = CallDetail::Off);

    Profiler(const Profiler&) = delete("the Lua hook holds this object by address");
    Profiler& operator=(const Profiler&) = delete("the Lua hook holds this object by address");
    Profiler(Profiler&&) = delete("the Lua hook holds this object by address");
    Profiler& operator=(Profiler&&) = delete("the Lua hook holds this object by address");
    ~Profiler() = default;

    [[nodiscard]] ProfileMode mode() const noexcept { return mode_; }
    [[nodiscard]] int tickInstructions() const noexcept { return tickInstructions_; }
    [[nodiscard]] CallDetail detail() const noexcept { return detail_; }

    // One entry into Lua, measured. Null profiler = a no-op scope, which is
    // what every seam constructs when nothing is being profiled.
    //
    // The subject is BORROWED, not copied: every seam already holds the name
    // for longer than the call (the event's name, the reaction's name, the
    // chunk's path), and copying a std::string per handler would be a tax the
    // measurement does not need. It is materialised once, when the frame is
    // folded into the table.
    class Scope {
    public:
        Scope(Profiler* profiler, SiteKind kind, std::string_view subject);
        ~Scope();

        Scope(const Scope&) = delete("a scope guard ends once, where it was made");
        Scope& operator=(const Scope&) = delete("a scope guard ends once, where it was made");
        Scope(Scope&&) = delete("a scope guard ends once, where it was made");
        Scope& operator=(Scope&&) = delete("a scope guard ends once, where it was made");

    private:
        Profiler* profiler_ = nullptr;
    };

    // One phase of a frame: the fight, the world, the effects, drag-and-drop,
    // the cursor, the event bus. Measured in Time mode only, and INCLUSIVE of
    // whatever Lua those phases call -- the split it answers is "the addon
    // against the host", and the seams above already say which is which.
    class PhaseScope {
    public:
        // `name` is BORROWED for the scope's lifetime, like Scope's subject:
        // every call site passes a literal.
        PhaseScope(Profiler* profiler, std::string_view name);
        ~PhaseScope();

        PhaseScope(const PhaseScope&) = delete("a scope guard ends once, where it was made");
        PhaseScope& operator=(const PhaseScope&) = delete("a scope guard ends once, where it was made");
        PhaseScope(PhaseScope&&) = delete("a scope guard ends once, where it was made");
        PhaseScope& operator=(PhaseScope&&) = delete("a scope guard ends once, where it was made");

    private:
        Profiler* profiler_ = nullptr;
        std::string_view name_;
        std::chrono::steady_clock::time_point started_{};
    };

    using PhaseTable = std::map<std::string, std::int64_t, std::less<>>;
    [[nodiscard]] const PhaseTable& phases() const noexcept { return phases_; }

    // Charged by the VM's count hook, once per tickInstructions() instructions.
    // Goes to the innermost open seam, or to the outside bucket when Lua is
    // running with no seam open (the host's own setup does that).
    void onTick() noexcept;

    // Charged by the VM's call and return hooks, when CallDetail::Functions is
    // on. `ar` is the hook's own record: onCall reads the callee out of it.
    void onCall(lua_State* state, lua_Debug* ar);
    void onReturn();

    // Learns which C function each documented name stands for, from the index
    // the runtime built once for every instrument that needs it (see
    // emu/api_index.h -- the walk lives there because the debugger needs the
    // same answer, and a second walk would be a second chance to differ).
    // Anything not indexed by then is named from the call itself.
    void indexApi(const ApiIndex& index);

    // One Lua function, named by where it was defined -- the only name a
    // closure reliably has.
    struct NamedFunction {
        std::string name;
        int line = 0;
        FunctionCost cost;
        // Instances of this function on the shadow stack right now -- what
        // tells the outermost return of a recursion from an inner one. Zero in
        // every list handed out after the run.
        int activeDepth = 0;
    };
    // Sorted by cost, dearest first: what a person opens a profile to see.
    [[nodiscard]] std::vector<NamedFunction> luaFunctions() const;
    // API calls, merged by name and sorted by call count. The count is exact,
    // not sampled -- "this handler calls unit.GetHealth eight hundred times a
    // frame" is a finding, and a rounded number would not be one.
    [[nodiscard]] std::vector<NamedFunction> apiFunctions() const;

    // One caller -> callee pair over the run: who called whom, how often, and
    // what the callee cost inside those calls. The callee may be a C function
    // (an API call), which has calls but no ticks of its own -- LuaJIT sends no
    // return hook for one, so there is nothing to charge.
    struct CallEdge {
        std::string from{};
        int fromLine = 0;
        std::string to{};
        int toLine = 0;
        bool toIsApi = false;
        std::int64_t calls = 0;
        std::int64_t ticksInclusive = 0;
    };
    // Every edge the run walked, most-called first.
    [[nodiscard]] std::vector<CallEdge> callEdges() const;

    // Sites of one kind, keyed by subject. Sorted by key, so a profile printed
    // from it diffs cleanly between runs.
    using SiteTable = std::map<std::string, SiteCost, std::less<>>;
    // Not noexcept: .at() is the checked form, and promising noexcept over a
    // call that can throw only turns a bug into std::terminate.
    [[nodiscard]] const SiteTable& sites(SiteKind kind) const {
        return tables_.at(static_cast<std::size_t>(kind));
    }

    // Ticks charged to any seam, and ticks charged with none open.
    [[nodiscard]] std::int64_t ticksInSeams() const noexcept { return ticksInSeams_; }
    [[nodiscard]] std::int64_t ticksOutside() const noexcept { return ticksOutside_; }
    // Wall-clock nanoseconds charged to seams, Time mode only.
    [[nodiscard]] std::int64_t nanosInSeams() const noexcept { return nanosInSeams_; }

    // Something the reader must know to read the numbers right (for instance
    // that a watchdog hook kept the JIT off during a Time run). De-duplicated
    // here, and kept in the order the run raised them.
    void warn(std::string text);
    [[nodiscard]] const std::vector<std::string>& warnings() const noexcept { return warnings_; }

private:
    // No friend declarations: Scope and PhaseScope are members of this class and
    // reach its privates as members do.

    // One open seam. The subject is borrowed for exactly the scope's lifetime.
    struct Frame {
        SiteKind kind = SiteKind::Event;
        std::string_view subject;
        std::int64_t ticks = 0;
        std::int64_t childTicks = 0;
        std::int64_t heapAtEntry = 0;
        std::chrono::steady_clock::time_point started{};
        std::chrono::steady_clock::duration childTime{};
        // Depth of the call stack when the seam opened. A raising handler
        // unwinds through pcall without a return hook for every frame it left,
        // so the seam's close is what truncates the shadow stack back to a
        // truthful depth.
        std::size_t callDepth = 0;
    };

    // A Lua function being executed: the ticks charged while it was the
    // innermost one, what its callees cost, and who called it.
    struct CallFrame {
        NamedFunction* function = nullptr;
        std::int64_t ticks = 0;
        std::int64_t childTicks = 0;
        NamedFunction* caller = nullptr;
    };

    // What one caller -> callee pair accumulated.
    struct EdgeCost {
        std::int64_t calls = 0;
        std::int64_t ticksInclusive = 0;
        bool toIsApi = false;
    };

    // Whether a callee is a Lua function (gets a frame; a RET hook will come)
    // or a C one (counted, no frame -- no RET hook ever comes for it).
    enum class Callee : std::uint8_t { Lua, C };

    void push(SiteKind kind, std::string_view subject);
    void pop();
    [[nodiscard]] std::int64_t heapBytes() const noexcept;
    // A call into `callee` from whatever frame is innermost now.
    void enter(NamedFunction& callee, Callee kind);
    // A frame that has returned (or was abandoned by a raise): its ticks go to
    // its function, its inclusive cost to its caller and their edge.
    void settle(const CallFrame& frame);

    ProfileMode mode_ = ProfileMode::Off;
    CallDetail detail_ = CallDetail::Off;
    int tickInstructions_ = kDefaultTickInstructions;
    lua_State* state_ = nullptr;
    std::vector<Frame> stack_;
    // Keyed by the prototype's identity -- the chunk name's address, which the
    // prototype owns and outlives every call of it, together with the line it
    // was defined on. A closure's own address would not do: a function created
    // twice is one function to a reader, and two addresses to a map. std::map
    // rather than unordered_map because CallFrame borrows into it, and only a
    // node-based container promises that stays valid across insertions.
    std::map<std::pair<const void*, int>, NamedFunction> luaFunctions_;
    std::vector<CallFrame> calls_;
    // C functions by address. Addresses are what api_coverage's three states are
    // told apart by, so nothing here may wrap a registered function -- this map
    // only READS which address stands behind which documented name.
    std::map<const void*, NamedFunction> apiFunctions_;
    // Caller -> callee, by the functions' own (stable, node-based) addresses.
    std::map<std::pair<const NamedFunction*, const NamedFunction*>, EdgeCost> edges_;
    PhaseTable phases_;
    std::array<SiteTable, kSiteKindCount> tables_;
    std::int64_t ticksInSeams_ = 0;
    std::int64_t ticksOutside_ = 0;
    std::int64_t nanosInSeams_ = 0;
    std::vector<std::string> warnings_;
};

} // namespace aoui::emu
