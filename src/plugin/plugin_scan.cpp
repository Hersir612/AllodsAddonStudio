#include "plugin/plugin_scan.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <iterator>
#include <map>
#include <span>
#include <utility>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <lua.hpp>

#include "emu/lua_vm.h"
#include "io/lua_text.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_spec.h"

namespace aoui::plugin {

namespace {

constexpr const char* kSpecKey = "aoui.plugin.spec";

// Reads one folder's spec in a state of its own. The state dies with this
// function: nothing a spec file left behind can reach the plugin's real state.
[[nodiscard]] std::expected<PluginSpec, QString> readSpecFile(const QDir& folder) {
    const QString name = folder.dirName();
    const QString file = folder.absoluteFilePath(name + QStringLiteral(".lua"));
    if (!QFileInfo::exists(file))
        return std::unexpected(
            QStringLiteral("%1: no %2.lua in the folder -- a plugin's spec file is named "
                           "after its folder")
                .arg(name, name));

    const io::LuaText text = io::readLuaText(std::filesystem::path(file.toStdString()));
    if (!text.ok)
        return std::unexpected(QStringLiteral("%1: cannot read %2").arg(name, file));

    auto vm = emu::LuaVm::create(emu::GlobalGuard::Off, emu::Sandbox::Editor);
    if (!vm)
        return std::unexpected(QStringLiteral("%1: %2").arg(name, vm.error()));
    lua_State* const state = (*vm)->state();
    // Nothing to print to: this state exists for one table. Left alone, LuaJIT's
    // own print would write a metadata read straight to the terminal.
    lua_pushnil(state);
    lua_setglobal(state, "print");
    const Limits limits;
    (*vm)->setWatchdog(
        emu::Watchdog{.instructionBudget = limits.instructionBudget, .shouldAbort = {}});

    const QByteArray source = text.text.toUtf8();
    if (auto ran = (*vm)->installRegistryModule(
            kSpecKey,
            std::span<const char>(source.constData(), static_cast<std::size_t>(source.size())),
            file.toStdString(), emu::ModuleEnv::Globals);
        !ran)
        return std::unexpected(QStringLiteral("%1: %2").arg(name, ran.error().message));

    const StackKeeper keeper{state};
    lua_getfield(state, LUA_REGISTRYINDEX, kSpecKey);
    std::expected<PluginSpec, QString> spec = readSpecTable(state, lua_gettop(state), name);
    if (!spec)
        return spec;
    spec->dir = folder.absolutePath();
    spec->file = file;
    return spec;
}

} // namespace

ScanResult orderByDependencies(std::vector<PluginSpec> found) {
    ScanResult result;

    std::map<QString, PluginSpec> byId;
    for (PluginSpec& spec : found) {
        if (byId.contains(spec.id)) {
            result.problems.push_back(
                {.where = spec.dir,
                 .message =
                     QStringLiteral("%1: a plugin with this id is already loaded").arg(spec.id)});
            continue;
        }
        const QString id = spec.id;
        byId.emplace(id, std::move(spec));
    }

    // Required dependencies that cannot be met drop the plugin, and dropping one
    // can drop another -- so this repeats until a pass changes nothing.
    for (bool changed = true; changed;) {
        changed = false;
        for (auto at = byId.begin(); at != byId.end();) {
            const PluginSpec& spec = at->second;
            QString refusal;
            for (const Dependency& need : spec.dependencies) {
                if (!need.required)
                    continue;
                const auto other = byId.find(need.id);
                if (other == byId.end()) {
                    refusal =
                        QStringLiteral("%1: needs \"%2\", which is not here").arg(spec.id, need.id);
                    break;
                }
                if (!need.version.isEmpty() &&
                    compareVersions(other->second.version, need.version) < 0) {
                    refusal = QStringLiteral("%1: needs \"%2\" %3 or newer, found %4")
                                  .arg(spec.id, need.id, need.version, other->second.version);
                    break;
                }
            }
            if (refusal.isEmpty()) {
                ++at;
                continue;
            }
            result.problems.push_back({.where = spec.dir, .message = refusal});
            at = byId.erase(at);
            changed = true;
        }
    }

    // Kahn's ordering over what survived.
    std::map<QString, int> waitingOn;
    std::map<QString, std::vector<QString>> unlocks;
    for (const auto& [id, spec] : byId) {
        int count = 0;
        for (const Dependency& need : spec.dependencies) {
            if (!byId.contains(need.id))
                continue; // optional and absent: no edge to wait on
            ++count;
            unlocks[need.id].push_back(id);
        }
        waitingOn.emplace(id, count);
    }

    std::vector<QString> ready;
    for (const auto& [id, count] : waitingOn)
        if (count == 0)
            ready.push_back(id);

    while (!ready.empty()) {
        const QString id = ready.front();
        ready.erase(ready.begin());
        result.ordered.push_back(std::move(byId.at(id)));
        waitingOn.erase(id);
        for (const QString& next : unlocks[id]) {
            const auto count = waitingOn.find(next);
            if (count == waitingOn.end())
                continue;
            if (--count->second == 0)
                ready.push_back(next);
        }
    }

    // Whatever is still waiting is in a ring. Every member is named: "a needs b,
    // b needs a" is one mistake, and reporting only the first would send the
    // author looking for a second.
    for (const auto& stuck : waitingOn) {
        result.problems.push_back(
            {.where = byId.at(stuck.first).dir,
             .message = QStringLiteral("%1: its dependencies form a ring, so nothing in the "
                                       "ring can load first")
                            .arg(stuck.first)});
    }

    return result;
}

ScanResult scanPlugins(const QString& root) {
    ScanResult result;
    const QDir base(root);
    if (!base.exists())
        return result; // no folder is not a problem: most users have no plugins

    std::vector<PluginSpec> found;
    const QStringList folders = base.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& name : folders) {
        const QDir folder(base.absoluteFilePath(name));
        std::expected<PluginSpec, QString> spec = readSpecFile(folder);
        if (!spec) {
            result.problems.push_back({.where = folder.absolutePath(), .message = spec.error()});
            continue;
        }
        found.push_back(std::move(*spec));
    }

    ScanResult ordered = orderByDependencies(std::move(found));
    result.ordered = std::move(ordered.ordered);
    result.problems.insert(result.problems.end(), std::make_move_iterator(ordered.problems.begin()),
                           std::make_move_iterator(ordered.problems.end()));
    return result;
}

} // namespace aoui::plugin
