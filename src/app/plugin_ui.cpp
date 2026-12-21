// `aoui.ui`: a panel of a plugin's own, and a line it can say without a dialog.
//
// The panel is described as a table and built by PluginDock; everything here is
// the five entry points that reach it. They take ids rather than handles for
// one reason worth stating: a handle is an object that can outlive what it
// points at, and a plugin's panel dies when the plugin is switched off. An id
// that no longer resolves is a refusal; a stale handle is a crash.

#include <expected>
#include <memory>
#include <utility>

#include <QString>
#include <QVariant>
#include <lua.hpp>

#include "app/MainWindow.h"
#include "app/PluginDock.h"
#include "app/PluginService.h"
#include "app/plugin_bridge.h"
#include "plugin/command_api.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_spec.h"

namespace aoui::app {

namespace {

using plugin::absIndex;
using plugin::pushQString;
using plugin::StackKeeper;
using plugin::toQString;

constexpr const char* kServiceKey = "aoui.plugin.service";

[[nodiscard]] PluginService* serviceOf(lua_State* state) {
    lua_getfield(state, LUA_REGISTRYINDEX, kServiceKey);
    auto* const service = static_cast<PluginService*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return service;
}

int refuse(lua_State* state, const QString& why) {
    lua_pushnil(state);
    pushQString(state, why);
    return 2;
}

int uiDock(lua_State* state) {
    PluginService* const service = serviceOf(state);
    plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return refuse(state, QStringLiteral("no editor here"));
    const QString id = toQString(state, 1);
    if (id.isEmpty())
        return refuse(state, QStringLiteral("a panel needs an id"));
    if (lua_type(state, 2) != LUA_TTABLE)
        return refuse(state, QStringLiteral("a panel needs a table describing it"));
    const int spec = absIndex(state, 2);

    // Owned here until the window takes it: a panel that failed to build, or
    // that the window refused, is freed on the way out.
    auto panel = std::make_unique<PluginDock>(*host);
    {
        const StackKeeper keeper{state};
        lua_pushstring(state, "layout");
        lua_rawget(state, spec);
        if (const std::expected<void, QString> built = panel->build(state, lua_gettop(state));
            !built)
            return refuse(state, built.error());
    }
    const std::expected<PluginDock*, QString> added =
        service->addDock(host->spec(), id,
                         plugin::fieldString(state, spec, "title").value_or(QString{}), panel.get());
    if (!added)
        return refuse(state, added.error());
    static_cast<void>(panel.release()); // the dock widget is its Qt parent now
    lua_pushboolean(state, 1);
    return 1;
}

int uiSet(lua_State* state) {
    const PluginService* const service = serviceOf(state);
    const plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return refuse(state, QStringLiteral("no editor here"));
    PluginDock* const panel = service->dockOf(host->spec().id, toQString(state, 1));
    if (panel == nullptr)
        return refuse(state, QStringLiteral("no panel called \"%1\"").arg(toQString(state, 1)));
    if (lua_type(state, 3) != LUA_TTABLE)
        return refuse(state, QStringLiteral("what to change must be a table"));
    if (const std::expected<void, QString> done =
            panel->apply(toQString(state, 2), state, absIndex(state, 3));
        !done)
        return refuse(state, done.error());
    lua_pushboolean(state, 1);
    return 1;
}

int uiGet(lua_State* state) {
    const PluginService* const service = serviceOf(state);
    const plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return refuse(state, QStringLiteral("no editor here"));
    const PluginDock* const panel = service->dockOf(host->spec().id, toQString(state, 1));
    if (panel == nullptr)
        return refuse(state, QStringLiteral("no panel called \"%1\"").arg(toQString(state, 1)));
    plugin::pushVariant(state, panel->valueOf(toQString(state, 2)));
    return 1;
}

int uiShow(lua_State* state) {
    PluginService* const service = serviceOf(state);
    const plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return 0;
    service->showDock(host->spec().id, toQString(state, 1), DockRequest::Show);
    return 0;
}

int uiHide(lua_State* state) {
    PluginService* const service = serviceOf(state);
    const plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return 0;
    service->showDock(host->spec().id, toQString(state, 1), DockRequest::Hide);
    return 0;
}

int uiTell(lua_State* state) {
    PluginService* const service = serviceOf(state);
    const plugin::PluginHost* const host = plugin::hostOfState(state);
    if (service == nullptr || host == nullptr)
        return 0;
    const QString text = toQString(state, 1);
    if (text.isEmpty())
        return 0;
    // Keyed by plugin and by the text itself, so "don't show again" is about
    // THIS message rather than about the plugin, and a plugin repeating itself
    // in a loop cannot stack a hundred strips.
    service->window().tellFromPlugin(
        QStringLiteral("plugin-said-%1-%2").arg(host->spec().id, QString::number(qHash(text), 16)),
        QStringLiteral("%1: %2").arg(host->spec().name, text));
    return 0;
}

} // namespace

void installPluginUi(plugin::PluginHost& host) {
    lua_State* const state = host.state();
    const StackKeeper keeper{state};
    plugin::pushApiTable(state, "ui");
    for (const auto& [name, function] : {std::pair<const char*, lua_CFunction>{"dock", uiDock},
                                         {"set", uiSet},
                                         {"get", uiGet},
                                         {"show", uiShow},
                                         {"hide", uiHide},
                                         {"tell", uiTell}}) {
        lua_pushcfunction(state, function);
        lua_setfield(state, -2, name);
    }
}

} // namespace aoui::app
