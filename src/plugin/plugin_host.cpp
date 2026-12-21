#include "plugin/plugin_host.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <lua.hpp>

#include "emu/lua_vm.h"
#include "io/lua_text.h"
#include "plugin/hook_registry.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_spec.h"

namespace aoui::plugin {

namespace {

// Where this state keeps the table the plugin's file returned. One key per
// state, and every plugin has a state of its own, so it needs no plugin name in
// it.
constexpr const char* kSpecKey = "aoui.plugin.spec";

// Plugin code calling back into plugin code deeper than this is a loop, not a
// design: the honest chains are two deep (an action's handler fires a hook).
constexpr int kMaxCallDepth = 8;

// Where `require` remembers what it has already loaded, so a module required
// from two files is one module.
constexpr const char* kModulesKey = "aoui.plugin.modules";

// Where the state keeps a way back to its host.
constexpr const char* kHostKey = "aoui.plugin.host";

// Whether `name` is a module name and not a path.
//
// `require` here searches exactly one folder -- the plugin's own -- so the
// question is not "where does this resolve to" but "is this trying to leave".
// Refusing the characters that could is simpler than resolving and comparing,
// and it cannot be fooled by a symlink: a name with no separator in it names a
// file in one directory, and a name that would need one is refused before any
// file is touched. Dots are the module separator Lua has always used and are
// translated to '/', so `require "ui.rows"` reads `<dir>/ui/rows.lua`.
[[nodiscard]] bool isPlainModuleName(QStringView name) {
    if (name.isEmpty() || name.startsWith(u'.') || name.endsWith(u'.') ||
        name.contains(QStringLiteral("..")))
        return false;
    return std::ranges::all_of(name, [](QChar ch) {
        return ch.isLetterOrNumber() || ch == u'_' || ch == u'-' || ch == u'.';
    });
}

// The plugin's own `require`: the folder is its first upvalue.
int requireFromPluginFolder(lua_State* state) {
    const QString name = QString::fromUtf8(luaL_checkstring(state, 1));
    if (!isPlainModuleName(name))
        return luaL_error(state,
                          "require: \"%s\" is not a module name -- a plugin may only require "
                          "files inside its own folder",
                          name.toUtf8().constData());

    lua_getfield(state, LUA_REGISTRYINDEX, kModulesKey);
    if (lua_type(state, -1) != LUA_TTABLE) {
        lua_pop(state, 1);
        lua_newtable(state);
        lua_pushvalue(state, -1);
        lua_setfield(state, LUA_REGISTRYINDEX, kModulesKey);
    }
    const int modules = lua_gettop(state);
    lua_pushvalue(state, 1);
    lua_rawget(state, modules);
    if (lua_type(state, -1) != LUA_TNIL)
        return 1; // already loaded; the cached value is on top
    lua_pop(state, 1);

    const QString folder = toQString(state, lua_upvalueindex(1));
    QString relative = name;
    relative.replace(u'.', u'/');
    const QString file = folder + u'/' + relative + QStringLiteral(".lua");
    const io::LuaText text = io::readLuaText(std::filesystem::path(file.toStdString()));
    if (!text.ok)
        return luaL_error(state, "require: no %s", file.toUtf8().constData());

    const QByteArray source = text.text.toUtf8();
    const QByteArray chunk = (u'@' + file).toUtf8();
    if (luaL_loadbuffer(state, source.constData(), static_cast<std::size_t>(source.size()),
                        chunk.constData()) != 0)
        return lua_error(state);
    lua_call(state, 0, 1);
    // A module that returns nothing still counts as loaded, exactly as Lua's
    // own require has always had it: `true` stands in, so requiring it twice
    // does not run it twice.
    if (lua_type(state, -1) == LUA_TNIL) {
        lua_pop(state, 1);
        lua_pushboolean(state, 1);
    }
    lua_pushvalue(state, 1);
    lua_pushvalue(state, -2);
    lua_rawset(state, modules);
    return 1;
}

} // namespace

PluginHost* hostOfState(lua_State* state) {
    lua_getfield(state, LUA_REGISTRYINDEX, kHostKey);
    auto* const host = static_cast<PluginHost*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return host;
}

PluginHost::PluginHost(PluginSpec spec, Limits limits) : spec_(std::move(spec)), limits_(limits) {}

PluginHost::~PluginHost() = default;

std::expected<std::unique_ptr<PluginHost>, QString> PluginHost::create(PluginSpec spec,
                                                                       Limits limits) {
    std::unique_ptr<PluginHost> host{new PluginHost(std::move(spec), limits)};
    // GlobalGuard::Off: declaring every global before use is a rule of the
    // GAME's Lua, kept faithfully for addons. A plugin is the editor's own
    // script and answers to the editor's rules, and this is not one of them.
    auto vm = emu::LuaVm::create(emu::GlobalGuard::Off, emu::Sandbox::Editor);
    if (!vm)
        return std::unexpected(vm.error());
    host->vm_ = std::move(*vm);

    lua_State* const state = host->vm_->state();
    lua_pushlightuserdata(state, host.get());
    lua_setfield(state, LUA_REGISTRYINDEX, kHostKey);
    pushQString(state, host->spec_.dir);
    lua_pushcclosure(state, requireFromPluginFolder, 1);
    lua_setglobal(state, "require");
    return host;
}

void PluginHost::armWatchdog() {
    const auto deadline = std::chrono::steady_clock::now() + limits_.deadline;
    vm_->setWatchdog(
        emu::Watchdog{.instructionBudget = limits_.instructionBudget, .shouldAbort = [deadline] {
                          return std::chrono::steady_clock::now() >= deadline;
                      }});
}

void PluginHost::countStrike(const emu::ScriptError& failed) {
    ++strikes_;
    if (strikes_ < limits_.strikesBeforeDisable)
        return;
    disabled_ = true;
    disabledBecause_ = failed.message;
}

std::expected<int, QString> PluginHost::keepFunction(int index) {
    lua_State* const state = vm_->state();
    const int at = absIndex(state, index);
    if (lua_type(state, at) != LUA_TFUNCTION)
        return std::unexpected(QStringLiteral("expected a function"));
    lua_pushvalue(state, at);
    const int ref = luaL_ref(state, LUA_REGISTRYINDEX); // pops the copy
    if (ref == LUA_REFNIL || ref == LUA_NOREF)
        return std::unexpected(QStringLiteral("cannot keep the function"));
    return ref;
}

std::expected<void, emu::ScriptError> PluginHost::call(int ref) {
    return call(ref, PayloadWriter{});
}

std::expected<void, emu::ScriptError> PluginHost::call(int ref, const PayloadWriter& payload) {
    const std::string chunk = spec_.file.toStdString();
    if (disabled_)
        return std::unexpected(emu::ScriptError{
            .chunk = chunk,
            .line = 0,
            .message = QStringLiteral("plugin is switched off: %1").arg(disabledBecause_),
            .traceback = {}});

    lua_State* const state = vm_->state();
    if (depth_ >= kMaxCallDepth)
        return std::unexpected(emu::ScriptError{
            .chunk = chunk,
            .line = 0,
            .message = QStringLiteral("plugin calls nested %1 deep").arg(kMaxCallDepth),
            .traceback = {}});

    const int base = lua_gettop(state);
    lua_rawgeti(state, LUA_REGISTRYINDEX, ref);
    if (lua_type(state, -1) != LUA_TFUNCTION) {
        lua_settop(state, base);
        return std::unexpected(emu::ScriptError{.chunk = chunk,
                                                .line = 0,
                                                .message = QStringLiteral("no such callback"),
                                                .traceback = {}});
    }
    int arguments = 0;
    if (payload)
        arguments = payload(state);

    if (depth_ == 0)
        armWatchdog();
    ++depth_;
    // Wherever, not OwnChunk: a plugin split across files raises where it
    // raised, and the file the author wants opened is that one -- the same
    // reading a handler gets in the emulator.
    std::optional<emu::ScriptError> failed =
        emu::callWithHandler(state, arguments, chunk, emu::ErrorLocation::Wherever);
    --depth_;
    lua_settop(state, base);
    if (!failed)
        return {};
    countStrike(*failed);
    if (errors_)
        errors_(spec_, *failed);
    return std::unexpected(std::move(*failed));
}

std::expected<void, emu::ScriptError> PluginHost::start(HookRegistry& hooks) {
    const std::string chunk = spec_.file.toStdString();
    const io::LuaText text = io::readLuaText(std::filesystem::path(spec_.file.toStdString()));
    if (!text.ok)
        return std::unexpected(
            emu::ScriptError{.chunk = chunk,
                             .line = 0,
                             .message = QStringLiteral("cannot read %1").arg(spec_.file),
                             .traceback = {}});

    const QByteArray source = text.text.toUtf8();
    // ModuleEnv::Globals: this state belongs to this plugin, so its file runs
    // in _G like any script. It is read a second time here on purpose -- the
    // scan read it in a state with no editor API at all, which is what makes
    // "the spec file must only return a table" enforceable rather than asked
    // for politely.
    if (auto ran = vm_->installRegistryModule(
            kSpecKey,
            std::span<const char>(source.constData(), static_cast<std::size_t>(source.size())),
            chunk, emu::ModuleEnv::Globals);
        !ran)
        return ran;

    lua_State* const state = vm_->state();
    const int base = lua_gettop(state);
    lua_getfield(state, LUA_REGISTRYINDEX, kSpecKey);
    const int table = lua_gettop(state);
    if (lua_type(state, table) != LUA_TTABLE) {
        lua_settop(state, base);
        return std::unexpected(
            emu::ScriptError{.chunk = chunk,
                             .line = 0,
                             .message = QStringLiteral("the spec file must return a table"),
                             .traceback = {}});
    }

    if (fieldIs(state, table, "hooks", LUA_TTABLE)) {
        lua_pushstring(state, "hooks");
        lua_rawget(state, table);
        const std::expected<int, QString> connected = hooks.connectTable(*this, lua_gettop(state));
        lua_pop(state, 1);
        if (!connected) {
            lua_settop(state, base);
            return std::unexpected(emu::ScriptError{
                .chunk = chunk, .line = 0, .message = connected.error(), .traceback = {}});
        }
    } else if (!fieldIs(state, table, "hooks", LUA_TNIL)) {
        lua_settop(state, base);
        return std::unexpected(emu::ScriptError{.chunk = chunk,
                                                .line = 0,
                                                .message = QStringLiteral("hooks must be a table"),
                                                .traceback = {}});
    }

    lua_pushstring(state, "setup");
    lua_rawget(state, table);
    const std::expected<int, QString> setup = keepFunction(-1);
    lua_settop(state, base);
    if (!setup)
        return std::unexpected(emu::ScriptError{.chunk = chunk,
                                                .line = 0,
                                                .message = QStringLiteral("setup must be a "
                                                                          "function"),
                                                .traceback = {}});
    return call(*setup);
}

} // namespace aoui::plugin
