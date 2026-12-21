#include "plugin/plugin_spec.h"

#include <algorithm>
#include <array>
#include <expected>
#include <optional>

#include <QStringList>
#include <lua.hpp>

#include "plugin/lua_push.h"

namespace aoui::plugin {

namespace {

// The fields a spec may carry, so a typo is caught where it was made instead of
// silently defaulting. Qt Creator reads unknown keys and ignores them; this
// list exists because the first thing an author gets wrong is the case of a
// field name, and "Descripton is not a field of a spec" is the message that
// ends that in one read.
constexpr std::array kKnownFields{"Id",       "Name",        "Version",           "Vendor",
                                  "Category", "Description", "DisabledByDefault", "Dependencies",
                                  "setup",    "hooks"};

[[nodiscard]] QString refuse(const QString& folder, const QString& what) {
    return QStringLiteral("%1: %2").arg(folder, what);
}

// One numeric component of a version string, or 0 for anything else.
[[nodiscard]] int componentAt(const QString& version, qsizetype which) {
    const QStringList parts = version.split(u'.');
    if (which >= parts.size())
        return 0;
    bool ok = false;
    const int value = parts.at(which).toInt(&ok);
    return ok ? value : 0;
}

[[nodiscard]] std::expected<Dependency, QString>
readDependency(lua_State* state, int index, const QString& folder, int position) {
    if (lua_type(state, index) != LUA_TTABLE)
        return std::unexpected(
            refuse(folder, QStringLiteral("Dependencies[%1] must be a table").arg(position)));

    Dependency dependency;
    const std::optional<QString> id = fieldString(state, index, "Id");
    if (!id)
        return std::unexpected(
            refuse(folder, QStringLiteral("Dependencies[%1].Id must be a string").arg(position)));
    dependency.id = *id;
    dependency.version = fieldString(state, index, "Version").value_or(QString{});
    dependency.required = fieldBool(state, index, "Required").value_or(true);
    return dependency;
}

} // namespace

bool isValidPluginId(const QString& id) {
    if (id.isEmpty())
        return false;
    return std::ranges::all_of(id, [](QChar ch) {
        return (ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9') || ch == u'_' || ch == u'-';
    });
}

int compareVersions(const QString& a, const QString& b) {
    constexpr qsizetype kComponents = 4; // major.minor.patch.build is as deep as anyone goes
    for (qsizetype at = 0; at < kComponents; ++at) {
        const int left = componentAt(a, at);
        const int right = componentAt(b, at);
        if (left != right)
            return left < right ? -1 : 1;
    }
    return 0;
}

std::expected<PluginSpec, QString> readSpecTable(lua_State* state, int index,
                                                 const QString& folder) {
    const StackKeeper keeper{state};
    const int table = absIndex(state, index);
    if (lua_type(state, table) != LUA_TTABLE)
        return std::unexpected(
            refuse(folder, QStringLiteral("the spec file must return a table, it returned %1")
                               .arg(typeNameAt(state, table))));

    // Unknown keys first: a misspelled field is the likeliest mistake, and
    // finding it before the missing-field message keeps the report about the
    // real cause.
    lua_pushnil(state);
    while (lua_next(state, table) != 0) {
        if (lua_type(state, -2) == LUA_TSTRING) {
            const QString key = toQString(state, -2);
            const bool known = std::ranges::any_of(
                kKnownFields, [&key](const char* name) { return key == QLatin1StringView(name); });
            if (!known) {
                lua_pop(state, 2);
                return std::unexpected(
                    refuse(folder, QStringLiteral("%1 is not a field of a spec").arg(key)));
            }
        }
        lua_pop(state, 1);
    }

    PluginSpec spec;
    spec.id = fieldString(state, table, "Id").value_or(folder);
    if (spec.id != folder)
        return std::unexpected(refuse(
            folder, QStringLiteral("Id is \"%1\" but the folder is \"%2\" -- they must match")
                        .arg(spec.id, folder)));
    if (!isValidPluginId(spec.id))
        return std::unexpected(
            refuse(folder, QStringLiteral("Id must be lowercase letters, digits, '_' or '-'")));

    if (!fieldIs(state, table, "Version", LUA_TSTRING))
        return std::unexpected(refuse(folder, QStringLiteral("Version must be a string")));
    spec.version = *fieldString(state, table, "Version");

    if (!fieldIs(state, table, "setup", LUA_TFUNCTION))
        return std::unexpected(refuse(folder, QStringLiteral("setup must be a function")));

    spec.name = fieldString(state, table, "Name").value_or(spec.id);
    spec.vendor = fieldString(state, table, "Vendor").value_or(QString{});
    spec.category = fieldString(state, table, "Category").value_or(QString{});
    spec.description = fieldString(state, table, "Description").value_or(QString{});
    spec.disabledByDefault = fieldBool(state, table, "DisabledByDefault").value_or(false);

    if (fieldIs(state, table, "Dependencies", LUA_TTABLE)) {
        lua_pushstring(state, "Dependencies");
        lua_rawget(state, table);
        const int list = lua_gettop(state);
        const int count = static_cast<int>(lua_objlen(state, list));
        for (int at = 1; at <= count; ++at) {
            lua_rawgeti(state, list, at);
            const std::expected<Dependency, QString> dependency =
                readDependency(state, lua_gettop(state), folder, at);
            lua_pop(state, 1);
            if (!dependency)
                return std::unexpected(dependency.error());
            spec.dependencies.push_back(*dependency);
        }
        lua_pop(state, 1);
    } else if (!fieldIs(state, table, "Dependencies", LUA_TNIL)) {
        return std::unexpected(refuse(folder, QStringLiteral("Dependencies must be a table")));
    }

    return spec;
}

} // namespace aoui::plugin
