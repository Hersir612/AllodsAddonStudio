#include "plugin/hook_registry.h"

#include <expected>
#include <utility>

#include <lua.hpp>

#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"

namespace aoui::plugin {

namespace {

// A hooks table nested deeper than this is a mistake, not a namespace: the
// deepest real name is two segments ("debugger.breakpointHit"). The limit is
// also what stops a table that contains itself from walking forever.
constexpr int kMaxHookDepth = 4;

} // namespace

void HookRegistry::add(QString name, HookProvider provider) {
    providers_.insert_or_assign(std::move(name), std::move(provider));
}

bool HookRegistry::has(const QString& name) const {
    return providers_.contains(name);
}

QStringList HookRegistry::names() const {
    QStringList all;
    all.reserve(static_cast<qsizetype>(providers_.size()));
    for (const auto& [name, provider] : providers_)
        all.append(name);
    return all; // std::map is ordered, so this comes out sorted already
}

std::expected<int, QString> HookRegistry::connectTable(PluginHost& host, int index) {
    return walk(host, index, QString{}, 0);
}

std::expected<int, QString> HookRegistry::walk(PluginHost& host, int index, const QString& prefix,
                                               int depth) {
    lua_State* const state = host.state();
    const StackKeeper keeper{state};
    const int table = absIndex(state, index);
    if (lua_type(state, table) != LUA_TTABLE)
        return std::unexpected(
            prefix.isEmpty()
                ? QStringLiteral("hooks must be a table")
                : QStringLiteral("hooks.%1 must be a table or a function").arg(prefix));
    if (depth >= kMaxHookDepth)
        return std::unexpected(QStringLiteral("hooks.%1 is nested too deep").arg(prefix));

    int connected = 0;
    lua_pushnil(state);
    while (lua_next(state, table) != 0) {
        if (lua_type(state, -2) != LUA_TSTRING) {
            lua_pop(state, 2);
            return std::unexpected(QStringLiteral("hooks keys must be names"));
        }
        const QString key = toQString(state, -2);
        const QString path = prefix.isEmpty() ? key : prefix + u'.' + key;

        if (lua_type(state, -1) == LUA_TTABLE) {
            const std::expected<int, QString> below = walk(host, -1, path, depth + 1);
            if (!below) {
                lua_pop(state, 2);
                return below;
            }
            connected += *below;
            lua_pop(state, 1);
            continue;
        }
        if (lua_type(state, -1) != LUA_TFUNCTION) {
            const QString found = typeNameAt(state, -1);
            lua_pop(state, 2);
            return std::unexpected(
                QStringLiteral("hooks.%1 must be a function, it is a %2").arg(path, found));
        }
        const auto provider = providers_.find(path);
        if (provider == providers_.end()) {
            lua_pop(state, 2);
            return std::unexpected(QStringLiteral("there is no hook named \"%1\"").arg(path));
        }
        const std::expected<int, QString> ref = host.keepFunction(-1);
        if (!ref) {
            lua_pop(state, 2);
            return std::unexpected(ref.error());
        }
        // The invoker is what the provider connects; it owns nothing but the
        // reference and a pointer to the host, both of which outlive the
        // connection by construction -- the connection dies with the guard,
        // and the guard is a member of the host.
        PluginHost* const owner = &host;
        const int kept = *ref;
        provider->second(
            [owner, kept](const PayloadWriter& payload) {
                static_cast<void>(owner->call(kept, payload)); // reported inside
            },
            host.guard());
        ++connected;
        lua_pop(state, 1);
    }
    return connected;
}

} // namespace aoui::plugin
