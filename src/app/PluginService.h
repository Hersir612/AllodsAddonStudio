#pragma once

// The editor's Lua extensions as the editor runs them.
//
// The split is the one the MCP service makes. Everything about what a plugin IS
// lives in src/plugin and knows nothing about this window; everything about
// what a plugin may DO here lives in this file and its two companions
// (plugin_api.cpp, plugin_bridge.cpp). What is left in the middle is policy,
// and policy is the part worth reading:
//
//   * a plugin gets the same five Lua libraries an addon gets, and no more.
//     There is no `io`, no `os`, no `package`, no `debug` -- Qt Creator's Lua
//     plugins get all four and its own source carries two TODOs about it;
//   * files are reached through `aoui.fs`, which is shut inside the plugin's
//     own folder, its data folder and the open addon. Anything else needs a
//     grant the person gives once and can take back;
//   * changing the addon needs a second grant, and it goes through the SAME
//     undo commands the menus push. There is no shortcut past requireEditable;
//   * there is no network and no way to start a process. External Tools already
//     does the second, out in the open, with a command line the person wrote;
//   * a plugin that runs away is cut off by the watchdog and, after three
//     aborted calls in a row, switched off with the reason kept.
//
// Everything a plugin can do to the DOCUMENT it does through the command
// registry (src/plugin/command_registry.h), which is also what the macro
// recorder listens to. That is why "record a macro" and "write a plugin" are
// the same list of names.

#include <expected>
#include <memory>
#include <vector>

#include <QLatin1StringView>
#include <QObject>
#include <QString>

#include "app/issue.h"
#include "app/output_filter.h"
#include "plugin/capability.h"
#include "plugin/command_registry.h"
#include "plugin/hook_registry.h"
#include "plugin/macro.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_spec.h"

namespace aoui::app {

class AddonDocument;
class EmulatorSession;
class MainWindow;
enum class DockRequest : std::uint8_t; // MainWindow.h
class PluginDock;

// LUA_NOREF, spelled here so this header does not drag lua.hpp into every TU
// that only wants to put a menu together. plugin_api.cpp static_asserts the two
// against each other.
inline constexpr int kNoCallback = -2;

// One menu item a plugin asked for. Real QActions are built by the window from
// these, on the real menu bar -- which is what gives a plugin's command a place
// in Ctrl+K and a rebindable shortcut without a line of code here: both of
// those walk the menu bar (MainWindow_menus.cpp, SettingsDialog.cpp).
struct PluginAction {
    QString pluginId{};
    QString id{};
    QString title{};
    QString shortcut{};
    bool checkable = false;
    bool checked = false;
    int onTrigger = kNoCallback;
};

class PluginService : public QObject {
    Q_OBJECT

public:
    PluginService(MainWindow& window, AddonDocument& document, EmulatorSession& session,
                  QObject* parent = nullptr);
    ~PluginService() override;

    PluginService(const PluginService&) = delete ("the service owns the loaded plugins");
    PluginService& operator=(const PluginService&) = delete ("the service owns the loaded plugins");
    PluginService(PluginService&&) = delete ("the service owns the loaded plugins");
    PluginService& operator=(PluginService&&) = delete ("the service owns the loaded plugins");

    // Named once: a key the settings page spells differently from the service
    // is a switch that flips nothing.
    static constexpr QLatin1StringView kEnabledKey{"plugins/enabled"};
    static constexpr QLatin1StringView kRootKey{"plugins/root"};
    static constexpr QLatin1StringView kPluginPrefix{"plugins/at/"};

    // <app data>/plugins. Under the app data rather than the config, because a
    // plugin is content and not a preference, and because that is where the
    // language server stubs already go.
    [[nodiscard]] static QString defaultRoot();
    [[nodiscard]] QString root() const;

    // One row of the settings page: what was found, whether it is on, and why
    // it is not running when it is not.
    struct Entry {
        plugin::PluginSpec spec{};
        bool enabled = true;
        QString error{};
        plugin::PluginHost* host = nullptr;
    };

    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return m_entries; }
    [[nodiscard]] const std::vector<PluginAction>& actions() const noexcept { return m_actions; }

    // Reads the settings and reloads if what they say changed. Called at
    // startup and again whenever the settings dialog applies.
    void applySettings();
    // Unloads everything, scans the folder and loads what is switched on.
    void reload();
    void unloadAll();
    // Load plugins for this launch whatever the setting says, or refuse to
    // (--no-plugins, and the self-test).
    void forceOff();

    [[nodiscard]] bool pluginEnabled(const QString& id) const;
    void setPluginEnabled(const QString& id, bool on);

    [[nodiscard]] plugin::Grant grantOf(const QString& id, plugin::Capability what) const;
    void setGrant(const QString& id, plugin::Capability what, plugin::Grant grant);
    // Whether `spec` may do `what` right now. An ungranted capability asks the
    // person through the info bar and answers "no" for this attempt: a
    // non-modal question cannot be waited for, and a plugin that is told no
    // once and yes afterwards is easier to reason about than one that blocks
    // the editor until somebody clicks.
    [[nodiscard]] bool allowed(const plugin::PluginSpec& spec, plugin::Capability what);

    [[nodiscard]] plugin::CommandRegistry& commands() noexcept { return m_commands; }
    [[nodiscard]] plugin::HookRegistry& hooks() noexcept { return m_hooks; }
    [[nodiscard]] plugin::MacroRecorder& recorder() noexcept { return m_recorder; }

    // Macros: recorded runs of the SAME commands a plugin calls. Everything
    // here is a thin skin over plugin/macro.h -- the recording itself happens
    // because the registry tells the recorder, and nothing has to remember to.
    void startRecording(const QString& name);
    [[nodiscard]] bool recording() const noexcept { return m_recorder.recording(); }
    [[nodiscard]] plugin::Macro stopRecording();
    [[nodiscard]] const plugin::Macro& lastMacro() const noexcept { return m_lastMacro; }
    [[nodiscard]] std::expected<void, QString> play(const plugin::Macro& macro);

    // <app data>/macros. Beside the plugins, and for the same reason: a macro
    // is content the person made, not a preference.
    [[nodiscard]] static QString macroDir();
    [[nodiscard]] std::expected<plugin::Macro, QString> readMacro(const QString& path) const;
    [[nodiscard]] std::expected<void, QString> writeMacro(const plugin::Macro& macro,
                                                          const QString& path) const;
    // Writes the macro into the plugins folder as a plugin of its own and
    // answers the folder it made. The point of the whole design: what was
    // recorded is expressible as a plugin, with no translation table between.
    [[nodiscard]] std::expected<QString, QString> exportAsPlugin(const plugin::Macro& macro,
                                                                 const QString& pluginId);

    // Scaffolds a new plugin: the folder, a spec file that already does
    // something, and a .luarc.json pointing lua-language-server at the API
    // stubs. The last of those is what makes a freshly made plugin
    // type-complete with nothing to set up -- the trick Qt Creator's wizard
    // uses, and the cheapest developer-experience win in the milestone.
    [[nodiscard]] std::expected<QString, QString> createPlugin(const QString& pluginId);

    // Called by the window when a plugin's menu item is chosen.
    void triggerAction(const QString& pluginId, const QString& actionId);

    // Panels a plugin built. The window owns the dock widgets; the service
    // remembers whose they are, so unloading a plugin takes its panels with it.
    // Refuses when the id is already taken by the same plugin's other panel.
    [[nodiscard]] std::expected<PluginDock*, QString> addDock(const plugin::PluginSpec& spec,
                                                              const QString& dockId,
                                                              const QString& title,
                                                              PluginDock* panel);
    [[nodiscard]] PluginDock* dockOf(const QString& pluginId, const QString& dockId) const;
    void showDock(const QString& pluginId, const QString& dockId, DockRequest request);

    // Used by the Lua bindings, which live in plugin_api.cpp.
    void addAction(PluginAction action);
    void setPluginIssues(const QString& pluginId, const std::vector<validate::Issue>& issues);
    void say(const plugin::PluginSpec& spec, const QString& text, output::Level level);
    [[nodiscard]] plugin::PluginHost* hostOf(const QString& pluginId);
    [[nodiscard]] MainWindow& window() noexcept { return *m_window; }
    [[nodiscard]] AddonDocument& document() noexcept { return *m_document; }
    [[nodiscard]] EmulatorSession& session() noexcept { return *m_session; }

signals:
    // One line for the Output dock, under Category::Plugins.
    void logged(const QString& line, aoui::app::output::Level level);
    // Rows for the Problems dock, one source per plugin ("lua:<id>").
    void issuesChanged(const QString& source, const std::vector<aoui::app::validate::Issue>& rows);
    // The window rebuilds Tools ▸ Plugins.
    void actionsChanged();

private:
    void loadOne(const plugin::PluginSpec& spec);
    void reportProblem(const QString& where, const QString& message);

    MainWindow* m_window = nullptr;
    AddonDocument* m_document = nullptr;
    EmulatorSession* m_session = nullptr;

    plugin::CommandRegistry m_commands{};
    plugin::HookRegistry m_hooks{};
    plugin::MacroRecorder m_recorder{};

    std::vector<Entry> m_entries{};
    std::vector<std::unique_ptr<plugin::PluginHost>> m_hosts{};
    std::vector<PluginAction> m_actions{};
    // One row per panel a plugin asked for. The object name is what the window
    // and ADS know it by; it is Latin and carries both ids, so two plugins may
    // each have a panel called "stats".
    struct DockEntry {
        QString pluginId{};
        QString dockId{};
        QString objectName{};
        PluginDock* panel = nullptr;
    };
    std::vector<DockEntry> m_docks{};
    // What stopRecording() last handed back, so Play and Save need no dialog
    // for the usual case: record, try it, keep it.
    plugin::Macro m_lastMacro{};
    // Problems raised by the scan itself (a folder with no spec, a ring of
    // dependencies): they belong to no plugin, so they get a source of their
    // own rather than being attributed to whichever plugin was nearby.
    std::vector<validate::Issue> m_scanIssues{};
    // --no-plugins outranks the stored setting for this launch.
    bool m_forcedOff = false;
};

} // namespace aoui::app
