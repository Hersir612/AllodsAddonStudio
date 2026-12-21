// A written fight: the scenario format, and what it does to the world.
//
// The corpus is not here -- these run against a hand-made fixture, so the case
// names are the specification of what a scenario means.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/combat_script.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/personal_events.h"
#include "emu/world_fixture.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::CombatScript;
using emu::WorldFixture;
using testsupport::logOf;

namespace {

class TestEmuCombat : public QObject {
    Q_OBJECT

private slots:
    void init();
    void battleInputIsBoundedAndLegacyNamesStillScore();

    void aScenarioIsRefusedRatherThanHalfUnderstood();
    void aRepeatClauseIsExpandedIntoTheStepsItStandsFor();
    void aTimeNoFightCouldReachIsRefused();
    void amountsTakeTurnsAcrossRepeats();
    void aHitMovesTheWorldBeforeItAnnouncesIt();
    void aHealingEventCarriesItsOwnFieldNames();
    void aDeviceHitCanRevealItsSourceWithoutDealingDamageTwice();
    void aMastersPersonalClaimIncludesPetsButTheHandlerFilterDoesNot();
    void updatesRunOnTheFightTimeline();
    void chatEchoCarriesItsSenderAndRecipient();
    void raidTimingRequiresBoundedDelays();
    void raidPlacementCanPrecedeItsNotification();
    void leadershipNotificationsFinishBeforeDisband();
    void raidRequestsRecheckRightsAndOriginalSeats();
    void aLostRaidNotificationDoesNotUndoTheMove();
    void coarseStepsKeepDistinctDamageWindows();
    void anUpdateCannotClaimAnUnobservedHit();
    void aRefitInvalidatesTheOldDeviceAndItsPendingHits();
    void replacingAnOperatedDeviceDoesNotOperateItsSuccessor();
    void buffsAgeOnlyBetweenTheirCombatInstants();
    void overhealingDoesNotAnnounceAHealthChange();
    void manaChangesAndManaReceivedUseSeparatePersonalClaims();
    void removingOneHandlerPreservesTheOtherFiltersAndManualClaims();
    void numericalFiltersAndClaimLimitsArePerEvent();
    void losingTheActivePetAnnouncesOnlyTheOwnersRosterKind();
    void followerSpawnsNotifyOnlyOnAnActivePetChange();
    void suppressedHitsAreReportedPerIdentity();
    void aLethalHitSaysSoAndKillsOnce();
    void buffsGoOnAndComeOffWithTheirIds();
    void aBuffPutOnAgainChangesRatherThanDoubles();
    void aCastTellsTheMobBarAndTheAvatarBarApart();
    void castEventsFollowTheWorldClock();
    void aFightNamesItsOpponentIntoCombat();
    void theFightAdvancesOnlyWithTheClock();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source,
                                                      const WorldFixture& fixture) {
        return testsupport::startAddon(*m_addon, {.world = fixture}, source, m_error);
    }

    // An avatar, a healer beside it and a boss to fight.
    [[nodiscard]] static WorldFixture arena() {
        const auto parsed = WorldFixture::fromJson(R"({
            "avatar": { "name": "Боец", "health": 5000, "maxHealth": 10000 },
            "group": [ { "name": "Лекарь", "health": 4000, "maxHealth": 4000 } ],
            "mobs": [ { "name": "Босс", "health": 90000, "maxHealth": 100000 } ]
        })");
        Q_ASSERT(parsed.has_value());
        return *parsed;
    }
};

void TestEmuCombat::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "CombatAddon";
    m_addon->Form.target = m_form.get();
}

void TestEmuCombat::aScenarioIsRefusedRatherThanHalfUnderstood() {
    // A file with a verb nobody implements is a DIFFERENT fight wearing the
    // same name; running the rest of it would be the worst possible answer.
    const auto broken = CombatScript::fromJson(R"({
        "steps": [ { "atMs": 0, "do": "teleport", "target": "avatar" } ]
    })");
    QVERIFY(!broken.has_value());
    QVERIFY2(broken.error().contains(QStringLiteral("teleport")), qPrintable(broken.error()));

    const auto notAnObject = CombatScript::fromJson("[]");
    QVERIFY(!notAnObject.has_value());
    for (const QByteArray& level : {QByteArray("1.5"), QByteArray("\"1\""), QByteArray("1e30")})
        QVERIFY(!CombatScript::fromJson("{\"steps\":[{\"do\":\"heal\",\"healthLevel\":" + level +
                                        "}]}"));
    for (const QByteArray& delay :
         {QByteArray("0"), QByteArray("2501"), QByteArray("1.5"), QByteArray("\"50\"")})
        QVERIFY(!CombatScript::fromJson("{\"steps\":[{\"do\":\"damage\",\"source\":\"avatar\","
                                        "\"revealSourceAfterMs\":" +
                                        delay + "}]}"));
    QVERIFY(!CombatScript::fromJson(R"({"steps":[{"do":"damage","revealSourceAfterMs":1}]})"));
    QVERIFY(!CombatScript::fromJson(
        R"({"steps":[{"do":"cast","source":"avatar","revealSourceAfterMs":1}]})"));
    const auto longest = CombatScript::fromJson(
        R"({"steps":[{"do":"heal","source":"avatar","revealSourceAfterMs":2500}]})");
    QVERIFY(longest.has_value());
}

void TestEmuCombat::aRepeatClauseIsExpandedIntoTheStepsItStandsFor() {
    const auto script = CombatScript::fromJson(R"({
        "name": "Мельница",
        "steps": [
            { "atMs": 1000, "do": "damage", "source": "avatar", "target": "Босс",
              "amount": 100, "repeat": { "everyMs": 500, "times": 4 } }
        ]
    })");
    QVERIFY2(script.has_value(), script ? "" : qPrintable(script.error()));
    QCOMPARE(script->steps.size(), std::size_t{4});
    QCOMPARE(script->steps.front().atMs, 1000);
    QCOMPARE(script->steps.back().atMs, 2500);
    QCOMPARE(script->durationMs(), 2500);
}

// A scenario is a file somebody wrote, so every number in it is untrusted. The
// two extremes of int64 in `atMs` and `everyMs` make `atMs + i * everyMs`
// signed overflow -- undefined, not merely surprising -- so both are bounded by
// a day, which no fight in the game comes near. An enormous `amount` is clamped
// rather than refused: "hit for more than any pool can hold" has a sane reading
// and a wrong step count does not.
void TestEmuCombat::aTimeNoFightCouldReachIsRefused() {
    for (const char* const json : {
             R"({ "steps": [ { "atMs": 9223372036854775000, "do": "damage", "target": "avatar" } ] })",
             R"({ "steps": [ { "atMs": -5, "do": "damage", "target": "avatar" } ] })",
             R"({ "steps": [ { "atMs": 0, "do": "damage", "target": "avatar",
                               "repeat": { "everyMs": 9223372036854775000, "times": 3 } } ] })",
             R"({ "steps": [ { "atMs": 0, "do": "damage", "target": "avatar",
                               "repeat": { "everyMs": 1, "times": 4000000000 } } ] })"}) {
        const auto refused = CombatScript::fromJson(json);
        QVERIFY2(!refused.has_value(), json);
    }

    // And the clamp: a hit for more than an int can hold takes the pool to zero
    // rather than wrapping into a heal.
    const auto huge = CombatScript::fromJson(
        R"({ "steps": [ { "atMs": 0, "do": "damage", "target": "avatar",
                          "amount": 9223372036854775000 } ] })");
    QVERIFY2(huge.has_value(), huge ? "" : qPrintable(huge.error()));
    const auto runtime = start(QString(), arena());
    QVERIFY(runtime->playScenario(*huge));
    runtime->step(33);
    QCOMPARE(runtime->world()->avatar().health, 0);
}

void TestEmuCombat::amountsTakeTurnsAcrossRepeats() {
    // Spread without a random number generator: the file lists the numbers, and
    // the same file is the same fight twice.
    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "damage", "target": "Босс", "amount": [10, 20, 30],
              "repeat": { "everyMs": 100, "times": 5 } }
        ]
    })");
    QVERIFY(script.has_value());
    QList<qint64> seen;
    for (const emu::CombatStep& step : script->steps)
        seen << step.amountAt(0);
    QCOMPARE(seen, QList<qint64>({10, 20, 30, 10, 20}));
}

void TestEmuCombat::aHitMovesTheWorldBeforeItAnnouncesIt() {
    const auto runtime = start(
        QStringLiteral(
            "common.RegisterEventHandler(function(params)\n"
            "  local ability = userMods.FromWString(params.ability)\n"
            "  assert(params.damageSource == (ability == '' and ENUM_DamageSource_MAINATTACK or "
            "ENUM_DamageSource_SPELL))\n"
            "  LogInfo(userMods.FromWString(params.sourceName) .. ' -> ' ..\n"
            "          userMods.FromWString(params.targetName) .. ' ' ..\n"
            "          params.amount .. ' [' .. userMods.FromWString(params.ability) .. ']' ..\n"
            // Read back INSIDE the handler: the pool must already agree with the
            // number the event carries, or a bar and a floating number disagree.
            "          ' -> ' .. object.GetHealthInfo(params.targetId).value)\n"
            "end, 'EVENT_UNIT_DAMAGE_RECEIVED')\n"),
        arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [ { "atMs": 0, "do": "damage", "source": "Босс", "target": "avatar",
                     "amount": 1500, "ability": "Удар" },
                   { "atMs": 1, "do": "damage", "source": "Босс", "target": "avatar", "amount": 1 } ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Босс -> Боец 1500 [Удар] -> 3500"),
                                           QString::fromUtf8("Босс -> Боец 1 [] -> 3499")}));
}

void TestEmuCombat::aHealingEventCarriesItsOwnFieldNames() {
    // Healing shares the identity fields with damage but reports applied and wasted healing.
    const auto runtime = start(
        QStringLiteral(
            "common.RegisterEventHandler(function(params)\n"
            "  assert(params.healerId == nil and params.unitId == nil and params.sequenceId == "
            "nil)\n"
            "  assert(params.healthLevel == 4 and params.resisted + params.runeResisted == 0)\n"
            "  assert(params.absorbed == 0 and params.lethality == 0 and params.isFall == false)\n"
            "  assert(params.isGlancing == false and params.isLifeSteal == false)\n"
            "  LogInfo(userMods.FromWString(object.GetName(params.sourceId)) .. ' heals ' ..\n"
            "          userMods.FromWString(object.GetName(params.targetId)) .. ' ' ..\n"
            "          params.heal .. ' over ' .. params.overload)\n"
            "end, 'EVENT_UNIT_HEAL_RECEIVED')\n"),
        arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // 5000 of 10000, healed for 8000: 5000 applied, 3000 wasted.
    const auto script = CombatScript::fromJson(R"({
        "steps": [ { "atMs": 0, "do": "heal", "source": "Лекарь", "target": "avatar",
                     "amount": 8000, "healthLevel": 4 } ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    QCOMPARE(logOf(*runtime),
             QStringList({QString::fromUtf8("Лекарь heals Боец 5000 over 3000")}));
}

void TestEmuCombat::aDeviceHitCanRevealItsSourceWithoutDealingDamageTwice() {
    const auto fixture = WorldFixture::fromJson(R"({"hangar":{"ships":[{"active":true,
        "devices":[{"name":"Gun","maxHealth":100,"health":100}]}]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local gun = transport.GetDevices(hangar.GetActiveShip())[1]
        local seq
        common.RegisterEventHandler(function(p)
            LogInfo('health ' .. p.healthDelta .. '/' .. p.healthPercentsDelta)
        end, 'EVENT_OBJECT_HEALTH_CHANGED', {id = gun})
        common.RegisterEventHandler(function(p)
            assert(p.targetId == gun and p.sourceId == nil and p.sequenceId > 0)
            seq = p.sequenceId
            LogInfo('damage ' .. p.amount)
        end, 'EVENT_DEVICE_DAMAGE_RECEIVED', {targetId = gun})
        common.RegisterEventHandler(function(p)
            assert(p.isFinalEvent and p.sequenceId == seq and p.sourceId == avatar.GetId())
            assert(p.amount == nil and object.GetHealthInfo(gun).value == 77)
            LogInfo('update')
        end, 'EVENT_DEVICE_DAMAGE_RECEIVED_UPDATE', {targetId = gun}, false)
        common.RegisterEventHandler(function(p) LogInfo('sum ' .. p.amount) end,
                                    'EVENT_DAMAGE_RECEIVED_SIMPLE', {objectId = gun})
        common.RegisterEventHandler(function(p)
            assert(p.targetId == gun and p.sequenceId == nil and type(p.healthLevel) == 'number')
            assert(p.resisted + p.runeResisted + p.absorbed == 0 and not p.isFall)
            LogInfo('repair ' .. p.heal .. '/' .. p.overload)
        end, 'EVENT_DEVICE_HEAL_RECEIVED', {targetId = gun})
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"damage","source":"avatar","target":"device:Gun","amount":23,"revealSourceAfterMs":50},
        {"atMs":110,"do":"heal","source":"avatar","target":"device:Gun","amount":30}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(20);
    QCOMPARE(logOf(*runtime), QStringList({"damage 23", "health -23/-23"}));
    runtime->step(30);
    runtime->step(50);
    runtime->step(10);
    QCOMPARE(logOf(*runtime), QStringList({"damage 23", "health -23/-23", "update", "sum 23",
                                           "repair 23/7", "health 23/23"}));
}

void TestEmuCombat::aMastersPersonalClaimIncludesPetsButTheHandlerFilterDoesNot() {
    const auto fixture =
        WorldFixture::fromJson(R"({"group":[{"name":"Ally","followers":[{"name":"Pet"}]}],
        "mobs":[{"name":"Boss","health":1000}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local ally = group.GetMembers()[2].id
        local seq
        common.RegisterEventHandler(function() LogInfo('wrong source') end,
                                    'EVENT_UNIT_DAMAGE_RECEIVED', {sourceId=ally})
        common.RegisterEventHandler(function(p)
            if p.sequenceId then
                assert(p.sourceHasMaster and p.sourceId == nil and p.sourceMasterId == nil)
                seq = p.sequenceId
                LogInfo('withheld')
                return
            end
            assert(p.sourceHasMaster and p.sourceMasterId == ally and p.sourceId ~= ally)
            LogInfo(userMods.FromWString(p.sourceMasterName))
        end, 'EVENT_UNIT_DAMAGE_RECEIVED')
        common.RegisterEventHandler(function(p)
            assert(p.sequenceId == seq and p.sourceHasMaster and p.sourceMasterId == ally)
            assert(not object.IsExist(p.sourceId) and userMods.FromWString(p.sourceName) == 'Pet')
            LogInfo('revealed')
        end, 'EVENT_UNIT_DAMAGE_RECEIVED_UPDATE')
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"damage","source":"Pet","target":"Boss","amount":3},
        {"atMs":10,"do":"damage","source":"Pet","target":"Boss","amount":3,"revealSourceAfterMs":50},
        {"atMs":20,"do":"despawn","target":"Pet"}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(60);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"Ally", "withheld", "revealed"}));
}

void TestEmuCombat::updatesRunOnTheFightTimeline() {
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"atMs":90,"do":"damage","source":"avatar","target":"Босс","amount":5,"revealSourceAfterMs":50},
        {"atMs":155,"do":"despawn","target":"Босс"}]})");
    QVERIFY(script.has_value());
    for (const int stride : {10, 100}) {
        const auto runtime = start(QStringLiteral(R"(
            local boss = avatar.GetUnitList()[2]
            common.RegisterEventHandler(function(p)
                common.DelayedCall(60, function() end)
                assert(common.GetDelayedCalls()[1].executeTimestamp == 150)
                LogInfo('hit ' .. common.GetAbsTimeMs())
            end, 'EVENT_UNIT_DAMAGE_RECEIVED', {targetId=boss})
            common.RegisterEventHandler(function(p)
                assert(object.IsExist(p.targetId))
                LogInfo('update ' .. common.GetAbsTimeMs())
            end, 'EVENT_UNIT_DAMAGE_RECEIVED_UPDATE', {targetId=boss}, false)
        )"),
                                   arena());
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(runtime->playScenario(*script));
        for (int atMs = 0; atMs < 100; atMs += stride)
            runtime->step(stride);
        QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"hit 90"}));
        for (int atMs = 100; atMs < 200; atMs += stride)
            runtime->step(stride);
        QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"hit 90", "update 140"}));
    }
}

void TestEmuCombat::chatEchoCarriesItsSenderAndRecipient() {
    const auto run = start(QStringLiteral(R"lua(
        Global("received", 0)
        common.RegisterEventHandler(function(p)
            received = received + 1
            assert(p.senderId == avatar.GetId() and p.senderUniqueId)
            assert(userMods.FromWString(p.sender) == "Боец")
            assert(p.isAlive and p.isEcho and p.chatType == CHAT_TYPE_WHISPER)
            assert(userMods.FromWString(p.recipient) == "Лекарь")
            assert(userMods.FromWString(p.msg) == "Привет" and p.spamWeight == 0)
        end, "EVENT_CHAT_MESSAGE")
    )lua"),
                           arena());
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto scenario = CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"chat-message","source":"avatar","text":"Привет",
         "chatType":"CHAT_TYPE_WHISPER","isEcho":true,"recipient":"Лекарь"}
    ]})");
    QVERIFY(scenario && run->playScenario(*scenario));
    run->step(9);
    QVERIFY(!run->evaluate(QStringLiteral("assert(received == 0)")));
    run->step(1);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral("assert(received == 1)")));
}

void TestEmuCombat::raidTimingRequiresBoundedDelays() {
    for (const auto* timing :
         {"null", "[]", R"({"applyDelayMs":-1})", R"({"applyDelayMs":"100"})",
          R"({"notifyDelayMs":1.2})", R"({"notifyDelayMs":86400001})", R"({"dropNotification":1})"})
        QVERIFY(!WorldFixture::fromJson(QByteArray("{\"raidTiming\":") + timing + "}"));
    QVERIFY(!CombatScript::fromJson(R"({"steps":[{"do":"raid-leader"}]})"));
    QVERIFY(!CombatScript::fromJson(R"({"steps":[{"do":"raid-leader","target":1}]})"));
}

void TestEmuCombat::raidPlacementCanPrecedeItsNotification() {
    const auto fixture = WorldFixture::fromJson(R"({
        "raidLeader":"Scout","raid":[[{"name":"Scout"}],[{"name":"Mage"}]],
        "raidTiming":{"applyDelayMs":40,"notifyDelayMs":50}
    })");
    const auto scenario = CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"raid-leader","target":"avatar"},
        {"atMs":10,"do":"raid-leader","target":"avatar"}
    ]})");
    QVERIFY(fixture && scenario);
    for (const int stride : {1, 120}) {
        const auto run = start(QStringLiteral(R"lua(
            local rows = raid.GetMembers()
            local scout, mage = rows[1][2].uniqueId, rows[2][1].uniqueId
            assert(not raid.CanInvite())
            raid.SwapMembers(scout, mage)
            common.RegisterEventHandler(function()
                assert(raid.CanInvite())
                LogInfo('lead ' .. common.GetAbsTimeMs())
                raid.InviteByName(userMods.ToWString("Guest"))
                raid.SwapMembers(scout, mage)
                raid.SwapMembers(scout, mage)
            end, 'EVENT_RAID_LEADER_CHANGED')
            common.RegisterEventHandler(function()
                local first = raid.GetMembers()[1][2]
                LogInfo(userMods.FromWString(first.name) .. ' ' .. common.GetAbsTimeMs())
            end, 'EVENT_RAID_CHANGED')
        )lua"),
                               *fixture);
        QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(run->playScenario(*scenario));
        for (int time = stride; time <= 120; time += stride) {
            run->step(stride);
            if (time == 49 || time == 50) {
                QCOMPARE(run->world()->roster().raidGroup(0).at(0)->unit.name,
                         time == 49 ? QStringLiteral("Scout") : QStringLiteral("Mage"));
                QCOMPARE(testsupport::saidByTheAddon(*run).size(), 2);
            }
        }
        QVERIFY(run->handlerErrors().empty());
        QCOMPARE(testsupport::saidByTheAddon(*run),
                 QStringList({"lead 10", "Scout 10", "Mage 100"}));
        QCOMPARE(run->world()->invitesSent(emu::WorldHost::Party::Raid),
                 QStringList{QStringLiteral("Guest")});
        // The player can explicitly retry while Guest still hasn't joined.
        QVERIFY(!run->evaluate(QStringLiteral("raid.InviteByName(userMods.ToWString('Guest'))")));
        QCOMPARE(run->world()->invitesSent(emu::WorldHost::Party::Raid),
                 QStringList({"Guest", "Guest"}));
    }
}

void TestEmuCombat::leadershipNotificationsFinishBeforeDisband() {
    const auto fixture = WorldFixture::fromJson(R"({
        "raidLeader":"Scout","raid":[[{"name":"Scout"}],[]]
    })");
    const auto scenario = CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"raid-leader","target":"avatar"}
    ]})");
    QVERIFY(fixture && scenario);
    const auto run = start(QStringLiteral(R"lua(
        local scout = raid.GetMembers()[1][2].uniqueId
        common.RegisterEventHandler(function(p)
            assert(raid.IsLeader())
            LogInfo('member')
            if p.uniqueId == scout then
                raid.Disband()
                raid.ChangeLeader(scout)
            end
        end, 'EVENT_RAID_MEMBER_CHANGED')
        common.RegisterEventHandler(function()
            assert(raid.IsLeader())
            LogInfo('leader')
        end, 'EVENT_RAID_LEADER_CHANGED')
        common.RegisterEventHandler(function()
            LogInfo(raid.IsExist() and 'raid' or 'empty')
        end, 'EVENT_RAID_CHANGED')
        common.RegisterEventHandler(function()
            LogInfo('gone')
        end, 'EVENT_RAID_DISAPPEARED')
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->playScenario(*scenario));
    run->step(10);
    QVERIFY(run->handlerErrors().empty());
    QCOMPARE(testsupport::saidByTheAddon(*run),
             QStringList({"member", "member", "leader", "raid", "gone", "empty"}));
}

void TestEmuCombat::raidRequestsRecheckRightsAndOriginalSeats() {
    const auto fixture = WorldFixture::fromJson(R"({
        "raid":[[{"name":"A"},{"name":"B"}],[{"name":"C"}],[]],
        "raidTiming":{"applyDelayMs":50}
    })");
    QVERIFY(fixture);
    const auto submit = QStringLiteral(R"lua(
        local rows = raid.GetMembers()
        local a, b, c = rows[1][2].uniqueId, rows[1][3].uniqueId, rows[2][1].uniqueId
        raid.SwapMembers(a, b)
        raid.SwapMembers(b, c)
        raid.MoveMemberToGroup(b, 2)
    )lua");
    for (const auto* step : {R"({"atMs":20,"do":"despawn","target":"A"})",
                             R"({"atMs":20,"do":"despawn","target":"B"})",
                             R"({"atMs":20,"do":"raid-leader","target":"A"})"}) {
        const auto scenario = CombatScript::fromJson(QByteArray("{\"steps\":[") + step + "]}");
        QVERIFY(scenario);
        const auto run = start(submit, *fixture);
        QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(run->playScenario(*scenario));
        run->step(80);
        QVERIFY(run->handlerErrors().empty());
        QVERIFY(!run->evaluate(QStringLiteral(R"lua(
            local rows = raid.GetMembers()
            assert(#rows[2] == 1 and userMods.FromWString(rows[2][1].name) == 'C')
            assert(#rows[3] == 0)
        )lua")));
    }
}

void TestEmuCombat::aLostRaidNotificationDoesNotUndoTheMove() {
    const auto fixture = WorldFixture::fromJson(R"({
        "raid":[[{"name":"A"}],[{"name":"B"}],[]],
        "raidTiming":{"applyDelayMs":25,"dropNotification":true}
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function() error('unexpected change') end, 'EVENT_RAID_CHANGED')
        local rows = raid.GetMembers()
        raid.IsolateMember(rows[1][2].uniqueId)
        raid.IsolateMember(rows[2][1].uniqueId)
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    run->step(1000);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local rows = raid.GetMembers()
        assert(#rows[1] == 1 and #rows[2] == 1 and #rows[3] == 1)
        assert(userMods.FromWString(rows[3][1].name) == 'A')
    )lua")));
}

void TestEmuCombat::coarseStepsKeepDistinctDamageWindows() {
    const auto runtime = start(QStringLiteral(R"(
        common.RegisterEventHandler(function(p)
            LogInfo(p.amount .. '@' .. common.GetAbsTimeMs())
        end, 'EVENT_DAMAGE_RECEIVED_SIMPLE')
    )"),
                               arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"damage","target":"avatar","amount":3},
        {"atMs":80,"do":"damage","target":"avatar","amount":4},
        {"atMs":130,"do":"damage","target":"avatar","amount":5}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(300);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"7@110", "5@230"}));
}

void TestEmuCombat::anUpdateCannotClaimAnUnobservedHit() {
    const auto fixture = WorldFixture::fromJson(R"({"mobs":[{"name":"A"},{"name":"B"}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local b = avatar.GetUnitList()[2]
        local update = 'EVENT_UNIT_DAMAGE_RECEIVED_UPDATE'
        assert(not pcall(common.EnablePersonalEvent, update, b))
        common.RegisterEventHandler(function() LogInfo('orphan') end, update, {targetId=b})
        common.DelayedCall(20, function() common.EnablePersonalEvent('EVENT_UNIT_DAMAGE_RECEIVED', b) end)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"damage","source":"A","target":"B","amount":1,"revealSourceAfterMs":50}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(20);
    runtime->step(30);
    QVERIFY(testsupport::saidByTheAddon(*runtime).isEmpty());
    QCOMPARE(runtime->world()->personalEvents().claimCount(), 1);
}

void TestEmuCombat::aRefitInvalidatesTheOldDeviceAndItsPendingHits() {
    const auto fixture = WorldFixture::fromJson(R"({"activeUsableDevice":0,"hangar":{
        "ships":[{"active":true,"devices":[{"name":"A","usable":"USDEV_CANNON"},{"name":"C"}]}],
        "devices":[{"name":"B"}],"replacing":{"shipDevice":0,"devices":[0]}}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local ship = hangar.GetActiveShip()
        local installed = transport.GetDevices(ship)
        local a, c, b = installed[1], installed[2]
        local cache = {[a]='old'}
        assert(avatar.GetActiveUsableDevice() == a)
        common.RegisterEventHandler(function() LogInfo('stale health') end,
            'EVENT_OBJECT_HEALTH_CHANGED', {id=a})
        common.RegisterEventHandler(function()
            hangar.RemoveDevice()
            hangar.ReplaceDevice(hangar.GetSlotDevices()[1])
        end, 'EVENT_DEVICE_DAMAGE_RECEIVED', {targetId=a})
        common.RegisterEventHandler(function(p)
            assert(p.targetId == a and object.GetHealthInfo(a).value == 75)
            LogInfo('live hit')
        end, 'EVENT_DEVICE_DAMAGE_RECEIVED', {targetId=a}, false)
        common.RegisterEventHandler(function()
            local remaining = transport.GetDevices(ship)
            assert(avatar.GetActiveUsableDevice() == nil)
            assert(not object.IsExist(a) and object.GetHealthInfo(a) == nil)
            if #remaining == 1 then
                assert(remaining[1] == c)
                LogInfo('unbolted')
                return
            end
            b = remaining[1]
            assert(a ~= b and cache[b] == nil and (a < b or b < a))
            assert(avatar.GetDeviceList()[1] == b and object.IsDevice(b) and not device.IsUsable(b))
            assert(device.GetTransport(a) == nil and device.GetTransport(b) == ship)
            avatar.RunUsableDeviceAction(0)
            LogInfo('refit')
        end, 'EVENT_TRANSPORT_DEVICES_CHANGED')
        common.RegisterEventHandler(function() LogInfo('phantom action') end,
                                    'EVENT_DEVICE_ACTIVE_ACTION_CHANGED')
        common.RegisterEventHandler(function() LogInfo('stale') end,
            'EVENT_DEVICE_DAMAGE_RECEIVED_UPDATE', {targetId=a}, false)
        common.RegisterEventHandler(function(p)
            assert(p.objectId == b and object.GetHealthInfo(b).value == 93)
            LogInfo('sum ' .. p.amount)
        end, 'EVENT_DAMAGE_RECEIVED_SIMPLE')
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"damage","source":"avatar","target":"device:A","amount":25,"revealSourceAfterMs":50},
        {"atMs":40,"do":"damage","source":"avatar","target":"device:B","amount":7}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(150);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(testsupport::saidByTheAddon(*runtime),
             QStringList({"live hit", "unbolted", "refit", "sum 7"}));
}

void TestEmuCombat::replacingAnOperatedDeviceDoesNotOperateItsSuccessor() {
    const auto fixture = WorldFixture::fromJson(R"({"activeUsableDevice":0,"hangar":{
        "ships":[{"active":true,"devices":[{"name":"Gun","usable":"USDEV_CANNON"}]}],
        "devices":[{"name":"Spare","usable":"USDEV_CANNON"}],"replacing":{"shipDevice":0,"devices":[0]}}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local old = avatar.GetActiveUsableDevice()
        assert(old and device.IsUsable(old))
        hangar.ReplaceDevice(hangar.GetSlotDevices()[1])
        local new = avatar.GetDeviceList()[1]
        assert(new ~= old and device.IsUsable(new) and not object.IsExist(old))
        assert(avatar.GetActiveUsableDevice() == nil)
        LogInfo('released gun')
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"released gun"}));
}

void TestEmuCombat::buffsAgeOnlyBetweenTheirCombatInstants() {
    const auto fight = CombatScript::fromJson(R"({"steps":[
        {"atMs":29,"do":"buff-add","target":"avatar","sysName":"Ring","durationMs":20},
        {"atMs":33,"do":"damage","source":"avatar","target":"avatar","amount":1,"revealSourceAfterMs":8},
        {"atMs":49,"do":"heal","target":"avatar","amount":1}]})");
    QVERIFY(fight.has_value());
    auto fixture = arena();
    fixture.avatar.buffs.push_back({.sysName = QStringLiteral("Other"),
                                    .removable = true,
                                    .durationMs = 80,
                                    .remainingMs = 80});
    for (const int stride : {1, 33, 66}) {
        const auto runtime = start(QStringLiteral(R"(
            local ring
            local other = object.GetBuffs(avatar.GetId())[1]
            local function report(name)
                local info = ring and object.GetBuffDynamicInfo(ring)
                LogInfo(name .. ':' .. (info and info.remainingMs or '-') .. '@' .. common.GetAbsTimeMs())
            end
            common.RegisterEventHandler(function(p) ring = p.buffId; report('added') end, 'EVENT_OBJECT_BUFF_ADDED')
            common.RegisterEventHandler(function() report('hit') end, 'EVENT_UNIT_DAMAGE_RECEIVED')
            common.RegisterEventHandler(function() report('update') end, 'EVENT_UNIT_DAMAGE_RECEIVED_UPDATE')
            common.RegisterEventHandler(function(p)
                if p.buffId == ring then
                    report('gone')
                    object.RemoveBuff(other)
                else
                    assert(p.buffId == other and object.GetBuffDynamicInfo(other).remainingMs == 31)
                    LogInfo('cancel@' .. common.GetAbsTimeMs())
                end
            end, 'EVENT_OBJECT_BUFF_REMOVED')
            common.RegisterEventHandler(function() report('heal') end, 'EVENT_UNIT_HEAL_RECEIVED')
        )"),
                                   fixture);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(runtime->playScenario(*fight));
        for (int at = 0; at < 66; at += stride)
            runtime->step(stride);
        QVERIFY(runtime->handlerErrors().empty());
        QCOMPARE(testsupport::saidByTheAddon(*runtime),
                 QStringList({"added:20@29", "hit:16@33", "update:8@41", "gone:0@49", "cancel@49",
                              "heal:-@49"}));
    }
}

void TestEmuCombat::overhealingDoesNotAnnounceAHealthChange() {
    const auto runtime = start(QStringLiteral(R"(
        common.RegisterEventHandler(function(p) LogInfo('heal ' .. p.heal .. '/' .. p.overload) end,
                                    'EVENT_UNIT_HEAL_RECEIVED')
        common.RegisterEventHandler(function(p) LogInfo('hp ' .. p.healthDelta) end,
                                    'EVENT_OBJECT_HEALTH_CHANGED', {id=avatar.GetId()})
    )"),
                               arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto fight = CombatScript::fromJson(R"({"steps":[
        {"do":"heal","target":"avatar","amount":7000},{"do":"heal","target":"avatar","amount":12}
    ]})");
    QVERIFY(fight.has_value());
    QVERIFY(runtime->playScenario(*fight));
    runtime->step(1);
    QCOMPARE(testsupport::saidByTheAddon(*runtime),
             QStringList({"heal 5000/2000", "hp 5000", "heal 0/12"}));
}

void TestEmuCombat::manaChangesAndManaReceivedUseSeparatePersonalClaims() {
    const auto fixture = WorldFixture::fromJson(R"({"group":[{"name":"Mate","mana":50,"maxMana":100}],
        "mobs":[{"name":"Drain"}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local mate = group.GetMembers()[2].id
        local caster = avatar.GetUnitList()[2]
        common.RegisterEventHandler(function(p)
            assert(p.id == mate)
            if p.manaDelta == -20 then LogInfo('changed') end
        end, 'EVENT_OBJECT_MANA_CHANGED', {id = mate})
        common.RegisterEventHandler(function(p)
            assert(p.unitId == mate and p.addedMana == 10 and p.casterId == caster)
            LogInfo('received')
        end, 'EVENT_MANA_RECEIVED', {casterId = caster}, false)
        common.DelayedCall(2, function() common.EnablePersonalEvent('EVENT_MANA_RECEIVED', caster) end)
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto fight = CombatScript::fromJson(R"({"steps":[
        {"do":"mana","source":"Drain","target":"Mate","amount":-20},
        {"atMs":4,"do":"mana","source":"Drain","target":"Mate","amount":10}]})");
    QVERIFY(fight.has_value());
    QVERIFY(runtime->playScenario(*fight));
    runtime->step(2);
    runtime->step(2);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"changed", "received"}));
}

void TestEmuCombat::removingOneHandlerPreservesTheOtherFiltersAndManualClaims() {
    const auto fixture = WorldFixture::fromJson(R"({"hangar":{"ships":[{"active":true,
        "devices":[{"name":"A"},{"name":"B"}]}]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local e = 'EVENT_DEVICE_DAMAGE_RECEIVED'
        local ids = avatar.GetDeviceList()
        local a, b = ids[1], ids[2]
        local function fn(p) LogInfo('filtered ' .. userMods.FromWString(p.targetName)) end
        local f = {targetId=a}
        common.EnablePersonalEvent(e, a)
        common.RegisterEventHandler(fn, e, f, false)
        f.targetId = b
        common.RegisterEventHandler(fn, e, f)
        common.UnRegisterEventHandler(fn, e, {targetId=a}, false)
        common.UnRegisterEventHandler(fn, e, {targetId=b, amount=99})
        common.RegisterEventHandler(function(p) LogInfo(userMods.FromWString(p.targetName)) end, e)
        local other = function() end
        common.RegisterEventHandler(other, e, f)
        common.UnRegisterEventHandler(other, e, f, false)
        common.DisablePersonalEvent(e, b)
        local heal = 'EVENT_DEVICE_HEAL_RECEIVED'
        common.EnablePersonalEvent(heal, a)
        common.RegisterEventHandler(other, heal, {targetId=a}, false)
        common.UnRegisterEventHandler(other, heal, {targetId=a}, true)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(runtime->world()->personalEvents().claimCount(), 2);
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"damage","target":"device:A","amount":2},
        {"do":"damage","target":"device:B","amount":2}]})");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(1);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"A", "filtered B", "B"}));
    const QByteArray clear("common.UnRegisterEvent('EVENT_DEVICE_DAMAGE_RECEIVED')");
    QVERIFY(runtime->vm().run(std::span<const char>(clear), "clear"));
    QCOMPARE(runtime->world()->personalEvents().claimCount(), 1);
}

void TestEmuCombat::numericalFiltersAndClaimLimitsArePerEvent() {
    const auto runtime = start(QStringLiteral(R"lua(
        local handler = function() end
        local me, target = avatar.GetId(), group.GetMembers()[2].id
        local event = 'EVENT_UNIT_DAMAGE_RECEIVED'
        common.RegisterEventHandler(handler, event, {sourceId = me, targetId = target})
        for i = 1, 10 do
            common.EnablePersonalEvent(event, me)
        end
        common.RegisterEventHandler(handler, event, {sourceId = me, sourceMasterId = me, targetId = target})
        common.RegisterEventHandler(handler, 'EVENT_UNIT_HEAL_RECEIVED', {sourceId = me, targetId = target})
        for i = 1, 501 do
            common.RegisterEventHandler(handler, 'SCRIPT_LIMIT', {i = i}, false)
        end
        common.RegisterEventHandler(handler, 'SCRIPT_OTHER', {i = 1}, false)
    )lua"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(runtime->world()->personalEvents().claimCount(), 14);
    QCOMPARE(logOf(*runtime).filter(QStringLiteral("Too many personal")).size(), 3);
    QCOMPARE(logOf(*runtime).filter(QStringLiteral("Too many filtered")).size(), 1);
}

void TestEmuCombat::losingTheActivePetAnnouncesOnlyTheOwnersRosterKind() {
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"despawn","target":"Helper"},{"do":"despawn","target":"Last"},
        {"atMs":10,"do":"despawn","target":"First"}]})");
    QVERIFY(script.has_value());
    const QByteArray owner = R"({"name":"Owner","followers":[
        {"name":"Helper","pet":false},{"name":"First"},{"name":"Next"},{"name":"Last"}]})";
    for (const QString& kind : {QStringLiteral("party"), QStringLiteral("raid")}) {
        const auto fixture =
            WorldFixture::fromJson(kind == QStringLiteral("raid") ? "{\"raid\":[[" + owner + "]]}"
                                                                  : "{\"group\":[" + owner + "]}");
        QVERIFY(fixture.has_value());
        const auto runtime = start(QStringLiteral(R"(
            local owner = group.GetMembers()[2].id
            assert(userMods.FromWString(object.GetName(unit.GetActivePet(owner))) == 'First')
            local function note(kind)
                LogInfo(kind .. ':' .. userMods.FromWString(object.GetName(unit.GetActivePet(owner))))
            end
            common.RegisterEventHandler(function(p) assert(p.playerId == owner); note('party') end,
                                        'EVENT_PARTY_MEMBER_ACTIVE_PET_CHANGED')
        )"),
                                   *fixture);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(runtime->playScenario(*script));
        runtime->step(10);
        QCOMPARE(testsupport::saidByTheAddon(*runtime),
                 kind == QStringLiteral("party") ? QStringList{QStringLiteral("party:Next")}
                                                 : QStringList{});
    }
}

void TestEmuCombat::followerSpawnsNotifyOnlyOnAnActivePetChange() {
    const auto script = CombatScript::fromJson(R"({"steps":[
        {"do":"spawn","role":"follower","owner":"avatar","name":"Helper","pet":false},
        {"atMs":5,"do":"spawn","role":"follower","owner":"avatar","name":"First","pet":true},
        {"atMs":10,"do":"spawn","role":"follower","owner":"avatar","name":"Next","pet":true},
        {"atMs":15,"do":"despawn","target":"First"},
        {"atMs":20,"do":"despawn","target":"Next"},
        {"atMs":25,"do":"spawn","role":"follower","owner":"Лекарь","name":"Companion","pet":true}
    ]})");
    QVERIFY(script.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local me = avatar.GetId()
        local function name(owner)
            local pet = unit.GetActivePet(owner)
            return pet and userMods.FromWString(object.GetName(pet)) or 'none'
        end
        common.RegisterEventHandler(function()
            LogInfo('self:' .. name(me))
        end, 'EVENT_ACTIVE_PET_CHANGED')
        common.RegisterEventHandler(function(p)
            if p.playerId ~= me then LogInfo('member:' .. name(p.playerId)) end
        end, 'EVENT_PARTY_MEMBER_ACTIVE_PET_CHANGED')
    )lua"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->playScenario(*script));
    runtime->step(30);
    const QStringList expected{QStringLiteral("self:First"), QStringLiteral("self:Next"),
                               QStringLiteral("self:none"), QStringLiteral("member:Companion")};
    QCOMPARE(testsupport::saidByTheAddon(*runtime), expected);
}

void TestEmuCombat::suppressedHitsAreReportedPerIdentity() {
    const auto fixture = WorldFixture::fromJson(R"({"mobs":[{"name":"Twin"},{"name":"Twin"}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QString(), *fixture);
    auto& world = *runtime->world();
    const auto mobs = world.roster().withRole(emu::Role::Mob);
    for (const auto* mob : mobs) {
        world.damage(std::nullopt, mob->id, 1, QString());
        world.damage(std::nullopt, mob->id, 1, QString());
    }
    QCOMPARE(logOf(*runtime).filter(QStringLiteral("EVENT_UNIT_DAMAGE_RECEIVED for Twin")).size(),
             2);
}

void TestEmuCombat::aLethalHitSaysSoAndKillsOnce() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('damage lethal=' .. tostring(params.lethal))\n"
        "end, 'EVENT_UNIT_DAMAGE_RECEIVED')\n"
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('dead=' .. tostring(object.IsDead(params.unitId)) ..\n"
        "          ' exists=' .. tostring(object.IsExist(params.unitId)))\n"
        "end, 'EVENT_UNIT_DEAD_CHANGED')\n"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "damage", "source": "Босс", "target": "avatar", "amount": 4000 },
            { "atMs": 1, "do": "damage", "source": "Босс", "target": "avatar", "amount": 4000 },
            { "atMs": 2, "do": "damage", "source": "Босс", "target": "avatar", "amount": 4000 }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    // The second hit kills; the third finds a corpse at zero and neither
    // reports lethal again nor raises the death event twice.
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("damage lethal=nil"),
                                           QStringLiteral("damage lethal=true"),
                                           QStringLiteral("dead=true exists=true"),
                                           QStringLiteral("damage lethal=nil")}));
}

void TestEmuCombat::buffsGoOnAndComeOffWithTheirIds() {
    const auto runtime =
        start(QStringLiteral("common.RegisterEventHandler(function(params)\n"
                             "  local info = object.GetBuffInfo(params.buffId)\n"
                             "  assert(info.buffId == params.resourceId and "
                             "apitype(params.resourceId) == 'BuffId')\n"
                             "  LogInfo('+' .. params.sysName .. ' ' .. tostring(info ~= nil) ..\n"
                             "          ' n=' .. #object.GetBuffs(params.objectId))\n"
                             "end, 'EVENT_OBJECT_BUFF_ADDED')\n"
                             "common.RegisterEventHandler(function(params)\n"
                             // Still answerable while the event is being delivered: the client's
                             // own watchers ask about the buff they are being told is going.
                             "  LogInfo('-' .. params.sysName .. ' ' ..\n"
                             "          tostring(object.GetBuffInfo(params.buffId) ~= nil))\n"
                             "end, 'EVENT_OBJECT_BUFF_REMOVED')\n"),
              arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "buff-add", "target": "avatar", "sysName": "Enrage",
              "buffName": "Ярость", "durationMs": 8000 },
            { "atMs": 1, "do": "buff-remove", "target": "avatar", "sysName": "Enrage" }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("+Enrage true n=1"),
                                           QStringLiteral("-Enrage true")}));

    const QString probe = QStringLiteral(
        "LogInfo('left=' .. #object.GetBuffs(avatar.GetId()))\n");
    const QByteArray utf8 = probe.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "probe"));
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("left=0"));
}

// "Если обновляются параметры существующего, то приходит EVENT_OBJECT_BUFF_CHANGED":
// the same effect put on again is the buff already there with new numbers --
// how a stack grows -- and not a second icon beside the first. The event was
// declared and never sent; a stacking debuff drew as N copies instead.
void TestEmuCombat::aBuffPutOnAgainChangesRatherThanDoubles() {
    const auto runtime = start(QStringLiteral(
        "local function said(kind)\n"
        "  return function(params)\n"
        "    local info = object.GetBuffInfo(params.buffId)\n"
        "    LogInfo(kind .. params.sysName .. ' x' .. tostring(info and info.stackCount) ..\n"
        "            ' n=' .. #object.GetBuffs(params.objectId) ..\n"
        "            ' high=' .. tostring(params.interfacePriority == ENUM_UIBuffPriority_High))\n"
        "  end\n"
        "end\n"
        "common.RegisterEventHandler(said('+'), 'EVENT_OBJECT_BUFF_ADDED')\n"
        "common.RegisterEventHandler(said('~'), 'EVENT_OBJECT_BUFF_CHANGED')\n"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "buff-add", "target": "avatar", "sysName": "Enrage",
              "buffName": "Ярость", "durationMs": 8000, "interfacePriority": "High" },
            { "atMs": 1000, "do": "buff-add", "target": "avatar", "sysName": "Enrage",
              "buffName": "Ярость", "durationMs": 8000, "stackCount": 3,
              "interfacePriority": "High" },
            { "atMs": 1000, "do": "buff-add", "target": "avatar", "sysName": "Enrage",
              "buffName": "Ярость", "durationMs": 8000, "stackCount": 3,
              "interfacePriority": "High" },
            { "atMs": 1000, "do": "buff-add", "target": "Лекарь", "sysName": "Enrage",
              "durationMs": 8000 },
            { "atMs": 1100, "do": "buff-add", "target": "Лекарь", "sysName": "Enrage",
              "durationMs": 8000, "stackCount": 2 }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    // Past the last step and on through the countdown: the ring running down is
    // "естественное течение времени" and tells nobody.
    for (int frame = 0; frame < 90; ++frame)
        runtime->step(33);
    // Once for the new numbers, and not again for the same numbers put on a
    // second time. Joined, so a failure shows what was said.
    QCOMPARE(testsupport::saidByTheAddon(*runtime).join(QStringLiteral(" | ")),
             QStringLiteral("+Enrage x1 n=1 high=true | ~Enrage x3 n=1 high=true"));
    // The healer's copy changed too -- and nobody claimed the healer, so the
    // client would not send it: the run says it held the event back, which is
    // also the proof that the change was made at all.
    const auto heldBack = std::ranges::count_if(runtime->transcript(), [](const emu::LogLine& line) {
        return line.text.startsWith(QStringLiteral("EVENT_OBJECT_BUFF_CHANGED for ")) &&
               line.text.contains(QStringLiteral("not delivered"));
    });
    QCOMPARE(static_cast<int>(heldBack), 1);
}

void TestEmuCombat::aCastTellsTheMobBarAndTheAvatarBarApart() {
    const auto runtime = start(QStringLiteral(
        "local caster\n"
        "common.RegisterEventHandler(function(params)\n"
        "  caster = params.id\n"
        "  local cast = unit.GetMobActionProgress(caster)\n"
        "  assert(cast.duration == params.duration and cast.progress == 0)\n"
        "  LogInfo('mob ' .. userMods.FromWString(object.GetName(params.id)) .. ' ' ..\n"
        "          userMods.FromWString(params.name) .. ' ' .. params.duration)\n"
        "end, 'EVENT_MOB_ACTION_PROGRESS_START')\n"
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('me ' .. userMods.FromWString(params.name) .. ' ' .. params.duration)\n"
        "end, 'EVENT_ACTION_PROGRESS_START')\n"
        "common.DelayedCall(1000, function()\n"
        "  local cast = unit.GetMobActionProgress(caster)\n"
        "  assert(cast.duration == 3000 and cast.progress == 1000)\n"
        "  LogInfo('progress ' .. cast.progress)\n"
        "end)\n"
        "common.RegisterEventHandler(function(params)\n"
        "  assert(params.id == caster and unit.GetMobActionProgress(caster) == nil)\n"
        "  LogInfo('cast ended')\n"
        "end, 'EVENT_MOB_ACTION_PROGRESS_FINISH')\n"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "cast", "source": "Босс", "ability": "Огненный шар",
              "durationMs": 3000 },
            { "atMs": 1, "do": "cast", "source": "avatar", "ability": "Молния",
              "durationMs": 1500 }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("mob Босс Огненный шар 3000"),
                                           QString::fromUtf8("me Молния 1500")}));
    runtime->step(967);
    runtime->step(2000);
    QCOMPARE(logOf(*runtime).last(2),
             QStringList({QStringLiteral("progress 1000"), QStringLiteral("cast ended")}));
}

void TestEmuCombat::castEventsFollowTheWorldClock() {
    const auto world = WorldFixture::fromJson(R"({
        "mobs": [{"name": "Босс"}],
        "globalCooldownMs": 0, "globalCooldownRemainingMs": 0,
        "spells": [{"sysName": "Fire", "name": "Fireball", "prepareDurationMs": 100},
                   {"sysName": "Instant"}]
    })");
    QVERIFY(world);
    const auto fight = CombatScript::fromJson(R"({
        "steps": [
            {"atMs": 20, "do": "cast", "source": "Босс", "ability": "Fire", "durationMs": 300},
            {"atMs": 140, "do": "cast", "source": "avatar", "ability": "Study", "durationMs": 500},
            {"atMs": 150, "do": "death", "target": "avatar"},
            {"atMs": 170, "do": "despawn", "target": "Босс"}
        ]
    })");
    QVERIFY(fight);
    const auto script = QStringLiteral(R"lua(
        local spell = avatar.GetSpellBook()[1]
        local function log(event) LogInfo(event .. ' ' .. common.GetAbsTimeMs()) end
        common.RegisterEventHandler(function(p)
            local name = userMods.FromWString(p.name)
            assert(p.progress == 0 and p.launchWhenReady)
            assert(p.spellId == (name == 'Fireball' and spell or nil))
            if p.spellId then assert(p.isPrecast and p.isChannel == false)
            else assert(p.isPrecast == nil and p.isChannel == nil) end
            log(name)
        end, 'EVENT_ACTION_PROGRESS_START')
        common.RegisterEventHandler(function(p)
            assert(next(p) == nil)
            log('done')
        end, 'EVENT_ACTION_PROGRESS_FINISH')
        common.RegisterEventHandler(function(p)
            local action = unit.GetMobActionProgress(p.id)
            assert(p.spellId == spell and action.spellId == spell and action.duration == 300)
            assert(action.isPrecast and p.isPrecast and p.isChannel == false and action.isChannel == false)
            log('mob')
        end, 'EVENT_MOB_ACTION_PROGRESS_START')
        common.RegisterEventHandler(function(p)
            assert(unit.GetMobActionProgress(p.id) == nil)
            log('mob done')
        end, 'EVENT_MOB_ACTION_PROGRESS_FINISH')
        avatar.RunSpell(avatar.GetSpellBook()[2])
        avatar.StopCasting()
        avatar.RunSpell(spell)
        avatar.StopCasting()
        avatar.StopCasting()
        avatar.RunSpell(spell)
        avatar.RunSpell(spell)
    )lua");
    const QStringList expected{"Fireball 0", "done 0",    "Fireball 0", "mob 20",
                               "done 100",   "Study 140", "done 150",   "mob done 170"};
    for (const int step : {500, 10}) {
        const auto run = start(script, *world);
        QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
        QVERIFY(run->playScenario(*fight));
        for (int time = 0; time < 500; time += step)
            run->step(step);
        QVERIFY(run->handlerErrors().empty());
        QCOMPARE(testsupport::saidByTheAddon(*run), expected);
    }
}

// A raid boss is a Mob, and "combat" moved only the avatar and the training
// Targets -- so a boss mod, which arms on the boss's own combat-status event,
// watched the whole fight unarmed. The step names its opponent now: the boss
// enters the fight with its event, says so to object.IsInCombat, is not
// announced twice for a state restated, and leaves the fight with the step
// that ends it.
void TestEmuCombat::aFightNamesItsOpponentIntoCombat() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo(userMods.FromWString(object.GetName(params.objectId)) .. ' ' ..\n"
        "          tostring(params.inCombat) .. ' ' .. tostring(object.IsInCombat(params.objectId)))\n"
        "end, 'EVENT_OBJECT_COMBAT_STATUS_CHANGED')\n"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "combat", "state": true, "target": "Босс" },
            { "atMs": 1, "do": "combat", "state": true, "target": "Босс" },
            { "atMs": 2, "do": "combat", "state": false, "target": "Босс" }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));
    runtime->step(33);
    const QStringList boss = logOf(*runtime).filter(QString::fromUtf8("Босс"));
    QCOMPARE(boss, QStringList({QString::fromUtf8("Босс true true"),
                                QString::fromUtf8("Босс false false")}));
}

void TestEmuCombat::theFightAdvancesOnlyWithTheClock() {
    // The whole point of a virtual clock: a scenario is a schedule, not a burst.
    const auto runtime = start(QStringLiteral(
        "Global('hits', 0)\n"
        "common.RegisterEventHandler(function() hits = hits + 1 end,\n"
        "  'EVENT_UNIT_DAMAGE_RECEIVED')\n"), arena());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // Targeting the boss first is not decoration: damage is a personal event,
    // and the stock interface only holds claims on the avatar and its target.
    // A fight that never targets anybody is one an addon watches in silence --
    // in the game as much as here.
    const auto script = CombatScript::fromJson(R"({
        "steps": [
            { "atMs": 0, "do": "target", "target": "Босс" },
            { "atMs": 0, "do": "damage", "target": "Босс", "amount": 10,
              "repeat": { "everyMs": 1000, "times": 5 } }
        ]
    })");
    QVERIFY(script.has_value());
    QVERIFY(runtime->playScenario(*script));

    const auto hits = [&runtime] {
        const QString probe = QStringLiteral("LogInfo(tostring(hits))\n");
        const QByteArray utf8 = probe.toUtf8();
        static_cast<void>(runtime->vm().run(
            std::span<const char>(utf8), "probe"));
        return runtime->transcript().back().text;
    };
    runtime->step(33);
    QCOMPARE(hits(), QStringLiteral("1")); // only the step due at 0
    runtime->step(2000);
    QCOMPARE(hits(), QStringLiteral("3")); // 1000 and 2000 came due together
    runtime->step(10000);
    QCOMPARE(hits(), QStringLiteral("5")); // and no more than the file describes
    QVERIFY(!runtime->combat()->playing());
}

void TestEmuCombat::battleInputIsBoundedAndLegacyNamesStillScore() {
    for (
        const char* step :
        {R"({"do":"battle-score","team":"A","achievement":"points","amount":1e300})",
         R"({"do":"battle-score","member":"X","team":"A","achievement":"x","amount":1})",
         R"({"do":"battle-score","member":"X","achievement":"x","amount":[3,-1]})",
         R"({"do":"checkpoint","sysName":"Hill","state":"invalid"})",
         R"({"do":"checkpoint","sysName":"Hill","state":"ENUM_RecapturablePlayerSpawnPlaceState_Free","capturedTimeMs":-5})",
         R"({"do":"battle-finish","winnerMark":1})"})
        QVERIFY(!CombatScript::fromJson(QByteArray("{\"steps\":[") + step + "]}"));
    const auto fixture = WorldFixture::fromJson(R"({
        "queues":{"events":[{"sysName":"Field","mechanics":"ENUM_MatchMakingMechanicsType_CAPTURE_POINTS",
            "achievements":[{"name":"old","finalWeight":3},{"name":"hidden","sysName":"x","finalWeight":2,"showInTable":false}]}],
            "currentBattle":"Field","battle":{"round":2147483647,"elapsedMs":9223372036854775807,
                "teams":[{"mark":"A","achievements":[{"name":"old","value":2},{"name":"localized","sysName":"x","value":9}]},
                         {"mark":"B","achievements":[{"name":"old","value":2147483647}]}]}},
        "battle":{"checkpoints":[{"sysName":"B","capturedTimeMs":1200},{"sysName":"A","linked":"B",
                 "state":"ENUM_RecapturablePlayerSpawnPlaceState_UnderAssault","capturedTimeMs":0}]}
    })");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"lua(
        local points = battleground.GetCheckpoints()
        assert(points[0] and not points[1] and battleground.GetLinkedCheckpoint(points[0]))
        local info = battleground.GetCheckpointInfo(points[0])
        assert(info.state == "ENUM_RecapturablePlayerSpawnPlaceState_Captured" and not info.capturedTime)
        assert(not battleground.GetCheckpointInfo(battleground.GetLinkedCheckpoint(points[0])).capturedTime)
        local value = matchMaking.GetEventScore()[0].teamAchievements[0]
        assert(value.amount == 2 and not value.sysName and value.description)
        local progress = matchMaking.GetEventProgressInfo()
        assert(progress.round == 255 and not progress.durationsByRound[256])
    )lua"),
                               *fixture);
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1000);
    const auto& queues = runtime->world()->queues();
    QCOMPARE(queues.teamScore(QStringLiteral("A")), 24);
    QCOMPARE(queues.teamScore(QStringLiteral("B")), std::numeric_limits<int>::max());
    QCOMPARE(queues.progress().elapsedMs, std::numeric_limits<std::int64_t>::max());
}

} // namespace

QTEST_MAIN(TestEmuCombat)
#include "test_emu_combat.moc"
