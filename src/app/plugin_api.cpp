// What a plugin may SAY: a log line, a row in Problems, a menu item, a file in
// its own folder, a setting of its own.
//
// Everything here is a C closure in the plugin's own state. Two things make
// that safe rather than merely small: the state carries a way back to its host
// (PluginHost::hostOfState) and the registry carries a way back to this
// service, so a binding always knows WHICH plugin is calling and can ask
// whether that plugin may. And nothing here raises: a refusal is `nil, "why"`,
// the Lua convention, because a plugin that is told no did not make a mistake.

#include <cstddef>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <lua.hpp>

#include "app/AddonDocument.h"
#include "app/PluginService.h"
#include "app/issue.h"
#include "app/output_filter.h"
#include "app/plugin_bridge.h"
#include "base/fs_util.h"
#include "emu/host_common.h"
#include "emu/lua_vm.h"
#include "io/lua_text.h"
#include "io/project.h"
#include "plugin/capability.h"
#include "plugin/command_api.h"
#include "plugin/command_registry.h"
#include "plugin/lua_push.h"
#include "plugin/macro.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_spec.h"

namespace aoui::app {

namespace {

using plugin::absIndex;
using plugin::pushQString;
using plugin::StackKeeper;
using plugin::toQString;

static_assert(kNoCallback == LUA_NOREF,
              "the header's stand-in for LUA_NOREF must be the real thing");

// Where a binding finds the service. Light userdata in the state's registry,
// the same pattern the emulator's world host uses for itself.
constexpr const char* kServiceKey = "aoui.plugin.service";

[[nodiscard]] PluginService* serviceOf(lua_State* state) {
    lua_getfield(state, LUA_REGISTRYINDEX, kServiceKey);
    auto* const service = static_cast<PluginService*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return service;
}

// Both halves of "who is calling", in one step: every binding wants them
// together and neither is useful without the other.
struct Caller {
    PluginService* service = nullptr;
    plugin::PluginHost* host = nullptr;

    [[nodiscard]] bool ok() const noexcept { return service != nullptr && host != nullptr; }
};

[[nodiscard]] Caller callerOf(lua_State* state) {
    return {.service = serviceOf(state), .host = plugin::hostOfState(state)};
}

int refuse(lua_State* state, const QString& why) {
    lua_pushnil(state);
    pushQString(state, why);
    return 2;
}

// The plugin's own data folder, made on first use. Separate from the plugin's
// folder so that what a plugin WRITES is never mixed up with what it IS -- an
// author copying their plugin somewhere else takes the code and leaves the
// cache behind.
[[nodiscard]] QString dataDirOf(const plugin::PluginSpec& spec) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        return {};
    const QDir dir(base + QStringLiteral("/plugin-data/") + spec.id);
    if (!dir.exists())
        static_cast<void>(dir.mkpath(QStringLiteral(".")));
    return dir.absolutePath();
}

// Whether `path` lies inside `folder`, decided on the CANONICAL forms of both.
// A canonical path has followed every symlink, so a link inside the plugin's
// folder pointing at /etc cannot make /etc look like it is inside.
[[nodiscard]] bool inside(const QString& folder, const QString& path) {
    if (folder.isEmpty())
        return false;
    const QString root = QFileInfo(folder).canonicalFilePath();
    if (root.isEmpty())
        return false;
    return path == root || path.startsWith(root + u'/');
}

// The canonical form of `path`, for a file that may not exist yet: a file is
// canonicalized through its PARENT, which does exist whenever writing it could
// succeed.
[[nodiscard]] QString canonicalOf(const QString& path) {
    const QFileInfo about(path);
    if (const QString exact = about.canonicalFilePath(); !exact.isEmpty())
        return exact;
    const QString parent = QFileInfo(about.absolutePath()).canonicalFilePath();
    if (parent.isEmpty())
        return {};
    return parent + u'/' + about.fileName();
}

// Resolves what a plugin asked for, and says no when it is out of bounds.
// Relative paths are taken against the plugin's own folder, which is what an
// author means by "my file".
[[nodiscard]] std::expected<QString, QString>
resolveFor(PluginService& service, const plugin::PluginHost& host, const QString& asked) {
    const plugin::PluginSpec& spec = host.spec();
    const QString absolute =
        QDir::isAbsolutePath(asked) ? asked : QDir(spec.dir).absoluteFilePath(asked);
    QString path = canonicalOf(absolute);
    if (path.isEmpty())
        return std::unexpected(QStringLiteral("no such folder: %1").arg(asked));

    if (inside(spec.dir, path) || inside(dataDirOf(spec), path))
        return path;
    // The open addon is reachable too: a plugin that may change the addon
    // through the document API is not made safer by being unable to read the
    // files it is changing.
    if (service.document().isOpen() && service.document().project() != nullptr &&
        inside(io::toQString(service.document().project()->location()), path))
        return path;
    if (service.allowed(spec, plugin::Capability::FilesOutsideOwn))
        return path;
    return std::unexpected(QStringLiteral("\"%1\" is outside this plugin's folder -- allow it in "
                                          "Settings ▸ Plugins to reach it")
                               .arg(asked));
}

// --- the bindings ------------------------------------------------------------

int apiLog(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return 0;
    const QString text = toQString(state, 1);
    const QString level = lua_type(state, 2) == LUA_TSTRING ? toQString(state, 2) : QString{};
    output::Level how = output::Level::Info;
    if (level == u"warning")
        how = output::Level::Warning;
    else if (level == u"error")
        how = output::Level::Error;
    caller.service->say(caller.host->spec(), text, how);
    return 0;
}

int apiProblemsSet(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    std::vector<validate::Issue> rows;
    if (lua_type(state, 1) == LUA_TTABLE) {
        const int table = absIndex(state, 1);
        const auto count = static_cast<int>(lua_objlen(state, table));
        for (int at = 1; at <= count; ++at) {
            const StackKeeper keeper{state};
            lua_rawgeti(state, table, at);
            if (lua_type(state, -1) != LUA_TTABLE)
                continue;
            const int row = lua_gettop(state);
            const QString severity =
                plugin::fieldString(state, row, "severity").value_or(QStringLiteral("info"));
            validate::Issue issue{
                .severity = severity == u"error"     ? validate::Issue::Severity::Error
                            : severity == u"warning" ? validate::Issue::Severity::Warning
                                                     : validate::Issue::Severity::Info,
                .category =
                    plugin::fieldString(state, row, "category").value_or(caller.host->spec().name),
                .message = plugin::fieldString(state, row, "message").value_or(QString{}),
                .target = plugin::fieldString(state, row, "target").value_or(QString{}),
                .line = 0};
            lua_pushstring(state, "line");
            lua_rawget(state, row);
            if (lua_type(state, -1) == LUA_TNUMBER)
                issue.line = emu::intFromStack(state, -1);
            lua_pop(state, 1);
            if (!issue.message.isEmpty())
                rows.push_back(std::move(issue));
        }
    }
    caller.service->setPluginIssues(caller.host->spec().id, rows);
    lua_pushboolean(state, 1);
    return 1;
}

int apiProblemsClear(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return 0;
    caller.service->setPluginIssues(caller.host->spec().id, {});
    return 0;
}

int apiActionCreate(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const QString id = toQString(state, 1);
    if (id.isEmpty())
        return refuse(state, QStringLiteral("an action needs an id"));
    if (lua_type(state, 2) != LUA_TTABLE)
        return refuse(state, QStringLiteral("an action needs a table of options"));
    const int options = absIndex(state, 2);

    PluginAction action;
    action.pluginId = caller.host->spec().id;
    action.id = id;
    action.title = plugin::fieldString(state, options, "title").value_or(id);
    action.shortcut = plugin::fieldString(state, options, "shortcut").value_or(QString{});
    action.checkable = plugin::fieldBool(state, options, "checkable").value_or(false);
    action.checked = plugin::fieldBool(state, options, "checked").value_or(false);

    lua_pushstring(state, "onTrigger");
    lua_rawget(state, options);
    if (lua_type(state, -1) == LUA_TFUNCTION) {
        const std::expected<int, QString> kept = caller.host->keepFunction(-1);
        if (!kept) {
            lua_pop(state, 1);
            return refuse(state, kept.error());
        }
        action.onTrigger = *kept;
    }
    lua_pop(state, 1);
    if (action.onTrigger == kNoCallback)
        return refuse(state, QStringLiteral("an action needs an onTrigger function"));

    caller.service->addAction(std::move(action));
    lua_pushboolean(state, 1);
    return 1;
}

int apiFsRead(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const std::expected<QString, QString> path =
        resolveFor(*caller.service, *caller.host, toQString(state, 1));
    if (!path)
        return refuse(state, path.error());
    // Through readLuaText even for a .txt: it is the editor's one reader of
    // addon text, and it is the one that knows a cp1251 file when it sees one.
    const io::LuaText text = io::readLuaText(std::filesystem::path(path->toStdString()));
    if (!text.ok)
        return refuse(state, QStringLiteral("cannot read %1").arg(*path));
    pushQString(state, text.text);
    return 1;
}

int apiFsWrite(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const std::expected<QString, QString> path =
        resolveFor(*caller.service, *caller.host, toQString(state, 1));
    if (!path)
        return refuse(state, path.error());
    QSaveFile file(*path);
    if (!file.open(QIODevice::WriteOnly))
        return refuse(state, QStringLiteral("cannot write %1").arg(*path));
    static_cast<void>(file.write(toQString(state, 2).toUtf8()));
    if (!file.commit())
        return refuse(state, QStringLiteral("cannot write %1").arg(*path));
    lua_pushboolean(state, 1);
    return 1;
}

int apiFsList(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const std::expected<QString, QString> path =
        resolveFor(*caller.service, *caller.host, toQString(state, 1));
    if (!path)
        return refuse(state, path.error());
    const QDir dir(*path);
    if (!dir.exists())
        return refuse(state, QStringLiteral("no such folder: %1").arg(*path));
    plugin::pushVariant(state, QVariant{dir.entryList(
                                   QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)});
    return 1;
}

int apiFsExists(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const std::expected<QString, QString> path =
        resolveFor(*caller.service, *caller.host, toQString(state, 1));
    lua_pushboolean(state, path.has_value() && QFileInfo::exists(*path) ? 1 : 0);
    return 1;
}

// A plugin's settings live under its own key, so one plugin cannot read or
// clobber another's -- or anything else in the editor's config file.
[[nodiscard]] QString settingKey(const plugin::PluginSpec& spec, const QString& leaf) {
    return QString(PluginService::kPluginPrefix) + spec.id + QStringLiteral("/own/") + leaf;
}

int apiSettingsGet(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return 0;
    const QString key = toQString(state, 1);
    if (key.isEmpty() || key.contains(u'/'))
        return refuse(state, QStringLiteral("a settings key is one name, without '/'"));
    const QSettings settings;
    const QVariant stored = settings.value(settingKey(caller.host->spec(), key));
    if (!stored.isValid()) {
        lua_pushvalue(state, 2); // the caller's default, or nil
        return 1;
    }
    plugin::pushVariant(state, stored);
    return 1;
}

int apiSettingsSet(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return 0;
    const QString key = toQString(state, 1);
    if (key.isEmpty() || key.contains(u'/'))
        return refuse(state, QStringLiteral("a settings key is one name, without '/'"));
    QSettings settings;
    settings.setValue(settingKey(caller.host->spec(), key), plugin::toVariant(state, 2, 0));
    lua_pushboolean(state, 1);
    return 1;
}

// --- macros ------------------------------------------------------------------
//
// A macro crosses the border as the same JSON shape it is stored in, so a
// plugin can hand back what `stop()` gave it, or read a file the menu wrote,
// with nothing in between that could disagree about the two.

int apiMacroRecord(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    caller.service->startRecording(lua_type(state, 1) == LUA_TSTRING ? toQString(state, 1)
                                                                     : caller.host->spec().name);
    lua_pushboolean(state, 1);
    return 1;
}

int apiMacroStop(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    if (!caller.service->recording())
        return refuse(state, QStringLiteral("nothing is being recorded"));
    plugin::pushVariant(
        state, QVariant{plugin::macroToJson(caller.service->stopRecording()).toVariantMap()});
    return 1;
}

int apiMacroPlay(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    if (lua_type(state, 1) != LUA_TTABLE)
        return refuse(state, QStringLiteral("a macro is a table"));
    const std::expected<plugin::Macro, QString> macro =
        plugin::macroFromJson(QJsonObject::fromVariantMap(plugin::toVariant(state, 1, 0).toMap()));
    if (!macro)
        return refuse(state, macro.error());
    if (const std::expected<void, QString> done = caller.service->play(*macro); !done)
        return refuse(state, done.error());
    lua_pushboolean(state, 1);
    return 1;
}

int apiMacroList(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const QDir dir(PluginService::macroDir());
    plugin::pushVariant(
        state, QVariant{dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)});
    return 1;
}

int apiMacroOpen(lua_State* state) {
    const Caller caller = callerOf(state);
    if (!caller.ok())
        return refuse(state, QStringLiteral("no editor here"));
    const QString name = toQString(state, 1);
    if (name.isEmpty() || name.contains(u'/') || name.contains(u'\\'))
        return refuse(state, QStringLiteral("a macro is named by its file, without a path"));
    const std::expected<plugin::Macro, QString> macro =
        caller.service->readMacro(QDir(PluginService::macroDir()).absoluteFilePath(name));
    if (!macro)
        return refuse(state, macro.error());
    plugin::pushVariant(state, QVariant{plugin::macroToJson(*macro).toVariantMap()});
    return 1;
}

void installTable(lua_State* state, const char* group,
                  std::initializer_list<std::pair<const char*, lua_CFunction>> functions) {
    plugin::pushApiTable(state, group);
    for (const auto& [name, function] : functions) {
        lua_pushcfunction(state, function);
        lua_setfield(state, -2, name);
    }
    lua_pop(state, 1);
}

} // namespace

void installEditorApi(PluginService& service, plugin::PluginHost& host) {
    lua_State* const state = host.state();
    const StackKeeper keeper{state};

    lua_pushlightuserdata(state, &service);
    lua_setfield(state, LUA_REGISTRYINDEX, kServiceKey);

    // A command that changes the addon is refused unless this plugin has the
    // grant. The check lives here, on the way in, rather than inside each
    // handler: a handler is shared with the menus and the agent, and each of
    // those answers to a different door.
    const plugin::PluginSpec spec = host.spec();
    host.setCommandGate([&service, spec](QStringView id) -> std::optional<QString> {
        const plugin::CommandSpec* const command = plugin::findCommand(id);
        if (command == nullptr || command->effect != plugin::Effect::Document)
            return std::nullopt;
        if (service.allowed(spec, plugin::Capability::DocumentWrite))
            return std::nullopt;
        return QStringLiteral("\"%1\" changes the addon, and this plugin may not -- allow it "
                              "in Settings ▸ Plugins")
            .arg(id.toString());
    });

    plugin::pushApiTable(state, nullptr);
    pushQString(state, QCoreApplication::applicationVersion());
    lua_setfield(state, -2, "version");
    lua_pushcfunction(state, apiLog);
    lua_setfield(state, -2, "log");
    // `print` is the editor's, not LuaJIT's: a plugin's print belongs in the
    // Output dock beside everything else the editor says, not on the terminal
    // of whoever launched it.
    lua_pushcfunction(state, apiLog);
    lua_setglobal(state, "print");
    lua_pop(state, 1);

    plugin::pushApiTable(state, "plugin");
    pushQString(state, spec.id);
    lua_setfield(state, -2, "id");
    pushQString(state, spec.name);
    lua_setfield(state, -2, "name");
    pushQString(state, spec.version);
    lua_setfield(state, -2, "version");
    pushQString(state, spec.dir);
    lua_setfield(state, -2, "dir");
    pushQString(state, dataDirOf(spec));
    lua_setfield(state, -2, "dataDir");
    lua_pop(state, 1);

    installTable(state, "problems", {{"set", apiProblemsSet}, {"clear", apiProblemsClear}});
    installTable(state, "action", {{"create", apiActionCreate}});
    installTable(
        state, "fs",
        {{"read", apiFsRead}, {"write", apiFsWrite}, {"list", apiFsList}, {"exists", apiFsExists}});
    installTable(state, "settings", {{"get", apiSettingsGet}, {"set", apiSettingsSet}});
    // The coroutine helper, installed the way inspect.lua is: into the state's
    // registry and then onto the api table, so a plugin reaches it as
    // `aoui.async` without it ever entering _G.
    {
        QFile source(QStringLiteral(":/plugins/async.lua"));
        if (source.open(QIODevice::ReadOnly)) {
            const QByteArray text = source.readAll();
            if (host.vm()
                    .installRegistryModule(
                        "aoui.async",
                        std::span<const char>(text.constData(),
                                              static_cast<std::size_t>(text.size())),
                        "async.lua", emu::ModuleEnv::Globals)
                    .has_value()) {
                plugin::pushApiTable(state, nullptr);
                lua_getfield(state, LUA_REGISTRYINDEX, "aoui.async");
                lua_setfield(state, -2, "async");
                lua_pop(state, 1);
            }
        }
    }

    installTable(state, "macro",
                 {{"record", apiMacroRecord},
                  {"stop", apiMacroStop},
                  {"play", apiMacroPlay},
                  {"list", apiMacroList},
                  {"open", apiMacroOpen}});
    installPluginUi(host);
}

} // namespace aoui::app
