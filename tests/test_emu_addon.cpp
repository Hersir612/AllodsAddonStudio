// Loading a whole addon: the declared script order is honoured, a compiled
// script substitutes for the source the descriptor names, and one broken
// script neither stops the others nor hides them.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/combat_script.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/reaction_bus.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/wstring.h"
#include "io/cp1251.h"
#include "io/lua_text.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/layout.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::LogLine;

namespace {

[[nodiscard]] bool onlyRemovedWarriorApi(const std::vector<emu::ScriptError>& errors) {
    return std::ranges::all_of(errors, [](const emu::ScriptError& error) {
        return error.chunk.ends_with("ClassBar.lua") &&
               error.message == QStringLiteral("attempt to call field 'GetWarriorCombatAdvantage' (a nil value)");
    });
}

// Declares `href` as one of the addon's scripts, relative to its root.
void declareScript(model::UIAddon& addon, const std::filesystem::path& root,
                   const std::string& href) {
    model::TextRef ref;
    ref.href = href;
    const std::filesystem::path full = root / std::filesystem::path(href);
    ref.file = io::pathToUtf8(full.filename());
    ref.directory = full.parent_path();
    addon.ScriptFileRefs.push_back(ref);
}

void writeFile(const std::filesystem::path& path, const QByteArray& content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    QFile file(io::toQString(path));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}

// The widget with this name anywhere under `root`, or null. Depth-first, which
// is enough for the samples: their names are unique.
[[nodiscard]] model::Widget* findByName(model::Widget& root, std::string_view name) {
    if (root.Name == name)
        return &root;
    for (model::Widget* child : emu::WidgetRegistry::childrenOf(root))
        if (model::Widget* const found = findByName(*child, name); found != nullptr)
            return found;
    return nullptr;
}

// The middle of a widget's box, where a click on it lands.
[[nodiscard]] QPointF centreOf(AddonRuntime& runtime, const model::Widget& widget) {
    const render::Rect box = runtime.layout().rectOf(widget).value_or(render::Rect{});
    return {static_cast<qreal>(box.x + box.w * 0.5F), static_cast<qreal>(box.y + box.h * 0.5F)};
}

[[nodiscard]] QStringList textsOf(const std::vector<LogLine>& lines) {
    QStringList out;
    for (const LogLine& line : lines)
        out << line.text;
    return out;
}

// The folders a list-valued AOUI_EMU_* variable names. The build writes them
// separated by '|' -- a ';' inside a ctest ENVIRONMENT value does not survive
// CMake, and the gate once ran the first folder of each list only -- and a
// hand-set ';' list is read the same way.
[[nodiscard]] QStringList foldersIn(const QByteArray& value) {
    return QString::fromLocal8Bit(value).split(QRegularExpression(QStringLiteral("[;|]")),
                                               Qt::SkipEmptyParts);
}

class TestEmuAddon : public QObject {
    Q_OBJECT

private slots:
    void runsScriptsInDeclaredOrder();
    void keepsGoingAfterABrokenScript();
    void reportsAMissingScript();
    void aHandlerErrorNamesItsChunkInFull();
    void runsACompiledScriptDeclaredAsSource();
    void sourceEncodingIsChosenOncePerVm();
    void runsTheHelloWorldSample();
    void loadsTheClientCommonScripts();
    void commonScriptsFollowTheDescriptorsFlag();
    void explicitCommonScriptsKeepTheirPlace();
    void bootsTheReactionHandlerSample();
    void ticksTheEventHandlerSample();
    void announcesAZoneChange();
    void smokesALargeAddon();
    void runsAByteCompiledAddon();
    void aMeterTimerTicksOnACycledSequence();
    void aDamageMeterCountsAWrittenFight();
    void aBattleTextPrintsTheNumbersOfOne();
    void aBossModArmsTheModuleForTheFightItIsIn();
    void raidFramesShowWhoIsInTheRaid();
    void aSlashCommandReachesTheAddonThatOwnsIt();
    void escClosesModernUIsOwnWindowWithoutABan();
    void aBagListReadsTheBag();
    void anArtefactSwapperFindsTheArtefacts();
    void aBuildManagerDrawsTheTalentGrid();
    void aBuildManagerButtonRegistersItsDrag();
    void aClassPanelReadsItsClassPools();
    void theLegacyAnalyzerReportsItsRemovedHealingEvent();
    void aLootLogRunsOverTheAstral();
    void oneRuntimeRunsOneAddon();
    void plainStringsAreInTheAddonsEncoding();
    void customStylesFollowLoadingAndTheScriptsEncoding();
    void theSysNameIsOneStringInTheAddonsEncoding();
};

void TestEmuAddon::explicitCommonScriptsKeepTheirPlace() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    const auto common = root / "SampleCommon";
    writeFile(root / "before.lua", "LogInfo('before')");
    writeFile(common / "CoreScripts/ClassesImplementation.lua", "LogInfo('common')");
    writeFile(root / "after.lua", "LogInfo('after')");
    writeFile(root / "outside.lua", "error('outside SampleCommon')");
    model::UIAddon addon;
    addon.Name = "ExplicitCommon";
    addon.directory = root;
    declareScript(addon, root, "before.lua");
    addon.ScriptFileRefs.push_back(
        {.directory = {},
         .file = {},
         .href = "/Mods/SampleCommon/corescripts/ClassesImplementation.lua",
         .isIngame = true});
    declareScript(addon, root, "after.lua");

    for (const bool automatic : {false, true}) {
        addon.userAddonInfo.useCommonScripts = automatic;
        const auto run = AddonRuntime::create({});
        QVERIFY(run.has_value());
        const auto report = (*run)->loadAddon(addon, {.commonScriptsDir = common});
        QVERIFY(report.ok());
        QCOMPARE(report.scriptsRun, 2);
        QCOMPARE(report.commonScriptsRun, 1);
        const QStringList expected = automatic ? QStringList{"common", "before", "after"}
                                               : QStringList{"before", "common", "after"};
        QCOMPARE(textsOf((*run)->transcript()), expected);
    }

    addon.ScriptFileRefs.push_back({.directory = {},
                                    .file = {},
                                    .href = "/Mods/SampleCommon/../outside.lua",
                                    .isIngame = true});
    declareScript(addon, root, "missing.lua");
    const auto run = AddonRuntime::create({});
    QVERIFY(run.has_value());
    const auto report = (*run)->loadAddon(addon, {.commonScriptsDir = common});
    QCOMPARE(report.scriptsMissing, 2);
    QCOMPARE(report.errors.size(), std::size_t{2});
    QVERIFY(report.errors.front().message.contains(QStringLiteral("SampleCommon")));
    QCOMPARE(report.errors.back().message, QStringLiteral("script not found on disk"));
}

void TestEmuAddon::customStylesFollowLoadingAndTheScriptsEncoding() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    model::WidgetCss parent;
    parent.Selectors.push_back({.Name = "inheritedOnly", .Comment = {}, .Items = {}});
    model::WidgetCss custom;
    custom.Id = "Стиль";
    custom.Parent.target = &parent;
    custom.Selectors.push_back(
        {.Name = "header", .Comment = {}, .Items = {{.Key = "fontsize", .Value = "47"}}});
    model::UIAddon addon;
    addon.directory = root;
    addon.styleSheets.push_back({.target = &custom, .href = {}});
    const auto script = io::encodeCp1251(QStringLiteral(R"lua(
        local function listed(id)
            local result = {}
            for _, item in ipairs(common.GetCSSList(id)) do
                assert(apitype(item) == 'WString')
                local name = userMods.FromWString(item)
                assert(not result[name], 'duplicate class')
                result[name] = true
            end
            return result
        end
        assert(common.LoadCustomCss == nil)
        assert(listed().header and listed().inheritedOnly)
        local own = listed('Стиль')
        assert(own.header and own.inheritedOnly and not own.default)
        assert(not next(listed('Стиль\0other')))
    )lua"));
    QVERIFY(script.has_value());
    writeFile(root / "styles.lua", *script);
    declareScript(addon, root, "styles.lua");
    const auto run = AddonRuntime::create({});
    QVERIFY(run.has_value());
    const auto load = (*run)->loadAddon(addon);
    QVERIFY2(load.ok(), load.errors.empty() ? "" : qPrintable(load.errors.front().message));
    QCOMPARE((*run)->styles().revision(), std::size_t{1});
    QCOMPARE((*run)->styles().effective().properties(u"header").value(QStringLiteral("fontsize")),
             QStringLiteral("47"));
}

// A plain Lua string is in the addon's own encoding: the client reads a
// cp1251 script's literal «Урон» as «Урон», not as U+FFFD (TetraMeter drew
// «◆?◆?» for every Russian word of its own), and FromWString hands back
// cp1251 bytes, so a client's name equals the addon's literal of it. A UTF-8
// addon keeps UTF-8 both ways, byte for byte as before.
void TestEmuAddon::plainStringsAreInTheAddonsEncoding() {
    const QString script =
        QStringLiteral("local literal = 'Урон'\n"
                       "local w = userMods.ToWString(literal)\n"
                       "LogInfo(w)\n"
                       "LogInfo(literal)\n"
                       "assert(userMods.FromWString(w) == literal, 'round trip')\n");
    // The client's name, with a character cp1251 has no byte for.
    const QString clientName = QStringLiteral("Тестировщик ✓");
    const QString check =
        QStringLiteral("assert(userMods.FromWString(NAME) == '%1', 'from the client: ' ..\n"
                       "       userMods.FromWString(NAME))\n");

    struct Case {
        const char* label;
        QByteArray scriptBytes;
        QByteArray checkBytes;
    };
    const std::optional<QByteArray> cpScript = io::encodeCp1251(script);
    const std::optional<QByteArray> cpCheck =
        io::encodeCp1251(check.arg(QStringLiteral("Тестировщик ?")));
    QVERIFY(cpScript.has_value());
    QVERIFY(cpCheck.has_value());
    const std::vector<Case> cases = {
        {.label = "cp1251", .scriptBytes = *cpScript, .checkBytes = *cpCheck},
        {.label = "utf-8",
         .scriptBytes = script.toUtf8(),
         .checkBytes = check.arg(clientName).toUtf8()},
    };
    for (const Case& one : cases) {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path());
        writeFile(root / "main.lua", one.scriptBytes);
        model::UIAddon addon;
        addon.directory = root;
        declareScript(addon, root, "main.lua");

        const auto runtime = AddonRuntime::create({});
        QVERIFY(runtime.has_value());
        const auto report = (*runtime)->loadAddon(addon);
        QVERIFY2(report.ok(), one.label);
        QCOMPARE(textsOf((*runtime)->transcript()),
                 QStringList({QStringLiteral("Урон"), QStringLiteral("Урон")}));

        // Raw, past the run's undeclared-global guard: the client's name is
        // the test's to hand over, not a global the addon declared.
        lua_State* const L = (*runtime)->vm().state();
        lua_pushstring(L, "NAME");
        emu::pushWString(L, clientName);
        lua_rawset(L, LUA_GLOBALSINDEX);
        const auto ran = (*runtime)->vm().run(
            std::span<const char>(one.checkBytes.constData(),
                                  static_cast<std::size_t>(one.checkBytes.size())),
            "check");
        QVERIFY2(ran.has_value(), qPrintable(ran ? QString() : ran.error().message));
    }
}

// The system name is ONE string in the addon's encoding, whichever door it
// comes through: a folder named in Russian and a cp1251 script must still see
// ADDON_NAME equal to common.GetAddonSysName() -- the CoreScripts redeclare the
// one from the other, WidgetCore holds widget:GetAddonName() to it, and an
// addon knows its own Esc CLOSE by it -- and its own literal of the name.
void TestEmuAddon::theSysNameIsOneStringInTheAddonsEncoding() {
    const QString script = QStringLiteral(
        "local sys = common.GetAddonSysName()\n"
        "assert(sys == 'UserAddon/Помощник', 'the literal: ' .. sys)\n"
        "assert(ADDON_NAME == sys, 'ADDON_NAME: ' .. ADDON_NAME)\n"
        "assert(mainForm:GetAddonName() == sys, 'the widget: ' .. mainForm:GetAddonName())\n"
        "assert(mainForm:GetDebugInfo():find(sys, 1, true), mainForm:GetDebugInfo())\n"
        "assert(common.GetAddonInfo(ADDON_NAME), 'GetAddonInfo(ADDON_NAME)')\n"
        "LogInfo('same')\n");
    const std::optional<QByteArray> cpScript = io::encodeCp1251(script);
    QVERIFY(cpScript.has_value());
    for (const QByteArray& bytes : {*cpScript, script.toUtf8()}) {
        const QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = io::toPath(tmp.path()) / std::filesystem::path(u8"Помощник");
        writeFile(root / "main.lua", bytes);
        model::UIAddon addon;
        addon.Name = "Helper";
        addon.directory = root;
        auto form = std::make_unique<model::WidgetForm>();
        form->Name = "MainForm";
        addon.Form.target = form.get();
        declareScript(addon, root, "main.lua");

        const auto runtime = AddonRuntime::create({});
        QVERIFY(runtime.has_value());
        const auto report = (*runtime)->loadAddon(addon);
        QVERIFY2(report.errors.empty(),
                 qPrintable(report.errors.empty() ? QString() : report.errors.front().message));
        QCOMPARE(textsOf((*runtime)->transcript()).back(), QStringLiteral("same"));
    }
}

void TestEmuAddon::runsScriptsInDeclaredOrder() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());

    // Names chosen so alphabetical order differs from the declared one: the
    // client runs ScriptFileRefs top to bottom and addons depend on it.
    writeFile(root / "Scripts" / "c.lua", "LogInfo('first')\n");
    writeFile(root / "Scripts" / "a.lua", "LogInfo('second')\n");
    writeFile(root / "Scripts" / "b.lua", "LogInfo('third')\n");

    model::UIAddon addon;
    addon.directory = root;
    for (const char* const href : {"Scripts/c.lua", "Scripts/a.lua", "Scripts/b.lua"})
        declareScript(addon, root, href);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QVERIFY(report.ok());
    QCOMPARE(report.scriptsRun, 3);
    QCOMPARE(textsOf((*runtime)->transcript()),
             QStringList({QStringLiteral("first"), QStringLiteral("second"),
                          QStringLiteral("third")}));
}

void TestEmuAddon::keepsGoingAfterABrokenScript() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    writeFile(root / "ok.lua", "LogInfo('before')\n");
    writeFile(root / "bad.lua", "LogInfo('during')\nerror('boom')\n");
    writeFile(root / "after.lua", "LogInfo('after')\n");

    model::UIAddon addon;
    addon.directory = root;
    for (const char* const href : {"ok.lua", "bad.lua", "after.lua"})
        declareScript(addon, root, href);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QVERIFY(!report.ok());
    QCOMPARE(report.scriptsRun, 2);
    QCOMPARE(report.errors.size(), std::size_t(1));
    QCOMPARE(report.errors.at(0).line, 2);
    QVERIFY(report.errors.at(0).message.contains(QStringLiteral("boom")));
    // Output produced before the failure survives, and the next script still ran.
    QCOMPARE(textsOf((*runtime)->transcript()),
             QStringList({QStringLiteral("before"), QStringLiteral("during"),
                          QStringLiteral("after")}));
}

void TestEmuAddon::reportsAMissingScript() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());

    model::UIAddon addon;
    addon.directory = root;
    declareScript(addon, root, "Gone.lua");

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QCOMPARE(report.scriptsMissing, 1);
    QCOMPARE(report.scriptsRun, 0);
    QCOMPARE(report.errors.size(), std::size_t(1));
}

// A handler raises where the caller cannot name: the bus called "on EVENT_X",
// and the only name in hand is the one LuaJIT put in the message -- cut to
// LUA_IDSIZE, keeping the TAIL. Report that and the record depends on how long
// this machine's absolute path happens to be, which is how six such fragments
// reached the checked-in corpus baseline. The run knows what it loaded, so the
// name is spelled from that.
void TestEmuAddon::aHandlerErrorNamesItsChunkInFull() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());

    // Long on purpose: LuaJIT leaves a name alone until it passes LUA_IDSIZE.
    const std::string href =
        "Scripts/a-directory-with-quite-a-long-name/and-one-more-below-it/handler.lua";
    writeFile(root / std::filesystem::path(href),
              "common.RegisterEventHandler(function() error('boom') end, 'EVENT_X')\n"
              "common.SendEvent('EVENT_X')\n");

    model::UIAddon addon;
    addon.directory = root;
    declareScript(addon, root, href);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QVERIFY(report.ok());

    const std::string full = io::pathToUtf8(root / std::filesystem::path(href));
    // Without this the test proves nothing: a name Lua did not cut needs no
    // spelling out, and the assertion below would hold either way.
    constexpr std::size_t kLuaIdSize = 60;
    QCOMPARE_GT(full.size(), kLuaIdSize);

    (*runtime)->step(1); // the addon's own SendEvent arrives on the next frame
    const std::vector<emu::ScriptError> errors = (*runtime)->handlerErrors();
    QCOMPARE(errors.size(), std::size_t(1));
    QVERIFY(errors.front().message.contains(QStringLiteral("boom")));
    QCOMPARE(errors.front().chunk, full);
}

void TestEmuAddon::sourceEncodingIsChosenOncePerVm() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    model::UIAddon addon;
    addon.directory = root;
    writeFile(root / "ascii.lua", "-- ASCII only\n");
    declareScript(addon, root, "ascii.lua");

    using io::LuaEncoding;
    const auto check = [&](std::optional<LuaEncoding> requested, LuaEncoding expected,
                           const QStringList& mixed) {
        const auto runtime = AddonRuntime::create({});
        QVERIFY(runtime);
        const auto report = (*runtime)->loadAddon(addon, {.luaMode = {.requested = requested}});
        QVERIFY(report.ok());
        QCOMPARE(emu::scriptEncoding((*runtime)->vm().state()), expected);
        QCOMPARE(report.mixedEncodingFiles, mixed);
        const auto& header = (*runtime)->journal().header();
        QCOMPARE(header.luaMode.requested, requested);
        QCOMPARE(header.luaMode.effective, std::optional{expected});
    };
    check(std::nullopt, LuaEncoding::Utf8, {});
    check(LuaEncoding::Cp1251, LuaEncoding::Cp1251, {});
    const auto cp = io::encodeCp1251(QStringLiteral("-- Привет\n"));
    QVERIFY(cp);
    writeFile(root / "ru.lua", *cp);
    declareScript(addon, root, "ru.lua");
    check(std::nullopt, LuaEncoding::Cp1251, {});
    check(LuaEncoding::Utf8, LuaEncoding::Utf8, {});
    writeFile(root / "utf.lua", QStringLiteral("-- Ёжик\n").toUtf8());
    declareScript(addon, root, "utf.lua");
    const QStringList mixed{QStringLiteral("utf8: utf.lua"), QStringLiteral("cp1251: ru.lua")};
    check(std::nullopt, LuaEncoding::Cp1251, mixed);
    check(LuaEncoding::Utf8, LuaEncoding::Utf8, mixed);
}

void TestEmuAddon::runsACompiledScriptDeclaredAsSource() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());

    // Produce a dump and stamp the game's private version byte on it, so this
    // is the same shape as a published addon: descriptor says .lua, disk has
    // .luac, and the bytes are not something this VM emitted verbatim.
    const auto scratch = emu::LuaVm::create();
    QVERIFY(scratch.has_value());
    QCOMPARE_EQ(luaL_loadstring((*scratch)->state(), "LogInfo('from bytecode')"), 0);
    std::vector<char> dump;
    const auto writer = [](lua_State*, const void* p, std::size_t sz, void* ud) {
        auto* const sink = static_cast<std::vector<char>*>(ud);
        const std::span<const char> chunk{static_cast<const char*>(p), sz};
        sink->insert(sink->end(), chunk.begin(), chunk.end());
        return 0;
    };
    QCOMPARE(lua_dump((*scratch)->state(), writer, &dump), 0);
    constexpr int kVersionOffset = 3;
    dump.at(kVersionOffset) = static_cast<char>(0xa1);
    writeFile(root / "Compiled.luac", QByteArray(dump.data(), static_cast<qsizetype>(dump.size())));

    model::UIAddon addon;
    addon.directory = root;
    declareScript(addon, root, "Compiled.lua"); // the source is absent, as shipped

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QVERIFY2(report.ok(), report.errors.empty() ? "" : qPrintable(report.errors.at(0).message));
    QCOMPARE(textsOf((*runtime)->transcript()), QStringList({QStringLiteral("from bytecode")}));
    QCOMPARE(emu::scriptEncoding((*runtime)->vm().state()), io::LuaEncoding::Utf8);
    const auto forced = AddonRuntime::create({});
    QVERIFY(forced);
    QVERIFY((*forced)->loadAddon(addon, {.luaMode = {.requested = io::LuaEncoding::Cp1251}}).ok());
    QCOMPARE(emu::scriptEncoding((*forced)->vm().state()), io::LuaEncoding::Cp1251);
}

// Opt-in: point AOUI_EMU_SAMPLES at the client's SampleAddons folder. The
// simplest official sample needs nothing but LogInfo, so it is the first rung
// of the acceptance ladder.
void TestEmuAddon::runsTheHelloWorldSample() {
    const QByteArray samples = qgetenv("AOUI_EMU_SAMPLES");
    if (samples.isEmpty())
        QSKIP("set AOUI_EMU_SAMPLES to the official SampleAddons folder");
    const auto root = io::toPath(QString::fromLocal8Bit(samples)) / "SampleHelloWorld";
    QVERIFY(QDir(io::toQString(root)).exists());

    model::UIAddon addon;
    addon.directory = root;
    declareScript(addon, root, "ScriptHelloWorld.lua");

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    QVERIFY2(report.ok(), report.errors.empty() ? "" : qPrintable(report.errors.at(0).message));
    QCOMPARE(textsOf((*runtime)->transcript()), QStringList({QStringLiteral("Hello world!")}));
}

// Opt-in probe: point AOUI_EMU_COMMON at the client's SampleCommon folder.
// The whole design rests on loading those scripts verbatim instead of
// reimplementing TWidget/Class/advEvent in C++, so this reports how far the
// host surface currently carries them.
void TestEmuAddon::loadsTheClientCommonScripts() {
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (common.isEmpty())
        QSKIP("set AOUI_EMU_COMMON to the client's SampleCommon folder");
    const auto root = io::toPath(QString::fromLocal8Bit(common));

    model::UIAddon addon;
    addon.Name = "CommonProbe";
    addon.directory = root;
    auto form = std::make_unique<model::WidgetForm>();
    form->Name = "MainForm";
    addon.Form.target = form.get();

    for (const char* const href : {"CoreScripts/AddonBase.lua",
                                   "CoreScripts/AddonBaseUserMods.lua",
                                   "CoreScripts/ClassesImplementation.lua",
                                   "CoreScripts/WidgetCoreUserMods.lua",
                                   "CoreScripts/WidgetBaseClasses.lua",
                                   "CoreScripts/AdvancedHandlersUserMods.lua"})
        declareScript(addon, root, href);

    // A named child, so the TWidget tree has something to expose.
    auto panel = std::make_unique<model::WidgetPanel>();
    panel->Name = "Panel";
    form->Children.push_back(model::Ref<model::Widget>{.target = panel.get(), .href = {}});

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(addon);
    for (const emu::ScriptError& error : report.errors)
        qInfo().noquote() << QString::fromStdString(error.chunk) << error.line << error.message;
    qInfo() << "common scripts run:" << report.scriptsRun << "of" << 6;
    QCOMPARE(report.scriptsRun, 6);

    // The payoff: WidgetCore replaced the raw form with its TWidget tree, so
    // the whole class/reaction layer above it is the client's own code running
    // on our native widgets -- none of it reimplemented here.
    const QByteArray probe =
        "assert(IsTWidget(mainForm), 'mainForm is not a TWidget')\n"
        "assert(mainForm.wtPanel ~= nil, 'named child missing from the tree')\n"
        "assert(mainForm.wtPanel:GetName() == 'Panel')\n"
        "assert(type(Class) == 'function', 'the class system did not load')\n"
        "assert(advWidgetBasicElement ~= nil, 'the widget base classes did not load')\n"
        "LogInfo('twidget ok')\n";
    const auto ran = (*runtime)->vm().run(std::span<const char>(probe),
                                          "twidget-probe");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));
}

// Opt-in: the third rung of the ladder, and the first real one. Needs both
// AOUI_EMU_SAMPLES and AOUI_EMU_COMMON. The addon's own script does
// `reactionDemo( mainForm.wtMainPanel ):Init()`, so everything has to be in
// place at once: the form loaded from XDB, the TWidget tree over it, the
// client's class system, and the widget base classes.
// The client loads its CoreScripts for an addon that ASKED for them and for
// nobody else -- `useCommonScripts` in the descriptor, reported back by
// common.GetAddonInfo. The emulator used to load them for everyone, which put
// every published addon in an environment the game never gives it: none of the
// four in the corpus declare the flag, and the samples all set it to true.
void TestEmuAddon::commonScriptsFollowTheDescriptorsFlag() {
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (common.isEmpty())
        QSKIP("set AOUI_EMU_COMMON to the client's SampleCommon folder");
    const auto commonDir = io::toPath(QString::fromLocal8Bit(common));

    const auto run = [&commonDir](std::optional<bool> flag) {
        model::UIAddon addon;
        addon.Name = "FlagProbe";
        addon.userAddonInfo.useCommonScripts = flag;
        auto form = std::make_unique<model::WidgetForm>();
        form->Name = "MainForm";
        addon.Form.target = form.get();

        auto runtime = AddonRuntime::create({});
        Q_ASSERT(runtime.has_value());
        const emu::LoadReport report = (*runtime)->loadAddon(addon, {.commonScriptsDir = commonDir});
        // Whether the TWidget layer exists is the observable difference, and it
        // is what an addon written against the raw API would trip over.
        const QByteArray probe = "LogInfo(tostring(IsTWidget ~= nil))\n";
        static_cast<void>((*runtime)->vm().run(
            std::span<const char>(probe), "probe"));
        const QStringList said = textsOf((*runtime)->transcript());
        return std::pair{report.commonScriptsRun, said.isEmpty() ? QString() : said.back()};
    };

    // Absent means no: a published addon gets the native layer only.
    const auto [missingRuns, missingSaid] = run(std::nullopt);
    QCOMPARE(missingRuns, 0);
    QCOMPARE(missingSaid, QStringLiteral("false"));

    const auto [offRuns, offSaid] = run(false);
    QCOMPARE(offRuns, 0);
    QCOMPARE(offSaid, QStringLiteral("false"));

    // And an addon that asks gets them, which is what the official samples do.
    const auto [onRuns, onSaid] = run(true);
    QVERIFY2(onRuns > 0, "an addon that asked for the common scripts did not get them");
    QCOMPARE(onSaid, QStringLiteral("true"));
}

void TestEmuAddon::bootsTheReactionHandlerSample() {
    const QByteArray samples = qgetenv("AOUI_EMU_SAMPLES");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (samples.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_SAMPLES and AOUI_EMU_COMMON");

    const auto root = io::toPath(QString::fromLocal8Bit(samples)) / "SampleReactionHandler";
    io::Project project{root};
    auto* const addon = dynamic_cast<model::UIAddon*>(
        project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(QString::fromLocal8Bit(common))});
    for (const emu::ScriptError& error : report.errors)
        qInfo().noquote() << QString::fromStdString(error.chunk) << error.line << error.message;
    QVERIFY(report.errors.empty());
    QCOMPARE(report.commonScriptsRun, 9);
    QCOMPARE(report.scriptsRun, 2);

    // The addon built its object over the form's panel, so the whole chain
    // held: XDB -> TWidget -> Class() -> advWidgetBasicElement:Init().
    const QByteArray probe =
        "assert(IsTWidget(mainForm.wtMainPanel), 'the panel is not a TWidget')\n"
        "assert(reactionDemo ~= nil, 'the addon class did not register')\n"
        "assert(mainForm.wtMainPanel.wtButtonExecute ~= nil, 'the button is missing')\n";
    const auto ran = (*runtime)->vm().run(std::span<const char>(probe),
                                          "reaction-probe");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));

    // The stub wall has nothing left to announce for this sample: everything it
    // touches on the way up is implemented.
    QStringList notices;
    for (const emu::LogLine& line : (*runtime)->transcript())
        notices << line.text;
    QCOMPARE(notices, QStringList());

    // ---- the fourth rung: the sample's own reactions --------------------
    const model::Widget* const panel = findByName(*(*runtime)->sandboxForm(), "MainPanel");
    const model::Widget* const button = findByName(*(*runtime)->sandboxForm(), "ButtonExecute");
    QVERIFY(panel != nullptr);
    QVERIFY(button != nullptr);

    // advWidgetBasicElement:Init() hid the window, so nothing answers a click
    // yet -- the active reactions are registered only once it is activated.
    QVERIFY(!(*runtime)->click(static_cast<float>(centreOf(**runtime, *button).x()),
                               static_cast<float>(centreOf(**runtime, *button).y())));

    // The keyboard bind the form declares is the sample's way in: it toggles
    // the window, which shows it and registers the active reactions.
    QVERIFY((*runtime)->pressBind("usermods_01"));
    QVERIFY(panel->Visible.value_or(false));

    // Clicking the button moves the window by exactly one step of 25 virtual
    // units on both axes -- asserted as a relative shift, since where the
    // window starts is the sample's business, not ours.
    const render::Rect before = *(*runtime)->layout().rectOf(*panel);
    const QPointF hit = centreOf(**runtime, *button);
    QVERIFY((*runtime)->click(static_cast<float>(hit.x()), static_cast<float>(hit.y())));
    const render::Rect after = *(*runtime)->layout().rectOf(*panel);
    QCOMPARE(after.x - before.x, 25.0F);
    QCOMPARE(after.y - before.y, 25.0F);
    QCOMPARE(after.w, before.w);
    QCOMPARE(after.h, before.h);

    // Hovering the button runs the sample's CallTooltip -> AssembleTooltip,
    // which reads its texts out of the descriptor's "Tip" group and asks for a
    // tooltip anchored on the button's own rectangle.
    const QPointF over = centreOf(**runtime, *button);
    (*runtime)->moveCursor(static_cast<float>(over.x()), static_cast<float>(over.y()));
    const emu::TooltipRequest& tip = (*runtime)->tooltip();
    QVERIFY(tip.active);
    QCOMPARE(tip.name, QString::fromUtf8("Заголовок тултипа"));
    QVERIFY(tip.description.startsWith(QString::fromUtf8("При нажатии")));
    QVERIFY(tip.rect.has_value());
    const render::Rect buttonBox = *(*runtime)->layout().rectOf(*button);
    QCOMPARE(tip.rect->x, buttonBox.x);
    QCOMPARE(tip.rect->y, buttonBox.y);
    QCOMPARE(tip.rect->w, buttonBox.w);
    QCOMPARE(tip.rect->h, buttonBox.h);

    // Moving off it takes the tooltip down again.
    (*runtime)->moveCursor(1.0F, 1.0F);
    QVERIFY(!(*runtime)->tooltip().active);
    QVERIFY((*runtime)->handlerErrors().empty());
}

// Opt-in: the second rung. The sample subscribes through the client's advEvent
// layer, so this exercises the whole chain -- common scripts, our event bus,
// and the virtual clock driving EVENT_SECOND_TIMER.
void TestEmuAddon::ticksTheEventHandlerSample() {
    const QByteArray samples = qgetenv("AOUI_EMU_SAMPLES");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (samples.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_SAMPLES and AOUI_EMU_COMMON");

    const auto root = io::toPath(QString::fromLocal8Bit(samples)) / "SampleEventHandler";
    io::Project project{root};
    auto* const addon =
        dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(QString::fromLocal8Bit(common))});
    for (const emu::ScriptError& error : report.errors)
        qInfo().noquote() << QString::fromStdString(error.chunk) << error.line << error.message;
    QVERIFY(report.errors.empty());

    const int atStart = static_cast<int>((*runtime)->transcript().size());
    for (int frame = 0; frame < 5 * 30; ++frame) // five seconds at 30 fps
        (*runtime)->step(33);

    int ticks = 0;
    for (const emu::LogLine& line : (*runtime)->transcript())
        if (line.text.contains(QStringLiteral("SampleEventHandler tick")))
            ++ticks;
    QVERIFY(!(*runtime)->transcript().empty());
    QCOMPARE(atStart, 1); // the addon's own "started" line
    QCOMPARE(ticks, 4);   // 5s of virtual time at 33ms steps crosses four boundaries
}

// Opt-in: the world rung. SampleZoneAnnounce is the official sample that reacts
// to the game rather than to its own window -- it waits for a zone change, asks
// the cartographer where it is now, and writes the sub-zone into its text view.
// Nothing here is faked: the fixture supplies the zone, the knob sends the
// event the client sends, and the sample's own class does the rest.
void TestEmuAddon::announcesAZoneChange() {
    const QByteArray samples = qgetenv("AOUI_EMU_SAMPLES");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (samples.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_SAMPLES and AOUI_EMU_COMMON");

    const auto root = io::toPath(QString::fromLocal8Bit(samples)) / "SampleZoneAnnounce";
    io::Project project{root};
    auto* const addon =
        dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto report = (*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(QString::fromLocal8Bit(common))});
    for (const emu::ScriptError& error : report.errors)
        qInfo().noquote() << QString::fromStdString(error.chunk) << error.line << error.message;
    QVERIFY(report.errors.empty());
    // Loading it needs the whole world layer to be in place already: the sample
    // asks common.GetAddonInfo about the system addon it replaces before it
    // does anything else. Nothing on the API wall answered, either.
    QCOMPARE(textsOf((*runtime)->transcript()), QStringList());

    emu::WorldHost* const world = (*runtime)->world();
    QVERIFY(world != nullptr);
    world->setZone(QString::fromUtf8("Тенебра"), QString::fromUtf8("Гавань"));
    (*runtime)->step(1000); // a full virtual second, so the timers fire too

    // The sub-zone reached the text view through the sample's SetVal, which is
    // what the canvas draws.
    const model::Widget* const announce = findByName(*(*runtime)->sandboxForm(), "Announce");
    QVERIFY(announce != nullptr);
    QCOMPARE((*runtime)->textHook()(*announce, QStringLiteral("value")),
             QString::fromUtf8("Гавань"));
    QVERIFY((*runtime)->handlerErrors().empty());

    // A zone without a sub-zone announces the zone itself, as the sample's own
    // fallback says it should.
    world->setZone(QString::fromUtf8("Астрал"), QString());
    (*runtime)->step(1000); // a full virtual second, so the timers fire too
    QCOMPARE((*runtime)->textHook()(*announce, QStringLiteral("value")),
             QString::fromUtf8("Астрал"));
}

// Opt-in: whole real addons, pointed at by AOUI_EMU_ADDON (one path, or several
// separated by '|' or ';', see foldersIn). Samples exercise one thing each; a shipped addon of eighty
// scripts is what says whether the emulator is usable at all, and four of them
// together is the corpus this milestone was measured against.
//
// What is asserted is deliberately coarse -- every script loads and no handler
// raises -- because the interesting output is the list of unimplemented calls it
// prints, which is the work list for whatever comes next. Script-level failures
// are NOT asserted away either: an addon may be reaching for the client's stock
// interface, or have a bug of its own, and both are worth reading rather than
// hiding.
void TestEmuAddon::smokesALargeAddon() {
    const QByteArray addonDirs = qgetenv("AOUI_EMU_ADDON");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (addonDirs.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_ADDON ('|'- or ';'-separated) and AOUI_EMU_COMMON");

    const QStringList paths = foldersIn(addonDirs);
    for (const QString& path : paths) {
        const auto root = io::toPath(path);
        qInfo().noquote() << "=== " << path;
        io::Project project{root};
        auto* const addon =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY2(addon != nullptr, qPrintable(path));

        const auto runtime = AddonRuntime::create({});
        QVERIFY(runtime.has_value());
        const auto report = (*runtime)->loadAddon(
            *addon, {.commonScriptsDir = io::toPath(QString::fromLocal8Bit(common))});
        for (const emu::ScriptError& error : report.errors) {
            qInfo().noquote() << "load:" << QString::fromStdString(error.chunk) << error.line
                              << error.message;
            for (const QString& frame :
                 error.traceback.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                qInfo().noquote() << "   " << frame.trimmed();
        }
        qInfo() << "scripts:" << report.scriptsRun
                << "widgets unshared:" << report.widgetsUnshared;
        // Every declared script is on disk and ran.
        QCOMPARE(report.scriptsMissing, 0);
        QCOMPARE_GT(report.scriptsRun, 0);

        // Two virtual seconds: the client's AceAddon layer enables an addon on
        // the first EVENT_SECOND_TIMER, so a shorter run never reaches the half
        // of the addon that matters (30 frames of 33 ms do not make a second).
        for (int frame = 0; frame < 60; ++frame)
            (*runtime)->step(33);

        QStringList unimplemented;
        for (const emu::LogLine& line : (*runtime)->transcript())
            if (line.text.startsWith(QStringLiteral("not implemented")))
                unimplemented << line.text.section(QLatin1Char(':'), 1).trimmed();
        qInfo().noquote() << "unimplemented:" << unimplemented.join(QStringLiteral(", "));
        // Whatever else the corpus still asks the emulator for, a container is
        // no longer part of it: a list an addon builds at runtime is modelled,
        // scrolled and laid out. The rest of the wall stays a printed list --
        // this is the one entry that is now a promise.
        for (const QString& name : unimplemented)
            QVERIFY2(!name.startsWith(QStringLiteral("ScrollableContainerSafe:")),
                     qPrintable(path + QStringLiteral(": ") + name));

        for (const emu::ScriptError& error : (*runtime)->handlerErrors())
            qInfo().noquote() << "handler:" << error.message;
        QVERIFY2(onlyRemovedWarriorApi((*runtime)->handlerErrors()), qPrintable(path));
    }
}

// Opt-in: the two byte-compiled addons, pointed at by AOUI_EMU_UNIVERSE
// (a list, see foldersIn). Neither ships a source tree the emulator reads -- every
// script is a stripped LuaJIT dump -- so this is the rung that says a run works
// on what a player actually installs.
//
// Stricter than the corpus smoke above on purpose: these two are the milestone's
// own subjects, and what is promised about them is that they LOAD CLEAN and ask
// the emulator for nothing it cannot answer. Neither asks for the client's
// CoreScripts (useCommonScripts is false in both descriptors), so none are
// configured here.
void TestEmuAddon::runsAByteCompiledAddon() {
    const QByteArray addonDirs = qgetenv("AOUI_EMU_UNIVERSE");
    if (addonDirs.isEmpty())
        QSKIP("set AOUI_EMU_UNIVERSE to Universe and/or UniverseMeter ('|'- or ';'-separated)");

    const QStringList paths = foldersIn(addonDirs);
    for (const QString& path : paths) {
        const auto root = io::toPath(path);
        qInfo().noquote() << "=== " << path;
        io::Project project{root};
        auto* const addon =
            dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
        QVERIFY2(addon != nullptr, qPrintable(path));

        const auto runtime = AddonRuntime::create({});
        QVERIFY(runtime.has_value());
        const emu::LoadReport report = (*runtime)->loadAddon(*addon);
        for (const emu::ScriptError& error : report.errors)
            qInfo().noquote() << "load:" << QString::fromStdString(error.chunk) << error.message;
        QCOMPARE(report.scriptsMissing, 0);
        QVERIFY2(report.errors.empty(), qPrintable(path));

        for (int frame = 0; frame < 60; ++frame) // two virtual seconds, as above
            (*runtime)->step(33);

        QStringList unimplemented;
        for (const emu::LogLine& line : (*runtime)->transcript())
            if (line.kind == emu::LogLine::Kind::Unimplemented)
                unimplemented << line.subject;
        unimplemented.removeDuplicates();
        QVERIFY2(unimplemented.isEmpty(),
                 qPrintable(path + QStringLiteral(": ") + unimplemented.join(u", ")));

        for (const emu::ScriptError& error : (*runtime)->handlerErrors())
            qInfo().noquote() << "handler:" << error.message;
        QVERIFY2((*runtime)->handlerErrors().empty(), qPrintable(path));
    }
}

// UniverseMeter has no timer of its own: its whole refresh -- every number the
// meter shows -- hangs off ONE cycled fade on a widget called Timer, asking for
// EVENT_EFFECT_SEQUENCE_STEP every FastUpdateInterval (0.2 s). A run that
// neither cycled a sequence nor sent the step events loaded the meter clean
// and then never refreshed it. The probe listens exactly as the meter's OnTimer
// does -- owner and ET_FADE -- beside it.
void TestEmuAddon::aMeterTimerTicksOnACycledSequence() {
    const QByteArray addonDirs = qgetenv("AOUI_EMU_UNIVERSE");
    const QStringList paths =
        foldersIn(addonDirs).filter(QRegularExpression(QStringLiteral("UniverseMeter/?$")));
    if (paths.isEmpty())
        QSKIP("set AOUI_EMU_UNIVERSE to include the UniverseMeter folder");

    const auto root = io::toPath(paths.front());
    io::Project project{root};
    auto* const addon =
        dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);
    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    QVERIFY((*runtime)->loadAddon(*addon).errors.empty());
    for (int frame = 0; frame < 30; ++frame)
        (*runtime)->step(33);

    const QByteArray probe =
        "local timer = mainForm:GetChildUnchecked('Timer', false)\n"
        "Global('probeTicks', 0)\n"
        "common.RegisterEventHandler(function(p)\n"
        "  if p.effectType == ET_FADE and p.wtOwner == timer then\n"
        "    probeTicks = probeTicks + 1\n"
        "  end\n"
        "end, 'EVENT_EFFECT_SEQUENCE_STEP')\n";
    QVERIFY((*runtime)->vm().run(std::span<const char>(probe), "probe"));
    for (int frame = 0; frame < 30; ++frame) // one virtual second, near enough
        (*runtime)->step(33);

    lua_State* const L = (*runtime)->vm().state();
    lua_getglobal(L, "probeTicks");
    const lua_Integer ticks = lua_tointeger(L, -1);
    lua_pop(L, 1);
    // 990 ms at 200 a lap: four or five laps end inside it, depending on where
    // in a lap the window opened. Zero is what the run used to say.
    QVERIFY2(ticks >= 4 && ticks <= 5, qPrintable(QString::number(ticks)));
    QVERIFY((*runtime)->handlerErrors().empty());
}

namespace {

// A run of `addon` against the shipped dummy fight, stepped long enough for the
// whole scenario to happen. Shared by the two rungs below.
[[nodiscard]] std::unique_ptr<AddonRuntime> fightWith(const QString& addonPath,
                                                      const QString& common,
                                                      io::Project& project,
                                                      model::UIAddon*& addon) {
    const auto root = io::toPath(addonPath);
    addon = dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    if (addon == nullptr)
        return nullptr;

    QFile fixture(QStringLiteral(":/emu/world_default.json"));
    QFile fight(QStringLiteral(":/emu/scenario_dummy.json"));
    if (!fixture.open(QIODevice::ReadOnly) || !fight.open(QIODevice::ReadOnly))
        return nullptr;
    const auto world = emu::WorldFixture::fromJson(fixture.readAll());
    const auto script = emu::CombatScript::fromJson(fight.readAll());
    if (!world.has_value() || !script.has_value())
        return nullptr;

    auto runtime = AddonRuntime::create({});
    if (!runtime)
        return nullptr;
    static_cast<void>((*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(common), .world = *world}));
    if (!(*runtime)->playScenario(*script))
        return nullptr;
    // The fight is ~37 virtual seconds; 1200 frames of 33 ms is a little over
    // 39, so it runs to its end and the addon gets a second or two after it.
    for (int frame = 0; frame < 1200; ++frame)
        (*runtime)->step(33);
    return std::move(*runtime);
}

} // namespace

// The rung this whole milestone was built for. A damage meter that loads is
// worth nothing on its own -- the question is whether it COUNTED, and until
// there was a fight to count there was no way to ask.
//
// It also guards the interning of ids: a meter keeps its roster as `t[id]`, and
// Lua compares userdata keys by address, so a fresh handle per call made every
// one of those lookups answer nil. The symptom was exactly this case failing
// with a total of zero and no error anywhere.
void TestEmuAddon::aDamageMeterCountsAWrittenFight() {
    const QByteArray path = qgetenv("AOUI_EMU_MDM");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_MDM to the ModernDamageMeter folder and AOUI_EMU_COMMON");

    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    model::UIAddon* addon = nullptr;
    const auto runtime = fightWith(QString::fromLocal8Bit(path),
                                   QString::fromLocal8Bit(common), project, addon);
    QVERIFY(runtime != nullptr);
    QVERIFY(runtime->handlerErrors().empty());

    // Asked of the addon itself, in its own terms: the parser opened a fight
    // and its damage container holds the avatar with a non-zero total.
    const QByteArray probe =
        "assert(MDM and MDM.parser, 'the meter never built its parser')\n"
        "local segments = MDM.parser:GetSegments()\n"
        "local combat = MDM.parser.combat or segments:GetCurrent()\n"
        "assert(combat, 'no fight was opened')\n"
        "local container = combat:DamageContainer()\n"
        "local total = 0\n"
        "for _, actor in ipairs(container._ActorTable or {}) do\n"
        "  total = total + (actor.total or 0)\n"
        "end\n"
        "LogInfo('damage ' .. tostring(total))\n"
        // The exact arithmetic of scenario_dummy.json, and not a threshold:
        //   40 hits cycling 742/1180/655/2310/903  = 8 x 5790 = 46320
        //    8 crits cycling 2984/3520             = 4 x 6504 = 26016
        //   24 hits back, cycling 318/505/210      = 8 x 1033 =  8264
        // A meter that misses hits comes in under it; one that counts a
        // creature twice comes in at exactly double, which is what the
        // un-interned ids used to produce. Floats, so a unit of slack.
        "assert(math.abs(total - 80600) < 1,\n"
        "       'the meter made it ' .. tostring(total) .. ', the fight was 80600')\n";
    const auto ran = runtime->vm().run(std::span<const char>(probe),
                                       "meter-probe");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));
    qInfo().noquote() << textsOf(runtime->transcript()).back();
}

// And the rung beside it: a battle text has nothing to say about a still world,
// and something to say about a fight. Measured as widgets it wrote text into,
// which is the same number the run report carries.
void TestEmuAddon::aBattleTextPrintsTheNumbersOfOne() {
    const QByteArray path = qgetenv("AOUI_EMU_MSBT");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_MSBT to the ModernScrollingBattleText folder and AOUI_EMU_COMMON");

    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    model::UIAddon* addon = nullptr;
    const auto runtime = fightWith(QString::fromLocal8Bit(path),
                                   QString::fromLocal8Bit(common), project, addon);
    QVERIFY(runtime != nullptr);
    QVERIFY(runtime->handlerErrors().empty());
    qInfo() << "widgets written:" << runtime->textValues().widgetsWritten();
    // A still run writes three; a fight writes the numbers as well.
    QCOMPARE_GT(runtime->textValues().widgetsWritten(), 3);
}

namespace {

// The same, over the raid fixture and the boss fight that names its abilities.
[[nodiscard]] std::unique_ptr<AddonRuntime> raidFightWith(const QString& addonPath,
                                                          const QString& common,
                                                          io::Project& project) {
    const auto root = io::toPath(addonPath);
    auto* const addon =
        dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    if (addon == nullptr)
        return nullptr;

    QFile fixture(QStringLiteral(":/emu/world_raid.json"));
    QFile fight(QStringLiteral(":/emu/scenario_raidboss.json"));
    if (!fixture.open(QIODevice::ReadOnly) || !fight.open(QIODevice::ReadOnly))
        return nullptr;
    const auto world = emu::WorldFixture::fromJson(fixture.readAll());
    const auto script = emu::CombatScript::fromJson(fight.readAll());
    if (!world.has_value() || !script.has_value())
        return nullptr;

    auto runtime = AddonRuntime::create({});
    if (!runtime)
        return nullptr;
    static_cast<void>((*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(common), .world = *world}));
    if (!(*runtime)->playScenario(*script))
        return nullptr;
    for (int frame = 0; frame < 2400; ++frame) // ~79 virtual seconds: the whole fight
        (*runtime)->step(33);
    return std::move(*runtime);
}


// A run with no fight in it: the default world, which now carries a stocked
// bag, worn gear and a talent grid, plus the reaction sweep the CLI's
// --exercise does. That sweep is what opens the windows a published addon
// builds lazily -- a bag list draws nothing until somebody clicks its button.
struct Standing {
    std::unique_ptr<AddonRuntime> runtime;
    emu::LoadReport load;
    AddonRuntime::ExerciseReport exercised;
};

[[nodiscard]] Standing standingWith(const QString& addonPath, const QString& common,
                                    io::Project& project) {
    const auto root = io::toPath(addonPath);
    auto* const addon =
        dynamic_cast<model::UIAddon*>(project.load(root / "AddonDesc.(UIAddon).xdb"));
    if (addon == nullptr)
        return {};
    auto runtime = AddonRuntime::create({});
    if (!runtime)
        return {};
    Standing out;
    out.load = (*runtime)->loadAddon(
        *addon, {.commonScriptsDir = common.isEmpty() ? std::filesystem::path{}
                                                      : io::toPath(common)});
    for (int frame = 0; frame < 120; ++frame)
        (*runtime)->step(33);
    out.exercised = (*runtime)->exerciseAll();
    for (int frame = 0; frame < 30; ++frame)
        (*runtime)->step(33);
    out.runtime = std::move(*runtime);
    return out;
}

// Which documented calls the run had no answer for. Zero is the milestone's
// finish line, and a case that only checked for errors would miss an addon
// quietly taking its "the emulator cannot" branch.
[[nodiscard]] QStringList gapsOf(const AddonRuntime& runtime) {
    QStringList out;
    for (const emu::LogLine& line : runtime.transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            out << line.subject;
    return out;
}

} // namespace

// A boss mod arms one module per encounter, and picks it by the zone's SYSTEM
// name and the boss's own name -- not by anything a player reads. The shipped
// raid fixture stands in Raid_16_0 in front of Бартош and the fight casts the
// abilities that module knows, so this is the real module doing its real job.
//
// Before the zone carried its system names, mbmCurrentZone() answered nil and
// no module ever armed: the addon loaded, ran, raised nothing, and drew an
// empty screen. That is the shape of failure this rung exists to catch.
void TestEmuAddon::aBossModArmsTheModuleForTheFightItIsIn() {
    const QByteArray path = qgetenv("AOUI_EMU_MBM");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_MBM to the ModernBossMod folder and AOUI_EMU_COMMON");

    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const auto runtime = raidFightWith(QString::fromLocal8Bit(path),
                                       QString::fromLocal8Bit(common), project);
    QVERIFY(runtime != nullptr);
    QVERIFY(runtime->handlerErrors().empty());
    qInfo() << "widgets written:" << runtime->textValues().widgetsWritten();
    // Nothing at all is what an unarmed boss mod writes.
    QCOMPARE_GT(runtime->textValues().widgetsWritten(), 0);
    // And what it writes is this fight: a bar carries the ability being cast.
    const QStringList said = runtime->textValues().written();
    QVERIFY2(said.contains(QString::fromUtf8("Призрачный взрыв")) ||
                 said.contains(QString::fromUtf8("Призыв слуг")),
             qPrintable(said.join(QStringLiteral(" | "))));
}

// And the last rung: a raid frame with a raid in front of it shows the people
// in it. 25 players in five subgroups is the situation that is expensive to
// arrange in the game and free here.
void TestEmuAddon::raidFramesShowWhoIsInTheRaid() {
    // AOUI_EMU_MODERNUI, not AOUI_EMU_ADDON: that one is a LIST
    // for smokesALargeAddon, and this case wants one folder. One name with two
    // incompatible meanings meant the two could never be satisfied at once, so
    // whichever value was set, one of the pair silently skipped -- which is how
    // both spent a long time never running at all.
    const QByteArray path = qgetenv("AOUI_EMU_MODERNUI");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_MODERNUI to the ModernUI folder and AOUI_EMU_COMMON");

    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const auto runtime = raidFightWith(QString::fromLocal8Bit(path),
                                       QString::fromLocal8Bit(common), project);
    QVERIFY(runtime != nullptr);
    QVERIFY(onlyRemovedWarriorApi(runtime->handlerErrors()));

    const QStringList said = runtime->textValues().written();
    qInfo() << "values written:" << said.size();
    // Names out of the fixture's raid, on widgets, put there by the addon --
    // inside a line, not alone on it: the frames add the level ("Лекарь Ива
    // 60") and a leader's marker once the member cards carry them.
    int named = 0;
    for (const QString& who : {QString::fromUtf8("Лекарь Ива"), QString::fromUtf8("Маг Тис"),
                               QString::fromUtf8("Танк Дуб"), QString::fromUtf8("Бард Липа")})
        named +=
            std::ranges::any_of(said, [&who](const QString& line) { return line.contains(who); })
                ? 1
                : 0;
    QVERIFY2(named >= 2, qPrintable(QStringLiteral("named %1 of 4").arg(named)));
}

// A command the player types. ModernUI's /mui goes through AceConsole, which
// listens for EVENT_UNKNOWN_SLASH_COMMAND -- the event a run never sent until
// it had a chat box, so no slash command of any addon was reachable at all.
// `/mui lock` flips the frame lock and says so in the chat, which is what the
// case looks for: a line that was not there before the command.
void TestEmuAddon::aSlashCommandReachesTheAddonThatOwnsIt() {
    const QByteArray path = qgetenv("AOUI_EMU_MODERNUI");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_MODERNUI to the ModernUI folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    auto* const addon = dynamic_cast<model::UIAddon*>(
        project.load(io::toPath(QString::fromLocal8Bit(path)) / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);
    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const emu::LoadReport load = (*runtime)->loadAddon(*addon);
    QVERIFY(load.errors.empty());
    for (int frame = 0; frame < 60; ++frame)
        (*runtime)->step(33);

    const auto framesLines = [&runtime] {
        return static_cast<int>(
            std::ranges::count_if((*runtime)->transcript(), [](const emu::LogLine& line) {
                return line.text.contains(QStringLiteral("[MUI] Frames"));
            }));
    };
    QCOMPARE(framesLines(), 0);
    // The client's own command is not the addon's: nothing answers it.
    (*runtime)->sendChatLine(QString::fromUtf8("/группа привет"));
    (*runtime)->step(33);
    QCOMPARE(framesLines(), 0);
    (*runtime)->sendChatLine(QStringLiteral("/mui lock"));
    (*runtime)->step(33);
    QCOMPARE(framesLines(), 1);
    QVERIFY(onlyRemovedWarriorApi((*runtime)->handlerErrors()));
}

// The rule that costs a game restart to get wrong -- answer every CLOSE of
// your own -- on the addon that learned it the hard way. ModernUI's AceGUI
// backend tells its own CLOSE from the others' by comparing the event's
// addonName with common.GetAddonSysName(), so the run must spell both the
// client's way ("UserAddon/" + folder). `/mui` opens the settings window,
// which takes a popup lock; Esc closes it, the backend answers, the lock is
// released and nobody is banned. With the two names spelled differently the
// backend ignored its own CLOSE and the run banned it.
void TestEmuAddon::escClosesModernUIsOwnWindowWithoutABan() {
    const QByteArray path = qgetenv("AOUI_EMU_MODERNUI");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_MODERNUI to the ModernUI folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    auto* const addon = dynamic_cast<model::UIAddon*>(
        project.load(io::toPath(QString::fromLocal8Bit(path)) / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);
    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    QVERIFY((*runtime)->loadAddon(*addon).errors.empty());
    for (int frame = 0; frame < 60; ++frame) // READY, and the backend registers
        (*runtime)->step(33);
    QCOMPARE((*runtime)->addonSysName(), QStringLiteral("UserAddon/ModernUI"));

    const int before = (*runtime)->heldEscLocks();
    (*runtime)->sendChatLine(QStringLiteral("/mui"));
    (*runtime)->step(33);
    QCOMPARE((*runtime)->heldEscLocks(), before + 1); // the window took its lock
    (*runtime)->pressControlKey(emu::InputEntry::ControlKey::Escape);
    (*runtime)->step(33);
    QCOMPARE((*runtime)->heldEscLocks(), before);
    QVERIFY(std::ranges::none_of((*runtime)->transcript(), [](const emu::LogLine& line) {
        return line.kind == emu::LogLine::Kind::Remark &&
               line.text.startsWith(QStringLiteral("SCRIPT_ESCSEQUENCE_CLOSE"));
    }));
    QVERIFY(onlyRemovedWarriorApi((*runtime)->handlerErrors()));
}

// ---- the seven addons the items-and-talents milestone was built for --------
//
// Each one is opt-in on its own variable, so the suite stays green on a machine
// with no client, and each asserts what the addon DID -- a run that merely
// loads proves nothing, which is the lesson every rung above teaches.

// A bag list with a stocked bag in front of it. The fixture puts seven items in
// a thirty-slot bag WITH HOLES in it, so this also exercises the shape the docs
// warn about, on a real reader rather than on a probe.
void TestEmuAddon::aBagListReadsTheBag() {
    const QByteArray path = qgetenv("AOUI_EMU_BAGLIST");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_BAGLIST to the BagList folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const Standing run = standingWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(run.runtime != nullptr);
    QVERIFY(run.load.errors.empty());
    QCOMPARE(gapsOf(*run.runtime), QStringList());
    const auto errors = run.runtime->handlerErrors();
    QCOMPARE(errors.size(), std::size_t{1});
    QCOMPARE(errors.front().message,
             QStringLiteral("attempt to call method 'SetWrapText' (a nil value)"));
    QCOMPARE_GT(run.runtime->textValues().widgetsWritten(), 0);
}

// An artefact swapper with artefacts to swap: three of them, one worn and two
// in the bag. Before the item world existed it wrote NOTHING at all -- it
// loaded, found an empty bag and stopped -- so the number is the whole point.
void TestEmuAddon::anArtefactSwapperFindsTheArtefacts() {
    const QByteArray path = qgetenv("AOUI_EMU_ARTEFACTSETS");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_ARTEFACTSETS to the ArtefactSets folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const Standing run = standingWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(run.runtime != nullptr);
    QVERIFY(run.load.errors.empty());
    QCOMPARE(gapsOf(*run.runtime), QStringList());
    QVERIFY(run.runtime->handlerErrors().empty());
    qInfo() << "values written:" << run.runtime->textValues().written().size();
    QCOMPARE_GT(run.runtime->textValues().widgetsWritten(), 0);
}

// A build manager with a talent grid to draw. It reads the base table as
// layers x lines and the fields as fields x rows x columns, and puts one widget
// on screen per cell -- so the graph has to GROW past what its own XDB
// declares, which is what the count checks.
void TestEmuAddon::aBuildManagerDrawsTheTalentGrid() {
    const QByteArray path = qgetenv("AOUI_EMU_BUILDMANAGER");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_BUILDMANAGER to the BuildManagerEx folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const Standing run = standingWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(run.runtime != nullptr);
    QVERIFY2(run.load.errors.empty(),
             run.load.errors.empty() ? "" : qPrintable(run.load.errors.front().message));
    QCOMPARE(gapsOf(*run.runtime), QStringList());
    QVERIFY(run.runtime->handlerErrors().empty());
    // One tab label per talent field, straight out of the fixture's cell (4, 3).
    const QStringList said = run.runtime->textValues().written();
    int labelled = 0;
    for (const QString& tab : {QString::fromUtf8("Оборона"), QString::fromUtf8("Нападение"),
                               QString::fromUtf8("Поддержка")})
        labelled += said.contains(tab) ? 1 : 0;
    QCOMPARE(labelled, 3);
}

// Its companion button: a plain widget with a drag-and-drop registration, and
// the cheapest canary for the LibDnD path four of these addons vendor.
void TestEmuAddon::aBuildManagerButtonRegistersItsDrag() {
    const QByteArray path = qgetenv("AOUI_EMU_BMBUTTON");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_BMBUTTON to the BuildManagerExButton folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const Standing run = standingWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(run.runtime != nullptr);
    QVERIFY(run.load.errors.empty());
    QCOMPARE(gapsOf(*run.runtime), QStringList());
    QVERIFY(run.runtime->handlerErrors().empty());
    QVERIFY(!run.runtime->dnd().registrations().empty());
}

// A class panel, which reads the warrior's two class pools and the avatar's
// buffs. Its archive DECLARES two scripts it does not ship
// (Scripts/AddonBase*.lua), so the two missing ones are asserted rather than
// tolerated: it is a fact about the published archive, reproducible in the
// game, and a case that ignored it would hide the day it changes.
void TestEmuAddon::aClassPanelReadsItsClassPools() {
    const QByteArray path = qgetenv("AOUI_EMU_CLASSADDON");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_CLASSADDON to the ClassAddonPro folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const Standing run = standingWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(run.runtime != nullptr);
    QCOMPARE(run.load.scriptsMissing, 2);
    QCOMPARE(run.load.errors.size(), std::size_t{3});
    QCOMPARE(run.load.errors.back().message,
             QStringLiteral("attempt to call field 'GetWarriorCombatAdvantage' (a nil value)"));
    QCOMPARE(gapsOf(*run.runtime), QStringList{QStringLiteral("avatar.GetWarriorCombatAdvantage")});
    QVERIFY(run.runtime->handlerErrors().empty());
    QCOMPARE_GT(run.runtime->textValues().widgetsWritten(), 0);
}

// A combat analyzer, in a raid, in a fight. It is the only addon of the seven
// that asks for the client's CoreScripts, so it needs AOUI_EMU_COMMON and
// skips without it. Every blow of the fight goes through its damage handler,
// which reads damageSource with no guard -- 220 errors in one fight when that
// documented field was missing.
void TestEmuAddon::theLegacyAnalyzerReportsItsRemovedHealingEvent() {
    const QByteArray path = qgetenv("AOUI_EMU_ANALYZER");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_ANALYZER to the Analyzer folder and AOUI_EMU_COMMON");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const auto runtime = raidFightWith(QString::fromLocal8Bit(path),
                                       QString::fromLocal8Bit(common), project);
    QVERIFY(runtime != nullptr);
    const auto errors = runtime->handlerErrors();
    QCOMPARE(errors.size(), std::size_t{4});
    for (const auto& error : errors)
        QCOMPARE(error.message, QStringLiteral("EVENT_HEALING_RECEIVED is not a personal event"));
    QCOMPARE(gapsOf(*runtime), QStringList());
    QCOMPARE_GT(runtime->textValues().widgetsWritten(), 0);
}

// A loot log, which only turns itself on over the Astral -- which is why the
// raid fixture says its map is an astral island. Without that it loads, asks
// one question, and does nothing for the rest of the run.
void TestEmuAddon::aLootLogRunsOverTheAstral() {
    const QByteArray path = qgetenv("AOUI_EMU_DOLOG");
    if (path.isEmpty())
        QSKIP("set AOUI_EMU_DOLOG to the DOLog folder");
    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    const auto runtime = raidFightWith(QString::fromLocal8Bit(path), QString(), project);
    QVERIFY(runtime != nullptr);
    QVERIFY2(runtime->handlerErrors().empty(),
             runtime->handlerErrors().empty()
                 ? ""
                 : qPrintable(runtime->handlerErrors().front().message));
    QCOMPARE(gapsOf(*runtime), QStringList());
}

// Loading twice into the same runtime is refused rather than half-done: the
// widget registry, the effects, the text values and the Lua-side widget cache
// all key off addresses in the sandbox arena, and a second graph would leave
// them pointing into freed memory -- with a fresh widget able to land on a
// freed address and inherit the old one's identity.
void TestEmuAddon::oneRuntimeRunsOneAddon() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto root = io::toPath(tmp.path());
    writeFile(root / "once.lua", "LogInfo('loaded')\n");

    model::UIAddon addon;
    addon.directory = root;
    addon.Name = "Once";
    declareScript(addon, root, "once.lua");

    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    QVERIFY((*runtime)->loadAddon(addon).ok());

    const emu::LoadReport second = (*runtime)->loadAddon(addon);
    QVERIFY(!second.ok());
    QCOMPARE(second.scriptsRun, 0);
    QVERIFY(second.errors.front().message.contains(QStringLiteral("already loaded")));
    // The first run is untouched: its script ran exactly once.
    QCOMPARE(textsOf((*runtime)->transcript()), QStringList({QStringLiteral("loaded")}));
}

} // namespace

QTEST_MAIN(TestEmuAddon)
#include "test_emu_addon.moc"
