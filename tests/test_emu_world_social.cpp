// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: guild, social circles, services, queues and settings.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QDate>
#include <QFile>
#include <QtTest/QtTest>
#include <lua.hpp>

#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/combat_script.h"
#include "emu/event_bus.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/lua_vm.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/spell_input.h"
#include "emu/world_account.h"
#include "emu/world_chargen.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_queue.h"
#include "emu/world_rules.h"
#include "emu/world_services.h"
#include "emu/world_social.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::saidByTheAddon;

namespace {

class TestEmuWorldSocial : public QObject {
    Q_OBJECT

private slots:
    void init();
    void calendarIntervalsKeepTheirDocumentedShapes();
    void calendarClipsToUtcDaysAndMergesOverlaps();
    void lfgChecksRolesAndKeepsSearchSeparateFromDeparture();
    void lfgVoteAnswersOnlyThePendingQuestion();
    void lfgRepliesPersistUntilCancelledOrExpired();
    void queueRolesAndVisitsAreScopedToOneActivity();
    void contactsReadRatingsForPlayersOnSeparateLadders();
    void guildInvitationIsConsumedOnce();
    void guildFormationChecksTheCharter();
    void guildRecruitingRequiresAClick();
    void guildRecruitingRequiresRights();
    void sceneWritersUpdateTheSelectedFigure();
    void guildAndRaidAnswersBelongToTheirQuestion();
    void queueExitAcceptsBothIdsAndRemovesOnlyTheSelectedEvent();
    void queueExitRespectsThePartyLeader();

    void aSettingWrittenByTheAddonReadsBack();
    void theStableReportsWhatTheFixturePutInIt();
    void ridingAndFeedingChangeTheStableAndSaySo();
    void theEscManagerRefusesWhatTheClientRefuses();
    void escClosesTheTopLockAndAnUnansweredCloseIsABan();
    void theEscCloseNamesTheAddonAsGetAddonSysNameDoes();
    void theGuildRosterIsReadThroughMemberIdsNotPlayerIds();
    void aFriendListEntryIsNotThePlayerItNames();
    void mailKeepsItsIdsAndTransfersAttachmentsOnce();
    void theFourSmallServicesRememberWhatWasDoneToThem();
    void actionSlotsKeepTheObjectRatherThanItsResource();
    void aNegativeActiveBuildUsesTheFirstPanel();
    void theDiceBoardStartsOnlyWhenItIsFull();
    void workshopDiceUsesActualStacksAndRejectsDuplicateFinishes();
    void theSettingsTreeIsWalkedTheWayTheClientsOwnAddonsWalkIt();
    void fixturesCanReuseClientOptions();
    void everyOptionWriterMovesADifferentValue();
    void anActionIsACommandAndApplyIsAnOptionalBoolean();
    void aDisabledGroupLocksOnlyItsOwnSubtree();
    void theCalendarReportsItsEventsAndTheirSchedules();
    void theOrderCountsAVoteByItsWeightAndAnswersEitherWay();
    void mentorshipKeepsTheSubjectApartFromThePlayer();
    void theRebindingFlowRunsItsWholeCourse();
    void theQueuesAnswerForWhereTheAvatarStandsInThem();
    void theBattlegroundTheDungeonAndTheDominionLadder();
    void theGuildEstateIsBankTalentsBossAndHall();
    void guildWritesRespectRightsAndPublishMemberIds();
    void guildGrantsNameItemsAndMissingRightsAreDenied();
    void anAmountNoIntegerCanHoldDoesNotFlipItsSign();
    void theAccountServicesArePremiumPollsWheelsAndTheLottery();
    void lotteryPositionsExtendPastTheLastWinningTicket();
    void spouseLookupIgnoresAnNpcWithTheSameName();
    void whatABestFriendLetsTheAvatarDo();
    void theSpouseTheFamilySpellAndWhatComesOffTheExchangeTable();
    void incomingTradeUsesTheOtherSideOfTheTable();
    void tradeUsesTheSlotsItFreesAndCannotPayTwice();
    void tradeRejectsChangedStacksAndInvalidOffers();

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

void TestEmuWorldSocial::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

// A writer has to be readable back. An addon that hides the interface for a
// screenshot and restores it afterwards asks what it just did in between, and a
// setter that dropped the value would answer for a state that never happened.
void TestEmuWorldSocial::aSettingWrittenByTheAddonReadsBack() {
    const auto runtime = start(QStringLiteral(
        "assert(common.IsUIRenderEnabled() == true, 'the interface starts visible')\n"
        "common.EnableUIRender(false)\n"
        "assert(common.IsUIRenderEnabled() == false, 'the run forgot what it was told')\n"
        "common.EnableUIRender(true)\n"
        "assert(common.IsUIRenderEnabled() == true, 'and forgot again')\n"
        "common.SetLocale('en')\n"
        "assert(common.GetLocale() == 'en', 'the locale did not stick')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The stable, read the way the docs' own examples read it -- including the
// zero-based indexing, which is not a typo in the card: `mounts[0]` and
// `skins[0]` are what the examples subscript, and a one-based list would leave
// every addon that follows the documentation holding nil.
void TestEmuWorldSocial::theStableReportsWhatTheFixturePutInIt() {
    const auto runtime = start(QStringLiteral(
        "assert(mount.IsStableExist(), 'the default fixture has a stable')\n"
        "local mounts = mount.GetMounts()\n"
        "assert(mounts[0] ~= nil, 'the list is indexed from 0')\n"
        "local info = mount.GetInfo(mounts[0])\n"
        "assert(info ~= nil, 'the first mount has a card')\n"
        "assert(userMods.FromWString(info.name) == 'Боевой конь', 'name')\n"
        "assert(info.level == 4 and info.grade == 2, 'level and grade')\n"
        "assert(info.currentLevelStats.speed > 0, 'stats at this level')\n"
        "assert(info.nextLevelStats.health > info.currentLevelStats.health, 'and the next')\n"
        // An id has to work as a table key: two calls for the same mount must
        // give the SAME userdata, or every addon keying a table by it silently
        // stores each mount twice. This is the defect the combat milestone paid
        // for once with a damage meter that counted everyone double.
        "local t = {}\n"
        "t[mounts[0]] = 'stored'\n"
        "assert(t[mount.GetActive()] == 'stored', 'a mount id is not a stable key')\n"
        "assert(info.id == mounts[0], 'the card names the mount it came from')\n"
        // Skins hang off their mount, and the worn one is reported back.
        "local skins = mount.GetMountSkins(mounts[0])\n"
        "assert(skins[0] ~= nil and skins[1] ~= nil, 'two skins')\n"
        "local skin = mount.GetSkinInfo(mount.GetActiveSkin())\n"
        "assert(userMods.FromWString(skin.name) == 'Вороной', 'the worn skin')\n"
        "assert(skin.mountId == mounts[0], 'a skin knows its mount')\n"
        // The exoskeleton is one of the stable's animals that a call singles out.
        "assert(mount.GetInfo(mount.GetExoMount()).isExoMount, 'the exo mount')\n"
        // So is the metamorph, and it is a DIFFERENT animal from the exoskeleton
        // -- the two calls single out two of the stable's own mounts rather than
        // naming one special slot.
        "assert(mount.GetMetamorph() ~= nil, 'the fixture has a metamorph')\n"
        "assert(mount.GetMetamorph() ~= mount.GetExoMount(), 'one animal for both roles')\n"
        // "or nil - если у животного есть время жизни": the horse has none.
        "assert(mount.GetInfo(mounts[0]).timeTotalLeftMs == nil, 'the horse does not expire')\n"
        "assert(mount.GetInfo(mount.GetExoMount()).timeTotalLeftMs ~= nil, 'the exo does')\n"
        "local stable = mount.GetStableInfo()\n"
        "assert(stable.slotsCount >= 2 and stable.foodCount > 0, 'stable numbers')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// A writer changes the world AND announces it. Neither half is optional: an
// addon redraws its stable from the event and never from a poll, so a change
// without the event is invisible and an event without the change is a lie.
void TestEmuWorldSocial::ridingAndFeedingChangeTheStableAndSaySo() {
    const auto runtime = start(QStringLiteral(R"lua(
        local mounts = mount.GetMounts()
        local horse, exo = mounts[0], mount.GetExoMount()
        local skins = mount.GetMountSkins(horse)
        local other = mount.GetMountSkins(exo)[0]
        local events = {}
        for _, name in ipairs({"ACTIVE_MOUNT_CHANGED", "ACTIVE_MOUNT_SKIN_CHANGED",
                               "STABLE_FOOD_CHANGED", "STABLE_MOUNTS_CHANGED",
                               "STABLE_MOUNT_CHANGED", "ACTION_PROGRESS_START"}) do
            common.RegisterEventHandler(function(p)
                if name == "STABLE_MOUNT_CHANGED" then
                    assert(p.id == horse and next(p) == "id" and not next(p, "id"))
                else
                    assert(next(p) == nil)
                end
                table.insert(events, name)
            end, "EVENT_" .. name)
        end
        assert(mount.GetInfo(horse).image == nil)
        assert(mount.GetSkinInfo(other).image == nil)
        mount.Ride(exo)
        assert(mount.GetActive() == horse and mount.GetActiveSkin() == skins[1])
        assert(not pcall(mount.SetSkin, other))
        assert(not pcall(mount.SetSkin, skins[1]))
        assert(not pcall(mount.SetSkin, horse))
        mount.SetMetamorphSkin(skins[0])
        assert(mount.GetActiveSkin() == skins[1] and #events == 0)
        mount.SetSkin(skins[0])
        assert(mount.GetActiveSkin() == skins[0] and not pcall(mount.SetSkin, skins[0]))
        local food = mount.GetStableInfo().foodCount
        mount.Feed(horse, 0)
        mount.Feed(horse, -1)
        mount.Feed(exo)
        mount.Feed(horse, 1e30)
        mount.Feed(horse)
        assert(mount.GetActiveSatiation() == mount.GetStableInfo().maxSatiationTime)
        assert(mount.GetStableInfo().foodCount == food - 1)
        mount.Dismount()
        mount.Dismount()
        assert(not mount.GetActive() and not mount.GetActiveSkin())
        assert(not pcall(mount.SetSkin, skins[1]))
        assert(table.concat(events, ",") == "ACTIVE_MOUNT_SKIN_CHANGED,STABLE_FOOD_CHANGED," ..
               "STABLE_MOUNT_CHANGED,ACTIVE_MOUNT_CHANGED,ACTIVE_MOUNT_SKIN_CHANGED")
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->handlerErrors().empty());

    auto stable = WorldFixture::builtin().stable;
    stable.foodCount = 3;
    stable.mounts.front().satiationMs = 0;
    stable.maxSatiationTime = std::numeric_limits<std::int64_t>::max();
    stable.singleFeedSatiationTime = stable.maxSatiationTime / 2 + 1;
    emu::MountWorld world(std::move(stable));
    QCOMPARE(world.feed(0, 100), 2);
    QCOMPARE(world.at(0)->satiationMs, std::numeric_limits<std::int64_t>::max());
    QCOMPARE(world.feed(2, 100), 1);
    QCOMPARE(world.stable().foodCount, 0);
    QCOMPARE(world.feed(2, 1), 0);
}

// The Esc manager, reproduced for its ERRORS rather than its successes.
//
// Getting this wrong in the game bans the addon from the manager until the
// player fully exits -- reloading addons does not clear it -- so each mistake
// costs a real restart to find. Every refusal below is one the client makes, in
// the order its own reason codes run, and the point of having them here is that
// they cost nothing to hit.
void TestEmuWorldSocial::theEscManagerRefusesWhatTheClientRefuses() {
    const auto runtime = start(QStringLiteral(
        "Global('errors', {})\n"
        "common.RegisterEventHandler(function(p) table.insert(errors, p.reason) end,"
        " 'SCRIPT_ESCSEQUENCE_ERROR')\n"
        // Notifying before registering: NOTIFY_NOREG (3).
        "userMods.NotifyEscSequence(true, ESCAPE_SEQUENCE_RANK_POPUP_MENU)\n"
        "assert(errors[1] == 3, 'notify before register: ' .. tostring(errors[1]))\n"
        // Registering with NO argument: the published SampleCommon draft does
        // this, and the engine rejects it (REG, 0) -- which is why the addon
        // that copies that draft is never registered at all.
        "userMods.RegisterEscSequence()\n"
        "assert(errors[2] == 0, 'no-argument register: ' .. tostring(errors[2]))\n"
        // With the argument, it takes.
        "userMods.RegisterEscSequence(true)\n"
        "assert(#errors == 2, 'a correct registration complained')\n"
        // Twice: DOUBLE_REG (2).
        "userMods.RegisterEscSequence(true)\n"
        "assert(errors[3] == 2, 'double register: ' .. tostring(errors[3]))\n"
        // Five locks are allowed; the sixth is NOTIFY_LIMIT (5).
        "for i = 1, 5 do userMods.NotifyEscSequence(true, i) end\n"
        "assert(#errors == 3, 'five locks are within the limit')\n"
        "userMods.NotifyEscSequence(true, 6)\n"
        "assert(errors[4] == 5, 'over the limit: ' .. tostring(errors[4]))\n"
        // Releasing one never taken -- what acknowledging somebody else's CLOSE
        // looks like -- is NOTIFY_RELEASE (6).
        "userMods.NotifyEscSequence(false, 99)\n"
        "assert(errors[5] == 6, 'released what was never held: ' .. tostring(errors[5]))\n"
        // Releasing a held one is silent, and frees room for another.
        "userMods.NotifyEscSequence(false, 3)\n"
        "userMods.NotifyEscSequence(true, 7)\n"
        "assert(#errors == 5, 'a correct release/take pair complained')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The other half of the Esc manager: the key itself. Until the run had a
// keyboard for it, SCRIPT_ESCSEQUENCE_CLOSE was never sent, so the one rule
// that costs a restart to get wrong -- "must react to every CLOSE ... call
// Notify(false, rank) back" -- could not be exercised at all.
void TestEmuWorldSocial::escClosesTheTopLockAndAnUnansweredCloseIsABan() {
    const auto runtime = start(QStringLiteral(
        "Global('closes', '')\n"
        "common.RegisterEventHandler(function(p)\n"
        "  closes = closes .. p.addonName .. ':' .. tostring(p.rank) .. ';'\n"
        // Answers the popup it opened last and forgets the other one.
        "  if p.rank == 5 then userMods.NotifyEscSequence(false, p.rank) end\n"
        "end, 'SCRIPT_ESCSEQUENCE_CLOSE')\n"
        "userMods.RegisterEscSequence(true)\n"
        "userMods.NotifyEscSequence(true, 3)\n"
        "userMods.NotifyEscSequence(true, 5)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto closes = [&runtime] {
        const QByteArray probe = QByteArrayLiteral("LogInfo(closes)\n");
        static_cast<void>(runtime->vm().run(std::span<const char>(probe), "probe"));
        return saidByTheAddon(*runtime).back();
    };
    const auto bans = [&runtime] {
        return static_cast<int>(
            std::ranges::count_if(runtime->transcript(), [](const emu::LogLine& line) {
                return line.kind == emu::LogLine::Kind::Remark &&
                       line.text.startsWith(QStringLiteral("SCRIPT_ESCSEQUENCE_CLOSE"));
            }));
    };

    // The innermost lock is the highest rank, and it was answered.
    runtime->pressControlKey(emu::InputEntry::ControlKey::Escape);
    QCOMPARE(closes(), QStringLiteral("UserAddon/WorldAddon:5;"));
    QCOMPARE(bans(), 0);
    // The next Esc closes the other one, which the addon never answers: the
    // client bans it from the manager until the game restarts, and says so.
    runtime->pressControlKey(emu::InputEntry::ControlKey::Escape);
    QCOMPARE(closes(), QStringLiteral("UserAddon/WorldAddon:5;UserAddon/WorldAddon:3;"));
    QCOMPARE(bans(), 1);
    // A banned addon is told nothing more.
    runtime->pressControlKey(emu::InputEntry::ControlKey::Escape);
    QCOMPARE(closes(), QStringLiteral("UserAddon/WorldAddon:5;UserAddon/WorldAddon:3;"));
}

// The CLOSE reaches every addon, so an addon answers only its own -- and it
// tells its own by comparing the event's addonName with GetAddonSysName, the
// way ModernUI's AceGUI backend, ModernBossMod, ModernScrollingBattleText and
// ModernDamageMeter all do. The two must be the SAME spelling of the name: when
// the event said "WorldAddon" and GetAddonSysName "UserAddon/WorldAddon", this
// addon ignored its own CLOSE and the run banned it.
void TestEmuWorldSocial::theEscCloseNamesTheAddonAsGetAddonSysNameDoes() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p)\n"
        "  if p.addonName ~= common.GetAddonSysName() then return end\n"
        "  userMods.NotifyEscSequence(false, p.rank)\n"
        "  LogInfo('closed ' .. p.addonName)\n"
        "end, 'SCRIPT_ESCSEQUENCE_CLOSE')\n"
        "userMods.RegisterEscSequence(true)\n"
        "userMods.NotifyEscSequence(true, 6)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->pressControlKey(emu::InputEntry::ControlKey::Escape);
    const QStringList said = saidByTheAddon(*runtime);
    QVERIFY2(said.contains(QStringLiteral("closed UserAddon/WorldAddon")),
             qPrintable(said.join('|')));
    QVERIFY(std::ranges::none_of(runtime->transcript(), [](const emu::LogLine& line) {
        return line.kind == emu::LogLine::Kind::Remark &&
               line.text.startsWith(QStringLiteral("SCRIPT_ESCSEQUENCE_CLOSE"));
    }));
}

// A guild member id is NOT the player's id, and the card makes the difference
// explicit by carrying both -- `playerId` is nil for somebody the client cannot
// see. An emulator that answered the same id for both would let an addon key a
// table by the wrong one and never find out here.
void TestEmuWorldSocial::theGuildRosterIsReadThroughMemberIdsNotPlayerIds() {
    const auto runtime = start(QStringLiteral(
        "assert(guild.IsExist() == true, 'the default fixture has a guild')\n"
        "assert(userMods.FromWString(guild.GetName()) == 'Стальные Клыки', 'name')\n"
        "local members = guild.GetMembers()\n"
        "assert(members[1] ~= nil and members[0] == nil, 'the member list is indexed from 1')\n"
        "local count = 0\n"
        "for _ in pairs(members) do count = count + 1 end\n"
        "assert(count == 4, 'members: ' .. tostring(count))\n"
        // The avatar is an officer, not the leader -- so IsLeader must say no
        // while GetLeader still finds somebody.
        "local me = guild.GetAvatarMemberId()\n"
        "assert(me ~= nil, 'the avatar is in the guild')\n"
        "assert(guild.IsLeader() == false, 'the avatar is not the leader here')\n"
        "local boss = guild.GetLeader()\n"
        "assert(boss ~= nil and boss ~= me, 'the leader is somebody else')\n"
        "assert(guild.GetRank(boss) == 0, 'rank 0 is the top of the ladder')\n"
        "assert(guild.GetRank(me) == 1, 'the avatar is an officer')\n"
        // A member id is its own identity, and works as a table key.
        "local t = {}\n"
        "t[me] = 'stored'\n"
        "assert(t[guild.GetAvatarMemberId()] == 'stored', 'a member id is not a stable key')\n"
        "assert(me ~= avatar.GetId(), 'a member id is not the player id')\n"
        // ... but the card carries the player id too, for whoever is in the world.
        "local mine = guild.GetMemberInfo(me)\n"
        "assert(mine.playerId == avatar.GetId(), 'the card lost the player id')\n"
        "assert(userMods.FromWString(mine.name) == "
        "userMods.FromWString(object.GetName(avatar.GetId())),"
        " 'the member flagged as the avatar carries another name')\n"
        "assert(mine.authority > 0 and mine.weekAuthority > 0, 'authority over its windows')\n"
        "assert(mine.onlineStatus == 'ENUM_AvatarOnlineStatus_Online', 'status')\n"
        // Somebody offline has no player id at all.
        "local offline = guild.GetMember(userMods.ToWString('Милана'))\n"
        "assert(offline ~= nil, 'lookup by name')\n"
        "assert(guild.GetMemberInfo(offline).playerId == nil, 'an offline member has a player "
        "id')\n"
        // The leader inherits all officer rights and can also kick and withdraw funds.
        "assert(guild.GetRanksCount() == 4, 'ranks')\n"
        "assert(userMods.FromWString(guild.GetRankInfo(1).name) == 'Офицер', 'rank name')\n"
        "local mineRights, bossRights = guild.GetRights(me), guild.GetRights(boss)\n"
        "for _, right in ipairs({GUILD_MEMBER_RIGHT_RECRUIT, GUILD_MEMBER_RIGHT_MODIFY_MESSAGE,\n"
        "    GUILD_MEMBER_RIGHT_MODIFY_DESCRIPTION, GUILD_MEMBER_RIGHT_MODIFY_MEMBER_DESCRIPTION,\n"
        "    GUILD_MEMBER_RIGHT_PROMOTE_DEMOTE}) do\n"
        "    assert(mineRights[right] and bossRights[right], 'shared officer right')\n"
        "end\n"
        "for _, right in ipairs({GUILD_MEMBER_RIGHT_KICK, GUILD_MEMBER_RIGHT_GET_MONEY}) do\n"
        "    assert(bossRights[right] and not mineRights[right], 'leader right')\n"
        "end\n"
        // The news is a writer that reads back, and is cut to its own limit.
        "guild.SetMessage(userMods.ToWString('Рейд отменён.'))\n"
        "assert(userMods.FromWString(guild.GetMessage()) == 'Рейд отменён.', 'the news')\n"
        "assert(guild.GetLimits().maxGuildLoyalty == 100, 'limits')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// "идентификатор друга игрока из списка друзей (это не обычный идентификатор
// игрока)" -- the docs shout it, and the reason is the same as the guild's: your
// entry survives the character being offline, so the two are different things to
// key a table by. The two LISTS are separate identities too: entry 0 of the
// friend list is not entry 0 of the ignore list.
void TestEmuWorldSocial::aFriendListEntryIsNotThePlayerItNames() {
    const auto runtime = start(QStringLiteral(
        "assert(social.IsFriendListLoaded() == true, 'the list never loaded')\n"
        "local friends = social.GetFriendList()\n"
        "assert(friends[0] ~= nil, 'the friend list is indexed from 0')\n"
        "local n = 0\n"
        "for _ in pairs(friends) do n = n + 1 end\n"
        "assert(n == 2, 'friends: ' .. tostring(n))\n"
        // The two lists must not share identities.
        "local ignored = social.GetIgnoreList()\n"
        "assert(ignored[0] ~= friends[0], 'the two lists share an identity')\n"
        "assert(social.GetFriendInfo(ignored[0]) == nil, 'an ignore entry read as a friend')\n"
        "assert(social.GetIgnoreInfo(friends[0]) == nil, 'a friend read as an ignore entry')\n"
        // A best friend is not also a simple friend: the pair is a choice.
        "local best = social.GetFriendInfo(friends[0])\n"
        "assert(best.isBestFriend == true and best.isSimpleFriend == false, 'best friend')\n"
        "assert(best.isLogged == true and best.lastOnlineTimeMs == 0, 'online now')\n"
        "local other = social.GetFriendInfo(friends[1])\n"
        "assert(other.isBestFriend == false and other.isSimpleFriend == true, 'simple friend')\n"
        "assert(other.lastOnlineTimeMs > 0, 'offline for a while')\n"
        // Lookup by name, and ignoring answers for a name as well as an id.
        "assert(social.GetFriend(userMods.ToWString('Милана')) == friends[0], 'by name')\n"
        "assert(social.GetFriend(userMods.ToWString('Никто')) == nil, 'a stranger')\n"
        "assert(social.IsIgnored(userMods.ToWString('Спамер')) == true, 'ignored by name')\n"
        "assert(social.IsIgnored(userMods.ToWString('Милана')) == false, 'a friend is ignored')\n"
        // Writers announce themselves, and adding the same person twice does
        // not grow the list -- the client holds one entry per person.
        R"lua(
        Global("changes", 0)
        Global("socialEvents", {})
        common.RegisterEventHandler(function() changes = changes + 1 end, "EVENT_FRIEND_LIST_CHANGED")
        local function watch(event)
            common.RegisterEventHandler(function(p)
                local name = p.name and userMods.FromWString(p.name) or ""
                if event == "EVENT_AVATAR_IGNORE_ADDED" then
                    assert(userMods.FromWString(social.GetIgnoreInfo(p.id).name) == name)
                end
                table.insert(socialEvents, event .. name)
            end, event)
        end
        for _, list in ipairs({"FRIEND", "IGNORE"}) do
            for _, change in ipairs({"ADDED", "REMOVED", "LIST_CHANGED"}) do
                watch("EVENT_AVATAR_" .. list .. "_" .. change)
            end
        end
        )lua"
        "social.AddFriend(userMods.ToWString('Бранимир'), userMods.ToWString('Глава'))\n"
        "local grown = 0\n"
        "for _ in pairs(social.GetFriendList()) do grown = grown + 1 end\n"
        "assert(grown == 3, 'after adding: ' .. tostring(grown))\n"
        "assert(changes == 1, 'adding was silent')\n"
        "social.AddFriend(userMods.ToWString('Бранимир'), userMods.ToWString('снова'))\n"
        "grown = 0\n"
        "for _ in pairs(social.GetFriendList()) do grown = grown + 1 end\n"
        "assert(grown == 3, 'the same person was added twice')\n"
        "social.RemoveFriend(userMods.ToWString('Бранимир'))\n"
        "grown = 0\n"
        "for _ in pairs(social.GetFriendList()) do grown = grown + 1 end\n"
        "assert(grown == 2, 'removing by name did nothing')\n"
        R"lua(
        local name = userMods.ToWString("Бранимир")
        social.AddIgnore(name, userMods.ToWString("Реклама"))
        social.RemoveIgnore(name)
        social.RemoveIgnore(name)
        assert(changes == 2 and #socialEvents == 8)
        for index, list in ipairs({"FRIEND", "IGNORE"}) do
            local prefix = "EVENT_AVATAR_" .. list
            local start = (index - 1) * 4
            assert(socialEvents[start + 1] == prefix .. "_ADDEDБранимир")
            assert(socialEvents[start + 2] == prefix .. "_LIST_CHANGED")
            assert(socialEvents[start + 3] == prefix .. "_REMOVEDБранимир")
            assert(socialEvents[start + 4] == prefix .. "_LIST_CHANGED")
        end
        )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldSocial::mailKeepsItsIdsAndTransfersAttachmentsOnce() {
    const auto fixture = WorldFixture::fromJson(R"({
        "atMailBox":true,
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2}],
        "mail":[
            {"subject":"First","hasItems":true},
            {"subject":"Reward","money":5000,"items":[{"sysName":"A","usable":true},{"sysName":"B"}]},
            {"subject":"Overflow","money":50,"items":[{"sysName":"C"}],"returnAllowed":false}
        ]
    })");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"lua(
        mailBox.Open()
        mailBox.RequestMails(0, 3)
        local page = mailBox.GetMails()
        local a, b, c = page[0].mailId, page[1].mailId, page[2].mailId
        local first, second = page[1].items[0], page[1].items[1]
        assert(page[0].hasItems and next(page[0].items) == nil)
        assert(first and second and not page[1].flags.readByOwner)
        avatar.UseItem(first)
        avatar.OpenBox(first)
        avatar.BindItemToActionPanel(first, 7)
        assert(itemLib.GetStackInfo(first).count == 1 and not avatar.GetActionInfo(7))
        local results = {}
        local function watch(action)
            common.RegisterEventHandler(function(p)
                results[action] = p
            end, 'EVENT_MAIL_' .. action .. '_RESULT')
        end
        watch('EXTRACT_MONEY')
        watch('EXTRACT_ITEMS')
        watch('DELETE')
        watch('RETURN')
        local function check(action, id, result)
            local p = results[action]
            assert(p and p.mailId == id and p.sysResult == 'ENUM_MailServiceReply_' .. result, action)
        end
        mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_DELETE, {a})
        check('DELETE', a, 'Succeeded')
        assert(mailBox.GetMail(a) == nil and mailBox.GetMails() == nil)
        mailBox.RequestMails(0, 1)
        assert(mailBox.GetMail(b) and not mailBox.GetMail(c))
        assert(mailBox.GetMails()[0].mailId == b)
        assert(not mailBox.ExtractMailMoney(a))
        check('EXTRACT_MONEY', a, 'MailNotFound')
        assert(mailBox.ExtractMailItems(b, 1))
        check('EXTRACT_ITEMS', b, 'Succeeded')
        assert(not mailBox.ExtractMailItems(b, 1))
        check('EXTRACT_ITEMS', b, 'MailItemNotFound')
        assert(mailBox.GetMail(b).items[0] == first and not mailBox.GetMail(b).items[1])
        assert(mailBox.GetMail(b).flags.readByOwner)
        assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 0) == second)
        local before = avatar.GetMoney()
        mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_GETATTACHMENT, {b,b})
        assert(avatar.GetMoney() == before)
        mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_GETATTACHMENT_DELETE, {b})
        check('EXTRACT_MONEY', b, 'Succeeded')
        check('DELETE', b, 'Succeeded')
        assert(avatar.GetMoney() == before + 5000 and not mailBox.ExtractMailMoney(b))
        assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 1) == first)
        mailBox.RequestMails(0, 10)
        mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_GETATTACHMENT_DELETE, {c})
        assert(avatar.GetMoney() == before + 5000 and mailBox.GetMail(c).money == 50)
        check('EXTRACT_ITEMS', c, 'BagFull')
        assert(not mailBox.ReturnMailToSender(c))
        check('RETURN', c, 'CannotReturnMail')
        mailBox.Close()
        assert(not mailBox.ExtractMailMoney(c))
    )lua"),
                               *fixture);
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));

    auto overflow = *fixture;
    overflow.money = std::numeric_limits<std::int64_t>::max() - 1;
    const auto full = start(QStringLiteral(R"lua(
        mailBox.Open()
        mailBox.RequestMails(1, 1)
        local mail = mailBox.GetMails()[0]
        assert(not mailBox.ExtractMailMoney(mail.mailId))
        assert(mailBox.GetMail(mail.mailId).money == 5000)
    )lua"),
                            std::move(overflow));
    QVERIFY2(full && m_error.isEmpty(), qPrintable(m_error));

    const auto limited = WorldFixture::fromJson(R"({
        "atMailBox":true,
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2}],
        "mail":[
            {"money":75,"items":[{"sysName":"Unique","ownershipLimit":1}]},
            {"items":[{"sysName":"Unique","ownershipLimit":1}]}
        ]
    })");
    QVERIFY(limited);
    const auto batch = start(QStringLiteral(R"lua(
        mailBox.Open()
        mailBox.RequestMails(0, 2)
        local page = mailBox.GetMails()
        local a, b = page[0].mailId, page[1].mailId
        local before, result = avatar.GetMoney()
        common.RegisterEventHandler(function(p) result = p.sysResult end, 'EVENT_MAIL_EXTRACT_ITEMS_RESULT')
        mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_GETATTACHMENT, {a,b})
        assert(result == 'ENUM_MailServiceReply_OwnershipLimitExceeded', result)
        assert(avatar.GetMoney() == before and not containerLib.GetItem(ITEM_CONT_INVENTORY, 0))
        assert(not mailBox.ExtractMailItems(a, -2))
        assert(mailBox.ExtractMailItems(a, -1))
        assert(not mailBox.ExtractMailItems(b))
        assert(result == 'ENUM_MailServiceReply_OwnershipLimitExceeded')
    )lua"),
                             *limited);
    QVERIFY2(batch && m_error.isEmpty(), qPrintable(m_error));
}

// The mail box, the key bindings, the action panel and the emotes. Each is a
// list the client keeps FOR the character, and each is read and written by an
// addon drawing a panel over it -- so what matters is that they remember.
void TestEmuWorldSocial::theFourSmallServicesRememberWhatWasDoneToThem() {
    const auto runtime = start(QStringLiteral(
        // The box is a state machine, and nothing comes out of it until the
        // avatar has opened it and ASKED: "пока запрос не будет выполнен
        // заново, GetMails будет возвращать nil".
        "assert(mailBox.GetMails() == nil, 'nobody has asked the server yet')\n"
        "assert(mailBox.IsActive() == false, 'and the box is shut')\n"
        "assert(mailBox.IsInteracting() == true, 'the avatar is at the postbox')\n"
        "mailBox.RequestMails(0, 10)\n"
        "assert(mailBox.GetMails() == nil, 'a shut box has no server to ask')\n"
        "mailBox.Open()\n"
        "assert(mailBox.IsActive() == true, 'opening did not take')\n"
        "mailBox.RequestMails(0, 10)\n"
        "local mails = mailBox.GetMails()\n"
        "assert(mails ~= nil, 'the fixture put two letters in the box')\n"
        "assert(mails[0] ~= nil, 'the mail list is indexed from 0')\n"
        "assert(mailBox.GetInfo().totalMessages == 2, 'total')\n"
        "assert(mailBox.GetInfo().unreadMessages == 1, 'one is already read')\n"
        "assert(mails[0].remainingTime.d == 3, 'three days left')\n"
        // Reading changes the count, and says so.
        "Global('mailed', 0)\n"
        "common.RegisterEventHandler(function() mailed = mailed + 1 end,"
        " 'EVENT_MAILBOX_MAIL_CHANGED')\n"
        "mailBox.ExtractMailMoney(mails[0].mailId)\n"
        "assert(mailBox.GetInfo().unreadMessages == 0, 'reading did not stick')\n"
        "assert(mailed == 1, 'reading was silent')\n"
        "mailBox.ExtractMailMoney(mails[0].mailId)\n"
        "assert(mailed == 1, 'reading it twice announced twice')\n"
        // Returning a letter takes it out of the box. The remaining ids stay
        // valid but the requested page goes stale, which is what
        // EVENT_MAILBOX_CHANGED_ON_SERVER means.
        "assert(mailBox.ReturnMailToSender(mails[1].mailId) == true, 'the letter went back')\n"
        "assert(mailBox.GetMails() == nil, 'and the page went stale with it')\n"
        "mailBox.RequestMails(0, 10)\n"
        "assert(mailBox.GetInfo().totalMessages == 1, 'one letter left')\n"
        "mailBox.Close()\n"
        "assert(mailBox.IsActive() == false and mailBox.GetMails() == nil, 'shut again')\n"
        // Bindings: sections and binds, both indexed from 0.
        "local sections = binding.GetSections()\n"
        "assert(sections[0] == 'Movement', 'sections: ' .. tostring(sections[0]))\n"
        "local movement = binding.GetSection('Movement')\n"
        "assert(movement.bindNames[0] == 'MoveForward', 'bind names')\n"
        "local forward = binding.GetBind('Movement', 'MoveForward')\n"
        // A bind's keys are COMBINATIONS, and each combination is the list of
        // keys it is made of -- two levels, as the card describes them.
        "assert(userMods.FromWString(forward.keys[0][0]) == 'W', 'first key')\n"
        "assert(userMods.FromWString(forward.keys[1][0]) == 'Up', 'second combination')\n"
        "assert(binding.GetBind('Movement', 'Nothing') == nil, 'a bind that is not there')\n"
        // The action panel: occupied slots answer, empty ones answer nil.
        "assert(avatar.GetMaxActionCount() > 0, 'the panel has slots')\n"
        "assert(avatar.GetActionInfo(0) ~= nil, 'slot 0 is occupied')\n"
        "assert(avatar.GetActionInfo(2) == nil, 'slot 2 is empty')\n"
        "assert(avatar.GetActionInfo(0).type == ACTION_TYPE_SPELL, 'a spell sits in slot 0')\n"
        "assert(avatar.GetActionInfo(5).type == ACTION_TYPE_ITEM, 'an item sits in slot 5')\n"
        // Swapping moves both ways, and moving onto an empty slot moves rather
        // than refusing -- which is how a panel rearranges itself.
        "avatar.SwapActionsInActionPanel(0, 2)\n"
        "assert(avatar.GetActionInfo(2) ~= nil and avatar.GetActionInfo(0) == nil, 'swap')\n"
        "avatar.UnBindFromActionPanel(2)\n"
        "assert(avatar.GetActionInfo(2) == nil, 'unbinding did nothing')\n"
        // Emotes, indexed from 1 this time, with their slash commands.
        "local emotes = avatar.GetEmotes()\n"
        "assert(#emotes == 2, 'emotes: ' .. tostring(#emotes))\n"
        "local wave = avatar.GetEmoteInfo(emotes[1])\n"
        "assert(userMods.FromWString(wave.name) == 'Помахать', 'emote name')\n"
        "assert(userMods.FromWString(wave.aliases[1]) == '/wave', 'alias')\n"
        "assert(wave.hasMood == false, 'waving is not a mood')\n"
        "assert(avatar.GetEmoteInfo(emotes[2]).hasMood == true, 'sitting is')\n"
        // The two entry lists must not share identities.
        "assert(avatar.GetEmoteInfo(mails[1].mailId) == nil, 'a letter read as an emote')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldSocial::actionSlotsKeepTheObjectRatherThanItsResource() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers": [{"slotType":"ITEM_CONT_INVENTORY","size":2,"filled":[
            {"slot":0,"item":{"sysName":"Potion","resourceId":"Healing"}},
            {"slot":1,"item":{"sysName":"Potion","resourceId":"Healing"}}]}],
        "emotes":[{"sysName":"Wave"}], "spells":[{"sysName":"Spark"}]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local a, b = avatar.GetInventoryItemId(0), avatar.GetInventoryItemId(1)
        local resource = itemLib.GetResourceId(b)
        assert(a ~= b and itemLib.GetResourceId(a) == resource)
        local emote, spell = avatar.GetEmotes()[1], avatar.GetSpellBook()[1]
        avatar.BindItemToActionPanel(b, 7)
        avatar.BindEmoteToActionPanel(emote, 8)
        avatar.BindSpellToActionPanel(spell, 9)
        avatar.BindItemToActionPanel(resource, 7)
        avatar.BindItemToActionPanel(emote, 7)
        avatar.BindEmoteToActionPanel(b, 8)
        avatar.BindSpellToActionPanel(b, 9)
        avatar.BindMountMetamorphToActionPanel(7)
        avatar.SwapActionsInActionPanel(7, 8)
        assert(avatar.GetActionInfo(8).id == b and avatar.GetActionInfo(8).type == ACTION_TYPE_ITEM)
        assert(avatar.GetEmoteInfo(avatar.GetActionInfo(7).id).id == emote)
        assert(spellLib.GetObjectSpell(avatar.GetActionInfo(9).id) == spell)
    )"),
                               std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::aNegativeActiveBuildUsesTheFirstPanel() {
    auto fixture = WorldFixture::fromJson(R"({
        "avatar":{"className":"WARRIOR"}, "builds":{"active":-1,"unlocked":2,"count":2},
        "spells":[{"sysName":"Spark"}], "actions":[{"slot":2,"type":"ACTION_TYPE_SPELL","sysName":"Spark"}]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local class, spell = avatar.GetClass(), avatar.GetSpellBook()[1]
        assert(avatar.GetActiveBuild() == 0 and spellLib.GetObjectSpell(avatar.GetActionInfo(2).id) == spell)
        avatar.BindSpellToActionPanel(spell, 3)
        assert(type(avatar.SaveActionPanel(class, 0)) == 'string' and not avatar.SaveActionPanel(class, -1))
        avatar.SetActiveBuild(1)
        assert(not avatar.GetActionInfo(2) and not avatar.GetActionInfo(3))
        avatar.SetActiveBuild(0)
        assert(spellLib.GetObjectSpell(avatar.GetActionInfo(2).id) == spell and spellLib.GetObjectSpell(avatar.GetActionInfo(3).id) == spell)
    )"),
                               std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::workshopDiceUsesActualStacksAndRejectsDuplicateFinishes() {
    emu::ensureEmuResources();
    QFile file(QStringLiteral(":/emu/world_workshop.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto fixture = WorldFixture::fromJson(file.readAll());
    QVERIFY(fixture);
    fixture->diceValues = {6};
    const auto run = start(QStringLiteral(R"lua(
        assert(craft.DiceCraftState() == nil)
        Global("receipt", "")
        Global("failures", {})
        Global("shortages", 0)
        local function track(which)
            common.RegisterEventHandler(function(p)
                assert(apitype(p.skillId) == "SkillId")
                if which == "STATUS_CHANGED" then
                    assert(p.dices[0] == 6 and p.dices[2] == 6 and p.dices[3] == nil)
                    assert(p.isCurced == false and p.rerollsLeft == 2)
                end
                receipt = receipt .. which
            end, "EVENT_DICE_CRAFT_" .. which)
        end
        track("STATUS_CHANGED")
        track("FINISHED")
        track("CANCELED")
        common.RegisterEventHandler(function(p)
            assert(p.tool and p.skillId == avatar.GetActiveCraftingSkill())
            receipt = receipt .. (p.isInitial and "initial" or "again")
        end, "EVENT_DICE_CRAFT_PREPARED")
        common.RegisterEventHandler(function(p)
            assert(type(p.cmdType) == "string" and apitype(p.skillId) == "SkillId")
            failures[p.cmdType] = true
        end, "EVENT_DICE_CRAFT_CMD_FAILED")
        common.RegisterEventHandler(function(p)
            assert(p.skillId == avatar.GetActiveCraftingSkill())
            shortages = shortages + 1
        end, "EVENT_DICE_CRAFT_NOT_ENOUGH_COMPONENTS")
    )lua"),
                           std::move(*fixture));
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    world.openCraft();
    world.openCraft();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local function bag(n) return containerLib.GetItem(ITEM_CONT_INVENTORY, n) end
        local recipe = craft.DiceCraftGetRecipes()[0]
        local sample = avatar.GetRecipeInfo(recipe).components[1]
        assert(apitype(sample) == "number" and itemLib.GetItemInfo(sample) and sample ~= bag(2))
        assert(craft.DiceCraftRecipeIsSameItem(sample, bag(2)))
        assert(not craft.DiceCraftState().rerollsLeft)
        craft.DiceCraftPutItem(sample, 0, 1)
        assert(failures.ENUM_DiceCraftCmdType_PutItem)
        craft.DiceCraftPutItem(bag(2), 0/0, 1)
        craft.DiceCraftPutItem(bag(2), 0.5, 1)
        craft.DiceCraftPutItem(bag(2), 0, math.huge)
        assert(not craft.DiceCraftGetPlacedItems()[0])
        craft.DiceCraftPutItem(bag(2), 0, 1)
        craft.DiceCraftPutItem(bag(2), 1, 2)
        assert(not craft.DiceCraftGetPlacedItems()[1])
        craft.DiceCraftPutItem(bag(2), 1, 1)
        craft.DiceCraftPutItem(bag(5), 2, 1)
        assert(craft.DiceCraftGetCurrentRecipe() == recipe)
        assert(craft.DiceCraftState().rerollsLeft == 2)
        craft.DiceCraftUseInspiration()
        assert(not craft.DiceCraftGetInspiredRecipes()[0])
    )lua")));
    using enum emu::WorldHost::DiceCommand;
    const auto& craft = world.craft();
    QCOMPARE(craft.diceProduct().sysName, QStringLiteral("Item_GreatDraught"));
    QCOMPARE(craft.diceProduct().count, 3);
    for (int i = 0; i < 3; ++i)
        world.playDice({.command = Lock, .slot = i});
    QCOMPARE(craft.diceLockedSlots().size(), 2U);
    QVERIFY(!run->evaluate(
        QStringLiteral("local locked = craft.DiceCraftGetLockedSlots() "
                       "assert(locked[0] == 0 and locked[1] == 1 and not locked[2])")));
    const auto herb = world.inventoryItem(QStringLiteral("Item_Herb"));
    const auto tool = world.inventoryItem(world.settings().craftTool);
    QVERIFY(herb && tool);
    auto& items = world.items();
    items.find(*tool)->locked = true;
    world.playDice({.command = Reroll});
    world.playDice({.command = FinishGame});
    QCOMPARE(craft.rerollsLeft(), 2);
    items.find(*tool)->locked = false;
    items.find(*herb)->count = 1;
    world.playDice({.command = FinishGame});
    QVERIFY(craft.diceGameStarted());
    items.find(*herb)->count = 2;
    world.playDice({.command = FinishGame});
    world.playDice({.command = FinishGame});
    QVERIFY(!craft.diceGameStarted());
    QVERIFY(!items.placementOf(*herb));
    const auto output = world.inventoryItem(QStringLiteral("Item_GreatDraught"));
    QVERIFY(output);
    QCOMPARE(items.find(*output)->count, 3);
    world.cancelDice();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(receipt == "initialSTATUS_CHANGEDFINISHEDagainCANCELED", receipt)
        assert(failures.ENUM_DiceCraftCmdType_Reroll and failures.ENUM_DiceCraftCmdType_FinishGame)
        assert(shortages == 1)
        assert(craft.DiceCraftState() == nil and not avatar.GetActiveCraftingSkill())
    )lua")));
    QVERIFY(run->handlerErrors().empty());
}

// The dice mini-game has no documented Start(): DiceCraftState says inGame is
// false "если мини-игра ещё не началась (в этом состоянии можно использовать
// DiceCraftPutItem)". Filling the board is therefore the only thing that can
// begin it, and which recipe is being played is DERIVED from what was placed.
void TestEmuWorldSocial::theDiceBoardStartsOnlyWhenItIsFull() {
    const auto runtime = start(QStringLiteral(
        "local state = craft.DiceCraftState()\n"
        "assert(state.inGame == false, 'a run starts mid-game')\n"
        "assert(state.currentDicesNumber == nil, 'dice before the game')\n"
        "assert(state.rerolls == 2 and state.maxLockedDices == 2, 'the rules')\n"
        "assert(craft.DiceCraftGetItemSlotsCount() == 3, 'the board is as wide as a recipe')\n"
        "assert(craft.DiceCraftGetCurrentDices() == nil, 'dice before the game')\n"
        "assert(craft.DiceCraftGetCurrentRecipe() == nil, 'a recipe before the game')\n"
        // Indexed from 0, so # answers one less than the count -- the same trap
        // every zero-based list in this API sets.
        "local faces = craft.DiceCraftGetDiceValues()\n"
        "assert(faces[0] == 1 and faces[5] == 6 and faces[6] == nil, 'six faces, from 0')\n"
        // Two recipes, one of them with inspiration banked. The list of inspired
        // ones must not be the list of all of them.
        "local all, inspired = craft.DiceCraftGetRecipes(), craft.DiceCraftGetInspiredRecipes()\n"
        "assert(all[0] ~= nil and all[1] ~= nil and all[2] == nil, 'two recipes, from 0')\n"
        "assert(inspired[0] ~= nil and inspired[1] == nil, 'one of them is inspired')\n"
        "assert(craft.DiceCraftGetRecipeInspiration(inspired[0]) == 150, 'banked')\n"
        "assert(craft.DiceCraftGetRecipeInspiration(all[1]) == nil, 'none is nil, not zero')\n"
        "local levels = craft.DiceCraftGetInspirationLevels()\n"
        "assert(levels[0] == 150 and levels[1] == nil, 'one level, indexed from 0')\n"
        // The results: a special item when every die agrees, a default otherwise.
        "local results = craft.GetDiceCraftRecipeResults(all[0])\n"
        "assert(results.defaultItemId ~= nil, 'the consolation prize')\n"
        "assert(results.results[0].diceValue == 6, 'results are indexed from 0')\n"
        "assert(results.results[0].bonusQuantity == 1, 'unspent rolls pay a bonus')\n"
        // The recipe book is what makes the board reachable: the components are
        // named nowhere else, so an addon reads them here and puts them back.
        "local book = avatar.GetRecipeInfo(all[0])\n"
        "assert(userMods.FromWString(book.name) == 'Целебный отвар', 'the recipe')\n"
        "assert(#book.components == 3, 'three ingredients')\n"
        "assert(apitype(book.components[1]) == 'number' and "
        "itemLib.GetItemInfo(book.components[1]))\n"
        "assert(book.resultItems[0] ~= nil and book.resultItems[2] == nil, 'results from 0')\n"
        // Filling the board. Two of three is still not a game.
        "craft.DiceCraftPutItem(book.components[1], 0, 1)\n"
        "craft.DiceCraftPutItem(book.components[2], 1, 1)\n"
        "assert(craft.DiceCraftState().inGame == false, 'two of three started a game')\n"
        "assert(craft.DiceCraftGetPlacedItems()[0] ~= nil, 'the board remembers')\n"
        "assert(craft.DiceCraftGetPlacedItems()[2] == nil, 'an empty slot is absent')\n"
        // A full board that matches NO recipe still does not start one.
        "craft.DiceCraftPutItem(book.components[1], 2, 1)\n"
        "assert(craft.DiceCraftState().inGame == false, 'a board matching no recipe')\n"
        // The right third ingredient does start it.
        "craft.DiceCraftPutItem(book.components[3], 2, 1)\n"
        "assert(craft.DiceCraftState().inGame == true, 'a matching board did not start')\n"
        "assert(craft.DiceCraftGetCurrentRecipe() == all[0], 'the recipe is derived')\n"
        "local dice = craft.DiceCraftGetCurrentDices()\n"
        "assert(dice ~= nil and dice[0] ~= nil and dice[2] ~= nil, 'three dice, from 0')\n"
        "assert(craft.DiceCraftState().currentDicesNumber == 3, 'the count')\n"
        // The board locks once the dice are out.
        "craft.DiceCraftEmptySlot(0)\n"
        "assert(craft.DiceCraftGetPlacedItems()[0] ~= nil, 'the board emptied mid-game')\n"
        // Inspiration reports what is LEFT, so spending it empties the answer --
        // and "never banked" and "already spent" read the same, because the
        // card offers only the one nil.
        "craft.DiceCraftUseInspiration()\n"
        "assert(craft.DiceCraftGetRecipeInspiration(all[0]) == nil, 'inspiration outlived "
        "spending')\n"
        "assert(craft.DiceCraftGetRecipeInspiration(all[1]) == nil, 'the other was never "
        "banked')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldSocial::fixturesCanReuseClientOptions() {
    const auto empty = WorldFixture::fromJson(R"({"options":{"useDefaultPages":true,"pages":[]}})");
    QVERIFY(empty && empty->optionPages.empty());
    const auto fixture = WorldFixture::fromJson(R"({"options":{"useDefaultPages":true}})");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"lua(
        local page = options.GetPageIds()[4]
        local found = false
        for _, group in ipairs(options.GetGroupIds(page)) do
            for _, block in ipairs(options.GetBlockIds(group)) do
                for _, id in ipairs(options.GetOptionIds(block)) do
                    local info = options.GetOptionInfo(id)
                    if info.sysCustomType == "enemy_fx_transparency" then
                        assert(not found and info.valueCount == 10 and info.currentIndex == 9)
                        options.SetOptionIndex(id, 2, true)
                        assert(options.GetOptionIndex(id) == 2)
                        found = true
                    end
                end
            end
        end
        assert(found)
    )lua"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// Two addons of the corpus walk the settings tree, and they walk it differently:
// ModernUI descends the whole of it for /mui opts, while Universe reaches
// straight for page 3 and the seventh option of the first block it finds -- the
// party-to-raid switch. Both were walking an empty tree until now, and Universe
// died on `pageIds[3]` before the placeholder started answering an empty list.
void TestEmuWorldSocial::theSettingsTreeIsWalkedTheWayTheClientsOwnAddonsWalkIt() {
    const auto runtime = start(QStringLiteral(
        "options.Update()\n"
        "local pages = options.GetPageIds()\n"
        "assert(pages[0] == nil and pages[1] ~= nil, 'one-based page list')\n"
        "assert(pages[4] ~= nil and pages[5] == nil, 'four pages')\n"
        // Every level answers the collection record, and only the collections.
        "local page = options.GetCollectionInfo(pages[4])\n"
        "assert(userMods.FromWString(page.name) == 'Интерфейс', 'page 3')\n"
        "assert(page.sysCustomType == 'OptionsPageInterface', 'the page type')\n"
        "assert(page.isEnabled == true and page.isPreview == false, 'page flags')\n"
        "local groups = options.GetGroupIds(pages[4])\n"
        "assert(groups[2] ~= nil, 'two groups on the interface page')\n"
        "assert(options.GetCollectionInfo(groups[2]).isEnabled == false, 'a disabled group')\n"
        "local blocks = options.GetBlockIds(groups[1])\n"
        "assert(blocks[2] ~= nil, 'two blocks in the first group')\n"
        "local opts = options.GetOptionIds(blocks[1])\n"
        "assert(opts[7] ~= nil, 'Universe reads the seventh option of this block')\n"
        // An id of the wrong level is a question about something that does not
        // exist: the empty list, not an error and not another level's answer.
        "assert(next(options.GetGroupIds(blocks[1])) == nil, 'a block answered as a page')\n"
        "assert(options.GetCollectionInfo(opts[1]) == nil, 'an option is not a collection')\n"
        // The option record: the switch Universe is looking for, by name and by
        // its custom id, which is the other way an addon finds one.
        "local info = options.GetOptionInfo(opts[7])\n"
        "assert(info.sysCustomId == 'InterfacePartyGUIToRaidGUI', 'the wrong option')\n"
        "assert(info.dataType == UI_OPTION_DATA_BOOLEAN, 'the data type is not the constant')\n"
        "assert(info.viewType == UI_OPTION_VIEW_CHECKBOX, 'the view type')\n"
        "assert(info.valueCount == 2, 'a checkbox has two values')\n"
        "assert(next(info.values) == nil, 'a checkbox listed its values')\n"
        "assert(options.GetOptionInfo('NoSuchOption') == nil)\n"
        "assert(options.GetOptionInfo('InterfacePartyGUIToRaidGUI').sysCustomId == "
        "info.sysCustomId)\n"
        "options.SetOptionEnabled(opts[7], true, true)\n"
        "assert(options.IsOptionEnabled('InterfacePartyGUIToRaidGUI') == true)\n"
        // A listed option carries its values, indexed from 0 because
        // currentIndex indexes into them.
        "local preset = 'VideoQualityPreset'\n"
        "local presetInfo = options.GetOptionInfo(preset)\n"
        "assert(presetInfo.values[0] ~= nil and presetInfo.values[3] ~= nil, 'four values')\n"
        "assert(presetInfo.values[4] == nil, 'a fifth value')\n"
        "assert(presetInfo.valueCount == 4, 'the count follows the table')\n"
        "assert(presetInfo.values[0].stringValue == 'low', 'the symbolic value')\n"
        // The fixture set a base different from the default, which is what a
        // player who has changed a setting looks like.
        "assert(presetInfo.baseIndex == 3 and presetInfo.defaultIndex == 2, 'base vs default')\n"
        "assert(presetInfo.currentIndex == 3, 'editing starts from what is in force')\n"
        "assert(options.GetOptionInfo(preset).isRestartToApply == false, 'restart')\n"
        "local full = options.GetOptionInfo('VideoFullscreen')\n"
        "assert(full.isRestartToApply == true, 'a setting the client restarts for')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Six writers over three values and a flag. The point of the case is that no
// two of them do the same thing -- a settings screen modelled with one value per
// option would make five of them the same no-op.
void TestEmuWorldSocial::anActionIsACommandAndApplyIsAnOptionalBoolean() {
    const auto fixture = WorldFixture::fromJson(R"({"options":{"pages":[{"groups":[{"blocks":[
        {"options":[{"sysCustomId":"Button","data":"UI_OPTION_DATA_ACTION"},
                    {"sysCustomId":"Choice","values":[{"floatValue":1,"stringValue":"lo"},
                                                      {"floatValue":2,"stringValue":"hi"}]},
                    {"sysCustomId":"Flag","data":"UI_OPTION_DATA_BOOLEAN","valueCount":2}]}]}]}]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        common.RegisterEventHandler(function(p) LogInfo(p.sysCustomId) end, 'EVENT_OPTION_CHANGED')
        local page = options.GetPageIds()[1]
        for _, wrong in ipairs({0, 'false', {}}) do
            assert(not pcall(options.SetOptionIndex, 'Choice', 1, wrong))
            assert(not pcall(options.SetOptionEnabled, 'Flag', true, wrong))
            assert(options.GetOptionInfo('Choice').currentIndex == 0)
            assert(options.GetOptionInfo('Flag').currentIndex == 0)
        end
        options.SetOptionIndex('Choice', 1, false)
        local n, s = options.GetOptionValue('Choice')
        assert(options.GetOptionIndex('Choice') == 0 and n == 1 and s == 'lo')
        options.SetOptionIndex('Choice', 1, true)
        n, s = options.GetOptionValue('Choice')
        assert(options.GetOptionIndex('Choice') == 1 and n == 2 and s == 'hi')
        options.SetOptionIndex('Button', 0)
        options.Cancel(page)
        options.Apply(page)
        options.SetOptionIndex('Button', 0)
        options.Apply(page)
        options.Apply(page)
        options.SetOptionIndex('Button', 0, true)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({"Choice", "Button", "Button"}));
}

void TestEmuWorldSocial::everyOptionWriterMovesADifferentValue() {
    const auto runtime = start(QStringLiteral(
        "local heard = {}\n"
        "common.RegisterEventHandler(function(t) heard[#heard + 1] = t.sysCustomId end,\n"
        "                            'EVENT_OPTION_CHANGED')\n"
        "local id = "
        "options.GetOptionIds(options.GetBlockIds(options.GetGroupIds(options.GetPageIds()[1])[1])["
        "1])[1]\n"
        "assert(options.GetOptionInfo(id).sysCustomId == 'VideoQualityPreset')\n"
        "local function info() return options.GetOptionInfo(id) end\n"
        // Setting the edited value moves current and NOTHING else: what is in
        // force is still what was in force.
        "options.SetOptionIndex(id, 1)\n"
        "assert(info().currentIndex == 1 and info().baseIndex == 3, 'set moved the base')\n"
        // Out of range and out of kind are refused rather than clamped.
        "options.SetOptionIndex(id, 9)\n"
        "assert(info().currentIndex == 1, 'an index outside the range was taken')\n"
        "options.SetOptionIndex(id, -1)\n"
        "assert(info().currentIndex == 1, 'a negative index was taken')\n"
        "local fixed = 'InterfaceAddonsHeader'\n"
        "options.SetOptionIndex(fixed, 1)\n"
        "assert(options.GetOptionInfo(fixed).currentIndex == 0, 'a fixed option was edited')\n"
        // Cancel puts the edited value back where it was in force.
        "options.Cancel(id)\n"
        "assert(info().currentIndex == 3 and info().baseIndex == 3, 'cancel')\n"
        // Apply puts the edited value INTO force, and only then is anything told.
        "options.SetOptionIndex(id, 0)\n"
        "options.Apply(id)\n"
        "assert(info().currentIndex == 0 and info().baseIndex == 0, 'apply')\n"
        // ResetToDefault moves BOTH values, which is what makes it a third thing.
        "options.ResetToDefault(id)\n"
        "assert(info().currentIndex == 2 and info().baseIndex == 2, 'reset to default')\n"
        // Preview is a flag and nothing else, and a collection reports that one
        // of its options is being previewed.
        "local pages = options.GetPageIds()\n"
        "options.Preview(id)\n"
        "assert(info().isPreview == true, 'preview')\n"
        "assert(info().currentIndex == 2, 'preview moved a value')\n"
        "assert(options.GetCollectionInfo(pages[1]).isPreview == true, 'the page hides it')\n"
        "options.CancelPreview(id)\n"
        "assert(info().isPreview == false, 'cancel preview')\n"
        // A collection writer reaches every option under it -- here, the whole
        // sound page at once.
        "local sound = 'SoundMasterVolume'\n"
        "options.SetOptionIndex(sound, 10)\n"
        "options.Apply(pages[2])\n"
        "assert(options.GetOptionInfo(sound).baseIndex == 10, 'the page did not apply')\n"
        // Update discards pending edits but keeps both applied values.
        "options.SetOptionIndex(id, 1)\n"
        "options.Update()\n"
        "assert(info().currentIndex == 2 and info().baseIndex == 2, 'update lost the reset')\n"
        "assert(options.GetOptionInfo(sound).baseIndex == 10, 'update lost the applied "
        "volume')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // The event is what an addon redraws from, so it has to arrive -- and only
    // for the options whose value actually went into force.
    const auto after = start(QStringLiteral(
        "Global('heard', {})\n"
        "common.RegisterEventHandler(function(t) heard[#heard + 1] = t.sysCustomId end,\n"
        "                            'EVENT_OPTION_CHANGED')\n"
        "local id = "
        "options.GetOptionIds(options.GetBlockIds(options.GetGroupIds(options.GetPageIds()[1])[1])["
        "1])[1]\n"
        "assert(options.GetOptionInfo(id).sysCustomId == 'VideoQualityPreset')\n"
        "options.SetOptionIndex(id, 1)\n"
        "options.Apply(id)\n"
        "options.Apply(id)\n" // nothing moved the second time
        "LogInfo(table.concat(heard, ','))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*after), QStringList({QStringLiteral("VideoQualityPreset")}));
}

void TestEmuWorldSocial::aDisabledGroupLocksOnlyItsOwnSubtree() {
    const auto fixture = WorldFixture::fromJson(R"({"options":{"pages":[{"groups":[
        {"enabled":false,"blocks":[{"options":[{"sysCustomId":"Locked","baseIndex":1,"valueCount":2}]}]},
        {"blocks":[{"options":[{"sysCustomId":"Open","baseIndex":1,"valueCount":2}]}]}]}]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local page = options.GetPageIds()[1]
        local group = options.GetGroupIds(page)[1]
        local block = options.GetBlockIds(group)[1]
        assert(not options.GetCollectionInfo(block).isEnabled)
        assert(not options.GetOptionInfo('Locked').isEnabled)
        options.Preview(page)
        assert(options.GetOptionInfo('Open').isPreview and not options.GetCollectionInfo(group).isPreview)
        common.RegisterEventHandler(function(p) options.Update(); LogInfo(p.sysCustomId) end, 'EVENT_OPTION_CHANGED')
        options.ResetToDefault(block)
        options.ResetToDefault(page)
        assert(options.GetOptionIndex('Locked') == 1 and options.GetOptionIndex('Open') == 0)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("Open")}));
}

// The calendar is a list of events with a schedule each, and the schedule is the
// awkward part: nine kinds of interval, exactly one field of the record filled,
// and which fields that one carries decided by the kind.
void TestEmuWorldSocial::theCalendarReportsItsEventsAndTheirSchedules() {
    const auto runtime = start(QStringLiteral(
        "local events = rules.GetEvents()\n"
        "assert(events[0] ~= nil, 'the event list is indexed from 0')\n"
        "local byName = {}\n"
        "for i = 0, 15 do\n"
        "  if not events[i] then break end\n"
        "  byName[rules.GetEventInfo(events[i]).sysName] = events[i]\n"
        "end\n"
        "assert(byName['Event_HarvestFestival'], 'the festival is not in the calendar')\n"
        // A hidden event is out of the list until it is asked for by name.
        "assert(byName['Event_InternalSale'] == nil, 'a hidden event was listed')\n"
        "local hidden = rules.GetEvents(true)\n"
        "local hiddenCount = 0\n"
        "for i = 0, 15 do if hidden[i] then hiddenCount = hiddenCount + 1 end end\n"
        "assert(hiddenCount == 4, 'hidden events: ' .. tostring(hiddenCount))\n"
        "assert(rules.GetEventBySysName('Event_InternalSale') == nil, 'found while hidden')\n"
        "assert(rules.GetEventBySysName('Event_InternalSale', true) ~= nil, 'and not when asked')\n"
        // The record, and the two ids it keeps apart.
        "local info = rules.GetEventInfo(byName['Event_HarvestFestival'])\n"
        "assert(common.GetApiType(info.resourceId) == 'RuleId', 'the resource behind it')\n"
        "assert(info.id == byName['Event_HarvestFestival'], 'and the event itself')\n"
        "assert(info.types[RULE_TYPE_HOLYDAY] == true, 'the types are keys, not a list')\n"
        "assert(info.types[RULE_TYPE_SINGLE] == nil, 'a type it does not have')\n"
        "assert(info.zonesMapId == cartographer.GetZonesMapId('ZoneLeague1'), 'where it happens')\n"
        "assert(info.location ~= nil and info.location.position.posX == 1180, 'where it starts')\n"
        "assert(info.reward.money == 5000, 'the reward')\n"
        "local counter = rules.GetEventCounter(info.id)\n"
        "assert(counter.value == 4 and counter.limit == 10, 'the counter')\n"
        "assert(rules.GetEventByRuleId(info.resourceId) == info.id, 'by rule id')\n"
        // The schedule: two intervals of different kinds, each filling exactly
        // one field of its record.
        "local intervals = rules.GetEventTimeIntervals(info.id)\n"
        "assert(intervals[0] ~= nil and intervals[1] ~= nil, 'two intervals, from 0')\n"
        "assert(intervals[0].daily ~= nil, 'the first is daily')\n"
        "assert(intervals[0].weekly == nil, 'and only daily')\n"
        "assert(intervals[0].daily.start.hour == 18, 'when it starts')\n"
        "assert(intervals[0].daily.start.day == nil, 'a daily interval named a day')\n"
        "assert(intervals[1].weekly.start.day == 6, 'the weekly one names a day of the week')\n"
        // The notification the HUD draws it with.
        "local note = rules.GetNotificationInfo(info.id)\n"
        "assert(note.type == ENUM_RuleNotificationType_Chest, 'the constant, not a number')\n"
        "assert(note.sysType == 'ENUM_RuleNotificationType_Chest', 'and its name')\n"
        // The lamp, and the roll that spends a try on it.
        "local lamps = rules.GetWishmasterMultiplyingInfos()\n"
        "assert(lamps[0] ~= nil and lamps[0].stepsLeft == 2, 'two tries left')\n"
        "rules.WishmasterRollMultiplying(lamps[0].resourceId)\n"
        "assert(rules.GetWishmasterMultiplyingInfos()[0].stepsLeft == 1, 'a try was not spent')\n"
        // And the billing bonus, whose unused limit arrives only on request.
        "local bonuses = rules.BillingInfoGetBonuses()\n"
        "assert(bonuses[0] ~= nil, 'one bonus on the account')\n"
        "assert(rules.BillingInfoGetBonusInfo(bonuses[0]).limitUnused == nil, 'not asked yet')\n"
        "rules.BillingInfoUpdate()\n"
        "local filled = rules.BillingInfoGetBonusInfo(bonuses[0])\n"
        "assert(filled.limitUnused == 10000, 'the unused limit after asking')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The Order's one piece of state is the vote, and the vote is worth the
// avatar's WEIGHT rather than one -- which is the whole reason the weight is
// reported at all. A refusal is an answer too, and arrives as the same event.
void TestEmuWorldSocial::theOrderCountsAVoteByItsWeightAndAnswersEitherWay() {
    const auto runtime = start(QStringLiteral(
        "Global('answers', {})\n"
        "common.RegisterEventHandler(function(t)\n"
        "  answers[#answers + 1] = tostring(t.isOk) .. ':' .. t.result\n"
        "end, 'EVENT_ORDER_VOTE_ANSWER')\n"
        "assert(order.GetMainPlayerOrder() == 1, 'the avatar is in the second order')\n"
        "assert(order.IsOrderAvailable() == false, 'already in one')\n"
        "assert(order.GetOrderInfo(1).sysName == 'Order_Storm', 'which one')\n"
        "assert(order.GetOrderInfo(2).isAvailable == false, 'a closed order')\n"
        "assert(order.GetOrderStats().orderTopPosition == 7, 'where it stands')\n"
        "assert(order.GetMainPlayerVoteWeight() == 3, 'the weight of a vote')\n"
        "assert(order.CanVote() == true, 'the vote has not been spent')\n"
        // The bonuses: one already in force (disabled), two up for the vote.
        "local list = order.GetBonusVoitingList()\n"
        "assert(list[0] ~= nil and list[2] ~= nil, 'three bonuses, from 0')\n"
        "assert(common.GetApiType(list[0].id) == 'OrderBonusId', 'the bonus id kind')\n"
        "assert(list[0].image ~= nil, 'a bonus with no icon to draw')\n"
        "assert(order.GetOrderBonus() == list[0].id, 'the one in force today')\n"
        "assert(order.GetVotedBonuses()[0] == list[0].id, 'and it is the voted one')\n"
        // A vote for a bonus already in force is refused, and says so.
        "order.SendBonusVotes({ list[0].id })\n"
        "assert(order.CanVote() == true, 'a refused vote was spent')\n"
        // Too many at once is refused as well: the ceiling is two.
        "order.SendBonusVotes({ list[1].id, list[2].id, list[1].id })\n"
        "local before = order.GetBonusVoitingList()[1].voteCount\n"
        "order.SendBonusVotes({ list[1].id, list[2].id })\n"
        "local counted = order.GetBonusVoitingList()[1].voteCount\n"
        "assert(counted == before + 3, 'the vote was not worth its weight')\n"
        "assert(order.CanVote() == false, 'the vote outlived being cast')\n"
        "LogInfo(table.concat(answers, '|'))\n"
        // The ladders, and the event each is scored on.
        "local sections = order.GetPrestigeSections()\n"
        "assert(sections[0] ~= nil, 'one prestige section')\n"
        "local top = order.GetAchievements(sections[0].raitingEventId)\n"
        "assert(top.mainPlayerAchievement == 1240, 'the avatar own score')\n"
        "assert(top[1] ~= nil and top[2] ~= nil, 'the rows are indexed from 1')\n"
        "assert(top[2].isMainPlayer == true, 'the avatar is the second row')\n"
        "local previous = order.GetPreviousAchievementTop(sections[0].raitingEventId)\n"
        "assert(userMods.FromWString(previous.name) == 'Ярослав', 'last season leader')\n"
        "local date = order.GetSeasonStartDate()\n"
        "assert(date.m == 8 and date.month == 7, 'the month, both ways round')\n"
        "assert(date.sysMonth == 'ENUM_Month_August', 'and by name')\n"
        // Leaving gives up the order, the standing and the vote.
        "order.LeaveOrder()\n"
        "assert(order.GetMainPlayerOrder() == nil, 'still in an order after leaving')\n"
        "assert(order.GetOrderStats() == nil, 'standing outlived the membership')\n"
        "assert(order.IsOrderAvailable() == true, 'and one can be joined again')\n"
        "order.SetMainPlayerOrder(0)\n"
        "assert(order.GetMainPlayerOrder() == 0, 'joining the first order')\n"
        "order.SetMainPlayerOrder(2)\n"
        "assert(order.GetMainPlayerOrder() == 0, 'a second join was accepted')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("false:bonus is not up for a vote|"
                                         "false:wrong number of bonuses|true:ok")}));
}

// Mentorship carries TWO identities for one human being: the subject of the
// relation, which outlives the session, and the creature in the world, which
// does not. Everything else here follows from keeping those apart.
void TestEmuWorldSocial::mentorshipKeepsTheSubjectApartFromThePlayer() {
    const auto runtime = start(QStringLiteral(
        "local me = mentor.GetManagerInfo()\n"
        "assert(me.mentorId ~= nil, 'the avatar is a mentor')\n"
        "assert(me.apprenticeMentorId == nil, 'and is nobody apprentice')\n"
        "assert(me.mentorFlag == true and me.canBeApprentice == false, 'the flags')\n"
        "local pupils = mentor.GetApprentices(me.mentorId)\n"
        "assert(pupils[0] ~= nil and pupils[1] ~= nil, 'two apprentices, from 0')\n"
        "assert(pupils[2] == nil, 'a third apprentice')\n"
        // The one who is online has a creature; the one who is not has none, and
        // both still have everything the offline record carries.
        "local online, offline = nil, nil\n"
        "for i = 0, 1 do\n"
        "  local info = mentor.GetPlayerInfo(pupils[i])\n"
        "  if info.isOnline then online = info else offline = info end\n"
        "end\n"
        "assert(online and offline, 'one of each was expected')\n"
        "assert(online.playerId ~= nil, 'an online apprentice with no creature')\n"
        "assert(object.GetName(online.playerId) ~= nil, 'and the id does not resolve')\n"
        "assert(offline.playerId == nil, 'an offline apprentice reported a creature')\n"
        "assert(userMods.FromWString(offline.offlineInfo.name) == 'Новобранец', 'who')\n"
        "assert(offline.offlineInfo.level == 12, 'the level is known offline')\n"
        "assert(offline.offlineInfo.startTime.y == 2026, 'when the teaching started')\n"
        "assert(offline.canRefuse == true, 'an apprentice of the avatar')\n"
        "assert(offline.mentorId == me.mentorId, 'whose apprentice')\n"
        // The rewards belong to the apprentice, not to the mentor.
        "local pay = mentor.GetPlayerReward(pupils[0])\n"
        "assert(pay.moneyPercent == 10, 'the share of what they earn')\n"
        "assert(mentor.GetPlayerReward(me.mentorId) == nil, 'a mentor pays nobody')\n"
        // The cooldowns, and what they refuse.
        "local now = mentor.GetCooldownsInfo()\n"
        "assert(now.apprenticeRefuseRemainingMs > 0, 'the refusal is on cooldown')\n"
        "assert(mentor.GetPredictedCooldownsInfo().mentorFlagRemainingMs == 1800000, 'predicted')\n"
        "mentor.RefuseApprentice(pupils[0])\n"
        "local stillThere = mentor.GetApprentices(me.mentorId)\n"
        "assert(stillThere[1] ~= nil, 'the cooldown did not stop the refusal')\n"
        // The message is the mentor's own, and only a mentor may set one.
        "assert(mentor.GetMessage(me.mentorId) ~= nil, 'the mentor message')\n"
        "mentor.SetMessage(userMods.ToWString('Новое сообщение'))\n"
        "assert(userMods.FromWString(mentor.GetMessage(me.mentorId)) == 'Новое сообщение',\n"
        "       'the message did not stick')\n"
        "assert(userMods.FromWString(mentor.GetMessage(pupils[0])) == '', 'a pupil has none')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

// The rebinding flow is a state machine with a key the run has no keyboard for:
// the fixture (or the dock) delivers the key, and everything around it -- the
// listening state, the conflict, the three ways to end an edit -- is real.
void TestEmuWorldSocial::theRebindingFlowRunsItsWholeCourse() {
    const auto runtime = start(QStringLiteral(
        "local sections = binding.GetSections()\n"
        "assert(sections[0] ~= nil, 'the sections are indexed from 0')\n"
        "local section = binding.GetSection(sections[0])\n"
        "assert(section.bindNames[0] ~= nil, 'the binds of a section')\n"
        "local bind = binding.GetBind(sections[0], section.bindNames[0])\n"
        "assert(bind.sysName == section.bindNames[0], 'the bind answers for itself')\n"
        "assert(binding.IsWaitingRebind() == false, 'listening before being asked')\n"
        "assert(binding.HasRebind() == false, 'a key before any was pressed')\n"
        "assert(binding.GetRebindKey() == nil, 'and no key to name')\n"
        "assert(binding.GetRebindConflict().isConflict == false, 'a conflict out of nowhere')\n"
        "binding.StartRebind(sections[0], section.bindNames[0], 0)\n"
        "assert(binding.IsWaitingRebind() == true, 'the UI is not listening')\n"
        "assert(binding.HasRebind() == false, 'a key arrived by itself')\n"
        // Cancelling puts it back, and nothing was written.
        "binding.CancelRebind()\n"
        "assert(binding.IsWaitingRebind() == false, 'cancel left it listening')\n"
        // A bind the sections do not have is refused rather than accepted into a
        // session that could never end.
        "binding.StartRebind('NoSuchSection', 'NoSuchBind', 0)\n"
        "assert(binding.IsWaitingRebind() == false, 'listening on a bind that is not there')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // The key itself comes from outside Lua, exactly as it does in the client.
    emu::ServiceWorld& services = runtime->world()->services();
    QVERIFY(services.startRebind(QStringLiteral("Movement"), QStringLiteral("MoveBack"), 0));
    QVERIFY(services.deliverRebindKey(QStringLiteral("W")));
    const auto after = QStringLiteral(
        "assert(binding.HasRebind() == true, 'the key did not arrive')\n"
        "assert(binding.GetRebindKey() == 'W', 'the wrong key arrived')\n"
        "local conflict = binding.GetRebindConflict()\n"
        "assert(conflict.isConflict == true, 'W is already on another bind')\n"
        "assert(conflict.sysBind == 'MoveForward', 'conflict: ' .. tostring(conflict.sysBind))\n"
        "binding.ApplyRebind()\n"
        "assert(binding.HasRebind() == false, 'applying left the key waiting')\n"
        "local keys = binding.GetBind('Movement', 'MoveBack').keys\n"
        "assert(userMods.FromWString(keys[0][0]) == 'W', 'the key was not written')\n"
        // Cancel goes back to the last Apply, ResetToDefault to what the client
        // shipped with -- two different places, which is why both exist.
        "binding.Cancel()\n"
        "local back = binding.GetBind('Movement', 'MoveBack').keys\n"
        "assert(userMods.FromWString(back[0][0]) == 'S', 'cancel kept the edit')\n");
    const QByteArray utf8 = after.toUtf8();
    const auto ran = runtime->vm().run(std::span<const char>(utf8),
                                       "rebind");
    QVERIFY2(ran.has_value(), qPrintable(ran ? QString() : ran.error().message));
}

// The queues: an event list that arrives only once somebody listens, a battle
// the avatar is not in, and an LFG search that can be joined and left. The
// state machine is what a panel draws, and every one of its branches is real.
void TestEmuWorldSocial::theQueuesAnswerForWhereTheAvatarStandsInThem() {
    const auto runtime = start(QStringLiteral(
        // "получение информации ... включено и информация уже получена": until
        // an addon listens there is no list, which is what the client does too.
        "assert(matchMaking.IsEventListValid() == false, 'a list before listening')\n"
        "assert(matchMaking.GetEvents() == nil, 'and events with it')\n"
        "matchMaking.ListenEvents(true)\n"
        "assert(matchMaking.IsEventListValid() == true, 'listening changed nothing')\n"
        "local events = matchMaking.GetEvents()\n"
        "assert(events[0] == nil and #events == 3, 'three events, from 1')\n"
        "local byName = {}\n"
        "for i = 1, 3 do byName[matchMaking.GetEventInfo(events[i]).name] = events[i] end\n"
        "local raid = nil\n"
        "for i = 1, 3 do\n"
        "  if matchMaking.IsRaid(events[i]) then raid = events[i] end\n"
        "end\n"
        "assert(raid ~= nil, 'no raid among the events')\n"
        "local info = matchMaking.GetEventInfo(raid)\n"
        "assert(userMods.FromWString(info.name) == 'Дворец Садрок', 'which raid')\n"
        "assert(common.GetApiType(info.resourceId) == 'InstancedEventResourceId', 'resource "
        "kind')\n"
        "assert(common.GetApiType(info.category) == 'InstancedEventCategoryId', 'category kind')\n"
        "assert(info.mechanicsType == ENUM_MatchMakingMechanicsType_UNKNOWN, 'mechanics')\n"
        "assert(info.difficultyMode == ENUM_LFGEventDifficulty_Hard, 'difficulty')\n"
        "assert(info.sysDifficultyMode == 'ENUM_LFGEventDifficulty_Hard', 'and by name')\n"
        "assert(info.eventType == 'lfgRaid', 'the event type is a raid')\n"
        "assert(type(info.eventTypeInfo) == 'table', 'and its details')\n"
        "assert(info.capacity == 24, 'how many fit')\n"
        "assert(info.startTimes[0].weekly ~= nil, 'a weekly start')\n"
        "assert(info.startTime.weekly.day == 2, 'which day')\n"
        "assert(info.weeklyVisits == 0 and info.todayVisits == nil, 'the visits it knows')\n"
        "assert(info.isAvatarJoined == false, 'queued for the raid')\n"
        "assert(matchMaking.IsPvE(raid) == true, 'a PvE raid')\n"
        "assert(matchMaking.IsFreePass(raid) == false, 'the raid needs a key')\n"
        // The queue the avatar IS standing in, and leaving it.
        "assert(matchMaking.IsAvatarJoinedAnyEvent() == true, 'standing in no queue')\n"
        "assert(matchMaking.IsAvatarJoinedAnySpecificEvent(false) == true, 'a PvP queue')\n"
        "assert(matchMaking.IsAvatarJoinedAnySpecificEvent(true) == false, 'a PvE queue')\n"
        "local bg = nil\n"
        "for i = 1, 3 do\n"
        "  if matchMaking.GetEventInfo(events[i]).isAvatarJoined then bg = events[i] end\n"
        "end\n"
        "assert(bg ~= nil, 'nothing is queued for')\n"
        "matchMaking.LeaveInstancedEventQueue(bg)\n"
        "assert(matchMaking.IsAvatarJoinedAnyEvent() == false, 'leaving the queue')\n"
        // The battle: the avatar is not in one, so every question about it says
        // so rather than answering for a battle that is not happening.
        "assert(matchMaking.IsAvatarInMatchMakingEvent() == false, 'in a battle')\n"
        "assert(matchMaking.GetCurrentBattleInfo() == nil, 'and it has an info record')\n"
        "assert(matchMaking.CanAwayBattleEvent() == false, 'can step out of nothing')\n"
        "assert(matchMaking.CanReturnToBattle() == false, 'and back into it')\n"
        "assert(matchMaking.IsEventProgressExist() == false, 'progress without a battle')\n"
        // The requirements list, which is what a panel draws when it refuses.
        "local gate = matchMaking.GetJoinRequirements(info.resourceId)\n"
        "assert(gate.requirements[0].success == true, 'the first condition')\n"
        "assert(gate.requirements[1].success == false, 'and the one that fails')\n"
        "assert(gate.requirements[1].sysCause == 'ENUM_ActionFailCause_Cooldown', 'why')\n"
        // The reward, shared verbatim with lfgLib.
        "local prize = matchMaking.GetEventReward(raid)\n"
        "assert(prize.money == 40000 and prize.mandatoryItemsCount == 3, 'the reward')\n"
        "assert(prize.currencies[0].value == 250, 'the alternative currency')\n"
        "assert(prize.unlocks[1] ~= nil, 'the unlocks are indexed from 1')\n"
        // The ladder.
        "assert(matchMaking.IsRatingPvPScoreAvailable() == true, 'the ladder')\n"
        "local score = matchMaking.GetRatingPvPScoreByUnitId(ENUM_RatingArenaType_3x3,\n"
        "                                                    avatar.GetId())\n"
        "assert(score.currentSeason.wins == 27, 'this season')\n"
        "assert(score.lastSeason.score == 1520, 'and the last one')\n"
        "assert(score.currentSeason.difficulty.name ~= nil, 'the difficulty')\n"
        // lfgLib: destinations, roles, and a search that starts and stops.
        "assert(lfgLib.IsAvailable() == true, 'LFG is not available')\n"
        "local places = lfgLib.GetDestinations()\n"
        "assert(places[1] ~= nil and places[2] ~= nil, 'two destinations, from 1')\n"
        "assert(common.GetApiType(places[1]) == 'LfgDestinationId', 'destination kind')\n"
        "local roles = lfgLib.GetRoles()\n"
        "assert(roles[1] == ENUM_LFGRole_Tank, 'the roles are indexed from 1')\n"
        "assert(lfgLib.IsRoleAvailable(ENUM_LFGRole_Healer).success == true, 'a role')\n"
        "assert(lfgLib.GetCurrentDestination() == nil, 'searching before being asked')\n"
        "lfgLib.Join(places[1], { ENUM_LFGRole_DamageDealer })\n"
        "assert(lfgLib.GetCurrentDestination() == places[1], 'the search did not start')\n"
        "local mine = matchMaking.GetMembersRoles()\n"
        "assert(mine[1].role == ENUM_LFGRole_DamageDealer, 'the role signed up with')\n"
        "lfgLib.Leave()\n"
        "assert(lfgLib.GetCurrentDestination() == nil, 'leaving the search')\n"
        // The second destination refuses departure, and says why.
        "assert(lfgLib.IsDepartAvailable(places[2]) == false, 'the astral sector let us go')\n"
        "local why = lfgLib.GetDepartRequirements(places[2])\n"
        "assert(why.requirements[0].success == false, 'and gave no reason')\n"
        "assert(lfgLib.IsFreePass(places[1]) == false, 'deprecated free pass')\n"
        "local timers = lfgLib.GetDestinationTimers(places[1])\n"
        "assert(timers.groupQueueTime == 300000, 'the queue time')\n"
        "local visits = lfgLib.GetDestinationVisits(places[1])\n"
        "assert(visits.todayVisits == 1 and visits.maxVisitsPerDay == 3, 'the visits')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Where a queue has SENT the avatar: the control points, the Domination
// objective, the procedural dungeon and the Dominion's ladder. Five libraries
// over one world, and the world is what keeps their teams agreeing.
void TestEmuWorldSocial::theBattlegroundTheDungeonAndTheDominionLadder() {
    const auto runtime = start(QStringLiteral(
        // "если есть соединенные контрольные точки, то в списке присутствует
        // лишь ОДНА из них": three points, two of them a linked pair.
        "local points = battleground.GetCheckpoints()\n"
        "assert(points[0] ~= nil and points[1] ~= nil, 'the points are indexed from 0')\n"
        "assert(points[2] == nil, 'the linked point was listed as well')\n"
        "local mill = battleground.GetCheckpointInfo(points[0])\n"
        "assert(userMods.FromWString(mill.name) == 'Мельница', 'which point')\n"
        "assert(mill.state == 'ENUM_RecapturablePlayerSpawnPlaceState_Captured', 'state')\n"
        "assert(mill.prevOwnerMarkId ~= nil, 'it was somebody else before')\n"
        "assert(mill.capturedTime == nil, 'a finished capture is still counting down')\n"
        "assert(mill.textureId ~= nil, 'no icon to draw')\n"
        "assert(battleground.IsCheckpoint(points[0]) == true, 'a point is not one')\n"
        "assert(battleground.IsCheckpoint(avatar.GetId()) == false, 'a creature is one')\n"
        "local tower = battleground.GetLinkedCheckpoint(points[0])\n"
        "assert(tower ~= nil, 'the linked point is unreachable')\n"
        "assert(battleground.GetCheckpointTeam(tower) == nil, 'a free point has a team')\n"
        "assert(battleground.GetCheckpointTeam(points[0]) ~= nil, 'and a held one has none')\n"
        // A capture in progress reports how long it has left; a free one does not.
        "local bridge = battleground.GetCheckpointInfo(points[1])\n"
        "assert(bridge.capturedTime == 9000, 'the capture is not counting down')\n"
        "assert(bridge.attackersCount == 3, 'who is on it')\n"
        // The avatar is in no battleground, so it has no team -- one nil for
        // two different worlds, exactly as the card says.
        "assert(battleground.GetAvatarMark() == nil, 'a team out of nowhere')\n"
        "assert(battleground.GetHeroesArenaQuitSpell() ~= nil, 'the arena quit spell')\n"
        // Domination: one objective, keyed by the same team constants.
        "local objectives = dominationLib.GetObjectives()\n"
        "assert(objectives[0] ~= nil, 'the objectives are indexed from 0')\n"
        "local centre = dominationLib.GetObjectiveInfo(objectives[0])\n"
        "assert(centre.state == ENUM_DominationAreaState_UnderAssault, 'being taken')\n"
        "assert(centre.owner == ENUM_DominationFightTeam_First, 'by whom')\n"
        "assert(centre.actualOwner == ENUM_DominationFightTeam_Null, 'and held by nobody')\n"
        "assert(centre.firstTeam[0] ~= nil and centre.firstTeam[1] ~= nil, 'two nearby')\n"
        "assert(next(centre.secondTeam) == nil, 'and nobody on the other side')\n"
        "assert(centre.progress == 40, 'the progress')\n"
        // The procedural dungeon: scenarios hold goals, goals hold points.
        "assert(proceduralDungeonLib.IsExist() == true, 'not in a dungeon')\n"
        "local scenarios = proceduralDungeonLib.GetScenarios()\n"
        "assert(scenarios[1] ~= nil, 'the scenarios are indexed from 1')\n"
        "local cellars = proceduralDungeonLib.GetScenarioInfo(scenarios[1])\n"
        "assert(userMods.FromWString(cellars.name) == 'Подвалы', 'which scenario')\n"
        "assert(cellars.goals[1] ~= nil and cellars.goals[2] ~= nil, 'two goals in it')\n"
        "local rats = proceduralDungeonLib.GetGoalInfo(cellars.goals[1])\n"
        "assert(rats.type == ENUM_EventGoalType_KillMobs, 'the goal type')\n"
        "assert(rats.count == 4 and rats.total == 12, 'the counter')\n"
        "assert(rats.isEscort == nil, 'a hunt is an escort')\n"
        "assert(rats.startTime.y == 2026, 'when it started')\n"
        "assert(rats.scenarioId == scenarios[1], 'which scenario it belongs to')\n"
        "local escort = proceduralDungeonLib.GetGoalInfo(cellars.goals[2])\n"
        "assert(escort.isEscort == true, 'the escort flag')\n"
        "assert(escort.count == nil, 'an escort counts kills')\n"
        "local spots = proceduralDungeonLib.GetPoints(cellars.goals[1])\n"
        "assert(spots[1] ~= nil and spots[2] ~= nil, 'two points, indexed from 1')\n"
        "assert(spots[1].posX == 1100, 'where the first one is')\n"
        "assert(proceduralDungeonLib.GetPoints()[2] ~= nil, 'all the points at once')\n"
        // The personal adventure being picked, and picking one.
        "assert(dungeonChoice.IsActive() == true, 'nothing is being chosen')\n"
        "local list = dungeonChoice.GetList()\n"
        "assert(list[0].index == 0 and list[1].hasRooms == false, 'the list')\n"
        "assert(dungeonChoice.GetCategories()[1] ~= nil, 'two leagues')\n"
        "local prizes = dungeonChoice.GetDungeonReward(0)\n"
        "assert(prizes[1].count == 50, 'the second reward')\n"
        "assert(dungeonChoice.GetTimeout().remainingMs == 42000, 'the time left to choose')\n"
        "dungeonChoice.ChooseDungeon(0, 1)\n"
        "assert(dungeonChoice.IsActive() == false, 'choosing left the choice open')\n"
        // The Dominion ladder, which stays silent until it is subscribed to.
        "assert(mwar.GetLadderInfo() == nil, 'the ladder before replicating')\n"
        "assert(mwar.GetGuildHistory() == nil, 'and its history')\n"
        "mwar.ReplicateLadder(true)\n"
        "local ladder = mwar.GetLadderInfo()\n"
        "assert(ladder ~= nil and ladder.guilds[0] ~= nil, 'two guilds on it')\n"
        "assert(ladder.auction.stakeAllowed == true, 'the auction')\n"
        "assert(ladder.auction.targetsToStakes[0].value.stakeValue == 500, 'the standing bid')\n"
        "local guild = mwar.GetGuildInfo(ladder.guilds[1])\n"
        "assert(userMods.FromWString(guild.guildName) == 'Буря', 'which guild')\n"
        "assert(guild.rating == 2100, 'its rating')\n"
        "local history = mwar.GetGuildHistory()\n"
        "assert(history.combats[0].isRatingBattle == true, 'the recent fight')\n"
        "assert(history.combats[0].time.y == 2026, 'when it was')\n"
        "local queue = mwar.GetQueueInfo()\n"
        "assert(queue.isRaid == true, 'the Dominion queue')\n"
        "assert(userMods.FromWString(queue.targetGuildName) == 'Буря', 'who is attacked')\n"
        "assert(mwar.GetCommonInfo().serviceResource ~= nil, 'the service resource')\n"
        "assert(mwar.GetCommonMatchMakingInfo().raidEventResource ~= nil, 'the raid event')\n"
        // A bid replaces the standing one rather than adding a second.
        "mwar.Stake(ladder.guilds[1], 900)\n"
        "local after = mwar.GetLadderInfo().auction.targetsToStakes\n"
        "assert(after[0].value.stakeValue == 900, 'the bid was not raised')\n"
        "assert(after[1] == nil, 'and a second bid was added')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The half of the guild that is not its roster: the bank pays for the talents,
// the talents feed the boss, and the boss lives in the hall.
void TestEmuWorldSocial::theGuildEstateIsBankTalentsBossAndHall() {
    const auto runtime = start(QStringLiteral(
        // The bank: its limits, its ledger, and a transfer that writes one line.
        "local bank = guild.GetBankInfo()\n"
        "assert(bank.realMinimumTransaction == 1000, 'the smallest transfer')\n"
        "assert(bank.guildHistorySize == 2, 'two lines in the ledger')\n"
        "local kind = ENUM_GuildHistoryType_Money\n"
        "assert(guild.GetHistoryInfo()[kind].size == 2)\n"
        "assert(guild.GetOperationHistory(kind) == nil)\n"
        "common.RegisterEventHandler(function(p)\n"
        "  local ledger = guild.GetOperationHistory(p.historyType)\n"
        "  assert(ledger and ledger[1].timeMs ~= nil and ledger[1].actorMemberId ~= nil)\n"
        "  LogInfo('history ' .. tostring(ledger[1].balanceChange))\n"
        "end, 'EVENT_GUILD_OPERATION_HISTORY_READY')\n"
        "local before = guild.GetMoney()\n"
        // A transfer under the floor is refused rather than rounded up to it.
        "guild.TransferMoney(500, ENUM_MoneyChangeReason_DirectTransfer, 0,\n"
        "                    userMods.ToWString('мало'))\n"
        "assert(guild.GetMoney() == before, 'a transfer under the floor went through')\n"
        "guild.TransferMoney(10000, ENUM_MoneyChangeReason_DirectTransfer, 0,\n"
        "                    userMods.ToWString('взнос'))\n"
        "assert(guild.GetMoney() == before + 10000, 'the deposit did not land')\n"
        "assert(guild.GetBankInfo().guildHistorySize == 3, 'and wrote no line')\n"
        "coroutine.wrap(function()\n"
        "  guild.RequestOperationHistory(kind, 1, ENUM_GuildHistoryOrder_OPERATIONTIME, true)\n"
        "  guild.RequestSelfOperationHistory(kind)\n"
        "end)()\n"
        "common.RegisterEventHandler(function(p)\n"
        "  assert(type(guild.GetSelfOperationHistory(p.historyType)) == 'table')\n"
        "  LogInfo('self history')\n"
        "end, 'EVENT_GUILD_SELF_OPERATION_HISTORY_READY')\n"
        // A member's balance, which is its own ledger.
        "local members = guild.GetMembers()\n"
        "local me = guild.GetAvatarMemberId()\n"
        "assert(guild.GetMemberBalance(me) == 125000, 'the avatar balance')\n"
        "guild.CorrectMemberBalance(me, -25000, userMods.ToWString('поправка'))\n"
        "assert(guild.GetMemberBalance(me) == 100000, 'the correction did not apply')\n"
        // The talent field: a grid addressed by (field, row, column).
        "local common = guild.GetCommonTalentsInfo()\n"
        "assert(common.fieldsCount == 2 and common.rowsCount == 3, 'the grid')\n"
        "assert(common.learnTalentCurrency ~= nil, 'what a talent is paid in')\n"
        "assert(guild.GetFieldInfo(0) ~= nil, 'the first field')\n"
        "assert(guild.GetFieldInfo(9) == nil, 'a field that is not there')\n"
        "local learned = guild.GetTalentInfo(0, 1, 1)\n"
        "assert(learned.isLearned == true and learned.isStart == true, 'the root cell')\n"
        "assert(learned.abilityId ~= nil, 'and what it grants')\n"
        "local ability = guild.GetAbilityInfo(learned.abilityId)\n"
        "assert(userMods.FromWString(ability.name) == 'Бодрость', 'which ability')\n"
        "assert(ability.rank == 2 and ability.spells[1] ~= nil, 'its rank and spell')\n"
        "assert(guild.GetTalentInfo(0, 2, 2).isLearned == false, 'an open cell')\n"
        "assert(guild.GetTalentInfo(5, 5, 5) == nil, 'a cell that is not there')\n"
        // Learning: mark, count, apply. A locked cell refuses to be marked.
        "assert(guild.GetStoredTalentsCount() == 0, 'something was already marked')\n"
        "guild.StoreTalent(0, 2, 2)\n"
        "assert(guild.GetStoredTalentsCount() == 1, 'the cell was not marked')\n"
        "assert(guild.IsStoredTalent(0, 2, 2) == true, 'and does not say so')\n"
        "guild.StoreTalent(0, 0, 0)\n"
        "assert(guild.GetStoredTalentsCount() == 1, 'a locked cell was marked')\n"
        "guild.ApplyStoredTalents()\n"
        "assert(guild.GetTalentInfo(0, 2, 2).isLearned == true, 'applying did not learn it')\n"
        "assert(guild.GetStoredTalentsCount() == 0, 'and left it marked')\n"
        // Forgetting: a start cell is refused, a leaf is not.
        "guild.DropTalent(0, 1, 1)\n"
        "assert(guild.GetTalentInfo(0, 1, 1).isLearned == true, 'the root was forgotten')\n"
        "guild.DropTalent(0, 2, 2)\n"
        "assert(guild.GetTalentInfo(0, 2, 2).isLearned == false, 'the leaf was not')\n"
        "assert(guild.GetDropTalentCost() == 15000, 'what forgetting costs')\n"
        "local canLearn = guild.CanLearnTalent(0, 2, 2)\n"
        "assert(canLearn.result == true, 'the cell cannot be learned again')\n"
        "assert(canLearn.requirements.nearFieldClosed == false, 'it has a learned neighbour')\n"
        "local group = guild.GetTalentsByGroup('Craft')\n"
        "assert(group[0] ~= nil and group[1] == nil, 'one cell in the craft group')\n"
        // The season, the rewards, the missions and the mounts.
        "assert(guild.GetSeasonProgress().level == 2, 'the season level')\n"
        "assert(guild.GetRewards()[0].level == 5, 'the first reward')\n"
        "assert(guild.GetMissions()[1] ~= nil, 'the missions are indexed from 1')\n"
        "assert(guild.GetMounts()[1].ranks[guild.GetRankInfo(0).resource] == true, 'who may take the mount')\n"
        "assert(guild.GetCurrencies()[1] ~= nil, 'the currencies from 1')\n"
        "assert(guild.GetProfitableCurrencies()[1] ~= nil, 'and the profitable ones from 1')\n"
        "assert(guild.GetBuffs()[0] ~= nil, 'a guild buff on the avatar')\n"
        // The tabards, keyed BY THE TYPE rather than listed.
        "local tabards = guild.GetTabards()\n"
        "assert(tabards[ENUM_TabardType_Common] == 12, 'the common marks')\n"
        "assert(tabards[ENUM_TabardType_BannerTier3] == nil, 'a kind it has none of')\n"
        "assert(guild.GetDistributedTabards()[ENUM_TabardType_Common] == 4, 'handed out')\n"
        "assert(guild.GetTabardBonus().alchemyDurationPercent == 15, 'what wearing one pays')\n"
        "assert(guild.GetRewardFactor() == 1.25, 'the reward factor')\n"
        "assert(guild.GetRootInfo().tabard ~= nil, 'the tabard item')\n"
        "assert(guild.GetCreationTime().y == 2023, 'when the guild was made')\n"
        // The boss and the hall.
        "assert(guildBossLib.IsExist() == true, 'no boss')\n"
        "local boss = guildBossLib.GetInfo()\n"
        "assert(boss.currentState == 1, 'the stage it is on')\n"
        "assert(boss.states[2].experienceLimit == 150000, 'the stages are indexed from 1')\n"
        "assert(boss.states[2].availableAbilitySlots[1] ~= nil, 'the slots that stage opens')\n"
        "assert(userMods.FromWString(guildBossLib.GetSelfName()) == 'Гранит', 'its own name')\n"
        "local slots = guildBossLib.GetAbilitiesSlots()\n"
        "assert(slots[ENUM_GuildBossAbilitySlot_CommonActive].spells[1] ~= nil, 'what fits')\n"
        "assert(guildBossLib.GetSelectedSpells()[1] ~= nil, 'what is armed')\n"
        "guildBossLib.SelectAbilities({ guildBossLib.GetVariations()[1].spells[1] })\n"
        "assert(guildBossLib.GetSelectedAbilities() == nil, 'abilities outlived a spell-only pick')\n"
        "assert(guildBossLib.GetQuests()[1].count == 1, 'the boss quests')\n"
        "assert(guildBossLib.GetQuestInfo(guildBossLib.GetQuests()[1].questId) ~= nil,\n"
        "       'a quest the book holds has no description')\n"
        "assert(guildHallLib.IsExist() == true, 'no hall')\n"
        "assert(guildHallLib.CanCreate().result == false, 'a second hall may be built')\n"
        "assert(guildHallLib.GetExperience() == 32000, 'the hall progress')\n"
        "local state = guildHallLib.GetCurrentStateInfo()\n"
        "assert(state.requiredExp == 25000 and state.prevRequiredExp == 0, 'the bar')\n"
        "assert(guildHallLib.GetStatesInfo()[3] ~= nil, 'three states, from 1')\n"
        "assert(guildHallLib.GetTeleportSpell() ~= nil, 'the way home')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1);
    QVERIFY(runtime->handlerErrors().empty());
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("history 10000")));
    QVERIFY(testsupport::saidByTheAddon(*runtime).contains(QStringLiteral("self history")));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldSocial::guildWritesRespectRightsAndPublishMemberIds() {
    auto fixture = WorldFixture::builtin();
    auto& guild = fixture.guildRoster;
    guild.descriptionLimit = 3;
    guild.messageLimit = 4;
    guild.memberDescriptionLimit = 2;
    const auto run = start(QStringLiteral(R"lua(
        local w, read = userMods.ToWString, userMods.FromWString
        local me, recruit = guild.GetAvatarMemberId(), guild.GetMember(w("Тихомир"))
        local player = guild.GetMemberInfo(me).playerId
        local changes, ranks, news, descriptions, legacy = 0, 0, 0, 0, 0
        local function check(p)
            local card = guild.GetMemberInfo(p.id)
            assert(card.id == p.id and card.playerId == p.playerId and read(card.name) == read(p.name))
        end
        common.RegisterEventHandler(function(p)
            check(p)
            changes = changes + 1
        end, "EVENT_GUILD_MEMBER_CHANGED")
        common.RegisterEventHandler(function(p)
            check(p)
            assert(p.id == recruit and not p.playerId and guild.GetRank(p.id) == 2)
            ranks = ranks + 1
        end, "EVENT_GUILD_MEMBER_RANK_CHANGED", {id = recruit})
        common.RegisterEventHandler(function(p)
            assert(next(p) == nil)
            news = news + 1
        end, "EVENT_GUILD_MESSAGE_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(next(p) == nil)
            descriptions = descriptions + 1
        end, "EVENT_GUILD_DESCRIPTION_CHANGED")
        common.RegisterEventHandler(function() legacy = legacy + 1 end, "EVENT_GUILD_INFO_CHANGED")
        assert(guild.HasRight(GUILD_MEMBER_RIGHT_PROMOTE_DEMOTE))
        for _, invalid in ipairs({-1, 0, 1, 2.5, 4, math.huge, 0/0, "2", false}) do
            guild.ChangeRank(recruit, invalid)
        end
        guild.ChangeRank(me, 2)
        guild.ChangeRank(guild.GetLeader(), 2)
        guild.ChangeRank(player, 2)
        guild.SetMemberDescription(player, w("ignored"))
        guild.SetMemberDescription(nil, w("ignored"))
        assert(changes == 0 and ranks == 0 and guild.GetRank(recruit) == 3)
        guild.ChangeRank(recruit, 2)
        guild.ChangeRank(recruit, 2)
        guild.SetMemberDescription(me, w("Мой"))
        guild.SetMemberDescription(recruit, w("Note"))
        guild.SetDescription(w("Союз"))
        guild.SetMessage(w("News!"))
        guild.SetDescription(w("Союз"))
        guild.SetMessage(w("News"))
        assert(read(guild.GetMessage()) == "News" and read(guild.GetDescription()) == "Сою")
        assert(read(guild.GetMemberDescription(me)) == "Мо")
        assert(read(guild.GetMemberInfo(recruit).description) == "No")
        assert(changes == 3 and ranks == 1 and news == 1 and descriptions == 1 and legacy == 1)
    )lua"),
                           fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->handlerErrors().empty());

    guild.ranks.at(1).rights.clear();
    const auto denied = start(QStringLiteral(R"lua(
        local w, read = userMods.ToWString, userMods.FromWString
        local recruit = guild.GetMember(w("Тихомир"))
        local before, note = read(guild.GetMessage()), read(guild.GetDescription())
        assert(not guild.HasRight(GUILD_MEMBER_RIGHT_PROMOTE_DEMOTE))
        guild.SetMessage(w("test"))
        guild.SetDescription(w("test"))
        guild.SetMemberDescription(recruit, w("test"))
        guild.ChangeRank(recruit, 2)
        assert(guild.GetRank(recruit) == 3 and read(guild.GetMemberDescription(recruit)) == "Новичок.")
        assert(read(guild.GetMessage()) == before and read(guild.GetDescription()) == note)
    )lua"),
                              fixture);
    QVERIFY2(denied && m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(denied->world()->guild().revision(), 0U);
}

void TestEmuWorldSocial::guildGrantsNameItemsAndMissingRightsAreDenied() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"name":"Member"},"guild":{
        "ranks":[{"sysName":"Leader","rights":["GUILD_MEMBER_RIGHT_MANAGE_GUILD_STORAGE"]}],
        "members":[{"name":"Member","rank":0,"isAvatar":true}],
        "abilityItems":[{"item":"Guild_Ability","ranks":[0]}],
        "spellItems":[{"item":"Guild_Spell","ranks":[0]}],
        "titleItems":[{"item":"Guild_Title","ranks":[0]}],
        "lifestyleItems":[{"item":"Guild_Lifestyle","ranks":[0]}]
    }})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        assert(guild.HasRight(GUILD_MEMBER_RIGHT_MANAGE_GUILD_STORAGE))
        assert(not guild.HasRight())
        local getters = {guild.GetAbilities, guild.GetSpells, guild.GetTitles, guild.GetLifestyle}
        for _, getter in ipairs(getters) do
            local item = getter()[1].id
            assert(apitype(item) == 'number' and itemLib.GetItemInfo(item) ~= nil)
            assert(getter()[1].id == item)
        end
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

// Money the addon writes as a NUMBER, which is the only kind Lua has: `1e300`
// is as easy to type as `1000`, and narrowing it with a plain cast is undefined
// behaviour that lands on INT64_MIN -- a deposit of "infinity" then reads back
// as a debt of nine quintillion, which is a state the client could never be in.
// Saturating keeps the sign, and every neighbouring writer is checked the same
// way in one run.
void TestEmuWorldSocial::anAmountNoIntegerCanHoldDoesNotFlipItsSign() {
    const auto runtime = start(QStringLiteral(
        "local me = guild.GetAvatarMemberId()\n"
        "local start = guild.GetMemberBalance(me)\n"
        // The control comes FIRST: an ordinary correction moves the balance, so
        // the checks below are not passing because the writer stopped writing.
        "guild.CorrectMemberBalance(me, 500, userMods.ToWString('обычная'))\n"
        "local ordinary = guild.GetMemberBalance(me)\n"
        "assert(ordinary == start + 500, 'an ordinary correction did nothing')\n"
        "guild.CorrectMemberBalance(me, 1e300, userMods.ToWString('проба'))\n"
        "local huge = guild.GetMemberBalance(me)\n"
        "assert(huge >= ordinary, 'a huge credit read back as a debt: ' .. tostring(huge))\n"
        "guild.CorrectMemberBalance(me, -1e300, userMods.ToWString('минус'))\n"
        "assert(guild.GetMemberBalance(me) <= huge, 'a huge debit read back as a credit')\n"
        "guild.SetMinimumTransaction(1e300)\n"
        "assert(guild.GetBankInfo().minimumTransaction >= 0, 'a huge floor went negative')\n"
        "local treasury = guild.GetMoney()\n"
        "guild.TransferMoney(math.huge, ENUM_MoneyChangeReason_DirectTransfer, 0)\n"
        "assert(guild.GetMoney() >= treasury, 'an infinite deposit drained the treasury')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::spouseLookupIgnoresAnNpcWithTheSameName() {
    auto fixture = WorldFixture::builtin();
    QVERIFY(fixture.target.has_value());
    QVERIFY(!fixture.group.empty());
    const auto& name = fixture.group.front().name;
    fixture.target->name = name;
    fixture.target->player = false;
    fixture.friends = {{.name = name, .spouse = true}};
    const auto runtime = start(
        QStringLiteral("local partner = family.GetSpouseId(avatar.GetId())\n"
                       "assert(partner == group.GetMembers()[2].id and object.IsPlayer(partner))\n"
                       "assert(family.GetSpouseId(partner) == avatar.GetId())\n"
                       "assert(not family.GetSpouseId(avatar.GetTarget()))\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::lotteryPositionsExtendPastTheLastWinningTicket() {
    for (const int winners :
         {0, std::numeric_limits<int>::max() - 1, std::numeric_limits<int>::max()}) {
        auto fixture = WorldFixture::builtin();
        fixture.account.lottery.maxWinners = winners;
        const auto runtime =
            start(QStringLiteral("local l = mission.GetLotteryInfo()\n"
                                 "assert(l.lotteryResource.maxWinners == %1)\n"
                                 "assert(l.consolationPrizes[0].positions == %1 + 1)\n")
                      .arg(winners),
                  std::move(fixture));
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    }
    const auto invalid = WorldFixture::fromJson(R"({"account":{"lottery":{"maxWinners":-1}}})");
    QVERIFY(invalid.has_value());
    QCOMPARE(invalid->account.lottery.maxWinners, 0);
}

// The four account services. None of them is part of the world an avatar walks
// around in, and each of them is a list of steps with something already taken.
void TestEmuWorldSocial::theAccountServicesArePremiumPollsWheelsAndTheLottery() {
    const auto runtime = start(QStringLiteral(
        // The premium track.
        "local premium = premiumLib.GetInfo()\n"
        "assert(premium.stageNumber == 3 and premium.totalStages == 5, 'the track')\n"
        "assert(premium.stageProgress == 0.6 and premium.totalSum == 8000, 'the progress')\n"
        "assert(premiumLib.GetNextStage() == 4, 'the next stage')\n"
        "local third = premiumLib.GetStageInfo(3)\n"
        "assert(userMods.FromWString(third.description) == 'Третья ступень.', 'which stage')\n"
        "assert(#third.buffs == 2, 'two buffs')\n"
        "assert(apitype(third.buffs[1]) == 'BuffId', 'a buff is a resource here')\n"
        // "nil если пустой" -- a stage that grants nothing answers no list.
        "assert(premiumLib.GetStageInfo(2).buffs == nil, 'an empty list instead of nil')\n"
        "assert(premiumLib.GetStageInfo(0) == nil, 'stages are numbered from 1')\n"
        "assert(premiumLib.GetStageInfo(9) == nil, 'a stage that is not there')\n"
        "local bonus = premiumLib.GetBonusInfo()\n"
        "assert(bonus.bonus == 2 and bonus.removeTime.y > 2000, 'the bonus stages')\n"
        // The polls.
        "local questions = questionLib.GetQuestions()\n"
        "assert(questions[0] ~= nil, 'the poll list is indexed from 1')\n"
        "assert(questions[1] ~= nil and questions[2] == nil, 'two polls')\n"
        "local vote = questionLib.GetInfo(questions[0])\n"
        "assert(vote.id == questions[0], 'the poll lost its id')\n"
        "assert(vote.type == 'kickVote' and vote.isObserver == false, 'what it is')\n"
        "assert(vote.showResults == ENUM_Question_ShowResultsType_All, 'how it is shown')\n"
        "assert(vote.remainingTimeMs == 45000, 'how long is left')\n"
        "assert(vote.clientData.target == 'Мыш', 'what it is about')\n"
        "assert(vote.questionData.questionCustomData.reason == 'afk', 'the resource data')\n"
        "assert(#vote.results == 2, 'two votes cast')\n"
        "assert(vote.results[1].playerName ~= nil, 'a named vote')\n"
        "assert(vote.results[2].playerName == nil, 'an anonymous vote was named')\n"
        "assert(vote.results[2].clientData.vote == 'no', 'what the anonymous one said')\n"
        // A poll with nobody in it yet has no results at all.
        "local survey = questionLib.GetInfo(questions[1])\n"
        "assert(survey.isObserver == true, 'the survey is being watched')\n"
        "assert(survey.results == nil, 'an empty result list instead of nil')\n"
        "assert(survey.remainingTimeMs == nil, 'a poll with no clock')\n"
        // Answering takes it off the list, and answering twice is not two answers.
        "Global('removed', 0)\n"
        "common.RegisterEventHandler(function() removed = removed + 1 end,"
        " 'EVENT_QUESTION_REMOVED')\n"
        "questionLib.SendData(questions[0])\n"
        "assert(removed == 0, 'an answer with no data went through')\n"
        "questionLib.SendData(questions[0], { vote = 'yes' })\n"
        "assert(removed == 1, 'the answer was silent')\n"
        "assert(questionLib.GetInfo(questions[0]) == nil, 'an answered poll still answers')\n"
        "assert(questionLib.GetQuestions()[1] == nil, 'the list did not shrink')\n"
        "questionLib.Cancel(questions[0])\n"
        "assert(removed == 1, 'a poll was removed twice')\n"
        "questionLib.Cancel(questions[1])\n"
        "assert(removed == 2, 'cancelling was silent')\n"
        // The wheels of loot, whose ids are NUMBERS and not ObjectIds.
        "local wheels = wheelOfLoot.GetList()\n"
        "assert(wheels[0] == 770001, 'the wheel list is indexed from 1')\n"
        "assert(type(wheels[0]) == 'number', 'a wheel id is a number')\n"
        "local wheel = wheelOfLoot.GetInfo(wheels[0])\n"
        "assert(wheel.sysName == 'Wheel_LoginEvent' and wheel.wheelId == 770001, 'which wheel')\n"
        "assert(wheel.price == 150 and wheel.maxRollsCount == 5, 'the price and the rolls')\n"
        "assert(wheel.isLoginEvent == true and wheel.isManual == false, 'what kind')\n"
        "assert(wheel.itemPriceId ~= nil, 'what a roll costs')\n"
        "assert(wheelOfLoot.GetInfo(1) == nil, 'a wheel that is not there')\n"
        "Global('items', nil)\n"
        "common.RegisterEventHandler(function(params) items = params end,"
        " 'EVENT_WHEELOFLOOT_ITEMS')\n"
        "wheelOfLoot.RequestItems(1)\n"
        "assert(items == nil, 'a wheel that is not there answered')\n"
        "wheelOfLoot.RequestItems(wheels[1])\n"
        "assert(items ~= nil and items.wheelId == 770002, 'the answer is about another wheel')\n"
        // The lottery.
        "local lottery = mission.GetLotteryInfo()\n"
        "assert(lottery.state == 2, 'the state')\n"
        "assert(lottery.tickets[0] == 1204, 'the tickets are indexed from 1')\n"
        "assert(lottery.winners[0].key == 1205, 'the winning ticket')\n"
        "assert(lottery.winners[0].value ~= nil, 'what it won')\n"
        "assert(lottery.lotteryResource.maxWinners == 3, 'how many prizes')\n"
        "assert(lottery.lotteryResource.ticketCounter ~= nil, 'the ticket counter')\n"
        "assert(lottery.lotteryResource.ticketResource ~= nil, 'the ticket itself')\n"
        "assert(lottery.consolationPrizes[0] ~= nil, 'a consolation prize')\n"
        // The history is already held; the request only fetches what is newer.
        "local before = mission.GetLotteryHistory()\n"
        "assert(userMods.FromWString(before[0].avatar) == 'Тень', 'newest draw first')\n"
        "assert(before[2] == nil, 'two draws known')\n"
        "mission.RequestLotteryHistory()\n"
        "local after = mission.GetLotteryHistory()\n"
        "assert(userMods.FromWString(after[0].avatar) == 'Гроза', 'the newer draw')\n"
        "assert(after[2] ~= nil, 'the request fetched nothing')\n"
        "assert(after[0].lotteryResource.maxWinners == 3, 'a draw carries the lottery')\n"
        // The login rewards: a step already taken cannot be taken again.
        "local login = mission.GetLoginLotteryInfo()\n"
        "assert(login.comboCounter ~= nil, 'the day counter')\n"
        "assert(login.prizes[0].daysToReceive == 3, 'the prize list is indexed from 1')\n"
        "assert(login.prizes[0].prizes[0] ~= nil, 'and its prizes are too')\n"
        "assert(apitype(login.prizes[0].prizes[0]) == 'ItemId', 'a prize is a KIND of item')\n"
        "assert(login.prizes[1].daysToReceive == 7, 'the second step')\n"
        "assert(mission.LoginLotteryReceivePrizes(login.prizes[1].counter) ~= nil,"
        " 'collecting answered nothing')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(runtime->world() != nullptr);
    // The step that was already taken is still the only one recorded twice
    // over: collecting it again changed nothing.
    const emu::FixtureLoginLottery& login = runtime->world()->accounts().account().loginLottery;
    QCOMPARE(login.received.size(), 2);
}

// What a best friend lets the avatar do: travel there and back, and swap
// mounts.
//
// Going somewhere IS the permission to come back -- "нельзя вызывать, если
// возвращение пока не доступно" -- so CanTeleport and CanReturn are one state
// read from either end rather than two flags that could both be true.
void TestEmuWorldSocial::whatABestFriendLetsTheAvatarDo() {
    const auto runtime = start(QStringLiteral(
        "local me = avatar.GetId()\n"
        "local best, plain = nil, nil\n"
        "for _, id in pairs(social.GetFriendList()) do\n"
        "  local info = social.GetFriendInfo(id)\n"
        "  if info.isBestFriend then best = id else plain = id end\n"
        "end\n"
        "assert(best ~= nil and plain ~= nil, 'the friend list is not the friend list')\n"
        // Whom the avatar may still add. Three refusals, and each is the
        // client's own.
        "assert(social.CanSocialize(avatar.GetTarget()) == false, 'a dummy is nobody to add')\n"
        "assert(social.CanSocialize(me) == false, 'and the avatar cannot add itself')\n"
        "local mate = nil\n"
        "for _, member in pairs(group.GetMembers()) do\n"
        "  if member.id ~= me then mate = member.id end\n"
        "end\n"
        "assert(social.CanSocialize(mate) == true, 'but a party member is fair game')\n"
        "social.AddFriend(object.GetName(mate), userMods.ToWString(''))\n"
        "assert(social.CanSocialize(mate) == false, 'and only once')\n"
        "local added = social.GetFriendInfo(social.GetFriend(object.GetName(mate)))\n"
        "assert(added.isLogged and added.level == unit.GetLevel(mate))\n"
        // Travelling there and back.
        R"lua(
        local visits, returns = 0, 0
        common.RegisterEventHandler(function() visits = visits + 1 end,
                                    "EVENT_BEST_FRIEND_TELEPORT_STATE_CHANGED")
        common.RegisterEventHandler(function() returns = returns + 1 end,
                                    "EVENT_BEST_FRIEND_RETURN_STATE_CHANGED")
        social.TeleportToBestFriend(plain)
        social.TeleportToBestFriend(social.GetIgnoreList()[0])
        assert(visits == 0 and returns == 0)
        )lua"
        "assert(social.CanTeleport() == true, 'the best friend is online')\n"
        "assert(social.CanReturn() == false, 'and the avatar is still at home')\n"
        "social.ReturnFromBestFriend()\n" // "нельзя вызывать" -- and nothing happens
        "assert(social.CanReturn() == false, 'coming back from nowhere')\n"
        "social.TeleportToBestFriend()\n"
        "assert(social.CanReturn() == true, 'having gone is the permission to come back')\n"
        "assert(social.CanTeleport() == false, 'and it cannot go twice')\n"
        "social.ReturnFromBestFriend()\n"
        "assert(social.CanTeleport() == true and social.CanReturn() == false, 'home again')\n"
        "assert(visits == 2 and returns == 2)\n"
        "social.TeleportToBestFriend(best)\n"
        "assert(social.CanReturn() and visits == 3 and returns == 3)\n"
        "social.ReturnFromBestFriend()\n"
        "assert(apitype(social.GetTeleportSpell()) == 'SpellId', 'the spell it rides on')\n"
        "assert(social.GetRevivalRollInfo().maxActiveRolls == 2, 'the roll limit')\n"
        // The mounts. Lending out and giving back are DIFFERENT calls, and each
        // refuses what the other handles.
        "local mounts = mount.GetMounts()\n"
        "local mine, borrowed = mounts[1], nil\n"
        "for _, id in pairs(mounts) do\n"
        "  if userMods.FromWString(mount.GetInfo(id).name) == 'Одолженный бегун' then\n"
        "    borrowed = id\n"
        "  end\n"
        "end\n"
        "assert(borrowed ~= nil, 'nothing in the stable was borrowed')\n"
        "social.LendMount(plain, mine)\n" // only a BEST friend may be handed one
        "social.LendMount(best, mine)\n"
        "social.GetBackMount(borrowed)\n" // borrowed: not the avatar's to reclaim
        "social.GiveBackMount(mine)\n"    // lent out: not the avatar's to give back
        "social.GetBackMount(mine)\n"
        "social.GiveBackMount(borrowed)\n"
        // ...and ending the bond, which only a best friend has.
        "local before = 0\n"
        "for _ in pairs(social.GetFriendList()) do before = before + 1 end\n"
        "social.EndFriendship(plain)\n"
        "local after = 0\n"
        "for _ in pairs(social.GetFriendList()) do after = after + 1 end\n"
        "assert(after == before, 'an ordinary friend has no bond to end')\n"
        "social.EndFriendship(best)\n"
        "after = 0\n"
        "for _ in pairs(social.GetFriendList()) do after = after + 1 end\n"
        "assert(after == before - 1, 'and the best friend does')\n"
        "assert(social.CanTeleport() == false, 'with nobody left to travel to')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Marriage, the spell it levels, and the one thing a script may take back off
// the exchange table.
void TestEmuWorldSocial::theSpouseTheFamilySpellAndWhatComesOffTheExchangeTable() {
    // The default fixture's spouse is a friend who is NOT standing here, which
    // is the ordinary case; this one puts her in the party, so the other half
    // of "и информация о супруге доступна" can be seen too.
    WorldFixture nearby = WorldFixture::builtin();
    for (emu::FixtureSocialEntry& entry : nearby.friends)
        entry.spouse = false;
    emu::FixtureSocialEntry wife;
    wife.name = QStringLiteral("Лекарь");
    wife.spouse = true;
    nearby.friends.push_back(std::move(wife));
    nearby.inExchange = true;

    const auto runtime = start(
        QStringLiteral(
            "Global('itemsChanged', 0)\n"
            "common.RegisterEventHandler(function() itemsChanged = itemsChanged + 1 end,"
            " 'EVENT_ITEMS_EXCHANGE_OFFER_ITEMS_CHANGED')\n"
            "assert(family.IsExist(avatar.GetId()) == true, 'a spouse is on the friend list')\n"
            "local spouse = family.GetSpouseId(avatar.GetId())\n"
            "assert(spouse ~= nil, 'a spouse standing right here has an id')\n"
            "assert(userMods.FromWString(object.GetName(spouse)) == 'Лекарь', 'who it is')\n"
            "assert(object.IsPlayer(spouse) and family.GetSpouseId(spouse) == avatar.GetId())\n"
            "assert(family.GetSpouseId(avatar.GetTarget()) == nil, 'somebody else\\'s family')\n"
            // A family spell levels with use; an ordinary one answers nothing,
            // and that is the branch every caller of this checks.
            // The spell book hands out SpellId RESOURCES, which is what
            // family.GetSpellInfo is documented to take.
            "local shout, ordinary = nil, nil\n"
            "for _, id in pairs(avatar.GetSpellBook()) do\n"
            "  if userMods.FromWString(id:GetInfo().name) == 'Клич' then shout = id\n"
            "  else ordinary = id end\n"
            "end\n"
            "assert(shout ~= nil and ordinary ~= nil, 'the spell book')\n"
            "local familySpell = family.GetSpellInfo(shout)\n"
            "assert(familySpell.experience == 4200 and familySpell.level == 3, 'the progress')\n"
            "assert(familySpell.nextLevelExperience == 6500, 'what the next level costs')\n"
            "assert(family.GetSpellInfo(ordinary) == nil,"
            " 'an ordinary spell is not a family one')\n"
            "assert(family.GetSpellInfo(nil) == nil, 'nil is not a spell')\n"
            // The exchange table. Nothing a script can do PUTS an item on it --
            // the client's own way is dragging one onto the window -- so the
            // fixture fills it and this call is the only mover.
            "interaction.InviteToExchange(userMods.ToWString('Лекарь'))\n"
            "local mine = interaction.GetExchangeInviter()\n"
            "assert(mine.items[0] ~= nil and mine.items[3] ~= nil, 'two items on the table')\n"
            "assert(mine.items[1] == nil, 'the table has holes, like a bag')\n"
            "assert(mine.finalConfirmed == false, 'nobody has agreed to anything')\n"
            "interaction.RemoveExchangeItem(0)\n"
            "assert(itemsChanged == 1, 'taking one off did not announce')\n"
            "assert(interaction.GetExchangeInviter().items[0] == nil, 'it is still there')\n"
            "assert(interaction.GetExchangeInviter().items[3] ~= nil, 'the other one went too')\n"
            // An empty slot and one already taken back are both nothing to do.
            "interaction.RemoveExchangeItem(0)\n"
            "interaction.RemoveExchangeItem(7)\n"
            "assert(itemsChanged == 1, 'an empty slot was announced')\n"),
        nearby);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldSocial::incomingTradeUsesTheOtherSideOfTheTable() {
    auto fixture = WorldFixture::builtin();
    fixture.exchangeIncoming = true;
    fixture.exchangeAutoAccept = false;
    const auto runtime = start(QStringLiteral(R"lua(
        assert(not interaction.HasExchange() and interaction.GetExchangeSlotCount() == 5)
        common.RegisterEventHandler(function()
            assert(interaction.HasExchange() and interaction.IsExchangeInInvitation())
            assert(not interaction.IsAvatarExchangeInviter())
            assert(interaction.GetExchangeInviter() == nil)
            LogInfo("incoming")
        end, "EVENT_ITEMS_EXCHANGE_INVITED")
        common.RegisterEventHandler(function(p)
            assert(not interaction.HasExchange() and interaction.GetExchangeInvited() == nil)
            assert(p.state == ItemsExchangeState_CANCELED)
            LogInfo("cancel")
        end, "EVENT_ITEMS_EXCHANGE_FINISHED")
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.invited) == "Unknown")
            assert(p.error == "ENUM_MsgStartExchangeResultResult_INVITEDAVATARNOTFOUND")
            LogInfo("error")
        end, "EVENT_ITEMS_EXCHANGE_ERROR")
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    runtime->step(1);
    QVERIFY(world.exchange() && world.exchange()->incoming && world.exchange()->invited);
    const auto partner = world.exchange()->partner;
    world.answerExchange(emu::WorldHost::ExchangeReply::Accept);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        local mine = interaction.GetExchangeInvited()
        local other = interaction.GetExchangeInviter()
        assert(interaction.IsExchangeInProgress() and not interaction.IsExchangeInInvitation())
        assert(mine.playerId == avatar.GetId() and other.playerId ~= avatar.GetId())
        assert(userMods.FromWString(object.GetName(other.playerId)) == "Лекарь")
        assert(mine.money == 0 and other.money == 12500)
        assert(mine.items[0] and not mine.items[1] and other.items[1] and not other.items[0])
        for _, slot in ipairs({-1, -0.5, 0.5, 5, 1e300, 0/0, "0"}) do
            interaction.RemoveExchangeItem(slot)
        end
        interaction.RemoveExchangeItem()
        assert(interaction.GetExchangeInvited().items[0] == mine.items[0])
        interaction.CancelExchange()
        interaction.CancelExchange()
        interaction.InviteToExchange(userMods.ToWString("Unknown"))
        interaction.InviteToExchange(userMods.ToWString("Лекарь"))
        assert(interaction.IsAvatarExchangeInviter() and interaction.IsExchangeInInvitation())
    )lua")));
    runtime->step(1);
    QVERIFY(!world.exchange());
    world.receiveExchange(partner);
    world.answerExchange(emu::WorldHost::ExchangeReply::Decline);
    runtime->step(1);
    QVERIFY(!world.exchange());
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("incoming"), QStringLiteral("cancel"),
                          QStringLiteral("error"), QStringLiteral("cancel"),
                          QStringLiteral("incoming"), QStringLiteral("cancel")}));
}

void TestEmuWorldSocial::tradeUsesTheSlotsItFreesAndCannotPayTwice() {
    using enum emu::WorldHost::ExchangeConfirmation;
    constexpr auto bag = emu::ItemContainer::Inventory;
    auto fixture = WorldFixture::builtin();
    fixture.inExchange = true;
    fixture.exchangeItems.clear();
    auto& inventory = fixture.containers.front();
    QCOMPARE(inventory.slotType, bag);
    inventory.filled.resize(1);
    inventory.size = 1;
    const auto runtime = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            if p.state == ItemsExchangeState_NOBAGSPACE then LogInfo("full")
            elseif p.state == ItemsExchangeState_COMPLETED then LogInfo("paid")
            else error("unexpected result") end
        end, "EVENT_ITEMS_EXCHANGE_FINISHED")
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    const auto balance = world.settings().money;
    const auto& items = world.items();
    const auto outgoing = items.at(bag, 0);
    QVERIFY(world.exchange() && outgoing);
    const auto partner = world.exchange()->partner;
    const auto incoming = world.exchange()->theirs.items.at(1);
    QVERIFY(incoming);
    const auto commit = [&] {
        world.confirmExchange(Primary);
        runtime->step(1);
        world.confirmExchange(Final);
        runtime->step(1);
    };
    world.setExchangeMoney(500);
    commit();
    QVERIFY(!world.exchange());
    QCOMPARE(world.settings().money, balance);
    QCOMPARE(items.at(bag, 0), outgoing);
    QVERIFY(!items.placementOf(*incoming));
    world.inviteToExchange(partner);
    runtime->step(1);
    QVERIFY(world.exchange());
    QCOMPARE(world.exchange()->theirs.items.at(1), incoming);
    world.addExchangeItem(4, *outgoing);
    world.setExchangeMoney(500);
    commit();
    QVERIFY(!world.exchange());
    QCOMPARE(world.settings().money, balance + 12000);
    QCOMPARE(items.at(bag, 0), incoming);
    QVERIFY(!items.placementOf(*outgoing));
    world.inviteToExchange(partner);
    runtime->step(1);
    QVERIFY(world.exchange() && !world.exchange()->theirs.items.at(1));
    QCOMPARE(world.exchange()->theirs.money, 0);
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("full"), QStringLiteral("paid")}));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldSocial::tradeRejectsChangedStacksAndInvalidOffers() {
    using enum emu::WorldHost::ExchangeConfirmation;
    auto fixture = WorldFixture::builtin();
    fixture.inExchange = true;
    const auto runtime = start(QStringLiteral(R"lua(
        Global("revised", 0)
        common.RegisterEventHandler(function(p)
            assert(p.offerId == avatar.GetId() and interaction.GetExchangeInviter().money == 500)
            revised = revised + 1
        end, "EVENT_ITEMS_EXCHANGE_OFFER_MONEY_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.state == ItemsExchangeState_FAILED and revised == 1)
            LogInfo("refused")
        end, "EVENT_ITEMS_EXCHANGE_FINISHED")
        common.RegisterEventHandler(function() LogInfo("busy") end, "EVENT_ITEMS_EXCHANGE_SLOT_IS_BUSY")
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.invited) == "Лекарь")
            LogInfo(p.error)
        end, "EVENT_ITEMS_EXCHANGE_ERROR")
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    constexpr auto bag = emu::ItemContainer::Inventory;
    const auto before = world.items().contentsOf(bag);
    const auto balance = world.settings().money;
    const auto potion = before.at(0);
    world.addExchangeItem(0, potion);
    world.addExchangeItem(2, potion);
    world.setExchangeMoney(balance + 1);
    world.confirmExchange(Final);
    QVERIFY(world.exchange() && !world.exchange()->mine.finalConfirmed);
    QVERIFY(!world.exchange()->mine.items.at(2));
    QCOMPARE(world.exchange()->mine.money, 0);
    world.confirmExchange(Primary);
    runtime->step(1);
    QVERIFY(world.exchange()->theirs.primaryConfirmed);
    world.setExchangeMoney(500);
    QVERIFY(!world.exchange()->mine.primaryConfirmed && !world.exchange()->theirs.primaryConfirmed);
    world.confirmExchange(Primary);
    runtime->step(1);
    world.confirmExchange(Final);
    --world.items().find(potion)->count;
    runtime->step(1);
    QVERIFY(!world.exchange());
    QCOMPARE(world.items().contentsOf(bag), before);
    QCOMPARE(world.settings().money, balance);
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("busy"),
                          QStringLiteral("ENUM_MsgExchangeErrorErrorType_ITEMISUSED"),
                          QStringLiteral("ENUM_MsgExchangeErrorErrorType_MONEYNOTENOUGH"),
                          QStringLiteral("refused")}));
}

void TestEmuWorldSocial::calendarIntervalsKeepTheirDocumentedShapes() {
    const auto fixture = WorldFixture::fromJson(R"({"rules":{"events":[{"sysName":"Intervals",
        "intervals":[{"kind":"never"},{"kind":"now"},
                     {"kind":"fromTime","start":{"year":2024,"month":1,"day":29}},
                     {"kind":"cyclic","start":{"year":2026,"month":11,"day":31,"hour":23},
                      "finish":{"year":2027,"month":0,"day":1},"durationMs":3600000},
                     {"kind":"typo"},{"kind":"daily","durationMs":-1}]}]}})");
    QVERIFY(fixture);
    const auto runtime = start(QStringLiteral(R"lua(
        local id = rules.GetEventBySysName("Intervals")
        local times = rules.GetEventTimeIntervals(id)
        assert(next(times[0].never.start) == nil and next(times[0].never.finish) == nil)
        assert(next(times[1].now.start) == nil and next(times[1].now.finish) == nil)
        local open = times[2].fromTime
        assert(open.start.year == 2024 and open.start.month == ENUM_Month_February)
        assert(open.finish.day == 29 and open.finish.sysMonth == "ENUM_Month_February")
        local cycle = times[3].cyclic
        assert(cycle.start.month == 11 and cycle.finish.month == 0)
        assert(cycle.start.year == 2026 and cycle.finish.year == 2027)
        assert(cycle.durationMs == 3600000 and times[3].daily == nil and times[4] == nil)
    )lua"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime);
}

void TestEmuWorldSocial::calendarClipsToUtcDaysAndMergesOverlaps() {
    using enum emu::IntervalKind;
    using Spans = std::vector<emu::CalendarSpan>;
    constexpr std::int64_t hour = 3'600'000;
    const auto& builtin = WorldFixture::builtin();
    QVERIFY(!builtin.ruleEvents.empty());
    const auto& festival = builtin.ruleEvents.front();
    const QDate saturday(2026, 8, 22);
    // Daily hours overlap the weekend. At 23:59 Sunday it is over.
    QCOMPARE(emu::calendarSpans(festival, saturday, builtin.epochMs),
             (Spans{{.startMs = 12 * hour, .endMs = 24 * hour}}));
    QCOMPARE(emu::calendarSpans(festival, saturday.addDays(1), builtin.epochMs),
             (Spans{{.startMs = 0, .endMs = 24 * hour - 60'000}}));
    QCOMPARE(emu::calendarSpans(festival, saturday.addDays(2), builtin.epochMs),
             (Spans{{.startMs = 18 * hour, .endMs = 20 * hour}}));

    const auto project = [&](QDate date, emu::FixtureTimeInterval interval) {
        emu::FixtureRuleEvent event;
        event.intervals.push_back(interval);
        return emu::calendarSpans(event, date, builtin.epochMs);
    };
    QCOMPARE(project(saturday, {.kind = Now, .start = {}, .finish = {}, .durationMs = hour}),
             (Spans{{.startMs = 12 * hour, .endMs = 13 * hour}}));
    QVERIFY(project(saturday, {.kind = Never, .start = {}, .finish = {}}).empty());
    QCOMPARE(
        project(saturday,
                {.kind = Hourly, .start = {.minute = 15}, .finish = {}, .durationMs = hour / 2})
            .size(),
        24U);
    QCOMPARE(
        project(saturday, {.kind = Daily, .start = {.hour = 22}, .finish = {.hour = 2}}),
        (Spans{{.startMs = 0, .endMs = 2 * hour}, {.startMs = 22 * hour, .endMs = 24 * hour}}));
    QCOMPARE(project(QDate(2026, 1, 1), {.kind = MonthlyReverse,
                                         .start = {},
                                         .finish = {.day = 1, .hour = 1},
                                         .durationMs = 2 * hour}),
             (Spans{{.startMs = 0, .endMs = hour}}));
    QCOMPARE(project(QDate(2025, 12, 31), {.kind = MonthlyReverse,
                                           .start = {},
                                           .finish = {.day = 1, .hour = 1},
                                           .durationMs = 2 * hour}),
             (Spans{{.startMs = 23 * hour, .endMs = 24 * hour}}));
    QVERIFY(project(QDate(2026, 4, 30),
                    {.kind = Monthly, .start = {.day = 31}, .finish = {}, .durationMs = hour})
                .empty());
    const emu::FixtureTimeInterval leap{.kind = Yearly,
                                        .start = {.month = 1, .day = 29, .hour = 23},
                                        .finish = {},
                                        .durationMs = 2 * hour};
    QCOMPARE(project(QDate(2024, 3, 1), leap), (Spans{{.startMs = 0, .endMs = hour}}));
    QVERIFY(project(QDate(2025, 3, 1), leap).empty());
    const emu::FixtureTimeInterval endOfMonth{
        .kind = MonthlyReverse, .start = {.day = 31, .hour = 23}, .finish = {.day = 1, .hour = 1}};
    QCOMPARE(project(QDate(2026, 1, 31), endOfMonth),
             (Spans{{.startMs = 23 * hour, .endMs = 24 * hour}}));
    QCOMPARE(project(QDate(2026, 2, 1), endOfMonth), (Spans{{.startMs = 0, .endMs = hour}}));
    const emu::FixtureTimeInterval untilLeapDay{
        .kind = Yearly, .start = {.month = 11, .day = 31}, .finish = {.month = 1, .day = 29}};
    QCOMPARE(project(QDate(2023, 12, 31), untilLeapDay),
             (Spans{{.startMs = 0, .endMs = 24 * hour}}));
    const emu::FixtureTimePoint newYear{.year = 2027};
    QCOMPARE(project(QDate(2027, 1, 2), {.kind = FromTime, .start = newYear, .finish = {}}),
             (Spans{{.startMs = 0, .endMs = 24 * hour}}));
    QVERIFY(project(QDate(2027, 1, 2),
                    {.kind = Cyclic, .start = newYear, .finish = {}, .durationMs = 24 * hour})
                .empty());
    QCOMPARE(project(QDate(2027, 1, 1), {.kind = Once,
                                         .start = newYear,
                                         .finish = {},
                                         .durationMs = std::numeric_limits<std::int64_t>::max()}),
             (Spans{{.startMs = 0, .endMs = 24 * hour}}));
}

void TestEmuWorldSocial::lfgChecksRolesAndKeepsSearchSeparateFromDeparture() {
    auto fixture = WorldFixture::builtin();
    QVERIFY(!fixture.lfgDestinations.empty());
    fixture.lfgDestinations.push_back(fixture.lfgDestinations.front());
    fixture.lfgDestinations.emplace_back();
    fixture.lfgRoleBuilds[QStringLiteral("ENUM_LFGRole_Healer")] = {};
    fixture.lfgRoleRequiredSpells[QStringLiteral("ENUM_LFGRole_Healer")] = {
        {QStringLiteral("Spell_Heal")}};
    const auto runtime = start(QStringLiteral(R"lua(
        local places = lfgLib.GetDestinations()
        local categories = lfgLib.GetDestinationCategories()
        assert(#places == 2)
        assert(places[0] == nil and lfgLib.GetDestinationsInCategory(categories[0])[0] == places[1])
        assert(not lfgLib.IsRoleAvailable(ENUM_LFGRole_Healer).success)
        assert(lfgLib.IsRoleAvailable(ENUM_LFGRole_Healer).requiredSpell[1][1])
        local roles = lfgLib.GetRoles()
        assert(#roles == 4 and roles[2] == ENUM_LFGRole_DamageDealer)
        assert(roles[3] == ENUM_LFGRole_Support and roles[4] == ENUM_LFGRole_Any)
        local failures, joins, leaves, changes, legacy = {}, 0, 0, 0, 0
        common.RegisterEventHandler(function(p)
            failures[#failures + 1] = p.cause
        end, "EVENT_LFG_ACTION_FAIL")
        common.RegisterEventHandler(function(p)
            assert(p.destination == lfgLib.GetCurrentDestination())
            changes = changes + 1
        end, "EVENT_LFG_DESTINATION_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.destination == places[2] and #p.roles == 2)
            assert(p.roles[1] == ENUM_LFGRole_Support and p.roles[2] == ENUM_LFGRole_Tank)
            joins = joins + 1
        end, "EVENT_LFG_JOIN")
        common.RegisterEventHandler(function(p)
            assert(next(p) == nil and lfgLib.GetCurrentDestination() == nil)
            leaves = leaves + 1
        end, "EVENT_LFG_LEAVE")
        common.RegisterEventHandler(function() legacy = legacy + 1 end, "EVENT_LFG_STATE_CHANGED")
        lfgLib.Join(places[1], {})
        for _, invalid in ipairs({false, "bad", 1.5, 1e300, 0/0, ENUM_LFGRole_Healer}) do
            lfgLib.Join(places[1], {ENUM_LFGRole_Tank, invalid})
        end
        assert(#failures == 7 and not lfgLib.GetCurrentDestination())
        for _, cause in ipairs(failures) do assert(cause == ENUM_LfgActionFail_InvalidRole) end
        lfgLib.Join(places[2], {ENUM_LFGRole_Support, ENUM_LFGRole_Tank, ENUM_LFGRole_Tank})
        lfgLib.Join(places[2], {ENUM_LFGRole_Tank, ENUM_LFGRole_Support})
        assert(lfgLib.GetCurrentDestination() == places[2] and joins == 1 and changes == 1)
        lfgLib.Depart(places[2])
        lfgLib.Join(avatar.GetId(), roles)
        assert(#failures == 9 and failures[8] == ENUM_LfgActionFail_InvalidDestination)
        assert(failures[9] == failures[8] and lfgLib.GetCurrentDestination() == places[2])
        lfgLib.Depart(places[1])
        lfgLib.Leave()
        assert(leaves == 1 and legacy == 2 and not lfgLib.GetCurrentDestination())
        assert(matchMaking.IsAvatarJoinedAnySpecificEvent(false))
    )lua"),
                               std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->handlerErrors().empty());
    QCOMPARE(runtime->world()->queues().departedTo(), std::optional<std::size_t>{0});
}

void TestEmuWorldSocial::guildInvitationIsConsumedOnce() {
    auto fixture = WorldFixture::builtin();
    fixture.guildRoster.exists = false;
    fixture.guildRoster.invitedBy = QStringLiteral("Leader");
    const auto accepted = start(QStringLiteral(R"lua(
        local joined, appeared = nil, 0
        common.RegisterEventHandler(function(p) joined = p end, "EVENT_GUILD_ACCEPTED")
        common.RegisterEventHandler(function() appeared = appeared+1 end, "EVENT_GUILD_APPEARED")
        assert(not guild.IsExist())
        guild.Accept()
        guild.Accept()
        assert(guild.IsExist() and appeared == 1)
        local read = userMods.FromWString
        assert(read(joined.inviter) == "Leader" and read(joined.guild) == read(guild.GetName()))
        assert(read(joined.invitee) == read(object.GetName(avatar.GetId())))
    )lua"),
                                fixture);
    QVERIFY2(accepted && m_error.isEmpty(), qPrintable(m_error));
    const auto declined = start(QStringLiteral(R"lua(
        guild.Decline()
        guild.Accept()
        assert(not guild.IsExist())
    )lua"),
                                fixture);
    QVERIFY2(declined && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(declined->world()->guild().guild().invitedBy.isEmpty());
}

void TestEmuWorldSocial::guildFormationChecksTheCharter() {
    auto fixture = WorldFixture::builtin();
    fixture.guildRoster = {};
    const auto runtime = start(QStringLiteral(R"lua(
        local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
        local available, created, rejected
        local w, read = userMods.ToWString, userMods.FromWString
        common.RegisterEventHandler(function(p) available = p.success end, "EVENT_CAN_CREATE_GUILD_HERE_RESPONSE")
        common.RegisterEventHandler(function(p) created = p end, "EVENT_GUILD_CREATED")
        common.RegisterEventHandler(function(p) rejected = p end, "EVENT_GUILD_NAME_NOT_AVAILABLE")
        guild.CanCreateGuildHereRequest(bag[0])
        assert(available == false)
        guild.Create(bag[0], w("Invalid"))
        assert(not guild.IsExist())
        guild.CanCreateGuildHereRequest(bag[15])
        assert(available == true and itemLib.IsGuildCreator(bag[15]))
        guild.Create(bag[15], w(""))
        assert(rejected.sysNameErrorKind == "ENUM_InvalidNameKind_InvalidLength" and not guild.IsExist())
        guild.Create(bag[15], w("Hope"))
        assert(guild.IsLeader() and read(guild.GetName()) == "Hope" and read(created.guildName) == "Hope")
        assert(read(created.leaderName) == read(object.GetName(avatar.GetId())))
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::guildRecruitingRequiresAClick() {
    const auto runtime = start(QStringLiteral(R"lua(
        Global("already", 0)
        Global("declined", 0)
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.declinerName) == userMods.FromWString(object.GetName(avatar.GetId())))
            already = already+1
        end, "EVENT_GUILD_ALREADY_IN_GUILD")
        common.RegisterEventHandler(function(p)
            assert(userMods.FromWString(p.declinerName) == "Guest")
            declined = declined+1
        end, "EVENT_GUILD_DECLINE")
        Global("inviteBoth", function()
            guild.Invite(avatar.GetId())
            guild.InviteByName(userMods.ToWString("Guest"))
        end)
        common.RegisterReactionHandler(inviteBoth, "recruit")
        inviteBoth()
        assert(already == 0 and declined == 0)
    )lua"));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    emu::ReactionParams click;
    click.origin = emu::SeamOrigin::MouseButton;
    runtime->sendReaction(emu::DeclaredReaction{.name = "recruit"}, click);
    QVERIFY(!runtime->evaluate(QStringLiteral("assert(already == 1 and declined == 1)")));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldSocial::guildRecruitingRequiresRights() {
    auto fixture = WorldFixture::builtin();
    for (auto& rank : fixture.guildRoster.ranks)
        rank.rights.clear();
    const auto runtime = start(QStringLiteral(R"lua(
        Global("failed", {})
        common.RegisterEventHandler(function(p)
            table.insert(failed, p.sysCause)
        end, "EVENT_GUILD_FAILED")
        common.RegisterReactionHandler(function()
            guild.InviteByName(userMods.ToWString("Guest"))
        end, "recruit")
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    emu::ReactionParams click;
    click.origin = emu::SeamOrigin::MouseButton;
    runtime->sendReaction(emu::DeclaredReaction{.name = "recruit"}, click);
    QVERIFY(!runtime->evaluate(QStringLiteral(
        "assert(#failed == 1 and failed[1] == 'ENUM_GUILD_RESULT_NOT_ENOUGH_RIGHTS')")));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldSocial::sceneWritersUpdateTheSelectedFigure() {
    for (const auto& screen : {QStringLiteral("changeRoom"), QStringLiteral("remortCreation")}) {
        const auto runtime = start(QStringLiteral(R"lua(
            local api = %1
            api.SetScene(mainForm, "Scene")
            remortCreation.SetSceneAvatar(1001)
            local id = api.GetSceneAvatarInfo().primaryId
            api.ChargenShowHelm(false)
            api.SetChargenEquipType(CHARGEN_EQUIP_TYPE_HIGH_LEVEL)
            api.SetCameraPath("Camera", "Target", 1.5)
            api.RotateSceneCharacter(id, 20)
            api.SetSceneCharacterMouseRotation(id)
            api.SetSceneCharacterPos(id, {posX=11, posY=-7, posZ=3})
            api.SetSceneCharacterScaleFactor(id, 1.5)
            api.SetSceneCharacterVariation(id, {hairType=2, face=4})
            Global("reset", function() api.ResetSceneCharacterRotation(id) end)
        )lua")
                                       .arg(screen));
        QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
        const auto& scene = runtime->world()->chargen();
        const auto* figure = scene.figure(emu::SceneRole::Primary);
        QVERIFY(figure != nullptr);
        QCOMPARE(figure->rotation, 20.0);
        QCOMPARE(figure->scale, 1.5);
        QCOMPARE(figure->posX, 11.0);
        QCOMPARE(figure->posY, -7.0);
        QCOMPARE(figure->posZ, 3.0);
        QVERIFY(figure->mouseRotated);
        QCOMPARE(figure->variation.at(QStringLiteral("hairType")), 2);
        QCOMPARE(figure->variation.at(QStringLiteral("face")), 4);
        QVERIFY(!scene.helmShown());
        QCOMPARE(scene.equipType(), emu::ChargenEquipType::HighLevel);
        QCOMPARE(scene.cameraPath(), QStringLiteral("Camera"));
        QCOMPARE(scene.cameraTargetPath(), QStringLiteral("Target"));
        QCOMPARE(scene.cameraDelay(), 1.5);
        QVERIFY(!runtime->evaluate(QStringLiteral("reset()")));
        QCOMPARE(figure->rotation, 0.0);
    }
}

void TestEmuWorldSocial::guildAndRaidAnswersBelongToTheirQuestion() {
    const auto runtime = start(QStringLiteral(R"lua(
        Global("replies", {{}, {}})
        common.RegisterEventHandler(function()
            guild.EnableProgressReply(true)
            guild.EnableProgressReply(false)
        end, "EVENT_GUILD_ENABLE_PROGRESS_REQUEST")
        common.RegisterEventHandler(function()
            raid.MapSaveResponse(false)
            raid.MapSaveResponse(true)
        end, "EVENT_RAID_SAVE_MAP_QUESTION")
        raid.MapVarsSaveResponse(false)
        raid.MapVarsSaveResponse(true)
    )lua"));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    auto* const state = runtime->vm().state();
    lua_getglobal(state, "replies");
    int at = 0;
    for (const auto* event :
         {"EVENT_GUILD_ENABLE_PROGRESS_REQUEST", "EVENT_RAID_SAVE_MAP_QUESTION"}) {
        lua_newtable(state);
        lua_pushinteger(state, 10000);
        lua_setfield(state, -2, "timeoutMs");
        lua_rawgeti(state, -2, ++at);
        runtime->bus().postWithResponse(state, event);
    }
    lua_pop(state, 1);
    runtime->step(1);
    QVERIFY(runtime->handlerErrors().empty());
    QVERIFY(!runtime->evaluate(
        QStringLiteral("assert(replies[1].accepted and replies[2].accepted == false)")));
    QCOMPARE(runtime->world()->mapVarsAnswer(), std::optional<bool>(false));
}

void TestEmuWorldSocial::lfgVoteAnswersOnlyThePendingQuestion() {
    const auto runtime = start(QStringLiteral(R"lua(
        Global("voteReplies", {{}, {}, {}})
        local destination = lfgLib.GetDestinations()[1]
        assert(type(ENUM_LFGVoteType_Join) == "number" and type(ENUM_LFGVoteType_Invite) == "number")
        assert(ENUM_LFGVoteType_Join ~= ENUM_LFGVoteType_Invite)
        Global("votePrompt", {
            initiator = userMods.ToWString("Leader"), type = ENUM_LFGVoteType_Join,
            destination = destination, endTimeMs = common.GetAbsTimeMs() + 10000,
            roles = {ENUM_LFGRole_Healer}
        })
        lfgLib.Join(destination, {ENUM_LFGRole_Tank})
        lfgLib.VoteYes({ENUM_LFGRole_Healer})
        lfgLib.VoteNo()
        local count = 0
        common.RegisterEventHandler(function(p)
            assert(p.type == ENUM_LFGVoteType_Join and p.destination == destination)
            assert(userMods.FromWString(p.initiator) == "Leader" and p.roles[1] == ENUM_LFGRole_Healer)
            assert(p.endTimeMs == votePrompt.endTimeMs)
            count = count + 1
            if count == 1 then
                lfgLib.VoteYes({0/0})
                local roles = {ENUM_LFGRole_Healer, ENUM_LFGRole_Healer}
                lfgLib.VoteYes(roles)
                roles[1] = nil
                lfgLib.VoteNo()
            elseif count == 2 then
                lfgLib.VoteNo()
                lfgLib.VoteYes()
            else
                lfgLib.VoteYes()
            end
        end, "EVENT_LFG_VOTE")
    )lua"));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    auto* const state = runtime->vm().state();
    lua_getglobal(state, "voteReplies");
    for (int i = 1; i <= 3; ++i) {
        lua_getglobal(state, "votePrompt");
        lua_rawgeti(state, -2, i);
        runtime->bus().postWithResponse(state, "EVENT_LFG_VOTE");
    }
    lua_pop(state, 1);
    runtime->step(1);
    QVERIFY(runtime->handlerErrors().empty());
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        local yes, no, ready = unpack(voteReplies)
        assert(yes.accepted and #yes.roles == 1 and yes.roles[1] == ENUM_LFGRole_Healer)
        assert(no.accepted == false and no.roles == nil)
        assert(ready.accepted and ready.roles == nil)
        assert(lfgLib.GetCurrentDestination() == lfgLib.GetDestinations()[1])
        assert(matchMaking.GetMembersRoles()[1].role == ENUM_LFGRole_Tank)
    )lua")));
}

void TestEmuWorldSocial::lfgRepliesPersistUntilCancelledOrExpired() {
    const auto run = start(QStringLiteral(R"lua(
        Global("votes", {seen=0, cancelled=0})
        local destination = lfgLib.GetDestinations()[1]
        lfgLib.Join(destination, {ENUM_LFGRole_Tank})
        common.RegisterEventHandler(function(p)
            votes.seen = votes.seen + 1
            assert(p.type == ENUM_LFGVoteType_Join and p.endTimeMs > mission.GetWorldTimeMs())
            if votes.seen == 1 then
                assert(p.destination == destination and userMods.FromWString(p.initiator) == "Leader")
                assert(p.roles[1] == ENUM_LFGRole_Healer)
                common.DelayedCall(20, function()
                    lfgLib.VoteYes({0/0})
                    lfgLib.VoteYes({ENUM_LFGRole_Healer})
                    lfgLib.VoteNo()
                end)
            end
        end, "EVENT_LFG_VOTE")
        common.RegisterEventHandler(function()
            votes.cancelled = votes.cancelled + 1
            lfgLib.VoteYes()
        end, "EVENT_LFG_VOTE_TERMINATE")
    )lua"));
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto scenario = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"lfg-vote","source":"Leader","durationMs":60,
         "roles":["ENUM_LFGRole_Healer"],"sysName":"Lfg_TepDungeon"},
        {"atMs":80,"do":"lfg-vote","source":"A","durationMs":60},
        {"atMs":90,"do":"lfg-terminate"},
        {"atMs":100,"do":"lfg-vote","source":"B","durationMs":10}
    ]})");
    QVERIFY(scenario && run->playScenario(*scenario));
    const auto& vote = run->world()->queues().vote();
    run->step(10);
    QVERIFY(vote && !vote->accepted.has_value());
    run->step(25);
    QVERIFY(vote && vote->accepted.value_or(false));
    QCOMPARE(vote->roles, std::vector{emu::LfgRole::Healer});
    run->step(55);
    QVERIFY(!vote);
    run->step(20);
    QVERIFY(!vote);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(votes.seen == 3 and votes.cancelled == 2)
        assert(matchMaking.GetMembersRoles()[1].role == ENUM_LFGRole_Tank)
    )lua")));
    QVERIFY(!emu::CombatScript::fromJson(R"({"steps":[
      {"do":"lfg-vote","source":"A","durationMs":0}]})"));
}

void TestEmuWorldSocial::queueRolesAndVisitsAreScopedToOneActivity() {
    const auto fixture = WorldFixture::fromJson(R"({"queues":{
        "canUse":false, "joined":["Lab","Arena"], "roles":["ENUM_LFGRole_Tank"],
        "events":[{"sysName":"Lab","type":"pillage","roles":["ENUM_LFGRole_DamageDealer"],
                   "weeklyVisits":3,"maxVisitsPerWeek":5},{"sysName":"Arena"}]}})");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        Global("results", {roles=0, visits=0})
        assert(not matchMaking.CanUseMatchMaking())
        common.RegisterEventHandler(function(p)
            assert(p.isAvailable and matchMaking.CanUseMatchMaking())
            matchMaking.ListenEvents(true)
            local lab, arena = unpack(matchMaking.GetEvents())
            results.id = lab
            local info = matchMaking.GetEventInfo(lab)
            assert(info.eventType == "pillage" and type(info.eventTypeInfo) == "table")
            assert(info.weeklyVisits == 3 and info.maxVisitsPerWeek == 5)
            assert(matchMaking.GetMembersRoles(info.resourceId)[1].role == ENUM_LFGRole_DamageDealer)
            assert(matchMaking.GetMembersRoles(arena)[1].role == ENUM_LFGRole_Tank)
        end, "EVENT_MATCH_MAKING_EVENTS_AVAILABILITY_CHANGED")
        common.RegisterEventHandler(function(p)
            results.roles = results.roles + 1
            assert(p.eventId == results.id)
            local member = matchMaking.GetMembersRoles(p.eventId)[1]
            assert(member.id == avatar.GetId() and member.role == ENUM_LFGRole_Healer)
        end, "EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED")
        common.RegisterEventHandler(function(p)
            results.visits = results.visits + 1
            assert(p.eventId == results.id)
            local visits = matchMaking.GetEventInfo(p.eventId).weeklyVisits
            if results.visits == 1 then assert(visits == nil)
            else assert(visits == 0) end
        end, "EVENT_MATCH_MAKING_EVENT_VISITS_CHANGED")
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto scenario = emu::CombatScript::fromJson(R"({"steps":[
      {"do":"matchmaking","state":true},
      {"do":"queue-role","sysName":"Lab","roles":["ENUM_LFGRole_Healer"]},
      {"do":"queue-visits","sysName":"Lab","weeklyVisits":null},
      {"do":"queue-visits","sysName":"Lab","weeklyVisits":0},
      {"do":"queue-visits","sysName":"Lab","weeklyVisits":0}
    ]})");
    QVERIFY(scenario && run->playScenario(*scenario));
    run->step(1);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral("assert(results.roles == 1 and results.visits == 3)")));
    QVERIFY(!emu::CombatScript::fromJson(
        R"({"steps":[{"do":"queue-role","sysName":"Lab","roles":["Unknown"]}]})"));
    QVERIFY(!emu::CombatScript::fromJson(
        R"({"steps":[{"do":"queue-visits","sysName":"Lab","weeklyVisits":-1}]})"));
}

void TestEmuWorldSocial::contactsReadRatingsForPlayersOnSeparateLadders() {
    const auto fixture = WorldFixture::fromJson(R"({"avatar":{"name":"Alice"},
        "group":[{"name":"Bob","ratings":{
            "ENUM_RatingArenaType_3x3_Shuffle":{"currentSeason":{"score":1610,"games":10,"wins":7},
                                               "lastSeason":{"score":1200}},
            "ENUM_RatingArenaType_3x3":{"currentSeason":{"score":0}}
        }},{"name":"NPC","player":false,
            "ratings":{"ENUM_RatingArenaType_3x3":{"currentSeason":{"score":42}}}}],
        "queues":{"ratings":[{"score":123},null,{"score":456}]}})");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local read = matchMaking.GetRatingPvPScoreByUnitId
        local bob, npc = group.GetMembers()[2].id, group.GetMembers()[3].id
        assert(matchMaking.IsRatingPvPScoreAvailable())
        local arena, shuffle = ENUM_RatingArenaType_3x3, ENUM_RatingArenaType_3x3_Shuffle
        assert(read(arena, avatar.GetId()).currentSeason.score == 123)
        assert(read(ENUM_RatingArenaType_6x6, avatar.GetId()).currentSeason.score == 456)
        assert(read(shuffle, avatar.GetId()) == nil and read(arena, npc) == nil)
        assert(read(arena, bob).currentSeason.score == 0 and not read(arena, bob).lastSeason)
        local score = read(shuffle, bob)
        assert(score.currentSeason.score == 1610 and score.lastSeason.score == 1200)
        assert(score.currentSeason.over_game == 10 and score.currentSeason.wins == 7)
        assert(read(ENUM_RatingArenaType_6x6, bob) == nil)
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldSocial::queueExitAcceptsBothIdsAndRemovesOnlyTheSelectedEvent() {
    auto fixture = WorldFixture::builtin();
    fixture.joinedQueues.append(QStringLiteral("Event_Battleground_Yar"));
    fixture.joinedQueues.append(QStringLiteral("Event_Raid_Sadrok"));
    const auto runtime = start(QStringLiteral(R"lua(
        matchMaking.ListenEvents(true)
        local events = matchMaking.GetEvents()
        local raid, yar = events[1], events[2]
        local removed = {}
        common.RegisterEventHandler(function(p)
            local info = matchMaking.GetEventInfo(p.eventId)
            assert(type(p.eventId) == "number" and info.id == p.eventId)
            assert(not info.isAvatarJoined)
            removed[#removed + 1] = p.eventId
        end, "EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED")
        local resource = matchMaking.GetEventInfo(yar).resourceId
        assert(not matchMaking.GetEventInfo(yar).isPvE)
        matchMaking.LeaveInstancedEventQueue(resource)
        assert(not matchMaking.IsAvatarJoinedAnySpecificEvent(false))
        assert(matchMaking.IsAvatarJoinedAnySpecificEvent(true))
        assert(not pcall(matchMaking.LeaveInstancedEventQueue, yar))
        assert(not pcall(matchMaking.LeaveInstancedEventQueue, avatar.GetId()))
        matchMaking.LeaveInstancedEventQueueById(matchMaking.GetEventInfo(raid).resourceId)
        assert(not matchMaking.IsAvatarJoinedAnyEvent())
        assert(#removed == 2 and removed[1] == yar and removed[2] == raid)
    )lua"),
                               std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldSocial::queueExitRespectsThePartyLeader() {
    auto fixture = WorldFixture::builtin();
    QVERIFY(!fixture.group.empty());
    fixture.groupLeader = fixture.group.front().name;
    fixture.joinedQueues = {QStringLiteral("Event_Arena_3x3")};
    const auto runtime = start(QStringLiteral(R"lua(
        matchMaking.ListenEvents(true)
        local arena = matchMaking.GetEvents()[3]
        assert(matchMaking.GetEventInfo(arena).leaderOnly)
        assert(not pcall(matchMaking.LeaveInstancedEventQueue, arena))
        assert(matchMaking.GetEventInfo(arena).isAvatarJoined)
    )lua"),
                               fixture);
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    fixture.group.clear();
    const auto solo = start(QStringLiteral(R"lua(
        matchMaking.ListenEvents(true)
        matchMaking.LeaveInstancedEventQueue(matchMaking.GetEvents()[3])
        assert(not matchMaking.IsAvatarJoinedAnyEvent())
    )lua"),
                            std::move(fixture));
    QVERIFY2(solo && m_error.isEmpty(), qPrintable(m_error));
}

} // namespace

QTEST_MAIN(TestEmuWorldSocial)
#include "test_emu_world_social.moc"
