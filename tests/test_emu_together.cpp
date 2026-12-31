// Several addons in one run: the audience of an event, the copy that crosses
// between two Lua states, and the one world they all look at.
//
// Everything here was unreachable before emu/addon_set.h existed -- the run held
// exactly one addon, and the code said so where SendEvent is implemented.

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/addon_set.h"
#include "emu/api_stubs.h"
#include "emu/combat_script.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_queue.h"
#include "io/lua_text.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "support/script_files.h"

using namespace aoui;

namespace {

class TestEmuTogether : public QObject {
    Q_OBJECT

private slots:
    void init();
    void yarAdvancesOnceAtEveryCaptureAndScore();
    void workshopNotifiesBothAddonsAfterCommit();
    void lfgPublishesOneSearchBeforeProcessingRecursiveLeave();

    void classEventsShareWorld();
    void sparkReturnsOnce();
    void anEventCrossesToTheOtherAddon();
    void personalLimitsApplyToEachOwnerAndTheWholeSet();
    void constantsAreSharedOnlyInsideTheirRun();
    void aloneNobodyElseHearsIt();
    void bothHearItInTheSameTick();
    void thePayloadIsACopyNotTheSameTable();
    void previewsUseTheSendersEncodingAndPreservePayloadBytes();
    void aPayloadTheClientWouldRefuseDoesNotCross();
    void oneWorldStandsBehindThemAll();
    void mountSummonReachesBothAddons();
    void moodCommandRunsOnceAcrossAddons();
    void lootIsAwardedOnceAcrossAddons();
    void mailMoneyIsCommittedBeforeCallingEitherAddon();
    void exchangeNotificationsFinishBeforeReentrantActions();
    void exchangeLosesThePartnerAfterNotifyingBothAddons();
    void guildChangesReachBothAddons();
    void aReadyCheckRunsOnceForBothAddons();
    void anAuctionResponseAdvancesTheSharedWorldOnce();
    void aFightIsPlayedOnceForEverybody();
    void aGeneratedRefinementReachesEveryListener();
    void aPeerAddonHasAForm();
    void peerVisibilityUsesTheOwnersTree();
    void peerIconChangesPaintTheOwnersWidget();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    std::unique_ptr<emu::AddonSet> m_set;

    // A bare addon: a name and a main form, which is all a run needs to exist.
    [[nodiscard]] model::UIAddon& makeAddon(const char* name) {
        auto form = std::make_unique<model::WidgetForm>();
        form->Name = name;
        auto addon = std::make_unique<model::UIAddon>();
        addon->Name = name;
        addon->Form.target = form.get();
        model::UIAddon& raw = *addon;
        m_keep.push_back(std::move(form));
        m_keep.push_back(std::move(addon));
        return raw;
    }

    // Loads `names` into one set and seals it.
    void build(std::initializer_list<const char*> names) {
        m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
        for (const char* name : names)
            QVERIFY(m_set->add(makeAddon(name), emu::RunOptions{}).has_value());
        m_set->seal();
    }

    [[nodiscard]] emu::AddonRuntime& member(qsizetype at) {
        return *m_set->members().at(static_cast<std::size_t>(at)).runtime;
    }

    [[nodiscard]] QString run(qsizetype at, const QString& source) {
        const QByteArray utf8 = source.toUtf8();
        const auto ran = member(at).vm().run(std::span<const char>(utf8), "test");
        return ran ? QString() : ran.error().message;
    }

    [[nodiscard]] QStringList saidBy(qsizetype at) {
        QStringList out;
        for (const emu::LogLine& line : member(at).transcript())
            if (line.kind == emu::LogLine::Kind::Message)
                out << line.text;
        return out;
    }
};

void TestEmuTogether::personalLimitsApplyToEachOwnerAndTheWholeSet() {
    // Each of twenty addons takes nine manual and one automatic claim.
    // The twenty-first must wait until one of those claims is released.
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    constexpr int kOwners = 20;
    constexpr int kGlobalLimit = 200;
    for (int i = 0; i <= kOwners; ++i) {
        const auto name = QStringLiteral("Owner%1").arg(i).toUtf8();
        QVERIFY(m_set->add(makeAddon(name.constData()), {}).has_value());
    }
    m_set->seal();
    const auto& personal = member(0).world()->personalEvents();
    for (int i = 0; i < kOwners; ++i) {
        QVERIFY(run(i, QStringLiteral(R"lua(
            local event, id = "EVENT_MANA_RECEIVED", group.GetMembers()[2].id
            for i=1,9 do common.EnablePersonalEvent(event, id) end
            common.RegisterEventHandler(function() end, event, {id=id})
            common.EnablePersonalEvent(event, id)
        )lua"))
                    .isEmpty());
    }
    QCOMPARE(personal.claimCount(), kGlobalLimit);
    const auto enable = QStringLiteral(
        "common.EnablePersonalEvent('EVENT_MANA_RECEIVED', group.GetMembers()[2].id)");
    QVERIFY(run(kOwners, enable).isEmpty());
    QCOMPARE(personal.claimCount(), kGlobalLimit);
    QVERIFY(run(0, QStringLiteral("common.UnRegisterEvent('EVENT_MANA_RECEIVED')")).isEmpty());
    QCOMPARE(personal.claimCount(), kGlobalLimit - 1);
    QVERIFY(run(kOwners, enable).isEmpty());
    QCOMPARE(personal.claimCount(), kGlobalLimit);
    QVERIFY(run(kOwners, QStringLiteral("common.EnablePersonalEvent('EVENT_OBJECT_MANA_CHANGED', "
                                        "group.GetMembers()[2].id)"))
                .isEmpty());
    QCOMPARE(personal.claimCount(), kGlobalLimit + 1);
}

void TestEmuTogether::sparkReturnsOnce() {
    const auto fixture = emu::WorldFixture::fromJson(R"({
        "zone":{"mapSysName":"Home"},
        "avatar":{"name":"Avatar","posX":30},
        "mobs":[{"name":"Other","zonesMap":"Away","posX":31},
                {"name":"Far","posX":80},{"name":"Near","posX":25}],
        "npc":{"interactors":[
            {"name":"Other","vendorType":"VENDOR_MYRRH"},
            {"name":"Far","vendorType":"VENDOR_MYRRH"},
            {"name":"Near","vendorType":"VENDOR_MYRRH"}]},
        "classMechanics":{"sparkReturnDelayMs":5000,"sparkCost":5},
        "currencies":[{"sysName":"myrrh","value":12}]
    })");
    QVERIFY(fixture);
    for (const int expected : {25, 30, 75}) {
        auto setup = *fixture;
        if (expected == 30)
            setup.mobs.clear();
        if (expected == 75)
            setup.respawnPoint = emu::RespawnPoint{.x = 75, .y = 12, .z = 0};
        m_set = emu::AddonSet::create(std::move(setup));
        for (const auto* name : {"Observer", "Healer"})
            QVERIFY(m_set->add(makeAddon(name), {}).has_value());
        m_set->seal();
        for (const int i : {0, 1})
            QCOMPARE(run(i, QStringLiteral(R"lua(
                local on = common.RegisterEventHandler
                on(function()
                    avatar.Respawn()
                    assert(not avatar.IsInRespawn())
                    LogInfo("interrupted")
                end, "EVENT_ACTION_PROGRESS_FINISH")
                on(function(p)
                    assert(p.alive == avatar.IsAlive())
                    if not p.alive then
                        LogInfo("dead")
                        avatar.Respawn()
                    end
                end, "EVENT_AVATAR_ALIVE_CHANGED")
                on(function(p)
                    assert(p.delta == -5 and avatar.GetCurrencyValue(p.id).value == 7)
                    LogInfo("paid")
                    avatar.CallSpark()
                end, "EVENT_CURRENCY_VALUE_CHANGED")
                on(function()
                    assert(avatar.IsInRespawn())
                    LogInfo("started")
                    avatar.CallSpark()
                end, "EVENT_RESPAWN_STARTED")
                on(function()
                    assert(avatar.IsReadyForFinallyRespawn())
                    LogInfo("ready")
                    avatar.FinallyRespawn()
                end, "EVENT_READY_FOR_FINALLY_RESPAWN")
                on(function() LogInfo("back") end, "EVENT_RESPAWN_FROM_GRAVEYARD")
            )lua")),
                     QString());
        auto& world = m_set->world();
        world.startCast(world.roster().avatarId(), QStringLiteral("Interrupt"), 500);
        world.setVitality(world.roster().avatarId(), emu::WorldHost::Vitality::Dead);
        QCOMPARE(run(0, QStringLiteral("avatar.Respawn()")), QString());
        QCOMPARE(run(1, QStringLiteral("avatar.CallSpark()")), QString());
        QCOMPARE(run(0, QStringLiteral("avatar.CallSpark(); avatar.FinallyRespawn()")), QString());
        m_set->step(6000);
        QCOMPARE(world.avatar().posX, static_cast<double>(expected));
        QVERIFY(member(0).handlerErrors().empty() && member(1).handlerErrors().empty());
        QCOMPARE(saidBy(0), saidBy(1));
        QCOMPARE(saidBy(1), QStringList({QStringLiteral("interrupted"), QStringLiteral("dead"),
                                         QStringLiteral("started"), QStringLiteral("paid"),
                                         QStringLiteral("ready"), QStringLiteral("back")}));
    }
}

void TestEmuTogether::classEventsShareWorld() {
    const auto fixture = emu::WorldFixture::fromJson(R"({
        "avatar":{"className":"PSIONIC"}, "target":{"name":"Dummy"},
        "sheet":{"variables":[{"sysName":"BloodPool","value":2,"maxValue":9}]}
    })");
    QVERIFY(fixture);
    m_set = emu::AddonSet::create(*fixture);
    for (const auto* name : {"Observer", "Caster"})
        QVERIFY(m_set->add(makeAddon(name), emu::RunOptions{}));
    m_set->seal();
    for (const int i : {0, 1})
        QCOMPARE(run(i, QStringLiteral(R"lua(
            Global("seen", "")
            local function on(name, suffix)
                common.RegisterEventHandler(function() seen = seen .. suffix end, "EVENT_" .. name)
            end
            on("VARIABLE_VALUE_CHANGED", "V")
            on("NECROMANCER_BLOOD_POOL_CHANGED", "B")
            on("AVATAR_PSIONIC_CONTACT_ADDED", "A")
            on("AVATAR_PSIONIC_CONTACT_CHANGED", "C")
            on("AVATAR_PSIONIC_CONTACT_REMOVED", "R")
        )lua")),
                 QString());
    const auto script = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":10, "do":"variable", "sysName":"BloodPool", "amount":99},
        {"atMs":20, "do":"contact", "sysName":"PSIONIC_CONTACT_NORMAL", "target":"target", "durationMs":100},
        {"atMs":25, "do":"contact", "sysName":"PSIONIC_CONTACT_NORMAL", "target":"target", "durationMs":30}
    ]})");
    QVERIFY(script);
    QVERIFY(m_set->playScenario(*script));
    m_set->step(60);
    for (const int i : {0, 1})
        QCOMPARE(run(i, QStringLiteral(R"lua(
            assert(seen == "VBACR", seen)
            assert(avatar.GetNecromancerBloodPool().value == 9)
            assert(avatar.GetVariableInfo("BloodPool").maxValue == 9)
        )lua")),
                 QString());
}

void TestEmuTogether::init() {
    m_set.reset();
    m_keep.clear();
}

void TestEmuTogether::constantsAreSharedOnlyInsideTheirRun() {
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(m_set != nullptr);
    auto& first = makeAddon("First");
    first.Form = {}; // no raw mainForm in this VM; a later addon will have one
    QVERIFY(m_set->add(first, {}).has_value());
    QCOMPARE(run(0, QStringLiteral(R"lua(
        assert(mainForm == nil and HasGlobalConst('mainForm'))
        assert(not pcall(GlobalConst, 'mainForm', 17))
        assert(HasGlobalConst('MANA_TYPE_NONE') and not HasGlobalConst('ZERO'))
        assert(not pcall(GlobalConst, 'MANA_TYPE_NONE', 4))
        GlobalConst('ZERO', 0)
        Global('privateNil', nil)
        assert(HasGlobalConst('privateNil') and not HasGlobalConst('privateNil\0suffix'))
        function PrivateFunction() end
    )lua")),
             QString());
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    auto& late = makeAddon("Late");
    late.directory = io::toPath(tmp.path());
    testsupport::writeScriptFile(late.directory / "init.lua",
                                 "assert(ZERO == 0 and HasGlobalConst('mainForm'))\n"
                                 "assert(apitype(mainForm) == 'FormSafe')\n"
                                 "GlobalConst('FROM_INIT', -1)");
    testsupport::declareScript(late, late.directory, "init.lua");
    const auto lateLoad = m_set->add(late, {});
    QVERIFY(lateLoad.has_value());
    QVERIFY(lateLoad->ok());
    m_set->seal();
    QCOMPARE(run(1, QStringLiteral(R"lua(
        assert(HasGlobalConst('ZERO') and ZERO == 0)
        assert(not pcall(GlobalConst, 'ZERO', 33))
        assert(not pcall(function() ZERO = 1 end))
        assert(not pcall(Global, 'ZERO', 5))
        assert(HasGlobalConst('privateNil') and not pcall(GlobalConst, 'privateNil', 1))
        assert(HasGlobalConst('PrivateFunction') and not pcall(GlobalConst, 'PrivateFunction', 1))
        assert(not pcall(GlobalConst, 'mainForm', 17))
        for _, bad in ipairs({0.5, 0/0, math.huge, 1e100, '7'}) do
            assert(not pcall(GlobalConst, 'INVALID', bad))
            assert(not HasGlobalConst('INVALID'))
        end
        GlobalConst('FROM_LATE', -13)
    )lua")),
             QString());
    QCOMPARE(run(0, QStringLiteral("assert(FROM_LATE == -13 and FROM_INIT == -1 and ZERO == 0)\n"
                                   "assert(HasGlobalConst('mainForm') and mainForm == nil)\n"
                                   "assert(not pcall(GlobalConst, 'mainForm', 17))")),
             QString());

    // Keep both runs alive: isolation must not depend on destruction order.
    const auto single = emu::AddonRuntime::create({});
    QVERIFY(single.has_value());
    QVERIFY((*single)->loadAddon(makeAddon("Solo")).ok());
    const QByteArray probe = "assert(not HasGlobalConst('FROM_LATE')); GlobalConst('ZERO', 99)";
    QVERIFY((*single)->vm().run(std::span<const char>(probe), "standalone"));
    QCOMPARE(run(1, QStringLiteral("assert(ZERO == 0)")), QString());
    build({"NewSet"});
    QCOMPARE(run(0, QStringLiteral("assert(not HasGlobalConst('ZERO'))")), QString());
}

// The headline: what one addon sends, another receives -- with its fields.
void TestEmuTogether::anEventCrossesToTheOtherAddon() {
    build({"Sender", "Listener"});
    QVERIFY(run(1, QStringLiteral(
                       "common.RegisterEventHandler(function(params)\n"
                       "  LogInfo('heard ' .. tostring(params.who) .. '/' .. tostring(params.n))\n"
                       "end, 'SCRIPT_TEST_PING')\n"))
                .isEmpty());
    QVERIFY(run(0, QStringLiteral(
                       "common.SendUserModsEvent('SCRIPT_TEST_PING', { who = 'Sender', n = 7 })\n"))
                .isEmpty());
    // Nothing yet: an event waits for the tick boundary, here as in the client.
    QCOMPARE(saidBy(1), QStringList());
    m_set->step(33);
    QCOMPARE(saidBy(1), QStringList({QStringLiteral("heard Sender/7")}));
}

void TestEmuTogether::aGeneratedRefinementReachesEveryListener() {
    const auto fixture = emu::WorldFixture::fromJson(R"({"group":[{"name":"Ally"}],
                                                          "mobs":[{"name":"Stranger"}]})");
    QVERIFY(fixture.has_value());
    m_set = emu::AddonSet::create(*fixture);
    QVERIFY(m_set != nullptr);
    QVERIFY(m_set->add(makeAddon("Claimant"), {}).has_value());
    QVERIFY(m_set->add(makeAddon("Meter"), {}).has_value());
    m_set->seal();
    QCOMPARE(run(0, QStringLiteral(R"(
        local event = 'EVENT_UNIT_DAMAGE_RECEIVED'
        local ally = group.GetMembers()[2].id
        common.EnablePersonalEvent(event, ally)
        common.RegisterEventHandler(function(p)
            common.DisablePersonalEvent(event, ally)
            group.KickMember(p.targetName)
            LogInfo('released')
        end, event .. '_UPDATE')
    )")),
             QString());
    QCOMPARE(run(1, QStringLiteral(R"(
        local event = 'EVENT_UNIT_DAMAGE_RECEIVED'
        local seq
        common.RegisterEventHandler(function(p) seq = p.sequenceId; LogInfo('hit') end, event)
        common.RegisterEventHandler(function(p)
            assert(p.sequenceId == seq and object.IsExist(p.targetId))
            LogInfo('update')
        end, event .. '_UPDATE')
        common.RegisterEventHandler(function() LogInfo('removed') end, 'EVENT_GROUP_MEMBER_REMOVED')
    )")),
             QString());
    const auto fight = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":3,"do":"damage","source":"Stranger","target":"Ally","amount":1,"revealSourceAfterMs":9}
    ]})");
    QVERIFY(fight.has_value());
    QVERIFY(m_set->playScenario(*fight));
    m_set->step(33);
    QVERIFY(member(0).handlerErrors().empty());
    QVERIFY(member(1).handlerErrors().empty());
    QCOMPARE(saidBy(0), QStringList({"released"}));
    QCOMPARE(saidBy(1), QStringList({"hit", "update", "removed"}));
}

// The negative control the headline needs: an addon that is not in the set
// hears nothing, and a set of one still delivers to itself (which is what an
// addon pinging itself to drain a queue depends on).
void TestEmuTogether::aloneNobodyElseHearsIt() {
    build({"Alone"});
    QVERIFY(run(0, QStringLiteral(
                       "common.RegisterEventHandler(function() LogInfo('self') end,\n"
                       "                            'SCRIPT_TEST_PING')\n"
                       "common.SendUserModsEvent('SCRIPT_TEST_PING', {})\n"))
                .isEmpty());
    m_set->step(33);
    QCOMPARE(saidBy(0), QStringList({QStringLiteral("self")}));

    // A second set, built separately, shares nothing with the first.
    const auto other = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(other->add(makeAddon("Outsider"), emu::RunOptions{}).has_value());
    other->seal();
    const QByteArray listen =
        QStringLiteral("common.RegisterEventHandler(function() LogInfo('leaked') end,\n"
                       "                            'SCRIPT_TEST_PING')\n")
            .toUtf8();
    QVERIFY(other->members().front().runtime->vm().run(std::span<const char>(listen), "t"));
    m_set->step(33);
    other->step(33);
    QStringList said;
    for (const emu::LogLine& line : other->members().front().runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Message)
            said << line.text;
    QCOMPARE(said, QStringList());
}

// Both hear it on the same tick whichever way round the set holds them. Without
// the held-until-the-boundary rule the addon that steps later in the set would
// hear it a tick sooner than the one that steps earlier.
void TestEmuTogether::bothHearItInTheSameTick() {
    build({"First", "Second"});
    for (const qsizetype at : {0, 1})
        QVERIFY(run(at, QStringLiteral("common.RegisterEventHandler(function()\n"
                                       "  LogInfo('tick ' .. tostring(common.GetLocalDateTimeMs()))\n"
                                       "end, 'SCRIPT_TEST_PING')\n"))
                    .isEmpty());
    // Sent by the one that steps LAST, so the other cannot have heard it early.
    QVERIFY(run(1, QStringLiteral("common.SendUserModsEvent('SCRIPT_TEST_PING', {})\n")).isEmpty());
    m_set->step(33);
    QCOMPARE(saidBy(0).size(), 1);
    QCOMPARE(saidBy(0), saidBy(1));
}

// A table belongs to the state that made it, so what crosses is a copy. The
// sender changing its own table afterwards must not change what was heard.
void TestEmuTogether::thePayloadIsACopyNotTheSameTable() {
    build({"Sender", "Listener"});
    QVERIFY(run(1, QStringLiteral("common.RegisterEventHandler(function(params)\n"
                                  "  assert(apitype(params.deep.value) == 'WString')\n"
                                  "  LogInfo(userMods.FromWString(params.deep.value))\n"
                                  "end, 'SCRIPT_TEST_PING')\n"))
                .isEmpty());
    QVERIFY(run(0, QStringLiteral("Global('shared', { deep = { value = userMods.ToWString('before') } })\n"
                                  "coroutine.wrap(function()\n"
                                  "  common.SendUserModsEvent('SCRIPT_TEST_PING', shared)\n"
                                  "end)()\n"
                                  "shared.deep.value = 'after'\n"))
                .isEmpty());
    m_set->step(33);
    QCOMPARE(saidBy(1), QStringList({QStringLiteral("before")}));
}

void TestEmuTogether::previewsUseTheSendersEncodingAndPreservePayloadBytes() {
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(m_set);
    m_set->enablePreviews();
    QVERIFY(m_set->add(makeAddon("Cyrillic"), {.luaMode = {.requested = io::LuaEncoding::Cp1251}}));
    QVERIFY(m_set->add(makeAddon("Unicode"), {.luaMode = {.requested = io::LuaEncoding::Utf8}}));
    m_set->seal();

    // Both send D0 B8 in the same tick. The key and value must remain identical
    // at both receivers, including the peer using a different encoding.
    const auto source = QStringLiteral(R"lua(
        local raw = string.char(208, 184)
        common.RegisterEventHandler(function(p)
            assert(p.nested[raw] == raw)
            LogInfo("received")
        end, "SCRIPT_TEST_PING")
        common.SendUserModsEvent("SCRIPT_TEST_PING", {nested = {[raw] = raw}})
    )lua");
    for (const int at : {0, 1})
        QCOMPARE(run(at, source), QString());
    m_set->step(33);
    for (const int at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({"received", "received"}));
    }

    QCOMPARE(m_set->crossings().size(), std::size_t{4});
    for (const auto& crossing : m_set->crossings()) {
        const auto text = crossing.from == u"Cyrillic" ? QStringLiteral("Рё") : QStringLiteral("и");
        QCOMPARE(crossing.latest, QStringLiteral(R"({"nested" = {"%1" = "%1"}})").arg(text));
    }
}

// The limits are the CLIENT's, listed on the card for common.SendEvent: no
// cycles, nothing but values it can copy. An addon that trips one is doing
// something the game would refuse too, so the run says so instead of carrying it.
void TestEmuTogether::aPayloadTheClientWouldRefuseDoesNotCross() {
    build({"Sender", "Listener"});
    QVERIFY(run(1, QStringLiteral("common.RegisterEventHandler(function() LogInfo('heard') end,\n"
                                  "                            'SCRIPT_TEST_PING')\n"))
                .isEmpty());
    QVERIFY(run(0, QStringLiteral("local loop = {}\n"
                                  "loop.self = loop\n"
                                  "common.SendUserModsEvent('SCRIPT_TEST_PING', loop)\n"
                                  "common.SendUserModsEvent('SCRIPT_TEST_PING',\n"
                                  "                         { fn = function() end })\n"))
                .isEmpty());
    m_set->step(33);
    QCOMPARE(saidBy(1), QStringList());
    QStringList refusals;
    for (const emu::LogLine& line : member(0).transcript())
        if (line.kind == emu::LogLine::Kind::StandIn)
            refusals << line.text;
    QCOMPARE(refusals.size(), 2);
    QVERIFY(refusals.at(0).contains(QStringLiteral("contains itself")));
    QVERIFY(refusals.at(1).contains(QStringLiteral("function")));
}

// One world, not two wound up the same way: what one addon does to it, the
// other sees.
void TestEmuTogether::anAuctionResponseAdvancesTheSharedWorldOnce() {
    build({"First", "Second"});
    const auto source = QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            assert(p.sysResult == 'ENUM_AuctionGetParamsResultMsgStatus_SUCCESS')
            assert(auction.GetProperties().searchPageSize > 0)
            LogInfo('properties')
            auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
        end, 'EVENT_AUCTION_PROPERTIES')
        common.RegisterEventHandler(function(p)
            assert(not auction.IsSearchInProgress() and p.totalPagesCount == 1)
            LogInfo('search')
        end, 'EVENT_AUCTION_SEARCH_RESULT')
        assert(auction.GetProperties() == nil)
    )lua");
    QCOMPARE(run(0, source), QString());
    QCOMPARE(run(1, source), QString());
    m_set->step(16);
    const QStringList firstStep{QStringLiteral("properties")};
    QCOMPARE(saidBy(0), firstStep);
    QCOMPARE(saidBy(1), firstStep);
    m_set->step(16);
    const QStringList secondStep{QStringLiteral("properties"), QStringLiteral("search")};
    QCOMPARE(saidBy(0), secondStep);
    QCOMPARE(saidBy(1), secondStep);
}

void TestEmuTogether::aReadyCheckRunsOnceForBothAddons() {
    build({"Answer", "Observer"});
    for (const int index : {0, 1})
        QCOMPARE(run(index, QStringLiteral(R"lua(
            for _, name in ipairs({"STARTED", "INFO_CHANGED", "ENDED"}) do
                common.RegisterEventHandler(function() LogInfo(name) end, "EVENT_READY_CHECK_" .. name)
            end
        )lua")),
                 QString());
    QCOMPARE(run(0, QStringLiteral(R"lua(
        common.RegisterEventHandler(function() group.ReportReadyCheck(true) end, "EVENT_READY_CHECK_STARTED")
    )lua")),
             QString());
    QCOMPARE(run(1, QStringLiteral("group.StartReadyCheck()")), QString());
    m_set->step(1000);
    for (const int index : {0, 1})
        QCOMPARE(saidBy(index),
                 QStringList({QStringLiteral("STARTED"), QStringLiteral("INFO_CHANGED"),
                              QStringLiteral("INFO_CHANGED"), QStringLiteral("INFO_CHANGED"),
                              QStringLiteral("ENDED")}));
}

void TestEmuTogether::moodCommandRunsOnceAcrossAddons() {
    build({"Player", "Observer"});
    QCOMPARE(run(0, QStringLiteral("avatar.ClearMood()")), QString());
    for (const int at : {0, 1})
        QCOMPARE(run(at, QStringLiteral(R"lua(
            common.RegisterEventHandler(function(p)
                assert(p.unitId == avatar.GetId())
                local mood = unit.GetMoodEmoteId(p.unitId)
                LogInfo(mood and avatar.GetEmoteInfo(mood).sysName or "none")
            end, "EVENT_UNIT_MOOD_CHANGED")
            common.RegisterEventHandler(function() LogInfo("unknown") end, "EVENT_UNKNOWN_SLASH_COMMAND")
        )lua")),
                 QString());
    QCOMPARE(run(1, QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            if unit.GetMoodEmoteId(p.unitId) then avatar.ClearMood() end
        end, "EVENT_UNIT_MOOD_CHANGED")
    )lua")),
             QString());
    for (const auto* command : {"/wave", "/привет", "/sit"})
        m_set->sendChatLine(QString::fromUtf8(command));
    QCOMPARE(saidBy(0), QStringList({QStringLiteral("Emote_Sit"), QStringLiteral("none")}));
    QCOMPARE(saidBy(1).size(), 2);
    QCOMPARE(run(0, QStringLiteral("assert(unit.GetMoodEmoteId(avatar.GetId()) == nil)")),
             QString());
}

void TestEmuTogether::mountSummonReachesBothAddons() {
    build({"Rider", "Watcher"});
    for (const qsizetype at : {0, 1}) {
        QVERIFY(!member(at).pressBind("ToggleStable"));
        QCOMPARE(run(at, QStringLiteral(R"lua(
            common.RegisterEventHandler(function()
                assert(mount.GetActive() == mount.GetExoMount())
                LogInfo("mounted")
            end, "EVENT_ACTIVE_MOUNT_CHANGED")
        )lua")),
                 QString());
    }
    QCOMPARE(run(0, QStringLiteral("mount.Ride(mount.GetMountSkins(mount.GetExoMount())[0])")),
             QString());
    m_set->step(1499);
    QVERIFY(saidBy(0).empty() && saidBy(1).empty());
    m_set->step(1);
    for (const qsizetype at : {0, 1})
        QCOMPARE(saidBy(at), QStringList{QStringLiteral("mounted")});
}

void TestEmuTogether::lootIsAwardedOnceAcrossAddons() {
    build({"Player", "Observer"});
    for (const int at : {0, 1})
        QCOMPARE(run(at, QStringLiteral(R"lua(
            Global("offer", nil)
            Global("dice", nil)
            common.RegisterEventHandler(function(p) offer = p end, "EVENT_LOOT_FOR_GREED_NEED")
            common.RegisterEventHandler(function(p)
                loot.SelectGreedNeedForLoot(p.rollId, CHOICE_GREED_NEED_PASS)
                LogInfo("choice")
            end, "EVENT_GREED_NEED_SELECTED")
            common.RegisterEventHandler(function(p)
                assert(p.rollId == offer.rollId and p.results[1] == nil)
                local result = p.results[0]
                assert(result.looterId == avatar.GetId() and result.roll >= 1 and result.roll <= 100)
                dice = result.roll
                result.roll = 0
                LogInfo("roll")
            end, "EVENT_GREED_NEED_ROLLS")
            common.RegisterEventHandler(function(p)
                assert(common.IsValuedObject(p.itemObject) and p.itemObject:GetId() == offer.itemId)
                assert(p.actionType == "ENUM_TakeItemActionType_Loot")
                LogInfo("item")
            end, "EVENT_AVATAR_ITEM_TAKEN")
            common.RegisterEventHandler(function(p)
                assert(loot.GetGreedNeedTimeRemainingMs(p.rollId) == 0)
                loot.SelectGreedNeedForLoot(p.rollId, CHOICE_GREED_NEED_NEED)
                LogInfo("done")
            end, "EVENT_DISTRIBUTION_FINISHED")
        )lua")),
                 QString());
    m_set->step(16);
    for (const int at : {0, 1})
        QCOMPARE(run(at, QStringLiteral(
                             "loot.SelectGreedNeedForLoot(offer.rollId, CHOICE_GREED_NEED_NEED)")),
                 QString());
    m_set->step(16);
    for (const int at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({QStringLiteral("choice"), QStringLiteral("roll"),
                                          QStringLiteral("item"), QStringLiteral("done")}));
    }
}

void TestEmuTogether::mailMoneyIsCommittedBeforeCallingEitherAddon() {
    build({"Postbox", "Watcher"});
    for (const qsizetype at : {0, 1}) {
        QVERIFY(!member(at).pressBind("ToggleTalents"));
        QVERIFY(!member(at).pressBind("Interact"));
        QCOMPARE(run(at, QStringLiteral(R"lua(
            common.RegisterEventHandler(function()
                local id = mailBox.GetMails()[0].mailId
                assert(avatar.GetMoney() == 1379250 and mailBox.GetMail(id).money == 0)
                mailBox.ExtractMailMoney(id)
                LogInfo("received")
            end, "EVENT_AVATAR_MONEY_CHANGED")
        )lua")),
                 QString());
    }
    QCOMPARE(run(0, QStringLiteral(R"lua(
        mailBox.Open()
        mailBox.RequestMails(0, 2)
        assert(avatar.GetMoney() == 1374250)
        mailBox.ExtractMailMoney(mailBox.GetMails()[0].mailId)
    )lua")),
             QString());
    QCOMPARE(run(1, QStringLiteral(R"lua(
        mailBox.ExtractMailMoney(mailBox.GetMails()[0].mailId)
        assert(avatar.GetMoney() == 1379250)
    )lua")),
             QString());
    for (const qsizetype at : {0, 1})
        QCOMPARE(saidBy(at), QStringList{QStringLiteral("received")});
}

void TestEmuTogether::exchangeNotificationsFinishBeforeReentrantActions() {
    build({"Trader", "Observer"});
    using enum emu::WorldHost::ExchangeConfirmation;
    auto& world = m_set->world();
    const auto balance = world.settings().money;
    for (const qsizetype at : {0, 1}) {
        QCOMPARE(run(at, QStringLiteral(R"lua(
            common.RegisterEventHandler(function()
                assert(interaction.HasExchange() and interaction.IsExchangeInInvitation())
                LogInfo("started")
            end, "EVENT_ITEMS_EXCHANGE_STARTED")
            common.RegisterEventHandler(function(p)
                local mine = interaction.GetExchangeInviter()
                if p.offerId == mine.playerId and mine.primaryConfirmed and mine.items[0] then
                    LogInfo("primary")
                    interaction.RemoveExchangeItem(0)
                end
            end, "EVENT_ITEMS_EXCHANGE_OFFER_PRIMARY_CONFIRMED_CHANGED")
            common.RegisterEventHandler(function(p)
                local mine = interaction.GetExchangeInviter()
                assert(p.offerId == avatar.GetId() and not mine.items[0] and not mine.primaryConfirmed)
                LogInfo("removed")
                interaction.RemoveExchangeItem(0)
            end, "EVENT_ITEMS_EXCHANGE_OFFER_ITEMS_CHANGED")
            common.RegisterEventHandler(function(p)
                if p.offerId ~= avatar.GetId() then
                    assert(interaction.GetExchangeInvited().finalConfirmed)
                    LogInfo("final")
                    interaction.CancelExchange()
                end
            end, "EVENT_ITEMS_EXCHANGE_OFFER_FINAL_CONFIRMED_CHANGED")
            common.RegisterEventHandler(function(p)
                assert(not interaction.HasExchange() and p.state == ItemsExchangeState_CANCELED)
                LogInfo("canceled")
                interaction.CancelExchange()
            end, "EVENT_ITEMS_EXCHANGE_FINISHED")
        )lua")),
                 QString());
    }
    QCOMPARE(run(0, QStringLiteral("interaction.InviteToExchange(userMods.ToWString('Лекарь'))")),
             QString());
    m_set->step(1);
    QVERIFY(world.exchange() && !world.exchange()->invited);
    const auto potion = world.exchange()->mine.items.at(0);
    QVERIFY(potion);
    world.confirmExchange(Primary);
    QVERIFY(world.exchange() && !world.exchange()->mine.items.at(0));
    world.confirmExchange(Primary);
    m_set->step(1);
    world.confirmExchange(Final);
    m_set->step(1);
    QVERIFY(!world.exchange());
    QCOMPARE(world.settings().money, balance);
    QCOMPARE(world.items().at(emu::ItemContainer::Inventory, 0), potion);
    for (const qsizetype at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({QStringLiteral("started"), QStringLiteral("primary"),
                                          QStringLiteral("removed"), QStringLiteral("final"),
                                          QStringLiteral("canceled")}));
    }
}

void TestEmuTogether::exchangeLosesThePartnerAfterNotifyingBothAddons() {
    build({"Trader", "Observer"});
    for (const qsizetype at : {0, 1})
        QCOMPARE(run(at, QStringLiteral(R"lua(
            common.RegisterEventHandler(function()
                assert(interaction.IsExchangeInInvitation())
                LogInfo("started")
                interaction.CancelExchange()
                group.KickMember(userMods.ToWString("Лекарь"))
            end, "EVENT_ITEMS_EXCHANGE_STARTED")
            common.RegisterEventHandler(function()
                LogInfo(interaction.IsExchangeInInvitation() and "invited" or "closed")
            end, "EVENT_ITEMS_EXCHANGE_STATE_CHANGED")
            common.RegisterEventHandler(function(p)
                assert(not interaction.HasExchange() and p.state == ItemsExchangeState_LOST)
                LogInfo("lost")
            end, "EVENT_ITEMS_EXCHANGE_FINISHED")
        )lua")),
                 QString());
    QCOMPARE(run(0, QStringLiteral("interaction.InviteToExchange(userMods.ToWString('Лекарь'))")),
             QString());
    QVERIFY(!m_set->world().exchange());
    m_set->step(1);
    for (const qsizetype at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({QStringLiteral("started"), QStringLiteral("invited"),
                                          QStringLiteral("closed"), QStringLiteral("lost")}));
    }
}

void TestEmuTogether::guildChangesReachBothAddons() {
    build({"Officer", "Watcher"});
    for (const qsizetype at : {0, 1}) {
        QVERIFY(!member(at).hasClientHud());
        QVERIFY(!member(at).pressBind("ToggleGuild"));
        QCOMPARE(run(at, QStringLiteral(R"lua(
            local id = guild.GetMember(userMods.ToWString("Тихомир"))
            common.RegisterEventHandler(function(p)
                assert(id == p.id and p.playerId == nil)
                local rank = guild.GetRank(id)
                LogInfo(userMods.FromWString(p.name) .. " " .. rank)
            end, "EVENT_GUILD_MEMBER_RANK_CHANGED", {id = id})
        )lua")),
                 QString());
    }
    QCOMPARE(run(0, QStringLiteral(
                        "guild.ChangeRank(guild.GetMember(userMods.ToWString('Тихомир')), 2)")),
             QString());
    for (const qsizetype at : {0, 1}) {
        QCOMPARE(saidBy(at), QStringList{QStringLiteral("Тихомир 2")});
        QVERIFY(member(at).handlerErrors().empty());
    }
}

void TestEmuTogether::oneWorldStandsBehindThemAll() {
    build({"Mover", "Watcher"});
    QVERIFY(run(0, QStringLiteral("LogInfo(userMods.FromWString(\n"
                                  "  cartographer.GetCurrentZoneInfo().zoneName))\n"))
                .isEmpty());
    m_set->world().setZone(QStringLiteral("Тестовая зона"), QString());
    QVERIFY(run(1, QStringLiteral("LogInfo(userMods.FromWString(\n"
                                  "  cartographer.GetCurrentZoneInfo().zoneName))\n"))
                .isEmpty());
    QCOMPARE(saidBy(1), QStringList({QString::fromUtf8("Тестовая зона")}));
    QCOMPARE_NE(saidBy(0).front(), saidBy(1).front());
}

// And the fight is one fight: a blow lands once, and both addons see that one
// blow. N directors over one world would deal every blow N times.
void TestEmuTogether::aFightIsPlayedOnceForEverybody() {
    build({"MeterA", "MeterB"});
    for (const qsizetype at : {0, 1})
        QVERIFY(run(at, QStringLiteral("Global('hits', 0)\n"
                                       "common.RegisterEventHandler(function() hits = hits + 1 end,\n"
                                       "                            'EVENT_OBJECT_HEALTH_CHANGED')\n"))
                    .isEmpty());
    const auto script = emu::CombatScript::fromJson(QByteArrayLiteral(
        R"({"name":"one blow","steps":[{"do":"damage","atMs":0,"target":"avatar","amount":5}]})"));
    QVERIFY(script.has_value());
    QVERIFY(m_set->playScenario(*script));
    m_set->step(33);
    m_set->step(33);
    for (const qsizetype at : {0, 1}) {
        QVERIFY(run(at, QStringLiteral("LogInfo(tostring(hits))\n")).isEmpty());
        QCOMPARE(saidBy(at).back(), QStringLiteral("1"));
    }
}

// The first listener can walk the new member's form during LOADED.
void TestEmuTogether::aPeerAddonHasAForm() {
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(m_set->add(makeAddon("Asker"), {}).has_value());
    QCOMPARE(run(0, QStringLiteral(R"lua(
        assert(common.GetAddonMainForm("UserAddon/Neighbour") == nil)
        common.RegisterEventHandler(function(p)
            if p.name ~= "UserAddon/Neighbour" then return end
            local f = common.GetAddonMainForm(p.name)
            assert(apitype(f) == "FormSafe" and common.IsWidget(f))
            assert(f:GetAddonName() == p.name and f:GetName() == "Neighbour")
            assert(not f:GetChildUnchecked("Missing"))
            assert(not pcall(f.GetChildChecked, f, "Missing"))
            assert(not f:GetChildUnchecked("Missing"))
            assert(not f.DestroyWidget and not f.Show)
            assert(not pcall(mainForm.Show, f, false))
            assert(not pcall(f.IsVisible, mainForm))
            Global("peer", f)
            LogInfo("loaded")
        end, "EVENT_ADDON_LOAD_STATE_CHANGED")
    )lua")),
             QString());
    QVERIFY(m_set->add(makeAddon("Neighbour"), {}).has_value());
    auto& headless = makeAddon("Headless");
    headless.Form.target = nullptr;
    QVERIFY(m_set->add(headless, {}).has_value());
    m_set->seal();
    QCOMPARE(saidBy(0), QStringList{QStringLiteral("loaded")});
    QCOMPARE(run(0, QStringLiteral(R"lua(
        assert(common.GetAddonMainForm("UserAddon/Neighbour") == peer)
        assert(common.GetAddonMainForm("Neighbour") == nil)
        assert(common.GetAddonMainForm("UserAddon/Headless") == false)
        assert(common.GetAddonMainForm("NoSuchAddon") == nil)
    )lua")),
             QString());
}

void TestEmuTogether::peerVisibilityUsesTheOwnersTree() {
    auto& panel = makeAddon("Panel");
    model::WidgetPanel parent, slot;
    parent.Name = "Parent";
    slot.Name = "Slot";
    parent.Children.push_back({.target = &slot, .href = {}});
    dynamic_cast<model::WidgetForm&>(*panel.Form.target)
        .Children.push_back({.target = &parent, .href = {}});
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(m_set->add(panel, {}).has_value());
    for (const auto* name : {"Observer", "Other"})
        QVERIFY(m_set->add(makeAddon(name), {}).has_value());
    m_set->seal();
    for (const qsizetype i : {1, 2}) {
        QCOMPARE(run(i, QStringLiteral(R"lua(
            local f = common.GetAddonMainForm("UserAddon/Panel")
            assert(not f:GetChildUnchecked("Slot"))
            assert(f:GetId() ~= mainForm:GetId())
            local s = f:GetChildChecked("Parent"):GetChildUnchecked("Slot")
            assert(s == f:GetChildChecked("Slot", true))
            Global("slot", s)
            Global("original", s:GetInstanceId())
            Global("originalNumber", s:GetId())
            assert(type(originalNumber) == "number" and originalNumber ~= f:GetId())
            assert(originalNumber ~= mainForm:GetId())
            s:SetOnShowNotification(true)
            s:SetOnShowNotification(true)
            s:SetOnShowNotification(false)
            common.RegisterEventHandler(function(p)
                assert(p.addonName == "UserAddon/Panel")
                assert(p.widget == s and p.widget:GetInstanceId() == original)
                assert(p.widget:GetId() == originalNumber)
                assert(s:IsVisible() and s:IsVisibleEx() == p.isShown)
                LogInfo(tostring(p.isShown))
            end, "EVENT_WIDGET_SHOW_CHANGED")
        )lua")),
                 QString());
    }
    QCOMPARE(run(0, QStringLiteral(R"lua(
        local p = mainForm:GetChildChecked("Parent")
        p:Show(false)
        p:Show(false)
    )lua")),
             QString());
    QVERIFY(saidBy(1).isEmpty());
    m_set->step(16);
    for (const qsizetype i : {1, 2})
        QCOMPARE(saidBy(i), QStringList{QStringLiteral("false")});
    QCOMPARE(run(1, QStringLiteral("slot:SetOnShowNotification(false)")), QString());
    QCOMPARE(run(0, QStringLiteral("mainForm:GetChildChecked('Parent'):Show(true)")), QString());
    m_set->step(16);
    QCOMPARE(saidBy(1).size(), 1);
    QCOMPARE(saidBy(2), QStringList({QStringLiteral("false"), QStringLiteral("true")}));
    QCOMPARE(run(0, QStringLiteral(R"lua(
        local p = mainForm:GetChildChecked("Parent")
        local old = p:GetChildChecked("Slot")
        local desc = old:GetWidgetDesc()
        old:Show(false)
        old:DestroyWidget()
        p:CreateChildByDesc(desc):Show(true)
    )lua")),
             QString());
    m_set->step(16);
    QCOMPARE(saidBy(2).size(), 2);
    QCOMPARE(run(2, QStringLiteral(R"lua(
        assert(not slot:IsValid() and not pcall(slot.IsVisible, slot))
        assert(not pcall(slot.GetId, slot))
        local fresh = common.GetAddonMainForm("UserAddon/Panel"):GetChildChecked("Slot", true)
        assert(fresh:IsValid() and fresh:GetInstanceId() ~= original)
        assert(fresh:GetId() ~= originalNumber)
    )lua")),
             QString());
}

void TestEmuTogether::peerIconChangesPaintTheOwnersWidget() {
    auto& panel = makeAddon("Panel");
    model::WidgetLayerSimpleTexture layer;
    model::WidgetPanel icon;
    icon.Name = "Icon";
    icon.BackLayer.target = &layer;
    dynamic_cast<model::WidgetForm&>(*panel.Form.target)
        .Children.push_back({.target = &icon, .href = {}});
    auto picture = std::make_unique<model::UITexture>();
    picture->realWidth = 37;
    picture->realHeight = 24;
    emu::RunOptions options;
    options.gameTexture = [texture = picture.get()](std::string_view) { return texture; };
    m_keep.push_back(std::move(picture));
    m_set = emu::AddonSet::create(emu::WorldFixture::builtin());
    QVERIFY(m_set->add(panel, {}).has_value());
    QVERIFY(m_set->add(makeAddon("Client"), options).has_value());
    m_set->seal();
    QCOMPARE(run(1, QStringLiteral(R"lua(
        local icon = common.GetAddonMainForm("UserAddon/Panel"):GetChildChecked("Icon")
        for _,id in pairs(avatar.GetSpellBook()) do
            if userMods.FromWString(spellLib.GetDescription(id).name) == "Рассечение" then
                icon:SetBackgroundTexture(spellLib.GetIcon(id))
            end
        end
    )lua")),
             QString());
    QCOMPARE(run(0, QStringLiteral(R"lua(
        local icon = mainForm:GetChildChecked("Icon")
        assert(common.GetTextureSize(icon:GetBackgroundTexture()).sizeX == 37)
    )lua")),
             QString());
}

void TestEmuTogether::lfgPublishesOneSearchBeforeProcessingRecursiveLeave() {
    build({"Finder", "Observer"});
    for (const qsizetype at : {0, 1}) {
        QCOMPARE(run(at, QStringLiteral(R"lua(
            local place = lfgLib.GetDestinations()[1]
            common.RegisterEventHandler(function(p)
                assert(p.destination == place and lfgLib.GetCurrentDestination() == place)
                assert(p.roles[1] == ENUM_LFGRole_Any)
                p.roles[1] = nil
                lfgLib.Leave()
                assert(lfgLib.GetCurrentDestination() == place)
                LogInfo("joined")
            end, "EVENT_LFG_JOIN")
            common.RegisterEventHandler(function()
                assert(not lfgLib.GetCurrentDestination())
                lfgLib.Leave()
                LogInfo("left")
            end, "EVENT_LFG_LEAVE")
            common.RegisterEventHandler(function(p)
                assert(not matchMaking.IsEventListValid())
                assert(not matchMaking.GetEventInfo(p.eventId).isAvatarJoined)
                LogInfo("removed")
            end, "EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED")
        )lua")),
                 QString());
    }
    auto& world = m_set->world();
    world.joinLfg(0, {emu::LfgRole::Any});
    QVERIFY(!world.queues().currentDestination());
    QVERIFY(world.leaveInstancedEventQueue(1));
    for (const qsizetype at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({QStringLiteral("joined"), QStringLiteral("left"),
                                          QStringLiteral("removed")}));
    }
}

void TestEmuTogether::workshopNotifiesBothAddonsAfterCommit() {
    emu::ensureEmuResources();
    QFile fixture(QStringLiteral(":/emu/world_workshop.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto workshop = emu::WorldFixture::fromJson(fixture.readAll());
    QVERIFY(workshop);
    m_set = emu::AddonSet::create(*workshop);
    for (const char* name : {"Artisan", "Observer"})
        QVERIFY(m_set->add(makeAddon(name), emu::RunOptions{}).has_value());
    m_set->seal();
    for (const qsizetype at : {0, 1}) {
        QCOMPARE(run(at, QStringLiteral(R"lua(
            local on = common.RegisterEventHandler
            local bag = ITEM_CONT_INVENTORY
            local function count(slot)
                return itemLib.GetStackInfo(containerLib.GetItem(bag, slot)).count
            end
            on(function(p)
                assert(p.skillId == avatar.GetActiveCraftingSkill() and p.tool)
                LogInfo(p.isInitial and "initial" or "again")
            end, "EVENT_DICE_CRAFT_PREPARED")
            on(function(p)
                assert(craft.DiceCraftGetPlacedItems()[p.slot] == p.itemId)
                LogInfo("slot" .. p.slot)
                if p.slot == 0 then craft.DiceCraftEmptySlot(0) end
            end, "EVENT_DICE_CRAFT_SLOT_CHANGED")
            on(function(p)
                assert(p.placed and avatar.GetAlchemyDrumInfo(p.slot).itemId)
                LogInfo("drum" .. p.slot)
            end, "EVENT_ALCHEMY_ITEM_PLACED")
            on(function()
                assert(not avatar.GetAlchemyInfo().active and not avatar.GetActiveCraftingSkill())
                LogInfo(count(2) .. "/" .. count(3) .. "/" .. count(4))
            end, "EVENT_INVENTORY_CHANGED")
            on(function(p) LogInfo(p.isSuccess and "collected" or "canceled") end,
               "EVENT_ALCHEMY_CANCELED")
        )lua")),
                 QString());
    }
    auto& world = m_set->world();
    world.openCraft();
    QCOMPARE(
        run(0, QStringLiteral(
                   "craft.DiceCraftPutItem(containerLib.GetItem(ITEM_CONT_INVENTORY, 2), 0, 1)")),
        QString());
    QVERIFY(world.craft().dicePlacedItems().empty());
    world.cancelDice();
    world.openAlchemy();
    QVERIFY(world.putAlchemyItem(0, world.inventoryItem(QStringLiteral("Item_Herb"))));
    QVERIFY(world.putAlchemyItem(1, world.inventoryItem(QStringLiteral("Item_Flask"))));
    world.reactAlchemy();
    world.turnAlchemy(1, 1);
    world.chooseAlchemyLine(0);
    QVERIFY(world.takeAlchemyResult());
    QVERIFY(!world.takeAlchemyResult());
    for (const qsizetype at : {0, 1}) {
        QVERIFY(member(at).handlerErrors().empty());
        QCOMPARE(saidBy(at), QStringList({QStringLiteral("initial"), QStringLiteral("slot0"),
                                          QStringLiteral("slot0"), QStringLiteral("drum0"),
                                          QStringLiteral("drum1"), QStringLiteral("1/2/10"),
                                          QStringLiteral("collected")}));
    }
}

void TestEmuTogether::yarAdvancesOnceAtEveryCaptureAndScore() {
    emu::ensureEmuResources();
    QFile fixture(QStringLiteral(":/emu/world_yar.json"));
    QFile timeline(QStringLiteral(":/emu/scenario_yar.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly) && timeline.open(QIODevice::ReadOnly));
    const auto world = emu::WorldFixture::fromJson(fixture.readAll());
    const auto script = emu::CombatScript::fromJson(timeline.readAll());
    QVERIFY(world && script);
    const auto listener = QStringLiteral(R"lua(
        local progress = matchMaking.GetEventProgressInfo
        local score = matchMaking.GetEventScore
        local first, second = progress().members[0], progress().members[1]
        assert(first.id == avatar.GetId() and second.id)
        assert(first.raceClass.sysClassName == "WARRIOR")
        assert(battleground.GetPlayerMark(first.id) == battleground.GetAvatarMark())
        assert(battleground.GetPlayerMark(second.id) == second.battlegroundMarkId)
        assert(first.battlegroundMarkId ~= second.battlegroundMarkId)
        local function log(event)
            LogInfo(event .. "/" .. progress().elapsedMs)
        end
        local on = common.RegisterEventHandler
        on(function(p)
            local point = battleground.GetCheckpointInfo(p.checkpointId)
            log(point.state .. "/" .. tostring(point.capturedTime))
        end, "EVENT_BATTLEGROUND_CHECKPOINT_STATE_CHANGED")
        on(function() log("points") end, "EVENT_BATTLEGROUND_CHECKPOINTS_CHANGED")
        on(function()
            local value = score()[0].teamAchievements[0]
            assert(value.sysName == "points" and value.description)
            log("score/" .. value.amount)
        end, "EVENT_MATCH_MAKING_PROGRESS_ACHIEVEMENTS_CHANGED")
        on(function() log("member") end, "EVENT_MATCH_MAKING_EVENT_PROGRESS_MEMBER_CHANGED")
        local last = -1000
        on(function()
            local now = progress().elapsedMs
            assert(now - last >= 1000)
            last = now
            log("members")
        end, "EVENT_MATCH_MAKING_PROGRESS_MEMBERS_ACHIEVEMENTS_CHANGED")
        on(function() log("duration") end, "EVENT_MATCH_MAKING_EVENT_PROGRESS_DURATION_CHANGED")
        on(function() log("complete") end, "EVENT_MATCH_MAKING_EVENT_PROGRESS_COMPLETED_CHANGED")
        on(function()
            local p = progress()
            assert(p.completed and p.durationMs == 60000 and p.elapsedMs == 60000)
            assert(p.winnerBattlegroundMarkId == first.battlegroundMarkId)
            assert(p.members[0].achievements[0].sysName == "damage")
            assert(p.members[0].achievements[0].value == 69600)
            assert(score()[0].teamAchievements[0].amount == 300)
            log("added")
        end, "EVENT_MATCH_MAKING_EVENT_PROGRESS_ADDED")
        on(function()
            local away = matchMaking.CanReturnToBattle()
            assert(progress().members[0].present ~= away)
            if away then matchMaking.ReturnToBattle() end
            assert(away == matchMaking.CanReturnToBattle())
            log(away and "away" or "back")
        end, "EVENT_MATCH_MAKING_BATTLE_STATE_CHANGED")
    )lua");
    QStringList reference;
    for (const int step : {60'000, 137}) {
        m_set = emu::AddonSet::create(*world);
        for (const auto* name : {"Observer", "Timer"})
            QVERIFY(m_set->add(makeAddon(name), {}).has_value());
        m_set->seal();
        for (const qsizetype i : {0, 1})
            QCOMPARE(run(i, listener), QString());
        m_set->step(2500);
        QCOMPARE(m_set->world().queues().progress().elapsedMs, 0);
        QVERIFY(m_set->playScenario(*script));
        QCOMPARE(run(0, QStringLiteral("matchMaking.AwayBattleEvent()")), QString());
        QVERIFY(m_set->world().queues().away());
        QCOMPARE(run(1, QStringLiteral("matchMaking.ReturnToBattle()")), QString());
        for (int time = 0; time < 60'000; time += step)
            m_set->step(std::min(step, 60'000 - time));
        m_set->step(5000);
        const auto& queues = m_set->world().queues();
        QCOMPARE(queues.progress().elapsedMs, 60'000);
        QCOMPARE(queues.teamScore(QStringLiteral("League")), 1500);
        QCOMPARE(queues.teamScore(QStringLiteral("Empire")), 1050);
        QVERIFY(member(0).handlerErrors().empty() && member(1).handlerErrors().empty());
        const auto events = saidBy(0);
        QCOMPARE(events, saidBy(1));
        QVERIFY(events.contains(
            QStringLiteral("ENUM_RecapturablePlayerSpawnPlaceState_AssaultFrozen/6000/5000")));
        QVERIFY(events.contains(
            QStringLiteral("ENUM_RecapturablePlayerSpawnPlaceState_Captured/nil/15000")));
        QCOMPARE(events.count(QStringLiteral("added/60000")), 1);
        QCOMPARE(events.count(QStringLiteral("complete/60000")), 1);
        QCOMPARE(events.count(QStringLiteral("duration/60000")), 1);
        QVERIFY(events.contains(QStringLiteral("members/1500")));
        QVERIFY(events.contains(QStringLiteral("points/1000")));
        QVERIFY(events.contains(QStringLiteral("score/300/60000")));
        if (reference.isEmpty())
            reference = events;
        else
            QCOMPARE(events, reference);
    }
}

} // namespace

QTEST_MAIN(TestEmuTogether)
#include "test_emu_together.moc"
