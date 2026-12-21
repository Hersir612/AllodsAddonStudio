#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/contracts.h"
#include "emu/event_marshal.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"
#include "emu/personal_events.h"

struct lua_State;

// Events, reactions, timers and the clock they all hang off.
//
// The clock is virtual: it only moves when step() is called, so a headless run
// is reproducible and the GUI can pace or single-step it. Nothing here reads a
// wall clock.
//
// Ordering inside a step follows the client: the single frame handler first,
// then the delayed calls that were already due when the step began (one
// scheduled from inside a callback waits for the next step), then the queued
// events.
namespace aoui::emu {

class EventBus {
public:
    EventBus(LuaVm& vm, LogSink sink);

    // Installs common.RegisterEventHandler and friends over the stubs.
    void install();

    // Advances the clock by `elapsedMs` and runs everything that came due.
    void step(std::int64_t elapsedMs);

    [[nodiscard]] std::int64_t nowMs() const { return nowMs_; }
    // The scheduler closes the frame once. Lua may already have seen a combat
    // event inside that frame and must not see time go backwards afterwards.
    [[nodiscard]] std::int64_t dispatchMs() const { return dispatchMs_; }

    // Errors raised by handlers. A throwing handler does not stop the step --
    // the client keeps running the others too -- so they are collected here.
    [[nodiscard]] const std::vector<ScriptError>& errors() const { return errors_; }
    void clearErrors() { errors_.clear(); }

    // Delivers `name` with an empty payload. Used by the editor's manual event
    // injection, where nobody has said what the fields should be.
    void fire(const std::string& name);

    // Delivers `name` with the fields the docs give it. Everything the world
    // and a scenario raise comes through here: an event without its fields
    // reaches no handler that registered a filter, and tells the rest nothing.
    //
    // A payload that names its subject is checked against the personal-event
    // table first, and dropped when the client would not have sent it either.
    void fire(const std::string& name, const EventPayload& payload);
    enum class Emission : std::uint8_t { Generated, Unclaimed };
    [[nodiscard]] Emission emissionFor(const std::string& name, const EventPayload& payload) const;
    bool dispatch(const std::string& name, const EventPayload& payload, Emission emission,
                  std::optional<std::int64_t> eventTime);

    // The personal-event table this run's claims live in. Set once the world
    // exists (it is what knows creatures); until then nothing is gated, which
    // is right -- there is nobody to be gated about.
    void setPersonalEvents(PersonalEvents* personal) { personal_ = personal; }
    [[nodiscard]] PersonalEvents* personalEvents() const { return personal_; }

    // Delivers `name` to its handlers, consuming the payload table on top of
    // the VM's stack.
    bool deliver(const std::string& name, std::optional<int> response = std::nullopt);
    static EventBus& fromLua(lua_State* L);

    // Queues `name` for the next step, consuming the payload table on top of
    // the VM's stack. This is what an addon's own SendEvent does: the client
    // hands such an event to its event system, and it comes back on a later
    // frame rather than inside the call that sent it. Delivering it inline
    // re-enters the sender, which is not a theoretical hazard -- ModernUI's
    // LibGS builds a queue, pings itself to start draining it, and a
    // synchronous ping drains the queue before the queue is filled.
    void post(lua_State* from, const std::string& name);
    // Consumes a payload and response table on the calling thread's stack.
    void postWithResponse(lua_State* from, const std::string& name);
    [[nodiscard]] bool pushResponse(lua_State* L, const std::string& name) const;

    using ClientObserver =
        std::function<void(const std::string&, const EventPayload&, std::int64_t)>;
    void setClientObserver(ClientObserver listener) { clientObserver_ = std::move(listener); }

    // Where an addon's SendEvent goes when it is not alone.
    //
    // With several addons in one run the audience is every user addon, not just
    // the sender, and the payload has to be COPIED into each of their states --
    // a Lua table belongs to the state that made it (see emu/event_marshal.h).
    // Set by the AddonSet; unset in an ordinary run, where post() above is the
    // whole story.
    using Broadcaster = std::function<void(const std::string&, lua_State*, int)>;
    void setBroadcaster(Broadcaster broadcaster) { broadcast_ = std::move(broadcaster); }
    [[nodiscard]] bool broadcasts() const { return static_cast<bool>(broadcast_); }
    // Only where broadcasts() says so: an empty std::function called is
    // undefined behaviour, and "the caller checked" is an invariant of ours
    // rather than anything an addon can influence -- which is what a contract
    // is for (src/base/contracts.h).
    void broadcast(const std::string& name, lua_State* from, int payloadIndex) const {
        AOUI_EXPECTS(static_cast<bool>(broadcast_));
        broadcast_(name, from, payloadIndex);
    }

    // Takes a copy of the payload at `payloadIndex` of `from` and holds it for
    // the NEXT tick of the whole set.
    //
    // Held rather than posted, because posted would mean "at this bus's next
    // step" -- and the buses of one set step one after another, so an addon
    // later in the set would hear an event in the tick it was sent and an addon
    // earlier in the set a tick later. Same event, two different times,
    // depending on the order the set happens to hold its addons in. The set
    // releases them all at one boundary instead.
    // Answers what stopped the copy, when something did; the caller reports it
    // against the SENDER, whose payload it is.
    [[nodiscard]] MarshalRefusal holdFrom(const std::string& name, lua_State* from,
                                          int payloadIndex);
    // Moves everything held into the ordinary queue. Called by the set at the
    // top of a tick, before any addon steps.
    void releaseHeld();

    // Says that the addon holds more personal-event claims than the client
    // allows -- always a leak in its own refcounting, never fatal.
    void noteClaimOverflow(const std::string& event, int id,
                           PersonalEvents::ClaimResult result);

    // Records that a frame handler did something the client forbids there
    // (config access, chat, SendEvent, logging). Reported, never fatal: the
    // editor is not a load-shedding client.
    void noteFrameViolation(const char* what);

    // Names a script of this run sent with one of the three Send*Event calls.
    // An EVENT_* name no doc knows is a misspelling -- unless the addon (or a
    // peer) sends it itself, and then it is its own event that happens to
    // borrow the engine's prefix. The report tells the two apart with this.
    void noteSentByScript(const std::string& name) { sentByScripts_.insert(name); }
    [[nodiscard]] bool sentByScript(const std::string& name) const {
        return sentByScripts_.contains(name);
    }

private:
    // Lua threads share a registry. Acquire from the calling stack, and keep
    // the VM's main thread for cleanup after a coroutine can be collected.
    class RegistryRef {
    public:
        RegistryRef(lua_State* owner, lua_State* from);
        ~RegistryRef();
        RegistryRef(const RegistryRef&) = delete("a registry reference has one owner");
        RegistryRef& operator=(const RegistryRef&) = delete("a registry reference has one owner");
        RegistryRef(RegistryRef&& other) noexcept;
        RegistryRef& operator=(RegistryRef&& other) noexcept;
        [[nodiscard]] int value() const { return ref_; }

    private:
        lua_State* owner_;
        int ref_;
    };

    struct QueuedEvent {
        std::string name;
        RegistryRef payload;
        std::optional<RegistryRef> response;
    };

    void callFrameHandler(std::int64_t elapsedMs);
    void runDueCalls();
    void deliverPosted();
    void tickSecondTimer(std::int64_t elapsedMs);

    LuaVm* vm_;
    LogSink sink_;
    std::optional<int> activeResponse_;
    const std::string* activeResponseName_ = nullptr;
    PersonalEvents* personal_ = nullptr;
    std::int64_t nowMs_ = 0;
    ClientObserver clientObserver_;
    std::int64_t dispatchMs_ = 0;
    std::int64_t sinceSecond_ = 0;
    std::vector<ScriptError> errors_;
    // Events an addon sent to itself, waiting for the next step: the event name
    // and a registry ref holding its payload table.
    std::vector<QueuedEvent> posted_;
    // The same, for events that crossed from another addon and are waiting for
    // the tick boundary.
    std::vector<QueuedEvent> held_;
    Broadcaster broadcast_;
    std::set<std::string> sentByScripts_;
};

} // namespace aoui::emu
