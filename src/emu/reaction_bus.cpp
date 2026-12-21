#include "emu/reaction_bus.h"

#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

#include <lua.hpp>
#include "base/narrow_number.h"

#include "emu/host_common.h"
#include "emu/lua_vm.h"
#include "emu/profiler.h"
#include "emu/seam.h"
#include "emu/widget_binding.h"
#include "emu/wstring.h"
#include "render/layout.h"

namespace aoui::emu {
namespace {

// Registry slots. Handlers live on the Lua side, so their lifetime is the VM's.
constexpr const char* kBusKey = "aoui.reactionbus"; // the ReactionBus itself
constexpr const char* kHandlersKey = "aoui.reactions"; // reaction name -> array of functions

[[nodiscard]] ReactionBus& busOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kBusKey);
    auto* const bus = static_cast<ReactionBus*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return *bus;
}

void pushHandlerTable(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kHandlersKey);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kHandlersKey);
    }
}

// common.RegisterReactionHandler( reactionFunction, sysReactionName ) -- unlike
// the frame handler, several handlers may share one reaction, and the client
// calls them all.
int busRegisterReactionHandler(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const char* const reaction = luaL_checkstring(L, 2);

    pushHandlerTable(L);
    lua_getfield(L, -1, reaction);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, reaction);
    }
    lua_pushvalue(L, 1);
    lua_rawseti(L, -2, static_cast<int>(lua_objlen(L, -2)) + 1);
    lua_pop(L, 2);
    return 0;
}

// Removes one handler, keeping the order of the rest -- an addon that
// registers A and B and drops A must still see B called next.
int busUnRegisterReactionHandler(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const char* const reaction = luaL_checkstring(L, 2);

    pushHandlerTable(L);
    lua_getfield(L, -1, reaction);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 2);
        return 0;
    }
    const int list = lua_gettop(L);
    const auto count = static_cast<int>(lua_objlen(L, list));
    lua_newtable(L);
    int kept = 0;
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, list, i);
        if (lua_equal(L, -1, 1) != 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_rawseti(L, -2, ++kept);
    }
    lua_setfield(L, list - 1, reaction);
    lua_pop(L, 2);
    return 0;
}

// common.UnRegisterReaction( sysReactionName ) -- deprecated in the client
// ("признана багоопасной"), modelled because addons written before that still
// call it.
int busUnRegisterReaction(lua_State* L) {
    const char* const reaction = luaL_checkstring(L, 1);
    pushHandlerTable(L);
    lua_pushnil(L);
    lua_setfield(L, -2, reaction);
    lua_pop(L, 1);
    return 0;
}

[[nodiscard]] std::optional<float> numberField(lua_State* L, int table, const char* key) {
    lua_getfield(L, table, key);
    std::optional<float> out;
    if (lua_isnumber(L, -1) != 0)
        out = base::saturateToFloat(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return out;
}

[[nodiscard]] QString textField(lua_State* L, int table, const char* key) {
    lua_getfield(L, table, key);
    const auto text = asText(L, lua_gettop(L));
    lua_pop(L, 1);
    return text.value_or(QString());
}

// common.CallTooltip( active, tooltip ) -- the client shows or hides the shared
// tooltip window. Here it records the request: the emulator has no tooltip
// window, but "which tooltip did the addon ask for, and over which rectangle"
// is exactly what an author checks when a tooltip misbehaves.
int busCallTooltip(lua_State* L) {
    const bool active = lua_toboolean(L, 1) != 0;
    TooltipRequest request{.active = active};
    if (active && lua_istable(L, 2)) {
        request.name = textField(L, 2, "name");
        request.description = textField(L, 2, "desc");
        lua_getfield(L, 2, "rect");
        if (lua_istable(L, -1)) {
            const int rect = lua_gettop(L);
            const float x1 = numberField(L, rect, "x1").value_or(0.0F);
            const float y1 = numberField(L, rect, "y1").value_or(0.0F);
            request.rect = render::Rect{.x = x1,
                                        .y = y1,
                                        .w = numberField(L, rect, "x2").value_or(x1) - x1,
                                        .h = numberField(L, rect, "y2").value_or(y1) - y1};
        }
        lua_pop(L, 1);
    }
    busOf(L).setTooltip(std::move(request));
    return 0;
}

} // namespace

ReactionBus::ReactionBus(LuaVm& vm, WidgetBinding& binding, LogSink sink)
    : vm_(&vm), binding_(&binding), sink_(std::move(sink)) {}

void ReactionBus::install() {
    lua_State* const L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kBusKey);

    lua_getglobal(L, "common");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"RegisterReactionHandler", busRegisterReactionHandler},
             {"UnRegisterReactionHandler", busUnRegisterReactionHandler},
             {"UnRegisterReaction", busUnRegisterReaction},
             {"CallTooltip", busCallTooltip}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, 1);
}

bool ReactionBus::hasHandlers(const std::string& name) {
    lua_State* const L = vm_->state();
    pushHandlerTable(L);
    lua_getfield(L, -1, name.c_str());
    const bool any = lua_istable(L, -1) && lua_objlen(L, -1) > 0;
    lua_pop(L, 2);
    return any;
}

void ReactionBus::deliver(const std::string& name, const ReactionParams& params) {
    lua_State* const L = vm_->state();

    pushHandlerTable(L);
    lua_getfield(L, -1, name.c_str());
    if (!lua_istable(L, -1)) {
        lua_pop(L, 2);
        return;
    }
    const int list = lua_gettop(L);

    lua_newtable(L); // the params table, built once and shared by all handlers,
                     // as in the client -- a handler that edits it (advReaction
                     // replaces `widget` with its TWidget) is seen by the next.
    const int payload = lua_gettop(L);
    lua_pushstring(L, name.c_str());
    lua_setfield(L, payload, "name");
    if (params.widget != nullptr) {
        binding_->push(L, *params.widget);
        lua_setfield(L, payload, "widget");
    }
    lua_pushstring(L, params.sender.c_str());
    lua_setfield(L, payload, "sender");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"kbFlags", params.kbFlags}, {"x", params.x}, {"y", params.y},
             {"count", params.count}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, payload, key);
    }
    lua_pushboolean(L, params.active ? 1 : 0);
    lua_setfield(L, payload, "active");

    const auto count = static_cast<int>(lua_objlen(L, list));
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, list, i);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushvalue(L, payload);
        // Charged to the reaction's name, which is what the addon declared in
        // its XDB and the only name a person can look up again.
        const SeamScope seam{*vm_, SiteKind::Reaction, name, params.origin};
        if (auto failed = callWithHandler(L, 1, name, ErrorLocation::Wherever)) {
            errors_.push_back(std::move(*failed));
            if (sink_)
                sink_(LogLine{.level = LogLine::Level::Error,
                              .text = QStringLiteral("reaction %1: %2")
                                          .arg(QString::fromStdString(name),
                                               errors_.back().message)});
        }
    }
    lua_pop(L, 3); // payload, list, handler table
}

} // namespace aoui::emu
