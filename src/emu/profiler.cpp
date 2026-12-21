#include "emu/profiler.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <functional>
#include <string_view>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "base/contracts.h"
#include "emu/api_index.h"

namespace aoui::emu {
namespace {

// LUA_GCCOUNT answers in kilobytes and LUA_GCCOUNTB in the remainder, so the
// two together are the live heap in bytes.
constexpr std::int64_t kBytesPerKilobyte = 1024;

} // namespace

Profiler::Profiler(ProfileMode mode, int tickInstructions, lua_State* state, CallDetail detail)
    : mode_(mode), detail_(detail), tickInstructions_(tickInstructions), state_(state) {
    AOUI_EXPECTS(tickInstructions > 0);
    AOUI_EXPECTS(state != nullptr);
    // A run enters at most a handful of seams deep; reserving that much keeps
    // the push path free of allocation, which matters because it sits inside
    // every event delivery.
    constexpr std::size_t kExpectedDepth = 8;
    stack_.reserve(kExpectedDepth);
}

std::int64_t Profiler::heapBytes() const noexcept {
    // Only Count mode reads it: in Time mode the two calls would be measured
    // overhead buying a number the mode does not report.
    if (mode_ != ProfileMode::Count)
        return 0;
    const std::int64_t kilobytes = lua_gc(state_, LUA_GCCOUNT, 0);
    const std::int64_t bytes = lua_gc(state_, LUA_GCCOUNTB, 0);
    return kilobytes * kBytesPerKilobyte + bytes;
}

void Profiler::push(SiteKind kind, std::string_view subject) {
    Frame frame;
    frame.kind = kind;
    frame.subject = subject;
    frame.heapAtEntry = heapBytes();
    frame.callDepth = calls_.size();
    if (mode_ == ProfileMode::Time)
        frame.started = std::chrono::steady_clock::now();
    stack_.push_back(frame);
}

void Profiler::pop() {
    AOUI_EXPECTS(!stack_.empty());
    const Frame frame = stack_.back();
    stack_.pop_back();

    // A handler that raised was unwound by pcall, and LuaJIT owes no return
    // hook for the frames it left behind. Their ticks are already charged to
    // the seam; what has to go is the shadow stack's belief that they are still
    // running, or every later tick would be charged to a dead frame. They are
    // settled like returns, innermost first, so their cost still reaches the
    // functions and the edges.
    while (calls_.size() > frame.callDepth) {
        const CallFrame abandoned = calls_.back();
        calls_.pop_back();
        settle(abandoned);
    }

    SiteTable& table = tables_.at(static_cast<std::size_t>(frame.kind));
    auto entry = table.find(frame.subject);
    if (entry == table.end())
        entry = table.emplace(std::string(frame.subject), SiteCost{}).first;
    SiteCost& cost = entry->second;

    cost.calls += 1;
    cost.ticks += frame.ticks;
    cost.ticksInclusive += frame.ticks + frame.childTicks;
    cost.heapDelta += heapBytes() - frame.heapAtEntry;

    std::chrono::steady_clock::duration elapsed{};
    if (mode_ == ProfileMode::Time) {
        elapsed = std::chrono::steady_clock::now() - frame.started;
        const auto total = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        const auto children =
            std::chrono::duration_cast<std::chrono::nanoseconds>(frame.childTime).count();
        cost.nanos += total - children;
        cost.nanosInclusive += total;
        // Only the outermost seam adds to the run's total, or a nested one
        // would be counted twice in the same sum.
        if (stack_.empty())
            nanosInSeams_ += total;
    }

    if (!stack_.empty()) {
        Frame& parent = stack_.back();
        parent.childTicks += frame.ticks + frame.childTicks;
        parent.childTime += elapsed;
    }
}

void Profiler::onTick() noexcept {
    const auto charge = static_cast<std::int64_t>(tickInstructions_);
    // The two accountings are independent views of the same tick: one says
    // which door the work came in by, the other which function was running.
    if (!calls_.empty())
        calls_.back().ticks += charge;
    if (stack_.empty()) {
        ticksOutside_ += charge;
        return;
    }
    stack_.back().ticks += charge;
    ticksInSeams_ += charge;
}

void Profiler::onCall(lua_State* state, lua_Debug* ar) {
    // The shadow stack's invariant: a frame is pushed for exactly the calls that
    // will come back through onReturn. LuaJIT fires the CALL hook for C
    // functions but NOT the RET hook -- measured, not assumed, and pinned by
    // `aFunctionThatCallsTheApiKeepsItsOwnCost`: a Lua function that calls the
    // API two thousand times keeps every one of its own ticks, which it could
    // not if each of those returns had popped its frame. So C functions are
    // counted and given no frame; Lua functions get one.
    //
    // "fS": the callee itself (to tell a C function from a Lua one) and where
    // it was defined (its only reliable name -- a closure has none).
    if (lua_getinfo(state, "fS", ar) == 0) {
        // Cannot happen for a literal option string, and the branch still has
        // to keep the invariant rather than the information: an unpushed Lua
        // call would make the coming RET pop its CALLER's frame, and every tick
        // after it would be charged to the wrong function silently. A frame
        // nobody can name is a visible row; silent theft is not.
        auto unknown = luaFunctions_.find(std::pair<const void*, int>{nullptr, 0});
        if (unknown == luaFunctions_.end())
            unknown = luaFunctions_
                          .emplace(std::pair<const void*, int>{nullptr, 0},
                                   NamedFunction{.name = "(unattributed)", .line = 0, .cost = {}})
                          .first;
        enter(unknown->second, Callee::Lua);
        return;
    }
    const bool isC = lua_iscfunction(state, -1) != 0;
    const void* const address = lua_topointer(state, -1);
    lua_pop(state, 1);

    if (isC) {
        auto known = apiFunctions_.find(address);
        if (known == apiFunctions_.end()) {
            // Not one of the indexed library entries: a widget method, whose
            // metatable is built by the first widget of its class and so did
            // not exist when the libraries were walked. The call site knows the
            // name it used, which is the one an author would recognise.
            std::string name = "(anonymous C function)";
            if (lua_getinfo(state, "n", ar) != 0 && ar->name != nullptr)
                name = ar->name;
            known = apiFunctions_.emplace(address, NamedFunction{.name = std::move(name),
                                                                 .line = 0,
                                                                 .cost = {}})
                        .first;
        }
        enter(known->second, Callee::C);
        return;
    }

    const std::pair<const void*, int> key{static_cast<const void*>(ar->source), ar->linedefined};
    auto entry = luaFunctions_.find(key);
    if (entry == luaFunctions_.end()) {
        // The chunk name as the loader passed it, minus LuaJIT's leading '@'.
        std::string name = ar->source != nullptr ? std::string(ar->source) : std::string("?");
        if (!name.empty() && name.front() == '@')
            name.erase(0, 1);
        entry = luaFunctions_
                    .emplace(key, NamedFunction{.name = std::move(name),
                                                .line = ar->linedefined,
                                                .cost = {}})
                    .first;
    }
    enter(entry->second, Callee::Lua);
}

void Profiler::enter(NamedFunction& callee, Callee kind) {
    NamedFunction* const caller = calls_.empty() ? nullptr : calls_.back().function;
    callee.cost.calls += 1;
    if (caller != nullptr) {
        EdgeCost& edge = edges_[{caller, &callee}];
        edge.calls += 1;
        edge.toIsApi = kind == Callee::C;
    }
    if (kind == Callee::C)
        return; // no RET hook will come for it, so it gets no frame
    callee.activeDepth += 1;
    calls_.push_back(CallFrame{.function = &callee, .ticks = 0, .childTicks = 0, .caller = caller});
}

void Profiler::settle(const CallFrame& frame) {
    NamedFunction& function = *frame.function;
    const std::int64_t inclusive = frame.ticks + frame.childTicks;
    function.cost.ticks += frame.ticks;
    function.cost.perCall[inclusive] += 1;
    function.activeDepth = std::max(0, function.activeDepth - 1);
    // Inclusive is charged once, to the outermost instance: an inner call of a
    // recursion is already inside the outer one's ticks, and so is its edge.
    const bool outermost = function.activeDepth == 0;
    if (outermost)
        function.cost.ticksInclusive += inclusive;
    if (!calls_.empty())
        calls_.back().childTicks += inclusive;
    if (frame.caller != nullptr && outermost)
        edges_[{frame.caller, &function}].ticksInclusive += inclusive;
}

void Profiler::onReturn() {
    if (calls_.empty())
        return;
    const CallFrame frame = calls_.back();
    calls_.pop_back();
    settle(frame);
}

std::vector<Profiler::CallEdge> Profiler::callEdges() const {
    // Merged by NAME, as apiFunctions() merges: one documented name can stand
    // behind two addresses, and two edges that read the same would otherwise
    // come out in address order -- which is a different order every process,
    // in a profile that has to be a function of its inputs.
    using Key = std::tuple<std::string, int, std::string, int, bool>;
    std::map<Key, EdgeCost> merged;
    for (const auto& [pair, cost] : edges_) {
        const NamedFunction& from = *pair.first;
        const NamedFunction& to = *pair.second;
        EdgeCost& into = merged[Key{from.name, from.line, to.name, to.line, cost.toIsApi}];
        into.calls += cost.calls;
        into.ticksInclusive += cost.ticksInclusive;
        into.toIsApi = cost.toIsApi;
    }
    std::vector<CallEdge> out;
    out.reserve(merged.size());
    for (const auto& [key, cost] : merged) {
        const auto& [from, fromLine, to, toLine, toIsApi] = key;
        out.push_back(CallEdge{.from = from,
                               .fromLine = fromLine,
                               .to = to,
                               .toLine = toLine,
                               .toIsApi = toIsApi,
                               .calls = cost.calls,
                               .ticksInclusive = cost.ticksInclusive});
    }
    std::ranges::sort(out, [](const CallEdge& a, const CallEdge& b) {
        if (a.calls != b.calls)
            return a.calls > b.calls;
        return std::tie(a.from, a.fromLine, a.to, a.toLine) <
               std::tie(b.from, b.fromLine, b.to, b.toLine);
    });
    return out;
}

void Profiler::indexApi(const ApiIndex& index) {
    // Names only: the costs stay this profiler's own, keyed by the same
    // address the index used, so a call still finds its row in one lookup.
    for (const auto& [address, name] : index.names())
        apiFunctions_.emplace(address, NamedFunction{.name = name, .line = 0, .cost = {}});
}

std::vector<Profiler::NamedFunction> Profiler::luaFunctions() const {
    std::vector<NamedFunction> out;
    out.reserve(luaFunctions_.size());
    for (const auto& [key, function] : luaFunctions_)
        out.push_back(function);
    std::ranges::sort(out, [](const NamedFunction& a, const NamedFunction& b) {
        if (a.cost.ticks != b.cost.ticks)
            return a.cost.ticks > b.cost.ticks;
        if (a.cost.calls != b.cost.calls)
            return a.cost.calls > b.cost.calls;
        return std::tie(a.name, a.line) < std::tie(b.name, b.line);
    });
    return out;
}

std::vector<Profiler::NamedFunction> Profiler::apiFunctions() const {
    // Merged by name: one documented name can stand behind more than one
    // address (a method installed on two classes), and the reader's question is
    // about the name.
    std::map<std::string, FunctionCost, std::less<>> merged;
    for (const auto& [address, function] : apiFunctions_) {
        if (function.cost.calls == 0)
            continue; // indexed, never called: not a fact about this run
        FunctionCost& cost = merged[function.name];
        cost.calls += function.cost.calls;
        cost.ticks += function.cost.ticks;
    }
    std::vector<NamedFunction> out;
    out.reserve(merged.size());
    for (const auto& [name, cost] : merged)
        out.push_back(NamedFunction{.name = name, .line = 0, .cost = cost});
    std::ranges::sort(out, [](const NamedFunction& a, const NamedFunction& b) {
        if (a.cost.calls != b.cost.calls)
            return a.cost.calls > b.cost.calls;
        return a.name < b.name;
    });
    return out;
}

void Profiler::warn(std::string text) {
    if (std::ranges::find(warnings_, text) == warnings_.end())
        warnings_.push_back(std::move(text));
}

Profiler::PhaseScope::PhaseScope(Profiler* profiler, std::string_view name)
    : profiler_(profiler != nullptr && profiler->mode() == ProfileMode::Time ? profiler : nullptr),
      name_(name) {
    if (profiler_ != nullptr)
        started_ = std::chrono::steady_clock::now();
}

Profiler::PhaseScope::~PhaseScope() {
    if (profiler_ == nullptr)
        return;
    const auto spent = std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now() - started_)
                           .count();
    auto entry = profiler_->phases_.find(name_);
    if (entry == profiler_->phases_.end())
        entry = profiler_->phases_.emplace(std::string(name_), 0).first;
    entry->second += spent;
}

Profiler::Scope::Scope(Profiler* profiler, SiteKind kind, std::string_view subject)
    : profiler_(profiler) {
    if (profiler_ != nullptr)
        profiler_->push(kind, subject);
}

Profiler::Scope::~Scope() {
    if (profiler_ != nullptr)
        profiler_->pop();
}

} // namespace aoui::emu
