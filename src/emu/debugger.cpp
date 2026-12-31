#include "emu/debugger.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QByteArrayView>
#include <QString>
#include <QStringView>
#include <lua.hpp>

#include "base/contracts.h"
#include "emu/api_index.h"
#include "emu/host_common.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/profiler.h" // SiteKind: the seams a breakpoint can name
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// How much of a value a snapshot shows before it stops being an answer and
// becomes a wall of text.
constexpr qsizetype kMaxRenderedLength = 160;
// How many of a string's own bytes travel with the value for a front that
// shows them escaped or in hexadecimal. Bounded, because a script can hold a
// megabyte in one string and a stop must stay cheap.
constexpr std::size_t kMaxRawBytes = 4096;
// Lua 5.1's own number format, so a value reads exactly as tostring() shows it
// to the addon.
constexpr const char* kNumberFormat = "%.14g";
// What a line breakpoint in stripped bytecode is told, in one place.
constexpr const char* kNoLinesRefusal = "no line numbers in this chunk: it is stripped bytecode";

[[nodiscard]] constexpr char asSlash(char c) noexcept { return c == '\\' ? '/' : c; }

// Whether `chunk` is the file `pattern` names. An author writes the path they
// see in the editor ("Scripts/Main.lua"); the loader named the chunk from the
// filesystem root. The match is therefore by suffix -- but only on a path
// boundary, or "Main.lua" would also match "NotMain.lua".
[[nodiscard]] bool namesTheSameFile(std::string_view chunk, std::string_view pattern) {
    if (pattern.empty() || chunk.size() < pattern.size())
        return false;
    const std::size_t offset = chunk.size() - pattern.size();
    const bool sameTail = std::ranges::equal(chunk.substr(offset), pattern,
                                             [](char a, char b) { return asSlash(a) == asSlash(b); });
    return sameTail && (offset == 0 || asSlash(chunk.substr(offset - 1).front()) == '/');
}

// The chunk name LuaJIT reports, without the '@' the loader prefixed to say
// "this name is a file".
[[nodiscard]] std::string chunkOf(const char* source) {
    std::string name = source != nullptr ? std::string(source) : std::string("?");
    if (!name.empty() && name.front() == '@')
        name.erase(0, 1);
    return name;
}

// Shorten the decoded text so a byte boundary cannot split a UTF-8 character.
[[nodiscard]] std::string quotedText(QStringView text) {
    auto shown = text.left(kMaxRenderedLength);
    if (!shown.isEmpty() && shown.back().isHighSurrogate())
        shown.chop(1);
    return "\"" + shown.toString().toStdString() + (shown.size() < text.size() ? "...\"" : "\"");
}

} // namespace

Debugger::Debugger(lua_State* state, DebugFront& front) : state_(state), front_(&front) {
    // An invariant of ours, not of anything an addon can reach: the runtime
    // builds this with its own live VM. Stated as a contract for the same
    // reason Profiler states it, which is what lets the code below read values
    // out of state_ without asking whether there is one.
    AOUI_EXPECTS(state != nullptr);
}

Debugger::~Debugger() { releaseRefs(); }

// --- arming -----------------------------------------------------------------

std::size_t Debugger::add(Breakpoint breakpoint) {
    if (breakpoint.kind == BreakKind::Line) {
        // What is already known about the file it names: a chunk seen loading
        // without lines refuses it now, one seen WITH lines resolves it now.
        for (const auto& [chunk, lines] : chunks_) {
            if (!namesTheSameFile(chunk, breakpoint.chunk))
                continue;
            if (lines == LineInfo::Absent)
                breakpoint.refusal = kNoLinesRefusal;
            else
                breakpoint.resolved = chunk;
        }
    }
    breakpoints_.push_back(std::move(breakpoint));
    rebuildLineFilter();
    if (rearm_)
        rearm_();
    return breakpoints_.size() - 1;
}

std::optional<std::string> Debugger::runTo(std::string chunk, int line) {
    if (line <= 0)
        return std::string("a line number starts at 1");
    for (const auto& [known, lines] : chunks_)
        if (lines == LineInfo::Absent && namesTheSameFile(known, chunk))
            return std::string(kNoLinesRefusal);
    runTo_ = RunTarget{.chunk = std::move(chunk), .line = line};
    rebuildLineFilter();
    if (rearm_)
        rearm_();
    return std::nullopt;
}

void Debugger::setStepOutFrame(int frameIndex) {
    stepOutFrame_ = frameIndex < 0 ? 0 : frameIndex;
}

void Debugger::setArmed(std::size_t index, Breakpoint::Armed armed) {
    if (index >= breakpoints_.size())
        return;
    breakpoints_.at(index).armed = armed;
    rebuildLineFilter();
    if (rearm_)
        rearm_();
}

void Debugger::removeAll() {
    breakpoints_.clear();
    armedApi_.clear();
    rebuildLineFilter();
    if (rearm_)
        rearm_();
}

void Debugger::useApiIndex(const ApiIndex& index) {
    armedApi_.clear();
    for (auto&& [at, breakpoint] : std::views::enumerate(breakpoints_)) {
        if (breakpoint.kind != BreakKind::ApiCall)
            continue;
        const std::vector<const void*> addresses = index.addressesOf(breakpoint.member);
        if (addresses.empty()) {
            breakpoint.refusal = "no API function is installed under that name";
            continue;
        }
        breakpoint.refusal.clear();
        breakpoint.resolved = std::to_string(addresses.size()) +
                              (addresses.size() == 1 ? " C function" : " C functions");
        // One documented name can stand behind more than one address (a method
        // installed on two classes), so all of them are armed.
        for (const void* const address : addresses)
            armedApi_.emplace(address, static_cast<std::size_t>(at));
    }
    if (rearm_)
        rearm_();
}

void Debugger::noteChunk(const std::string& chunk, LineInfo lines) {
    chunks_.insert_or_assign(chunk, lines);
    // A chunk with lines RESOLVES the breakpoints that name it -- the person
    // sees which file their suffix bound to. One without says so here rather
    // than never firing: an addon that ships only bytecode is the common case,
    // not the exotic one.
    for (Breakpoint& breakpoint : breakpoints_) {
        if (breakpoint.kind != BreakKind::Line || !namesTheSameFile(chunk, breakpoint.chunk))
            continue;
        if (lines == LineInfo::Present)
            breakpoint.resolved = chunk;
        else
            breakpoint.refusal = kNoLinesRefusal;
    }
    if (lines == LineInfo::Present)
        return;
    rebuildLineFilter();
    if (rearm_)
        rearm_();
}

void Debugger::rebuildLineFilter() {
    armedLines_.clear();
    for (const Breakpoint& breakpoint : breakpoints_)
        if (breakpoint.kind == BreakKind::Line && breakpoint.armed == Breakpoint::Armed::Yes &&
            breakpoint.refusal.empty() && breakpoint.line > 0)
            armedLines_.push_back(breakpoint.line);
    if (runTo_ && runTo_->line > 0)
        armedLines_.push_back(runTo_->line);
    std::ranges::sort(armedLines_);
    const auto extra = std::ranges::unique(armedLines_);
    armedLines_.erase(extra.begin(), extra.end());
}

bool Debugger::wantsLineHook() const noexcept {
    return step_ != StepMode::None || !armedLines_.empty();
}

bool Debugger::wantsCallHook() const noexcept {
    return std::ranges::any_of(breakpoints_, [](const Breakpoint& breakpoint) {
        return breakpoint.kind == BreakKind::ApiCall &&
               breakpoint.armed == Breakpoint::Armed::Yes && breakpoint.refusal.empty();
    });
}

void Debugger::setRearm(std::function<void()> rearm) { rearm_ = std::move(rearm); }

void Debugger::setEvaluationRecorder(std::function<void(const std::string&)> recorder) {
    recorder_ = std::move(recorder);
}

void Debugger::setClock(std::function<std::int64_t()> clock) { clock_ = std::move(clock); }

StopOutcome Debugger::pending() const noexcept {
    return stopRequested_ ? StopOutcome::Abort : StopOutcome::Resume;
}

std::optional<std::string_view> Debugger::entryRefusal() const noexcept {
    if (stopRequested_)
        return std::string_view("run stopped by the debugger");
    if (standing_)
        return std::string_view("the run is standing at a stop, and nothing else may enter it");
    return std::nullopt;
}

// --- hooks ------------------------------------------------------------------

int Debugger::stackDepth(lua_State* state) const {
    lua_Debug ar;
    int depth = 0;
    while (lua_getstack(state, depth, &ar) != 0)
        ++depth;
    return depth;
}

StopOutcome Debugger::onLine(lua_State* state, lua_Debug* ar) {
    if (stopRequested_)
        return StopOutcome::Abort;
    // What runs while the front is being asked is the debugger's own question
    // (a watch, a console line), and a stop inside a stop has nobody to answer
    // it. Lua keeps hooks out of a hook, which covers a stop on a line; a stop
    // at a seam or at an error is made between hooks, where they are live.
    if (standing_)
        return StopOutcome::Resume;

    const int line = ar->currentline;
    // The cheap test first: the line number arrives with the hook for free,
    // while the file name costs a lua_getinfo. A line nobody armed is one
    // integer lookup and nothing else.
    const bool armedHere = line > 0 && std::ranges::binary_search(armedLines_, line);
    if (!armedHere && step_ == StepMode::None)
        return StopOutcome::Resume;

    if (step_ != StepMode::None) {
        const int depth = stackDepth(state);
        const bool due = step_ == StepMode::Into ||
                         (step_ == StepMode::Over && depth <= stepDepth_) ||
                         (step_ == StepMode::Out && depth < stepDepth_);
        if (due)
            return stop(state, StopReason::Step, -1, {});
    }
    if (!armedHere)
        return StopOutcome::Resume;

    if (lua_getinfo(state, "S", ar) == 0)
        return StopOutcome::Resume;
    const std::string chunk = chunkOf(ar->source);

    // The run-to target first: it is the one thing the person asked for most
    // recently, and stop() forgets it, so it fires at most once.
    if (runTo_ && runTo_->line == line && namesTheSameFile(chunk, runTo_->chunk))
        return stop(state, StopReason::RunTo, -1, chunk + ":" + std::to_string(line));

    for (auto&& [at, breakpoint] : std::views::enumerate(breakpoints_)) {
        if (breakpoint.kind != BreakKind::Line || breakpoint.armed != Breakpoint::Armed::Yes)
            continue;
        if (!breakpoint.refusal.empty() || breakpoint.line != line)
            continue;
        if (!namesTheSameFile(chunk, breakpoint.chunk))
            continue;
        // A hit is the surest answer to "what did this bind to": the chunk
        // that actually matched, whatever the loader did or did not announce.
        if (breakpoint.resolved.empty())
            breakpoint.resolved = chunk;
        breakpoint.hits += 1;
        if (breakpoint.hits <= breakpoint.ignoreBefore)
            continue;
        if (!conditionHolds(state, static_cast<std::size_t>(at), 0))
            continue;
        if (!breakpoint.logMessage.empty()) {
            writeLogpoint(state, breakpoint, 0);
            continue;
        }
        return stop(state, StopReason::Breakpoint, at, {});
    }
    return StopOutcome::Resume;
}

StopOutcome Debugger::onCall(lua_State* state, lua_Debug* ar) {
    if (stopRequested_)
        return StopOutcome::Abort;
    if (standing_ || armedApi_.empty()) // standing: see onLine
        return StopOutcome::Resume;
    if (lua_getinfo(state, "f", ar) == 0)
        return StopOutcome::Resume;
    const bool isC = lua_iscfunction(state, -1) != 0;
    const void* const address = lua_topointer(state, -1);
    lua_pop(state, 1);
    if (!isC)
        return StopOutcome::Resume;

    const auto watched = armedApi_.find(address);
    if (watched == armedApi_.end())
        return StopOutcome::Resume;
    const std::size_t at = watched->second;
    Breakpoint& breakpoint = breakpoints_.at(at);
    if (breakpoint.armed != Breakpoint::Armed::Yes)
        return StopOutcome::Resume;
    breakpoint.hits += 1;
    if (breakpoint.hits <= breakpoint.ignoreBefore)
        return StopOutcome::Resume;
    // Level 0 here is the C function being entered, which holds nothing a
    // person wrote. What a condition or a logpoint means by "the frame" is the
    // Lua one making the call.
    const std::optional<int> author = authorLevel(state, 0);
    if (!conditionHolds(state, at, author))
        return StopOutcome::Resume;
    if (!breakpoint.logMessage.empty()) {
        writeLogpoint(state, breakpoint, author);
        return StopOutcome::Resume;
    }
    return stop(state, StopReason::ApiCall, static_cast<std::int64_t>(at), breakpoint.member);
}

// --- seams and errors -------------------------------------------------------

void Debugger::enterSeam(SiteKind kind, std::string_view subject) {
    seams_.push_back(Seam{.kind = kind, .subject = std::string(subject)});
    if (stopRequested_)
        return;
    for (auto&& [at, breakpoint] : std::views::enumerate(breakpoints_)) {
        if (breakpoint.kind != BreakKind::Seam || breakpoint.armed != Breakpoint::Armed::Yes)
            continue;
        if (breakpoint.seam != kind)
            continue;
        // An empty subject means every subject of that kind: "stop on every
        // reaction" is a real question, and so is "stop on this one event".
        if (!breakpoint.subject.empty() && breakpoint.subject != subject)
            continue;
        breakpoint.hits += 1;
        if (breakpoint.hits <= breakpoint.ignoreBefore)
            continue;
        // The handler has no frame yet, so there are no locals to read: the
        // condition and the logpoint are asked in the globals alone.
        if (!conditionHolds(state_, static_cast<std::size_t>(at), std::nullopt))
            continue;
        if (!breakpoint.logMessage.empty()) {
            writeLogpoint(state_, breakpoint, std::nullopt);
            continue;
        }
        // The outcome is deliberately dropped: this runs between C++ frames
        // that own memory, and luaL_error would longjmp straight past their
        // destructors. A stop asked for here is honoured by the next hook,
        // which pending() tells about.
        static_cast<void>(stop(state_, StopReason::Seam, at, std::string(subject)));
        return;
    }
}

void Debugger::leaveSeam() noexcept {
    if (!seams_.empty())
        seams_.pop_back();
}

void Debugger::onError(lua_State* state, std::string_view message) {
    if (stopRequested_ || standing_) // standing: see onLine
        return;
    for (auto&& [at, breakpoint] : std::views::enumerate(breakpoints_)) {
        if (breakpoint.kind != BreakKind::Error || breakpoint.armed != Breakpoint::Armed::Yes)
            continue;
        breakpoint.hits += 1;
        if (breakpoint.hits <= breakpoint.ignoreBefore)
            continue;
        // Level 0 is the message handler and level 1 may be `error` itself;
        // the frame that failed is the first one written in Lua.
        const std::optional<int> author = authorLevel(state, 1);
        if (!conditionHolds(state, static_cast<std::size_t>(at), author))
            continue;
        if (!breakpoint.logMessage.empty()) {
            writeLogpoint(state, breakpoint, author);
            return;
        }
        // Same reason as a seam stop: this is a message handler, the error is
        // already travelling, and raising a second one here would replace the
        // addon's failure with the debugger's.
        //
        // From level 1, because level 0 is this handler -- our own C function,
        // which is not where the addon failed.
        static_cast<void>(stop(state, StopReason::Error, at, std::string(message), 1));
        return;
    }
}

// --- stopping ---------------------------------------------------------------

StopOutcome Debugger::stop(lua_State* state, StopReason reason, std::int64_t breakpoint,
                           std::string detail, int fromLevel) {
    // A stop of any kind cancels a run-to target: the person is looking at
    // something else now, and a target firing later would be a surprise. The
    // front may arm a fresh one while this stop is being answered.
    if (runTo_) {
        runTo_.reset();
        rebuildLineFilter();
    }
    stopCount_ += 1;
    StopEvent event;
    event.reason = reason;
    event.breakpoint = breakpoint;
    event.detail = std::move(detail);
    event.frames = captureFrames(state, fromLevel);
    event.virtualMs = clock_ ? clock_() : 0;
    event.index = stopCount_;
    event.debugger = this;

    StopRecord record;
    record.reason = reason;
    record.detail = event.detail;
    record.virtualMs = event.virtualMs;
    if (!event.frames.empty()) {
        record.chunk = event.frames.front().chunk;
        record.line = event.frames.front().line;
    }
    for (const StackFrame& frame : event.frames) {
        std::string rendered = frame.chunk + ":" + std::to_string(frame.line);
        if (!frame.name.empty())
            rendered += " in " + frame.name;
        record.frames.push_back(std::move(rendered));
    }
    stops_.push_back(std::move(record));

    standing_ = true;
    const DebugCommand command = front_->awaitCommand(event);
    standing_ = false;
    // How many frames above the innermost shown one the chosen StepOut frame
    // sits: 0 for the innermost, which is what StepOut always meant. Read
    // before the levels are dropped with the rest of the stop's snapshot.
    int outLevel = 0;
    if (stepOutFrame_ && !frameLevels_.empty()) {
        const auto chosen = static_cast<std::size_t>(*stepOutFrame_);
        if (chosen < frameLevels_.size())
            outLevel = frameLevels_.at(chosen) - frameLevels_.front();
    }
    stepOutFrame_.reset();
    releaseRefs();
    frameLevels_.clear();

    const int depth = stackDepth(state);
    switch (command) {
    case DebugCommand::Continue:
        step_ = StepMode::None;
        break;
    case DebugCommand::StepInto:
        step_ = StepMode::Into;
        stepDepth_ = depth;
        break;
    case DebugCommand::StepOver:
        step_ = StepMode::Over;
        stepDepth_ = depth;
        break;
    case DebugCommand::StepOut:
        // Out of the chosen frame: the run comes back once the stack is
        // shallower than that frame was, i.e. once it has returned.
        step_ = StepMode::Out;
        stepDepth_ = depth - outLevel;
        break;
    case DebugCommand::StopRun:
        step_ = StepMode::None;
        stopRequested_ = true;
        break;
    }
    // What the hook has to do may have changed in either direction: a
    // "continue" with no line breakpoints left takes the line hook off again,
    // and taking it off is what gives the JIT back to a run nobody is watching.
    if (rearm_)
        rearm_();
    return stopRequested_ ? StopOutcome::Abort : StopOutcome::Resume;
}

// --- reading values ---------------------------------------------------------

Variable Debugger::readValue(lua_State* state, int index, std::string name) {
    Variable out;
    out.name = std::move(name);
    const int type = lua_type(state, index);
    switch (type) {
    case LUA_TNIL:
        out.type = "nil";
        out.value = "nil";
        break;
    case LUA_TBOOLEAN:
        out.type = "boolean";
        out.value = lua_toboolean(state, index) != 0 ? "true" : "false";
        break;
    case LUA_TNUMBER: {
        out.type = "number";
        // Formatted here rather than through lua_tostring, which would convert
        // the value IN PLACE -- and a conversion under a lua_next walk breaks
        // the traversal standing on it.
        std::array<char, 64> buffer{};
        const int written =
            std::snprintf(buffer.data(), buffer.size(), kNumberFormat, lua_tonumber(state, index));
        out.value = written > 0 ? std::string(buffer.data(), static_cast<std::size_t>(written))
                                : std::string("?");
        out.number = lua_tonumber(state, index);
        break;
    }
    case LUA_TSTRING: {
        out.type = "string";
        std::size_t length = 0;
        // Safe on a string: no conversion happens, so no traversal is broken.
        const char* const text = lua_tolstring(state, index, &length);
        out.bytes.assign(text, std::min(length, kMaxRawBytes));
        out.value = quotedText(textFromLuaBytes(state, QByteArrayView(out.bytes)));
        break;
    }
    case LUA_TFUNCTION:
        out.type = lua_iscfunction(state, index) != 0 ? "function (C)" : "function";
        out.value = out.type;
        break;
    case LUA_TTABLE: {
        out.type = "table";
        out.value = "table";
        // Re-use a stopped table's handle. This lets the tree distinguish
        // a back edge from an unrelated child without exposing VM addresses.
        lua_pushvalue(state, index);
        const int table = lua_gettop(state);
        lua_pushlightuserdata(state, &refs_);
        lua_rawget(state, LUA_REGISTRYINDEX);
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            lua_newtable(state);
            lua_pushlightuserdata(state, &refs_);
            lua_pushvalue(state, -2);
            lua_rawset(state, LUA_REGISTRYINDEX);
        }
        const int seen = lua_gettop(state);
        lua_pushvalue(state, table);
        lua_rawget(state, seen);
        if (lua_type(state, -1) == LUA_TNUMBER) {
            out.ref = intFromStack(state, -1);
        } else {
            lua_pushvalue(state, table);
            refs_.push_back(luaL_ref(state, LUA_REGISTRYINDEX));
            out.ref = static_cast<int>(refs_.size());
            lua_pushvalue(state, table);
            lua_pushinteger(state, out.ref);
            lua_rawset(state, seen);
        }
        lua_pop(state, 3);
        break;
    }
    default: {
        // Userdata, and everything else the addon can hold. The kind comes from
        // the metatable's own `apitype` -- what the addon's code calls it --
        // read RAW, because __tostring on a widget would run code at a stop.
        out.type = lua_typename(state, type);
        if (lua_getmetatable(state, index) != 0) {
            lua_pushstring(state, "apitype");
            lua_rawget(state, -2);
            if (lua_type(state, -1) == LUA_TSTRING)
                out.type = lua_tostring(state, -1);
            lua_pop(state, 2);
        }
        out.value = out.type;
        if (type == LUA_TUSERDATA)
            if (const auto text = asWString(state, index))
                out.value = quotedText(*text);
        break;
    }
    }
    return out;
}

std::vector<Variable> Debugger::expand(int ref) {
    std::vector<Variable> out;
    // The handle is what a front was handed at the last stop; after a resume it
    // names nothing, and a front redrawing itself late must get an empty answer
    // rather than a stale one.
    if (ref <= 0 || static_cast<std::size_t>(ref) > refs_.size())
        return out;
    const int handle = refs_.at(static_cast<std::size_t>(ref) - 1);
    lua_rawgeti(state_, LUA_REGISTRYINDEX, handle);
    if (lua_type(state_, -1) != LUA_TTABLE) {
        lua_pop(state_, 1);
        return out;
    }
    const int table = lua_gettop(state_);
    int seen = 0;
    lua_pushnil(state_);
    while (seen < kMaxTableEntries && lua_next(state_, table) != 0) {
        // The key is rendered by the same reader as the value, which is what
        // keeps a table keyed by widgets readable at all. What KIND of key it
        // was travels too: a front lays an array out differently from a record.
        const Variable key = readValue(state_, -2, "key");
        const int keyType = lua_type(state_, -2);
        Variable entry = readValue(state_, -1, key.value);
        entry.keyKind = keyType == LUA_TNUMBER   ? Variable::KeyKind::Index
                        : keyType == LUA_TSTRING ? Variable::KeyKind::Named
                                                 : Variable::KeyKind::Other;
        out.push_back(std::move(entry));
        lua_pop(state_, 1);
        ++seen;
    }
    // A walk that ran to the end was closed by lua_next itself, which pops the
    // key when it has nothing more to say. One cut short never asked, so its
    // last key is still standing on the table.
    lua_settop(state_, table - 1);
    return out;
}

void Debugger::releaseRefs() {
    if (!refs_.empty()) {
        lua_pushlightuserdata(state_, &refs_);
        lua_pushnil(state_);
        lua_rawset(state_, LUA_REGISTRYINDEX);
    }
    for (const int handle : refs_)
        luaL_unref(state_, LUA_REGISTRYINDEX, handle);
    refs_.clear();
}

std::vector<StackFrame> Debugger::captureFrames(lua_State* state, int fromLevel) {
    std::vector<StackFrame> out;
    frameLevels_.clear();
    lua_Debug ar;
    for (int level = fromLevel; lua_getstack(state, level, &ar) != 0; ++level) {
        if (lua_getinfo(state, "Slnu", &ar) == 0)
            break;
        StackFrame frame;
        frame.chunk = chunkOf(ar.source);
        frame.line = ar.currentline > 0 ? ar.currentline : 0;
        frame.definedLine = ar.linedefined > 0 ? ar.linedefined : 0;
        frame.name = textFromLuaBytes(state, ar.name).toStdString();
        frame.what = ar.what != nullptr ? ar.what : "";

        for (int slot = 1;; ++slot) {
            const char* const local = lua_getlocal(state, &ar, slot);
            if (local == nullptr)
                break;
            // Names in parentheses are the compiler's own ("(temporary)"): they
            // are not anything the author wrote and only crowd the view out.
            if (*local != '(')
                frame.locals.push_back(
                    readValue(state, -1, textFromLuaBytes(state, local).toStdString()));
            lua_pop(state, 1);
        }
        if (lua_getinfo(state, "f", &ar) != 0) {
            for (int slot = 1;; ++slot) {
                const char* const name = lua_getupvalue(state, -1, slot);
                if (name == nullptr)
                    break;
                frame.upvalues.push_back(
                    readValue(state, -1, textFromLuaBytes(state, name).toStdString()));
                lua_pop(state, 1);
            }
            lua_pop(state, 1);
        }
        frameLevels_.push_back(level);
        out.push_back(std::move(frame));
    }
    return out;
}

// --- expressions ------------------------------------------------------------

std::optional<int> Debugger::authorLevel(lua_State* state, int fromLevel) const {
    lua_Debug ar;
    for (int level = fromLevel; lua_getstack(state, level, &ar) != 0; ++level) {
        if (lua_getinfo(state, "S", &ar) == 0)
            break;
        if (ar.what != nullptr && std::string_view(ar.what) != "C")
            return level;
    }
    return std::nullopt;
}

Debugger::Evaluated Debugger::evaluateInFrame(lua_State* state, std::optional<int> level,
                                              const std::string& expression) {
    Evaluated out;
    out.value.name = expression;
    out.value.type = "nil";
    out.value.value = "nil";
    if (expression.empty())
        return out;
    // Breakpoint conditions, logpoint interpolations and interactive watches
    // all arrive as UTF-8. Keep that spelling for the journal and the UI.
    if (!QByteArrayView(expression).isValidUtf8()) {
        out.value.value = "Invalid UTF-8 in debugger expression";
        return out;
    }
    const auto source = encodeLuaSource(state, QString::fromStdString(expression));
    if (!source) {
        out.value.value = source.error().toStdString();
        return out;
    }
    touched_ = true;
    if (recorder_)
        recorder_(expression);

    const int base = lua_gettop(state);
    const auto statement = source->toStdString();
    const std::string asExpression = "return " + statement;
    if (luaL_loadbuffer(state, asExpression.data(), asExpression.size(), "=(debug)") != 0) {
        lua_pop(state, 1);
        if (luaL_loadbuffer(state, statement.data(), statement.size(), "=(debug)") != 0) {
            out.value.value = luaErrorText(state, -1, u"does not compile").toStdString();
            lua_settop(state, base);
            return out;
        }
    }

    // The frame's locals and upvalues are SNAPSHOT into the expression's
    // environment. A live view would have to keep a lua_Debug valid across the
    // call that the expression itself grows the stack with; a snapshot cannot
    // go stale, at the price -- documented -- that writing to a local here does
    // not travel back into the frame.
    lua_newtable(state);
    const int env = lua_gettop(state);
    lua_Debug ar;
    if (level && lua_getstack(state, *level, &ar) != 0 && lua_getinfo(state, "f", &ar) != 0) {
        const int function = lua_gettop(state);
        for (int slot = 1;; ++slot) {
            const char* const name = lua_getupvalue(state, function, slot);
            if (name == nullptr)
                break;
            lua_setfield(state, env, name);
        }
        lua_pop(state, 1);
        for (int slot = 1;; ++slot) {
            const char* const name = lua_getlocal(state, &ar, slot);
            if (name == nullptr)
                break;
            if (*name == '(')
                lua_pop(state, 1);
            else
                lua_setfield(state, env, name); // locals win over upvalues, as in Lua
        }
    }
    lua_newtable(state);
    lua_pushcfunction(state, readGlobalWithoutGuards);
    lua_setfield(state, -2, "__index");
    lua_setmetatable(state, env);

    lua_pushvalue(state, env);
    lua_setfenv(state, base + 1);
    lua_settop(state, base + 1);

    const LuaInputScope input{state};
    if (lua_pcall(state, 0, 1, 0) != 0) {
        out.value.value = luaErrorText(state, -1, u"raised").toStdString();
        lua_settop(state, base);
        return out;
    }
    out.ok = true;
    out.truthy = lua_toboolean(state, -1) != 0;
    out.value = readValue(state, -1, expression);
    lua_settop(state, base);
    return out;
}

Variable Debugger::evaluate(int frameIndex, const std::string& expression) {
    const std::size_t at = frameIndex < 0 ? 0 : static_cast<std::size_t>(frameIndex);
    const int level = at < frameLevels_.size() ? frameLevels_.at(at) : 0;
    return evaluateInFrame(state_, level, expression).value;
}

bool Debugger::conditionHolds(lua_State* state, std::size_t index, std::optional<int> level) {
    const Breakpoint& breakpoint = breakpoints_.at(index);
    if (breakpoint.condition.empty())
        return true;
    const Evaluated answer = evaluateInFrame(state, level, breakpoint.condition);
    if (answer.ok)
        return answer.truthy;
    if (std::ranges::find(warnedConditions_, index) == warnedConditions_.end()) {
        warnedConditions_.push_back(index);
        log_.push_back("breakpoint condition did not answer, so it never stops: " +
                       breakpoint.condition + " -- " + answer.value.value);
    }
    return false;
}

void Debugger::writeLogpoint(lua_State* state, const Breakpoint& breakpoint,
                             std::optional<int> level) {
    std::string out;
    const std::string& text = breakpoint.logMessage;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t open = text.find('{', at);
        if (open == std::string::npos) {
            out += text.substr(at);
            break;
        }
        const std::size_t close = text.find('}', open);
        if (close == std::string::npos) {
            out += text.substr(at);
            break;
        }
        out += text.substr(at, open - at);
        out += evaluateInFrame(state, level, text.substr(open + 1, close - open - 1)).value.value;
        at = close + 1;
    }
    log_.push_back(std::move(out));
}

} // namespace aoui::emu
