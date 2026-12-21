// The addon's clock: the single frame handler, delayed calls, event filters
// and the second timer. Time is virtual and only step() moves it, so every
// assertion here is exact rather than timing-dependent.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QStringEncoder>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/load_report.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/screen_geometry.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "render/layout.h"
#include "support/addon_rig.h"
#include "support/script_files.h"

using namespace aoui;
using emu::AddonRuntime;
using testsupport::logOf;
using testsupport::saidByTheAddon;

namespace {

class TestEmuRuntime : public QObject {
    Q_OBJECT

private slots:
    void init();

    void commonLogSeparatesFiltersAndMessages();
    void frameHandlerIsASingleSlot();
    void hitIsConsumedOnceAndCannotBeRearmedInsideTheFrame();
    void singleAddonMessagesAreValidatedAndCopiedBeforeDispatch();
    void frameHandlerSeesElapsedAndAbsoluteTime();
    void delayedCallsFireOnceInDueOrder();
    void cancellingReportsWhetherItWasPending();
    void truncatingAStringTakesNoLengthFromAHugeNumber();
    void aDelayNoIntegerCanHoldStaysInTheFuture();
    void aCallScheduledFromACallbackWaitsForTheNextStep();
    void eventFiltersMatchExactly();
    void theSecondTimerFollowsTheVirtualClock();
    void aThrowingHandlerDoesNotStopTheStep();
    void aCutChunkNameInAMessageIsSpelledInFull();
    void twoChunksSharingATailKeepTheCutName();
    void theAddonInfoCarriesTheDescriptorsOwnBlock();
    void theSysNameIsUserAddonPlusTheFolderAndTheNameStaysTheResources();
    void aFolderSpelledRelativelyIsNamedByWhatItIs();
    void clientOnlyCallsReportStandIns();
    void setBonusResourceResolvesByIdentity();
    void aCursorTheClientShipsIsKeptWithoutAStandIn();
    void anAliasTheClientDoesNotShipIsSaidOnce();
    void aResizedWindowIsANewVirtualScreenAndTheAddonIsTold();
    void aLowAbsWidgetKeepsItsRealPixelsAfterAResize();
    void theAutoWindowIsTheMonitorsWithinTheGamesBounds();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(*m_addon, {}, source, m_error, "setup");
    }

    QString m_error;
};

void TestEmuRuntime::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "ClockAddon";
    m_addon->Form.target = m_form.get();
}

void TestEmuRuntime::commonLogSeparatesFiltersAndMessages() {
    const auto runtime = start(
        QStringLiteral("common.LogInfo('filter', 'left', userMods.ToWString('middle'), 'right')\n"
                       "common.LogWarning('filter', 'warn')\n"
                       "common.LogError('filter', 'error')\n"
                       "userMods.SendSelfChatMessage(userMods.ToWString('private'), 'warning')\n"
                       "LogInfo('a', 'b')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("script: leftmiddleright"), QStringLiteral("script: warn"),
                          QStringLiteral("script: error"), QStringLiteral("chat: private"),
                          QStringLiteral("a b")}));
    const auto& lines = runtime->transcript();
    QCOMPARE(lines.size(), 5U);
    QCOMPARE(lines.at(0).level, emu::LogLine::Level::Info);
    QCOMPARE(lines.at(1).level, emu::LogLine::Level::Warning);
    QCOMPARE(lines.at(2).level, emu::LogLine::Level::Error);
    QCOMPARE(lines.at(3).level, emu::LogLine::Level::Warning);
}

void TestEmuRuntime::frameHandlerIsASingleSlot() {
    // The existing callback must be unregistered before its replacement.
    const auto runtime = start(QStringLiteral(
        "common.RegisterFrameHandler(function() LogInfo('first') end)\n"
        "common.RegisterFrameHandler(function() LogInfo('second') end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(16);
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("first")}));

    // A handler may unregister itself from inside itself (AceTimer does).
    const auto solo = start(QStringLiteral(
        "common.RegisterFrameHandler(function()\n"
        "  LogInfo('once')\n"
        "  common.UnRegisterFrameHandler()\n"
        "end)\n"));
    solo->step(16);
    solo->step(16);
    QCOMPARE(logOf(*solo), QStringList({QStringLiteral("once")}));
}

void TestEmuRuntime::hitIsConsumedOnceAndCannotBeRearmedInsideTheFrame() {
    const auto runtime = start(QStringLiteral(R"lua(
        Global('frames', 0)
        Global('pings', 0)
        userMods.SetGlobalConfigSection('sentinel', {n=1})
        common.RegisterEventHandler(function() pings = pings+1 end, 'SCRIPT_TEST')
        common.RegisterFrameHandler(function()
            frames = frames+1
            common.HitFrameHandler()
            common.SendEvent('SCRIPT_TEST', {})
            common.SendUserModsEvent('SCRIPT_TEST', {})
            common.LogInfo('common', 'forbidden')
            userMods.SetGlobalConfigSection('sentinel', {n=2})
            assert(not userMods.GetGlobalConfigSection('sentinel'))
        end, true)
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(10);
    QVERIFY(!runtime->evaluate(QStringLiteral("assert(frames == 0); common.HitFrameHandler()")));
    runtime->step(10);
    runtime->step(10);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        assert(frames == 1 and pings == 0 and userMods.GetGlobalConfigSection('sentinel').n == 1)
        common.HitFrameHandler()
    )lua")));
    runtime->step(10);
    // Force statement mode so the console does not echo assert's return value.
    QVERIFY(!runtime->evaluate(QStringLiteral("assert(frames == 2);")));
    QVERIFY(runtime->handlerErrors().empty());
    QVERIFY(saidByTheAddon(*runtime).isEmpty());
}

void TestEmuRuntime::singleAddonMessagesAreValidatedAndCopiedBeforeDispatch() {
    const auto runtime = start(QStringLiteral(R"lua(
        local event = 'SCRIPT_TEST_COPY'
        local source = setmetatable({nested={value='original'}, widget=mainForm}, {})
        common.RegisterEventHandler(function(p)
            assert(not getmetatable(p) and p.widget == mainForm)
            LogInfo(p.nested.value)
        end, event)
        local invalid = {}
        invalid.self = invalid
        common.SendEvent(event, invalid)
        common.SendEvent(event, {nested={callback=function() end}})
        common.SendUserModsEvent(event, {nested={['']=1}})
        common.SendUserModsEvent(event, source)
        source.nested.value = 'changed'
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(saidByTheAddon(*runtime), QStringList{QStringLiteral("original")});
    QCOMPARE(logOf(*runtime).filter(QStringLiteral("payload carries")).size(), 3);
}

void TestEmuRuntime::frameHandlerSeesElapsedAndAbsoluteTime() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterFrameHandler(function(elapsed, now)\n"
        "  LogInfo(string.format('%d/%d', elapsed, now))\n"
        "end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(100);
    runtime->step(50);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("100/100"), QStringLiteral("50/150")}));
}

void TestEmuRuntime::delayedCallsFireOnceInDueOrder() {
    const auto runtime = start(QStringLiteral(
        "common.DelayedCall(200, function(tag) LogInfo(tag) end, 'late')\n"
        "common.DelayedCall(100, function(tag) LogInfo(tag) end, 'early')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(50);
    QCOMPARE(logOf(*runtime), QStringList());
    runtime->step(200); // both are due now
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("early"), QStringLiteral("late")}));
    runtime->step(1000); // and neither fires twice
    QCOMPARE(logOf(*runtime).size(), 2);
}

void TestEmuRuntime::cancellingReportsWhetherItWasPending() {
    const auto runtime = start(QStringLiteral(
        "local fn = function() LogInfo('fired') end\n"
        "local ref = common.DelayedCall(100, fn, 'a', nil, 3)\n"
        "local pending = common.GetDelayedCalls()[1]\n"
        "assert(pending.functionRef == ref and pending['function'] == fn)\n"
        "assert(pending.executeTimestamp == common.GetAbsTimeMs() + 100)\n"
        "assert(pending.arguments[1] == 'a' and pending.arguments[3] == 3)\n"
        "assert(type(ref) == 'number', 'DelayedCall must return a ref')\n"
        "assert(common.CancelDelayedCall(ref) == true, 'cancel of a pending call')\n"
        "assert(common.CancelDelayedCall(ref) == false, 'cancel of a consumed ref')\n"
        "assert(next(common.GetDelayedCalls()) == nil)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    QCOMPARE(logOf(*runtime), QStringList());
}

// WString:Truncate( limit, dots ): both numbers come from the script, and the
// second becomes a string's LENGTH. `math.huge` used to go through a cast with
// no defined result; saturated but unbounded it would have asked for 2^63 dots.
// The dots are part of the limit and never more than it.
void TestEmuRuntime::truncatingAStringTakesNoLengthFromAHugeNumber() {
    const auto runtime = start(QStringLiteral(
        "local w = userMods.ToWString('abcdefghij')\n"
        "local function cut(...) return userMods.FromWString(w:Truncate(...)) end\n"
        "assert(cut(5, 2) == 'abc..', 'the ordinary case: ' .. cut(5, 2))\n"
        "assert(cut(20, 2) == 'abcdefghij', 'short enough already')\n"
        "assert(cut(5, math.huge) == '.....', 'dots past the limit: ' .. cut(5, math.huge))\n"
        "assert(cut(5, 1e300) == '.....', 'and a finite preposterous count')\n"
        "assert(cut(5, -1e300) == 'abcde', 'a negative count is none: ' .. cut(5, -1e300))\n"
        "assert(cut(-3, 0) == '', 'a negative limit keeps nothing')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// Lua has one number type, so `1e300` and `math.huge` are ordinary arguments to
// DelayedCall. Narrowing them with a plain cast is undefined behaviour, and on
// this machine it lands on INT64_MIN -- which `std::max(delay, 0)` then reads as
// zero, so the call an addon meant to postpone fires on the very next step.
// Saturating instead keeps a preposterous delay preposterous.
void TestEmuRuntime::aDelayNoIntegerCanHoldStaysInTheFuture() {
    const auto runtime =
        start(QStringLiteral("common.DelayedCall(1e300, function() LogInfo('huge') end)\n"
                             "common.DelayedCall(math.huge, function() LogInfo('infinite') end)\n"
                             "common.DelayedCall(100, function() LogInfo('ordinary') end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1000);
    // The control in the same run: an ordinary delay still fires, so the two
    // silences above are the narrowing being handled and not a dead scheduler.
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("ordinary")}));
}

void TestEmuRuntime::aCallScheduledFromACallbackWaitsForTheNextStep() {
    const auto runtime = start(QStringLiteral(
        "common.DelayedCall(10, function()\n"
        "  LogInfo('outer')\n"
        "  common.DelayedCall(0, function() LogInfo('inner') end)\n"
        "end)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(50);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("outer")}));
    runtime->step(1);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("outer"), QStringLiteral("inner")}));
}

void TestEmuRuntime::eventFiltersMatchExactly() {
    // A filter matches when every field it names is in the payload with that
    // value -- a subset test, as documented; the payload is free to carry more.
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('any') end, 'EVENT_X')\n"
        "common.RegisterEventHandler(function() LogInfo('filtered') end, 'EVENT_X', { id = 7 })\n"
        "common.SendEvent('EVENT_X', { id = 7 })\n"
        "common.SendEvent('EVENT_X', { id = 9 })\n"
        "common.SendEvent('EVENT_X')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Nothing is delivered inside the call that sent it: an addon's own
    // SendEvent goes through the client's event system and comes back on a
    // later frame. All three arrive together on the next step, in order.
    // What the HANDLERS said: the run also remarks that no doc names EVENT_X,
    // and that line is the emulator's, not the addon's.
    QCOMPARE(saidByTheAddon(*runtime), QStringList());
    runtime->step(1);
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("any"), QStringLiteral("filtered"),
                          QStringLiteral("any"), QStringLiteral("any")}));
}

void TestEmuRuntime::theSecondTimerFollowsTheVirtualClock() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(t) LogInfo(tostring(t.timeMs)) end,\n"
        "                            'EVENT_SECOND_TIMER')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(900);
    QCOMPARE(logOf(*runtime), QStringList());
    runtime->step(200); // crosses one second
    QCOMPARE(logOf(*runtime).size(), 1);
    runtime->step(2000); // and a long step delivers every second it covers
    QCOMPARE(logOf(*runtime).size(), 3);
}

void TestEmuRuntime::aThrowingHandlerDoesNotStopTheStep() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function() error('bad handler') end, 'EVENT_X')\n"
        "common.RegisterEventHandler(function() LogInfo('still ran') end, 'EVENT_X')\n"
        "common.SendEvent('EVENT_X')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1); // SendEvent is queued, not delivered inline
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("still ran")}));
    QCOMPARE(runtime->bus().errors().size(), std::size_t(1));
    QVERIFY(runtime->bus().errors().at(0).message.contains(QStringLiteral("bad handler")));
}

// LuaJIT cuts a long path to LUA_IDSIZE and keeps the tail, and that fragment
// lands in the MESSAGE of an error raised in one chunk while another loads
// (lua_vm.h, ErrorLocation::OwnChunk keeps such a head whole). Six of those
// fragments once sat in the corpus baseline as this machine's path. The run
// knows what it loaded, so the display form spells the one chunk that ends
// with what was shown -- or refuses when two do (the next test).
void TestEmuRuntime::aCutChunkNameInAMessageIsSpelledInFull() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = io::toPath(dir.path());
    m_addon->directory = root; // where the declared hrefs resolve from
    const std::string deep = "deep_" + std::string(70, 'x');
    testsupport::writeScriptFile(root / deep / "helper.lua",
                                 "function Boom() error('Assertion failed') end\n");
    testsupport::writeScriptFile(root / "main.lua", "Boom()\n");
    testsupport::declareScript(*m_addon, root, deep + "/helper.lua");
    testsupport::declareScript(*m_addon, root, "main.lua");

    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const emu::LoadReport report = (*runtime)->loadAddon(*m_addon, {});
    QStringList seen;
    for (const emu::ScriptError& error : report.errors)
        seen << error.message;
    // The raising chunk's path is longer than anything LuaJIT keeps whole,
    // so an unresolved message would have started with "...".
    const QString helper = io::toQString(root / deep / "helper.lua");
    QCOMPARE_GT(helper.size(), 60);
    QCOMPARE(seen.join(QLatin1Char('\n')),
             helper + QStringLiteral(":1: Assertion failed"));
}

// Two loaded chunks ending with the same shown tail: naming either would be a
// guess, so the message keeps LuaJIT's cut form -- which also proves the cut
// actually happens at these path lengths (the test above relies on that).
void TestEmuRuntime::twoChunksSharingATailKeepTheCutName() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = io::toPath(dir.path());
    m_addon->directory = root; // where the declared hrefs resolve from
    const std::string shared = std::string(70, 'x');
    testsupport::writeScriptFile(root / ("a_" + shared) / "helper.lua",
                                 "function Boom() error('Assertion failed') end\n");
    testsupport::writeScriptFile(root / ("b_" + shared) / "helper.lua",
                                 "function Other() end\n");
    testsupport::writeScriptFile(root / "main.lua", "Boom()\n");
    testsupport::declareScript(*m_addon, root, "a_" + shared + "/helper.lua");
    testsupport::declareScript(*m_addon, root, "b_" + shared + "/helper.lua");
    testsupport::declareScript(*m_addon, root, "main.lua");

    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const emu::LoadReport report = (*runtime)->loadAddon(*m_addon, {});
    QStringList seen;
    for (const emu::ScriptError& error : report.errors)
        seen << error.message;
    QCOMPARE(seen.size(), 1);
    QVERIFY2(seen.front().startsWith(QStringLiteral("...")), qPrintable(seen.join(u'\n')));
}

// common.GetAddonInfo's second half, "только для пользовательских аддонов":
// who wrote it, which version, the licence -- the descriptor's userAddonInfo
// block, which the run used to leave out entirely. And autoStart stays false
// whatever the descriptor says, because the card says so for every user addon.
void TestEmuRuntime::theAddonInfoCarriesTheDescriptorsOwnBlock() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
        // The game's .txt files are UTF-16LE with a BOM.
        QFile licence(dir.filePath(QStringLiteral("License.txt")));
        QVERIFY(licence.open(QIODevice::WriteOnly));
        QStringEncoder utf16(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
        const QByteArray bytes = utf16(QString::fromUtf8("MIT, как есть"));
        QCOMPARE(licence.write(bytes), bytes.size());
    }
    m_addon->AutoStart = true;
    m_addon->userAddonInfo.author = "SampleAuthor";
    m_addon->userAddonInfo.version = "1.2";
    m_addon->userAddonInfo.apiVersion = 3;
    m_addon->userAddonInfo.buildTime = 1782156742954;
    m_addon->userAddonInfo.license =
        model::TextRef{.directory = io::toPath(dir.path()), .file = "License.txt",
                       .href = "License.txt"};

    const auto runtime = start(QStringLiteral(
        "local i = common.GetAddonInfo(common.GetAddonSysName())\n"
        "LogInfo(i.author .. '|' .. i.version .. '|' .. tostring(i.apiVersion) .. '|' ..\n"
        "  tostring(i.buildTime) .. '|' .. userMods.FromWString(i.license) .. '|' ..\n"
        // Named in the descriptor by nothing at all: an empty WString, not nil.
        "  apitype(i.name) .. '|' .. userMods.FromWString(i.supportUrl) .. '|' ..\n"
        "  tostring(i.autoStart))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime).back(),
             QString::fromUtf8("SampleAuthor|1.2|3|1782156742954|MIT, как есть|WString||false"));
}

// common.GetAddonSysName: «для пользовательских вычисляется как "UserAddon/" +
// FOLDER_NAME» -- the folder, not the descriptor's name, which GetAddonName
// keeps («Это имя НЕ является действительным с точки зрения клиента»).
// GetAddonInfo is asked by the system name and answers false for the other;
// its rawSysName is «имя аддона в ресурсе». ADDON_NAME («системное имя
// аддона») and a widget's GetAddonName are the system name too: the
// CoreScripts' AddonBase.lua declares ADDON_NAME from GetAddonSysName, and
// WidgetCore refuses to wrap a widget whose GetAddonName differs from it.
void TestEmuRuntime::theSysNameIsUserAddonPlusTheFolderAndTheNameStaysTheResources() {
    m_addon->Name = "Other";
    m_addon->directory = std::filesystem::path("/nowhere/Mods/MyFolder/");
    const auto runtime = start(QStringLiteral(
        "local sys = common.GetAddonSysName()\n"
        "local info = common.GetAddonInfo(sys)\n"
        "LogInfo(sys .. '|' .. common.GetAddonName() .. '|' .. ADDON_NAME .. '|' ..\n"
        "  mainForm:GetAddonName() .. '|' .. info.sysName .. '|' .. info.rawSysName .. '|' ..\n"
        "  tostring(common.GetAddonInfo('Other')))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(testsupport::saidByTheAddon(*runtime).back(),
             QStringLiteral("UserAddon/MyFolder|Other|UserAddon/MyFolder|UserAddon/MyFolder|"
                            "UserAddon/MyFolder|Other|false"));
    QCOMPARE(runtime->addonSysName(), QStringLiteral("UserAddon/MyFolder"));

    // A graph built in memory has no folder: the descriptor's name is all there is.
    m_addon->directory.clear();
    const auto inMemory = start(QStringLiteral("LogInfo(common.GetAddonSysName())\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(testsupport::saidByTheAddon(*inMemory).back(), QStringLiteral("UserAddon/Other"));
}

// `aas --emulate .` from inside the addon: the folder is spelled "." --
// or "Sub/.." -- and its name is the folder's, not the spelling's.
void TestEmuRuntime::aFolderSpelledRelativelyIsNamedByWhatItIs() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path folder = io::toPath(tmp.path()) / "MyFolder";
    std::filesystem::create_directories(folder / "Sub");
    // Back where the suite was, however this ends: the later cases resolve
    // nothing relative, but a failed QCOMPARE returns from the middle.
    const auto back = qScopeGuard([was = QDir::currentPath()] { QDir::setCurrent(was); });
    QVERIFY(QDir::setCurrent(io::toQString(folder)));
    for (const char* const spelling : {".", "./", "Sub/..", "../MyFolder"}) {
        m_addon->directory = std::filesystem::path(spelling);
        const auto runtime = start(QStringLiteral("LogInfo(common.GetAddonSysName())\n"));
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QCOMPARE(testsupport::saidByTheAddon(*runtime).back(),
                 QStringLiteral("UserAddon/MyFolder"));
    }
}

void TestEmuRuntime::clientOnlyCallsReportStandIns() {
    const auto runtime = start(QStringLiteral(R"(
        for i = 1, 2 do
            common.SetIconFlash(3)
            common.PlayMusic("test")
            common.MakeUserScreenshot(true)
            common.QuitGame()
        end
    )"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    for (const auto& name :
         {QStringLiteral("common.SetIconFlash"), QStringLiteral("common.PlayMusic"),
          QStringLiteral("common.MakeUserScreenshot"), QStringLiteral("common.QuitGame")}) {
        const auto count =
            std::ranges::count_if(runtime->transcript(), [&name](const emu::LogLine& line) {
                return line.kind == emu::LogLine::Kind::StandIn && line.subject == name;
            });
        QCOMPARE(count, 1);
    }
}

void TestEmuRuntime::setBonusResourceResolvesByIdentity() {
    const auto runtime = start(QString());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The documented reader requires a SetBonusId. Expose one fixture resource,
    // just as an XDB field would supply it to the client script.
    auto& host = *runtime->world();
    const auto& bonuses = host.settings().setBonuses;
    QVERIFY(!bonuses.empty());
    const auto& bonus = bonuses.front();
    const auto& resource =
        host.resources().intern(emu::ResourceKind::SetBonus, bonus.sysName,
                                emu::ResourceInfo{.name = bonus.name, .sysName = bonus.sysName});
    runtime->vm().declareGlobal("TestBonus", [&resource](lua_State* state) {
        emu::pushResourceId(state, emu::ResourceKind::SetBonus, resource);
    });
    const auto error = runtime->evaluate(QStringLiteral(R"(
        local info = common.GetSetBonusInfo(TestBonus)
        local listed = itemLib.GetSetBonusRoot()[1]
        assert(info.name == listed.name and info.loreDescription == listed.loreDescription)
        assert(apitype(info.description) == "ValuedText" and apitype(info.name) == "WString")
        assert(apitype(info.sourceDescription) == "GlossaryId" and info.sourceDescription == listed.sourceDescription)
        assert(apitype(info.sourceDescription:GetInfo().image) == "TextureId")
        assert(common.GetSetBonusInfo(info.sourceDescription) == nil)
    )"));
    QVERIFY(!error);
}

// common.SetCursor: the alias is state the run keeps -- the dock shows it, the
// report carries it, the canvas wears the client's cursor of that name. "drag"
// is one of the client's own (Interface/System/Cursors/Drag.cur), so nothing
// is stood in for it.
void TestEmuRuntime::aCursorTheClientShipsIsKeptWithoutAStandIn() {
    const auto runtime = start(QStringLiteral(
        "common.SetCursor('default')\n"
        "common.SetCursor('drag')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(emu::cursorAlias(runtime->vm()), QStringLiteral("drag"));
    QVERIFY(std::ranges::none_of(runtime->transcript(), [](const emu::LogLine& line) {
        return line.kind == emu::LogLine::Kind::StandIn && line.subject == u"common.SetCursor";
    }));
}

// ...and a name the client has no cursor by is kept too, and said once: the
// canvas can only guess at it.
void TestEmuRuntime::anAliasTheClientDoesNotShipIsSaidOnce() {
    const auto runtime = start(QStringLiteral(
        "common.SetCursor('crosshair')\n"
        "common.SetCursor('crosshair')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(emu::cursorAlias(runtime->vm()), QStringLiteral("crosshair"));
    const auto remarks = static_cast<int>(
        std::ranges::count_if(runtime->transcript(), [](const emu::LogLine& line) {
            return line.kind == emu::LogLine::Kind::StandIn &&
                   line.subject == u"common.SetCursor";
        }));
    QCOMPARE(remarks, 1);
}

// "Если пропорции окна шире чем 16:9, то виртуальная высота будет равна
// референсной ... и наоборот" -- and the run used to hold every size equal
// forever, so an addon's handler for EVENT_POS_CONVERTER_CHANGED (29 of the
// corpus' 32 reference it) never ran and its window never met another screen.
void TestEmuRuntime::aResizedWindowIsANewVirtualScreenAndTheAddonIsTold() {
    // A panel held 10 units off the right edge: what a new screen moves.
    auto right = std::make_unique<model::WidgetPanel>();
    right->Name = "Right";
    right->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_HIGH;
    right->Placement.X.HighPos = 10.0F;
    right->Placement.X.Size = 100.0F;
    right->Placement.Y.Size = 50.0F;
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = right.get(), .href = {}});

    const auto runtime = start(QStringLiteral(
        "local function screen()\n"
        "  local p = common.GetPosConverterParams()\n"
        "  local r = mainForm:GetChildChecked('Right', false):GetRealRect()\n"
        "  return string.format('%d,%d/%d,%d/%d,%d/%d', p.fullVirtualSizeX, p.fullVirtualSizeY,\n"
        "    p.realSizeX, p.realSizeY, p.referenceVirtualSizeX, p.referenceVirtualSizeY,\n"
        "    math.floor(r.x1 + 0.5))\n"
        "end\n"
        "LogInfo(screen())\n"
        "common.RegisterEventHandler(function() LogInfo('changed ' .. screen()) end,\n"
        "  'EVENT_POS_CONVERTER_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // A narrower window: the virtual width stays the reference's, the height
    // grows to keep the proportions, and a real pixel is 2/3 of a unit.
    runtime->resizeScreen(1280.0F, 1024.0F);
    // A wider one: the height is the reference's, the width grows.
    runtime->resizeScreen(2560.0F, 1080.0F);
    // No window has this size: refused, not told, not written down.
    runtime->resizeScreen(0.0F, 1080.0F);
    QCOMPARE(testsupport::saidByTheAddon(*runtime),
             QStringList({QStringLiteral("1920,1080/1920,1080/1920,1080/1810"),
                          QStringLiteral("changed 1920,1536/1280,1024/1920,1080/1207"),
                          QStringLiteral("changed 2560,1080/2560,1080/1920,1080/2450")}));
    QCOMPARE(runtime->journal().entries().size(), std::size_t{2});
}

// WIDGET_ALIGN_LOW_ABS: «по абсолютным координатам в пределах экрана» -- the
// window's own pixels, for the position and the size alike. At the starting
// window a pixel is a unit and nothing tells the two apart; after a resize the
// run went on laying such a widget out as if it still were, so a tooltip put at
// pixel 300 read back at 150 in a window of half the size. 960x540 keeps the
// reference proportions, so its virtual screen stays 1920x1080 and a pixel is
// exactly half a unit: every number below is exact.
void TestEmuRuntime::aLowAbsWidgetKeepsItsRealPixelsAfterAResize() {
    auto tip = std::make_unique<model::WidgetPanel>();
    tip->Name = "Tip";
    tip->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW_ABS;
    tip->Placement.X.Pos = 300.0F;
    tip->Placement.X.Size = 90.0F;
    tip->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW_ABS;
    tip->Placement.Y.Pos = 200.0F;
    tip->Placement.Y.Size = 40.0F;
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = tip.get(), .href = {}});

    const auto runtime = start(QStringLiteral("-- the probe below does the asking\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto probe = [&runtime] {
        const QByteArray chunk =
            "local w = mainForm:GetChildChecked('Tip', false)\n"
            "local r = w:GetRealRect()\n"
            "local p = w:GetSmartPlacementPlain()\n"
            "LogInfo(string.format('%g,%g,%g,%g/%g,%g', r.x1, r.y1, r.x, r.y, p.posX, p.sizeX))\n";
        static_cast<void>(runtime->vm().run(std::span<const char>(chunk), "probe"));
        return testsupport::saidByTheAddon(*runtime).back();
    };
    QCOMPARE(probe(), QStringLiteral("300,200,90,40/300,90"));

    runtime->resizeScreen(960.0F, 540.0F);
    // In pixels, where it was put -- and so in twice as many virtual units (of
    // the run's own copy of the graph, which is what it lays out).
    QCOMPARE(probe(), QStringLiteral("300,200,90,40/300,90"));
    QVERIFY(runtime->sandboxForm() != nullptr && !runtime->sandboxForm()->Children.empty());
    const auto* const runTip =
        dynamic_cast<const model::Widget*>(runtime->sandboxForm()->Children.front().target);
    QVERIFY(runTip != nullptr);
    const std::optional<render::Rect> box = runtime->layout().rectOf(*runTip);
    QVERIFY(box.has_value());
    QCOMPARE(box->x, 600.0F);
    QCOMPARE(box->w, 180.0F);
}

// "Auto": the reference window whenever the monitor holds it, as much of it as
// a smaller one holds, never below the game's smallest -- each axis on its own.
void TestEmuRuntime::theAutoWindowIsTheMonitorsWithinTheGamesBounds() {
    using Size = emu::ScreenGeometry::WindowSize;
    const auto at = [](float w, float h) { return emu::ScreenGeometry::startWindowFor(w, h); };
    QCOMPARE(at(3840.0F, 2160.0F), (Size{.width = 1920.0F, .height = 1080.0F}));
    QCOMPARE(at(1920.0F, 1080.0F), (Size{.width = 1920.0F, .height = 1080.0F}));
    QCOMPARE(at(1600.0F, 900.0F), (Size{.width = 1600.0F, .height = 900.0F}));
    QCOMPARE(at(1366.0F, 768.0F), (Size{.width = 1366.0F, .height = 768.0F}));
    QCOMPARE(at(1280.0F, 720.0F), (Size{.width = 1366.0F, .height = 768.0F}));
    QCOMPARE(at(1280.0F, 1024.0F), (Size{.width = 1366.0F, .height = 1024.0F}));
    // No monitor at all (headless), or none that can be meant: the preferred.
    QCOMPARE(at(0.0F, 0.0F), (Size{.width = 1920.0F, .height = 1080.0F}));
    QCOMPARE(at(std::numeric_limits<float>::quiet_NaN(), 900.0F),
             (Size{.width = 1920.0F, .height = 1080.0F}));
    QCOMPARE(at(std::numeric_limits<float>::infinity(), 900.0F),
             (Size{.width = 1920.0F, .height = 1080.0F}));
}

} // namespace

QTEST_MAIN(TestEmuRuntime)
#include "test_emu_runtime.moc"
