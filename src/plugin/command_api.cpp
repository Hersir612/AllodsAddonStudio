#include "plugin/command_api.h"

#include <expected>
#include <optional>

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/host_common.h"
#include "plugin/command_registry.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"

namespace aoui::plugin {

namespace {

// A table nested deeper than this in an argument is not an argument, it is a
// data structure somebody is trying to smuggle through a command that takes
// strings. It is also what stops a table containing itself from converting
// forever.
constexpr int kMaxArgDepth = 6;

// Where the dispatcher finds the registry: light userdata in the registry of
// the state, the same way the emulator's world host reaches itself
// (host_world.cpp).
constexpr const char* kRegistryKey = "aoui.plugin.commands";

[[nodiscard]] CommandRegistry* registryOf(lua_State* state) {
    lua_getfield(state, LUA_REGISTRYINDEX, kRegistryKey);
    auto* const registry = static_cast<CommandRegistry*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return registry;
}

// The command each closure stands for is its first upvalue, as a string.
int dispatch(lua_State* state) {
    CommandRegistry* const registry = registryOf(state);
    if (registry == nullptr) {
        lua_pushnil(state);
        lua_pushliteral(state, "commands are not available here");
        return 2;
    }
    const QString id = toQString(state, lua_upvalueindex(1));

    // The gate answers "may THIS plugin do that". It lives on the host rather
    // than here because grants are the editor's business and this layer is a
    // catalog with a dispatcher; the host is reachable because every state
    // carries a way back to it.
    if (const PluginHost* const host = hostOfState(state); host != nullptr && host->commandGate())
        if (const std::optional<QString> refused = host->commandGate()(id)) {
            lua_pushnil(state);
            pushQString(state, *refused);
            return 2;
        }

    QVariantMap args;
    if (lua_gettop(state) >= 1 && lua_type(state, 1) == LUA_TTABLE) {
        const QVariant table = toVariant(state, 1, 0);
        args = table.toMap();
    } else if (lua_gettop(state) >= 1 && lua_type(state, 1) != LUA_TNIL) {
        lua_pushnil(state);
        lua_pushliteral(state, "a command takes one table of named arguments");
        return 2;
    }

    const std::expected<QVariant, QString> answer = registry->run(id, args);
    if (!answer) {
        lua_pushnil(state);
        pushQString(state, answer.error());
        return 2;
    }
    if (!answer->isValid()) {
        lua_pushboolean(state, 1);
        return 1;
    }
    pushVariant(state, *answer);
    return 1;
}

} // namespace

QVariant toVariant(lua_State* state, int index, int depth) {
    const int at = absIndex(state, index);
    switch (lua_type(state, at)) {
    case LUA_TNIL:
        return {};
    case LUA_TBOOLEAN:
        return lua_toboolean(state, at) != 0;
    case LUA_TNUMBER:
        return lua_tonumber(state, at);
    case LUA_TSTRING:
        return toQString(state, at);
    case LUA_TTABLE:
        break;
    default:
        // A function, a coroutine or a userdata is not data. Answering with
        // nothing (rather than with its address as a number) keeps a command's
        // argument check the only place that words the refusal.
        return {};
    }
    if (depth >= kMaxArgDepth)
        return {};

    // An array (1..n, nothing else) becomes a list; anything else a map. The
    // distinction is the one Lua itself does not make and every reader wants.
    const auto length = static_cast<int>(lua_objlen(state, at));
    bool array = length > 0;
    QVariantMap map;
    QVariantList list;
    const StackKeeper keeper{state};
    lua_pushnil(state);
    while (lua_next(state, at) != 0) {
        if (lua_type(state, -2) == LUA_TNUMBER) {
            const int key = emu::intFromStack(state, -2);
            if (key < 1 || key > length)
                array = false;
        } else if (lua_type(state, -2) == LUA_TSTRING) {
            array = false;
            map.insert(toQString(state, -2), toVariant(state, -1, depth + 1));
        } else {
            array = false;
        }
        lua_pop(state, 1);
    }
    if (!array)
        return map;
    for (int one = 1; one <= length; ++one) {
        lua_rawgeti(state, at, one);
        list.append(toVariant(state, -1, depth + 1));
        lua_pop(state, 1);
    }
    return list;
}

void pushVariant(lua_State* state, const QVariant& value) {
    switch (value.typeId()) {
    case QMetaType::UnknownType:
        lua_pushnil(state);
        return;
    case QMetaType::Bool:
        lua_pushboolean(state, value.toBool() ? 1 : 0);
        return;
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
    case QMetaType::Float:
        lua_pushnumber(state, value.toDouble());
        return;
    case QMetaType::QStringList: {
        const QStringList all = value.toStringList();
        lua_createtable(state, static_cast<int>(all.size()), 0);
        int at = 1;
        for (const QString& one : all) {
            pushQString(state, one);
            lua_rawseti(state, -2, at++);
        }
        return;
    }
    case QMetaType::QVariantList: {
        const QVariantList all = value.toList();
        lua_createtable(state, static_cast<int>(all.size()), 0);
        int at = 1;
        for (const QVariant& one : all) {
            pushVariant(state, one);
            lua_rawseti(state, -2, at++);
        }
        return;
    }
    case QMetaType::QVariantMap: {
        const QVariantMap all = value.toMap();
        lua_createtable(state, 0, static_cast<int>(all.size()));
        for (auto one = all.cbegin(); one != all.cend(); ++one) {
            pushQString(state, one.key());
            pushVariant(state, one.value());
            lua_rawset(state, -3);
        }
        return;
    }
    default:
        break;
    }
    pushQString(state, value.toString());
}

void pushApiTable(lua_State* state, const char* group) {
    lua_getglobal(state, "aoui");
    if (lua_type(state, -1) != LUA_TTABLE) {
        lua_pop(state, 1);
        lua_newtable(state);
        lua_pushvalue(state, -1);
        lua_setglobal(state, "aoui");
    }
    if (group == nullptr)
        return;
    lua_getfield(state, -1, group);
    if (lua_type(state, -1) != LUA_TTABLE) {
        lua_pop(state, 1);
        lua_newtable(state);
        lua_pushvalue(state, -1);
        lua_setfield(state, -3, group);
    }
    lua_remove(state, -2); // the aoui table; the group table stays
}

void installCommandApi(PluginHost& host, CommandRegistry& registry) {
    lua_State* const state = host.state();
    const StackKeeper keeper{state};
    lua_pushlightuserdata(state, &registry);
    lua_setfield(state, LUA_REGISTRYINDEX, kRegistryKey);

    for (const CommandSpec& command : commandCatalog()) {
        const QString id = QString(command.id);
        const qsizetype dot = id.indexOf(u'.');
        if (dot < 0)
            continue; // a command with no group has no path; the catalog has none
        const QByteArray group = id.left(dot).toUtf8();
        const QByteArray verb = id.mid(dot + 1).toUtf8();

        pushApiTable(state, group.constData());
        pushQString(state, id);
        lua_pushcclosure(state, dispatch, 1);
        lua_setfield(state, -2, verb.constData());
        lua_pop(state, 1); // the group table
    }
}

} // namespace aoui::plugin
