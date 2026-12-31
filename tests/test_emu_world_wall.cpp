// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: the wall itself -- gaps, handles, the clock, fixtures, sounds.

#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "model/sounds.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::logOf;

namespace {

class TestEmuWorldWall : public QObject {
    Q_OBJECT

private slots:
    void init();

    void externalSampleCommonCoreScripts();
    void theApiListIsEmbedded();
    void undocumentedCallsAnnounceThemselvesOnce();
    void theClientsTableExtensionsAreThere();
    void anUndeclaredGlobalIsReportedOnceWithItsReader();
    void aGlobalDeclaredAsNilStaysSilent();
    void anUndocumentedLibraryMemberNamesItself();
    void aProbeTheClientsOwnScriptsMakeIsNotAGap();
    void engineHandlesAnswerTheIndexableQuestion();
    void aConsoleLineSeesTheRunningAddon();
    void distanceIsEuclideanAndHonoursIs2D();
    void theGlobalClockIsTheVirtualOne();
    void aClassIdIsAnObjectAndNotAString();
    void realImplementationsWinOverTheWall();
    void constantsAreDistinctNumbers();
    void fixturesLoadFromJson();
    void aBrokenFixtureIsReported();
    void noneOfTheNewLibrariesAreGapsAnyMore();
    void emptyCollectionsAreAnsweredAsEmpty();
    void theRunAnswersForItselfRatherThanForAClient();
    void whatAnAddonHangsOnTheWorldAndWhatTheWorldSaysBack();
    void selectionAndVisualChannelsHaveIndependentLifetimes();
    void theAddonsOwnSoundsAndWhatPlayingOneMeans();
    void aSilentClientHandsOutNoSoundButStillNamesThem();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    // A run over the default fixture, with `source` executed on top.
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source,
                                                      WorldFixture fixture = WorldFixture::builtin()) {
        return testsupport::startAddon(*m_addon, {.world = std::move(fixture)}, source, m_error);
    }
};

void TestEmuWorldWall::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

// These contracts belong to the external Lua modules. Load them in the same
// dependency order as a user addon opting into the client's common scripts.
void TestEmuWorldWall::externalSampleCommonCoreScripts() {
    const auto path = qEnvironmentVariable("AOUI_TEST_SAMPLE_COMMON");
    if (path.isEmpty())
        QSKIP("Set AOUI_TEST_SAMPLE_COMMON to the absolute path of SampleCommon");
    const auto root = io::toPath(path);
    QVERIFY2(root.is_absolute(), "AOUI_TEST_SAMPLE_COMMON must be an absolute path");

    model::WidgetPanel panel;
    panel.Name = "Panel";
    m_form->Children.push_back({.target = &panel, .href = {}});
    m_addon->userAddonInfo.useCommonScripts = true;
    const auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const auto loaded = (*runtime)->loadAddon(*m_addon, {.commonScriptsDir = root});
    QVERIFY2(loaded.setupError.isEmpty(), qPrintable(loaded.setupError));
    QVERIFY2(loaded.errors.empty(),
             loaded.errors.empty() ? "" : qPrintable(loaded.errors.front().message));
    QVERIFY(loaded.commonScriptsUsed);
    // The sample may additionally ship helpers under Scripts/.
    QCOMPARE_GE(loaded.commonScriptsRun, 6);

    const QByteArray probe = R"lua(
        assert(ADDON_NAME == common.GetAddonSysName())
        assert(math.clamp(13, 3, 10) == 10 and math.wrap(1, 2, 6) == 5)
        local list = {[0] = "first", [1] = "second"}
        table.normalize(list)
        assert(list[0] == nil and list[1] == "first" and list[2] == "second")
        table.denormalize(list)
        assert(list[0] == "first" and list[1] == "second" and list[2] == nil)

        assert(ToWs == userMods.ToWString and FromWs == userMods.FromWString)
        assert(FromVt == userMods.FromValuedText and common.GetCallStack == userMods.GetCallStack)
        assert(type(FromVt) == "function" and type(common.GetCallStack()) == "table")
        local label = ToWs("sample")
        assert(IsWs(label) and FromWs(label) == "sample" and not IsWs("sample"))

        Class("AuditBase", {points = 4})
        function AuditBase:Total() return self.points end
        Class("AuditChild", AuditBase())
        function AuditChild:Total() return self.points * self.factor end
        local input = {factor = 3}
        local child = AuditChild(input)
        assert(child == input and InstanceOf(child, AuditChild) and InstanceOf(child, AuditBase))
        assert(GetParentClass(AuditChild) == AuditBase and GetParentClass(child) == AuditChild)
        assert(child:Total() == 12 and AuditBase.Total(child) == 4)
        child.points = 5
        assert(child:Total() == 15 and AuditBase():Total() == 4)

        local widget = mainForm.wtPanel
        assert(IsTWidget(widget) and widget:GetParent() == mainForm)
        local raw = widget:GetRaw()
        assert(GetTWidget(raw) == widget and GetTWidgetById(raw:GetInstanceId()) == widget)
        assert(widget:IsEqual(raw) and not widget:IsEqual(mainForm))
        local monitor = advWidgetObjectMonitor(widget):Init()
        assert(monitor == widget and monitor.object == nil and not raw:IsVisible())
        monitor:Assign(false)
        assert(monitor.object == false and raw:IsVisible())
        monitor:Assign(nil)
        assert(monitor.object == nil and not raw:IsVisible())

        local receiver = {calls = 0}
        local function changed(self)
            assert(self == receiver)
            self.calls = self.calls + 1
        end
        local event = "EVENT_AVATAR_TARGET_CHANGED"
        local target = avatar.GetTarget()
        assert(target)
        advEvent.RegisterEventHandler(receiver, changed, event)
        avatar.UnselectTarget()
        assert(receiver.calls == 1 and not avatar.GetTarget())
        advEvent.UnRegisterEventHandler(receiver, changed, event)
        avatar.SelectTarget(target)
        assert(receiver.calls == 1 and avatar.GetTarget() == target)
    )lua";
    const auto result =
        (*runtime)->vm().run(std::span<const char>(probe), "external-core-contracts");
    QVERIFY2(result.has_value(), result ? "" : qPrintable(result.error().message));
    QVERIFY((*runtime)->handlerErrors().empty());
}

void TestEmuWorldWall::theApiListIsEmbedded() {
    // The list is generated from the API docs and embedded; a build that lost
    // the resource would leave every addon facing a bare environment, and every
    // other case here would pass for the wrong reason.
    const emu::ApiNames& names = emu::ApiNames::builtin();
    QCOMPARE_GT(names.functions.size(), 1000);
    QCOMPARE_GT(names.methods.size(), 100);
    QCOMPARE_GT(names.constants.size(), 100);
    QCOMPARE_GT(names.events.size(), 500);
    QVERIFY(names.methodsOf(QStringLiteral("ButtonSafe").toStdString()).size() >
            names.methodsOf(QStringLiteral("NoSuchSafe").toStdString()).size());
}

// The wall announces a name nothing implements, ONCE, and answers nil.
//
// It used to be shown with a documented name that nothing had got to yet --
// first a library function, then WidgetSafe:GetDebugInfo, then
// TextViewSafe:ShowClippedLine. There is no such name left: every documented
// library function and every documented widget method is implemented, so the
// wall stands only where the docs do NOT reach.
//
// That is what this checks now. The machinery is the same one; what it stands
// behind has shrunk to exactly the undocumented, which is the milestone.
void TestEmuWorldWall::undocumentedCallsAnnounceThemselvesOnce() {
    const auto runtime = start(QStringLiteral(
        "assert(type(avatar) == 'table', 'the avatar library is missing')\n"
        // Documented, and answered for real -- there is nothing behind it any
        // more to announce itself.
        "assert(mainForm:GetDebugInfo() ~= nil, 'a documented method fell to the wall')\n"
        // Undocumented: the wall takes it, answers nil, and says so once.
        "assert(avatar.NoSuchCall == nil, 'the guard invented a function')\n"
        "local twice = avatar.NoSuchCall\n"
        // A different name, and its own line.
        "local other = avatar.AnotherMissingCall\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList log = logOf(*runtime);
    QCOMPARE(log.size(), 2);
    QVERIFY2(log.at(0).startsWith(
                 QStringLiteral("not implemented by the emulator: avatar.NoSuchCall")),
             qPrintable(log.value(0)));
    QVERIFY2(log.at(1).startsWith(
                 QStringLiteral("not implemented by the emulator: avatar.AnotherMissingCall")),
             qPrintable(log.value(1)));
}

void TestEmuWorldWall::theClientsTableExtensionsAreThere() {
    // table.nkeys is undocumented, and its absence was worth four load errors in
    // UniverseMeter: its AddonBase caches it as an upvalue, so a stripped dump
    // could only say "attempt to call upvalue ''". Counting the hash part is the
    // whole point -- # would answer 2 here.
    const auto runtime =
        start(QStringLiteral("local mixed = { 'a', 'b', named = 1, other = 2 }\n"
                             "assert(table.isempty({}) and not table.isempty(mixed))\n"
                             "assert(not table.isempty({[false] = false}))\n"
                             "assert(not table.isempty({[47] = true}))\n"
                             "assert(table.nkeys(mixed) == 4, tostring(table.nkeys(mixed)))\n"
                             "assert(table.nkeys({}) == 0, 'an empty table has no keys')\n"
                             "assert(table.nkeys(table.clone(mixed)) == 4, 'clone lost keys')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldWall::anUndeclaredGlobalIsReportedOnceWithItsReader() {
    // The client raises on this, so every report is a real difference from the
    // game -- but a run that dies on the first one tells the author less than a
    // run that finishes and lists them, which is the bargain the wall makes too.
    const auto runtime = start(QStringLiteral(
        "local first = noSuchGlobalAnywhere\n"
        "local again = noSuchGlobalAnywhere\n" // twice: still one line
        "assert(first == nil and again == nil, 'a guard invented a value')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList log = logOf(*runtime);
    QCOMPARE(log.size(), 1);
    QVERIFY2(log.at(0).startsWith(
                 QStringLiteral("undeclared global read: noSuchGlobalAnywhere (test:1)")),
             qPrintable(log.value(0)));
}

void TestEmuWorldWall::aGlobalDeclaredAsNilStaysSilent() {
    // Global( name, nil ) declares a name and leaves no key in _G -- ModernUI
    // does exactly that, then fills it from another script. Asking _G for the
    // key would call that a gap; the guard has to ask the declaration instead.
    const auto runtime = start(QStringLiteral(
        "Global('declaredButEmpty', nil)\n"
        "assert(declaredButEmpty == nil, 'a declaration invented a value')\n"
        "declaredButEmpty = 42\n"
        "assert(declaredButEmpty == 42, 'the later assignment was refused')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldWall::anUndocumentedLibraryMemberNamesItself() {
    // The wall can only stand in for names the docs know. A field of a built-in
    // library that the client's LuaJIT has and ours does not slips past it --
    // that is precisely how table.nkeys hid.
    const auto runtime = start(QStringLiteral(
        "local missing = table.noSuchExtension\n"
        "assert(missing == nil, 'the guard invented a function')\n"
        "local walled = avatar.NoSuchUndocumentedCall\n")); // an API library too
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const QStringList log = logOf(*runtime);
    QCOMPARE(log.size(), 2);
    QVERIFY2(log.at(0).startsWith(
                 QStringLiteral("not implemented by the emulator: table.noSuchExtension (test:1)")),
             qPrintable(log.value(0)));
    QVERIFY2(log.at(1).startsWith(
                 QStringLiteral("not implemented by the emulator: avatar.NoSuchUndocumentedCall")),
             qPrintable(log.value(1)));
}

void TestEmuWorldWall::aProbeTheClientsOwnScriptsMakeIsNotAGap() {
    // AddonBase.lua:186 guards its call with `if common.Assert then`, so nil is
    // an answer the game itself expects there. Reporting it would cry wolf on
    // every run of every addon that loads the common scripts.
    const auto runtime = start(QStringLiteral(
        "assert(common.Assert == nil, 'something claims to be common.Assert')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldWall::engineHandlesAnswerTheIndexableQuestion() {
    // Personal filters accept numeric ObjectIds and indexable engine handles.
    const auto runtime = start(QStringLiteral(
        "assert(isindexableudata(avatar.GetId()) == false, 'ObjectId is numeric')\n"
        "assert(isindexableudata(mainForm) == true, 'a widget handle is indexable')\n"
        "assert(isindexableudata(common.GetEmptyWString()) == false, 'WString is the exception')\n"
        "assert(isindexableudata(42) == false, 'a number is not userdata')\n"
        "assert(isindexableudata(nil) == false, 'nil is not userdata')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldWall::aConsoleLineSeesTheRunningAddon() {
    // What the dock's Lua line does: the SAME state the addon runs in, so the
    // answer is about the live run and not about a fresh sandbox. Sent through
    // the addon's own LogInfo, so it lands in the log with everything else.
    const auto runtime = start(QStringLiteral("Global('muiProbe', 7)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const QString line = QStringLiteral("LogInfo(tostring(%1))")
                             .arg(QStringLiteral("muiProbe + (mainForm and 1 or 0)"));
    const QByteArray utf8 = line.toUtf8();
    const auto ran = runtime->vm().run(std::span<const char>(utf8),
                                       "<console>");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("8")}));
}

void TestEmuWorldWall::distanceIsEuclideanAndHonoursIs2D() {
    // The only real arithmetic the world does. A range-checking addon believes
    // this number, so 3-4-5 is asserted rather than "it returned something".
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "A", "posX": 0, "posY": 0, "posZ": 0 },
        "target": { "name": "B", "posX": 3, "posY": 4, "posZ": 12 }
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "local target = avatar.GetUnitList()[1]\n" // the avatar is not in the list

        "LogInfo(tostring(object.GetDistance(target)))\n"        // 3-4-12 -> 13
        "LogInfo(tostring(object.GetDistance(target, true)))\n"  // flat: 3-4 -> 5
        "LogInfo(tostring(object.GetPos(target).posZ))\n"
        "LogInfo(tostring(avatar.GetPos().posX))\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("13"), QStringLiteral("5"),
                                           QStringLiteral("12"), QStringLiteral("0")}));
}

void TestEmuWorldWall::theGlobalClockIsTheVirtualOne() {
    // "Является серверным временем" -- but it must be the RUN's time, not the
    // host's: an addon that measures elapsed time has to measure the clock the
    // emulator controls, or no two runs of the same journal would agree.
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "A" },
        "epochMs": 1787400000000
    })");
    QVERIFY(parsed.has_value());
    auto runtime = start(QStringLiteral(
        "Global('firstStamp', mission.GetGlobalDateTime().overallMs)\n"), *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(2000);

    const auto after = QStringLiteral(
        "local now = mission.GetGlobalDateTime()\n"
        "LogInfo(tostring(now.overallMs - firstStamp))\n"
        "LogInfo(tostring(now.y) .. '/' .. tostring(now.m) .. '/' .. tostring(now.d))\n"
        // The full LuaFullDateTime shape, one builder for every reporter:
        // wday is ENUM_DayOfWeek (Monday=1; 2026-08-22 is a Saturday), month
        // rides 0-based beside the 1-based m, and sysMonth is the name.
        "LogInfo(tostring(now.wday) .. '/' .. tostring(now.month) .. '/' .. now.sysMonth)\n");
    const QByteArray utf8 = after.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "after"));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("2000"), QStringLiteral("2026/8/22"),
                                           QStringLiteral("6/7/ENUM_Month_August")}));
}

void TestEmuWorldWall::aClassIdIsAnObjectAndNotAString() {
    // "Из объекта этого типа можно получить информацию вызовом функции
    // GetInfo( self )". ModernUI checks for that method before calling it, so a
    // plain string passes the check by accident -- indexing a string in Lua
    // lands in the string library -- and then fails to answer.
    const auto runtime = start(QStringLiteral(
        "local classId = avatar.GetClassId()\n"
        "assert(classId.GetInfo ~= nil, 'a class id with no GetInfo')\n"
        "LogInfo(apitype(classId))\n"
        "LogInfo(classId:GetInfo().className)\n"
        "LogInfo(classId.className)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The class name is one of the documented UPPER-CASE ones. Lower-casing it
    // cost a published addon a nil colour: see unit.GetClass in host_world.cpp.
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("CharacterClassId"),
                                           QStringLiteral("WARRIOR"),
                                           QStringLiteral("WARRIOR")}));
}

void TestEmuWorldWall::realImplementationsWinOverTheWall() {
    // Both are documented, so the wall would have covered them; the fixture and
    // the host must be the ones answering.
    const auto runtime = start(QStringLiteral(
        "assert(apitype(avatar.GetId()) == 'number', apitype(avatar.GetId()))\n"
        "assert(common.GetAddonName() == 'WorldAddon', common.GetAddonName())\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldWall::constantsAreDistinctNumbers() {
    // The docs name the constants but never say what they are worth; scripts
    // only ever compare them, so distinct and stable is the whole contract.
    const auto runtime = start(QStringLiteral(
        "assert(type(ADDON_STATE_LOADED) == 'number', type(ADDON_STATE_LOADED))\n"
        "assert(ADDON_STATE_LOADED ~= ADDON_STATE_NOT_LOADED, 'constants collide')\n"
        "assert(type(TOOLTIP_SIMPLEDESC) == 'number', 'tooltip types are missing')\n"
        // ADDON_NAME is the addon's name, not one of the numbered constants --
        // «системное имя аддона», "UserAddon/" + its folder.
        "assert(ADDON_NAME == 'UserAddon/WorldAddon', tostring(ADDON_NAME))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldWall::fixturesLoadFromJson() {
    const auto parsed = WorldFixture::fromJson(R"({
        "zone": { "name": "Зона", "subZone": "Подзона" },
        "avatar": { "name": "Кто-то", "level": 7, "health": 30, "maxHealth": 60 }
    })");
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->zoneName, QString::fromUtf8("Зона"));
    QCOMPARE(parsed->avatar.level, 7);
    QCOMPARE(parsed->avatar.healthPercent(), 50);
    // Keys the file omits keep their defaults rather than becoming empty.
    QCOMPARE(parsed->avatar.creatureRace, QStringLiteral("ENUM_CreatureRace_HUMANOID"));
    QVERIFY(!parsed->target.has_value());
    QVERIFY(parsed->group.empty());

    // And the shipped one is a whole little world.
    const WorldFixture& shipped = WorldFixture::builtin();
    QVERIFY(!shipped.zoneName.isEmpty());
    QVERIFY(shipped.target.has_value());
    QCOMPARE(shipped.group.size(), std::size_t(2));
}

void TestEmuWorldWall::aBrokenFixtureIsReported() {
    const auto broken = WorldFixture::fromJson("{ not json");
    QVERIFY(!broken.has_value());
    QVERIFY(!broken.error().isEmpty());
    const auto notAnObject = WorldFixture::fromJson("[1, 2]");
    QVERIFY(!notAnObject.has_value());
}

// The report is what the milestone is measured by, so it gets its own case:
// every name touched above must be answered by a real implementation rather
// than by the wall that announces a gap.
void TestEmuWorldWall::noneOfTheNewLibrariesAreGapsAnyMore() {
    const auto runtime =
        start(QStringLiteral("avatar.IsInspectAllowed()\n"
                             "avatar.IsTargetInspected()\n"
                             "avatar.GetInspectInfo()\n"
                             "avatar.GetGearScoreInfo()\n"
                             "avatar.EndInspect()\n"
                             "interaction.HasExchange()\n"
                             "matchMaking.CanAwayBattleEvent()\n"
                             "matchMaking.CanReturnToBattle()\n"
                             "mission.GetMaxCharacterSceneCount()\n"
                             "mission.FreePortrait(0, false)\n"
                             "mission.ClearCharacterScene(0)\n"
                             "group.StartReadyCheck()\n"
                             "group.ReportReadyCheck(false)\n"
                             "raid.GetReadyCheckInfo()\n"
                             "unit.GetGearScore(avatar.GetId())\n"
                             "unit.GetPlayerSoulLevel(avatar.GetId())\n"
                             "unit.GetEquipmentItemIds(avatar.GetId(), 0)\n"
                             "unit.GetFairyInfo(avatar.GetId())\n"
                             "object.IsFriend(avatar.GetId())\n"
                             "common.IsOnPayToPlayShard()\n"
                             "common.SendUserModsEvent('SCRIPT_TEST_PING', {})\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps, QStringList());
}

// A fixture has no quests, no map markers and nobody calling for help. The
// empty collection is the honest answer and the branch an author wants
// exercised -- the alternative, leaving them on the wall, makes an addon that
// walks the list take a "the emulator is missing something" detour instead.
void TestEmuWorldWall::emptyCollectionsAreAnsweredAsEmpty() {
    const auto runtime = start(QStringLiteral(
        // Every assertion here is about something the world MODELS and that is
        // genuinely empty, not about something not modelled yet. That
        // distinction is why this case has stopped expiring: the quest book, the
        // spell book and the emote list each got contents within a commit or two
        // of being used here, because "not modelled" is a moving target and
        // "modelled and empty" is not.
        // The calls for help were the empty collection here until the map
        // catalogue arrived and the fixture planted one; a map nobody has
        // marked anything on is the honest empty one now. Walked with next()
        // rather than #, because these lists are indexed from 0 and the length
        // operator answers one short of the truth about them.
        "local empire = cartographer.GetZonesMapId('ZoneEmpire1')\n"
        "assert(next(cartographer.GetMapMarkers(empire)) == nil, 'nothing is marked there')\n"
        "assert(next(cartographer.GetMapMarkers(empire)) == nil, 'still nothing')\n"
        "assert(cartographer.GetZonesMapQuests(empire).totalCount == 0, 'quests over there')\n"
        // NB the family is no longer one of the empty ones: the friend list has
        // a spouse in it now, and family.IsExist reads that list rather than
        // answering a hard-coded no. What IS empty is her ObjectId -- she is
        // not standing here, which is the documented "информация о супруге
        // доступна" turning false.
        "assert(family.IsExist(avatar.GetId()) == true, 'a spouse in the friend list')\n"
        "assert(family.GetSpouseId(avatar.GetId()) == nil, 'a spouse who is not here')\n"
        // The bank is the empty collection now: the default fixture dresses the
        // avatar and fills its bag, but nobody has walked up to a banker, and
        // the client answers a closed container exactly this way.
        "assert(containerLib.GetSize(ITEM_CONT_DEPOSITE) == 0, 'no bank')\n"
        "assert(next(containerLib.GetItems(ITEM_CONT_DEPOSITE)) == nil, 'nothing in it')\n"
        "assert(unit.GetFairyInfo(avatar.GetId()).isExist == false, 'no patron')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps, QStringList());
}

// The common.* calls that describe the RUN rather than the world: its locale,
// its architecture, its clock, its own call stack. Each is checked for the SHAPE
// the docs give it, not merely for not raising -- a function that returns the
// wrong number of values or drops a documented field passes "it ran" and still
// breaks the addon that reads it.
void TestEmuWorldWall::theRunAnswersForItselfRatherThanForAClient() {
    const auto runtime = start(QStringLiteral(
        // GetClientArch must equal one of the constants it is documented to
        // return -- the bug class this whole milestone opened with (SEX_*).
        "assert(common.GetClientArch() == CLIENT_ARCH_WIN64, 'arch is not a declared constant')\n"
        "assert(type(common.GetApiVersion()) == 'number', 'api version')\n"
        "assert(type(common.GetLocale()) == 'string', 'locale')\n"
        "assert(#common.GetLocaleList() >= 1, 'a run has at least its own locale')\n"
        "assert(common.GetStateName() == common.GetAddonName(), 'one addon, one state')\n"
        // The two-field tables, by their documented key names.
        "local limits = common.GetFatalityPhraseLimits()\n"
        "assert(limits.minLength and limits.maxLength, 'phrase limits')\n"
        "local pvp = unit.GetPvPFlagInfo(avatar.GetId())\n"
        "assert(pvp.isOn ~= nil and pvp.serverFlag ~= nil and pvp.playerFlag ~= nil, 'pvp flags')\n"
        // GetSex carries all three documented fields; the doc's own example
        // concatenates two of them without a nil check, so it is done here too.
        "local sex = unit.GetSex(avatar.GetId())\n"
        "assert(sex.sex == SEX_MALE or sex.sex == SEX_FEMALE, 'sex is a declared constant')\n"
        "local sentence = sex.raceSexName .. ' - it is ' .. sex.name\n"
        "assert(common.IsEmptyWString(sentence) == false, 'the documented example produces text')\n"
        "assert(unit.GetRace(avatar.GetId()).characterRace ~= nil, 'a player has a race name')\n"
        // Escaping has to hide exactly what the markup resolver reads.
        "local escaped = userMods.FromWString(common.EscapeWString(userMods.ToWString('a<b&c')))\n"
        "assert(escaped == 'a&lt;b&amp;c', 'escaped: ' .. escaped)\n"
        "assert(common.IsValuedObject(escaped) == false, 'nothing here is a ValuedObject')\n"
        "assert(type(userMods.GetCallStack()) ~= 'nil', 'a call stack')\n"
        // The shared generator: the same seed, so a replay rolls the same
        // numbers, and the float draw stays inside its range.
        "local f = common.GetRandFloat(1.5, 2.5)\n"
        "assert(f >= 1.5 and f <= 2.5, 'rand float out of range: ' .. tostring(f))\n"
        // A range with no real width has nothing to draw from: nil, not a
        // NaN (and not an abort -- a debug libstdc++ asserts on a NaN end).
        "assert(common.GetRandFloat(0/0, 1) == nil, 'a NaN end drew a number')\n"
        "assert(common.GetRandFloat(0, 1/0) == nil, 'an infinite end drew a number')\n"
        "assert(common.GetRandFloat(-1.7e308, 1.7e308) == nil, 'an overflowing width')\n"
        "local back = common.GetRandFloat(2.5, 1.5)\n"
        "assert(back >= 1.5 and back <= 2.5, 'ends the wrong way round: ' .. tostring(back))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// What an addon hangs on the world, and what the world says back about a thing.
//
// A run has no camera, and this case is where that shows: the projection list
// is MEMBERSHIP -- state a run can hold and a reader can ask back -- while the
// screen position it would carry is the boundary of the documented range,
// because nothing is in view when there is no view. Everything else here is
// derived from what the world already knows rather than stated twice.
void TestEmuWorldWall::whatAnAddonHangsOnTheWorldAndWhatTheWorldSaysBack() {
    model::WidgetPanel marker;
    marker.Name = "Marker";
    m_form->Children.push_back({.target = &marker, .href = {}});
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local me = avatar.GetId()\n"
        "local dummy = avatar.GetTarget()\n"
        "local merchant, astral = nil, nil\n"
        "for _, id in pairs(avatar.GetUnitList()) do\n"
        "  local name = userMods.FromWString(object.GetName(id))\n"
        "  if name == 'Торговец Ждан' then merchant = id end\n"
        "  if name == 'Астральный хищник' then astral = id end\n"
        "end\n"
        "assert(merchant ~= nil and astral ~= nil, 'the world is missing somebody')\n"
        // The projection list: nothing is in it until an addon puts it there.
        "assert(object.GetProjectedInfo(dummy) == nil, 'nothing is projected yet')\n"
        "object.AddToProjected(dummy, ATTACHED_OBJECT_POS_UP)\n"
        "local shown = object.GetProjectedInfo(dummy)\n"
        "assert(shown ~= nil, 'it was added and is not there')\n"
        // The distance IS real; the screen position is not, and says so by
        // sitting on the boundary of the documented [-1, 1] range.
        "assert(shown.playerDistance > 16 and shown.playerDistance < 18, 'the real distance')\n"
        "assert(math.abs(shown.posX) == 1, 'out of view, because there is no view')\n"
        "assert(shown.cameraDistance == shown.playerDistance, 'the viewpoint is the avatar')\n"
        "assert(shown.isLos == true and shown.canProject == true, 'nothing occludes a fixture')\n"
        "object.RemoveFromProjected(dummy)\n"
        "assert(object.GetProjectedInfo(dummy) == nil, 'it was taken out again')\n"
        // ...and the instant form answers WITHOUT the list.
        "assert(object.GetInstantProjectedInfo(dummy) ~= nil, 'the instant one needs no list')\n"
        // Widgets hung on an object, and the two ways of taking them off.
        "object.AttachWidget2D(dummy, mainForm, ATTACHED_OBJECT_POS_UP)\n"
        "object.DetachWidget2D(dummy, mainForm)\n"
        "object.AttachWidget2D(dummy, mainForm, ATTACHED_OBJECT_POS_BOTTOM)\n"
        "object.DetachWidget2D(dummy)\n" // "если параметр не указан -- ВСЕ"
        "local scene = common.GetAddonMainForm('Main'):GetChildChecked('MainScreenControl3D')\n"
        "local mark = mainForm:GetChildChecked('Marker')\n"
        "assert(not pcall(object.AttachWidget3D, dummy, mainForm, mainForm, 0))\n"
        "object.DetachWidget3D(dummy, mainForm)\n"
        "assert(mainForm:IsVisibleEx() and not scene:IsAddedAsWidget3D(mainForm))\n"
        "scene:AddWidget3D(mark)\n"
        "assert(not mark:IsVisibleEx())\n"
        "object.AttachWidget3D(dummy, scene, mark, 0)\n"
        "object.AttachWidget3D(me, scene, mark, 0)\n"
        "object.DetachWidget3D(dummy, mark)\n"
        "assert(mark:IsVisibleEx())\n"
        "object.DetachAllWidgets3D(dummy)\n"
        "assert(mark:IsVisibleEx())\n"
        "object.DetachAllWidgets3D(me)\n"
        "assert(not mark:IsVisibleEx() and scene:IsAddedAsWidget3D(mark))\n"
        "local bolted = transport.GetDevices(hangar.GetActiveShip())[1]\n"
        "object.AttachWidget3D(bolted, scene, mark, 0)\n"
        "assert(mark:IsVisibleEx())\n"
        "object.DetachWidget3D(bolted, mark)\n"
        "assert(not mark:IsVisibleEx())\n"
        // Marks on the world. None has a reader in the API; all are state.
        "object.Highlight(dummy, 'SELECTION', { r = 1, g = 0, b = 0, a = 0.2 })\n"
        "object.Highlight(dummy, 'SELECTION', nil)\n"
        "object.SetCutTerrainArea(dummy, 1.0, 2.0)\n"
        "object.SetCutTerrainArea(nil, 1.0, 2.0)\n"
        "object.StartVisualAction(dummy, VIS_ACTION_NPC_TALK, nil)\n"
        "object.StopVisualAction(dummy, VIS_ACTION_NPC_TALK)\n"
        "unit.Select(dummy, true, nil, nil, nil)\n"
        "unit.Select(dummy, false, nil, nil, nil)\n"
        // Where a buff came from, and the chain it belongs to.
        "local stance = object.GetBuffBySysName(me, 'WarriorBattleStance')\n"
        "assert(stance ~= nil, 'the avatar lost its stance')\n"
        "local from = object.GetBuffProducer(stance)\n"
        "assert(from.casterId == me, 'the avatar cast it on itself')\n"
        "assert(apitype(from.spellId) == 'SpellId', 'with a spell')\n"
        "assert(from.abilityId == nil and from.buffId == nil, 'and with nothing else')\n"
        "local food = object.GetBuffBySysName(me, 'FoodWellFed')\n"
        "assert(object.GetBuffProducer(food).mapModifierId ~= nil, 'a modifier hung this one')\n"
        "assert(object.GetBuffProducer(food).casterId == nil, 'and nobody cast it')\n"
        "local ranks = object.GetBuffRanks(object.GetBuffInfo(stance).buffId)\n"
        "assert(#ranks == 3, 'three ranks')\n"
        "assert(apitype(ranks[1]) == 'BuffId', 'each a buff resource')\n"
        // A buff with no chain is still a chain of one.
        "local lone = object.GetBuffRanks(object.GetBuffInfo(food).buffId)\n"
        "assert(#lone == 1, 'a buff with no ranks is a buff of rank one')\n"
        // Taking one off: three refusals, and each is the client's.
        "assert(object.GetBuffInfo(stance).canDetach == true, 'this one can be shrugged off')\n"
        "local before = object.GetBuffCount(me)\n"
        "local aura = object.GetBuffBySysName(me, 'FactionExpeditionSupporter')\n"
        "object.RemoveBuff(aura)\n"
        "assert(object.GetBuffCount(me) == before, 'an aura that cannot be shrugged off')\n"
        "local weakness = object.GetBuffBySysName(dummy, 'TrainingWeakness')\n"
        "object.RemoveBuff(weakness)\n"
        "assert(object.GetBuffCount(dummy) == 1, 'and a debuff on somebody else')\n"
        "object.RemoveBuff(stance)\n"
        "assert(object.GetBuffCount(me) == before - 1, 'but a removable one comes off')\n"
        // Who is looking at it, and how worn its resistance is.
        "assert(object.IsDetected(merchant) == true, 'two detectors have found him')\n"
        "assert(object.GetDetectors(merchant)[CLIENT_DETECTOR_VENDOR_NPC] == true, 'which')\n"
        "assert(object.GetDetectors(merchant)[CLIENT_DETECTOR_SPOUSE] == nil, 'and which not')\n"
        "assert(object.IsDetected(astral) == false, 'nothing is looking for the beast')\n"
        "local worn = object.GetDiminishingState(dummy)\n"
        "assert(worn[ENUM_DiminishingGroup_Stun] == 2, 'stunned twice already')\n"
        "assert(worn[ENUM_DiminishingGroup_Fear] == nil, 'and never feared')\n"
        // The world secrets: the flag and the list are NOT one question.
        "assert(object.HasWorldSecret(merchant) == true, 'he can finish one')\n"
        "assert(object.HasWorldSecret(me) == false, 'a player finishes none')\n"
        "local secrets = object.GetWorldSecrets(merchant)\n"
        "assert(countFromZero(secrets) == 1, 'and the player has opened it')\n"
        "assert(avatar.GetSecretInfo(secrets[0]) ~= nil, 'the id reads back')\n"
        "assert(countFromZero(object.GetWorldSecrets(dummy)) == 0, 'a dummy holds none')\n"
        // What KIND of thing an id names -- three of them read the id itself.
        "assert(object.HasBuffManager(me) == true, 'a creature can carry buffs')\n"
        "assert(object.HasBuffManager(hangar.GetShips()[1]) == true, 'and so can a ship')\n"
        "assert(object.HasBuffManager(avatar.GetSpellBook()[1]) == false, 'a spell cannot')\n"
        "assert(object.HasMobVisual(dummy) == true, 'the dummy looks like a mob')\n"
        "assert(object.HasMobVisual(me) == false, 'and a player does not')\n"
        "assert(object.HasQuest(merchant) == true, 'he has quests either way')\n"
        "assert(object.HasQuest(me) == false, 'a player hands out none')\n"
        "assert(object.IsAstralUnit(astral) == true, 'the beast is astral')\n"
        "assert(object.IsAstralUnit(dummy) == false, 'the dummy is not')\n"
        "local ship = hangar.GetActiveShip()\n"
        "assert(object.IsTransport(ship) == true, 'a ship is a transport')\n"
        "assert(object.IsExist(ship) and object.GetName(ship) == "
        "transport.GetShipInfo(ship).name)\n"
        "local hp = object.GetHealthInfo(ship)\n"
        "assert(hp.value == 21000 and hp.limit == transport.GetHealthMaximum(ship))\n"
        "assert(hp.valuePercents == 87 and hp.isInvulnerable == false)\n"
        "assert(object.GetHealthInfo(hangar.GetShips()[2]).valuePercents == 100)\n"
        "assert(object.GetManaInfo(ship) == nil)\n"
        "assert(object.IsDevice(dummy) == false, 'and a creature is no device')\n"
        // And what is within arm's reach.
        "assert(object.IsInUsageRange(merchant) == true, 'he is three metres away')\n"
        "assert(object.IsInUsageRange(dummy) == false, 'and the dummy is seventeen')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldWall::selectionAndVisualChannelsHaveIndependentLifetimes() {
    const auto runtime = start(QStringLiteral(
        "local group = common.GetStateRelatedResourceGroup('Common')\n"
        "local alias = ENUM_UIAliasResourceType_DecalTemplate\n"
        "local decal = group:GetResource('TargetSelect', alias)\n"
        "assert(apitype(decal) == 'DecalObjectId' and type(decal) == 'userdata')\n"
        "assert(group:GetResource('TargetSelect', alias) == decal)\n"
        "local suffix = string.char(0) .. 'Extra'\n"
        "assert(common.GetStateRelatedResourceGroup('Common' .. suffix, true) == nil)\n"
        "assert(group:GetResource('TargetSelect' .. suffix, alias) == nil)\n"
        "assert(group:GetResource('Missing', alias) == nil)\n"
        "assert(group:GetResource('TargetSelect', alias + 1) == nil)\n"
        "assert(group:GetResource('TargetSelect') == nil)\n"
        "local id = avatar.GetId()\n"
        "unit.Select(id, true, decal, {r=1, g=1, b=1, a=0}, 2)\n"
        "mission.SetAEMarkDecal(decal)\n"
        "mission.SetAEMarkOutOfRangeDecal(decal)\n"
        "assert(not pcall(mission.SetAEMarkOutOfRangeDecal, nil))\n"
        // This emulator records the active channels. It has no visual script renderer.
        "object.StartVisualAction(id, 3, 10)\n"
        "object.StartVisualAction(id, 4, 11)\n"
        "object.StartVisualAction(id, 3, 12)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->world());
    const auto& world = *runtime->world();
    QCOMPARE(world.selectedUnits().size(), 1);
    QVERIFY(world.isSelected(world.roster().avatarId()));
    QVERIFY(world.astralEchoMark().hasDecal);
    QVERIFY(world.astralEchoMark().hasOutOfRangeDecal);
    const auto& actions = world.scene().visualActions;
    QCOMPARE(actions.size(), 2);
    QVERIFY(actions.front().first == actions.back().first);
    QVERIFY(!runtime->evaluate(QStringLiteral("unit.Select(avatar.GetId(), false, nil, nil, nil)\n"
                                              "object.StopVisualAction(avatar.GetId(), 3)")));
    QVERIFY(world.selectedUnits().empty());
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.front().second, 4);
    QVERIFY(!runtime->evaluate(QStringLiteral("object.StopVisualAction(avatar.GetId(), 4)")));
    QVERIFY(actions.empty());
}

// The addon's own sounds: the group its descriptor declares, the id that names
// one, and the object common.CreateSound hands back.
//
// Every fact checked here is one an addon can observe on a machine with no
// audio at all -- which is the whole claim the sound support makes.
void TestEmuWorldWall::theAddonsOwnSoundsAndWhatPlayingOneMeans() {
    // A group shaped exactly like ModernBossMod's: two events the project
    // lists, and one the group names but the project does not carry.
    auto project = std::make_unique<model::FMODProject>();
    project->eventsInfo.push_back(
        model::EventInfo{.eventName = "/test/Alarm", .bankNames = {"test.bsb"}});
    project->eventsInfo.push_back(
        model::EventInfo{.eventName = "/test/Alert", .bankNames = {"test.bsb"}});
    auto sounds = std::make_unique<model::UIRelatedSounds>();
    for (const char* const name : {"Alarm", "Alert"})
        sounds->Items.push_back(model::UISoundResource{
            .name = name,
            .resource = model::Sound2D{.name = std::string("test/") + name,
                                       .project = {.target = project.get(), .href = {}}}});
    sounds->Items.push_back(model::UISoundResource{
        .name = "Orphan",
        .resource = model::Sound2D{.name = "test/NoSuchEvent",
                                   .project = {.target = project.get(), .href = {}}}});
    m_addon->soundsGroups.push_back(
        model::UIRelatedSoundsGroup{.groupName = "TestGroup",
                                    .sounds = {.target = sounds.get(), .href = {}}});
    m_addon->soundsGroups.push_back(
        model::UIRelatedSoundsGroup{.groupName = "Common",
                                    .sounds = {.target = sounds.get(), .href = {}}});
    const auto decal = std::make_unique<model::DecalTemplate>();
    auto decals = std::make_unique<model::UIRelatedDecalObjects>();
    decals->Items.push_back(
        {.name = "AddonDecal", .resource = {.target = decal.get(), .href = {}}});
    m_addon->decalObjects.target = decals.get();

    const auto runtime = start(QStringLiteral(
        "assert(common.IsSoundEnabled() == true, 'a run with sound says it has none')\n"
        "local group = common.GetAddonRelatedSoundGroup('TestGroup')\n"
        "assert(apitype(group) == 'RelatedSoundsLua', 'the group is not one')\n"
        // One addon in one state: the State* variant answers from the same
        // groups, exactly as the text and texture families do.
        "assert(common.GetStateRelatedSoundGroup('TestGroup') ~= nil, 'the state group')\n"
        "assert(common.GetAddonRelatedSoundGroup('NoSuchGroup', true) == nil, 'a group that "
        "is not declared')\n"
        "assert(group:HasSound('Alarm') == true, 'a declared sound is missing')\n"
        "assert(group:HasSound('Nope') == false, 'an undeclared sound is there')\n"
        "local list = group:GetList()\n"
        "assert(list[1] == 'Alarm' and list[3] == 'Orphan' and list[4] == nil, 'the list')\n"
        "assert(group:GetSound('Nope') == nil, 'a sound that is not in the group')\n"
        "local id = group:GetSound('Alarm')\n"
        "assert(apitype(id) == 'Sound2DId', 'GetSound did not answer an id')\n"
        "local resources = assert(common.GetStateRelatedResourceGroup('Common'))\n"
        "assert(apitype(resources) == 'RelatedResourcesLua')\n"
        "assert(resources:GetResource('Alarm') == id)\n"
        "local decal = resources:GetResource('AddonDecal', "
        "ENUM_UIAliasResourceType_DecalTemplate)\n"
        "assert(apitype(decal) == 'DecalObjectId')\n"
        "assert(resources:GetResource('Missing') == nil)\n"
        "assert(common.GetStateRelatedResourceGroup('Optional', true) == nil)\n"
        "assert(common.GetStateRelatedResourceGroup('Required', false) == nil)\n"
        // Two lookups of the same name name the same resource, which is what an
        // addon caching ids by identity expects.
        "assert(id == group:GetSound('Alarm'), 'the same sound is two sounds')\n"
        "assert(id ~= group:GetSound('Alert'), 'two sounds are the same sound')\n"
        // The group names it, but the FMOD project carries no such event, so
        // there is nothing for the client to build: "nil в случае ошибки".
        "assert(common.CreateSound(group:GetSound('Orphan')) == nil, 'an event that does not "
        "exist was played')\n"
        "assert(common.CreateSound(nil) == nil, 'nil is a sound')\n"
        "assert(common.CreateSound('Alarm') == nil, 'a string is a sound')\n"
        "local sound = common.CreateSound(id)\n"
        "assert(apitype(sound) == 'Sound2DLua', 'CreateSound did not answer a sound')\n"
        "assert(sound:IsPlaying() == false, 'a fresh sound is already playing')\n"
        "assert(sound:GetVolume() == 1.0, 'a fresh sound is not at full volume')\n"
        "sound:Play()\n"
        "assert(sound:IsPlaying() == true, 'Play did not start it')\n"
        // "Если звук уже играется, то функция ничего не делает" -- and the way
        // to see that it did nothing is that it did not clear the pause.
        "sound:SetPaused(true)\n"
        "assert(sound:IsPaused() == true and sound:IsPlaying() == false, 'pausing')\n"
        "sound:Play()\n"
        "assert(sound:IsPaused() == true, 'Play un-paused a sound it should have ignored')\n"
        "sound:SetPaused(false)\n"
        "assert(sound:IsPlaying() == true, 'un-pausing did not resume it')\n"
        // "Воспроизведение не обязательно обозначает слышимость, у звука может
        // быть нулевая громкость" -- so neither of these stops it.
        "sound:SetMuted(true)\n"
        "sound:SetVolume(0)\n"
        "assert(sound:IsMuted() == true and sound:IsPlaying() == true, 'mute stopped it')\n"
        "assert(sound:GetVolume() == 0, 'the volume did not take')\n"
        // The card words 0.0 and 1.0 as what the number means, and GetVolume
        // promises to answer inside that range.
        "sound:SetVolume(4)\n"
        "assert(sound:GetVolume() == 1.0, 'the volume was not clamped')\n"
        // A NaN is no volume: std::clamp hands it straight through, and
        // GetVolume would then answer something that is not even a number.
        "sound:SetVolume(0.5)\n"
        "sound:SetVolume(0/0)\n"
        "assert(sound:GetVolume() == 0.5, 'a NaN became the volume')\n"
        "sound:SetVolume(1e300)\n" // finite, and past a float: saturated, then clamped
        "assert(sound:GetVolume() == 1.0, 'a preposterous volume')\n"
        "sound:Stop(false)\n"
        "assert(sound:IsPlaying() == false, 'Stop did not stop it')\n"
        "sound:Stop(true)\n" // "Если звук не играется, то функция ничего не делает"
        "assert(sound:IsPlaying() == false, 'stopping a stopped sound')\n"
        // The prolonged-state slots: 0 - 20, and a new sound replaces the one
        // that was in its slot.
        "assert(common.CreateProlongedStateSound(id, 21) == nil, 'slot 21 exists')\n"
        "assert(common.CreateProlongedStateSound(id, -1) == nil, 'slot -1 exists')\n"
        "local first = common.CreateProlongedStateSound(id, 3)\n"
        "assert(apitype(first) == 'Sound2DLua', 'the slot did not answer a sound')\n"
        "first:Play()\n"
        "local second = common.CreateProlongedStateSound(group:GetSound('Alert'), 3)\n"
        "assert(first:IsPlaying() == false, 'the replaced sound kept playing')\n"
        "assert(second:IsPlaying() == false, 'a fresh sound started itself')\n"
        // A different slot leaves the first one alone: "Звуки для разных слотов
        // взаимодействуют по общим правилам".
        "second:Play()\n"
        "local other = common.CreateProlongedStateSound(id, 4)\n"
        "assert(second:IsPlaying() == true, 'another slot stopped this one')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    QStringList missingGroups;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
        else if (line.subject == QStringLiteral("common.GetStateRelatedResourceGroup"))
            missingGroups << line.text;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QCOMPARE(missingGroups, QStringList{QStringLiteral("Missing required resource group 'Required'")});
}

// The other branch the client documents: "При отключенном звуке API связанные
// со звуком (кроме данной) могут иметь неожиданное поведение (возврат nil без
// выполнения действий)". A fixture is how a run gets there, and an addon that
// only checks `if sound then` has to survive it.
void TestEmuWorldWall::aSilentClientHandsOutNoSoundButStillNamesThem() {
    auto sounds = std::make_unique<model::UIRelatedSounds>();
    sounds->Items.push_back(model::UISoundResource{
        .name = "Alarm", .resource = model::Sound2D{.name = "test/Alarm", .project = {}}});
    m_addon->soundsGroups.push_back(
        model::UIRelatedSoundsGroup{.groupName = "TestGroup",
                                    .sounds = {.target = sounds.get(), .href = {}}});
    WorldFixture silent = WorldFixture::builtin();
    silent.soundEnabled = false;

    const auto runtime = start(
        QStringLiteral(
            "assert(common.IsSoundEnabled() == false, 'a silent run says it has sound')\n"
            // The lookup is a read of the addon's own resource table, not an
            // action, so it still answers -- which is what lets an addon build
            // its sound menu on a machine somebody muted.
            "local group = common.GetAddonRelatedSoundGroup('TestGroup')\n"
            "assert(group ~= nil and group:HasSound('Alarm') == true, 'the group went away')\n"
            "local id = group:GetSound('Alarm')\n"
            "assert(apitype(id) == 'Sound2DId', 'the id went away')\n"
            // The two that ACT are the ones that answer nothing.
            "assert(common.CreateSound(id) == nil, 'a silent client made a sound')\n"
            "assert(common.CreateProlongedStateSound(id, 0) == nil, 'a silent slot')\n"),
        silent);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

} // namespace

QTEST_MAIN(TestEmuWorldWall)
#include "test_emu_world_wall.moc"
