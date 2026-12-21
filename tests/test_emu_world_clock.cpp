// The world's countdowns follow the virtual clock. Buff rings, spell and
// context cooldowns, the global one, psionic contacts: a fixture writes where
// each stands, and only step() moves them -- by exactly the elapsed the frame
// closed with, which is the same number the journal records. Every assertion
// here is exact for that reason.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <utility>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h" // ScriptError, what evaluate() answers with
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::logOf;

namespace {

class TestEmuWorldClock : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aBuffRingRunsDownAndExpiryIsAnnounced();
    void aPermanentAuraNeverRunsOut();
    void theSpellbookCooldownBlocksLaunchUntilItExpires();
    void aCastStartedInsideAFrameUsesItsOwnTimestamp();
    void aFinishHandlerCanStartTheNextCast();
    void frameEndNotificationsUseTheTimersTimestamp();
    void theQuietCountdownsRunDownTogether();
    void theWiderWorldsQuietCountdownsRunDownToo();
    void aLetterExpiresAndTheBoxAnnouncesStaleness();
    void anSosCallAndATrackFinishWithTheirIds();
    void passingAndSilenceReturnTheOriginalStacks();
    void needWinsTiesAndGreedIsTheFallback();
    void lootDeadlinesWithinACombatFrame();
    void fullInventoryDefersDeliveryWithoutRerolling();
    void lootMasterChecksRightsAndCurrentMembership();
    void nothingMovesWithoutAStep();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source,
                                                      WorldFixture fixture) {
        return testsupport::startAddon(*m_addon, {.world = std::move(fixture)}, source, m_error);
    }
};

void TestEmuWorldClock::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "ClockAddon";
    m_addon->Form.target = m_form.get();
    m_error.clear();
}

// What one named buff on the avatar has left, straight off the roster.
[[nodiscard]] std::optional<std::int64_t> remainingOf(const AddonRuntime& runtime,
                                                      const QString& sysName) {
    const emu::WorldHost* const world = runtime.world();
    if (world == nullptr)
        return std::nullopt;
    const emu::WorldRoster::UnitSlot* const me = world->roster().find(world->roster().avatarId());
    if (me == nullptr)
        return std::nullopt;
    for (const emu::WorldRoster::BuffSlot& held : me->buffs)
        if (held.buff.sysName == sysName)
            return held.buff.remainingMs;
    return std::nullopt;
}

// Only what the expiry handler said -- evaluate() lines and everything else
// filtered out.
[[nodiscard]] QStringList expiries(const AddonRuntime& runtime) {
    QStringList out;
    for (const QString& line : logOf(runtime))
        if (line.startsWith(QStringLiteral("gone:")))
            out << line;
    return out;
}

void TestEmuWorldClock::aBuffRingRunsDownAndExpiryIsAnnounced() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "Short", "durationMs": 1000,   "remainingMs": 50 },
            { "sysName": "Long",  "durationMs": 100000, "remainingMs": 60000 }
        ] }
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p)\n"
        "  local card = object.GetBuffInfo(p.buffId)\n" // still readable DURING removal
        "  LogInfo('gone:' .. card.sysName)\n"
        "end, 'EVENT_OBJECT_BUFF_REMOVED')\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->step(33);
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Short")), std::optional<std::int64_t>{17});
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Long")), std::optional<std::int64_t>{59967});
    QCOMPARE(expiries(*runtime), QStringList());

    runtime->step(33); // Short's ring reaches zero inside this frame
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Short")), std::optional<std::int64_t>{});
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Long")), std::optional<std::int64_t>{59934});
    QCOMPARE(expiries(*runtime), QStringList({QStringLiteral("gone:Short")}));

    runtime->step(1000); // and it expires ONCE, not on every later frame
    QCOMPARE(expiries(*runtime), QStringList({QStringLiteral("gone:Short")}));
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Long")), std::optional<std::int64_t>{58934});
}

void TestEmuWorldClock::aPermanentAuraNeverRunsOut() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "Aura", "durationMs": 0 }
        ] }
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QString(), *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(3'600'000); // an hour of virtual time in one frame
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Aura")), std::optional<std::int64_t>{0});
}

void TestEmuWorldClock::theSpellbookCooldownBlocksLaunchUntilItExpires() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "spells": [ { "sysName": "Bolt", "enabled": true, "manaCost": 0,
                      "cooldownMs": 1000, "cooldownRemainingMs": 40 } ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "local bolt = avatar.GetSpellBook()[1]\n"
        "assert(spellLib.CanRunAvatar(bolt) == true, 'eligible while cooling down')\n"
        "avatar.RunSpell(bolt)\n"
        "assert(spellLib.GetCooldown(bolt).remainingMs == 40, 'launch was blocked')\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(50);
    const std::optional<emu::ScriptError> flipped = runtime->evaluate(QStringLiteral(
        "local bolt = avatar.GetSpellBook()[1]\n"
        "local cd = spellLib.GetCooldown(bolt)\n"
        "assert(cd.remainingMs == 0, 'and never below zero: ' .. tostring(cd.remainingMs))\n"
        "avatar.RunSpell(bolt)\n"
        "assert(spellLib.GetCooldown(bolt).remainingMs == 1000, 'launch after expiry')"));
    QVERIFY2(!flipped.has_value(), qPrintable(flipped ? flipped->message : QString()));
}

void TestEmuWorldClock::aCastStartedInsideAFrameUsesItsOwnTimestamp() {
    auto fixture = WorldFixture::fromJson(R"({
        "avatar": { "buffs": [
            { "sysName": "Trigger", "durationMs": 40, "remainingMs": 40 }
        ] },
        "spells": [
            { "sysName": "Bolt", "cooldownMs": 1000 },
            { "sysName": "ShortCast", "prepareDurationMs": 20, "ignoreGlobalCooldown": true }
        ],
        "globalCooldownMs": 600, "globalCooldownRemainingMs": 20
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local book = avatar.GetSpellBook()
        local bookChanges = 0
        avatar.RunSpell(book[2])
        common.RegisterEventHandler(function() bookChanges = bookChanges + 1 end,
                                    'EVENT_SPELLBOOK_ELEMENT_CHANGED')
        common.RegisterEventHandler(function()
            assert(avatar.GetGlobalCooldown().remaining == 0)
            avatar.StopCasting()
            assert(bookChanges == 0, 'the previous spell has already finished')
            avatar.RunSpell(book[1])
            assert(spellLib.GetCooldown(book[1]).remainingMs == 1000)
        end, 'EVENT_OBJECT_BUFF_REMOVED')
    )lua"), std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    run->step(100);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local bolt = avatar.GetSpellBook()[1]
        assert(spellLib.GetCooldown(bolt).remainingMs == 940)
        assert(avatar.GetGlobalCooldown().remaining == 540)
    )lua")));
}

void TestEmuWorldClock::aFinishHandlerCanStartTheNextCast() {
    auto fixture = WorldFixture::fromJson(R"({"spells":[
        {"sysName":"First","prepareDurationMs":20,"ignoreGlobalCooldown":true},
        {"sysName":"Next","prepareDurationMs":30,"ignoreGlobalCooldown":true}
    ]})");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local book = avatar.GetSpellBook()
        local finished = 0
        common.RegisterEventHandler(function()
            finished = finished + 1
            LogInfo('finish ' .. common.GetAbsTimeMs())
            if finished == 1 then avatar.RunSpell(book[2]) end
        end, 'EVENT_ACTION_PROGRESS_FINISH')
        avatar.RunSpell(book[1])
    )lua"), std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    run->step(35);
    QCOMPARE(run->world()->casting().casting, QStringLiteral("Next"));
    run->step(35);
    QVERIFY(run->world()->casting().casting.isEmpty());
    QCOMPARE(logOf(*run), QStringList({QStringLiteral("finish 20"), QStringLiteral("finish 50")}));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldClock::frameEndNotificationsUseTheTimersTimestamp() {
    auto fixture = WorldFixture::fromJson(R"({
        "mail": [{ "id": 1, "remainingMs": 40 }],
        "spells": [{ "sysName": "Bolt", "cooldownMs": 1000 }],
        "globalCooldownMs": 600, "globalCooldownRemainingMs": 40
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local bolt = avatar.GetSpellBook()[1]
        common.RegisterEventHandler(function()
            assert(common.GetAbsTimeMs() == 100)
            assert(avatar.GetGlobalCooldown().remaining == 0)
            avatar.RunSpell(bolt)
        end, 'EVENT_MAILBOX_CHANGED_ON_SERVER')
    )lua"), std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    run->step(100);
    QVERIFY(run->handlerErrors().empty());
    QCOMPARE(run->world()->globalCooldownRemaining(), 600);
    run->step(50);
    QCOMPARE(run->world()->globalCooldownRemaining(), 550);
}

// The countdowns that end without an event -- the client polls them.
void TestEmuWorldClock::theQuietCountdownsRunDownTogether() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "globalCooldownRemainingMs": 100,
        "contextActions": [ { "sysType": "Bell", "cooldownMs": 1000,
                              "cooldownRemainingMs": 80 } ],
        "psionicContacts": [ { "type": "PSIONIC_CONTACT_MENTAL_LINK",
                               "durationMs": 5000, "remainingMs": 60 } ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QString(), *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->step(30);
    const WorldFixture& mid = runtime->world()->settings();
    QCOMPARE(mid.globalCooldownRemainingMs, 70);
    QCOMPARE(mid.contextActions.at(0).cooldownRemainingMs, 50);
    QCOMPARE(mid.psionicContacts.at(0).remainingMs, 30);

    runtime->step(120); // past every one of them
    const WorldFixture& after = runtime->world()->settings();
    QCOMPARE(after.globalCooldownRemainingMs, 0);
    QCOMPARE(after.contextActions.at(0).cooldownRemainingMs, 0);
    QCOMPARE(after.psionicContacts.at(0).remainingMs, 0);
}

// The countdowns of the wider world -- kick, adventure, rate boosts, mentor
// cooldowns, the collapsing island. All quiet, all polled by the client; a
// permanent rate (no remainingMs) and the PREDICTED mentor cooldowns must
// stand still, or the tick would be rewriting forecasts.
void TestEmuWorldClock::theWiderWorldsQuietCountdownsRunDownToo() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "sheet": { "globalRates": [
            { "type": "ENUM_GlobalScalerType_Experience", "value": 2.0, "remainingMs": 35 },
            { "type": "ENUM_GlobalScalerType_Money", "value": 1.5 }
        ] },
        "instanceKick": { "sysCause": "Kick", "durationMs": 60000, "remainingMs": 45 },
        "battle": { "adventureRemainingMs": 30 },
        "mentor": { "cooldowns": { "mentorRefuseMs": 90 },
                    "predictedCooldowns": { "mentorRefuseMs": 500 } },
        "hangar": { "astral": { "island": { "remainingMs": 25 } } }
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QString(), *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->step(20);
    const emu::WorldHost& world = *runtime->world();
    QCOMPARE(world.sheet().sheet().globalRates.size(), std::size_t(2));
    QCOMPARE(world.settings().instanceKickRemainingMs, 25);
    QCOMPARE(world.settings().adventureRemainingMs, 10);
    QCOMPARE(world.sheet().sheet().globalRates.at(0).remainingMs, std::optional<int>{15});
    QCOMPARE(world.sheet().sheet().globalRates.at(1).remainingMs, std::optional<int>{});
    QCOMPARE(world.mentors().cooldowns().mentorRefuseMs, std::int64_t{70});
    QCOMPARE(world.mentors().predicted().mentorRefuseMs, std::int64_t{500});
    QCOMPARE(world.ships().astral().island.collapseRemainingMs, 5);

    runtime->step(100); // past every one of them, and none goes below zero
    QCOMPARE(world.settings().instanceKickRemainingMs, 0);
    QCOMPARE(world.settings().adventureRemainingMs, 0);
    QCOMPARE(world.sheet().sheet().globalRates.at(0).remainingMs, std::optional<int>{0});
    QCOMPARE(world.mentors().cooldowns().mentorRefuseMs, std::int64_t{0});
    QCOMPARE(world.ships().astral().island.collapseRemainingMs, 0);
}

// A letter with a countdown runs out: it leaves the box, and the box says so
// the way the server does -- EVENT_MAILBOX_CHANGED_ON_SERVER, no fields, one
// notice. A letter recorded at zero keeps no countdown and stays.
void TestEmuWorldClock::aLetterExpiresAndTheBoxAnnouncesStaleness() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "mail": [
            { "participantName": "Гонец", "subject": "Скоро истечёт", "remainingMs": 40 },
            { "participantName": "Архив", "subject": "Без срока" }
        ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function()\n"
        "  LogInfo('mail-stale')\n"
        "end, 'EVENT_MAILBOX_CHANGED_ON_SERVER')\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(runtime->world()->services().mail().size(), std::size_t(2));

    runtime->step(50);
    QCOMPARE(runtime->world()->services().mail().size(), std::size_t(1));
    QCOMPARE(runtime->world()->services().mail().front().subject,
             QString::fromUtf8("Без срока"));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("mail-stale")}));
    runtime->step(1000); // the survivor keeps surviving, and nothing repeats
    QCOMPARE(runtime->world()->services().mail().size(), std::size_t(1));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("mail-stale")}));
}

// An SOS call and a track run out: each announces its documented event WITH
// its id, and the id still resolves inside the handler -- the entry leaves
// the list only after the announcement, the buff rule again.
void TestEmuWorldClock::anSosCallAndATrackFinishWithTheirIds() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "maps": {
            "sos": [ { "requesterName": "Бедолага", "durationMs": 5000, "remainingMs": 40 } ],
            "tracks": [ { "sysName": "Chase", "durationMs": 5000, "remainingMs": 60 } ]
        }
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p)\n"
        "  local info = cartographer.GetSosInfo(p.id)\n"
        "  LogInfo('sos-gone:' .. tostring(info ~= nil))\n"
        "end, 'EVENT_SOS_FINISHED')\n"
        "common.RegisterEventHandler(function(p)\n"
        "  local info = objects.GetTrackInfo(p.id)\n"
        "  LogInfo('track-gone:' .. tostring(info ~= nil))\n"
        "end, 'EVENT_TRACK_REMOVED')\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->step(70); // past both windows in one frame
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("sos-gone:true"),
                                           QStringLiteral("track-gone:true")}));
    QVERIFY(runtime->world()->maps().sos().empty());
    QVERIFY(runtime->world()->maps().tracks().empty());
}

void TestEmuWorldClock::passingAndSilenceReturnTheOriginalStacks() {
    auto parsed = WorldFixture::fromJson(R"({
        "avatar":{"name":"A"}, "group":[{"name":"B"}],
        "target":{"name":"Boss","player":false,"dead":true},
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":3}],
        "loot":{"source":"Boss","open":false,"rolls":[
            {"item":{"sysName":"Explicit"},"count":3,"greedNeed":true,"remainingMs":50,
             "looters":["A","B"],"choices":["","CHOICE_GREED_NEED_PASS"]},
            {"item":{"sysName":"Silent"},"count":4,"greedNeed":true,"remainingMs":50,
             "looters":["A","B"]},
            {"item":{"sysName":"Mixed"},"count":5,"greedNeed":true,"remainingMs":50,
             "looters":["A","B"],"choices":["CHOICE_GREED_NEED_PASS"]}
        ]}
    })");
    QVERIFY(parsed);
    const auto run = start(QStringLiteral(R"lua(
        local first
        common.RegisterEventHandler(function(p)
            if not first then
                first = p.rollId
                loot.SelectGreedNeedForLoot(first, CHOICE_GREED_NEED_PASS)
            end
        end, 'EVENT_LOOT_FOR_GREED_NEED')
        common.RegisterEventHandler(function(p)
            assert(p.choice == CHOICE_GREED_NEED_PASS)
            loot.SelectGreedNeedForLoot(p.rollId, CHOICE_GREED_NEED_NEED)
        end, 'EVENT_GREED_NEED_SELECTED')
        common.RegisterEventHandler(function(p)
            assert(next(p.results) == nil)
            LogInfo('passed')
        end, 'EVENT_GREED_NEED_ROLLS')
        common.RegisterEventHandler(function(p)
            assert(loot.GetGreedNeedTimeRemainingMs(p.rollId) == 0)
            loot.SelectGreedNeedForLoot(p.rollId, CHOICE_GREED_NEED_NEED)
            LogInfo('finished')
        end, 'EVENT_DISTRIBUTION_FINISHED')
    )lua"),
                           std::move(*parsed));
    QVERIFY2(run, qPrintable(m_error));
    auto& world = *run->world();
    const auto& items = world.items();
    const auto scheme = world.lootScheme();
    run->step(1);
    QCOMPARE(items.lootContents().size(), 1U);
    QCOMPARE(items.lootContents().at(0), items.rolls().front().item);
    run->step(48);
    QCOMPARE(items.lootContents().size(), 1U);
    run->step(1);
    QCOMPARE(items.lootContents().size(), 3U);
    QCOMPARE(logOf(*run).count(QStringLiteral("finished")), 3);
    QCOMPARE(logOf(*run).count(QStringLiteral("passed")), 3);
    QVERIFY(world.openLootBag());
    world.closeLootBag();
    QVERIFY(world.openLootBag());
    for (int i = 0; i < 3; ++i) {
        const auto id = items.lootContents().at(i);
        QCOMPARE(id, items.rolls().at(static_cast<std::size_t>(i)).item);
        QCOMPARE(items.find(id)->count, i + 3);
        QVERIFY(world.takeLootItem(i));
        QCOMPARE(items.at(emu::ItemContainer::Inventory, i), id);
        QVERIFY(!world.takeLootItem(i));
    }
    run->step(100);
    QVERIFY(!world.lootAvailable());
    QVERIFY(!items.lootBagOpen());
    QVERIFY(!world.openLootBag());
    QCOMPARE(world.lootScheme(), scheme);
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldClock::needWinsTiesAndGreedIsTheFallback() {
    auto parsed = WorldFixture::fromJson(R"({
        "avatar":{"name":"A"}, "group":[{"name":"B"},{"name":"C"}],
        "loot":{"rolls":[
            {"item":{"sysName":"Tie"},"greedNeed":true,"remainingMs":50,
             "looters":["B","A","C","B"],"choices":["CHOICE_GREED_NEED_NEED",
             "CHOICE_GREED_NEED_NEED","CHOICE_GREED_NEED_GREED","CHOICE_GREED_NEED_NEED"]},
            {"item":{"sysName":"Fallback"},"greedNeed":true,"remainingMs":50,
             "looters":["A",null,"C"],"choices":["","CHOICE_GREED_NEED_NEED","CHOICE_GREED_NEED_GREED"]}
        ]}
    })");
    QVERIFY(parsed);
    // Find a seed for a tie with this standard library's integer distribution.
    for (int seed = 0; seed < 10000; ++seed) {
        std::mt19937 generator(static_cast<std::mt19937::result_type>(seed));
        std::uniform_int_distribution<int> die(1, 100);
        const auto first = die(generator);
        if (first == die(generator)) {
            parsed->epochMs = seed;
            break;
        }
    }
    const auto run = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            local a, b = p.results[0], p.results[1]
            assert(a.roll >= 1 and a.roll <= 100 and a.looterId)
            if b then
                assert(a.roll == b.roll and not p.results[2])
                assert(userMods.FromWString(a.looterName) == 'B')
                assert(b.looterId == avatar.GetId())
            else
                assert(userMods.FromWString(a.looterName) == 'C')
                group.KickMember(a.looterName)
            end
            LogInfo('result')
        end, 'EVENT_GREED_NEED_ROLLS')
        common.RegisterEventHandler(function(p)
            assert(common.IsValuedObject(p.itemObject))
            if not p.playerId then LogInfo('departed') end
            LogInfo('received')
        end, 'EVENT_AVATAR_ITEM_TAKEN_BY_GROUPMATE')
    )lua"),
                           std::move(*parsed));
    QVERIFY2(run, qPrintable(m_error));
    run->step(1);
    const auto& rolls = run->world()->items().rolls();
    QCOMPARE(rolls.front().winner, QStringLiteral("B"));
    QCOMPARE(rolls.front().looters.size(), 3U);
    QCOMPARE(rolls.front().looters.back().roll, 0);
    QVERIFY(!rolls.back().resolved);
    run->step(49);
    QCOMPARE(rolls.back().winner, QStringLiteral("C"));
    QVERIFY(run->handlerErrors().empty());
    QCOMPARE(logOf(*run).count(QStringLiteral("received")), 2);
    QCOMPARE(logOf(*run).count(QStringLiteral("departed")), 1);
    QCOMPARE(logOf(*run).count(QStringLiteral("result")), 2);
}

void TestEmuWorldClock::lootDeadlinesWithinACombatFrame() {
    auto parsed = WorldFixture::fromJson(R"({
        "avatar":{"name":"A"}, "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2}],
        "spells":[{"sysName":"Slow","prepareDurationMs":80}],
        "loot":{"rolls":[
            {"item":{"sysName":"Early"},"greedNeed":true,"remainingMs":50,"looters":["A"]},
            {"item":{"sysName":"Late"},"greedNeed":true,"remainingMs":50,"looters":["A"]}
        ]}
    })");
    QVERIFY(parsed);
    const auto run = start(QStringLiteral(R"lua(
        local early, late
        common.RegisterEventHandler(function(p)
            assert(loot.GetGreedNeedTimeRemainingMs(p.rollId) == 50)
            if not early then
                early = p.rollId
                loot.SelectGreedNeedForLoot(early, CHOICE_GREED_NEED_NEED)
            else
                late = p.rollId
            end
        end, 'EVENT_LOOT_FOR_GREED_NEED')
        common.RegisterEventHandler(function()
            assert(late and loot.GetGreedNeedTimeRemainingMs(late) == 0)
            loot.SelectGreedNeedForLoot(late, CHOICE_GREED_NEED_NEED)
            LogInfo('late')
        end, 'EVENT_ACTION_PROGRESS_FINISH')
        avatar.RunSpell(avatar.GetSpellBook()[1])
    )lua"),
                           std::move(*parsed));
    QVERIFY2(run, qPrintable(m_error));
    run->step(100);
    const auto& items = run->world()->items();
    QCOMPARE(items.at(emu::ItemContainer::Inventory, 0), items.rolls().front().item);
    QCOMPARE(items.lootContents().at(0), items.rolls().back().item);
    QCOMPARE(logOf(*run).count(QStringLiteral("late")), 1);
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldClock::fullInventoryDefersDeliveryWithoutRerolling() {
    auto parsed = WorldFixture::fromJson(R"({
        "avatar":{"name":"A"}, "group":[{"name":"B"}],
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1,
                       "filled":[{"slot":0,"item":{"sysName":"Other"}}]}],
        "loot":{"rolls":[{"item":{"sysName":"Prize"},"count":7,
            "greedNeed":true,"remainingMs":50,"looters":["A","B"],
            "choices":["CHOICE_GREED_NEED_NEED","CHOICE_GREED_NEED_GREED"]}]}
    })");
    QVERIFY(parsed);
    const auto run = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function() LogInfo('result') end, 'EVENT_GREED_NEED_ROLLS')
        common.RegisterEventHandler(function() LogInfo('delivered') end, 'EVENT_AVATAR_ITEM_TAKEN')
    )lua"),
                           std::move(*parsed));
    QVERIFY2(run, qPrintable(m_error));
    run->step(1);
    auto& items = run->world()->items();
    const auto& roll = items.rolls().front();
    QVERIFY(roll.resolved);
    QVERIFY(roll.pendingDelivery);
    QCOMPARE(roll.winner, QStringLiteral("A"));
    const auto die = roll.looters.front().roll;
    run->step(100);
    QCOMPARE(logOf(*run).count(QStringLiteral("delivered")), 0);
    constexpr auto bag = emu::ItemContainer::Inventory;
    const auto other = items.at(bag, 0);
    QVERIFY(other);
    items.detach(*other);
    run->step(1);
    QCOMPARE(items.at(bag, 0), roll.item);
    QCOMPARE(items.find(roll.item)->count, 7);
    QVERIFY(!roll.pendingDelivery);
    run->step(100);
    QCOMPARE(roll.looters.front().roll, die);
    QCOMPARE(logOf(*run).count(QStringLiteral("result")), 1);
    QCOMPARE(logOf(*run).count(QStringLiteral("delivered")), 1);
}

void TestEmuWorldClock::lootMasterChecksRightsAndCurrentMembership() {
    auto parsed = WorldFixture::fromJson(R"({
        "avatar":{"name":"A"},
        "raid":[[{"name":"B","raidRights":["RAID_MEMBER_RIGHT_LOOT_MASTER"]},{"name":"C"}]],
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1}],
        "loot":{"rolls":[
            {"item":{"sysName":"Award"},"remainingMs":80,"looters":["A","B","C"]},
            {"item":{"sysName":"Timeout"},"remainingMs":50,"looters":["A","B"]}
        ]}
    })");
    QVERIFY(parsed);
    const auto run = start(QStringLiteral(R"lua(
        common.RegisterEventHandler(function(p)
            assert(common.IsValuedObject(p.itemObject))
            LogInfo('observer')
        end, 'EVENT_LOOT_DISTRIBUTION_STARTED')
        common.RegisterEventHandler(function(p)
            assert(p.looters[0] and p.rollId and p.itemId)
            LogInfo('master')
        end, 'EVENT_LOOT_TO_DISTRIBUTE')
        common.RegisterEventHandler(function() LogInfo('finished') end, 'EVENT_DISTRIBUTION_FINISHED')
    )lua"),
                           std::move(*parsed));
    QVERIFY2(run, qPrintable(m_error));
    using Host = emu::WorldHost;
    auto& world = *run->world();
    run->step(1);
    const auto self = world.roster().avatarId();
    const auto member = world.roster().uniqueUnitNamed(u"C");
    QVERIFY(member);
    const auto& rolls = world.items().rolls();
    QCOMPARE(logOf(*run).count(QStringLiteral("observer")), 2);
    world.switchToGreedNeed(1);
    world.selectLootWinner(0, self);
    QVERIFY(!rolls.back().greedNeed);
    QVERIFY(!rolls.front().resolved);
    world.changeRaidRight(self, Host::RaidRight::LootMaster, Host::RightChange::Add);
    run->step(1);
    QCOMPARE(logOf(*run).count(QStringLiteral("master")), 2);
    world.removeMember(*member);
    world.selectLootWinner(0, *member);
    QVERIFY(!rolls.front().resolved);
    world.selectLootWinner(0, self);
    QCOMPARE(world.items().at(emu::ItemContainer::Inventory, 0), rolls.front().item);
    run->step(48);
    QVERIFY(rolls.back().resolved);
    QVERIFY(rolls.back().winner.isEmpty());
    QVERIFY(world.items().lootContents().empty());
    QCOMPARE(logOf(*run).count(QStringLiteral("finished")), 2);
    QVERIFY(run->handlerErrors().empty());
}

// The negative control of the whole tick: without a step, nothing moves --
// reading the world through Lua is not time passing.
void TestEmuWorldClock::nothingMovesWithoutAStep() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т", "buffs": [
            { "sysName": "Short", "durationMs": 1000, "remainingMs": 50 }
        ] },
        "globalCooldownRemainingMs": 100
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QString(), *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const std::optional<emu::ScriptError> read = runtime->evaluate(
        QStringLiteral("assert(avatar.GetGlobalCooldown().remaining == 100)"));
    QVERIFY2(!read.has_value(), qPrintable(read ? read->message : QString()));
    QCOMPARE(remainingOf(*runtime, QStringLiteral("Short")), std::optional<std::int64_t>{50});
    QCOMPARE(runtime->world()->settings().globalCooldownRemainingMs, 100);
}

} // namespace

QTEST_MAIN(TestEmuWorldClock)
#include "test_emu_world_clock.moc"
