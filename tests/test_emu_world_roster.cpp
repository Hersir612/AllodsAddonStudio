// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: the roster -- units, buffs, events, claims, group and raid.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/combat_script.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_document.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::logOf;
using testsupport::saidByTheAddon;

namespace {

class TestEmuWorldRoster : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theAvatarAndItsTargetComeFromTheFixture();
    void objectIdsBehaveLikeTokens();
    void aRemovedCreatureTakesItsIdWithIt();
    void slotIdsAreNeverHandedOutTwice();
    void objectIdsAreNumeric();
    void groupMembersCarryTheDocumentedFields();
    void buffsHangOnTheFixturesUnits();
    void aBuffResourceAnswersItsShareOfTheCard();
    void aBuffResourceOutlivesRemovalDuringItsChangeEvent();
    void aFixturesBuffNeverOutlastsItsOwnDuration();
    void removingABuffFromLuaAnnouncesIt();
    void theZoneKnobAnnouncesItself();
    void theTargetKnobRetargetsAndAnnounces();
    void combatFlipsTheFixtureAndAnnounces();
    void everyPoolKnobSendsTheEventTheClientSends();
    void aManualManaClaimFeedsAnUnfilteredDispatcher_data();
    void aManualManaClaimFeedsAnUnfilteredDispatcher();
    void anAvatarWithNoManaHasNoManaDelta();
    void manaRemainsWithinTheLivePool();
    void anEventCarriesTheFieldsItsDocumentationNames();
    void aRaidIsAListOfGroupsWithTheAvatarInTheFirst();
    void followersHangOffTheCreatureTheyFollow();
    void addingPlayersPublishesTheirIdentities();
    void classBarrierTransitions();
    void expiredResurrectionOffer();
    void diminishingWatch();
    void aRosterChangeAnnouncesItselfTheWayTheClientDoes();
    void aPersonalEventNeedsSomebodyToHaveClaimedIt();
    void theStockInterfaceClaimsTheAvatarAndItsTarget();
    void claimingSomethingUnclaimableRaisesAsTheEngineDoes();
    void aFilteredRegistrationClaimsForTheUnitItNames();
    void aReadyCheckRunsItsWholeCourse();
    void readyCheckTimeoutAndMembership();
    void raidCommandsRespectSeatsAndRights();
    void partyMembershipAndLeadershipUseOnlyTheirOwnRoster();
    void raidConversionAndLeadershipControlMembership();
    void partyInvitationsAndAutomaticGroups();
    void readyCheckHonoursLeadershipAndShortWindows();
    void theReportedReadyStateIsTheDeclaredConstant();
    void inspectionNeedsAPlayerTargetAndEndsWithIt();
    void theWorldAnswersFromItsFixtureFields();
    void portraitSlotsAreBookedEvictedAndBounded();
    void characterScenesRefuseAnIndexOutsideTheirRange();
    void friendlinessFollowsTheRoster();
    void anAddonsOwnEventArrivesOnTheNextStep();
    void unitReadersAnswerFromTheRosterAndNotUniformly();
    void whatACreatureIsBesideItsBars();
    void patronInfoFollowsItsUnitAndItsTimers();
    void theGroupAndTheRaidAreOneLeaderOneInviteAndWhoMayGiveOrders();
    void savingTheWorldEditsTheDocumentItCameFrom();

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

void TestEmuWorldRoster::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

void TestEmuWorldRoster::everyPoolKnobSendsTheEventTheClientSends() {
    // A knob that edits the fixture and stays quiet is worse than no knob: an
    // addon redraws its bar from the event, so a silent change looks to it
    // exactly like nothing happening. The table is the point -- one forgotten
    // fire() is the failure this catches.
    auto runtime = start(QStringLiteral(
        "local seen = {}\n"
        "Global('seen', seen)\n"
        "for _, name in ipairs({ 'EVENT_OBJECT_HEALTH_CHANGED',\n"
        "                        'EVENT_OBJECT_MANA_CHANGED',\n"
        "                        'EVENT_UNIT_RAGE_CHANGED', 'EVENT_UNIT_PVP_FLAG_CHANGED' }) do\n"
        "  local filter = name == 'EVENT_OBJECT_MANA_CHANGED' and {id = avatar.GetId()} or nil\n"
        "  common.RegisterEventHandler(function() seen[name] = (seen[name] or 0) + 1 end, name, "
        "filter)\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost* const world = runtime->world();
    QVERIFY(world != nullptr);
    world->setHealth(4200);
    world->setMana(1000);
    world->setRage(77);
    world->setPvPFlag(emu::WorldHost::PvPFlag::On);

    const auto check =
        QStringLiteral("LogInfo(tostring(seen.EVENT_OBJECT_HEALTH_CHANGED)\n"
                       "  .. tostring(seen.EVENT_OBJECT_MANA_CHANGED)\n"
                       "  .. tostring(seen.EVENT_UNIT_RAGE_CHANGED) .. "
                       "tostring(seen.EVENT_UNIT_PVP_FLAG_CHANGED))\n"
                       "LogInfo(tostring(object.GetHealthInfo(avatar.GetId()).value) .. '/'\n"
                       "  .. tostring(unit.GetRage(avatar.GetId())) .. '/'\n"
                       "  .. tostring(unit.GetPvPFlagInfo(avatar.GetId()).isOn))\n");
    const QByteArray utf8 = check.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "check"));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("1111"), QStringLiteral("4200/77/true")}));
}

void TestEmuWorldRoster::objectIdsAreNumeric() {
    const auto runtime = start(QStringLiteral(
        "local id = avatar.GetId()\n"
        "assert(type(id) == 'number' and id == avatar.GetId())\n"
        "assert(object.IsExist(id) and not object.IsExist(tostring(id)))\n"
        "assert(isindexableudata(id) == false)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
}

void TestEmuWorldRoster::theAvatarAndItsTargetComeFromTheFixture() {
    const auto runtime = start(QStringLiteral(
        "local me = avatar.GetId()\n"
        "assert(object.IsExist(me))\n"
        "LogInfo(userMods.FromWString(object.GetName(me)))\n"
        "LogInfo(tostring(unit.GetLevel(me)))\n"
        "local hp = object.GetHealthInfo(me)\n"
        "LogInfo(string.format('%d/%d %d%%', hp.value, hp.limit, hp.valuePercents))\n"
        "LogInfo(unit.GetClass(me).className)\n"
        "LogInfo(unit.GetRace(me).sysCharacterRaceName)\n"
        "LogInfo(tostring(unit.GetSex(me).sex))\n"
        "local zone = cartographer.GetCurrentZoneInfo()\n"
        "LogInfo(userMods.FromWString(zone.zoneName) .. '/' .. userMods.FromWString(zone.subZoneName))\n"
        "LogInfo(userMods.FromWString(object.GetName(avatar.GetTarget())))\n"
        // The avatar counts as a member and is always first (docs), and every
        // member is a TABLE -- an addon reads m.id / m.uniqueId off it.
        "LogInfo(tostring(group.IsExist()) .. ':' .. tostring(#group.GetMembers()))\n"
        // A mob is not a player, and the client returns nil for its sex.
        "assert(unit.GetSex(avatar.GetTarget()) == nil, 'a dummy reported a sex')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime),
             QStringList({QString::fromUtf8("Тестировщик"), QStringLiteral("60"),
                          QStringLiteral("8500/10000 85%"), QStringLiteral("WARRIOR"),
                          QStringLiteral("Kanian"), QStringLiteral("1"),
                          QString::fromUtf8("Новоград/Торговая площадь"),
                          QString::fromUtf8("Тренировочный манекен"),
                          QStringLiteral("true:3")}));
}

// group.GetMembers returns tables, not ids: name, state, isInCombat, id, a
// uniqueId that survives a relog, and the level and class
// (TetraMeter coloured the whole group grey while className was missing). ModernUI's party frame
// reads m.id off every entry and its ready-check matches members by uniqueId,
// so the shape is the contract -- returning bare ObjectIds looked fine until an
// addon indexed one.
void TestEmuWorldRoster::groupMembersCarryTheDocumentedFields() {
    const auto runtime = start(QStringLiteral(
        "local members = group.GetMembers()\n"
        "assert(type(members) == 'table', 'members must be a table')\n"
        "local me = members[1]\n"
        "assert(type(me) == 'table', 'a member must be a table')\n"
        "LogInfo(userMods.FromWString(me.name))\n"
        "LogInfo(tostring(me.id == avatar.GetId()))\n"
        "LogInfo(apitype(me.uniqueId))\n"
        "LogInfo(tostring(me.uniqueId == members[1].uniqueId))\n"
        "LogInfo(tostring(me.uniqueId == members[2].uniqueId))\n"
        "LogInfo(tostring(me.isInCombat) .. ':' .. tostring(me.state ~= nil))\n"
        "LogInfo(tostring(group.GetLeader() == me.uniqueId))\n"
        // The class and the level: what a meter colours a member's bar by.
        "LogInfo(me.className .. ':' .. userMods.FromWString(me.classLocalName) .. ':' ..\n"
        "        tostring(me.level))\n"
        "LogInfo(tostring(group.GetMemberInfo(avatar.GetId()).className))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime),
             QStringList({QString::fromUtf8("Тестировщик"), QStringLiteral("true"),
                          QStringLiteral("UniqueId"), QStringLiteral("true"), QStringLiteral("false"),
                          QStringLiteral("false:true"), QStringLiteral("true"),
                          QString::fromUtf8("WARRIOR:Воин:60"), QStringLiteral("WARRIOR")}));
}

// Buffs are what two of the corpus addons are FOR, and the API reports them
// through ids that are ObjectIds like any other: GetBuffs lists them, IsValidBuff
// tells an id apart from a creature's, and the info tables carry what a fixture
// can honestly say.
void TestEmuWorldRoster::buffsHangOnTheFixturesUnits() {
    const auto runtime = start(QStringLiteral(
        "local me = avatar.GetId()\n"
        "local buffs = object.GetBuffs(me, true)\n"
        "LogInfo(tostring(#buffs))\n"
        "local info = object.GetBuffInfo(buffs[2])\n"
        "LogInfo(info.sysName .. ':' .. userMods.FromWString(info.name))\n"
        "LogInfo(tostring(info.isPositive))\n"
        // An instance's card names the instance and whom it hangs on.
        "assert(info.id == buffs[2], 'the card names its own instance')\n"
        "assert(info.id ~= buffs[1], 'and not a neighbour')\n"
        "assert(info.ownerId == me, 'the buff hangs on the avatar')\n"
        "assert(object.GetBuffTooltipInfo(buffs[2]).ownerId == me, 'the tooltip owner too')\n"
        "local dyn = object.GetBuffDynamicInfo(buffs[2])\n"
        "LogInfo(dyn.durationMs .. '/' .. dyn.remainingMs .. 'x' .. dyn.stackCount)\n"
        // A buff id is not a creature, and a creature is not a buff.
        "LogInfo(tostring(object.IsValidBuff(buffs[1])) .. ':' ..\n"
        "        tostring(object.IsValidBuff(me)) .. ':' ..\n"
        "        tostring(object.IsExist(buffs[1])))\n"
        // The map form is keyed by the ids themselves.
        "local map = object.GetBuffsInfo(avatar.GetTarget())\n"
        "local n = 0\n"
        "for id, card in pairs(map) do n = n + 1; LogInfo(card.sysName .. '#' .. card.stackCount) end\n"
        "LogInfo('mapped:' .. n)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("3"), QString::fromUtf8("FoodWellFed:Сытость"),
                          QStringLiteral("true"), QStringLiteral("1800000/940000x1"),
                          QStringLiteral("true:false:false"),
                          QStringLiteral("TrainingWeakness#3"), QStringLiteral("mapped:1")}));
}

// object.GetBuffInfo "может принимать как id экземпляра бафа, так и ресурса
// (BuffId)", and the resource's card is the instance's minus what only an
// instance has. isNeedVisualize is the fixture's own flag under the card's own
// name -- it was `needVisualize`, always true -- and GetBuffsInfo's third
// argument leaves such a buff out, as the card's "видимые бафы" example does.
void TestEmuWorldRoster::aBuffResourceAnswersItsShareOfTheCard() {
    WorldFixture fixture = WorldFixture::builtin();
    QCOMPARE_GE(fixture.avatar.buffs.size(), 2);
    QVERIFY(!fixture.mobs.empty());
    fixture.avatar.buffs.front().needVisualize = false;
    // The same buff on a mob, visible there: the RESOURCE is hidden only when
    // every instance is («Если false для ресурса, то false для всех
    // экземпляров. Обратное неверно»), whichever wearer is found first.
    emu::FixtureBuff seen = fixture.avatar.buffs.front();
    seen.needVisualize = true;
    fixture.mobs.front().buffs.push_back(seen);
    const auto runtime = start(
        QStringLiteral(
            "local me = avatar.GetId()\n"
            "local buffs = object.GetBuffs(me, true)\n"
            "local hidden = object.GetBuffInfo(buffs[1])\n"
            "local shown = object.GetBuffInfo(buffs[2])\n"
            "assert(hidden.isNeedVisualize == false, 'the fixture hid it')\n"
            "assert(shown.isNeedVisualize == true, 'and not this one')\n"
            "assert(shown.needVisualize == nil, 'a name the card never uses')\n"
            "assert(shown.priority == ENUM_UIBuffPriority_Normal, 'the default rank')\n"
            "assert(type(shown.isNeedVisualizeDuration) == 'boolean', 'the duration flag')\n"
            // The resource: the shared part, and none of the instance's own.
            "local card = object.GetBuffInfo(shown.buffId)\n"
            "assert(card ~= nil, 'a BuffId answered nil')\n"
            "assert(card.sysName == shown.sysName, 'the same buff')\n"
            "assert(card.isPositive == shown.isPositive, 'the shared part')\n"
            "assert(card.groups ~= nil and card.texture ~= nil, 'groups and icon')\n"
            "assert(card.id == nil and card.ownerId == nil, 'a resource is no instance')\n"
            "assert(card.stackCount == nil and card.durationMs == nil, 'nor has its numbers')\n"
            "assert(object.GetBuffInfo(hidden.buffId).isNeedVisualize == true,"
            " 'one visible instance makes the resource visible')\n"
            "local byInstance = object.GetBuffInfo(hidden.id, false, true)\n"
            "assert(byInstance.isNeedVisualize and byInstance.buffId == hidden.buffId)\n"
            "assert(byInstance.id == nil and byInstance.casterId == nil and byInstance.ownerId == "
            "nil)\n"
            "local instance = object.GetBuffInfo(hidden.id, false)\n"
            "assert(instance.id == hidden.id and instance.name == nil and instance.casterId == "
            "me)\n"
            // The map form: instance cards, ids included, and the hidden one left
            // out only when asked to.
            "local all, visible = 0, 0\n"
            "for id, info in pairs(object.GetBuffsInfo(me, true, false)) do\n"
            "  all = all + 1\n"
            "  assert(info.id == id and info.ownerId == me, 'a map card without its ids')\n"
            "end\n"
            "for _ in pairs(object.GetBuffsInfo(me, true, true)) do visible = visible + 1 end\n"
            "assert(all == #buffs and visible == all - 1, all .. '/' .. visible)\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldRoster::aBuffResourceOutlivesRemovalDuringItsChangeEvent() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"buffs":[
        {"sysName":"Dinner","name":"Dinner","removable":true,"stackLimit":5,"isGradual":true,
         "groups":["Food"],"gainSpells":["Boost"],"isNeedVisualizeDuration":false}
    ]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local me = avatar.GetId()
        local id = object.GetBuffBySysName(me, 'Dinner')
        local resource = object.GetBuffInfo(id).buffId
        common.RegisterEventHandler(function(p)
            assert(p.resourceId == resource and p.buffId == id)
            object.RemoveBuff(p.buffId)
            local card = object.GetBuffInfo(resource)
            assert(not object.IsValidBuff(id) and card.buffId == resource and card.id == nil)
            assert(card.canDetach and card.groups.Food and card.isStackable and card.stackLimit == 5)
            assert(card.isGradual and not card.isNeedVisualizeDuration and card.stackCount == nil)
            assert(#card.gainSpells == 1 and apitype(card.gainSpells[1]) == 'SpellId')
            LogInfo('retained')
        end, 'EVENT_OBJECT_BUFF_CHANGED', {objectId=me})
        common.RegisterEventHandler(function(p)
            assert(p.resourceId == resource and p.buffId == id)
            LogInfo('removed')
            object.RemoveBuff(id) -- already being removed, must not re-enter this handler
        end, 'EVENT_OBJECT_BUFF_REMOVED', {objectId=me})
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    const auto owner = world.roster().avatarId();
    const auto& buffs = world.roster().find(owner)->buffs;
    QCOMPARE(buffs.size(), std::size_t{1});
    const auto id = buffs.front().id;
    auto update = buffs.front().buff;
    ++update.stackCount;
    QCOMPARE(world.addBuff(owner, std::move(update)), id);
    QVERIFY(buffs.empty());
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("removed"), QStringLiteral("retained")}));
}

// The spell-book rule, on buffs: never more remaining than the whole duration
// (a hand-written file that says otherwise describes a ring drawn past full),
// and a permanent aura -- durationMs 0 -- keeps no countdown at all.
void TestEmuWorldRoster::aFixturesBuffNeverOutlastsItsOwnDuration() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "TooFull",  "durationMs": 1000, "remainingMs": 5000 },
            { "sysName": "Negative", "durationMs": 1000, "remainingMs": -3 },
            { "sysName": "Aura",     "durationMs": 0,    "remainingMs": 5000 }
        ] }
    })");
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->avatar.buffs.size(), std::size_t(3));
    QCOMPARE(parsed->avatar.buffs.at(0).remainingMs, std::int64_t{1000});
    QCOMPARE(parsed->avatar.buffs.at(1).remainingMs, std::int64_t{0});
    QCOMPARE(parsed->avatar.buffs.at(2).remainingMs, std::int64_t{0});
    // And an in-range value is left exactly alone -- the clamp must not
    // become a rewrite.
    const auto kept = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "Half", "durationMs": 1000, "remainingMs": 400 }
        ] }
    })");
    QVERIFY(kept.has_value());
    QCOMPARE(kept->avatar.buffs.at(0).remainingMs, std::int64_t{400});
}

// object.RemoveBuff used to reach the roster directly, past the host -- the
// one removal path that announced nothing. Now every removal says
// EVENT_OBJECT_BUFF_REMOVED before the erase, so the handler can still read
// the id it was handed; a removal the client refuses says nothing.
void TestEmuWorldRoster::removingABuffFromLuaAnnouncesIt() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p)\n"
        "  local card = object.GetBuffInfo(p.buffId)\n" // readable DURING removal
        "  LogInfo('gone:' .. card.sysName)\n"
        "end, 'EVENT_OBJECT_BUFF_REMOVED')\n"
        "local me = avatar.GetId()\n"
        // Refused: not removable. The refusal must be silent.
        "object.RemoveBuff(object.GetBuffBySysName(me, 'FactionExpeditionSupporter'))\n"
        // Granted: removable and the avatar's own.
        "object.RemoveBuff(object.GetBuffBySysName(me, 'FoodWellFed'))\n"
        "assert(object.GetBuffBySysName(me, 'FoodWellFed') == nil, 'it is gone')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("gone:FoodWellFed")}));
}

void TestEmuWorldRoster::objectIdsBehaveLikeTokens() {
    const auto runtime = start(QStringLiteral(
        "local a, b = avatar.GetId(), avatar.GetId()\n"
        "assert(a == b, 'two lookups of the avatar disagree')\n"
        "assert(a ~= avatar.GetTarget(), 'the avatar equals its target')\n"
        "local byId = {}\n"
        "byId[tostring(a)] = 'me'\n" // ids are used as table keys all over
        "assert(byId[tostring(b)] == 'me', 'ids are not stable as keys')\n"
        "assert(object.IsExist('not an id') == false, 'a string passed for an id')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The case the roster exists for. An id used to be an index into a list rebuilt
// on every call, so removing a creature moved everyone after it up one -- and a
// script holding "the healer" would have been holding whoever came next, with
// nothing raising anywhere. Negative control: give ObjectIdHandle back its
// std::size_t index into units() and this fails on the last assert, not the
// first, which is exactly how quiet the bug was.
void TestEmuWorldRoster::aRemovedCreatureTakesItsIdWithIt() {
    const auto runtime = start(QStringLiteral(
        "Global('held', { target = avatar.GetTarget(), mate = group.GetMembers()[2].id })\n"
        "assert(object.IsExist(held.target), 'the fixture has no target')\n"
        "assert(userMods.FromWString(object.GetName(held.mate)) == 'Лекарь',\n"
        "       'the fixture group starts with someone else')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    const std::optional<emu::SlotId> target = world.targetSlot();
    QVERIFY(target.has_value());
    world.roster().remove(*target); // the target dies and leaves the world

    const QString probe = QStringLiteral(
        "assert(object.IsExist(held.target) == false, 'a removed creature still exists')\n"
        "assert(object.IsExist(held.mate), 'a survivor lost its identity')\n"
        "LogInfo(userMods.FromWString(object.GetName(held.mate)))\n");
    const QByteArray utf8 = probe.toUtf8();
    const auto ran = runtime->vm().run(std::span<const char>(utf8),
                                       "probe");
    QVERIFY2(ran.has_value(), ran ? "" : qPrintable(ran.error().message));
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Лекарь")}));
}

void TestEmuWorldRoster::slotIdsAreNeverHandedOutTwice() {
    emu::WorldRoster roster{WorldFixture::builtin()};
    const emu::SlotId avatar = roster.avatarId();
    const std::optional<emu::SlotId> target = roster.fixtureTargetId();
    QVERIFY(target.has_value());

    roster.remove(*target);
    const emu::SlotId mob = roster.add(emu::FixtureUnit{.name = QStringLiteral("Мoб")},
                                       emu::Role::Group);
    QCOMPARE_NE(mob, *target); // the dead one's id must never come back
    QCOMPARE_NE(mob, avatar);
    QVERIFY(!roster.exists(*target));
    QVERIFY(roster.exists(mob));

    // Buffs are ids too, and a fight adds and drops them all the time.
    const emu::SlotId first = roster.addBuff(mob, emu::FixtureBuff{.sysName = QStringLiteral("A")});
    roster.removeBuff(mob, first);
    const emu::SlotId second = roster.addBuff(mob, emu::FixtureBuff{.sysName = QStringLiteral("B")});
    QCOMPARE_NE(second, first);
    QCOMPARE(roster.find(mob)->buffs.size(), std::size_t{1});
    QVERIFY(roster.find(mob)->buff(first) == nullptr);
    QVERIFY(roster.find(mob)->buff(second) != nullptr);
}

void TestEmuWorldRoster::theZoneKnobAnnouncesItself() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local zone = cartographer.GetCurrentZoneInfo()\n"
        "  LogInfo(userMods.FromWString(zone.subZoneName))\n"
        "end, 'EVENT_AVATAR_CLIENT_ZONE_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // The knob changes the fixture AND sends the event, because an addon reacts
    // to the event, not to the change.
    runtime->world()->setZone(QString::fromUtf8("Тенебра"), QString::fromUtf8("Гавань"));
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Гавань")}));
    QCOMPARE(runtime->world()->settings().zoneName, QString::fromUtf8("Тенебра"));
}

void TestEmuWorldRoster::theTargetKnobRetargetsAndAnnounces() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  local t = avatar.GetTarget()\n"
        "  LogInfo(t and userMods.FromWString(object.GetName(t)) or 'none')\n"
        "end, 'EVENT_AVATAR_TARGET_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    world.setTarget(2); // the first group member
    world.setTarget(std::nullopt);
    world.setTarget(99); // out of range clears rather than raising
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Лекарь"),
                                           QStringLiteral("none"), QStringLiteral("none")}));
}

void TestEmuWorldRoster::combatFlipsTheFixtureAndAnnounces() {
    // The event names ONE object ("objectId, inCombat"), so entering combat with
    // a target is two events, not one -- and each says who it is about. The
    // handler prints the name so a payload that named the wrong creature (or
    // nobody) would read as a different list rather than the same count.
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo(userMods.FromWString(object.GetName(params.objectId)) .. '=' ..\n"
        "          tostring(params.inCombat) .. '/' ..\n"
        "          tostring(object.IsInCombat(params.objectId)))\n"
        "end, 'EVENT_OBJECT_COMBAT_STATUS_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    world.setCombat(emu::WorldHost::CombatState::Fighting);
    world.setCombat(emu::WorldHost::CombatState::Fighting);
    world.setCombat(emu::WorldHost::CombatState::Idle);
    world.setCombat(emu::WorldHost::CombatState::Idle);
    // The world is changed BEFORE the event goes out, so a handler that reads
    // the state back agrees with the field it was handed.
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Тестировщик=true/true"),
                                           QString::fromUtf8("Тренировочный манекен=true/true"),
                                           QString::fromUtf8("Тестировщик=false/false"),
                                           QString::fromUtf8("Тренировочный манекен=false/false")}));
}

// The quiet half of an event with no fields: a handler registered with a filter
// never runs at all. That is how every unit frame in the corpus subscribes --
// oUF-Allods asks for EVENT_OBJECT_HEALTH_CHANGED with { id = <its unit> } --
// and a filter is a subset test, so an empty payload matches no filter.
// Negative control: go back to bus_->fire("EVENT_OBJECT_HEALTH_CHANGED") and
// the log stays empty, with nothing raised anywhere.
void TestEmuWorldRoster::anEventCarriesTheFieldsItsDocumentationNames() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('mine ' .. tostring(params.healthDelta) .. '/' ..\n"
        "          tostring(params.healthPercentsDelta))\n"
        "end, 'EVENT_OBJECT_HEALTH_CHANGED', { id = avatar.GetId() })\n"
        // The same event, filtered on somebody else: it must not arrive.
        "common.RegisterEventHandler(function() LogInfo('theirs') end,\n"
        "  'EVENT_OBJECT_HEALTH_CHANGED', { id = avatar.GetTarget() })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // 8500 of 10000 -> 4200: -4300 absolute, 85% -> 42%.
    runtime->world()->setHealth(4200);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("mine -4300/-43")}));
}

void TestEmuWorldRoster::expiredResurrectionOffer() {
    const auto fixture = WorldFixture::fromJson(R"({
        "avatar":{"name":"Me","dead":true,"health":0},
        "target":{"name":"Healer","player":true}
    })");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"(
        local function healer(p)
            assert(p.unitId == avatar.GetTarget() and p.resurrecterName == userMods.ToWString("Healer"))
        end
        common.RegisterEventHandler(function(p)
            healer(p)
            assert(p.timeOutMs == 100)
            LogInfo("offer")
        end, "EVENT_RESURRECT_REQUESTED")
        common.RegisterEventHandler(function(p)
            healer(p)
            assert(not avatar.IsAlive())
            LogInfo("expired")
        end, "EVENT_RESURRECT_REJECTED")
        common.RegisterEventHandler(function(p)
            assert(p.objectId == avatar.GetId() and p.sysId == "ENUM_POINTS_ANNOUNCE")
            assert(p.text == userMods.ToWString("Score") and type(p.values) == "table")
            LogInfo("message")
        end, "EVENT_CLIENT_MESSAGE")
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto script = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":1, "do":"points-announce", "text":"Score"}
    ]})");
    QVERIFY(script);
    QVERIFY(runtime->playScenario(*script));
    const auto target = runtime->world()->targetSlot();
    QVERIFY(target);
    runtime->world()->offerResurrection(*target, 100);
    runtime->step(99);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("offer"), QStringLiteral("message")}));
    runtime->step(1);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(logOf(*runtime).last(), QStringLiteral("expired"));
}

void TestEmuWorldRoster::classBarrierTransitions() {
    for (const auto* klass : {"WARRIOR", "STALKER", "PALADIN"}) {
        const auto fixture =
            WorldFixture::fromJson(QByteArray(R"({"avatar":{"className":")") + klass + R"("}})");
        QVERIFY(fixture);
        const auto runtime = start(QStringLiteral(R"(
            local function on(name)
                common.RegisterEventHandler(function(p)
                    if name == 'WARRIOR_DAMAGE_POOL_CHANGED' then
                        assert(p.value == 35 and p.limit == 90)
                    end
                    LogInfo(name)
                end, 'EVENT_AVATAR_' .. name)
            end
            for _, class in ipairs({'WARRIOR', 'STALKER'}) do
                for _, action in ipairs({'ADDED', 'CHANGED', 'REMOVED'}) do
                    on(class .. '_DAMAGE_POOL_' .. action)
                end
            end
            on('BARRIERS_CHANGED')
        )"),
                                   *fixture);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        auto& world = *runtime->world();
        QVERIFY(world.setBarrier(1, 25, 90));
        QVERIFY(world.setBarrier(1, 35, 90));
        QVERIFY(world.setBarrier(1, 35, 90));
        QVERIFY(world.setBarrier(1, 0, 0));
        QVERIFY(runtime->handlerErrors().empty());
        QStringList expected;
        const QString name = QString::fromLatin1(klass);
        for (const auto* action : {"ADDED", "CHANGED", "REMOVED"})
            expected.append(name == QStringLiteral("PALADIN")
                                ? QStringLiteral("BARRIERS_CHANGED")
                                : name + QStringLiteral("_DAMAGE_POOL_") +
                                      QString::fromLatin1(action));
        QCOMPARE(testsupport::logOf(*runtime), expected);
    }
}

void TestEmuWorldRoster::diminishingWatch() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"name":"Me"}})");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"(
        object.StartCheckDiminishing(avatar.GetId())
        common.RegisterEventHandler(function(p)
            assert(p.objectId == avatar.GetId() and p.group == ENUM_DiminishingGroup_Stun)
            assert(p.level == 2 and object.GetDiminishingState(p.objectId)[p.group] == p.level)
            LogInfo('group')
        end, 'EVENT_OBJECT_DIMINISHING_GROUP_CHANGED')
        common.RegisterEventHandler(function() LogInfo('all') end, 'EVENT_OBJECT_DIMINISHING_CHANGED')
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    for (int i = 0; i < 2; ++i)
        world.setDiminishing(world.roster().avatarId(),
                             QStringLiteral("ENUM_DiminishingGroup_Stun"), 2);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(testsupport::logOf(*runtime),
             QStringList({QStringLiteral("group"), QStringLiteral("all")}));
}

void TestEmuWorldRoster::addingPlayersPublishesTheirIdentities() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"name":"Me"}})");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"(
        local function added(name)
            common.RegisterEventHandler(function(p)
                assert(apitype(p.uniqueId) == 'UniqueId' and p.id ~= avatar.GetId())
                assert(p.name == object.GetName(p.id))
                LogInfo(name .. ' ' .. userMods.FromWString(p.name))
            end, name)
        end
        added('EVENT_GROUP_MEMBER_ADDED')
        added('EVENT_RAID_MEMBER_ADDED')
        common.RegisterEventHandler(function() LogInfo('appeared') end, 'EVENT_GROUP_APPEARED')
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    world.spawn(emu::FixtureUnit{.name = QStringLiteral("Alice")}, emu::Role::Group);
    world.spawn(emu::FixtureUnit{.name = QStringLiteral("Bob")}, emu::Role::Group);
    world.spawn(emu::FixtureUnit{.name = QStringLiteral("Charlie")}, emu::Role::Raid);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(
        testsupport::logOf(*runtime),
        QStringList({QStringLiteral("appeared"), QStringLiteral("EVENT_GROUP_MEMBER_ADDED Alice"),
                     QStringLiteral("EVENT_GROUP_MEMBER_ADDED Bob"),
                     QStringLiteral("EVENT_RAID_MEMBER_ADDED Charlie")}));
}

// Composition never changes quietly. An addon rebuilds its rows from an event,
// never from a poll, so a roster edit the world does not announce is a raid
// frame showing somebody who left -- and the corpse case is the one that gets
// this wrong most often: a dead raider is still IN the raid.
void TestEmuWorldRoster::aRosterChangeAnnouncesItselfTheWayTheClientDoes() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Лидер" },
        "raid": [ [ { "name": "Танк" } ], [ { "name": "Маг" } ] ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "for _, name in ipairs({ 'EVENT_RAID_CHANGED', 'EVENT_UNITS_CHANGED',\n"
        "                        'EVENT_RAID_MEMBER_REMOVED', 'EVENT_UNIT_DEAD_CHANGED' }) do\n"
        "  common.RegisterEventHandler(function(params)\n"
        "    local who = params.name and userMods.FromWString(params.name)\n"
        "      or params.unitId and userMods.FromWString(object.GetName(params.unitId))\n"
        "      or (params.despawned and #params.despawned > 0 and 'despawned')\n"
        "      or ''\n"
        "    LogInfo(name .. ' ' .. who)\n"
        "  end, name)\n"
        "end\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    const emu::SlotId tank = world.roster().raidGroup(0).front()->id;
    const emu::SlotId mage = world.roster().raidGroup(1).front()->id;

    // Dying keeps a raider in the raid: the row greys out, it does not vanish.
    world.setVitality(tank, emu::WorldHost::Vitality::Dead);
    QCOMPARE(world.roster().raidGroup(0).size(), std::size_t{1});

    // Being kicked removes them, and says so three ways: who left, that the
    // unit list changed, and that the raid did.
    world.removeMember(mage);
    QVERIFY(!world.roster().exists(mage));
    // The raid still has TWO subgroups: "максимальное количество групп" is a
    // capacity, and a raid does not shrink because a group went empty. It used
    // to be counted off who stood where, and then raid.MoveMemberToGroup
    // refused to move anybody back into the group that had just emptied.
    QCOMPARE(world.roster().raidGroupCount(), std::optional<int>(2));
    QVERIFY(world.roster().raidGroup(1).empty());

    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("EVENT_UNIT_DEAD_CHANGED Танк"),
                                           QString::fromUtf8("EVENT_RAID_MEMBER_REMOVED Маг"),
                                           QStringLiteral("EVENT_UNITS_CHANGED despawned"),
                                           QStringLiteral("EVENT_RAID_CHANGED ")}));
}

// Ten events are not broadcast: the client makes them only for objects somebody
// has claimed. An addon watching a creature it never claimed sees nothing -- in
// the game, silently, with no error -- and that is the bug this models.
void TestEmuWorldRoster::aPersonalEventNeedsSomebodyToHaveClaimedIt() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('heard ' .. userMods.FromWString(object.GetName(params.id)))\n"
        "end, 'EVENT_OBJECT_HEALTH_CHANGED')\n")); // no filter, so no claim either
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    const std::vector<const emu::WorldRoster::UnitSlot*> units = world.units();
    QCOMPARE_GT(units.size(), 2);
    const emu::SlotId mate = units.at(2)->id; // a group member: nobody watches it

    // Hurting the group member reaches nobody, and the run says why, once.
    world.setHealthOf(mate, 50);
    QStringList log = logOf(*runtime);
    QCOMPARE(log.size(), 1);
    QVERIFY2(log.at(0).contains(QStringLiteral("no personal event claimed")) &&
                 log.at(0).contains(QString::fromUtf8("Лекарь")),
             qPrintable(log.at(0)));

    // The same event, once the addon asks for it, arrives.
    const QString claim = QStringLiteral(
        "common.EnablePersonalEvent('EVENT_OBJECT_HEALTH_CHANGED', avatar.GetUnitList()[2])\n");
    const QByteArray utf8 = claim.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "claim"));
    world.setHealthOf(mate, 40);
    log = logOf(*runtime);
    QCOMPARE(log.size(), 2);
    QCOMPARE(log.at(1), QString::fromUtf8("heard Лекарь"));
}

void TestEmuWorldRoster::aManualManaClaimFeedsAnUnfilteredDispatcher_data() {
    QTest::addColumn<QByteArray>("event");
    QTest::addColumn<QByteArray>("objectField");
    QTest::addColumn<QByteArray>("deltaField");
    QTest::newRow("pool change") << QByteArray("EVENT_OBJECT_MANA_CHANGED") << QByteArray("id")
                                 << QByteArray("manaDelta");
    QTest::newRow("received mana")
        << QByteArray("EVENT_MANA_RECEIVED") << QByteArray("unitId") << QByteArray("addedMana");
}

void TestEmuWorldRoster::aManualManaClaimFeedsAnUnfilteredDispatcher() {
    QFETCH(QByteArray, event);
    QFETCH(QByteArray, objectField);
    QFETCH(QByteArray, deltaField);
    const auto runtime =
        start(QStringLiteral(R"(
        local event = '%1'
        local mate = group.GetMembers()[2].id
        common.RegisterEventHandler(function(p)
            if p.%2 == mate then LogInfo(tostring(p.%3)) end
        end, event)
        Global('claimMana', function() common.EnablePersonalEvent(event, mate) end)
        Global('releaseMana', function() common.DisablePersonalEvent(event, mate) end)
    )")
                  .arg(QString::fromLatin1(event), QString::fromLatin1(objectField),
                       QString::fromLatin1(deltaField)));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto mates = runtime->world()->roster().withRole(emu::Role::Group);
    QVERIFY(!mates.empty());
    const auto mate = mates.front()->id;
    const auto send = [&](std::int64_t delta) {
        runtime->bus().fire(event.constData(),
                            emu::EventPayload()
                                .about(mate)
                                .set(objectField.constData(), emu::ObjectRef{.unit = mate})
                                .set(deltaField.constData(), delta));
    };
    send(1);
    const QByteArray claim = "claimMana()";
    QVERIFY(runtime->vm().run(std::span<const char>(claim), "claim"));
    send(2);
    const QByteArray release = "releaseMana()";
    QVERIFY(runtime->vm().run(std::span<const char>(release), "release"));
    send(3);
    QCOMPARE(saidByTheAddon(*runtime), QStringList{QStringLiteral("2")});
}

void TestEmuWorldRoster::anAvatarWithNoManaHasNoManaDelta() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"manaType":"MANA_TYPE_NONE",
                                                    "mana":40,"maxMana":100}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        common.RegisterEventHandler(function() LogInfo('delta') end,
                                    'EVENT_OBJECT_MANA_CHANGED', {id = avatar.GetId()})
        local p = object.GetManaInfo(avatar.GetId())
        assert(p.value == 0 and p.limit == 0 and p.valuePercents == 0)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->world()->setMana(70);
    QCOMPARE(runtime->world()->avatar().mana, 0);
    QVERIFY(saidByTheAddon(*runtime).empty());
}

void TestEmuWorldRoster::manaRemainsWithinTheLivePool() {
    const auto fixture = WorldFixture::fromJson(R"({
        "avatar":{"mana":-2147483648,"maxMana":2147483647},
        "target":{"mana":7,"maxMana":-1}
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local me = avatar.GetId()
        assert(object.GetManaInfo(me).value == 0)
        local other = object.GetManaInfo(avatar.GetTarget())
        assert(other.value == 0 and other.limit == 0)
        common.RegisterEventHandler(function(p)
            assert(p.manaDelta == 2147483647 and p.manaPercentsDelta == 100)
            LogInfo('full')
        end, 'EVENT_OBJECT_MANA_CHANGED', {id=me})
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->world()->setMana(std::numeric_limits<int>::max());
    runtime->world()->setMana(std::numeric_limits<int>::max());
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("full")}));
}

// ...and the reason a run is not stricter than the game: in the game the stock
// frames hold claims on the avatar and its target, which is why MSBT can
// subscribe to damage with no filter and still see the avatar's fights.
void TestEmuWorldRoster::theStockInterfaceClaimsTheAvatarAndItsTarget() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo(userMods.FromWString(object.GetName(params.id)))\n"
        "end, 'EVENT_OBJECT_HEALTH_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    world.setHealth(4200);                          // the avatar
    world.setHealthOf(*world.targetSlot(), 900);     // and whoever it is fighting
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Тестировщик"),
                                           QString::fromUtf8("Тренировочный манекен")}));
}

void TestEmuWorldRoster::claimingSomethingUnclaimableRaisesAsTheEngineDoes() {
    // AceEvent-3.0 wraps every EnablePersonalEvent in pcall precisely because
    // the engine C-errors on an event outside the closed set. A shrug here would
    // let an addon "claim" a broadcast event forever and never learn otherwise.
    const auto runtime = start(QStringLiteral(
        "local ok, err = pcall(common.EnablePersonalEvent, 'EVENT_SECOND_TIMER', avatar.GetId())\n"
        "assert(not ok, 'claiming a broadcast event was allowed')\n"
        "LogInfo(tostring(err):match('is not a personal event') or 'wrong message')\n"
        "assert(pcall(common.EnablePersonalEvent, 'EVENT_OBJECT_BUFF_ADDED', avatar.GetId()),\n"
        "       'a documented pair was refused')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("is not a personal event")}));
}

void TestEmuWorldRoster::aFilteredRegistrationClaimsForTheUnitItNames() {
    // "автоматически при регистрации события с надлежащим фильтром при
    // registerPersonal == true (по умолчанию)" -- this is how oUF-Allods and
    // every AceEvent consumer in the corpus ends up claiming anything at all.
    const auto runtime = start(QStringLiteral(
        "Global('mate', avatar.GetUnitList()[2])\n"
        "Global('onHealth', function(params) LogInfo('mate') end)\n"
        "common.RegisterEventHandler(onHealth, 'EVENT_OBJECT_HEALTH_CHANGED', { id = mate })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    emu::WorldHost& world = *runtime->world();
    const emu::SlotId mate = world.units().at(2)->id;
    world.setHealthOf(mate, 50);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("mate")}));

    // Unregistering gives the claim back, as the docs require the same
    // arguments to do -- otherwise every re-subscribe leaks one.
    const QString drop = QStringLiteral(
        "common.UnRegisterEventHandler(onHealth, 'EVENT_OBJECT_HEALTH_CHANGED', { id = mate })\n");
    const QByteArray utf8 = drop.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "drop"));
    world.setHealthOf(mate, 40);
    QCOMPARE(logOf(*runtime).size(), 2); // one line, plus the suppression notice
    QVERIFY(logOf(*runtime).at(1).contains(QStringLiteral("no personal event claimed")));
}

// A raid is not a longer party: raid.GetMembers answers "список групп входящих
// в рейд", and the grouping is what a raid frame draws. The avatar is in the
// first group and is not listed in the fixture -- it is always there.
void TestEmuWorldRoster::aRaidIsAListOfGroupsWithTheAvatarInTheFirst() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Лидер", "className": "warrior" },
        "raid": [
            [ { "name": "Танк", "level": 60, "className": "paladin" } ],
            [ { "name": "Лекарь", "level": 59 }, { "name": "Маг", "level": 58, "className": "mage" } ]
        ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "assert(raid.IsExist(), 'the fixture describes a raid and raid.IsExist says no')\n"
        "assert(raid.GetMaxGroupCount() == 2, tostring(raid.GetMaxGroupCount()))\n"
        "local groups = raid.GetMembers()\n"
        "LogInfo(#groups .. '/' .. #groups[1] .. '/' .. #groups[2])\n"
        "LogInfo(userMods.FromWString(groups[1][1].name) .. ',' ..\n"
        "        userMods.FromWString(groups[1][2].name) .. ',' ..\n"
        "        userMods.FromWString(groups[2][2].name))\n"
        // The avatar's own party is its subgroup, not a party of its own.
        "assert(group.IsExist(), 'a raider is in a group')\n"
        "LogInfo(#group.GetMembers())\n"
        // A member card carries the documented fields, by name as well as by id.
        "local byName = raid.GetMemberInfo(userMods.ToWString('Маг'))\n"
        "LogInfo(byName.className .. '/' .. tostring(byName.level) .. '/' ..\n"
        "        tostring(byName.state == RAID_MEMBER_STATE_NEAR))\n"
        "assert(raid.IsLeader(avatar.GetId()), 'the avatar leads its own raid')\n"
        "assert(raid.IsPlayerInAvatarsRaidGroup(groups[1][2].id), 'group 1 is the avatars')\n"
        "assert(not raid.IsPlayerInAvatarsRaidGroup(groups[2][1].id), 'group 2 is not')\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("2/2/2"),
                                           QString::fromUtf8("Лидер,Танк,Маг"),
                                           QStringLiteral("2"),
                                           QStringLiteral("mage/58/true")}));
}

void TestEmuWorldRoster::followersHangOffTheCreatureTheyFollow() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Призыватель",
                    "followers": [ { "name": "Демон", "level": 60 } ] },
        "mobs": [ { "name": "Кабан" } ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "local pets = unit.GetFollowers(avatar.GetId())\n"
        "LogInfo(#pets .. ' ' .. userMods.FromWString(object.GetName(pets[1])))\n"
        "assert(unit.IsPet(pets[1]), 'a follower is a pet by default')\n"
        "assert(unit.GetActivePet(avatar.GetId()) == pets[1], 'the active pet is the first')\n"
        "local list = avatar.GetUnitList()\n"
        "LogInfo(#list)\n"
        "for _, id in ipairs(list) do\n"
        "  assert(object.IsUnit(id), 'the unit list held something that is not a unit')\n"
        "end\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The mob and the pet, and not the avatar itself.
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("1 Демон"), QStringLiteral("2")}));
}

// The client's poll, start to finish: a start event, an answer that changes the
// members table, and an end when the window runs out. Half of this subsystem
// would be worse than none -- an addon that sees a start and never an end draws
// its dialog forever -- so the whole course is one case.
void TestEmuWorldRoster::aReadyCheckRunsItsWholeCourse() {
    const auto runtime = start(QStringLiteral(
        "local seen = {}\n"
        "for _, e in ipairs({ 'EVENT_READY_CHECK_STARTED', 'EVENT_READY_CHECK_INFO_CHANGED',\n"
        "                     'EVENT_READY_CHECK_ENDED' }) do\n"
        "  common.RegisterEventHandler(function() LogInfo(e) end, e)\n"
        "end\n"
        "assert(group.GetReadyCheckInfo() == nil, 'no poll has happened yet')\n"
        "group.StartReadyCheck()\n"
        "local info = group.GetReadyCheckInfo()\n"
        "assert(info.isInProgress, 'the poll should be running')\n"
        "assert(apitype(info.initiatorId) == 'UniqueId', apitype(info.initiatorId))\n"
        "assert(info.remainingTimeMs > 0, tostring(info.remainingTimeMs))\n"
        // The default fixture's party is the avatar plus two.
        "local count = 0\n"
        "for _ in pairs(info.members) do count = count + 1 end\n"
        "LogInfo('members ' .. count)\n"
        "group.ReportReadyCheck(true)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("EVENT_READY_CHECK_STARTED"),
                          QStringLiteral("members 3"),
                          QStringLiteral("EVENT_READY_CHECK_INFO_CHANGED")}));

    runtime->step(999);
    QCOMPARE(logOf(*runtime).size(), 3);
    runtime->step(1);
    QCOMPARE(logOf(*runtime).count(QStringLiteral("EVENT_READY_CHECK_INFO_CHANGED")), 3);
    QCOMPARE(logOf(*runtime).last(), QStringLiteral("EVENT_READY_CHECK_ENDED"));
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        group.ReportReadyCheck(false)
        local done = group.GetReadyCheckInfo()
        assert(not done.isInProgress and done.remainingTimeMs == 0)
        for i = 0, 2 do assert(done.members[i].state == READY_CHECK_READY_STATE_READY) end
    )lua")));
}

void TestEmuWorldRoster::partyMembershipAndLeadershipUseOnlyTheirOwnRoster() {
    const auto fixture = WorldFixture::fromJson(R"json({
        "avatar":{"name":"Captain"}, "target":{"name":"Visitor","player":true},
        "group":[{"name":"Healer","afk":true},{"name":"Hireling","player":false}]
    })json");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local me, uid, name = avatar.GetId(), avatar.GetUniqueId(), userMods.ToWString("Captain")
        local members = group.GetMembers()
        assert(#members == 3 and members[1].id == me)
        assert(group.IsLeader() and group.IsLeader(nil))
        for _, id in ipairs({me, uid, name}) do
            assert(group.IsLeader(id) and group.IsCreatureInGroup(id))
            assert(group.GetMemberInfo(id).uniqueId == uid)
            assert(not raid.IsLeader(id) and not raid.GetMemberInfo(id))
        end
        assert(not raid.IsLeader() and not raid.IsLeader(nil) and not raid.CanInvite())
        assert(not raid.CanLeave() and not raid.CanKick())
        raid.Leave()
        raid.StartReadyCheck()
        assert(not group.GetReadyCheckInfo())
        for i, member in ipairs(members) do
            local byIndex = group.GetMemberInfoByIndex(i)
            assert(byIndex.id == member.id and byIndex.uniqueId == member.uniqueId)
            assert(byIndex.state == member.state and byIndex.level == member.level)
            assert(byIndex.className == member.className and byIndex.isInCombat == member.isInCombat)
        end
        assert(members[2].state == GROUP_MEMBER_STATE_AFK)
        assert(members[3].state == GROUP_MEMBER_STATE_MERC and members[3].uniqueId == nil)
        for _, i in ipairs({0,4,7}) do assert(not group.GetMemberInfoByIndex(i)) end
        local other = avatar.GetTarget()
        assert(not group.IsLeader(other) and not group.GetMemberInfo(other))
        local failure, removed, changed
        common.RegisterEventHandler(function(p) failure = p end, 'EVENT_GROUP_KICK_FAILED')
        common.RegisterEventHandler(function(p) removed = p end, 'EVENT_GROUP_MEMBER_REMOVED')
        common.RegisterEventHandler(function(p) changed = p end, 'EVENT_GROUP_MEMBER_CHANGED')
        assert(group.CanKickMember() and group.CanKick() and group.CanLeave())
        group.KickMember(userMods.ToWString("Visitor"))
        assert(failure.sysReason == "ENUM_GROUP_KICK_FAILED_OTHER_PLAYER_NOT_IN_GROUP")
        assert(object.IsExist(other))
        group.KickMerc(members[3].id)
        assert(removed.id == members[3].id and removed.uniqueId == nil)
        assert(#group.GetMembers() == 2)
        group.SetLeader(members[2].uniqueId)
        assert(changed.id == members[2].id and changed.uniqueId == members[2].uniqueId)
        assert(not group.IsLeader() and not group.IsLeader(nil))
        assert(group.IsLeader(members[2].name) and not group.CanKickMember())
        group.KickMember(members[2].name)
        assert(failure.sysReason == "ENUM_GROUP_KICK_FAILED_NOT_LEADER")
        assert(#group.GetMembers() == 2 and not group.CanInvite())
        raid.Create()
        assert(not raid.IsExist())
        group.Leave()
        assert(not group.IsExist() and select('#', group.GetMembers()) == 1)
        assert(group.GetMembers() == nil and not group.GetMemberInfoByIndex(1))
        assert(not group.IsLeader() and not group.IsLeader(nil) and not group.IsLeader(uid))
        assert(not group.CanLeave() and group.CanInvite())
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldRoster::raidConversionAndLeadershipControlMembership() {
    const auto run = start(QStringLiteral(R"lua(
        local counts = {}
        for _, event in ipairs({'EVENT_GROUP_CONVERTED','EVENT_RAID_APPEARED',
                                'EVENT_RAID_DISAPPEARED','EVENT_RAID_LEADER_CHANGED'}) do
            common.RegisterEventHandler(function() counts[event] = (counts[event] or 0) + 1 end, event)
        end
        raid.CreateSmall()
        assert(raid.GetMaxGroupCount() == 2 and counts.EVENT_RAID_APPEARED == 1)
        local members = raid.GetMembers()[1]
        local me, other = members[1], members[2]
        assert(raid.IsLeader() and raid.IsLeader(nil) and raid.IsLeader(me.name))
        assert(raid.IsLeader(me.id) and raid.IsLeader(me.uniqueId))
        assert(raid.CanKick() and not raid.CanLeave())
        assert(raid.CanInvite(nil) and not raid.CanInvite(other.id))
        assert(not group.CanKick() and not group.CanLeave())
        group.Leave()
        raid.MoveMemberToGroup(other.uniqueId, 1)
        assert(not group.GetMemberInfo(other.id) and not group.IsCreatureInGroup(other.name))
        for _, id in ipairs({other.name,other.uniqueId,other.id}) do
            assert(raid.IsPlayerInAvatarsRaid(id) and not raid.IsPlayerInAvatarsRaidGroup(id))
            assert(raid.GetMemberInfo(id).uniqueId == other.uniqueId)
        end
        raid.Disband()
        assert(counts.EVENT_GROUP_CONVERTED == 2 and counts.EVENT_RAID_DISAPPEARED == 1)
        assert(not raid.IsExist() and not raid.IsLeader(me.uniqueId))
        raid.Create()
        assert(raid.IsExist() and counts.EVENT_RAID_APPEARED == 2)
        raid.StartReadyCheck()
        raid.ReportReadyCheck(true)
        assert(raid.GetReadyCheckInfo().members[0].state == READY_CHECK_READY_STATE_READY)
        local replacement = raid.GetMembers()[1][2]
        raid.ChangeLeader(replacement.uniqueId)
        assert(counts.EVENT_RAID_LEADER_CHANGED == 1)
        assert(not raid.IsLeader() and not raid.IsLeader(nil) and raid.IsLeader(replacement.name))
        assert(not raid.CanKick() and raid.CanLeave() and not raid.CanInvite())
        raid.Kick(replacement.uniqueId)
        raid.Disband()
        assert(raid.IsExist() and raid.IsPlayerInAvatarsRaid(replacement.id))
        raid.Leave()
        assert(not raid.IsExist() and not group.IsExist() and not raid.IsLeader())
        assert(counts.EVENT_RAID_DISAPPEARED == 2)
        raid.MapVarsSaveResponse(false)
    )lua"));
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(run->world()->mapVarsAnswer(), std::optional<bool>(false));
}

void TestEmuWorldRoster::partyInvitationsAndAutomaticGroups() {
    auto fixture = WorldFixture::fromJson(R"json({
        "avatar":{"name":"A"}, "target":{"name":"B","player":true}, "group":[{"name":"C"}]
    })json");
    QVERIFY(fixture);
    fixture->groupInvite.inviterName = QStringLiteral("G");
    fixture->raidInvite.inviterName = QStringLiteral("R");
    const auto run = start(QStringLiteral(R"lua(
        local ended, failed, already = 0
        local function finish() ended = ended + 1 end
        common.RegisterEventHandler(finish, 'EVENT_GROUP_INVITE_END')
        common.RegisterEventHandler(finish, 'EVENT_RAID_INVITE_END')
        common.RegisterEventHandler(function(p) failed = p end, 'EVENT_GROUP_INVITE_FAILED')
        common.RegisterEventHandler(function(p) already = p end, 'EVENT_RAID_ALREADY_IN')
        assert(raid.GetInviteInfo().invited and group.GetInviteInfo().invited)
        group.Decline()
        raid.Decline()
        assert(not group.GetInviteInfo().invited and not raid.GetInviteInfo().invited and ended == 2)
        group.Invite(avatar.GetId())
        assert(failed.sysReason == "ENUM_GROUP_INVITE_FAILED_CANT_INVITE_SELF")
        assert(userMods.FromWString(failed.name) == "A")
        group.Invite(avatar.GetTarget())
        group.InviteByName(userMods.ToWString("D"))
        raid.CreateSmall()
        assert(raid.CanInvite() and raid.CanInvite(avatar.GetTarget()))
        raid.Invite(avatar.GetTarget())
        raid.InviteByName(userMods.ToWString("D"))
        raid.Invite(raid.GetMembers()[1][2].id)
        assert(userMods.FromWString(already.declinerName) == "C")
        raid.Kick(raid.GetMembers()[1][2].uniqueId)
        assert(#raid.GetMembers()[1] == 1)
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    for (const auto party : {emu::WorldHost::Party::Group, emu::WorldHost::Party::Raid})
        QCOMPARE(run->world()->invitesSent(party),
                 QStringList({QStringLiteral("B"), QStringLiteral("D")}));

    fixture->groupAutomatic = true;
    const auto automatic = start(QStringLiteral(R"lua(
        assert(group.IsAutomatic() and not group.CanKickMember() and not group.CanKick())
        group.KickMember(group.GetMembers()[2].name)
        assert(#group.GetMembers() == 2)
        raid.Accept()
        assert(not raid.GetInviteInfo().invited)
    )lua"),
                                 *fixture);
    QVERIFY2(automatic && m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldRoster::raidCommandsRespectSeatsAndRights() {
    auto fixture = WorldFixture::fromJson(R"json({
        "avatar":{"name":"Captain"},
        "raid":[[{"name":"A"},{"name":"B"},{"name":"C"},{"name":"D"},{"name":"E"}],
                [{"name":"F"},{"name":"G"}],[]]
    })json");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local groups = raid.GetMembers()
        local a, b = groups[1][2].uniqueId, groups[1][3].uniqueId
        local f, g = groups[2][1].uniqueId, groups[2][2].uniqueId
        local changes, helpers, loot = 0, {}, {}
        common.RegisterEventHandler(function() changes = changes + 1 end, "EVENT_RAID_CHANGED")
        common.RegisterEventHandler(function(p) table.insert(helpers, p) end,
                                    "EVENT_RAID_LEADER_HELPER_CHANGED")
        common.RegisterEventHandler(function(p) table.insert(loot, p) end,
                                    "EVENT_RAID_LOOT_MASTER_CHANGED")
        raid.MoveMemberToGroup(f, 0) -- avatar plus five other members
        raid.SwapMembers(avatar.GetUniqueId(), f)
        raid.SwapMembers(a, b)
        assert(changes == 0)
        raid.SwapMembers(a, g)
        assert(raid.GetMembers()[1][2].uniqueId == g and group.GetMembers()[2].uniqueId == g)
        assert(raid.GetMembers()[2][2].uniqueId == a)
        raid.MoveMemberToGroup(b, 1)
        assert(raid.GetMembers()[2][3].uniqueId == b)
        raid.IsolateMember(f)
        assert(raid.GetMembers()[3][1].uniqueId == f and changes == 3)
        raid.AddRight(a, RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.AddRight(a, RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.AddRight(b, RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.RemoveRight(a, RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.RemoveRight(a, RAID_MEMBER_RIGHT_LEADER_HELPER)
        assert(#helpers == 3 and helpers[1].newLeaderHelper == a and helpers[3].oldLeaderHelper == a)
        assert(#raid.GetLeaderHelpers() == 1 and raid.GetLeaderHelpers()[1] == b)
        raid.AddRight(g, RAID_MEMBER_RIGHT_LOOT_MASTER)
        raid.AddRight(f, RAID_MEMBER_RIGHT_LOOT_MASTER)
        raid.RemoveRight(f, RAID_MEMBER_RIGHT_LOOT_MASTER)
        assert(#loot == 3 and not loot[1].oldLootMaster and loot[2].oldLootMaster == g)
        assert(loot[2].newLootMaster == f and loot[3].oldLootMaster == f and not loot[3].newLootMaster)
        raid.ChangeLeader(f)
        raid.SwapMembers(g, b)
        raid.MoveMemberToGroup(g, 1)
        raid.RemoveRight(b, RAID_MEMBER_RIGHT_LEADER_HELPER)
        assert(changes == 10 and #helpers == 3 and raid.GetLeader() == f)
    )lua"), *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));

    fixture->raidAutomatic = true;
    const auto automatic = start(QStringLiteral(R"lua(
        local member = raid.GetMembers()[1][2].uniqueId
        raid.ChangeLeader(member)
        raid.AddRight(member, RAID_MEMBER_RIGHT_LEADER_HELPER)
        raid.MoveMemberToGroup(member, 1)
        assert(#raid.GetLeaderHelpers() == 0 and raid.GetLeader() == avatar.GetUniqueId())
        assert(raid.GetMembers()[1][2].uniqueId == member)
        assert(raid.IsAutomatic() and not raid.CanKick())
        raid.Kick(member)
        raid.Disband()
        assert(raid.IsExist() and raid.GetMemberInfo(member))
    )lua"),
                                 *fixture);
    QVERIFY2(automatic && m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldRoster::readyCheckTimeoutAndMembership() {
    const auto runtime = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            assert(p.initiatorId == avatar.GetUniqueId())
            LogInfo("start")
        end, "EVENT_READY_CHECK_STARTED")
        common.RegisterEventHandler(function()
            LogInfo("changed " .. group.GetReadyCheckInfo().remainingTimeMs)
        end, "EVENT_READY_CHECK_INFO_CHANGED")
        group.StartReadyCheck()
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    QVERIFY(!runtime->evaluate(QStringLiteral("do group.StartReadyCheck() end")));
    auto& world = *runtime->world();
    const auto members = world.roster().withRole(emu::Role::Group);
    QCOMPARE(members.size(), std::size_t{2});
    world.despawn(members.back()->id);
    runtime->step(world.readyCheckWindowMs() - 501);
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("start"), QStringLiteral("changed 29000")}));
    QVERIFY(world.readyCheck()->inProgress);
    runtime->step(1);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        local done = group.GetReadyCheckInfo()
        assert(not done.isInProgress and done.remainingTimeMs == 0)
        assert(done.members[0].state == READY_CHECK_READY_STATE_UNKNOWN)
        assert(done.members[1].state == READY_CHECK_READY_STATE_READY and done.members[2] == nil)
        group.StartReadyCheck()
        group.ReportReadyCheck(false)
        assert(group.GetReadyCheckInfo().members[0].state == READY_CHECK_READY_STATE_NOT_READY)
    )lua")));
    world.despawn(members.front()->id);
    QVERIFY(!world.readyCheck()->inProgress);
    QVERIFY(!world.canStartReadyCheck());
}

void TestEmuWorldRoster::readyCheckHonoursLeadershipAndShortWindows() {
    auto fixture = WorldFixture::builtin();
    fixture.groupLeader = fixture.group.back().name;
    const auto member = start(QStringLiteral(R"lua(
        assert(group.GetLeader() == group.GetMembers()[3].uniqueId)
        assert(group.GetLeaderIndex() == 3)
        group.StartReadyCheck()
        assert(group.GetReadyCheckInfo() == nil)
    )lua"),
                              fixture);
    QVERIFY2(member && m_error.isEmpty(), qPrintable(m_error));
    fixture.groupLeader.clear();
    fixture.readyCheckWindowMs = 500;
    const auto leader = start(QStringLiteral("group.StartReadyCheck()"), fixture);
    QVERIFY2(leader && m_error.isEmpty(), qPrintable(m_error));
    leader->step(2000);
    QVERIFY(!leader->evaluate(QStringLiteral(R"lua(
        local done = group.GetReadyCheckInfo()
        assert(not done.isInProgress)
        for i = 0, 2 do assert(done.members[i].state == READY_CHECK_READY_STATE_UNKNOWN) end
    )lua")));
}

// The value the poll reports has to BE the constant an addon compares it
// against. The API wall mints its own number for every documented constant, so
// a subsystem that reports a value of its own would disagree with the wall.
void TestEmuWorldRoster::theReportedReadyStateIsTheDeclaredConstant() {
    const auto runtime = start(QStringLiteral(
        "group.StartReadyCheck()\n"
        "local me = avatar.GetUniqueId()\n"
        "local before, after\n"
        "for _, m in pairs(group.GetReadyCheckInfo().members) do\n"
        "  if m.uniqueId == me then before = m.state end\n"
        "end\n"
        "group.ReportReadyCheck(true)\n"
        "for _, m in pairs(group.GetReadyCheckInfo().members) do\n"
        "  if m.uniqueId == me then after = m.state end\n"
        "end\n"
        "assert(before == READY_CHECK_READY_STATE_UNKNOWN, tostring(before))\n"
        "assert(after == READY_CHECK_READY_STATE_READY, tostring(after))\n"
        "assert(READY_CHECK_READY_STATE_READY ~= READY_CHECK_READY_STATE_NOT_READY, 'collide')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// "Объектом может быть игрок, дружественный аватару, и являющийся целью
// аватара", and "при потере цели инспекция сбрасывается".
void TestEmuWorldRoster::inspectionNeedsAPlayerTargetAndEndsWithIt() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('started') end, 'EVENT_INSPECT_STARTED')\n"
        "common.RegisterEventHandler(function() LogInfo('finished') end,"
        " 'EVENT_INSPECT_FINISHED')\n"
        // The fixture's own target is a training dummy: not a player.
        "avatar.StartInspect(avatar.GetTarget())\n"
        "assert(not avatar.IsTargetInspected(), 'a dummy cannot be inspected')\n"
        // A party member can be, once selected.
        "local mate = group.GetMembers()[2].id\n"
        "avatar.SelectTarget(mate)\n"
        "avatar.StartInspect(mate)\n"
        "assert(avatar.IsTargetInspected(), 'the group member should be inspected')\n"
        // ObjectIds are interned, so `==` is the comparison; IsEqual is the
        // UniqueId's.
        "assert(avatar.GetInspectInfo().playerId == mate, 'wrong playerId')\n"
        // Selecting somebody else drops it, with the event that says so.
        "avatar.UnselectTarget()\n"
        "assert(not avatar.IsTargetInspected(), 'losing the target ends the inspection')\n"
        "assert(avatar.GetInspectInfo().playerId == nil, 'and clears the info')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("started"), QStringLiteral("finished")}));
}

// Six yes/no-or-number answers the emulator has no subsystem behind. Each is a
// fixture field, so an author testing the other branch has somewhere to say so;
// this pins both the defaults and that the field is really read.
void TestEmuWorldRoster::theWorldAnswersFromItsFixtureFields() {
    const auto defaults = start(QStringLiteral(
        "assert(avatar.IsInspectAllowed() == true, 'inspecting is allowed by default')\n"
        "assert(interaction.HasExchange() == false, 'nobody is trading')\n"
        "assert(matchMaking.CanAwayBattleEvent() == false, 'not in a battle event')\n"
        "assert(matchMaking.CanReturnToBattle() == false, 'nor returning to one')\n"
        "assert(common.IsOnPayToPlayShard() == false, 'free-to-play by default')\n"
        "assert(mission.GetMaxCharacterSceneCount() == 7, "
        "       tostring(mission.GetMaxCharacterSceneCount()))\n"
        "assert(unit.GetGearScore(avatar.GetId()) == 0, 'undressed by default')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(defaults);

    WorldFixture edited = WorldFixture::builtin();
    edited.inspectAllowed = false;
    edited.inExchange = true;
    edited.payToPlayShard = true;
    edited.maxCharacterScenes = 2;
    edited.avatar.gearScore = 4200;
    edited.avatar.soulLevel = 9;
    const auto changed = start(QStringLiteral(
        "assert(avatar.IsInspectAllowed() == false, 'the fixture forbids it')\n"
        "assert(interaction.HasExchange() == true, 'the fixture is trading')\n"
        "assert(common.IsOnPayToPlayShard() == true, 'a subscription shard')\n"
        "assert(mission.GetMaxCharacterSceneCount() == 2, 'fewer scenes')\n"
        "assert(unit.GetGearScore(avatar.GetId()) == 4200, 'the rating is the fixture\\'s')\n"
        "assert(unit.GetPlayerSoulLevel(avatar.GetId()) == 9, 'so is the soul level')\n"
        "assert(avatar.GetGearScoreInfo().currentValue == 4200, 'and the avatar card agrees')\n"),
        std::move(edited));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(changed);
}

// Slots are scarce: taking an occupied one evicts whoever had it, and the
// evicted script is told so it can clear the widgets that were showing it.
void TestEmuWorldRoster::portraitSlotsAreBookedEvictedAndBounded() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p) LogInfo('freed ' .. tostring(p.slot)) end,\n"
        "                            'EVENT_MISSION_FREE_PORTRAIT_SLOT')\n"
        "local wt = mainForm\n"
        "mission.SetPortraitBackgroundTexture(0, false, wt, avatar.GetId())\n"
        // The same unit again is not a change, so nobody is evicted.
        "mission.SetPortraitBackgroundTexture(0, false, wt, avatar.GetId())\n"
        // Somebody else in the same slot is.
        "mission.SetPortraitBackgroundTexture(0, false, wt, group.GetMembers()[2].id)\n"
        "mission.FreePortrait(0, false)\n"
        // Small portraits have their own, larger range.
        "mission.SetPortraitBackgroundTexture(15, true, wt, avatar.GetId())\n"
        "assert(not pcall(mission.SetPortraitBackgroundTexture, 4, false, wt, avatar.GetId()),\n"
        "       'slot 4 is outside the normal range')\n"
        "assert(not pcall(mission.FreePortrait, 16, true), 'slot 16 is outside the small one')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("freed 0")}));
    QVERIFY(runtime->world() != nullptr);
    // Freeing releases the slot; the small one is still booked.
    QVERIFY(!runtime->world()->portrait(0, emu::WorldHost::PortraitSize::Normal).has_value());
    QVERIFY(runtime->world()->portrait(15, emu::WorldHost::PortraitSize::Small).has_value());
}

void TestEmuWorldRoster::characterScenesRefuseAnIndexOutsideTheirRange() {
    WorldFixture two = WorldFixture::builtin();
    two.maxCharacterScenes = 2;
    const auto runtime = start(QStringLiteral(
        "mission.SetCharacterScene(0, mainForm, avatar.GetId())\n"
        "mission.SetCharacterScenePosition(0, { posX = 1.5, posY = -2.0, posZ = 0.25 })\n"
        "mission.SetCharacterSceneScaleFactor(0, 1.5)\n"
        "mission.ClearCharacterScene(1)\n"
        "assert(not pcall(mission.SetCharacterSceneScaleFactor, 2, 1.0), 'only 0 and 1 exist')\n"),
        std::move(two));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->world() != nullptr);
    const emu::WorldHost::CharacterScene* const scene = runtime->world()->characterScene(0);
    QVERIFY(scene != nullptr);
    // A scene holds a SUM: whichever kind of figure was put in it. Asking for
    // the kind is the whole check -- an optional unit could not have told a
    // creature apart from a mount skin.
    QVERIFY(std::holds_alternative<emu::SlotId>(scene->figure));
    QCOMPARE(scene->posX, 1.5);
    QCOMPARE(scene->scale, 1.5);
    QCOMPARE(runtime->world()->characterScene(2), nullptr);
}

// A fixture has no factions, so friendliness is who stands with the avatar.
void TestEmuWorldRoster::friendlinessFollowsTheRoster() {
    const auto runtime = start(QStringLiteral(
        "assert(object.IsFriend(avatar.GetId()), 'the avatar is its own friend')\n"
        "assert(object.IsFriend(group.GetMembers()[2].id), 'so is a party member')\n"
        "assert(not object.IsFriend(avatar.GetTarget()), 'the dummy is not')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

// An addon's own SendEvent goes through the client's event system and comes
// back on a later frame. Delivering it inline re-enters the sender, which is
// exactly how ModernUI's LibGS used to drain its queue before filling it.
void TestEmuWorldRoster::anAddonsOwnEventArrivesOnTheNextStep() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p) LogInfo('got ' .. tostring(p.n)) end,\n"
        "                            'SCRIPT_TEST_PING')\n"
        "assert(userMods.SendEvent == nil) common.SendEvent('SCRIPT_TEST_PING', { n = 1 })\n"
        "common.SendUserModsEvent('SCRIPT_TEST_PING', { n = 2 })\n"
        "LogInfo('sent')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("sent")}));
    runtime->step(1);
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("sent"), QStringLiteral("got 1"),
                          QStringLiteral("got 2")}));
}

// The unit readers, several of which are bound by one template and so are easy
// to get uniformly wrong. Each is asked where the fixture says yes AND where it
// says no; a batch that answered false everywhere would pass a test that only
// looked at the mob.
void TestEmuWorldRoster::unitReadersAnswerFromTheRosterAndNotUniformly() {
    const auto runtime = start(QStringLiteral(
        "local me, mob = avatar.GetId(), avatar.GetTarget()\n"
        "assert(mob, 'the default fixture has a target')\n"
        "assert(unit.GetWill(me) == 72, 'will: ' .. tostring(unit.GetWill(me)))\n"
        "assert(unit.IsGreat(me) == true, 'the avatar is Great in this fixture')\n"
        "assert(unit.IsGreat(mob) == false, 'the mob is Great')\n"
        "assert(unit.IsAggressive(mob) == true, 'the mob is not aggressive')\n"
        "assert(unit.IsAggressive(me) == false, 'the avatar is aggressive')\n"
        "assert(unit.IsTagged(mob) == true and unit.IsTaggedByMainPlayer(mob) == true, 'tag')\n"
        // A veteran rank is a record when there is one and nothing when not.
        "local rank = unit.GetVeteranRank(me)\n"
        "assert(rank and userMods.FromWString(rank.name) == 'Ветеран Лиги', 'rank')\n"
        "assert(unit.GetVeteranRank(mob) == nil, 'a mob has a veteran rank')\n"
        "local kind = ENUM_PLAYER_REGALIA_TITLE\n"
        "local titles = avatar.GetRegaliaList(kind)\n"
        "assert(kind == 0 and avatar.GetRegaliaList(0)[1] == titles[1])\n"
        "assert(avatar.GetRegaliaList(-1) == nil and avatar.GetRegaliaList(3) == nil)\n"
        "assert(#titles == 2 and apitype(titles[1]) == 'TitleId')\n"
        "assert(userMods.FromWString(titles[1]:GetInfo().name) == 'Покоритель Тэпа')\n"
        "assert(titles[1] ~= titles[2])\n"
        "local changes = 0\n"
        "common.RegisterEventHandler(function(p)\n"
        "  assert(p.playerId == me and p.type == kind)\n"
        "  changes = changes + 1\n"
        "end, 'EVENT_PLAYER_REGALIA_CHANGED')\n"
        "avatar.SetRegalia(kind, titles[2])\n"
        "assert(unit.GetPlayerRegalia(me, kind) == titles[2] and changes == 1)\n"
        "avatar.SetRegalia()\n"
        "assert(unit.GetPlayerRegalia(me, kind) == titles[2] and changes == 1)\n"
        "assert(unit.GetPlayerRegalia(me) == nil and avatar.GetRegaliaList() == nil)\n"
        "avatar.SetRegalia(kind, titles[2])\n"
        "avatar.SetRegalia(kind, nil)\n"
        "assert(unit.GetPlayerRegalia(me, kind) == nil and changes == 2)\n"
        // Equipment belongs to the avatar; nobody else's can be inspected here.
        "assert(unit.HasEquipment(me) == true, 'the avatar wears nothing')\n"
        "assert(unit.HasEquipment(mob) == false, 'the mob wears something')\n"
        "assert(unit.GetEquipmentSize(me) > 0, 'no equipment slots')\n"
        // The race is answered as the STRING form only; see unitGetRace.
        "assert(unit.GetSysRace(me) == 'ENUM_CreatureRace_HUMANOID', 'race')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// What a creature IS, beside the bars a frame redraws every tick: its guild,
// its patron, its trainer, the form it is in, and what a quest wants of it.
//
// The rule this case is really about: nothing here is a second copy of
// something the world already knows. The avatar's guild comes from the GUILD
// roster, unit.IsTrainer is "names a trainer class", unit.GetEquipmentSlotBonus
// calls itemLib.GetBonus, and the quest link is on the OBJECTIVE.
void TestEmuWorldRoster::whatACreatureIsBesideItsBars() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local me = avatar.GetId()\n"
        "local dummy = avatar.GetTarget()\n"
        "local priest, gibberling = nil, nil\n"
        "for _, member in pairs(group.GetMembers()) do\n"
        "  local name = userMods.FromWString(member.name)\n"
        "  if name == 'Лекарь' then priest = member.id end\n"
        "  if name == 'Разведчик' then gibberling = member.id end\n"
        "end\n"
        "assert(priest ~= nil and gibberling ~= nil, 'the party is not the party')\n"
        "local merchant, corpse = nil, nil\n"
        "for _, id in pairs(avatar.GetUnitList()) do\n"
        "  local name = userMods.FromWString(object.GetName(id))\n"
        "  if name == 'Торговец Ждан' then merchant = id end\n"
        "  if name == 'Волк чащи' then corpse = id end\n"
        "end\n"
        "assert(merchant ~= nil and corpse ~= nil, 'the merchant or the corpse is missing')\n"
        // The guild: the avatar's answer is the guild roster's answer.
        "local mine = unit.GetGuildInfo(me)\n"
        "assert(userMods.FromWString(mine.name) == userMods.FromWString(guild.GetName()),"
        " 'two stories about one guild')\n"
        "assert(mine.rank == guild.GetRank(guild.GetAvatarMemberId()), 'and one rank')\n"
        "assert(mine.guildId == 4711, 'the guild number the client sends')\n"
        "local hers = unit.GetGuildInfo(priest)\n"
        "assert(userMods.FromWString(hers.name) == 'Тихая Гавань', 'somebody else guild')\n"
        "assert(unit.GetGuildInfo(dummy) == nil, 'a dummy joined nothing')\n"
        // The title is a WString even when there is none.
        "assert(userMods.FromWString(unit.GetTitle(me)) == 'Покоритель Тепа', 'the title')\n"
        "assert(userMods.FromWString(unit.GetTitle(dummy)) == '', 'and the empty one')\n"
        // The trainer: one fact, two calls.
        "assert(unit.IsTrainer(merchant) == true, 'he teaches')\n"
        "assert(unit.GetTrainerClass(merchant).className == 'WARRIOR', 'and what')\n"
        "assert(unit.GetTrainerClass(merchant).manaType == MANA_TYPE_ENERGY, 'on what')\n"
        "assert(unit.IsTrainer(me) == false, 'a player teaches nobody')\n"
        "assert(unit.GetTrainerClass(dummy) == nil, 'and neither does a dummy')\n"
        // The trio, which only a gibberling is.
        "assert(unit.GetTrioInfo(me) == nil, 'a kanian is one person')\n"
        "local trio = unit.GetTrioInfo(gibberling)\n"
        "assert(userMods.FromWString(trio.name3) == 'Разведчик-младший', 'the third of them')\n"
        // The patron and its sign, out of the SAME catalogue a rune names.
        "assert(unit.GetFairyPowerBonus(me) == 180, 'what the patron is worth')\n"
        "assert(unit.GetFairyPowerBonus(dummy) == nil, 'a dummy has no patron')\n"
        "local sign = unit.GetFairyZodiacSignInfo(me)\n"
        "assert(sign.sysName == 'Zodiac_Lion' and sign.image ~= nil, 'the sign it wears')\n"
        // The mood, the form and the overtip.
        "local mood = unit.GetMoodEmoteId(me)\n"
        "assert(avatar.GetEmoteInfo(mood).sysName == 'Emote_Sit', 'the mood is an emote')\n"
        "assert(unit.GetMoodEmoteId(dummy) == nil, 'a dummy is in no mood')\n"
        "assert(apitype(unit.GetCharacterForm(me)) == 'CharacterFormId', 'the form')\n"
        "assert(unit.GetOvertipCustomView(dummy) =="
        " ENUM_MobWorld_OvertipCustomView_IMPORTANT, 'drawn as important')\n"
        "assert(unit.GetOvertipCustomView(me) =="
        " ENUM_MobWorld_OvertipCustomView_DEFAULT, 'and everyone else by default')\n"
        "assert(unit.GetOvertipTexture(dummy) ~= nil, 'the badge on it')\n"
        "assert(unit.GetOvertipTexture(me) == nil, 'which a player has not got')\n"
        // The anti-heal pool: a limit of zero IS no pool.
        "local pool = unit.GetHealAbsorbPoolInfo(dummy)\n"
        "assert(pool.healAbsorbLimit == 4000 and pool.healAbsorbFactor == 0.35, 'the pool')\n"
        "assert(unit.GetHealAbsorbPoolInfo(me) == nil, 'and nobody else has one')\n"
        // Where it stands.
        "assert(apitype(unit.GetTransport(me)) == 'number', 'the ship under the avatar')\n"
        "assert(unit.GetTransport(dummy) == nil, 'a dummy rides nothing')\n"
        "local map = unit.GetZonesMapId(me)\n"
        "assert(cartographer.GetZonesMapInfo(map).sysName == 'ZoneLeague1', 'the map')\n"
        "assert(unit.GetZonesMapId(priest) ~= nil, 'a party member has one too')\n"
        "assert(unit.GetZonesMapId(dummy) == nil, 'a mob does not, even standing on it')\n"
        // What the account has unlocked. A record ALWAYS, and an EMPTY quality
        // list on a locked slot is the documented "слот недоступен".
        "local open = unit.GetEquipmentItemSlotUnlockedQualities(me, DRESS_SLOT_HELM)\n"
        "assert(open.isFullyUnlocked == true, 'a slot nobody restricted')\n"
        "local partly = unit.GetEquipmentItemSlotUnlockedQualities(me, DRESS_SLOT_ARTIFACT3)\n"
        "assert(partly.isFullyUnlocked == false, 'this one is not')\n"
        "assert(countFromZero(partly.qualities) == 2, 'up to these qualities')\n"
        "assert(partly.qualities[0] == ITEM_QUALITY_RARE, 'the first of them')\n"
        "local shut = unit.GetEquipmentItemSlotUnlockedQualities(me, DRESS_SLOT_TABARD)\n"
        "assert(countFromZero(shut.qualities) == 0, 'and this one is shut')\n"
        // The slot bonus IS itemLib.GetBonus of whatever is worn there.
        "local worn = unit.GetEquipmentItemId(me, DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)\n"
        "local viaSlot = unit.GetEquipmentSlotBonus(me, DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)\n"
        "local viaItem = itemLib.GetBonus(worn)\n"
        "assert(viaSlot.miscStats.minDamage.base == viaItem.miscStats.minDamage.base,"
        " 'one record, two ways in')\n"
        "assert(unit.GetEquipmentSlotBonus(me, DRESS_SLOT_HAT, ITEM_CONT_EQUIPMENT) == nil,"
        " 'an empty slot gives nothing')\n"
        // What a quest wants of it -- the mob half, indexed from ZERO.
        "assert(unit.HasRelatedQuestObjectives(corpse) == true, 'a quest wants it dead')\n"
        "local wanted = unit.GetRelatedQuestObjectives(corpse)\n"
        "assert(wanted[0] ~= nil, 'this list is indexed from ZERO, unlike itemLib s')\n"
        "assert(avatar.GetQuestObjectiveInfo(wanted[0]) ~= nil, 'and the id is readable')\n"
        "assert(unit.HasRelatedQuestObjectives(corpse, wanted[0]) == true, 'that very one')\n"
        "assert(unit.HasRelatedQuestObjectives(priest) == false, 'nothing wants a healer')\n"
        "assert(unit.GetRelatedGoals(corpse) == nil, 'and no dungeon goal either')\n"
        // What may be done to it.
        // Two creatures, both usable, and CanUse true in OPPOSITE states: a
        // corpse is looted, an interlocutor is talked to.
        "assert(unit.IsUsable(corpse) == true and unit.IsUsable(merchant) == true,"
        " 'both are usable in principle')\n"
        "assert(unit.CanUse(corpse) == true, 'a corpse is looted')\n"
        "assert(unit.CanUse(merchant) == true, 'and a living NPC is talked to')\n"
        "assert(unit.CanUse(priest) == false, 'a party member is neither')\n"
        "assert(unit.CanHaveEnemy(me) == true, 'a player fights')\n"
        "assert(unit.CanHaveEnemy(merchant) == false, 'a vendor does not')\n"
        "assert(unit.IsFatalityDeath(dummy) == false, 'the dummy is not dead')\n"
        "assert(unit.IsFatalityDeath(corpse) == true, 'and the wolf is')\n"
        "assert(unit.IsRitualEnabled(me) == true, 'the ritual is open')\n"
        "assert(unit.IsRitualEnabled(dummy) == false, 'to a player only')\n"
        "assert(unit.HasBossPlate(dummy) == true, 'the special plate')\n"
        // The two ValuedObject wrappers, and the difference between them.
        "local boxed = unit.GetUnitValuedObject(dummy)\n"
        "assert(boxed:GetType() == VAL_OBJ_TYPE_CREATURE, 'a creature')\n"
        "local named = unit.GetPlayerValuedObject(object.GetName(me))\n"
        "assert(named:GetId() == avatar.GetUniqueId() and common.GetApiType(named:GetId()) == "
        "'UniqueId')\n"
        "local foreign = unit.GetPlayerValuedObject(object.GetName(me), userMods.ToWString('B'), "
        "avatar.GetUniqueId())\n"
        "assert(foreign:GetId() == avatar.GetUniqueId() and userMods.FromWString(foreign:GetShardName()) == "
        "'B')\n"
        "for _, bad in ipairs({0, 1.5, 0/0, math.huge, 1e300}) do\n"
        "  assert(unit.GetPlayerValuedObject(object.GetName(me), nil, bad) == nil)\n"
        "  assert(group.GetMemberInfo(bad) == nil)\n"
        "end\n"
        "assert(named:GetType() == VAL_OBJ_TYPE_PLAYER, 'and a player, by NAME')\n"
        "assert(named:GetId() == unit.GetPlayerValuedObject(object.GetName(me)):GetId(),"
        " 'one wrapper per player, however often it is asked for')\n"
        "local stranger = unit.GetPlayerValuedObject(userMods.ToWString('Некто'), "
        "userMods.ToWString('B'))\n"
        "assert(stranger:GetType() == VAL_OBJ_TYPE_PLAYER)\n"
        "assert(userMods.FromWString(stranger:GetText()) == 'Некто')\n"
        "assert(userMods.FromWString(stranger:GetShardName()) == 'B')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The group and the raid: one leader, one invitation, and who may give orders.
//
// Every writer here moves something a reader already answers -- the leader four
// readers ask about, the rights raid.GetMemberRights lists, the subgroup
// raid.GetMembers reports. That is the whole point: before this, the leader was
// hard-wired to the avatar and every member "held every right", so the six
// calls that change those things had nothing to change.
void TestEmuWorldRoster::patronInfoFollowsItsUnitAndItsTimers() {
    const auto fixture = WorldFixture::fromJson(R"({
        "avatar":{"patron":{"name":"Patron","description":"Description","rank":4,"level":11,
            "experience":350,"levelExperience":300,"nextLevelExperience":400,
            "isAlwaysActive":true,"remainingMs":10,"currentRankRemainingMs":40,
            "dpsBonus":15,"healBonus":12,"powerBonus":180}},
        "group":[{"name":"Member"}]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local me = avatar.GetId()
        local member = group.GetMembers()[2].id
        local info = unit.GetFairyInfo(me)
        assert(info.isExist and not unit.GetFairyInfo(member).isExist)
        assert(unit.GetFairyInfo(nil) == nil)
        assert(userMods.FromWString(info.name) == 'Patron')
        assert(userMods.FromWString(info.description) == 'Description')
        assert(info.rank == 4 and info.level == 11 and info.experience == 350)
        assert(info.levelExperience == 300 and info.nextLevelExperience == 400)
        assert(info.isAlwaysActive and info.isHungry == false and info.remainingMs == 10)
        assert(info.dpsBonus == 15 and info.healBonus == 12)
        assert(info.powerBonus == 180 and unit.GetFairyPowerBonus(me) == info.powerBonus)
        common.DelayedCall(16, function()
            local later = unit.GetFairyInfo(me)
            assert(later.remainingMs == nil and later.currentRankRemainingMs == 24)
            LogInfo('patron timers advanced')
        end)
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(16);
    QCOMPARE(saidByTheAddon(*runtime), QStringList{QStringLiteral("patron timers advanced")});
}

void TestEmuWorldRoster::theGroupAndTheRaidAreOneLeaderOneInviteAndWhoMayGiveOrders() {
    // The group half, over the shipped fixture: two members and an invitation
    // waiting to be answered.
    {
        const auto runtime = start(QStringLiteral(
            "local me = avatar.GetId()\n"
            "local priest, priestUnique = nil, nil\n"
            "for _, member in pairs(group.GetMembers()) do\n"
            "  if userMods.FromWString(member.name) == 'Лекарь' then\n"
            "    priest, priestUnique = member.id, member.uniqueId\n"
            "  end\n"
            "end\n"
            "assert(priest ~= nil, 'the healer is not in the party')\n"
            // The invitation, and the two empty strings that are NOT absence.
            "local invite = group.GetInviteInfo()\n"
            "assert(invite.invited == true, 'somebody asked')\n"
            "assert(userMods.FromWString(invite.inviterName) == 'Лучница Тайя', 'who')\n"
            "assert(userMods.FromWString(invite.inviterShardName) == 'Тенсес', 'from where')\n"
            "group.Accept()\n"
            "assert(group.GetInviteInfo().invited == false, 'answering takes it away')\n"
            "assert(userMods.FromWString(group.GetInviteInfo().inviterName) == '',"
            " 'and leaves an empty string, not nothing')\n"
            "group.Accept()\n" // "в отсутствии приглашения считается ошибкой"
            // The leader moves, and all four readers move with it.
            "assert(group.GetLeader() == avatar.GetUniqueId(), 'the avatar leads')\n"
            "assert(group.IsLeader(me) == true and group.IsLeader(priest) == false, 'and says "
            "so')\n"
            "assert(group.IsAutomatic() == false, 'a party a player put together')\n"
            "local leaders = 0\n"
            "common.RegisterEventHandler(function() leaders = leaders + 1 end, "
            "'EVENT_GROUP_LEADER_CHANGED')\n"
            "group.SetLeader(priest)\n"
            "assert(group.IsLeader(priest) == true, 'the healer leads now')\n"
            "assert(group.IsLeader(me) == false, 'and the avatar does not')\n"
            "assert(group.GetLeader() == priestUnique, 'one leader, four readers')\n"
            // ...and having given it away, the avatar may no longer give orders.
            "group.SetLeader(me)\n"
            "assert(leaders == 1)\n"
            "assert(group.IsLeader(me) == false, 'a follower cannot appoint itself')\n"
            // Inviting: refused for somebody already in the party and for the
            // avatar itself.
            "group.Invite(priest)\n"
            "group.Invite(me)\n"
            "group.InviteByName(userMods.ToWString('Кто-то посторонний'))\n"));
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    }

    // The raid half needs a raid, and the shipped fixture has none.
    const auto raid = WorldFixture::fromJson(QString::fromUtf8(R"({
        "zone": { "name": "Рейд", "subZone": "Логово" },
        "avatar": { "name": "Тестировщик", "level": 60, "health": 100, "maxHealth": 100 },
        "raid": [
            [ { "name": "Танк", "level": 60 },
              { "name": "Лекарь", "level": 60,
                "raidRights": [ "RAID_MEMBER_RIGHT_LOOT_MASTER" ] } ],
            [ { "name": "Маг", "level": 60,
                "raidRights": [ "RAID_MEMBER_RIGHT_LEADER_HELPER" ] } ],
            [ ]
        ]
    })").toUtf8().constData());
    QVERIFY(raid.has_value());
    const auto runtime = start(
        QStringLiteral(
            "local function count(list)\n"
            "  local n = 0\n"
            "  for _ in pairs(list) do n = n + 1 end\n"
            "  return n\n"
            "end\n"
            "local me = avatar.GetId()\n"
            "local groups = raid.GetMembers()\n"
            "assert(#groups == 3, 'three subgroups')\n"
            "local tank, healer, mage = nil, nil, nil\n"
            "local tankUnique, healerUnique = nil, nil\n"
            "for _, one in pairs(groups) do\n"
            "  for _, member in pairs(one) do\n"
            "    local name = userMods.FromWString(member.name)\n"
            "    if name == 'Танк' then tank, tankUnique = member.id, member.uniqueId end\n"
            "    if name == 'Лекарь' then healer, healerUnique = member.id, member.uniqueId end\n"
            "    if name == 'Маг' then mage = member.id end\n"
            "  end\n"
            "end\n"
            "assert(tank and healer and mage, 'the raid is not the raid')\n"
            // The rights, and the two lists derived from them.
            "assert(count(raid.GetMemberRights(healer)) == 1, 'the healer holds one right')\n"
            "assert(raid.GetMemberRights(healer)[RAID_MEMBER_RIGHT_LOOT_MASTER] == true, 'which')\n"
            "assert(count(raid.GetMemberRights(tank)) == 0, 'and the tank holds none')\n"
            "assert(raid.GetLootMaster() == healerUnique, 'the loot master')\n"
            "assert(#raid.GetLeaderHelpers() == 1, 'and one helper')\n"
            // Handing rights out. The loot master is ONE person, so it moves.
            "raid.AddRight(tank, RAID_MEMBER_RIGHT_LEADER_HELPER)\n"
            "assert(#raid.GetLeaderHelpers() == 2, 'two helpers now')\n"
            "raid.AddRight(tank, RAID_MEMBER_RIGHT_LOOT_MASTER)\n"
            "assert(raid.GetLootMaster() == tankUnique, 'the loot moved')\n"
            "assert(count(raid.GetMemberRights(healer)) == 0, 'and left the healer')\n"
            "raid.RemoveRight(tank, RAID_MEMBER_RIGHT_LEADER_HELPER)\n"
            "assert(#raid.GetLeaderHelpers() == 1, 'one helper again')\n"
            // Where a member stands. The avatar stays put; everyone else moves.
            "raid.MoveMemberToGroup(healer, 1)\n"
            "assert(#raid.GetMembers()[2] == 2, 'the healer joined the second group')\n"
            "raid.MoveMemberToGroup(healer, 9)\n" // "группа должна уже существовать"
            "assert(#raid.GetMembers()[2] == 2, 'and a group that is not there took nobody')\n"
            "raid.SwapMembers(healer, mage)\n"
            "assert(#raid.GetMembers()[2] == 2, 'a swap inside one group changes nothing')\n"
            "raid.SwapMembers(tank, mage)\n"
            "assert(#raid.GetMembers()[1] == 2 and #raid.GetMembers()[2] == 2, 'they traded "
            "places')\n"
            "raid.IsolateMember(mage)\n"
            "assert(#raid.GetMembers()[3] == 1, 'and the mage went off on its own')\n"
            // The leader, and the invitation this raid never sent.
            "assert(raid.IsLeader(me) == true and raid.IsAutomatic() == false, 'the avatar "
            "leads')\n"
            "raid.ChangeLeader(tank)\n"
            "assert(raid.IsLeader(tank) == true and raid.IsLeader(me) == false, 'and hands it "
            "over')\n"
            "raid.AddRight(mage, RAID_MEMBER_RIGHT_LEADER_HELPER)\n"
            "assert(#raid.GetLeaderHelpers() == 1, 'a follower gives no rights out')\n"
            "assert(raid.GetInviteInfo().invited == false, 'nobody asked this one')\n"
            "raid.Accept()\n"
            "raid.MapSaveResponse(true)\n"),
        *raid);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

} // namespace


// Saving a world EDITS the file it came from rather than writing one out from
// the fixture: the fixture is 209 structs and the file's shape is not the
// struct's, so a generated file would be a second parser to keep in step (see
// world_document.h). The two things this has to get right are that the knobs
// land in the keys the parser reads them from, and that everything else -- the
// _comment keys that make the shipped world readable above all -- comes out
// untouched.
void TestEmuWorldRoster::savingTheWorldEditsTheDocumentItCameFrom() {
    const auto runtime = start(QString());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    emu::WorldHost* const world = runtime->world();
    QVERIFY(world != nullptr);

    QFile shipped(QStringLiteral(":/emu/world_default.json"));
    QVERIFY(shipped.open(QIODevice::ReadOnly));
    const QByteArray document = shipped.readAll();
    const QJsonObject before = QJsonDocument::fromJson(document).object();
    QVERIFY(!before.isEmpty());

    world->setHealth(4200);
    world->setMana(1000);
    world->setRage(77);
    world->setPvPFlag(emu::WorldHost::PvPFlag::On);
    world->setZone(QStringLiteral("Тихая гавань"), QStringLiteral("Причал"));

    const auto edited = emu::withLiveKnobs(document, *world);
    QVERIFY2(edited.has_value(), qPrintable(edited.error_or(QString())));
    const QJsonObject after = QJsonDocument::fromJson(*edited).object();

    // The knobs, in the keys the parser reads.
    QCOMPARE(after.value(QStringLiteral("zone")).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("Тихая гавань"));
    QCOMPARE(after.value(QStringLiteral("zone")).toObject()
                 .value(QStringLiteral("subZone")).toString(),
             QStringLiteral("Причал"));
    const QJsonObject avatar = after.value(QStringLiteral("avatar")).toObject();
    QCOMPARE(avatar.value(QStringLiteral("health")).toInt(), 4200);
    QCOMPARE(avatar.value(QStringLiteral("mana")).toInt(), 1000);
    QCOMPARE(avatar.value(QStringLiteral("rage")).toInt(), 77);
    QVERIFY(avatar.value(QStringLiteral("pvpFlag")).toBool());

    // And the rest of the document is the document. Every key that was there is
    // still there, the comments included, and only the two objects the edit
    // names differ.
    QCOMPARE(after.keys(), before.keys());
    QVERIFY(before.contains(QStringLiteral("_comment")));
    QCOMPARE(after.value(QStringLiteral("_comment")), before.value(QStringLiteral("_comment")));
    for (const QString& name : before.keys())
        if (name != QLatin1String("zone") && name != QLatin1String("avatar"))
            QVERIFY2(after.value(name) == before.value(name), qPrintable(name));

    // What it cannot carry, it says. This run is a party, like the document.
    QVERIFY(emu::unsavedByWorldEdit(document, *world).isEmpty());
    // ...and when it stops being one, it says so rather than saving a file that
    // quietly describes a different world than the one on screen.
    world->createRaid();
    QVERIFY(!emu::unsavedByWorldEdit(document, *world).isEmpty());
    world->disbandRaid();

    // Read back as a world, the edit is the world that was saved.
    const auto reparsed = emu::WorldFixture::fromJson(*edited);
    QVERIFY2(reparsed.has_value(), qPrintable(reparsed.error_or(QString())));
    QCOMPARE(reparsed->zoneName, QStringLiteral("Тихая гавань"));
    QCOMPARE(reparsed->avatar.health, 4200);
}

QTEST_MAIN(TestEmuWorldRoster)
#include "test_emu_world_roster.moc"
