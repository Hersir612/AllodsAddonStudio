// The plugin runtime: what a spec file may say, what the metadata read can and
// cannot reach, how the sandbox is shut, what the watchdog does to a runaway,
// how a hooks table is connected and what unloading takes with it -- plus the
// command catalog, the macro round trip, and the one oracle that ties the
// milestone together: a recorded macro exported as a plugin makes exactly the
// calls it recorded.

#include <cstddef>
#include <expected>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariant>
#include <QVariantMap>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "plugin/command_api.h"
#include "plugin/command_registry.h"
#include "plugin/hook_registry.h"
#include "plugin/lua_push.h"
#include "plugin/macro.h"
#include "plugin/plugin_host.h"
#include "plugin/plugin_scan.h"
#include "plugin/plugin_spec.h"

using namespace aoui::plugin;

namespace {

// A C++ signal to hang a hook on, so the connection -- and its death with the
// guard -- is the real thing rather than a stand-in.
class Beacon : public QObject {
    Q_OBJECT

public:
    void fire(const QString& what) { emit fired(what); }

signals:
    void fired(const QString& what);
};

// Writes `<root>/<name>/<name>.lua`. Returns the folder.
QString writePlugin(const QString& root, const QString& name, const QString& body) {
    const QDir folder(QDir(root).absoluteFilePath(name));
    if (!folder.exists())
        static_cast<void>(QDir().mkpath(folder.absolutePath()));
    QFile file(folder.absoluteFilePath(name + QStringLiteral(".lua")));
    if (file.open(QIODevice::WriteOnly))
        static_cast<void>(file.write(body.toUtf8()));
    return folder.absolutePath();
}

void writeFileIn(const QString& folder, const QString& relative, const QString& body) {
    const QFileInfo where(QDir(folder).absoluteFilePath(relative));
    static_cast<void>(QDir().mkpath(where.absolutePath()));
    QFile file(where.absoluteFilePath());
    if (file.open(QIODevice::WriteOnly))
        static_cast<void>(file.write(body.toUtf8()));
}

// A spec with everything required filled in, so each test can say only what it
// is about.
QString specWith(const QString& id, const QString& extras, const QString& setupBody) {
    return QStringLiteral("return {\n"
                          "  Id = \"%1\",\n"
                          "  Version = \"1.0.0\",\n"
                          "%2"
                          "  setup = function()\n%3\n  end,\n"
                          "}\n")
        .arg(id, extras, setupBody);
}

[[nodiscard]] bool globalIsTrue(PluginHost& host, const char* name) {
    lua_State* const state = host.state();
    lua_getglobal(state, name);
    const bool answer = lua_toboolean(state, -1) != 0;
    lua_pop(state, 1);
    return answer;
}

[[nodiscard]] QString globalString(PluginHost& host, const char* name) {
    lua_State* const state = host.state();
    lua_getglobal(state, name);
    const QString answer = lua_type(state, -1) == LUA_TSTRING ? toQString(state, -1) : QString{};
    lua_pop(state, 1);
    return answer;
}

class TestPlugins : public QObject {
    Q_OBJECT

private slots:
    void aSpecMustReturnATableWithVersionAndSetup();
    void aMisspelledFieldIsNamedRatherThanIgnored();
    void theIdMustMatchTheFolder();
    void theMetadataReadCannotReachTheEditor();
    void dependenciesDecideTheOrderAndRingsAreNamed();
    void theSandboxHasNoIoOsPackageOrDebug();
    void requireStaysInsideThePluginsOwnFolder();
    void theWatchdogCutsARunawayCallback();
    void hooksAreConnectedBeforeSetupAndDieWithThePlugin();
    void strikesSwitchAPluginOff();
    void theCatalogChecksArguments();
    void aMacroRoundTripsThroughJsonAndReplays();
    void anExportedMacroMakesExactlyTheCallsItRecorded();
    void everyCommandIsInTheStubs();
};

void TestPlugins::aSpecMustReturnATableWithVersionAndSetup() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("num"), QStringLiteral("return 7\n"));
    writePlugin(root.path(), QStringLiteral("noversion"),
                QStringLiteral("return { Id = \"noversion\", setup = function() end }\n"));
    writePlugin(root.path(), QStringLiteral("nosetup"),
                QStringLiteral("return { Id = \"nosetup\", Version = \"1.0\" }\n"));
    // A folder that is not a plugin at all is reported, not skipped: silence
    // there reads as "the editor did not see my plugin".
    static_cast<void>(QDir().mkpath(QDir(root.path()).absoluteFilePath("empty")));

    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.ordered.empty());
    QCOMPARE(found.problems.size(), std::size_t{4});
    const QString all = [&found] {
        QString joined;
        for (const ScanProblem& problem : found.problems)
            joined += problem.message + u'\n';
        return joined;
    }();
    QVERIFY(all.contains(QStringLiteral("num: the spec file must return a table")));
    QVERIFY(all.contains(QStringLiteral("noversion: Version must be a string")));
    QVERIFY(all.contains(QStringLiteral("nosetup: setup must be a function")));
    QVERIFY(all.contains(QStringLiteral("empty: no empty.lua")));
}

void TestPlugins::aMisspelledFieldIsNamedRatherThanIgnored() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("typo"),
                QStringLiteral("return { Id = \"typo\", Version = \"1.0\", Descripton = \"x\", "
                               "setup = function() end }\n"));
    const ScanResult found = scanPlugins(root.path());
    QCOMPARE(found.problems.size(), std::size_t{1});
    QVERIFY(found.problems.front().message.contains(
        QStringLiteral("Descripton is not a field of a spec")));
}

void TestPlugins::theIdMustMatchTheFolder() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("here"),
                QStringLiteral("return { Id = \"elsewhere\", Version = \"1.0\", "
                               "setup = function() end }\n"));
    const ScanResult found = scanPlugins(root.path());
    QCOMPARE(found.problems.size(), std::size_t{1});
    QVERIFY(found.problems.front().message.contains(QStringLiteral("they must match")));
}

// The rule "a spec file must only return a table" is enforced, not requested:
// the metadata state has no editor API in it at all, so a spec that tries to
// work reaches for nil and fails as a load error.
void TestPlugins::theMetadataReadCannotReachTheEditor() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("eager"),
                QStringLiteral("aoui.log(\"hello\")\n"
                               "return { Id = \"eager\", Version = \"1.0\", "
                               "setup = function() end }\n"));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.ordered.empty());
    QCOMPARE(found.problems.size(), std::size_t{1});
    QVERIFY(found.problems.front().message.startsWith(QStringLiteral("eager: ")));
}

void TestPlugins::dependenciesDecideTheOrderAndRingsAreNamed() {
    const auto spec = [](const QString& id, const QString& version, std::vector<Dependency> deps) {
        PluginSpec one;
        one.id = id;
        one.name = id;
        one.version = version;
        one.dependencies = std::move(deps);
        one.dir = QStringLiteral("/tmp/") + id;
        return one;
    };

    // base <- middle <- top, given in the wrong order on purpose.
    ScanResult ordered = orderByDependencies(
        {spec(QStringLiteral("top"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("middle"), .version = {}, .required = true}}),
         spec(QStringLiteral("middle"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("base"), .version = {}, .required = true}}),
         spec(QStringLiteral("base"), QStringLiteral("1.0"), {})});
    QVERIFY(ordered.problems.empty());
    QCOMPARE(ordered.ordered.size(), std::size_t{3});
    QCOMPARE(ordered.ordered.at(0).id, QStringLiteral("base"));
    QCOMPARE(ordered.ordered.at(1).id, QStringLiteral("middle"));
    QCOMPARE(ordered.ordered.at(2).id, QStringLiteral("top"));

    // A required dependency that is absent drops the plugin, and dropping it
    // drops what needed IT -- which is why the pass repeats.
    ordered = orderByDependencies(
        {spec(QStringLiteral("top"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("middle"), .version = {}, .required = true}}),
         spec(QStringLiteral("middle"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("gone"), .version = {}, .required = true}})});
    QVERIFY(ordered.ordered.empty());
    QCOMPARE(ordered.problems.size(), std::size_t{2});

    // Too old is refused with both versions in the message.
    ordered = orderByDependencies(
        {spec(QStringLiteral("top"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("base"), .version = QStringLiteral("2.0"), .required = true}}),
         spec(QStringLiteral("base"), QStringLiteral("1.9"), {})});
    QCOMPARE(ordered.ordered.size(), std::size_t{1});
    QCOMPARE(ordered.ordered.front().id, QStringLiteral("base"));
    QCOMPARE(ordered.problems.size(), std::size_t{1});
    QVERIFY(ordered.problems.front().message.contains(QStringLiteral("2.0 or newer, found 1.9")));

    // An optional dependency that is absent only loses its edge.
    ordered = orderByDependencies(
        {spec(QStringLiteral("solo"), QStringLiteral("1.0"),
              {{.id = QStringLiteral("gone"), .version = {}, .required = false}})});
    QVERIFY(ordered.problems.empty());
    QCOMPARE(ordered.ordered.size(), std::size_t{1});

    // A ring names everyone in it: reporting only the first would send the
    // author looking for a second mistake that is not there.
    ordered =
        orderByDependencies({spec(QStringLiteral("a"), QStringLiteral("1.0"),
                                  {{.id = QStringLiteral("b"), .version = {}, .required = true}}),
                             spec(QStringLiteral("b"), QStringLiteral("1.0"),
                                  {{.id = QStringLiteral("a"), .version = {}, .required = true}})});
    QVERIFY(ordered.ordered.empty());
    QCOMPARE(ordered.problems.size(), std::size_t{2});
    QVERIFY(ordered.problems.front().message.contains(QStringLiteral("ring")));
}

void TestPlugins::theSandboxHasNoIoOsPackageOrDebug() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString folder =
        writePlugin(root.path(), QStringLiteral("probe"),
                    specWith(QStringLiteral("probe"), QString{},
                             QStringLiteral("    sawIo = io ~= nil\n"
                                            "    sawOs = os ~= nil\n"
                                            "    sawPackage = package ~= nil\n"
                                            "    sawDebug = debug ~= nil\n"
                                            "    sawLoadstring = loadstring ~= nil\n"
                                            "    sawDofile = dofile ~= nil\n"
                                            "    sawCoroutine = coroutine ~= nil\n"
                                            "    sawRequire = require ~= nil\n")));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());
    QCOMPARE(found.ordered.size(), std::size_t{1});

    auto host = PluginHost::create(found.ordered.front());
    QVERIFY(host.has_value());
    HookRegistry hooks;
    QVERIFY((*host)->start(hooks).has_value());

    QVERIFY(!globalIsTrue(**host, "sawIo"));
    QVERIFY(!globalIsTrue(**host, "sawOs"));
    QVERIFY(!globalIsTrue(**host, "sawPackage"));
    QVERIFY(!globalIsTrue(**host, "sawDebug"));
    QVERIFY(!globalIsTrue(**host, "sawLoadstring"));
    QVERIFY(!globalIsTrue(**host, "sawDofile"));
    // The negative control: coroutines and the editor's own require ARE there,
    // so the four above are absent because they were shut and not because the
    // probe never ran.
    QVERIFY(globalIsTrue(**host, "sawCoroutine"));
    QVERIFY(globalIsTrue(**host, "sawRequire"));
    static_cast<void>(folder);
}

void TestPlugins::requireStaysInsideThePluginsOwnFolder() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    // A file outside the plugin, which the plugin must not be able to reach.
    writeFileIn(root.path(), QStringLiteral("secret.lua"), QStringLiteral("return \"leaked\"\n"));

    const QString folder =
        writePlugin(root.path(), QStringLiteral("split"),
                    specWith(QStringLiteral("split"), QString{},
                             QStringLiteral("    rows = require(\"ui.rows\")\n"
                                            "    twice = require(\"ui.rows\") == rows\n"
                                            "    escaped = pcall(require, \"../secret\")\n"
                                            "    absolute = pcall(require, \"/etc/passwd\")\n")));
    writeFileIn(folder, QStringLiteral("ui/rows.lua"), QStringLiteral("return { n = 3 }\n"));

    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());
    auto host = PluginHost::create(found.ordered.front());
    QVERIFY(host.has_value());
    HookRegistry hooks;
    QVERIFY((*host)->start(hooks).has_value());

    lua_State* const state = (*host)->state();
    lua_getglobal(state, "rows");
    QCOMPARE(lua_type(state, -1), LUA_TTABLE);
    lua_pop(state, 1);
    QVERIFY(globalIsTrue(**host, "twice")); // required twice, loaded once
    QVERIFY(!globalIsTrue(**host, "escaped"));
    QVERIFY(!globalIsTrue(**host, "absolute"));
}

void TestPlugins::theWatchdogCutsARunawayCallback() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(
        root.path(), QStringLiteral("spin"),
        specWith(QStringLiteral("spin"), QString{}, QStringLiteral("    while true do end\n")));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());

    const Limits tight{.instructionBudget = 200'000,
                       .deadline = std::chrono::milliseconds{5000},
                       .strikesBeforeDisable = 3};
    auto host = PluginHost::create(found.ordered.front(), tight);
    QVERIFY(host.has_value());
    HookRegistry hooks;
    const auto started = (*host)->start(hooks);
    QVERIFY(!started.has_value());
    QVERIFY(started.error().message.contains(QStringLiteral("budget")));
}

void TestPlugins::hooksAreConnectedBeforeSetupAndDieWithThePlugin() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("listener"),
                QStringLiteral("return {\n"
                               "  Id = \"listener\",\n"
                               "  Version = \"1.0\",\n"
                               "  hooks = { beacon = { fired = function(what)\n"
                               "      heard = (heard or 0) + 1\n"
                               "      last = what\n"
                               "  end } },\n"
                               "  setup = function() end,\n"
                               "}\n"));
    writePlugin(root.path(), QStringLiteral("wrong"),
                QStringLiteral("return {\n"
                               "  Id = \"wrong\",\n"
                               "  Version = \"1.0\",\n"
                               "  hooks = { beacon = { exploded = function() end } },\n"
                               "  setup = function() end,\n"
                               "}\n"));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());
    QCOMPARE(found.ordered.size(), std::size_t{2});

    Beacon beacon;
    HookRegistry hooks;
    hooks.add(QStringLiteral("beacon.fired"), [&beacon](const HookInvoker& invoke, QObject* guard) {
        QObject::connect(&beacon, &Beacon::fired, guard, [invoke](const QString& what) {
            invoke([what](lua_State* state) {
                pushQString(state, what);
                return 1;
            });
        });
    });
    QVERIFY(hooks.has(QStringLiteral("beacon.fired")));
    QCOMPARE(hooks.names(), QStringList{QStringLiteral("beacon.fired")});

    // A hook nobody offers refuses the whole plugin, and says the path the
    // author typed -- a callback that silently never fires is the failure this
    // is here to prevent.
    for (const PluginSpec& spec : found.ordered) {
        auto host = PluginHost::create(spec);
        QVERIFY(host.has_value());
        const auto started = (*host)->start(hooks);
        if (spec.id == QStringLiteral("wrong")) {
            QVERIFY(!started.has_value());
            QVERIFY(started.error().message.contains(
                QStringLiteral("there is no hook named \"beacon.exploded\"")));
            continue;
        }
        QVERIFY(started.has_value());

        beacon.fire(QStringLiteral("one"));
        beacon.fire(QStringLiteral("two"));
        QCOMPARE(globalString(**host, "last"), QStringLiteral("two"));

        // Unloading is deleting the host: the guard goes with it, and so does
        // the connection. Firing afterwards must reach nothing at all.
        host->reset();
        beacon.fire(QStringLiteral("three")); // must not reach a dead state
    }
}

void TestPlugins::strikesSwitchAPluginOff() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("angry"),
                QStringLiteral("return {\n"
                               "  Id = \"angry\",\n"
                               "  Version = \"1.0\",\n"
                               "  hooks = { beacon = { fired = function() error(\"no\") end } },\n"
                               "  setup = function() end,\n"
                               "}\n"));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());

    Beacon beacon;
    HookRegistry hooks;
    hooks.add(QStringLiteral("beacon.fired"), [&beacon](const HookInvoker& invoke, QObject* guard) {
        QObject::connect(&beacon, &Beacon::fired, guard,
                         [invoke](const QString&) { invoke(nullptr); });
    });

    auto host = PluginHost::create(found.ordered.front());
    QVERIFY(host.has_value());
    int reported = 0;
    (*host)->setErrorSink([&reported](const PluginSpec&, const aoui::emu::ScriptError& failed) {
        ++reported;
        QVERIFY(!failed.message.isEmpty());
    });
    QVERIFY((*host)->start(hooks).has_value());

    beacon.fire(QStringLiteral("x"));
    QCOMPARE((*host)->strikes(), 1);
    QVERIFY(!(*host)->disabled());
    beacon.fire(QStringLiteral("x"));
    beacon.fire(QStringLiteral("x"));
    QVERIFY((*host)->disabled());
    QCOMPARE(reported, 3);

    // Switched off means switched off: further events cost nothing and the
    // strike count stops moving.
    beacon.fire(QStringLiteral("x"));
    QCOMPARE(reported, 3);
}

void TestPlugins::theCatalogChecksArguments() {
    const CommandSpec* const add = findCommand(QStringLiteral("document.addWidget"));
    QVERIFY(add != nullptr);
    QVERIFY(findCommand(QStringLiteral("document.explode")) == nullptr);

    QVERIFY(!checkArguments(*add, {}).has_value());
    QVERIFY(checkArguments(*add, {}).error().contains(QStringLiteral("\"parent\" is required")));
    QVariantMap args{{QStringLiteral("parent"), QStringLiteral("Root")},
                     {QStringLiteral("tag"), 7}};
    QVERIFY(
        checkArguments(*add, args).error().contains(QStringLiteral("\"tag\" must be a string")));
    args[QStringLiteral("tag")] = QStringLiteral("Button");
    QVERIFY(checkArguments(*add, args).has_value());
    args[QStringLiteral("colour")] = QStringLiteral("red");
    QVERIFY(checkArguments(*add, args)
                .error()
                .contains(QStringLiteral("\"colour\" is not an argument")));

    // A handler for a name the catalog does not carry is refused: the catalog
    // is the contract, and a door with no sign is not a door.
    CommandRegistry registry;
    QVERIFY(!registry.addHandler(QStringLiteral("document.explode"),
                                 [](const QVariantMap&) { return QVariant{}; }));
    QVERIFY(registry.addHandler(QStringLiteral("document.save"),
                                [](const QVariantMap&) { return QVariant{true}; }));
    QVERIFY(registry.run(QStringLiteral("document.save"), {}).has_value());
    // Known to the catalog but not offered here answers differently from
    // unknown altogether.
    QVERIFY(
        registry
            .run(QStringLiteral("canvas.select"), {{QStringLiteral("widget"), QStringLiteral("A")}})
            .error()
            .contains(QStringLiteral("not available")));
}

void TestPlugins::aMacroRoundTripsThroughJsonAndReplays() {
    Macro macro;
    macro.name = QStringLiteral("two edits");
    macro.events.push_back({.id = QStringLiteral("canvas.select"),
                            .args = {{QStringLiteral("widget"), QStringLiteral("Root")}}});
    macro.events.push_back({.id = QStringLiteral("document.addWidget"),
                            .args = {{QStringLiteral("parent"), QStringLiteral("Root")},
                                     {QStringLiteral("tag"), QStringLiteral("Button")}}});

    const std::expected<Macro, QString> back = macroFromJson(macroToJson(macro));
    QVERIFY(back.has_value());
    QCOMPARE(back->name, macro.name);
    QCOMPARE(back->events.size(), macro.events.size());
    QCOMPARE(back->events.at(1).args.value(QStringLiteral("tag")).toString(),
             QStringLiteral("Button"));

    // A macro file naming a command this build does not have is refused on the
    // way in, so replay never has to wonder.
    QJsonObject broken = macroToJson(macro);
    QJsonArray events = broken.value(QStringLiteral("events")).toArray();
    QJsonObject bad = events.at(0).toObject();
    bad.insert(QStringLiteral("id"), QStringLiteral("document.explode"));
    events.replace(0, bad);
    broken.insert(QStringLiteral("events"), events);
    QVERIFY(!macroFromJson(broken).has_value());

    QStringList ran;
    CommandRegistry registry;
    QVERIFY(registry.addHandler(QStringLiteral("canvas.select"), [&ran](const QVariantMap& args) {
        ran.append(QStringLiteral("select ") + args.value(QStringLiteral("widget")).toString());
        return QVariant{true};
    }));
    QVERIFY(
        registry.addHandler(QStringLiteral("document.addWidget"), [&ran](const QVariantMap& args) {
            ran.append(QStringLiteral("add ") + args.value(QStringLiteral("tag")).toString());
            return QVariant{true};
        }));
    QVERIFY(replayMacro(*back, registry).has_value());
    QCOMPARE(ran, (QStringList{QStringLiteral("select Root"), QStringLiteral("add Button")}));

    // A step that refuses stops the replay and says which step it was.
    CommandRegistry refuses;
    QVERIFY(refuses.addHandler(QStringLiteral("canvas.select"), [](const QVariantMap&) {
        return std::unexpected(QStringLiteral("no addon is open"));
    }));
    const auto stopped = replayMacro(*back, refuses);
    QVERIFY(!stopped.has_value());
    QVERIFY(stopped.error().startsWith(QStringLiteral("step 1 (canvas.select)")));
}

// The oracle the milestone stands on: a macro exported as a plugin, then run as
// a plugin, makes exactly the calls that were recorded. Two independent roads
// -- the recorder's list and the printed Lua -- have to arrive at the same
// place, which is what keeps "a command's id is its Lua path" true rather than
// merely intended.
void TestPlugins::anExportedMacroMakesExactlyTheCallsItRecorded() {
    CommandRegistry registry;
    QStringList seen;
    const auto watch = [&seen](const QString& what) {
        return [&seen, what](const QVariantMap& args) -> std::expected<QVariant, QString> {
            QStringList parts;
            for (auto one = args.cbegin(); one != args.cend(); ++one)
                parts.append(one.key() + u'=' + one.value().toString());
            parts.sort();
            seen.append(what + u'(' + parts.join(u',') + u')');
            return QVariant{true};
        };
    };
    QVERIFY(registry.addHandler(QStringLiteral("canvas.select"),
                                watch(QStringLiteral("canvas.select"))));
    QVERIFY(registry.addHandler(QStringLiteral("document.addWidget"),
                                watch(QStringLiteral("document.addWidget"))));
    QVERIFY(registry.addHandler(QStringLiteral("document.setProperty"),
                                watch(QStringLiteral("document.setProperty"))));

    MacroRecorder recorder;
    registry.setRecorder(
        [&recorder](const QString& id, const QVariantMap& args) { recorder.note(id, args); });
    recorder.start(QStringLiteral("Make a button"));
    QVERIFY(registry
                .run(QStringLiteral("canvas.select"),
                     {{QStringLiteral("widget"), QStringLiteral("Root")}})
                .has_value());
    QVERIFY(registry
                .run(QStringLiteral("document.addWidget"),
                     {{QStringLiteral("parent"), QStringLiteral("Root")},
                      {QStringLiteral("tag"), QStringLiteral("Button")},
                      {QStringLiteral("name"), QStringLiteral("Quote \" and \\ inside")}})
                .has_value());
    QVERIFY(registry
                .run(QStringLiteral("document.setProperty"),
                     {{QStringLiteral("widget"), QStringLiteral("Quote \" and \\ inside")},
                      {QStringLiteral("property"), QStringLiteral("width")},
                      {QStringLiteral("value"), QStringLiteral("120")}})
                .has_value());
    const Macro macro = recorder.stop();
    QCOMPARE(macro.events.size(), std::size_t{3});

    const QStringList recorded = seen;
    seen.clear();

    const QTemporaryDir root;
    QVERIFY(root.isValid());
    writePlugin(root.path(), QStringLiteral("recorded"),
                macroToLuaPlugin(macro, QStringLiteral("recorded")));
    const ScanResult found = scanPlugins(root.path());
    QVERIFY(found.problems.empty());
    QCOMPARE(found.ordered.size(), std::size_t{1});

    auto host = PluginHost::create(found.ordered.front());
    QVERIFY(host.has_value());
    // The exported plugin puts its calls inside an action's handler, so the
    // test stands in for the action: `aoui.action.create` remembers the
    // function and the test calls it.
    lua_State* const state = (*host)->state();
    static int held = LUA_NOREF;
    held = LUA_NOREF;
    pushApiTable(state, "action");
    lua_pushcfunction(state, [](lua_State* inner) {
        luaL_checktype(inner, 2, LUA_TTABLE);
        lua_getfield(inner, 2, "onTrigger");
        held = luaL_ref(inner, LUA_REGISTRYINDEX);
        return 0;
    });
    lua_setfield(state, -2, "create");
    lua_pop(state, 1);
    installCommandApi(**host, registry);

    HookRegistry hooks;
    QVERIFY((*host)->start(hooks).has_value());
    QCOMPARE_NE(held, LUA_NOREF);
    QVERIFY((*host)->call(held).has_value());

    QCOMPARE(seen, recorded);
}

// The stubs are hand-written, so something has to keep them honest. A command
// added to the catalog without a line in meta/aoui.lua would be a function a
// plugin author's editor says does not exist -- which is worse than no stubs at
// all, because it reads as an error in their code.
void TestPlugins::everyCommandIsInTheStubs() {
    QFile stubs(QStringLiteral(":/plugins/meta/aoui.lua"));
    QVERIFY2(stubs.open(QIODevice::ReadOnly), "the stub library is not in the resources");
    const QString text = QString::fromUtf8(stubs.readAll());

    QStringList missing;
    for (const CommandSpec& command : commandCatalog()) {
        const QString id = QString(command.id);
        const qsizetype dot = id.indexOf(u'.');
        QCOMPARE_GT(dot, 0);
        // `document.addWidget` is documented as `function AouiDocument.addWidget(`.
        const QString group = id.left(dot);
        const QString wanted = QStringLiteral("function Aoui%1%2.%3(")
                                   .arg(group.left(1).toUpper(), group.mid(1), id.mid(dot + 1));
        if (!text.contains(wanted))
            missing.append(id);
    }
    QVERIFY2(
        missing.isEmpty(),
        qPrintable(
            QStringLiteral("not in meta/aoui.lua: %1").arg(missing.join(QStringLiteral(", ")))));
}

} // namespace

QTEST_MAIN(TestPlugins)
#include "test_plugins.moc"
