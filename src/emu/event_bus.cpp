#include "emu/event_bus.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QScopedValueRollback>
#include <QString>
#include <lua.hpp>

#include "base/contracts.h"
#include "base/narrow_number.h" // addSaturating: a due time is now + an addon's delay
#include "emu/api_stubs.h"
#include "emu/event_marshal.h"
#include "emu/event_payload.h"
#include "emu/frame_scope.h"
#include "emu/host_common.h" // intArgument/intFromStack: no raw static_cast narrowing
#include "emu/lua_vm.h"
#include "emu/personal_events.h"
#include "emu/profiler.h"
#include "emu/seam.h"
#include "emu/valued_object.h"
#include "emu/world_ids.h"

namespace aoui::emu {
namespace {

// Registry slots. Handlers and payloads live on the Lua side so their
// lifetimes are the VM's; only scheduling metadata is kept in C++.
constexpr const char* kBusKey = "aoui.bus";           // the EventBus itself
constexpr const char* kHandlersKey = "aoui.handlers"; // event name -> array of {fn, filter}
constexpr const char* kFrameKey = "aoui.frame";       // the single frame handler
constexpr const char* kNeedHitKey = "aoui.frame.needhit";
constexpr const char* kHitKey = "aoui.frame.hit";
constexpr const char* kDelayedKey = "aoui.delayed";   // ref -> {fn, args...}

[[nodiscard]] EventBus& busOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kBusKey);
    auto* const bus = static_cast<EventBus*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return *bus;
}

void pushRegistryTable(lua_State* L, const char* key) {
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, key);
    }
}

// A filter matches a payload when every field the FILTER names is in the
// payload with that value -- a subset test, as documented: "проверяется, что в
// инициированном сообщении имеются точно такие же поля, точно с такими же
// значениями, что и в фильтре". The payload is free to carry more, and always
// does: `{ id = avatar.GetId() }` is meant to select one unit out of an event
// that also carries deltas, names and flags.
// Lua 5.1 (and so LuaJIT) has no lua_absindex.
[[nodiscard]] int absIndex(lua_State* L, int index) {
    return index > 0 || index <= LUA_REGISTRYINDEX ? index : lua_gettop(L) + index + 1;
}

[[nodiscard]] bool tablesMatch(lua_State* L, int filter, int payload) {
    const int filterIndex = absIndex(L, filter);
    const int payloadIndex = absIndex(L, payload);
    lua_pushnil(L);
    while (lua_next(L, filterIndex) != 0) {
        lua_pushvalue(L, -2);       // key
        lua_rawget(L, payloadIndex); // payload[key]
        const bool same = lua_equal(L, -1, -2) != 0;
        lua_pop(L, 2);
        if (!same) {
            lua_pop(L, 1);
            return false;
        }
    }
    return true;
}

// Keep repeats. Two fields that contain the same id each spend a claim.
[[nodiscard]] std::vector<int> numericFilterValues(lua_State* L, int filter) {
    std::vector<int> ids;
    lua_pushnil(L);
    while (lua_next(L, filter) != 0) {
        if (lua_type(L, -1) == LUA_TNUMBER) {
            const int id = intFromStack(L, -1);
            if (lua_tonumber(L, -1) == id)
                ids.push_back(id);
        }
        lua_pop(L, 1);
    }
    std::ranges::sort(ids);
    return ids;
}

void pushFilterClaims(lua_State* L, const std::string& event, int filter) {
    EventBus& bus = busOf(L);
    PersonalEvents* const personal = bus.personalEvents();
    lua_newtable(L);
    if (personal == nullptr || !PersonalEvents::isPersonal(event))
        return;
    int index = 0;
    for (const int id : numericFilterValues(L, filter)) {
        const auto result = personal->claim(bus, event, id);
        if (result != PersonalEvents::ClaimResult::Ok) {
            bus.noteClaimOverflow(event, id, result);
            continue;
        }
        lua_pushinteger(L, id);
        lua_rawseti(L, -2, ++index);
    }
}

// The registration owns the filter it used to take its claim. A script may
// reuse its argument table to describe the next registration.
void pushFilterCopy(lua_State* L, int filter) {
    lua_newtable(L);
    const int copy = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, filter) != 0) {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, copy);
    }
}

enum class ReleaseClaims : std::uint8_t { Owned, Requested };

void releaseRegistration(lua_State* L, const char* event, int entry, ReleaseClaims which) {
    const EventBus& bus = busOf(L);
    PersonalEvents* const personal = bus.personalEvents();
    if (personal == nullptr || !PersonalEvents::isPersonal(event))
        return;
    lua_getfield(L, entry, "claims");
    if (lua_istable(L, -1)) {
        for (const int id : numericFilterValues(L, lua_gettop(L)))
            personal->release(bus, event, id);
    } else if (which == ReleaseClaims::Requested) {
        lua_pop(L, 1);
        lua_getfield(L, entry, "filter");
        if (lua_istable(L, -1))
            for (const int id : numericFilterValues(L, lua_gettop(L)))
                personal->release(bus, event, id);
    }
    lua_pop(L, 1);
}

[[nodiscard]] bool hasFields(lua_State* L, int table) {
    lua_pushnil(L);
    if (lua_next(L, table) == 0)
        return false;
    lua_pop(L, 2);
    return true;
}

constexpr int kMaxFilteredHandlers = 500;

[[nodiscard]] bool atFilteredLimit(lua_State* L, int list) {
    int filtered = 0;
    const int count = static_cast<int>(lua_objlen(L, list));
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, list, i);
        lua_getfield(L, -1, "filter");
        if (lua_istable(L, -1) && hasFields(L, lua_gettop(L)))
            ++filtered;
        lua_pop(L, 2);
    }
    return filtered >= kMaxFilteredHandlers;
}

// Whether the docs know an event by this name. Sorted once per process: a
// registration is not a hot path, but a set of addons makes hundreds of them.
[[nodiscard]] bool isDocumentedEvent(const std::string& name) {
    static const std::vector<std::string> sorted = [] {
        std::vector<std::string> out = ApiNames::builtin().events;
        std::ranges::sort(out);
        return out;
    }();
    return std::ranges::binary_search(sorted, name);
}

// A handler on an EVENT_* name no doc knows: said once per name. Only that
// prefix -- an addon's own events (LIBGS_*, SCRIPT_*) are its business and are
// sent by itself -- and only a remark, never a refusal: the name may be real
// and undocumented, and the addon may send it itself (the report subtracts
// those; this line cannot know yet).
void noteIfUndocumented(lua_State* L, const std::string& event) {
    if (!event.starts_with("EVENT_") || isDocumentedEvent(event))
        return;
    const QString name = QString::fromStdString(event);
    if (!firstSighting(L, QStringLiteral("event ") + name))
        return;
    logLine(L, LogLine{.level = LogLine::Level::Warning,
                       .kind = LogLine::Kind::UndocumentedEvent,
                       .subject = name,
                       .text = QStringLiteral("no event named %1 is documented: unless an addon "
                                              "sends it itself, this handler never runs")
                                   .arg(name)});
}

// A registration must be valid before it can consume a filtered slot
// or a personal-event activation. Native filters also admit WString.
[[nodiscard]] bool filterValueAllowed(lua_State* L) {
    switch (lua_type(L, -1)) {
    case LUA_TBOOLEAN:
    case LUA_TNUMBER:
    case LUA_TSTRING:
        return true;
    case LUA_TUSERDATA: {
        if (lua_getmetatable(L, -1) == 0)
            return false;
        lua_getfield(L, -1, "apitype");
        const auto* type = lua_tostring(L, -1);
        const std::string_view name = type ? type : "";
        const bool allowed = !name.empty() && name != "ValuedText" && name != kValuedObjectApiType;
        lua_pop(L, 2);
        return allowed;
    }
    default:
        return false;
    }
}

[[nodiscard]] bool validFilter(lua_State* L) {
    if (lua_isnoneornil(L, 3))
        return true;
    if (!lua_istable(L, 3))
        return false;
    lua_pushnil(L);
    while (lua_next(L, 3) != 0) {
        const bool key =
            lua_type(L, -2) == LUA_TSTRING ||
            (lua_type(L, -2) == LUA_TNUMBER && lua_tonumber(L, -2) == intFromStack(L, -2));
        if (!key || !filterValueAllowed(L)) {
            lua_pop(L, 2);
            return false;
        }
        lua_pop(L, 1);
    }
    return true;
}

int busRegisterEventHandler(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const char* const event = luaL_checkstring(L, 2);
    // Read the caller's arguments before pushing anything: once the registry
    // tables are on the stack, index 3 is ours, not theirs.
    if (!validFilter(L))
        return luaL_error(L, "Invalid event filter");
    const bool hasFilter = lua_type(L, 3) == LUA_TTABLE;
    const bool autoClaim = lua_isnoneornil(L, 4) || lua_toboolean(L, 4) != 0;
    noteIfUndocumented(L, event);

    pushRegistryTable(L, kHandlersKey);
    lua_getfield(L, -1, event);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, event);
    }

    if (hasFilter && hasFields(L, 3) && atFilteredLimit(L, lua_gettop(L))) {
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Remark,
                           .text = QStringLiteral("Too many filtered event handlers. Limit: [%1] Event: [%2]")
                                       .arg(kMaxFilteredHandlers)
                                       .arg(QString::fromUtf8(event))});
        lua_pop(L, 2);
        return 0;
    }

    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "fn");
    if (hasFilter) {
        pushFilterCopy(L, 3);
        lua_setfield(L, -2, "filter");
    }
    if (hasFilter && autoClaim) {
        pushFilterClaims(L, event, 3);
        lua_setfield(L, -2, "claims");
    }
    lua_rawseti(L, -2, static_cast<int>(lua_objlen(L, -2)) + 1);
    lua_pop(L, 2);
    return 0;
}

// common.UnRegisterEvent( sysEventName ) -- drops EVERY handler of one event at
// once, where UnRegisterEventHandler drops one. An addon shutting a whole
// feature down calls this rather than unwinding its own list, so the claims the
// handlers took have to come back with them: a claim taken and never returned
// is exactly the refcount leak the documented limits are there to catch.
int busUnRegisterEvent(lua_State* L) {
    const char* const event = luaL_checkstring(L, 1);
    pushRegistryTable(L, kHandlersKey);
    lua_getfield(L, -1, event);
    if (lua_istable(L, -1)) {
        const auto count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, -1, i);
            releaseRegistration(L, event, lua_gettop(L), ReleaseClaims::Owned);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    lua_pushnil(L);
    lua_setfield(L, -2, event);
    lua_pop(L, 1);
    return 0;
}

int busUnRegisterEventHandler(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const char* const event = luaL_checkstring(L, 2);
    // "необходимо передать параметры идентичные таковым при регистрации" -- so
    // the filter is here too, and the claim it made comes back off. A claim that
    // is taken and never given back is the leak the doc's limits are about.
    if (!validFilter(L))
        return luaL_error(L, "Invalid event filter");
    const bool hasFilter = lua_type(L, 3) == LUA_TTABLE;
    const bool release = lua_isnoneornil(L, 4) || lua_toboolean(L, 4) != 0;

    pushRegistryTable(L, kHandlersKey);
    lua_getfield(L, -1, event);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 2);
        return 0;
    }
    const int list = lua_gettop(L);
    const auto count = static_cast<int>(lua_objlen(L, list));
    lua_newtable(L);
    int kept = 0;
    bool removed = false;
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, list, i);
        lua_getfield(L, -1, "fn");
        const bool sameFunction = lua_rawequal(L, -1, 1) != 0;
        lua_pop(L, 1);
        if (!removed && sameFunction) {
            lua_getfield(L, -1, "filter");
            const bool sameFilter =
                hasFilter ? (lua_istable(L, -1) && tablesMatch(L, 3, -1) && tablesMatch(L, -1, 3))
                          : lua_isnil(L, -1);
            lua_pop(L, 1);
            if (sameFilter) {
                if (release)
                    releaseRegistration(L, event, lua_gettop(L), ReleaseClaims::Requested);
                removed = true;
                lua_pop(L, 1);
                continue;
            }
        }
        lua_rawseti(L, -2, ++kept);
    }
    lua_setfield(L, list - 1, event);
    lua_pop(L, 2);
    return 0;
}

// Registration cannot replace a live handler. The hit flag belongs to
// the addon, and can be set even before a handler has been installed.
int busRegisterFrameHandler(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_getfield(L, LUA_REGISTRYINDEX, kFrameKey);
    const bool registered = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (registered) {
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Remark,
                           .text = QStringLiteral("Frame handler already registered")});
        return 0;
    }
    lua_pushboolean(L, lua_toboolean(L, 2));
    lua_setfield(L, LUA_REGISTRYINDEX, kNeedHitKey);
    lua_pushvalue(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, kFrameKey);
    return 0;
}

int busHitFrameHandler(lua_State* L) {
    if (insideFrameHandler(L)) {
        busOf(L).noteFrameViolation("common.HitFrameHandler");
        return 0;
    }
    lua_pushboolean(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, kHitKey);
    return 0;
}

int busUnRegisterFrameHandler(lua_State* L) {
    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, kFrameKey);
    return 0;
}

int busDelayedCall(lua_State* L) {
    const std::int64_t delayMs = int64Argument(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);

    const int arguments = lua_gettop(L); // before anything of ours is pushed
    constexpr int kMaxCallbackArgs = 10;
    if (arguments - 2 > kMaxCallbackArgs)
        return luaL_error(L, "DelayedCall accepts at most ten callback arguments");

    const EventBus& bus = busOf(L);
    pushRegistryTable(L, kDelayedKey);

    lua_newtable(L); // { due = ..., fn = ..., n = argc, [1..n] = args }
    // Saturating, because a saturated delay is INT64_MAX and `now + that` would
    // overflow -- the same undefined behaviour the narrowing above just avoided.
    lua_pushnumber(L, static_cast<lua_Number>(base::addSaturating(
                          bus.dispatchMs(), std::max<std::int64_t>(delayMs, 0))));
    lua_setfield(L, -2, "due");
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, "fn");
    const int extra = arguments - 2; // whatever followed (delay, fn)
    for (int i = 0; i < extra; ++i) {
        lua_pushvalue(L, 3 + i);
        lua_rawseti(L, -2, i + 1);
    }
    lua_pushinteger(L, extra);
    lua_setfield(L, -2, "n");

    // Refs are per-addon integers and may be reused after firing, exactly as
    // the client documents.
    lua_getfield(L, -2, "next");
    const int ref = lua_isnil(L, -1) ? 1 : intFromStack(L, -1);
    lua_pop(L, 1);
    lua_pushinteger(L, ref + 1);
    lua_setfield(L, -3, "next");

    lua_rawseti(L, -2, ref);
    lua_pop(L, 1);
    lua_pushinteger(L, ref);
    return 1;
}

int busCancelDelayedCall(lua_State* L) {
    if (lua_isnoneornil(L, 1)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const int ref = intArgument(L, 1);
    pushRegistryTable(L, kDelayedKey);
    lua_rawgeti(L, -1, ref);
    const bool pending = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (pending) {
        lua_pushnil(L);
        lua_rawseti(L, -2, ref);
    }
    lua_pop(L, 1);
    lua_pushboolean(L, pending ? 1 : 0);
    return 1;
}

int busGetDelayedCalls(lua_State* L) {
    pushRegistryTable(L, kDelayedKey);
    const int queue = lua_gettop(L);
    lua_newtable(L);
    const int result = lua_gettop(L);
    int position = 0;
    lua_pushnil(L);
    while (lua_next(L, queue) != 0) {
        if (lua_type(L, -2) == LUA_TNUMBER && lua_istable(L, -1)) {
            const int entry = lua_gettop(L);
            lua_newtable(L);
            lua_pushvalue(L, entry - 1);
            lua_setfield(L, -2, "functionRef");
            lua_getfield(L, entry, "fn");
            lua_setfield(L, -2, "function");
            lua_getfield(L, entry, "due");
            lua_setfield(L, -2, "executeTimestamp");
            lua_getfield(L, entry, "n");
            const int count = intFromStack(L, -1);
            lua_pop(L, 1);
            lua_newtable(L);
            for (int i = 1; i <= count; ++i) {
                lua_rawgeti(L, entry, i);
                lua_rawseti(L, -2, i);
            }
            lua_setfield(L, -2, "arguments");
            lua_rawseti(L, result, ++position);
        }
        lua_pop(L, 1);
    }
    return 1;
}

int busGetAbsTimeMs(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(busOf(L).dispatchMs()));
    return 1;
}

enum class SendKind : std::uint8_t { OwnKind, UserAddons };

template <SendKind Kind>
int busSendEvent(lua_State* L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    const char* const name = luaL_checkstring(L, 1);
    if (*name == '\0')
        return luaL_error(L, "Empty event name");
    if (!lua_isnoneornil(L, 2))
        luaL_checktype(L, 2, LUA_TTABLE);
    constexpr const char* kCaller =
        Kind == SendKind::OwnKind ? "common.SendEvent" : "common.SendUserModsEvent";
    if (insideFrameHandler(L)) {
        busOf(L).noteFrameViolation(kCaller);
        return 0;
    }
    if (lua_type(L, 2) == LUA_TTABLE)
        lua_pushvalue(L, 2);
    else
        lua_newtable(L);
    EventBus& bus = busOf(L);
    bus.noteSentByScript(name);
    // Alone, an addon's event has one listener: itself. In a set the audience
    // is every user addon -- "из пользовательского - только пользовательским" --
    // and the sender is one of them, so the broadcaster covers this bus too and
    // the copy on the stack is dropped rather than posted twice.
    if (bus.broadcasts()) {
        bus.broadcast(name, L, lua_gettop(L));
        lua_pop(L, 1);
        return 0;
    }
    // A single-addon run has the same payload rules as a multi-addon run.
    // Copy now, so the sender cannot change the pending event before delivery.
    if (const auto refused = copyEventPayload(L, -1, L); !refused.ok()) {
        lua_pop(L, 1);
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = QString::fromUtf8(name),
                           .text = QStringLiteral("event '%1' refused: its payload carries %2")
                                       .arg(QString::fromUtf8(name), refused.why)});
        return 0;
    }
    lua_remove(L, -2);
    bus.post(L, name);
    return 0;
}

} // namespace

EventBus::EventBus(LuaVm& vm, LogSink sink) : vm_(&vm), sink_(std::move(sink)) {}

namespace {

} // namespace

void EventBus::install() {
    lua_State* const L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kBusKey);

    lua_getglobal(L, "common");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"RegisterEventHandler", busRegisterEventHandler},
             {"UnRegisterEventHandler", busUnRegisterEventHandler},
             {"UnRegisterEvent", busUnRegisterEvent},
             {"RegisterFrameHandler", busRegisterFrameHandler},
             {"HitFrameHandler", busHitFrameHandler},
             {"UnRegisterFrameHandler", busUnRegisterFrameHandler},
             {"DelayedCall", busDelayedCall},
             {"CancelDelayedCall", busCancelDelayedCall},
             {"GetDelayedCalls", busGetDelayedCalls},
             {"GetAbsTimeMs", busGetAbsTimeMs},
             {"SendEvent", busSendEvent<SendKind::OwnKind>},
             {"SendUserModsEvent", busSendEvent<SendKind::UserAddons>}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, 1);

}

EventBus& EventBus::fromLua(lua_State* L) { return busOf(L); }

void EventBus::noteClaimOverflow(const std::string& event, int id,
                                 PersonalEvents::ClaimResult result) {
    if (!sink_)
        return;
    const QString limit = result == PersonalEvents::ClaimResult::OverGlobalLimit
                              ? QStringLiteral("global")
                              : QStringLiteral("Limit: [%1]").arg(PersonalEvents::kMaxPerAddon);
    sink_(LogLine{
        .level = LogLine::Level::Warning,
        .kind = LogLine::Kind::Remark,
        .text = QStringLiteral("Too many personal (binded to objectId) event handlers for pair (%1 : %2) %3")
                    .arg(QString::fromStdString(event)).arg(id).arg(limit)});
}

void EventBus::noteFrameViolation(const char* what) {
    if (sink_)
        sink_(LogLine{.level = LogLine::Level::Warning,
                      .kind = LogLine::Kind::Remark,
                      .text = QStringLiteral("%1 is not allowed inside a frame handler")
                                  .arg(QString::fromUtf8(what))});
}

bool EventBus::deliver(const std::string& name, std::optional<int> response) {
    const QScopedValueRollback scopedResponse(activeResponse_, response);
    const QScopedValueRollback scopedName(activeResponseName_, &name);
    lua_State* const L = vm_->state();
    const int payload = lua_gettop(L); // the caller left the payload table here

    pushRegistryTable(L, kHandlersKey);
    lua_getfield(L, -1, name.c_str());
    if (!lua_istable(L, -1)) {
        lua_pop(L, 3);
        return false;
    }
    const int list = lua_gettop(L);
    const auto count = static_cast<int>(lua_objlen(L, list));
    bool received = false;
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, list, i);
        lua_getfield(L, -1, "filter");
        if (lua_istable(L, -1) && !tablesMatch(L, -1, payload)) {
            lua_pop(L, 2);
            continue;
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "fn");
        lua_pushvalue(L, payload);
        // The event's own name is the subject: an addon reads its profile by
        // event, not by the anonymous closure that happens to answer one.
        received = true;
        const SeamScope seam{*vm_, SiteKind::Event, name};
        if (auto error = callWithHandler(L, 1, name, ErrorLocation::Wherever))
            errors_.push_back(std::move(*error));
        lua_pop(L, 1); // the entry
    }
    lua_pop(L, 3); // list, handlers, payload
    return received;
}

EventBus::RegistryRef::RegistryRef(lua_State* owner, lua_State* from)
    : owner_(owner), ref_(luaL_ref(from, LUA_REGISTRYINDEX)) {}

EventBus::RegistryRef::~RegistryRef() {
    if (ref_ >= 0)
        luaL_unref(owner_, LUA_REGISTRYINDEX, ref_);
}

EventBus::RegistryRef::RegistryRef(RegistryRef&& other) noexcept
    : owner_(other.owner_), ref_(std::exchange(other.ref_, LUA_NOREF)) {}

EventBus::RegistryRef& EventBus::RegistryRef::operator=(RegistryRef&& other) noexcept {
    RegistryRef next(std::move(other));
    std::swap(owner_, next.owner_);
    std::swap(ref_, next.ref_);
    return *this;
}

void EventBus::post(lua_State* from, const std::string& name) {
    RegistryRef payload(vm_->state(), from);
    posted_.push_back({.name = name, .payload = std::move(payload), .response = std::nullopt});
}

void EventBus::postWithResponse(lua_State* from, const std::string& name) {
    lua_State* const owner = vm_->state();
    RegistryRef response(owner, from);
    RegistryRef payload(owner, from);
    posted_.push_back({.name = name, .payload = std::move(payload), .response = std::move(response)});
}

bool EventBus::pushResponse(lua_State* L, const std::string& name) const {
    if (!activeResponse_ || activeResponseName_ == nullptr || *activeResponseName_ != name)
        return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, *activeResponse_);
    return true;
}

MarshalRefusal EventBus::holdFrom(const std::string& name, lua_State* from, int payloadIndex) {
    lua_State* const L = vm_->state();
    // The sender is in its own audience, and for it there is no boundary to
    // cross: the table it sent is already in this state. Handed over as it
    // stands, which is exactly what an addon alone in a run has always got --
    // and marshalling a state into itself is not merely wasteful, it walks a
    // stack while pushing onto it.
    if (lua_topointer(from, LUA_REGISTRYINDEX) == lua_topointer(L, LUA_REGISTRYINDEX)) {
        lua_pushvalue(from, payloadIndex);
        RegistryRef payload(L, from);
        held_.push_back({.name = name, .payload = std::move(payload), .response = std::nullopt});
        return {};
    }
    MarshalRefusal refused = copyEventPayload(from, payloadIndex, L);
    if (refused.ok()) {
        RegistryRef payload(L, L);
        held_.push_back({.name = name, .payload = std::move(payload), .response = std::nullopt});
    }
    // The refusal is REPORTED BY THE CALLER, against the sender: the payload is
    // the sender's, and saying it here would say it once per listener and put
    // the complaint in the transcript of whoever happened to be listening.
    return refused;
}

void EventBus::releaseHeld() {
    if (held_.empty())
        return;
    posted_.insert(posted_.end(), std::make_move_iterator(held_.begin()),
                   std::make_move_iterator(held_.end()));
    held_.clear();
}

// Only what was already waiting at entry goes out, so an event sent from a
// handler waits for the step after -- the same discipline runDueCalls keeps,
// and the reason a pair of addons cannot ping-pong a step into a hang.
void EventBus::deliverPosted() {
    if (posted_.empty())
        return;
    lua_State* const L = vm_->state();
    std::vector<QueuedEvent> due;
    due.swap(posted_);
    for (const auto& [name, payload, response] : due) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, payload.value());
        if (lua_istable(L, -1))
            deliver(name, response ? std::optional{response->value()} : std::nullopt);
        else
            lua_pop(L, 1);
    }
}

void EventBus::fire(const std::string& name) {
    lua_newtable(vm_->state());
    deliver(name);
}

EventBus::Emission EventBus::emissionFor(const std::string& name,
                                         const EventPayload& payload) const {
    return personal_ != nullptr && !personal_->delivers(vm_->state(), name, payload) ? Emission::Unclaimed
                                                                       : Emission::Generated;
}

void EventBus::fire(const std::string& name, const EventPayload& payload) {
    dispatch(name, payload, emissionFor(name, payload), std::nullopt);
}

bool EventBus::dispatch(const std::string& name, const EventPayload& payload, Emission emission,
                        std::optional<std::int64_t> eventTime) {
    // A coarse frame can deliver several combat instants. GetAbsTimeMs and
    // delays scheduled by a handler must see its own instant, not the frame start.
    if (eventTime)
        dispatchMs_ = std::max(dispatchMs_, *eventTime);
    // Stock forms see the combat stream independently of Lua personal event claims.
    if (clientObserver_)
        clientObserver_(name, payload, dispatchMs_);
    if (emission == Emission::Unclaimed) {
        const auto subject = payload.subject();
        AOUI_EXPECTS(subject.has_value() && personal_ != nullptr);
        // Not a gap in the emulator and not an error in the addon -- it is what
        // the game does, and the reason a bar that never updates has no error
        // next to it. Said once per pair, by name, so it reads as a lead.
        if (firstSighting(vm_->state(), QStringLiteral("personal:%1:%2")
                                            .arg(QString::fromStdString(name))
                                            .arg(PersonalEvents::identityOf(*subject))) &&
            sink_) {
            sink_(LogLine{.level = LogLine::Level::Warning,
                          .kind = LogLine::Kind::Remark,
                          .text = QStringLiteral(
                                      "%1 for %2 was not delivered: no personal event claimed "
                                      "for it (common.EnablePersonalEvent)")
                                      .arg(QString::fromStdString(name),
                                           personal_->nameOf(*subject))});
        }
        return false;
    }
    payload.push(vm_->state());
    return deliver(name);
}

void EventBus::callFrameHandler(std::int64_t elapsedMs) {
    lua_State* const L = vm_->state();
    lua_getfield(L, LUA_REGISTRYINDEX, kFrameKey);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_getfield(L, LUA_REGISTRYINDEX, kNeedHitKey);
    lua_getfield(L, LUA_REGISTRYINDEX, kHitKey);
    const bool waiting = lua_toboolean(L, -2) != 0 && lua_toboolean(L, -1) == 0;
    lua_pop(L, 2);
    if (waiting) {
        lua_pop(L, 1);
        return;
    }
    lua_pushboolean(L, 0);
    lua_setfield(L, LUA_REGISTRYINDEX, kHitKey);
    lua_pushboolean(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, kInFrameKey);
    lua_pushnumber(L, static_cast<lua_Number>(elapsedMs));
    lua_pushnumber(L, static_cast<lua_Number>(nowMs_));
    const SeamScope seam{*vm_, SiteKind::FrameHandler, "frame handler"};
    if (auto error = callWithHandler(L, 2, "frame handler", ErrorLocation::Wherever))
        errors_.push_back(std::move(*error));
    lua_pushboolean(L, 0);
    lua_setfield(L, LUA_REGISTRYINDEX, kInFrameKey);
}

void EventBus::runDueCalls() {
    lua_State* const L = vm_->state();
    pushRegistryTable(L, kDelayedKey);
    const int queue = lua_gettop(L);

    // Only what is already due at entry runs, so a callback that schedules
    // another one waits for the next step -- as in the client.
    std::vector<std::pair<std::int64_t, int>> due;
    lua_pushnil(L);
    while (lua_next(L, queue) != 0) {
        if (lua_isnumber(L, -2) != 0 && lua_istable(L, -1)) {
            lua_getfield(L, -1, "due");
            const std::int64_t at = int64FromStack(L, -1);
            lua_pop(L, 1);
            if (at <= nowMs_)
                due.emplace_back(at, intFromStack(L, -2));
        }
        lua_pop(L, 1);
    }
    std::ranges::sort(due);

    for (const auto& [at, ref] : due) {
        lua_rawgeti(L, queue, ref);
        if (!lua_istable(L, -1)) { // cancelled by an earlier callback
            lua_pop(L, 1);
            continue;
        }
        lua_pushnil(L);
        lua_rawseti(L, queue, ref); // a fired ref is free again

        lua_getfield(L, -1, "fn");
        lua_getfield(L, -2, "n");
        const int arguments = intFromStack(L, -1);
        lua_pop(L, 1);
        for (int i = 1; i <= arguments; ++i)
            lua_rawgeti(L, -1 - i, i);
        // One subject for the lot: a delayed callback is a closure with no name
        // the profile could show, and the useful number is how much the queue
        // as a whole costs the frame.
        const SeamScope seam{*vm_, SiteKind::DelayedCall, "DelayedCall"};
        if (auto error = callWithHandler(L, arguments, "DelayedCall", ErrorLocation::Wherever))
            errors_.push_back(std::move(*error));
        lua_pop(L, 1); // the entry
    }
    lua_pop(L, 1);
}

void EventBus::tickSecondTimer(std::int64_t elapsedMs) {
    constexpr std::int64_t kSecond = 1000;
    sinceSecond_ += elapsedMs;
    if (sinceSecond_ < kSecond)
        return;
    const std::int64_t whole = sinceSecond_ / kSecond;
    sinceSecond_ -= whole * kSecond;
    for (std::int64_t i = 0; i < whole; ++i) {
        lua_State* const L = vm_->state();
        lua_newtable(L);
        lua_pushnumber(L, static_cast<lua_Number>(nowMs_));
        lua_setfield(L, -2, "timeMs");
        lua_pushnumber(L, static_cast<lua_Number>(kSecond));
        lua_setfield(L, -2, "elapsedMs");
        deliver("EVENT_SECOND_TIMER");
    }
}

void EventBus::step(std::int64_t elapsedMs) {
    nowMs_ += elapsedMs;
    dispatchMs_ = nowMs_;
    // Before the frame handler: an event an addon sent last step is news from
    // the world, and the frame handler is the addon reacting to a world that
    // has already moved -- the order the fight and the ready check keep too.
    deliverPosted();
    callFrameHandler(elapsedMs);
    runDueCalls();
    tickSecondTimer(elapsedMs);
}

} // namespace aoui::emu
