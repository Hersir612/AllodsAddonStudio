#include "app/PluginService.h"

#include <algorithm>
#include <expected>
#include <memory>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QString>

#include "app/MainWindow.h"
#include "app/PluginDock.h"
#include "app/issue.h"
#include "app/output_filter.h"
#include "app/plugin_bridge.h"
#include "emu/lua_vm.h"
#include "io/plugin_stubs.h"
#include "plugin/capability.h"
#include "plugin/command_api.h"
#include "plugin/macro.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_scan.h"
#include "plugin/plugin_spec.h"

namespace aoui::app {

namespace {

// The Problems source the scan's own findings go under. Not attributed to a
// plugin, because a folder with no spec file and a ring of dependencies belong
// to no plugin in particular.
constexpr QLatin1StringView kScanSource{"lua:plugins"};

[[nodiscard]] QString settingsKeyFor(const QString& id, QLatin1StringView leaf) {
    return QString(PluginService::kPluginPrefix) + id + u'/' + QString(leaf);
}

} // namespace

PluginService::PluginService(MainWindow& window, AddonDocument& document, EmulatorSession& session,
                             QObject* parent)
    : QObject(parent), m_window(&window), m_document(&document), m_session(&session) {
    // The recorder listens to the registry rather than to the window: every
    // command that moved something is recorded, and nothing else has to
    // remember to tell it.
    m_commands.setRecorder(
        [this](const QString& id, const QVariantMap& args) { m_recorder.note(id, args); });
    installPluginCommands(*this);
    installPluginHooks(*this);
}

PluginService::~PluginService() {
    // NOT unloadAll(): that one TELLS the window -- it clears the plugins' rows
    // out of the Problems dock and asks for the menu to be rebuilt. This
    // service is a child of the window, so it is destroyed from
    // ~QWidget's deleteChildren, by which time the docks it would talk to are
    // already gone. Measured, not reasoned: the self-test passed every check
    // and then segfaulted on the way out, in IssuesPanel::refill, reached from
    // this destructor.
    //
    // Dropping the hosts is still the whole of the teardown that matters: each
    // takes its guard with it, and with the guard every connection made on that
    // plugin's behalf.
    m_hosts.clear();
    m_actions.clear();
    m_entries.clear();
    m_docks.clear(); // the dock widgets are the window's children and go with it
}

QString PluginService::defaultRoot() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        return {};
    return base + QStringLiteral("/plugins");
}

QString PluginService::root() const {
    const QSettings settings;
    const QString stored = settings.value(QString(kRootKey)).toString();
    return stored.isEmpty() ? defaultRoot() : stored;
}

bool PluginService::pluginEnabled(const QString& id) const {
    const QSettings settings;
    const QVariant stored = settings.value(settingsKeyFor(id, QLatin1StringView("enabled")));
    if (stored.isValid())
        return stored.toBool();
    // No stored answer: the author's own DisabledByDefault decides, and a
    // plugin nobody has said anything about is on. A folder only gets there
    // because somebody put it there.
    const auto found =
        std::ranges::find(m_entries, id, [](const Entry& one) { return one.spec.id; });
    return found == m_entries.end() || !found->spec.disabledByDefault;
}

void PluginService::setPluginEnabled(const QString& id, bool on) {
    QSettings settings;
    settings.setValue(settingsKeyFor(id, QLatin1StringView("enabled")), on);
}

plugin::Grant PluginService::grantOf(const QString& id, plugin::Capability what) const {
    const QSettings settings;
    const QString key =
        settingsKeyFor(id, QLatin1StringView("cap")) + u'/' + QString(plugin::capabilityKey(what));
    return plugin::grantFromKey(settings.value(key).toString());
}

void PluginService::setGrant(const QString& id, plugin::Capability what, plugin::Grant grant) {
    QSettings settings;
    const QString key =
        settingsKeyFor(id, QLatin1StringView("cap")) + u'/' + QString(plugin::capabilityKey(what));
    settings.setValue(key, QString(plugin::grantKey(grant)));
}

bool PluginService::allowed(const plugin::PluginSpec& spec, plugin::Capability what) {
    switch (grantOf(spec.id, what)) {
    case plugin::Grant::Allow:
        return true;
    case plugin::Grant::Deny:
        return false;
    case plugin::Grant::Ask:
        break;
    }
    const QString question =
        what == plugin::Capability::DocumentWrite
            ? tr("The plugin \"%1\" wants to change the open addon.").arg(spec.name)
            : tr("The plugin \"%1\" wants to read and write files outside its own folder.")
                  .arg(spec.name);
    const QString id =
        QStringLiteral("plugin-grant-%1-%2").arg(spec.id, QString(plugin::capabilityKey(what)));
    const QString pluginId = spec.id;
    m_window->askPluginPermission(id, question, [this, pluginId, what](bool allow) {
        setGrant(pluginId, what, allow ? plugin::Grant::Allow : plugin::Grant::Deny);
    });
    // This attempt is refused whatever the person clicks. Waiting for an answer
    // would mean blocking inside a plugin's callback, which is inside a Qt
    // signal, which is inside whatever the editor was doing.
    return false;
}

void PluginService::forceOff() {
    m_forcedOff = true;
    unloadAll();
}

void PluginService::applySettings() {
    const QSettings settings;
    const bool on = settings.value(QString(kEnabledKey), true).toBool();
    if (m_forcedOff || !on) {
        unloadAll();
        return;
    }
    reload();
}

void PluginService::unloadAll() {
    // The hosts go first: deleting one takes its guard with it, and with the
    // guard every connection made on that plugin's behalf. Anything that
    // referred to a plugin has to be cleared AFTER that, or a hook firing
    // mid-teardown would find half a service.
    // The panels go BEFORE the hosts: a panel holds callbacks into a state
    // that is about to be closed, and a dock left standing for even one event
    // loop turn would be a widget whose buttons call into freed memory.
    for (const DockEntry& dock : m_docks)
        m_window->removePluginDock(dock.objectName);
    m_docks.clear();
    m_hosts.clear();
    for (Entry& entry : m_entries)
        entry.host = nullptr;
    if (!m_actions.empty()) {
        m_actions.clear();
        emit actionsChanged();
    }
    for (const Entry& entry : m_entries)
        emit issuesChanged(QStringLiteral("lua:") + entry.spec.id, {});
    m_entries.clear();
    m_scanIssues.clear();
    emit issuesChanged(QString(kScanSource), {});
}

void PluginService::reportProblem(const QString& where, const QString& message) {
    m_scanIssues.push_back({.severity = validate::Issue::Severity::Error,
                            .category = tr("Plugins"),
                            .message = message,
                            .target = where,
                            .line = 0});
    emit logged(message, output::Level::Error);
}

void PluginService::reload() {
    unloadAll();
    if (m_forcedOff)
        return;
    const QString where = root();
    if (where.isEmpty())
        return;

    plugin::ScanResult found = plugin::scanPlugins(where);
    for (const plugin::ScanProblem& problem : found.problems)
        reportProblem(problem.where, problem.message);

    m_entries.reserve(found.ordered.size());
    for (plugin::PluginSpec& spec : found.ordered)
        m_entries.push_back(
            {.spec = std::move(spec), .enabled = true, .error = {}, .host = nullptr});
    for (Entry& entry : m_entries)
        entry.enabled = pluginEnabled(entry.spec.id);

    for (const Entry& entry : m_entries)
        if (entry.enabled)
            loadOne(entry.spec);

    if (!m_scanIssues.empty())
        emit issuesChanged(QString(kScanSource), m_scanIssues);
    emit actionsChanged();
}

void PluginService::loadOne(const plugin::PluginSpec& spec) {
    const auto entry =
        std::ranges::find(m_entries, spec.id, [](const Entry& one) { return one.spec.id; });
    auto host = plugin::PluginHost::create(spec);
    if (!host) {
        if (entry != m_entries.end())
            entry->error = host.error();
        reportProblem(spec.dir, tr("%1: %2").arg(spec.id, host.error()));
        return;
    }

    (*host)->setErrorSink([this](const plugin::PluginSpec& who, const emu::ScriptError& failed) {
        const QString where =
            failed.line > 0 ? QStringLiteral("%1:%2: ").arg(QString::fromStdString(failed.chunk),
                                                            QString::number(failed.line))
                            : QString{};
        emit logged(tr("%1: %2%3").arg(who.name, where, failed.message), output::Level::Error);
        // The traceback goes to the log line by line, indented, so the output
        // dock's link parser turns each frame into a place to click.
        for (const QString& frame : failed.traceback.split(u'\n', Qt::SkipEmptyParts))
            emit logged(QStringLiteral("    ") + frame.trimmed(), output::Level::Error);
        setPluginIssues(who.id, {{.severity = validate::Issue::Severity::Error,
                                  .category = tr("Plugins"),
                                  .message = failed.message,
                                  .target = QString::fromStdString(failed.chunk),
                                  .line = failed.line}});
    });

    installEditorApi(*this, **host);
    plugin::installCommandApi(**host, m_commands);

    if (const auto started = (*host)->start(m_hooks); !started) {
        const QString why = started.error().message;
        if (entry != m_entries.end())
            entry->error = why;
        reportProblem(spec.file, tr("%1: %2").arg(spec.id, why));
        return; // the host is dropped here, and its guard with it
    }
    if (entry != m_entries.end())
        entry->host = host->get();
    m_hosts.push_back(std::move(*host));
}

namespace {

// The name the window and ADS know a plugin's panel by. Latin and carrying both
// ids, so two plugins may each have a panel called "stats".
[[nodiscard]] QString dockObjectName(const QString& pluginId, const QString& dockId) {
    return QStringLiteral("plugin_%1_%2").arg(pluginId, dockId);
}

} // namespace

std::expected<PluginDock*, QString> PluginService::addDock(const plugin::PluginSpec& spec,
                                                           const QString& dockId,
                                                           const QString& title,
                                                           PluginDock* panel) {
    if (dockId.isEmpty() || panel == nullptr)
        return std::unexpected(QStringLiteral("a panel needs an id"));
    if (dockOf(spec.id, dockId) != nullptr)
        return std::unexpected(
            QStringLiteral("this plugin already has a panel called \"%1\"").arg(dockId));
    const QString objectName = dockObjectName(spec.id, dockId);
    if (m_window->addPluginDock(objectName, title.isEmpty() ? spec.name : title, panel) == nullptr)
        return std::unexpected(QStringLiteral("the window would not take the panel"));
    m_docks.push_back(
        {.pluginId = spec.id, .dockId = dockId, .objectName = objectName, .panel = panel});
    return panel;
}

PluginDock* PluginService::dockOf(const QString& pluginId, const QString& dockId) const {
    const auto found = std::ranges::find_if(m_docks, [&](const DockEntry& one) {
        return one.pluginId == pluginId && one.dockId == dockId;
    });
    return found == m_docks.end() ? nullptr : found->panel;
}

void PluginService::showDock(const QString& pluginId, const QString& dockId,
                             DockRequest request) {
    const auto found = std::ranges::find_if(m_docks, [&](const DockEntry& one) {
        return one.pluginId == pluginId && one.dockId == dockId;
    });
    if (found != m_docks.end())
        m_window->showPluginDock(found->objectName, request);
}

std::expected<QString, QString> PluginService::createPlugin(const QString& pluginId) {
    if (!plugin::isValidPluginId(pluginId))
        return std::unexpected(
            tr("\"%1\" cannot be a plugin id -- lowercase letters, digits, '_' and '-' only")
                .arg(pluginId));
    const QString where = root();
    if (where.isEmpty())
        return std::unexpected(tr("there is nowhere to put plugins"));
    const QDir folder(QDir(where).absoluteFilePath(pluginId));
    if (folder.exists())
        return std::unexpected(tr("%1 already exists").arg(folder.absolutePath()));
    if (!QDir().mkpath(folder.absolutePath()))
        return std::unexpected(tr("cannot create %1").arg(folder.absolutePath()));

    const auto writeFrom = [&folder](const QString& resource, const QString& name,
                                     const QString& mark,
                                     const QString& with) -> std::expected<void, QString> {
        QFile source(resource);
        if (!source.open(QIODevice::ReadOnly))
            return std::unexpected(QStringLiteral("missing %1").arg(resource));
        QString text = QString::fromUtf8(source.readAll());
        text.replace(mark, with);
        QSaveFile out(folder.absoluteFilePath(name));
        if (!out.open(QIODevice::WriteOnly))
            return std::unexpected(QStringLiteral("cannot write %1").arg(name));
        static_cast<void>(out.write(text.toUtf8()));
        if (!out.commit())
            return std::unexpected(QStringLiteral("cannot write %1").arg(name));
        return {};
    };

    if (const auto done =
            writeFrom(QStringLiteral(":/plugins/template.lua"), pluginId + QStringLiteral(".lua"),
                      QStringLiteral("%NAME%"), pluginId);
        !done)
        return std::unexpected(done.error());
    // The stubs are unpacked on demand: a plugin made before anybody opened a
    // script would otherwise point at a folder that does not exist yet.
    const std::expected<QString, QString> stubs = io::ensurePluginStubs();
    if (const auto done =
            writeFrom(QStringLiteral(":/plugins/luarc.json"), QStringLiteral(".luarc.json"),
                      QStringLiteral("%AOUI_META%"), stubs.value_or(QString{}));
        !done)
        return std::unexpected(done.error());
    return folder.absolutePath();
}

// --- macros ------------------------------------------------------------------

void PluginService::startRecording(const QString& name) {
    m_recorder.start(name);
}

plugin::Macro PluginService::stopRecording() {
    m_lastMacro = m_recorder.stop();
    return m_lastMacro;
}

std::expected<void, QString> PluginService::play(const plugin::Macro& macro) {
    // Replay is the ordinary path through the registry, so every step lands on
    // the same undo stack and is refused in the same places -- a macro cannot
    // do what the hand that recorded it could not.
    return plugin::replayMacro(macro, m_commands);
}

QString PluginService::macroDir() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        return {};
    const QDir dir(base + QStringLiteral("/macros"));
    if (!dir.exists())
        static_cast<void>(dir.mkpath(QStringLiteral(".")));
    return dir.absolutePath();
}

std::expected<plugin::Macro, QString> PluginService::readMacro(const QString& path) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(tr("cannot read %1").arg(path));
    QJsonParseError trouble{};
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &trouble);
    if (trouble.error != QJsonParseError::NoError || !json.isObject())
        return std::unexpected(tr("%1 is not a macro file").arg(QFileInfo(path).fileName()));
    return plugin::macroFromJson(json.object());
}

std::expected<void, QString> PluginService::writeMacro(const plugin::Macro& macro,
                                                       const QString& path) const {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return std::unexpected(tr("cannot write %1").arg(path));
    static_cast<void>(
        file.write(QJsonDocument(plugin::macroToJson(macro)).toJson(QJsonDocument::Indented)));
    if (!file.commit())
        return std::unexpected(tr("cannot write %1").arg(path));
    return {};
}

std::expected<QString, QString> PluginService::exportAsPlugin(const plugin::Macro& macro,
                                                              const QString& pluginId) {
    if (!plugin::isValidPluginId(pluginId))
        return std::unexpected(
            tr("\"%1\" cannot be a plugin id -- lowercase letters, digits, '_' and '-' only")
                .arg(pluginId));
    const QString where = root();
    if (where.isEmpty())
        return std::unexpected(tr("there is nowhere to put plugins"));
    const QDir folder(QDir(where).absoluteFilePath(pluginId));
    if (folder.exists())
        return std::unexpected(tr("%1 already exists").arg(folder.absolutePath()));
    if (!QDir().mkpath(folder.absolutePath()))
        return std::unexpected(tr("cannot create %1").arg(folder.absolutePath()));

    QSaveFile file(folder.absoluteFilePath(pluginId + QStringLiteral(".lua")));
    if (!file.open(QIODevice::WriteOnly))
        return std::unexpected(tr("cannot write into %1").arg(folder.absolutePath()));
    static_cast<void>(file.write(plugin::macroToLuaPlugin(macro, pluginId).toUtf8()));
    if (!file.commit())
        return std::unexpected(tr("cannot write into %1").arg(folder.absolutePath()));
    return folder.absolutePath();
}

plugin::PluginHost* PluginService::hostOf(const QString& pluginId) {
    const auto found =
        std::ranges::find(m_hosts, pluginId, [](const std::unique_ptr<plugin::PluginHost>& one) {
            return one->spec().id;
        });
    return found == m_hosts.end() ? nullptr : found->get();
}

void PluginService::addAction(PluginAction action) {
    const auto same = std::ranges::find_if(m_actions, [&action](const PluginAction& one) {
        return one.pluginId == action.pluginId && one.id == action.id;
    });
    if (same != m_actions.end())
        *same = std::move(action);
    else
        m_actions.push_back(std::move(action));
    emit actionsChanged();
}

void PluginService::triggerAction(const QString& pluginId, const QString& actionId) {
    const auto found = std::ranges::find_if(m_actions, [&](const PluginAction& one) {
        return one.pluginId == pluginId && one.id == actionId;
    });
    if (found == m_actions.end() || found->onTrigger == kNoCallback)
        return;
    plugin::PluginHost* const host = hostOf(pluginId);
    if (host == nullptr)
        return;
    static_cast<void>(host->call(found->onTrigger)); // reported through the error sink
}

void PluginService::setPluginIssues(const QString& pluginId,
                                    const std::vector<validate::Issue>& issues) {
    emit issuesChanged(QStringLiteral("lua:") + pluginId, issues);
}

void PluginService::say(const plugin::PluginSpec& spec, const QString& text, output::Level level) {
    emit logged(QStringLiteral("[%1] %2").arg(spec.name, text), level);
}

} // namespace aoui::app
