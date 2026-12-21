// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: the avatar -- spells, casting, movement, builds, mounts.

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <utility>

#include <QFile>
#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/world_sheet.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;

namespace {

class TestEmuWorldCharacter : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theChatLineIsParsedAndTheStatPointsAreSpentOnce();
    void aSlashCommandTheClientDoesNotKnowReachesTheAddon();
    void theSpellBookChecksEligibilityAndCasterResources();
    void aContextActionsCooldownIsClampedLikeASpells();
    void contextActionsFollowSpellsItemsAndTheWorldClock();
    void selectingTheCorpseAddsOneLootAction();
    void dailyItemCooldownDrivesContextAvailability();
    void theChargenSceneKeepsWhatItWasToldEvenWithNothingToDraw();
    void remortIdsRemainDistinctAcrossTheLuaBoundary();
    void theHairdresserEditsThePlayerRatherThanANewCharacter();
    void theHairdresserNamesBothTrioCompanions();
    void loadingScreenGoalsExposeEligibleResourcesOrNil();
    void theCharacterSheetIsOneStatRecordReusedEverywhere();
    void whatTheClientKnowsAboutASpellAndAboutItself();
    void castingIsStateAScriptReadsBackAndNotJustSomethingThatHappens();
    void castingStartsCooldownsForEveryLuaEntryPoint();
    void howTheAvatarMovesAndWhatItIsStandingAt();
    void thePetAndTheMachineryOneClassEachRunsOn();
    void theBuildsTheClassChangerAndTheTwoBenches();
    void classChangerPreview();
    void classChangerGemChoices();
    void sparkCostDuringRespawn();
    void workshopAlchemy();
    void mountSummonsUseTheCastClock();
    void theMountsTalentGridTheMetamorphAndWhatSomebodyElseIsRiding();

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

void TestEmuWorldCharacter::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

// Two state pairs that only mean anything if they remember. The chat line is
// written raw and read back PARSED -- which slash command the client found and
// what was left over -- and an addon offering a chat box shows the parse, so a
// constant answer would show the same one forever. The stat points are
// earmarked and then committed, and the earmark must not be spendable twice.
void TestEmuWorldCharacter::theChatLineIsParsedAndTheStatPointsAreSpentOnce() {
    const auto runtime = start(QStringLiteral(
        "mission.SetChatInputText(userMods.ToWString('/say привет всем'), 0)\n"
        "local input = mission.GetChatInput()\n"
        "assert(input.hasPrefix == true, 'a slash command was not recognised')\n"
        "assert(userMods.FromWString(input.cmdName) == 'say', 'cmd: '"
        " .. userMods.FromWString(input.cmdName))\n"
        "assert(userMods.FromWString(input.cmdArg) == 'привет всем', 'arg')\n"
        // Plain text is not a command, and the fields say so rather than
        // repeating the last parse.
        "mission.SetChatInputText(userMods.ToWString('просто текст'), 0)\n"
        "input = mission.GetChatInput()\n"
        "assert(input.hasPrefix == false, 'plain text was read as a command')\n"
        "assert(userMods.FromWString(input.text) == 'просто текст', 'text')\n"
        "mission.ClearChatInput()\n"
        "assert(userMods.FromWString(mission.GetChatInput().text) == '', 'clear')\n"
        // Five free points: earmarking three leaves two, and asking for three
        // more is refused rather than overdrawn.
        "assert(avatar.GetFreeStatPointsToDistribute() == 5, 'free points')\n"
        "assert(avatar.CanImproveInnateStats() == true, 'cannot improve with points free')\n"
        "avatar.ImproveInnateStat(1, 3)\n"
        "assert(avatar.GetFreeStatPointsToDistribute() == 2, 'after earmarking three')\n"
        "avatar.ImproveInnateStat(2, 3)\n"
        "assert(avatar.GetFreeStatPointsToDistribute() == 2, 'overdrawn')\n"
        "assert(avatar.GetStatPointsToDistribute()[1] == 3, 'the earmark itself')\n"
        // Committing spends them for good; the earmark is gone and cannot be
        // committed a second time.
        "avatar.DistributeStatPoints()\n"
        "assert(avatar.GetFreeStatPointsToDistribute() == 2, 'after committing')\n"
        "avatar.DistributeStatPoints()\n"
        "assert(avatar.GetFreeStatPointsToDistribute() == 2, 'committed twice')\n"
        "assert(next(avatar.GetStatPointsToDistribute()) == nil, 'the earmark survived')\n"
        // Two returns, not a table.
        "local left, whole = avatar.GetHearthStoneCooldown()\n"
        "assert(left == 0 and whole > 0, 'cooldown: ' .. tostring(left) .. '/' .. tostring(whole))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The chat box's other half: what the client does with a line when the player
// SENDS it. A slash command it knows -- the fixture's четыре: группа, гильдия,
// шёпот, гримаса -- it handles itself; any other it cannot parse, and that is
// EVENT_UNKNOWN_SLASH_COMMAND, the only way an addon is ever handed a command
// of its own (ModernUI's /mui, AceConsole's RegisterChatCommand). A run that
// never sent it could not be told a single one.
void TestEmuWorldCharacter::aSlashCommandTheClientDoesNotKnowReachesTheAddon() {
    const auto runtime = start(QStringLiteral(
        "Global('heard', {})\n"
        "common.RegisterEventHandler(function(params)\n"
        "  heard[#heard + 1] = userMods.FromWString(params.text)\n"
        "end, 'EVENT_UNKNOWN_SLASH_COMMAND')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->sendChatLine(QStringLiteral("/mui lock"));
    // The client's own command, typed in capitals: matched by alias, case
    // aside, because the alias is what a player types.
    runtime->sendChatLine(QStringLiteral("/ГРУППА всем привет"));
    runtime->sendChatLine(QStringLiteral("/mdm"));
    runtime->sendChatLine(QStringLiteral("просто текст"));

    const QByteArray probe = QByteArrayLiteral(
        "LogInfo(table.concat(heard, '|'))\n"
        // The chat box kept the last line, parsed, as SetChatInputData would.
        "LogInfo(userMods.FromWString(mission.GetChatInput().text))\n");
    QVERIFY(runtime->vm().run(std::span<const char>(probe), "probe").has_value());
    const QStringList said = testsupport::saidByTheAddon(*runtime);
    QCOMPARE_GE(said.size(), 2);
    // The line as typed, slash and all -- and only the two the client could
    // not place.
    QCOMPARE(said.at(said.size() - 2), QStringLiteral("/mui lock|/mdm"));
    QCOMPARE(said.back(), QStringLiteral("просто текст"));

    // What a run cannot do with the other two is said, once.
    int channelRemarks = 0;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::StandIn && line.subject == u"chat channels")
            ++channelRemarks;
    QCOMPARE(channelRemarks, 1);
}

// The spell-book clamp, on the one cooldown parse that lacked it: a context
// action whose file claims more remaining than the whole cooldown would draw
// a ring past full.
void TestEmuWorldCharacter::aContextActionsCooldownIsClampedLikeASpells() {
    const auto parsed = WorldFixture::fromJson(R"({
        "avatar": { "name": "Т" },
        "contextActions": [
            { "sysType": "Full", "cooldownMs": 1000, "cooldownRemainingMs": 5000 },
            { "sysType": "Half", "cooldownMs": 1000, "cooldownRemainingMs": 400 }
        ]
    })");
    QVERIFY(parsed.has_value());
    const auto runtime = start(QStringLiteral(
        "local actions = avatar.GetContextActions(false)\n"
        "local a = avatar.GetContextActionCooldown(actions[1])\n"
        "assert(a.remainingMs == a.durationMs, 'clamped to its own cooldown')\n"
        // An in-range value is left exactly alone -- the clamp is not a rewrite.
        "local b = avatar.GetContextActionCooldown(actions[2])\n"
        "assert(b.remainingMs == 400, 'kept: ' .. tostring(b.remainingMs))\n"),
        *parsed);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuWorldCharacter::contextActionsFollowSpellsItemsAndTheWorldClock() {
    auto fixture = WorldFixture::fromJson(R"({
        "globalCooldownMs": 100,
        "spells": [{"sysName": "Spark", "prepareDurationMs": 100, "cooldownMs": 200}],
        "containers": [{"slotType": "ITEM_CONT_INVENTORY", "size": 6, "filled": [
            {"slot": 1, "item": {"sysName": "Tea", "kinds": {"usable": true}}},
            {"slot": 5, "item": {"sysName": "Tea", "kinds": {"usable": true}}}
        ]}],
        "contextActions": [
            {"sysType": "ENUM_CONTEXT_ACTION_TYPE_ITEM", "item": "Tea", "cooldownMs": 250},
            {"sysType": "ENUM_CONTEXT_ACTION_TYPE_SPELL", "spell": "Spark", "priority": 20},
            {"sysType": "ENUM_CONTEXT_ACTION_TYPE_SPELL", "spell": "Missing", "fromMount": true}
        ]
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        Global('ids', avatar.GetContextActions())
        assert(#ids == 3 and #avatar.GetContextActions(false) == 2)
        assert(mount.GetActiveContextActions()[1] == ids[3])
        assert(not avatar.GetContextActionInfo(ids[3]).enabled)
        Global('tea', avatar.GetContextActionInfo(ids[1]).itemId)
        assert(tea and avatar.GetContextActionInfo(ids[2]).priority == 20)
        common.RegisterEventHandler(function()
            local info = avatar.GetContextActionInfo(ids[2])
            assert(not info.enabled and info.cooldown.remainingMs == 200)
        end, 'EVENT_ACTION_PROGRESS_START')
        Global('changes', 0)
        common.RegisterEventHandler(function()
            changes = changes + 1
            for i, id in ipairs(avatar.GetContextActions()) do
                assert(id == ids[i])
                local full = avatar.GetContextActionInfo(id)
                local short = avatar.GetContextActionShortInfo(id)
                assert(full.enabled == short.enabled)
                if full.cooldown then
                    local cd = avatar.GetContextActionCooldown(id)
                    assert(cd.remainingMs == short.cooldown.remainingMs)
                    assert(cd.remainingMs == full.cooldown.remainingMs)
                end
            end
        end, 'EVENT_CONTEXT_ACTIONS_CHANGED')
    )lua"),
                           std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    auto& world = *run->world();
    QVERIFY(!world.useContextAction(2));
    QVERIFY(!world.useContextAction(3));
    QVERIFY(world.useContextAction(1));
    QVERIFY(!world.useContextAction(1));
    QVERIFY(world.useContextAction(0));
    QVERIFY(!world.useContextAction(0));
    run->step(199);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(changes == 2)
        assert(avatar.GetContextActionCooldown(ids[2]).remainingMs == 1)
        assert(avatar.GetContextActionInfo(ids[1]).itemId ~= tea)
        assert(avatar.GetContextActionInfo(ids[1]).cooldown.remainingMs == 51)
    )lua")));
    run->step(1);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(changes == 3 and avatar.GetContextActionInfo(ids[2]).enabled)
        assert(not avatar.GetContextActionInfo(ids[1]).enabled)
    )lua")));
    run->step(50);
    QVERIFY(world.useContextAction(0));
    run->step(250);
    QVERIFY(!world.useContextAction(0));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local empty = avatar.GetContextActionInfo(ids[1])
        assert(changes == 5 and not empty.enabled and empty.itemId == nil)
        avatar.RunSpell(avatar.GetSpellBook()[1])
        assert(changes == 6 and not avatar.GetContextActionShortInfo(ids[2]).enabled)
    )lua")));
    run->step(200);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local order = ''
        common.RegisterEventHandler(function() order = order .. 'start' end,
                                    'EVENT_ACTION_PROGRESS_START')
        common.RegisterEventHandler(function() order = order .. 'finish' end,
                                    'EVENT_ACTION_PROGRESS_FINISH')
        common.RegisterEventHandler(function() avatar.StopCasting() end,
                                    'EVENT_CONTEXT_ACTIONS_CHANGED')
        avatar.RunSpell(avatar.GetSpellBook()[1])
        assert(order == 'startfinish', order)
    )lua")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldCharacter::dailyItemCooldownDrivesContextAvailability() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1,"filled":[
            {"slot":0,"item":{"sysName":"Tea","stateCooldownMs":50,"kinds":{"usable":true}}}
        ]}],
        "contextActions":[{"sysType":"ENUM_CONTEXT_ACTION_TYPE_ITEM","item":"Tea","cooldownMs":25}]
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        Global('id', avatar.GetContextActions()[1])
        Global('tea', avatar.GetInventoryItemId(0))
        Global('changed', 0)
        assert(not avatar.CheckCanUseItem(tea, false))
        avatar.UseItem(tea)
        common.RegisterEventHandler(function() changed = changed + 1 end,
                                    'EVENT_CONTEXT_ACTIONS_CHANGED')
        common.RegisterEventHandler(function()
            local info = avatar.GetContextActionInfo(id)
            assert(not info.enabled and not info.itemId and info.cooldown.remainingMs == 25)
        end, 'EVENT_INVENTORY_CHANGED')
    )lua"),
                           std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    run->step(49);
    QVERIFY(!run->world()->useContextAction(0));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local cd = avatar.GetContextActionCooldown(id)
        assert(changed == 0 and itemLib.GetStateCooldownMs(tea) == 1)
        assert(cd.durationMs == 50 and cd.remainingMs == 1)
    )lua")));
    run->step(1);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(changed == 1 and avatar.CheckCanUseItem(tea, false))
        assert(not itemLib.GetStateCooldownMs(tea) and avatar.GetContextActionInfo(id).enabled)
    )lua")));
    QVERIFY(run->world()->useContextAction(0));
    QVERIFY(!run->evaluate(QStringLiteral("assert(changed == 2)")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldCharacter::selectingTheCorpseAddsOneLootAction() {
    auto fixture = WorldFixture::fromJson(R"({
        "mobs": [{"name": "Boss"}],
        "loot": {"source": "Boss", "open": false, "money": 3, "rolls": [
            {"item":{"sysName":"Prize","resourceIntId":123},"remainingMs":50}
        ]}
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        assert(#avatar.GetContextActions() == 0)
        assert(not common.GetResourceFromIntId(123))
        Global('appeared', 0)
        Global('selected', 0)
        Global('withdrawn', 0)
        common.RegisterEventHandler(function() selected = selected + 1 end,
                                    'EVENT_LOOT_BAG_SELECTED')
        common.RegisterEventHandler(function()
            assert(avatar.GetLootBagSlots().money == 0)
            withdrawn = withdrawn + 1
        end, 'EVENT_LOOT_BAG_MONEY_DISAPPEARED')
        Global('gone', 0)
        common.RegisterEventHandler(function()
            assert(common.GetResourceFromIntId(123))
            appeared = appeared + 1
        end, 'EVENT_LOOT_BAG_APPEARED')
        common.RegisterEventHandler(function() gone = gone + 1 end, 'EVENT_LOOT_BAG_DISAPPEARED')
        Global('changes', 0)
        common.RegisterEventHandler(function() changes = changes + 1 end,
                                    'EVENT_CONTEXT_ACTIONS_CHANGED')
    )lua"),
                           std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    auto& world = *run->world();
    const auto source = world.lootSource();
    QVERIFY(source);
    world.setTargetSlot(source);
    QVERIFY(world.contextActions().empty());
    world.setVitality(*source, emu::WorldHost::Vitality::Dead);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        Global('lootAction', avatar.GetContextActions()[1])
        local info = avatar.GetContextActionInfo(lootAction)
        assert(changes == 1 and info.enabled and info.objectId == avatar.GetTarget())
        assert(info.sysType == 'ENUM_CONTEXT_ACTION_TYPE_LOOT')
        assert(userMods.FromWString(info.name) == 'Собрать добычу')
    )lua")));
    world.setTargetSlot(std::nullopt);
    QVERIFY(!world.useContextAction(0));
    QVERIFY(
        !run->evaluate(QStringLiteral("assert(avatar.GetContextActionInfo(lootAction) == nil)")));
    world.setTargetSlot(source);
    QVERIFY(world.useContextAction(0));
    QVERIFY(!run->evaluate(QStringLiteral("avatar.CloseLootBag()")));
    QVERIFY(world.useContextAction(0));
    world.setVitality(*source, emu::WorldHost::Vitality::Alive);
    QVERIFY(!world.lootAvailable() && !world.items().lootBagOpen());
    world.setVitality(*source, emu::WorldHost::Vitality::Dead);
    run->step(1);
    QVERIFY(world.useContextAction(0));
    QVERIFY(world.takeLootMoney());
    QVERIFY(!world.useContextAction(0));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(changes == 6 and #avatar.GetContextActions() == 0)
        assert(appeared == 2 and gone == 2 and selected == 1 and withdrawn == 1)
        assert(avatar.GetContextActionShortInfo(lootAction) == nil)
        assert(avatar.GetContextActionCooldown(lootAction) == nil)
    )lua")));
}

void TestEmuWorldCharacter::theSpellBookChecksEligibilityAndCasterResources() {
    auto fixture = WorldFixture::builtin();
    fixture.spells.at(1).manaCost = 15'000;
    const auto runtime = start(QStringLiteral(
        "local book = avatar.GetSpellBook()\n"
        // Three combat spells and the two wardrobe auras the character has
        // learned. The auras are in the book because HAVING one is what
        // avatar.HasSpell answers -- the wardrobe lists a third they do not.
        "assert(#book == 5, 'spells: ' .. tostring(#book))\n"
        "assert(common.GetApiType(book[1]) == 'SpellId', 'a spell is a resource')\n"
        "local t = {}\n"
        "t[book[1]] = 'stored'\n"
        "assert(t[avatar.GetSpellBook()[1]] == 'stored', 'a SpellId is not a stable key')\n"
        "assert(avatar.HasSpell(book[1]) == true, 'the avatar knows its own spell')\n"
        "local d = spellLib.GetDescription(book[1])\n"
        "assert(userMods.FromWString(d.name) == 'Рассечение', 'name')\n"
        "assert(common.GetApiType(d.description) == 'ValuedText', 'description is a ValuedText')\n"
        "assert(spellLib.GetSysName(book[1]) == 'Spell_Cleave', 'sysName')\n"
        // An area spell has a radius; one that is not has zero, which the card
        // makes the documented answer rather than an absent field.
        "assert(spellLib.GetCurrentValues(book[1]).radius > 0, 'the cone has a radius')\n"
        "assert(spellLib.GetCurrentValues(book[2]).radius == 0, 'the charge is not an area spell')\n"
        "assert(spellLib.GetCurrentValues(book[2]).minRange > 0, 'the charge has a minimum range')\n"
        // Cooldown remaining never exceeds the whole, and the charge ignores GCD.
        "local cd = spellLib.GetCooldown(book[1])\n"
        "assert(cd.remainingMs > 0 and cd.remainingMs <= cd.durationMs, 'cooldown')\n"
        "assert(spellLib.GetCooldown(book[2]).ignoreGlobalCooldown == true, 'gcd')\n"
        "assert(spellLib.GetState(book[3]).enabled == false, 'the shout is disabled')\n"
        "assert(spellLib.CanRunAvatar(book[1]) == true, 'eligibility ignores cooldown')\n"
        "assert(spellLib.CanRunAvatar(book[2]) == false, 'the charge is unaffordable')\n"
        "assert(spellLib.CanRunAvatar(book[2], true) == true, 'ignore caster resources')\n"
        "assert(spellLib.CanRunAvatar(book[3], true) == false, 'the shout is disabled')\n"
        "assert(spellLib.CanRunAvatarEx(book[2]) == true, 'the spell is eligible for this avatar')\n"
        "assert(spellLib.CanRunAvatarEx(book[3]) == true, 'extended eligibility ignores enabled state')\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The five catalogues, and the thing that makes them worth separate types: the
// wardrobe's three levels are three DIFFERENT id kinds, because the docs type
// them separately. A collection id handed where a category is wanted has to
// come back nil rather than half-work.
// remortCreation is a 3D scene and this emulator has no renderer -- but almost
// none of the library is about DRAWING. It is about state a panel reads back,
// and the check that says so is that every writer here can be observed through
// a reader: the zoom cycles, the figures appear and go, the camera path is kept.
void TestEmuWorldCharacter::theChargenSceneKeepsWhatItWasToldEvenWithNothingToDraw() {
    const auto runtime = start(QStringLiteral(
        // The catalogue first: two factions, and the indices GetAvatarTemplate
        // takes are positions in it.
        "local info = remortCreation.GetAvatarTemplatesInfo()\n"
        "assert(info.growthCount == 3, 'growth')\n"
        "assert(info.factions[0] ~= nil and info.factions[2] == nil, 'two factions, from 0')\n"
        "assert(userMods.FromWString(info.factions[0].name) == 'Лига', 'the first faction')\n"
        "assert(info.factions[0].races[1].sysName == 'Elf', 'the second race')\n"
        "local rc = remortCreation.GetAvatarTemplatesRaceClassInfo(0, 0, 1)\n"
        "assert(rc.sysName == 'Kanian_Priest', 'race-class: ' .. tostring(rc.sysName))\n"
        "assert(remortCreation.GetAvatarTemplatesRaceClassInfo(0, 0, 9) == nil, 'past the end')\n"
        // Variations are not actual until they are asked for -- that is the
        // whole point of the flag, and of GetVariationsStatus.
        "assert(remortCreation.GetVariationsStatus().isActual == false, 'actual too early')\n"
        "assert(remortCreation.GetVariationsStatus().isInProgress == false, 'no server to wait on')\n"
        "local kanian = remortCreation.GetAvatarTemplate({faction=0, race=0, class=0, sex=0})\n"
        "assert(kanian.hasActualVariationInfo == false, 'actual before asking')\n"
        "remortCreation.RequestAllVariations()\n"
        "assert(remortCreation.GetVariationsStatus().isActual == true, 'the request did nothing')\n"
        "kanian = remortCreation.GetAvatarTemplate({faction=0, race=0, class=0, sex=0})\n"
        "assert(kanian.hasActualVariationInfo == true, 'still not actual')\n"
        // A variation list is a SET of indices with true, not a count.
        "assert(kanian.primaryVariationTemplateInfo.faces[5] == true, 'six faces, from 0')\n"
        "assert(kanian.primaryVariationTemplateInfo.faces[6] == nil, 'a seventh face')\n"
        // A trio carries two extra tables and a pet; a single character neither.
        "assert(kanian.isTrio == false and kanian.maleVariationTemplateInfo == nil, 'not a trio')\n"
        "assert(kanian.pets == nil, 'a kanian brought a pet')\n"
        "local elf = remortCreation.GetAvatarTemplate({faction=0, race=1, class=0, sex=0})\n"
        "assert(elf.isTrio == true, 'the elves are a trio here')\n"
        "assert(elf.maleVariationTemplateInfo ~= nil and elf.femaleVariationTemplateInfo ~= nil,\n"
        "       'a trio with no companions')\n"
        "assert(elf.pets ~= nil, 'the trio brought no pet')\n"
        // The scene. Nobody is on one until a scene exists to stand on.
        "assert(remortCreation.GetSceneAvatarInfo() == nil, 'a figure with no scene')\n"
        "assert(remortCreation.IsZoomEnabled() == false, 'zoom with nobody to look at')\n"
        "remortCreation.SetSceneAvatar(1001)\n"
        "assert(remortCreation.GetSceneAvatarInfo() == nil, 'somebody stood on no scene')\n"
        "remortCreation.SetScene(mainForm, 'chargenScene')\n"
        "remortCreation.SetSceneAvatar(1001)\n"
        "local cast = remortCreation.GetSceneAvatarInfo()\n"
        "assert(cast ~= nil and cast.primaryId ~= nil and cast.petId ~= nil, 'the cast')\n"
        "assert(cast.trio2Id == nil, 'a single character brought companions')\n"
        // The zoom is a CYCLE, so there is a state where neither question is true.
        "assert(remortCreation.IsZoomEnabled() == true, 'zoom is still off')\n"
        "assert(remortCreation.IsZoomOnFace() == false and remortCreation.IsZoomOnFar() == false,\n"
        "       'the middle is neither end')\n"
        "remortCreation.ToggleZoom()\n"
        "assert(remortCreation.IsZoomOnFace() == true, 'the first toggle')\n"
        "remortCreation.ToggleZoom()\n"
        "assert(remortCreation.IsZoomOnFar() == true, 'the second toggle')\n"
        // A trio template puts four figures on instead of two.
        "remortCreation.SetSceneAvatarByTemplate({faction=0, race=1, class=0, sex=0}, true, false)\n"
        "local trio = remortCreation.GetSceneAvatarInfo()\n"
        "assert(trio.trio2Id ~= nil and trio.trio3Id ~= nil, 'the companions')\n"
        "assert(trio.trio2Id ~= trio.primaryId, 'two figures share one id')\n"
        // Per-figure state, read back through the id the scene handed out.
        "remortCreation.SetSceneCharacterScaleFactor(trio.primaryId, 1.5)\n"
        "remortCreation.RotateSceneCharacter(trio.primaryId, 20)\n"
        // A variation table with a list part: only the named keys are
        // variations, and walking past the numbered ones is not an error.
        "remortCreation.SetSceneCharacterVariation(trio.primaryId, {3, 5, hair = 2})\n"
        // Removing the cast takes the figures with it, and removing the scene
        // takes the camera route too.
        "remortCreation.RemoveSceneAvatar()\n"
        "assert(remortCreation.GetSceneAvatarInfo() == nil, 'the cast outlived its removal')\n"
        "remortCreation.RemoveScene()\n"
        "assert(remortCreation.IsZoomEnabled() == false, 'zoom outlived the scene')\n"
        // The alternate bodies. The active one is NOT the primary, which is the
        // only arrangement where IsAlt and GetMainName both do their work.
        "assert(remort.CanGetRemortsList() == true, 'one body only')\n"
        "local bodies = remort.GetRemortsList()\n"
        "assert(bodies[1] ~= nil and bodies[4] == nil, 'three bodies, from 1')\n"
        "assert(bodies[1].isPrimary == true and bodies[1].isActive == false, 'the main')\n"
        "assert(bodies[2].isActive == true, 'the one being played')\n"
        "assert(bodies[3].sysClassName == nil, 'a body with no class named it')\n"
        "assert(remort.IsAlt(avatar.GetId()) == true, 'the avatar is in an alt body')\n"
        "assert(remort.IsAlt(avatar.GetTarget()) == false, 'a dummy has an account')\n"
        "assert(userMods.FromWString(remort.GetMainName(avatar.GetId())) == 'Тестировщик', 'main')\n"
        "remort.SwitchRemort(bodies[3].id, true)\n"
        "assert(remort.GetRemortsList()[3].isActive == true, 'the switch did nothing')\n"
        "assert(remort.GetRemortsList()[2].isActive == false, 'two bodies at once')\n"
        // Anonymous: still an alt, and still no main name.
        "assert(remort.IsAlt(avatar.GetId()) == true, 'the anonymous body is not an alt')\n"
        "assert(remort.GetMainName(avatar.GetId()) == nil, 'an anonymous body named its main')\n"
        // The soul graph, and a selection that survives being read back.
        "local graph = soulProgressLib.GetTalentGraph()\n"
        "assert(graph.version == 4 and #graph.nodes == 4 and #graph.edges == 4, 'the graph')\n"
        "assert(graph.nodes[1].start == true and graph.nodes[2].start == false, 'the root')\n"
        "assert(graph.nodes[2].socket ~= nil and graph.nodes[3].socket == nil, 'sockets')\n"
        "assert(graph.nodes[4].quality == ITEM_QUALITY_LEGENDARY, 'quality')\n"
        "assert(#soulProgressLib.GetSelectedTalents() == 2, 'the fixture selection')\n"
        // A node nobody drew is dropped rather than stored.
        "soulProgressLib.SelectSoulTalents({1, 3, 99})\n"
        "local picked = soulProgressLib.GetSelectedTalents()\n"
        "assert(#picked == 2 and picked[1] == 1 and picked[2] == 3, 'a phantom node was kept')\n"
        // A reroll goes back to the start nodes -- not to nothing, which would
        // leave a soul the player cannot build from.
        "soulProgressLib.RerollSoulTalents()\n"
        "local after = soulProgressLib.GetSelectedTalents()\n"
        "assert(#after == 1 and after[1] == 1, 'the reroll cleared the root too')\n"
        "assert(soulProgressLib.GetMaxLevel() == 100, 'max level')\n"
        "assert(soulProgressLib.GetInfo().minSoulExpLevel == 20, 'min level')\n"
        "assert(soulProgressLib.GetRerollPrice() == 250000, 'reroll price')\n"
        // Experience is a NUMBER, and so is a loot scheme: `1e300` has no integer
        // to become. Each stays preposterous instead of going through a cast
        // that is undefined (and that used to land on the most negative value).
        "assert(soulProgressLib.GetSoulLevelForExperience(2500) == 2, 'the straight line')\n"
        "assert(soulProgressLib.GetSoulLevelForExperience(1e300) > 0, 'a huge experience')\n"
        "assert(soulProgressLib.GetSoulLevelForExperience(0/0) == 0, 'no experience at all')\n"
        "loot.SetLootScheme(1e300)\n"
        "assert(loot.GetLootScheme() == 2147483647, 'scheme: ' .. tostring(loot.GetLootScheme()))\n"
        "loot.SetMinItemQualityForLootScheme(-1e300)\n"
        "assert(loot.GetMinItemQualityForLootScheme() == -2147483648, 'quality')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldCharacter::remortIdsRemainDistinctAcrossTheLuaBoundary() {
    const auto fixture = WorldFixture::fromJson(R"({"chargen":{"remorts":[
        {"name":"Main","id":9007199254740992,"primary":true,"active":true},
        {"name":"Alt","id":9007199254740993},
        {"name":"Another","id":1}
    ]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local bodies = remort.GetRemortsList()
        assert(bodies[1].id == 9007199254740992 and bodies[3].id == 1)
        assert(bodies[2].id ~= bodies[1].id and bodies[2].id ~= bodies[3].id)
        assert(not pcall(remort.SwitchRemort, 1.9, false))
        assert(not pcall(remort.SwitchRemort, 0/0, false))
        assert(remort.GetRemortsList()[1].isActive)
        remort.SwitchRemort(bodies[2].id, false)
        assert(remort.GetRemortsList()[2].isActive)
        remort.SwitchRemort(bodies[1].id, false)
        assert(remort.GetRemortsList()[1].isActive)
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

// The hairdresser and the character-creation screen are the SAME scene in the
// client, so seventeen of changeRoom's calls are remortCreation's own. What is
// different is that this one edits the PLAYER.
void TestEmuWorldCharacter::theHairdresserEditsThePlayerRatherThanANewCharacter() {
    const auto runtime = start(QStringLiteral(
        "local look = changeRoom.GetPlayerIndexes()\n"
        "assert(look.primary ~= nil, 'the player has no primary character')\n"
        "assert(look.secondary == nil and look.tertiary == nil and look.pet == nil, 'a warrior "
        "with a trio and a pet')\n"
        "assert(userMods.FromWString(look.primary.name) == 'Тестировщик', 'whose look')\n"
        "assert(look.primary.sexId == SEX_MALE, 'the sex is the constant, not a number')\n"
        "assert(look.primary.variations.hair == 4, 'the hair index')\n"
        "assert(changeRoom.GetCosts == nil and apitype(changeRoom.GetTicketCurrencyId()) == "
        "'CurrencyId')\n"
        // The scene is shared with remortCreation, and so is its zoom.
        "assert(changeRoom.IsZoomOnFar() == remortCreation.IsZoomOnFar(), 'two scenes')\n"
        "changeRoom.ToggleZoom()\n"
        "assert(changeRoom.IsZoomOnFar() == remortCreation.IsZoomOnFar(), 'they drifted apart')\n"
        // Use writes the chosen variations back, and reading them shows it.
        "changeRoom.Use(true, { hair = 7, face = 1 })\n"
        "local after = changeRoom.GetPlayerIndexes()\n"
        "assert(after.primary.variations.hair == 7, 'the haircut did not take')\n"
        "assert(after.primary.variations.face == 1, 'nor the face')\n"
        "assert(after.primary.variations.body == 2, 'and nothing else moved')\n"
        // A key the character's own template does not carry is not invented.
        "changeRoom.Use(true, { wings = 3 })\n"
        // Nor is a numbered entry, and walking past one is not an error.
        "changeRoom.Use(true, { 5, 6, hair = 8 })\n"
        "assert(changeRoom.GetPlayerIndexes().primary.variations.hair == 8, 'next to a list')\n"
        "assert(changeRoom.GetPlayerIndexes().primary.variations.wings == nil, 'wings')\n"
        // The template is the avatar's own race, asked for by sex.
        "local template = changeRoom.GetAvatarTemplate(true)\n"
        "assert(template ~= nil, 'the avatar race has no template')\n"
        "assert(template.isTrio == false, 'a kanian warrior is not a trio')\n"
        "assert(template.primaryVariationTemplateInfo.hairs ~= nil, 'the hair variations')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

void TestEmuWorldCharacter::theHairdresserNamesBothTrioCompanions() {
    auto fixture = WorldFixture::fromJson(R"({
        "changeRoom":{"primary":{"name":"One"}, "trio2":{"name":"Two"}, "trio3":{"name":"Three"}}
    })");
    QVERIFY(fixture.has_value());
    const auto run = start(QStringLiteral(R"(
        local parts = changeRoom.GetPlayerIndexes()
        assert(userMods.FromWString(parts.secondary.name) == 'Two')
        assert(userMods.FromWString(parts.tertiary.name) == 'Three')
        assert(parts.trio2 == nil and parts.trio3 == nil)
    )"),
                           std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run != nullptr);
}

void TestEmuWorldCharacter::loadingScreenGoalsExposeEligibleResourcesOrNil() {
    const auto fixture = WorldFixture::fromJson(R"({"allodsGoals":[
        {"sysName":"shown","title":"Here","description":"Long","shortDescription":"Short","done":true,
         "showOnLoadingScreen":true,"stages":[{"sysName":"hidden"}]},
        {"sysName":"hidden","title":"Shared stage","showOnLoadingScreen":false}]})");
    QVERIFY(fixture.has_value());
    const auto visible = start(QStringLiteral(R"(
        local ids = common.GetAllodsGoalsOnLoadingScreen()
        assert(#ids == 1)
        local info = ids[1]:GetInfo()
        assert(userMods.FromWString(info.title) == 'Here' and userMods.FromWString(info.shortDescription) == 'Short')
        local stage = info.stages[1]
        assert(userMods.FromWString(stage:GetInfo().title) == 'Shared stage')
        local goals = common.GetAllodsGoals()
        assert(ids[1] == goals[0].goalId and stage == goals[0].stages[0].goalId and stage == goals[1].goalId)
    )"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(visible != nullptr);
    auto hidden = *fixture;
    hidden.allodsGoals.front().showOnLoadingScreen = false;
    const auto empty = start(
        QStringLiteral("assert(common.GetAllodsGoalsOnLoadingScreen() == nil)"), std::move(hidden));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(empty != nullptr);
}

// The character sheet. Six cards say "возвращаемые значения как в
// avatar.GetInnateStats()", so there is ONE stat record and everything answers
// it -- and `effective` is derived, so a sheet can never fail to add up.
void TestEmuWorldCharacter::theCharacterSheetIsOneStatRecordReusedEverywhere() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // The NINE innate stats, indexed from ZERO by the enum's own values.
        // Nine and not some count of ours: the client's own interface script
        // declares ENUM_InnateStats_Power as 9 and keeps going, so the API's own
        // names fill 0..8 exactly.
        "local stats = avatar.GetInnateStats()\n"
        "assert(countFromZero(stats) == 9, 'nine innate stats')\n"
        "assert(ENUM_InnateStats_Plain == 0 and ENUM_InnateStats_CritChance == 8, 'the "
        "range')\n"
        "local plain = stats[ENUM_InnateStats_Plain]\n"
        "assert(plain.sysName == 'ENUM_InnateStats_Plain', 'keyed by the enum')\n"
        "assert(plain.base == 120, 'the base')\n"
        // effective = base + every source, and nothing writes it down.
        "assert(plain.effective == 120 + 15 + 40 + 6 + 10, 'the sum: '"
        " .. tostring(plain.effective))\n"
        "assert(plain.talents == 15 and plain.equipment == 40, 'the sources')\n"
        "assert(plain.enchants == 6 and plain.buffs == 10, 'and the other two')\n"
        "assert(plain.isCursed == false, 'cursed out of nowhere')\n"
        "assert(stats[ENUM_InnateStats_Rage].isCursed == true, 'the cursed one')\n"
        // The derived numbers, and `next` one point higher.
        "assert(plain.secondary.current.N1 == 2.5 + 0.5 * plain.effective, 'current')\n"
        "assert(plain.secondary.next.N1 =="
        " plain.secondary.current.N1 + 0.5, 'one point more')\n"
        "assert(plain.secondary.current.isLow == false, 'low out of nowhere')\n"
        "assert(stats[ENUM_InnateStats_Endurance].secondary.current.isLow == true, "
        "'the low')\n"
        // A stat the fixture never named is all zeroes under its enum name --
        // not a hole in a documented range.
        //
        // The resistances carry the OTHER form of their own name: the index is
        // RESISTANCE_NATURE and the record says ENUM_ENATURE, because the docs
        // give the family both a numeric and a string spelling.
        "local nature = avatar.GetResistances()[RESISTANCE_NATURE]\n"
        "assert(nature.enchants == 20, 'a resistance')\n"
        "assert(nature.sysName == 'ENUM_ENATURE', 'the string form of the same one')\n"
        "assert(countFromZero(avatar.GetResistances()) == 4, 'four resistances')\n"
        // The four singles answer the SAME record -- except for its name, which
        // the docs say outright those four do not carry.
        "assert(avatar.GetPower().effective == 4200 + 800 + 150, 'power')\n"
        "assert(avatar.GetPower().sysName == nil, 'the singles have no sysName')\n"
        "assert(avatar.GetManaRegen().sysName == nil, 'the regen has none either')\n"
        "assert(avatar.GetPower().secondary ~= nil, 'a single stat lost its derived "
        "numbers')\n"
        "assert(avatar.GetStamina().base == 140, 'stamina')\n"
        "local regen = avatar.GetManaRegen()\n"
        "assert(regen.effective == 42 + 6 + 4 and regen.tickMs == 2000, 'the regen "
        "tick')\n"
        "assert(avatar.GetMainhandSpeed().effective == 2.05, 'the mainhand speed')\n"
        "assert(avatar.GetMainhandSpeed().secondary == nil, 'a speed is not a stat')\n"
        "assert(avatar.GetOffhandSpeed().base == 1.8, 'the offhand')\n"
        "assert(avatar.GetRangedSpeed().base == avatar.GetRangedSpeed().effective, "
        "'ranged')\n"
        // The earmarked points are on top of the base.
        "local improved = avatar.GetImprovedInnateStats()\n"
        "assert(improved[ENUM_InnateStats_Plain].base == 123, 'three points "
        "earmarked')\n"
        "assert(improved[ENUM_InnateStats_Vitality].base == 70, 'a stat nothing was "
        "put in')\n"
        "assert(avatar.GetInnateStatDescription('ENUM_InnateStats_Plain') ~= nil, "
        "'prose')\n"
        "assert(avatar.GetInnateStatDescription('ENUM_InnateStats_Endurance') == nil, "
        "'no prose')\n"
        // The special stats: the same record plus a name, a resource and a class.
        "local special = avatar.GetSpecialStats()\n"
        "assert(#special == 3, 'three special stats')\n"
        "assert(apitype(special[1].id) == 'SpecialStatId', 'a special stat is a "
        "resource')\n"
        "assert(userMods.FromWString(special[1].name) == 'Шанс критического удара', "
        "'name')\n"
        "assert(special[1].effective == 8.5 + 3.25, 'the sum again')\n"
        "assert(special[1].description ~= nil, 'the description')\n"
        "assert(special[1].secondary == nil, 'a special stat IS a derived number')\n"
        // The patron's bonus.
        "local bonuses = avatar.GetStatsBonusesPart()\n"
        "assert(bonuses.fairyBonus.statPointsCount == 25, 'the bonus')\n"
        "assert(bonuses.fairyBonus.currentStat == 1, 'which stat it sits on')\n"
        "assert(#bonuses.fairyBonus.stats == 2, 'and which it may move to')\n"
        "assert(bonuses.fairyBonus.stats[1].isAllowed == true, 'allowed')\n"
        // The recommendations, keyed by dress slot.
        "local wanted = avatar.GetRecommendedStats()\n"
        "assert(#wanted.commonGoldStats == 2, 'two gold recommendations')\n"
        "assert(wanted.commonGoldStats[2].innateType ~= nil, 'an innate one carries "
        "its type')\n"
        "assert(wanted.commonGoldStats[1].innateType == nil, 'a special one does "
        "not')\n"
        "assert(wanted.slots[DRESS_SLOT_HELM] ~= nil, 'keyed by the slot')\n"
        // Skills: an unlearned one has no score.
        "local skills = avatar.GetSkills()\n"
        "assert(countFromZero(skills) == 3, 'three skills')\n"
        "assert(apitype(skills[0]) == 'SkillId', 'a skill is a resource')\n"
        "local alchemy = avatar.GetSkillInfo(skills[0])\n"
        "assert(alchemy.score == 180 and alchemy.exp == 45, 'the learned one')\n"
        "assert(avatar.GetSkillInfo(skills[1]).exp == nil, 'a smooth skill has no "
        "percent')\n"
        "assert(avatar.GetSkillInfo(skills[2]).score == nil, 'an unlearned skill has a "
        "score')\n"
        "assert(avatar.GetMaxSkillScore(skills[0]) == 300, 'the ceiling in the game')\n"
        "assert(avatar.GetCurrentMaxSkillScore(skills[0]) == 225, 'the ceiling for "
        "now')\n"
        "assert(avatar.GetActiveCraftingSkill() == skills[0], 'what is being "
        "crafted')\n"
        // Proficiencies are OBJECTS and not resources.
        "local proficiencies = avatar.GetProficiencies()\n"
        "assert(countFromZero(proficiencies) == 2, 'two proficiencies')\n"
        "local heavy = avatar.GetProficiencyInfo(proficiencies[0])\n"
        "assert(userMods.FromWString(heavy.name) == 'Тяжёлая броня', 'which one')\n"
        "assert(heavy.sysInfo ~= nil and heavy.image ~= nil, 'the debug path and the "
        "icon')\n"
        "assert(avatar.GetProficiencyInfo(proficiencies[1]).image == nil, 'an icon "
        "nobody gave')\n"
        "assert(avatar.GetProficiencyInfo(skills[0]) == nil, 'a skill is a "
        "proficiency')\n"
        // Variables answer to BOTH a resource and an alias.
        "local variables = avatar.GetVariables()\n"
        "assert(countFromZero(variables) == 3, 'three variables')\n"
        "local ice = avatar.GetVariableInfo(variables[0])\n"
        "assert(ice.value == 3 and ice.maxValue == 5 and ice.sysDebugName == nil, 'the "
        "ice "
        "power')\n"
        "assert(ice.hasRelatedSpell == true, 'it feeds a spell')\n"
        "assert(avatar.GetVariableInfo('Variable_Rage').value == 40, 'found by "
        "alias')\n"
        "assert(avatar.GetVariableInfo('Variable_Nothing') == nil, 'an alias nobody "
        "has')\n"
        // The unlocks: three lists, and the categories narrow the same way.
        "assert(#avatar.GetUnlocks() == 3, 'three unlocks')\n"
        "assert(#avatar.GetInfiniteUnlocks() == 2, 'two of them endless')\n"
        "assert(#avatar.GetTemporaryUnlocks() == 1, 'one of them timed')\n"
        "local torch = avatar.GetUnlockInfo(avatar.GetUnlocks()[1])\n"
        "assert(userMods.FromWString(torch.name) == 'Факелоносец', 'which unlock')\n"
        "assert(torch.sysName == 'Unlock_Torchbearer', 'its system name')\n"
        "assert(apitype(torch.unlockId) == 'UnlockId', 'and its resource')\n"
        "assert(apitype(torch.sourceDescription) == 'GlossaryId', 'where it came "
        "from')\n" // The
                   // three
                   // fields
                   // the
                   // CORPUS
                   // found
                   // missing
                   // before
                   // the
                   // audit
                   // could:
        // a published addon indexes straight into `category`.
        "assert(torch.isBoundToRemort == true, 'it survives a remort')\n"
        "assert(torch.endTime == nil, 'an endless unlock has a clock')\n"
        "assert(torch.category.sysName == 'UnlockCategory_Adventure', 'its category')\n"
        "assert(userMods.FromWString(torch.category.name) == 'Приключения', 'read "
        "as')\n"
        "assert(apitype(torch.category.categoryId) == 'UnlockCategoryId', 'and as a "
        "resource')\n"
        "local timed = avatar.GetUnlockInfo(avatar.GetTemporaryUnlocks()[1])\n"
        "assert(timed.endTime ~= nil and timed.endTime.y > 2000, 'a timed unlock has a "
        "clock')\n"
        "assert(timed.isBoundToRemort == false, 'it survives a remort')\n"
        // The same record, asked for by the RESOURCE rather than the object.
        "assert(avatar.GetUnlockInfo(torch.unlockId).sysName == 'Unlock_Torchbearer', "
        "'both')\n"
        "assert(avatar.HasUnlock(torch.unlockId) == true, 'it is held')\n"
        "local categories = avatar.GetUnlockCategories()\n"
        "assert(#categories == 2, 'two categories')\n"
        "assert(#avatar.GetUnlocksInCategory(categories[2]) == 2, 'two in the account "
        "one')\n"
        "assert(#avatar.GetInfiniteUnlocksInCategory(categories[2]) == 1, 'one of them "
        "endless')\n"
        "assert(#avatar.GetTemporaryUnlockCategories() == 1, 'one category has a timed "
        "one')\n"
        "assert(#avatar.GetInfiniteUnlockCategories() == 2, 'both have an endless "
        "one')\n"
        // The purse, by category.
        "local purses = avatar.GetCurrencyCategories()\n"
        "assert(countFromZero(purses) >= 1, 'the currency categories')\n"
        "assert(apitype(purses[0]) == 'CurrencyCategoryId', 'a category is its own "
        "type')\n"
        "assert(countFromZero(avatar.GetCategoryCurrencies(purses[0])) >= 1, 'what is "
        "in it')\n"
        // GetCurrencyId takes the in-game NAME and not a resource: it is how a
        // script that only knows the name gets an id at all.
        "assert(avatar.GetCurrencyId('Crystals') == avatar.GetCurrencies()[1], 'found "
        "by name')\n"
        "assert(avatar.GetCurrencyId('nothing_at_all') == nil, 'a name nobody has')\n"
        // What the shard and the account say.
        "assert(avatar.GetDestinyPoints().total == 1250, 'the destiny points')\n"
        "assert(avatar.GetDestinyPoints().bonus == 300, 'and the bonus pool')\n"
        "local pools = avatar.GetBonusPools()\n"
        "assert(countFromZero(pools) == 2, 'two bonus pools')\n"
        "assert(pools[0].type == ENUM_DevelopmentTrack_Experience, 'the type as a "
        "number')\n"
        "assert(pools[0].sysType == 'ENUM_DevelopmentTrack_Experience', 'and as a "
        "name')\n"
        "assert(pools[0].left == 40 and pools[0].total == 100, 'how much is left')\n"
        // isCustom decides which HALF of a rate is written.
        "local rates = avatar.GetGlobalRates()\n"
        "assert(countFromZero(rates) == 11, 'all rates')\n"
        "assert(rates[0].isCustom == false and rates[0].type ~= nil, 'a typed rate')\n"
        "assert(rates[0].title == nil, 'a typed rate has no prose')\n"
        "assert(rates[0].remainingMs == 3600000, 'how long it lasts')\n"
        "assert(rates[1].isCustom == true and rates[1].type == nil, 'a custom rate')\n"
        "assert(rates[1].title == 'Праздник', 'and it has prose')\n"
        "assert(rates[1].remainingMs == nil, 'and no clock')\n"
        "assert(avatar.GetShardLevelCap() == 95, 'the level cap')\n"
        "assert(avatar.GetRubyStartLevel() == 50, 'when milestones start')\n"
        "assert(avatar.GetTalentSelectMinLevel() == 10, 'when talents start')\n"
        "assert(avatar.IsFastLevelUpAvailable() == true, 'fast levelling')\n"
        "assert(avatar.IsNextLevelLocked() == true, 'the next level is blocked')\n"
        "assert(userMods.FromWString(avatar.GetNextLevelUnlockInfo().unlockName) =="
        " 'Печать судьбы', 'what is blocking it')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// What the client knows about a SPELL, and about itself.
//
// Everything spellLib answers here describes the spell in the game's database
// rather than this character's copy of it -- two characters who know the same
// spell see all of it identically, which is what makes SpellId a resource. The
// common.* half is the client's own odds and ends: its config file, the
// avatar's goals, the credits roll and the first-payment offer.
void TestEmuWorldCharacter::whatTheClientKnowsAboutASpellAndAboutItself() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local book = avatar.GetSpellBook()\n"
        "local cleave, charge = nil, nil\n"
        "for _, id in pairs(book) do\n"
        "  local name = userMods.FromWString(spellLib.GetDescription(id).name)\n"
        "  if name == 'Рассечение' then cleave = id end\n"
        "  if name == 'Рывок' then charge = id end\n"
        "end\n"
        "assert(cleave ~= nil and charge ~= nil, 'the spell book is not the spell book')\n"
        // What it IS.
        "assert(spellLib.GetIcon(cleave) ~= nil, 'the icon')\n"
        // The id keeps its OWN name: it was built from a temporary, and every
        // call after it reuses the stack that temporary lived on.
        "local icon = spellLib.GetIcon(cleave)\n"
        "for _ = 1, 50 do spellLib.GetIcon(charge); spellLib.GetDescription(charge) end\n"
        "assert(tostring(icon) == 'TextureId(SpellCleaveIcon)', 'the name: ' .. tostring(icon))\n"
        "local props = spellLib.GetProperties(cleave)\n"
        "assert(props.level == 12 and props.rank == 3, 'when it is learned and how good')\n"
        "assert(props.targetType == SPELL_TYPE_CURRENT_TARGET, 'what it is aimed at')\n"
        "assert(props.sysSubElement == 'ENUM_SubElement_PHYSICAL', 'and what it does')\n"
        "assert(props.radius == 3.5 and props.range == 5, 'the shape of it')\n"
        "assert(spellLib.GetProperties(charge).targetType =="
        " SPELL_TYPE_CURRENT_TARGET_NOT_SELF, 'a charge cannot be aimed at oneself')\n"
        // The groups, and the extra line each adds -- paired by position.
        "assert(#spellLib.GetActionGroups(cleave) == 1, 'one group')\n"
        "assert(apitype(spellLib.GetActionGroups(cleave)[1]) == 'ActionGroupId', 'a resource')\n"
        "assert(#spellLib.GetActionGroupsDescriptions(cleave) == 1, 'and one line for it')\n"
        // The substitution values its description is written around.
        "local params = spellLib.GetDescriptionParams(cleave)\n"
        "assert(#params == 2, 'two tags')\n"
        "local sawNumber, sawText = false, false\n"
        "for _, one in ipairs(params) do\n"
        "  if type(one.value) == 'number' then sawNumber = true else sawText = true end\n"
        "end\n"
        "assert(sawNumber and sawText, 'a number and a piece of text, told apart by TYPE')\n"
        "assert(spellLib.GetDurationBuff == nil and spellLib.HasDurationBuff == nil)\n"
        "assert(apitype(spellLib.GetDurationBuffId(cleave)) == 'BuffId', 'which buff')\n"
        // What it needs before it can be cast.
        "assert(#spellLib.GetRequiredBuffs(cleave) == 1, 'one buff required')\n"
        "assert(spellLib.GetRequiredBuffs(cleave)[1].stackCount == 1, 'and one stack of it')\n"
        "assert(#spellLib.GetRequiredResources(cleave) == 1, 'and one thing in the bag')\n"
        "assert(#spellLib.GetRequiredBuffs(charge) == 0, 'a charge needs nothing')\n"
        "local need = spellLib.GetRequirements(cleave)\n"
        "assert(#need.casterConditions == 1 and #need.targetConditions == 1, 'both sides')\n"
        "assert(#need.casterResources == 1, 'and what the caster must be carrying')\n"
        // The cone, and the spell that has none.
        "assert(spellLib.GetAESectorProps(cleave).angle == 90, 'the cone it cuts')\n"
        "assert(spellLib.GetAESectorProps(charge) == nil, 'and a charge cuts none')\n"
        "local action = spellLib.GetDescription(cleave).objectId\n"
        "assert(type(action) == 'number' and spellLib.GetObjectSpell(action) == cleave)\n"
        "assert(spellLib.GetObjectSpell(cleave) == nil and avatar.GetActionInfo(0).id == action)\n"
        "assert(spellLib.GetValuedObject(cleave):GetType() == VAL_OBJ_TYPE_SPELL, 'wrapped')\n"
        // ---- and what the client knows about itself ----
        "assert(common.GetScriptCfgVar('show_tutorial') == true, 'a boolean var')\n"
        "assert(common.GetScriptCfgVar('chat_size') == 14, 'a numeric one')\n"
        "assert(common.GetScriptCfgVar('locale') == 'ru', 'and a string one')\n"
        "assert(common.GetScriptCfgVar('nothing_like_this') == nil, 'an undefined var')\n"
        // The goals: two levels, and a locator only where there is one.
        "local goals = common.GetAllodsGoals()\n"
        "assert(countFromZero(goals) == 2, 'two goals')\n"
        "assert(goals[0].state == 2 and goals[1].state == 1, 'one done, one running')\n"
        "assert(goals[0].locator == nil, 'a finished goal is nowhere to run to')\n"
        "assert(goals[1].locator ~= nil and goals[1].locator.position.posX == 1200, 'and this')\n"
        "assert(countFromZero(goals[1].stages) == 2, 'two stages under it')\n"
        "assert(goals[1].stages[1].stages == nil, 'and a stage has none of its own')\n"
        "assert(apitype(goals[0].goalId) == 'GoalId', 'a goal is a resource')\n"
        "local loading = common.GetAllodsGoalsOnLoadingScreen()\n"
        "assert(loading[0] == nil and #loading == 1, 'only the active goal belongs on this "
        "screen')\n"
        "assert(apitype(loading[1]) == 'GoalId' and loading[1] == goals[1].goalId)\n"
        "local stageIds = loading[1]:GetInfo().stages\n"
        "assert(#stageIds == 2 and stageIds[0] == nil, 'two stage resources')\n"
        "local order = {[goals[1].stages[0].goalId] = 1, [goals[1].stages[1].goalId] = 2}\n"
        "for i, id in ipairs(stageIds) do\n"
        "  assert(apitype(id) == 'GoalId' and order[id] == i, 'the in-game stage, in order')\n"
        "  assert(next(id:GetInfo().stages) == nil, 'a leaf has no stages')\n"
        "end\n"
        // The credits roll: three levels, all of them lists.
        "local credits = common.GetCredits()\n"
        "assert(#credits == 1 and #credits[1].groups == 2, 'one office, two groups')\n"
        "assert(#credits[1].groups[1].items == 2, 'two people in the first')\n"
        "assert(userMods.FromWString(credits[1].groups[1].groupSubHeader) == 'Клиент', 'sub')\n"
        "assert(credits[1].groups[2].groupSubHeader == nil, 'and a group without one')\n"
        "assert(credits[1].groups[2].items[1].special == 'middleware', 'the special tag')\n"
        "assert(rawget(common, 'GetFirstPaymentBonusInfo') == nil)\n"
        // The special stat, asked of the CATALOGUE rather than of the character.
        "local stat = avatar.GetSpecialStats()[1]\n"
        "local about = common.GetSpecialStatInfo(stat.id)\n"
        "assert(userMods.FromWString(about.name) =="
        " userMods.FromWString(stat.name), 'one stat, two readers')\n"
        "assert(about.type == stat.type, 'and one class for it')\n"
        // A resource's persistent id: 32 upper-case hex, and the SAME string
        // for the same resource however often it is asked for.
        "local id = userMods.GetResourcePersistentId(stat.id)\n"
        "assert(#id == 32, 'the length is the contract: ' .. id)\n"
        "assert(id == string.upper(id), 'and so is the case')\n"
        "assert(id == userMods.GetResourcePersistentId(stat.id), 'it has to be stable')\n"
        "assert(id ~= userMods.GetResourcePersistentId(cleave), 'and tell resources apart')\n"
        // The addon's own stylesheets.
        "assert(type(common.GetCSSList()) == 'table', 'the class list is a table')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Casting, the passive abilities, the context actions and the zone's channels.
// "prepared" is a field spellLib REPORTS, so preparing a spell is state a
// script reads back rather than something that only happens.
void TestEmuWorldCharacter::castingIsStateAScriptReadsBackAndNotJustSomethingThatHappens() {
    auto fixture = WorldFixture::builtin();
    fixture.globalCooldownMs = 0;
    fixture.globalCooldownRemainingMs = 0;
    fixture.spells.front().launchWhenReady = false;
    fixture.spells.front().cooldownMs = 0;
    fixture.spells.front().cooldownRemainingMs = 0;
    const auto runtime = start(
        QStringLiteral(
            "local function countFromZero(list)\n"
            "  local n = 0\n"
            "  while list[n] ~= nil do n = n + 1 end\n"
            "  return n\n"
            "end\n"
            "local book = avatar.GetSpellBook()\n"
            "assert(#book > 0, 'the spell book is empty')\n"
            "local spell = book[1]\n"
            "assert(spellLib.GetState(spell).prepared == false, 'prepared out of nowhere')\n"
            "Global('bookChanged', 0)\n"
            "common.RegisterEventHandler(function() bookChanged = bookChanged + 1 end,"
            " 'EVENT_SPELLBOOK_ELEMENT_CHANGED')\n"
            "avatar.PrepareSpell(spell)\n"
            "assert(spellLib.GetState(spell).prepared == true, 'the spell was not readied')\n"
            "avatar.PrepareSpell(spell)\n"
            "assert(bookChanged == 1, 'readying it twice readied it twice')\n"
            "avatar.DropSpell(spell)\n"
            "assert(spellLib.GetState(spell).prepared == false, 'it stayed ready')\n"
            "assert(bookChanged == 2, 'dropping it was silent')\n"
            // Casting consumes what was readied.
            "Global('cast', 0)\n"
            "common.RegisterEventHandler(function(p)\n"
            "  assert(p.id == spell)\n"
            "  if p.effect ~= EFFECT_TYPE_SPELL_PREPARED then cast = cast + 1 end\n"
            "end, 'EVENT_SPELLBOOK_ELEMENT_EFFECT')\n"
            "avatar.PrepareSpell(spell)\n"
            "avatar.RunSpell(spell)\n"
            "assert(cast == 1, 'casting was silent')\n"
            "assert(spellLib.GetState(spell).prepared == false, 'the ready spell survived a "
            "cast')\n"
            // Aimed casts check what they are aimed at, first.
            "avatar.RunTargetSpell(spell, nil)\n"
            "avatar.RunAESpell(spell, nil)\n"
            "assert(cast == 1, 'a cast aimed at nothing went off')\n"
            // Throwing the SAME spell again while it is still in the air changes
            // nothing -- so stopping first is what lets the next one start.
            "avatar.RunAESpell(spell, { posX = 1, posY = 2, posZ = 3 })\n"
            "assert(cast == 1, 'the same spell was thrown twice')\n"
            "avatar.StopCasting()\n"
            "avatar.RunAESpell(spell, { posX = 1, posY = 2, posZ = 3 })\n"
            "assert(cast == 2, 'a cast at a real point did not go off')\n"
            "avatar.StopCasting()\n"
            // The global cooldown: the duration is always there.
            "local gcd = avatar.GetGlobalCooldown()\n"
            "assert(gcd.duration == 0 and gcd.remaining == 0, 'the global cooldown is disabled')\n"
            "assert(apitype(avatar.GetHearthStoneSpell()) == 'SpellId', 'the hearth stone')\n"
            "assert(apitype(avatar.GetBuildSwitchSpell()) == 'SpellId', 'the build switch')\n"
            // The passive abilities.
            "local abilities = avatar.GetAbilities()\n"
            "assert(abilities[0] == nil and #abilities == 2, 'one-based ability list')\n"
            "assert(apitype(abilities[1]) == 'AbilityId', 'an ability is a resource')\n"
            "local strike = avatar.GetAbilityInfo(abilities[1])\n"
            "assert(userMods.FromWString(strike.name) == 'Тяжёлый удар', 'which ability')\n"
            "assert(strike.level == 10 and strike.rank == 2, 'when it is learned and how good')\n"
            "assert(strike.description ~= nil and strike.texture ~= nil, 'prose and an icon')\n"
            "assert(strike.hasReplacementSpell == true, 'it has a replacement')\n"
            "assert(avatar.GetAbilityInfo(abilities[2]).hasReplacementSpell == false, 'it does "
            "not')\n"
            "assert(apitype(avatar.GetAbilityReplacementSpells(abilities[1])[1]) == 'SpellId', "
            "'one')\n"
            "assert(#avatar.GetAbilityReplacementSpells(abilities[1]) == 2, 'and both')\n"
            "assert(avatar.GetAbilityReplacementSpells(abilities[2]) == nil, 'none of them')\n"
            // The context actions. withMount defaults to TRUE.
            "assert(#avatar.GetContextActions() == 3, 'three actions with the mount')\n"
            "assert(#avatar.GetContextActions(false) == 2, 'two without it')\n"
            "local actions = avatar.GetContextActions(false)\n"
            "local talk = avatar.GetContextActionInfo(actions[1])\n"
            "assert(userMods.FromWString(talk.name) == 'Заговорить', 'which action')\n"
            "assert(talk.priority == 10 and talk.enabled == true, 'how it is ranked')\n"
            "assert(talk.sysType == 'ENUM_CONTEXT_ACTION_TYPE_NPC_TALK', 'what kind')\n"
            "assert(talk.objectId ~= nil, 'what it is aimed at')\n"
            "local cleave = avatar.GetContextActionInfo(actions[2])\n"
            "assert(cleave.enabled == false, 'an action in the list but unavailable')\n"
            "assert(apitype(cleave.spellId) == 'SpellId', 'what it casts')\n"
            // The short record is NOT a prefix of the full one.
            "local short = avatar.GetContextActionShortInfo(actions[2])\n"
            "assert(short.name == nil and short.priority == nil, 'the short record grew')\n"
            "assert(short.cooldown.remainingMs == 3200, 'and it carries the cooldown')\n"
            "assert(avatar.GetContextActionShortInfo(actions[1]).cooldown == nil, 'no cooldown')\n"
            "assert(avatar.GetContextActionCooldown(actions[2]).durationMs == 8000, 'the clock')\n"
            // The channels: one table that is both a list and a record.
            "local channels = avatar.GetChannelsInfo()\n"
            "assert(channels.currentChannel == 1, 'which channel')\n"
            "assert(channels[channels.currentChannel].busyness > 1, 'the busy one')\n"
            "assert(channels[0].groupMembers ~= nil, 'who is on the first')\n"
            "assert(channels[0].raidMembers == nil, 'a raid on a party channel')\n"
            "assert(channels[2].raidMembers ~= nil, 'and a raid on the third')\n"
            "avatar.SwitchToChannel(9)\n"
            "avatar.SwitchToChannel(2)\n"
            // The mystic's own machinery, keyed BY the contact kind.
            "local contacts = avatar.GetPsionicContacts()\n"
            "assert(contacts[PSIONIC_CONTACT_NORMAL].remainingMs == 21000, 'the normal contact')\n"
            "assert(contacts[PSIONIC_CONTACT_NORMAL].unitId ~= nil, 'with whom')\n"
            "assert(contacts[PSIONIC_CONTACT_CRUDE].durationMs == 0, 'the crude one is endless')\n"
            "assert(#avatar.GetPsionicOrders() == 2, 'two orders')\n"
            "assert(avatar.HasPsionicChannel() == true, 'the class channel')\n"
            // The spell groups: BOTH arguments matter, so a call naming neither
            // answers an empty list rather than somebody's spells.
            "assert(countFromZero(avatar.GetActionGroupSpells(nil, nil)) == 0, 'no group')\n"
            "assert(avatar.GetActionGroupStatBonus(nil) == nil, 'a bonus for no group')\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(runtime->world() != nullptr);
    // A channel nothing offers is not switched to, and one that exists is.
    QCOMPARE(runtime->world()->channel(), 2);
}

void TestEmuWorldCharacter::castingStartsCooldownsForEveryLuaEntryPoint() {
    auto fixture = WorldFixture::fromJson(R"({
        "globalCooldownMs": 600, "globalCooldownRemainingMs": 100,
        "spells": [
            { "sysName": "First", "prepareDurationMs": 50, "cooldownMs": 1200 },
            { "sysName": "Second", "cooldownMs": 250 },
            { "sysName": "Bypass", "cooldownMs": 300, "ignoreGlobalCooldown": true },
            { "sysName": "Expensive", "manaCost": 1000, "cooldownMs": 250,
              "ignoreGlobalCooldown": true }
        ]
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        Global('book', avatar.GetSpellBook())
        Global('casts', 0)
        common.RegisterEventHandler(function() casts = casts + 1 end,
                                    'EVENT_SPELLBOOK_ELEMENT_EFFECT')
        assert(not spellLib.CanRunAvatar(book[4]))
        assert(not spellLib.CanRunAvatar(book[4], 0))
        assert(spellLib.CanRunAvatar(book[4], true))
        avatar.RunSpell(book[4])
        assert(casts == 0 and spellLib.GetCooldown(book[4]).remainingMs == 0)
        avatar.RunSpell(book[1])
        assert(casts == 0 and avatar.GetGlobalCooldown().remaining == 100)
        avatar.RunSpell(book[3])
        assert(casts == 1 and spellLib.GetCooldown(book[3]).remainingMs == 300)
        assert(avatar.GetGlobalCooldown().remaining == 100)
        avatar.StopCasting()
        avatar.RunSpell(book[3])
        assert(casts == 1, 'personal cooldown still applies to an off-GCD spell')
    )lua"), std::move(*fixture));
    QVERIFY2(run, qPrintable(m_error));
    run->step(100);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        avatar.RunTargetSpell(book[1], nil)
        avatar.RunAESpell(book[1], nil)
        assert(casts == 1)
        avatar.RunTargetSpell(book[1], avatar.GetId())
        assert(casts == 2 and spellLib.GetCooldown(book[1]).remainingMs == 1200)
        assert(avatar.GetGlobalCooldown().remaining == 600)
    )lua")));
    run->step(550);
    QVERIFY(run->world()->casting().casting.isEmpty());
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(spellLib.GetCooldown(book[1]).remainingMs == 650)
        assert(avatar.GetGlobalCooldown().remaining == 50)
        avatar.RunAESpell(book[2], {posX = 1, posY = 2, posZ = 3})
        assert(casts == 2)
    )lua")));
    run->step(50);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        avatar.RunSpell(book[1])
        assert(casts == 2)
        avatar.RunAESpell(book[2], {posX = 1, posY = 2, posZ = 3})
        assert(casts == 3 and spellLib.GetCooldown(book[2]).remainingMs == 250)
        assert(avatar.GetGlobalCooldown().remaining == 600)
    )lua")));
    run->step(600);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(spellLib.GetCooldown(book[1]).remainingMs == 0)
        avatar.RunSpell(book[1])
        assert(casts == 4 and spellLib.GetCooldown(book[1]).remainingMs == 1200)
    )lua")));
}

// How the avatar moves, what its detectors have found, and what it is standing
// at. Small client states an addon writes and reads back -- plus the
// ValuedObject wrapper, which is a TYPE the emulator did not have.
void TestEmuWorldCharacter::howTheAvatarMovesAndWhatItIsStandingAt() {
    const auto runtime = start(QStringLiteral(
        "assert(avatar.IsAbleToMove() == true, 'the avatar cannot move')\n"
        "assert(not avatar.IsWalkMode())\n"
        "avatar.SetWalkMode(true)\n"
        "assert(avatar.IsWalkMode())\n"
        "avatar.SetFollowTarget(true)\n"
        "avatar.EnableFreeKeys(true)\n"
        "assert(avatar.GetMoveToPointState().isMoving == false, 'moving out of nowhere')\n"
        "assert(avatar.GetMoveToPointState().position == nil, 'a point it is not going to')\n"
        "assert(avatar.IsNavigateToPoint() == false, 'navigating out of nowhere')\n"
        "avatar.StopMoveToPoint()\n"
        "avatar.SheathNext()\n"
        "avatar.SheathNext()\n"
        "avatar.ClearMood()\n"
        "avatar.SetFatalityPhrase(userMods.ToWString('Так тебе и надо'))\n"
        // The melee range is COMPUTED from where the two stand, not read from a
        // field beside them: the dummy is 17 metres off and melee reaches five.
        "assert(avatar.IsTargetInMeleeRange() == false, 'the dummy is within reach')\n"
        "avatar.SelectTarget(avatar.GetId())\n"
        "assert(avatar.IsTargetInMeleeRange() == true, 'the avatar is out of its own reach')\n"
        "avatar.SelectTarget(nil)\n"
        "assert(avatar.IsTargetInMeleeRange() == false, 'no target is in melee range')\n"
        "assert(avatar.IsPassangerState() == false, 'riding behind somebody')\n"
        "assert(avatar.GetTimeAfterRespawn() == nil, 'a living avatar has a graveyard clock')\n"
        "avatar.ResurrectReply(true)\n"
        "avatar.ResurrectReply(false)\n"
        "avatar.MapVarsSaveResponse(true)\n"
        // The detectors.
        "assert(avatar.IsClientDetectorEnabled(CLIENT_DETECTOR_QUEST_NPC) == false, 'on')\n"
        "avatar.EnableClientDetector(CLIENT_DETECTOR_QUEST_NPC, true)\n"
        "assert(avatar.IsClientDetectorEnabled(CLIENT_DETECTOR_QUEST_NPC) == true, 'off')\n"
        "assert(avatar.IsClientDetectorEnabled(CLIENT_DETECTOR_VENDOR_NPC) == false, 'other')\n"
        "avatar.EnableClientDetector(CLIENT_DETECTOR_QUEST_NPC, false)\n"
        "assert(avatar.IsClientDetectorEnabled(CLIENT_DETECTOR_QUEST_NPC) == false, 'still on')\n"
        "assert(#avatar.GetDetectedObjects() == 2, 'what the detectors found')\n"
        // What the shard and the instance say.
        "assert(avatar.GetBarriersDelay() == 6000, 'the barrier delay')\n"
        "assert(avatar.IsConditionValid('PRESENT_IN_BAG') == true, 'the condition holds')\n"
        "assert(avatar.IsConditionValid('HAS_MOUNT') == false, 'this one does not')\n"
        "assert(avatar.IsConditionValid('NOTHING_AT_ALL') == false, 'one nobody wrote')\n"
        "local kick = avatar.GetMapInstanceKick()\n"
        "assert(kick.remainingMs == 45000, 'the instance clock')\n"
        "assert(kick.sysCause == 'ENUM_AvatarKickCause_NoRaid', 'why')\n"
        // The transports and the devices in reach.
        "assert(avatar.GetBindedTransport() == hangar.GetActiveShip(), 'the summoned ship')\n"
        "assert(#avatar.GetTransportList() >= 1, 'the ships in sight')\n"
        "assert(#avatar.GetDeviceList() == 5, 'the devices on it')\n"
        "assert(avatar.GetDeviceList()[1] == transport.GetDevices(hangar.GetActiveShip())[1],"
        " 'two different ids for one device')\n"
        "local atDevice = avatar.GetActiveUsableDevice()\n"
        "assert(atDevice ~= nil, 'the avatar is at no device')\n"
        "Global('deviceChanged', 0)\n"
        "common.RegisterEventHandler(function() deviceChanged = deviceChanged + 1 end,"
        " 'EVENT_DEVICE_ACTIVE_ACTION_CHANGED')\n"
        "avatar.RunUsableDeviceAction(0)\n"
        "avatar.RunUsableDeviceActionPoint(0, nil)\n"
        "assert(deviceChanged == 1, 'an action aimed at nothing ran')\n"
        "avatar.RunUsableDeviceActionPoint(0, { posX = 1, posY = 2, posZ = 3 })\n"
        "assert(deviceChanged == 2, 'an action at a real point did not')\n"
        "avatar.DeactivateUsableDevice()\n"
        "assert(avatar.GetActiveUsableDevice() == nil, 'still at the device')\n"
        "avatar.RunUsableDeviceAction(0)\n"
        "assert(deviceChanged == 2, 'an action ran with nothing to run it on')\n"
        // What the navigator is zoomed in on.
        "assert(avatar.GetObservedTransport() == hangar.GetShips()[2], 'the watched ship')\n"
        "assert(avatar.GetObservedAstralUnit() == nil, 'watching a ship and a mob together')\n"
        // The hearth stone: only to a point the avatar knows.
        "Global('zoned', 0)\n"
        "common.RegisterEventHandler(function() zoned = zoned + 1 end,"
        " 'EVENT_AVATAR_ZONE_CHANGED')\n"
        "avatar.UseHearthStone()\n"
        "assert(zoned == 1, 'the stone did nothing')\n"
        "local known = avatar.GetTeleportLocations()\n"
        "avatar.UseHearthStoneToLocation(known[1])\n"
        "assert(zoned == 2, 'a known point was refused')\n"
        "avatar.UseHearthStoneToLocation(avatar.GetId())\n"
        "assert(zoned == 2, 'the avatar is a teleport point')\n"
        // The ValuedObject wrapper: a TYPE the emulator did not have.
        //
        // "ValuedObjectLua", with the suffix: the docs name the runtime string
        // in common.IsValuedObject, whose card recommends `apitype( value ) ==
        // ValuedObjectLua` as its replacement. The sibling card for ValuedText
        // names the plain "ValuedText". Two spellings in two cards is the
        // client's, and this is the one it gave for this type.
        "local abilities = avatar.GetAbilities()\n"
        "local wrapped = avatar.GetAbilityValuedObject(abilities[1])\n"
        "assert(apitype(wrapped) == 'ValuedObjectLua', 'not a ValuedObject')\n"
        "assert(common.IsValuedObject(wrapped), 'and it says so about itself')\n"
        "assert(wrapped:GetType() == VAL_OBJ_TYPE_ABILITY, 'the wrong kind')\n"
        "assert(apitype(wrapped:GetId()) == 'AbilityId', 'the id it was made from')\n"
        "assert(wrapped:GetText() ~= nil, 'the label')\n"
        "assert(wrapped:GetShardName() == nil, 'an ability is on a shard')\n"
        // A wrapper an ADDON made carries its own text and its own table.
        "local mine = common.CreateValuedObject(userMods.ToWString('своё'), { a = 1 })\n"
        "assert(mine:GetType() == VAL_OBJ_TYPE_TABLE, 'an addon wrapper is not a table')\n"
        "assert(userMods.FromWString(mine:GetText()) == 'своё', 'its own text')\n"
        "assert(mine:GetId().a == 1, 'its own table')\n"
        "assert(mine:GetImage() == nil, 'a picture out of nowhere')\n"
        // And the one the map hands out, which used to be the last hole in
        // cartographer.
        "local modifiers = cartographer.GetCurrentMapModifiers()\n"
        "if modifiers[0] then\n"
        "  local wrap = cartographer.GetMapModifierValuedObject(modifiers[0])\n"
        "  assert(wrap:GetType() == VAL_OBJ_TYPE_MAP_MODIFIER, 'the map modifier kind')\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(runtime->world() != nullptr);
    const emu::WorldHost& world = *runtime->world();
    QVERIFY(world.motion().walking);
    QVERIFY(world.motion().following);
    QVERIFY(world.motion().freeKeys);
    QVERIFY(world.avatar().moodEmote.isEmpty());
    // Three states, cycled twice: back to neither of the first two.
    QCOMPARE(world.motion().sheath, 2);
    QCOMPARE(world.motion().fatalityPhrase, QStringLiteral("Так тебе и надо"));
    // Answered ONCE: the second reply is not a second answer.
    QCOMPARE(world.resurrectAnswer(), std::optional<bool>(true));
    QCOMPARE(world.mapVarsAnswer(), std::optional<bool>(true));

    auto& motion = runtime->world()->motion();
    motion.movingTo = std::array<double, 3>{1.0, 2.0, 3.0};
    motion.navigating = true;
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        assert(avatar.IsNavigateToPoint() and avatar.GetMoveToPointState().position.posY == 2)
        avatar.StopMoveToPoint()
        assert(not avatar.IsNavigateToPoint() and not avatar.GetMoveToPointState().isMoving)
    )lua")));
    QVERIFY(!motion.movingTo && !motion.navigating);
}

// The pet, and the machinery one class each runs on. Every reader here is "nil
// unless the avatar is that class", and the fixture decides -- a world that
// answered all of them at once would describe a character the game cannot make.
void TestEmuWorldCharacter::thePetAndTheMachineryOneClassEachRunsOn() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // The pet, its spells and its two modes.
        "local spells = avatar.GetPetSpells()\n"
        "assert(countFromZero(spells) == 3, 'three pet spells')\n"
        "assert(apitype(spells[0]) == 'SpellId', 'a pet spell is a resource')\n"
        "assert(avatar.GetPetActiveSpell() == 1, 'which one is armed')\n"
        "Global('petChanged', 0)\n"
        "common.RegisterEventHandler(function() petChanged = petChanged + 1 end,"
        " 'EVENT_ACTIVE_PET_SPELLS_CHANGED')\n"
        "avatar.SetPetActiveSpell(2)\n"
        "assert(avatar.GetPetActiveSpell() == 2, 'the spell did not change')\n"
        "avatar.SetPetActiveSpell(9)\n"
        "assert(avatar.GetPetActiveSpell() == 2, 'a spell nobody has was armed')\n"
        "assert(petChanged == 1, 'arming was silent, or the refusal was not')\n"
        "assert(avatar.GetPetAggroMode() == PET_AGGRO_DEFENSIVE, 'the aggro mode')\n"
        "avatar.SetPetAggroMode(PET_AGGRO_PASSIVE)\n"
        "assert(avatar.GetPetAggroMode() == PET_AGGRO_PASSIVE, 'it did not change')\n"
        "avatar.SetPetAggroMode(9)\n"
        "assert(avatar.GetPetAggroMode() == PET_AGGRO_PASSIVE, 'a mode nobody has')\n"
        // The two modes are separate: setting one does not move the other.
        "assert(avatar.GetPetMoveMode() == PET_MOVE_FOLLOW, 'the move mode moved')\n"
        "avatar.SetPetMoveMode(PET_MOVE_STAY)\n"
        "assert(avatar.GetPetMoveMode() == PET_MOVE_STAY, 'it did not change')\n"
        "assert(avatar.GetPetAggroMode() == PET_AGGRO_PASSIVE, 'the aggro mode moved')\n"
        // The pet's OWN combat flag, read from the roster.
        "assert(avatar.IsPetInCombat() == true, 'the pet is idle')\n"
        "avatar.PetAttack()\n"
        // The class pools: only the ones this character has.
        "local command = avatar.GetDruidPetCommandPoints()\n"
        "assert(command.value == 3 and command.maxValue == 5, 'the command points')\n"
        "assert(command.minValue == 0, 'the floor')\n"
        "local blood = avatar.GetNecromancerBloodPool()\n"
        "assert(blood.value == 40 and blood.maxValue == 100, 'the blood pool')\n"
        "assert(#avatar.GetEngineerPetCommands() == 2, 'the engineer commands')\n"
        // The Stalker's quiver and its barriers.
        "local arrows = avatar.GetStalkerCartridge()\n"
        "assert(countFromZero(arrows) == 2, 'two kinds of arrow')\n"
        "assert(arrows[0].arrowCount == 3 and arrows[0].maxArrowCount == 5, 'how many')\n"
        "assert(apitype(arrows[0].enchantSpellId) == 'SpellId', 'what charges it')\n"
        "assert(arrows[1].arrowCount == 0, 'an empty kind')\n"
        "local barriers = avatar.GetStalkerDamagePoolInfo()\n"
        "assert(#barriers == 1 and barriers[1].damage == 4200, 'the barrier')\n"
        "assert(barriers[1].internalId == 7, 'its own id')\n"
        "assert(avatar.GetStalkerDamagePoolSize() == 8000, 'how long one lasts')\n"
        // The spark: nil while the avatar is alive.
        "assert(avatar.GetSparkCost() == nil, 'a living avatar has a spark price')\n"
        "assert(avatar.GetSparkReturnDelay() == nil, 'and a return delay')\n"
        "Global('sparkFailed', 0)\n"
        "common.RegisterEventHandler(function() sparkFailed = sparkFailed + 1 end,"
        " 'EVENT_CALL_SPARK_FAILED')\n"
        "avatar.CallSpark()\n"
        "assert(sparkFailed == 0, 'a living avatar called its spark')\n"
        // The patron.
        "local fairy = avatar.GetFairyMechanicsInfo()\n"
        "assert(fairy.description ~= nil, 'the patron prose')\n"
        "assert(countFromZero(fairy.groups) == 1, 'one group')\n"
        "assert(countFromZero(fairy.groups[0].spells) == 2, 'two spells in it')\n"
        "assert(countFromZero(fairy.groups[0].entries) == 2, 'two ranks')\n"
        "assert(fairy.groups[0].entries[1].durationMod == 1.25, 'the second rank')\n"
        "Global('fairyChanged', 0)\n"
        "common.RegisterEventHandler(function() fairyChanged = fairyChanged + 1 end,"
        " 'EVENT_FAIRY_BONUS_CHANGED')\n"
        "avatar.ChangeFairyBonus(1)\n"
        "assert(fairyChanged == 1, 'moving the bonus was silent')\n"
        "avatar.ChangeFairyBonus(9)\n"
        "assert(fairyChanged == 1, 'it moved to a stat nobody allows')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        Global("petEvents", {})
        local me = avatar.GetId()
        petEvents.count = #unit.GetFollowers(me)
        common.RegisterEventHandler(function()
            petEvents.points = avatar.GetDruidPetCommandPoints().value
        end, 'EVENT_DRUID_PET_COMMAND_POINTS_CHANGED')
        common.RegisterEventHandler(function(p)
            petEvents.owner = p.id
        end, 'EVENT_UNIT_FOLLOWERS_LIST_CHANGED')
        common.RegisterEventHandler(function(p)
            petEvents.last = p.lastType
        end, 'EVENT_ACTIVE_PET_EXIST_CHANGED')
    )lua")));
    auto& world = *runtime->world();
    QVERIFY(world.changePetPoints(1));
    const auto* pet = world.roster().activePetOf(world.roster().avatarId());
    QVERIFY(pet != nullptr);
    world.despawn(pet->id);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        assert(petEvents.points == 4 and petEvents.owner == avatar.GetId())
        assert(#unit.GetFollowers(petEvents.owner) == petEvents.count - 1)
        assert(petEvents.last == PET_TYPE_UNKNOWN and petEvents.last ~= nil)
    )lua")));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldCharacter::sparkCostDuringRespawn() {
    auto fixture = WorldFixture::builtin();
    fixture.sparkReturnDelayMs = 10000;
    fixture.sparkCost = 25;
    const auto run = start(QStringLiteral(R"lua(
        Global("costs", {})
        common.RegisterEventHandler(function()
            assert(avatar.IsInRespawn())
            table.insert(costs, avatar.GetSparkCost())
        end, "EVENT_CALL_SPARK_COST_CHANGED")
    )lua"),
                           std::move(fixture));
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    world.setSparkCost(20);
    world.setVitality(world.roster().avatarId(), emu::WorldHost::Vitality::Dead);
    QVERIFY(
        !run->evaluate(QStringLiteral("avatar.Respawn(); assert(avatar.GetSparkCost() == 20)")));
    world.setSparkCost(10);
    world.setSparkCost(10);
    world.setSparkCost(5);
    QVERIFY(
        !run->evaluate(QStringLiteral("assert(#costs == 2 and costs[1] == 10 and costs[2] == 5)")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldCharacter::workshopAlchemy() {
    emu::ensureEmuResources();
    QFile file(QStringLiteral(":/emu/world_workshop.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto fixture = WorldFixture::fromJson(file.readAll());
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local bench = avatar.GetAlchemyInfo()
        assert(not bench.active and bench.drumsCount == 0)
        local recipe = avatar.GetRecipeInfo(bench.recipes[0])
        assert(recipe.skillId == bench.id and recipe.defaultItem == recipe.resultItems[0])
        assert(apitype(recipe.components[0]) == "ComponentPropertyId")
        local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
        assert(itemLib.GetCraftInfo(bag[2]).craftingComponents[0] == recipe.components[0])
        Global("stage", "")
        common.RegisterEventHandler(function()
            assert(avatar.GetAlchemyInfo().active)
            stage = stage .. "S"
        end, "EVENT_ALCHEMY_STARTED")
        common.RegisterEventHandler(function()
            assert(not avatar.IsAlchemyComponentsReady())
            stage = stage .. "N"
        end, "EVENT_ALCHEMY_NOT_ENOUGH_COMPONENTS")
        common.RegisterEventHandler(function()
            assert(avatar.GetAlchemyInfo().reactionInited)
            stage = stage .. "R"
        end, "EVENT_ALCHEMY_REACTION_FINISHED")
        Global("invalidIngredient", false)
        Global("canceled", 0)
        Global("success", 0)
        Global("placements", 0)
        Global("shortage", false)
        common.RegisterEventHandler(function(p)
            assert(avatar.GetAlchemyDrumInfo(p.slot).itemId == (p.placed and bag[2+p.slot] or nil))
            placements = placements + 1
        end, "EVENT_ALCHEMY_ITEM_PLACED")
        common.RegisterEventHandler(function()
            invalidIngredient = true
        end, "EVENT_ALCHEMY_NOT_ALCHEMY_ITEM")
        common.RegisterEventHandler(function(p)
            shortage = p.itemId == bag[2] and p.slot == 1
        end, "EVENT_ALCHEMY_NOT_AVAILABLE_RESOURCES")
        common.RegisterEventHandler(function(p)
            assert(not avatar.GetAlchemyInfo().active and not avatar.GetActiveCraftingSkill())
            if p.isSuccess then success = success + 1 else canceled = canceled + 1 end
        end, "EVENT_ALCHEMY_CANCELED")
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    world.openAlchemy();
    QVERIFY(world.alchemyActive());
    world.reactAlchemy();
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(stage == "SN")
        for _, bad in ipairs({-2, 0/0, math.huge, 0.5, "1"}) do
            assert(not avatar.IsAlchemyLineAvailable(bad))
            assert(not avatar.GetAlchemyMatchedRecipe(bad))
            assert(not avatar.GetAlchemyDrumInfo(bad))
        end
        assert(avatar.IsAlchemyLineAvailable(-1))
        local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
        avatar.PutAlchemyItemToSlot(bag[4], 0)
        assert(invalidIngredient and placements == 0)
        avatar.PutAlchemyItemToSlot(bag[2], 0)
        avatar.PutAlchemyItemToSlot(nil, 0)
        avatar.PutAlchemyItemToSlot(bag[2], 0)
        avatar.PutAlchemyItemToSlot(bag[3], 1)
        assert(placements == 4 and avatar.IsAlchemyComponentsReady())
    )lua")));
    world.reactAlchemy();
    QVERIFY(!world.alchemyMatch(0));
    world.turnAlchemy(1, 1);
    const auto perfect = world.alchemyMatch(0);
    const auto ordinary = world.alchemyMatch(1);
    QVERIFY(perfect && perfect->perfect);
    QVERIFY(ordinary && !ordinary->perfect);
    QCOMPARE(world.alchemyQuantity(*perfect), 6);
    QCOMPARE(world.alchemyQuantity(*ordinary), 3);
    world.chooseAlchemyLine(0);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(avatar.GetAlchemyDrumInfo(1).correction == 1)
        assert(avatar.GetAlchemyInfo().finished)
        assert(avatar.GetAlchemyMatchedRecipe(0).perfectRecipe)
        assert(not avatar.GetAlchemyMatchedRecipe(1).perfectRecipe)
    )lua")));
    const auto herb = world.inventoryItem(QStringLiteral("Item_Herb"));
    const auto flask = world.inventoryItem(QStringLiteral("Item_Flask"));
    const auto potion = world.inventoryItem(QStringLiteral("HealPotionBig"));
    QVERIFY(herb && flask && potion);
    auto& items = world.items();
    items.find(*herb)->locked = true;
    QVERIFY(!world.takeAlchemyResult());
    QCOMPARE(items.find(*flask)->count, 3);
    QCOMPARE(items.find(*potion)->count, 4);
    items.find(*herb)->locked = false;
    QVERIFY(world.takeAlchemyResult());
    QVERIFY(!world.takeAlchemyResult());
    QCOMPARE(items.find(*herb)->count, 1);
    QCOMPARE(items.find(*flask)->count, 2);
    QCOMPARE(items.find(*potion)->count, 10);
    world.openAlchemy();
    QVERIFY(world.putAlchemyItem(0, herb));
    QVERIFY(!world.putAlchemyItem(1, herb));
    QVERIFY(world.putAlchemyItem(1, flask));
    world.reactAlchemy();
    world.turnAlchemy(0, -1);
    world.turnAlchemy(0, 1);
    QVERIFY(!world.canTurnAlchemy(0));
    QVERIFY(world.canTurnAlchemy(1));
    QCOMPARE(world.alchemyTurnsLeft(), 1);
    world.turnAlchemy(1, 1);
    QVERIFY(!world.canTurnAlchemy(1));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        avatar.CancelAlchemy()
        avatar.CancelAlchemy()
        assert(stage == "SNRSR")
        assert(shortage and success == 1 and canceled == 1)
    )lua")));
    QVERIFY(run->handlerErrors().empty());
    QCOMPARE(items.find(*herb)->count, 1);

    // Only the first reagent has Water. Leave it for the second drum, even
    // though its Herb would also fit the first one.
    auto scarce = *fixture;
    auto& contents = scarce.containers.front().filled;
    contents.at(2).second.count = 1;
    contents.at(3).second.craft.components = {QStringLiteral("Component_Herb")};
    const auto other = start({}, std::move(scarce));
    QVERIFY(other);
    auto& bench = *other->world();
    bench.openAlchemy();
    QVERIFY(bench.fillAlchemyRecipe(bench.settings().alchemy.recipeDetails.front()));
    QCOMPARE(bench.alchemySlot(0), bench.inventoryItem(QStringLiteral("Item_Flask")));
    QCOMPARE(bench.alchemySlot(1), bench.inventoryItem(QStringLiteral("Item_Herb")));
}

void TestEmuWorldCharacter::classChangerGemChoices() {
    auto parsed = WorldFixture::fromJson(R"({
      "classChanger":{"substitutions":[{"item":"QuestScroll","options":[
        [[{"item":"PlainBlade","enchants":{"Item_GemOfWrath":["Item_GemOfDragons"]}}],
         [{"item":"PoweredShield","isRemoved":true}]]
      ]}]}
    })");
    QVERIFY(parsed);
    auto fixture = WorldFixture::builtin();
    fixture.classChanges = std::move(parsed->classChanges);
    for (auto& container : fixture.containers) {
        for (auto& entry : container.filled)
            entry.second.bonus.power.base = 5.0;
    }
    const auto run = start(QStringLiteral(R"lua(
        local parts = avatar.GetClassChangerInfo().substs[1].itemSubstitutions[1].itemSubstituteParts
        local weapon, shield = parts[1][1], parts[2][1]
        assert(shield.isRemoved and not weapon.isRemoved)
        local gems = weapon.enchantsSubstitutions[1]
        local gem = gems.oneOfEnchantSubstitution[1]
        assert(gem ~= nil and gems.sourceEnchantItemId ~= gem)
        local ids = {gem, shield.substItemId, weapon.substItemId}
        assert(avatar.GetClassChangerBonusStats(ids).miscStats.power.effective == 10)
        Global("sent", 0)
        common.RegisterEventHandler(function() sent = sent + 1 end,
                                    "EVENT_CHARACTER_CLASS_CHANGER_CHANGED")
        avatar.SetClassChangerInfo({shield.substItemId, weapon.substItemId})
        assert(sent == 0)
        avatar.SetClassChangerInfo(ids)
        assert(sent == 1)
    )lua"),
                           std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuWorldCharacter::classChangerPreview() {
    auto fixture = WorldFixture::builtin();
    emu::FixtureClassChange other{.item = QStringLiteral("QuestScroll")};
    other.options.push_back({{emu::FixtureClassCandidate{.item = QStringLiteral("CursedBlade")}}});
    fixture.classChanges.push_back(std::move(other));
    for (auto& container : fixture.containers) {
        for (auto& entry : container.filled) {
            auto& item = entry.second;
            if (item.sysName != u"PlainBlade" && item.sysName != u"CursedBlade")
                continue;
            const bool ranged = item.sysName == u"PlainBlade";
            if (ranged)
                item.dressSlot = emu::DressSlot::Ranged;
            item.bonus.power.base = ranged ? 30.0 : 20.0;
            item.bonus.power.enchants = 2.0;
            emu::FixtureStat stat;
            stat.sysName = QStringLiteral("SpecialStat_Determination");
            stat.base = ranged ? 7.0 : 4.0;
            item.bonus.special.emplace_back(stat.sysName, stat);
        }
    }
    const auto runtime = start(QStringLiteral(R"lua(
        local changes = avatar.GetClassChangerInfo().substs
        local function choice(row, index)
            local opt = changes[row].itemSubstitutions[index].itemSubstituteParts[1][1]
            assert(opt.isRemoved == false and next(opt.enchantsSubstitutions) == nil)
            return opt.substItemId
        end
        local a, b = choice(1,1), choice(2,1)
        local preview = avatar.GetClassChangerBonusStats
        assert(preview({}).miscStats.power.effective == 0)
        assert(preview({b}).miscStats.power.effective == 22)
        local both = preview({a,b})
        assert(both.miscStats.power.base == 50 and both.miscStats.power.effective == 54)
        assert(#both.specStats == 1 and both.specStats[1].value == 11)
        assert(preview({b,a}).specStats[1].value == 11)
        local ranged = avatar.GetClassChangerRangeBonusStats({b,a})
        assert(ranged.miscStats.power.effective == 32 and ranged.specStats[1].value == 7)
        assert(preview({a, choice(1,2)}) == nil)
        assert(preview({a,a}) == nil and preview({avatar.GetId()}) == nil)
        assert(avatar.GetClassChangerInfo().substs[1].itemId == changes[1].itemId)
        Global("sent", 0)
        common.RegisterEventHandler(function() sent = sent + 1 end,
                                    "EVENT_CHARACTER_CLASS_CHANGER_CHANGED")
        avatar.SetClassChangerInfo({a,a})
        avatar.SetClassChangerInfo({a})
        avatar.SetClassChangerInfo({a,choice(1,2)})
        assert(sent == 0)
        avatar.SetClassChangerInfo({b,a})
        assert(sent == 1)
    )lua"),
                               std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->handlerErrors().empty());
}

// The talent builds, the class changer, the meta-upgrade bench and the alchemy
// drum -- the last corner of avatar.*, and the one where every slot takes its
// own kind of thing and nothing else.
void TestEmuWorldCharacter::theBuildsTheClassChangerAndTheTwoBenches() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // "Может быть больше числа ДОСТУПНЫХ" -- two counts, and the first can
        // exceed the second.
        "assert(avatar.GetBuildsCount() == 3, 'three builds')\n"
        "assert(avatar.GetBuildsUnlockedCount() == 2, 'two of them usable')\n"
        "assert(avatar.GetViewedBuild() == 0, 'which one is shown')\n"
        "assert(avatar.GetViewedBuildFreeRubyPoints() == 4, 'the milestones')\n"
        "assert(avatar.GetViewedBuildFreeStatPoints() == 7, 'the stat points')\n"
        "assert(avatar.GetViewedBuildFreeTalentPoints() == 12, 'the talent points')\n"
        "avatar.SetActiveBuild(1)\n"
        "assert(avatar.GetViewedBuild() == 1, 'the shown build did not follow')\n"
        // The third build's data is there and cannot be made active.
        "avatar.SetActiveBuild(2)\n"
        "assert(avatar.GetViewedBuild() == 1, 'a locked build was activated')\n"
        // The talent grids.
        "assert(avatar.CanUpdateBaseTalent(0, 0) ~= nil, 'the base grid')\n"
        "assert(avatar.CanUpdateBaseTalent(99, 99) == false, 'a cell that is not there')\n"
        "assert(avatar.CanUpdateFieldTalent(0, 0, 0) ~= nil, 'the field grid')\n"
        "assert(avatar.CanUpdateFieldTalent(9, 9, 9) == false, 'a field that is not there')\n"
        // "номер поля (ОТ 1)" -- unlike every other field argument here.
        "local field = avatar.GetCommonFieldTalentInfo(1)\n"
        "assert(userMods.FromWString(field.name) == 'Оружие', 'the first field')\n"
        "assert(field.image ~= nil, 'its icon')\n"
        "assert(avatar.GetCommonFieldTalentInfo(2).image == nil, 'an icon nobody gave')\n"
        "assert(avatar.GetCommonFieldTalentInfo(0) == nil, 'the fields count from 1')\n"
        // The ritual presets: a preset already worn changes nothing.
        "assert(avatar.GetRitualActivePreset() == DUMMY_TYPE_PRIMARY, 'the worn set')\n"
        "assert(unit.GetRitualActivePreset(avatar.GetId()) == DUMMY_TYPE_PRIMARY, 'and by id')\n"
        "Global('presets', 0)\n"
        "common.RegisterEventHandler(function() presets = presets + 1 end,"
        " 'EVENT_EQUIPMENT_ACTIVE_PRESET_CHANGED')\n"
        "avatar.SetRitualActivePreset(DUMMY_TYPE_PRIMARY)\n"
        "assert(presets == 0, 'the set it already wore was changed')\n"
        "avatar.SetRitualActivePreset(DUMMY_TYPE_SECONDARY)\n"
        "assert(avatar.GetRitualActivePreset() == DUMMY_TYPE_SECONDARY, 'it did not change')\n"
        "assert(presets == 1, 'changing it was silent')\n"
        // The class changer.
        "local changer = avatar.GetClassChangerInfo()\n"
        "assert(apitype(changer.charClassId) == 'CharacterClassId', 'the new class')\n"
        "assert(#changer.substs == 1, 'one item to swap')\n"
        "assert(#changer.substs[1].itemSubstitutions == 2, 'two things it may become')\n"
        "assert(changer.substs[1].itemId ~= nil, 'the item being swapped')\n"
        "assert(apitype(avatar.GetClassChangeData().freeClassChangeSpell) == 'SpellId',"
        " 'the spell that opens it')\n"
        "assert(avatar.GetClassChangerBonusStats({}) ~= nil, 'the summed bonus')\n"
        "assert(avatar.GetClassChangerRangeBonusStats({}) ~= nil, 'and the ranged one')\n"
        // "Должны быть указаны замены для ВСЕХ предметов" -- a short list is a
        // refusal.
        "Global('changed', 0)\n"
        "common.RegisterEventHandler(function() changed = changed + 1 end,"
        " 'EVENT_CHARACTER_CLASS_CHANGER_CHANGED')\n"
        "avatar.SetClassChangerInfo({})\n"
        "assert(changed == 0, 'an empty swap list went through')\n"
        "local option = changer.substs[1].itemSubstitutions[1]\n"
        "avatar.SetClassChangerInfo({ option.itemSubstituteParts[1][1].substItemId })\n"
        "assert(changed == 1, 'a full list was refused')\n"
        "avatar.CancelClassChanger()\n"
        "assert(avatar.GetClassChangerInfo() == nil, 'the cancelled change is still on')\n"
        "avatar.CancelClassChanger()\n"
        "assert(changed == 2, 'it was cancelled twice')\n"
        // The meta-upgrade bench: each slot takes its own kind and nothing else.
        // The pieces sit in TWO containers: the agents in the bag, the meta
        // items in the powered-weapon one.
        "local byName = {}\n"
        "for _, container in ipairs({ ITEM_CONT_INVENTORY, ITEM_CONT_POWEREDLSWEAPON }) do\n"
        "  for _, id in pairs(containerLib.GetItems(container)) do\n"
        "    byName[userMods.FromWString(itemLib.GetName(id))] = id\n"
        "  end\n"
        "end\n"
        "local source = byName['Заряженный клинок']\n"
        "local enhancer = byName['Заряженный щит']\n"
        "local agent = byName['Большое зелье лечения']\n"
        "local duplicator = byName['Большое зелье маны']\n"
        "assert(source ~= nil and enhancer ~= nil, 'the bench pieces are not in the bag')\n"
        "assert(avatar.CanPlaceMetaUpgradeSource(source) == true, 'the source slot')\n"
        "assert(avatar.CanPlaceMetaUpgradeSource(agent) == false, 'an agent as a source')\n"
        "assert(avatar.CanPlaceMetaUpgradeEnhancer(source, enhancer) == true, 'the enhancer')\n"
        "assert(avatar.CanPlaceMetaUpgradeAgent(agent) == true, 'the agent slot')\n"
        "assert(avatar.IsMetaEnhancerDuplicator(duplicator) == true, 'the duplicator')\n"
        "assert(avatar.IsMetaEnhancerDuplicator(agent) == false, 'an agent duplicates')\n"
        "assert(avatar.GetMetaUpgradeCost(source, enhancer, agent) == 7500, 'the price')\n"
        "assert(avatar.GetMetaUpgradeCost(agent, enhancer, agent) == 0, 'a wrong combination')\n"
        "local prediction = avatar.GetMetaUpgradeResults(source, enhancer, agent, 1)\n"
        "assert(prediction.canUpgrade == true, 'it cannot be upgraded')\n"
        "assert(prediction.upgradeChance == 0.35, 'the chance')\n"
        "assert(prediction.sysUpgradeChanceBehavior ~= nil, 'what happens when it fires')\n"
        // "upgradeChance: nil, ЕСЛИ ВОЗМОЖНОСТИ УЛУЧШИТЬ НЕТ".
        "local no = avatar.GetMetaUpgradeResults(source, enhancer, agent, 0)\n"
        "assert(no.canUpgrade == false and no.upgradeChance == nil, 'a chance with no upgrade')\n"
        "avatar.ShowMetaUpgradeDialog(true)\n"
        // The alchemy bench.
        "local alchemy = avatar.GetAlchemyInfo()\n"
        "assert(apitype(alchemy.id) == 'SkillId', 'the alchemy skill')\n"
        "assert(countFromZero(alchemy.recipes) == 2, 'two recipes')\n"
        "assert(alchemy.drumsCount == 2 and alchemy.drumSize == 4, 'the drum')\n"
        "assert(alchemy.perfectBonus == 2 and alchemy.unusedRollsBonus == 0.5, 'the bonuses')\n"
        "local drum = avatar.GetAlchemyDrumInfo(0)\n"
        "assert(drum.itemId ~= nil, 'the first slot is empty')\n"
        "assert(drum.correction == 1 and drum.maxCorrectionsPerColumn == 2, 'the turns')\n"
        "assert(countFromZero(drum.components) == 2, 'two components in it')\n"
        // "Пустой, пока предмет не положен в слот".
        "local empty = avatar.GetAlchemyDrumInfo(1)\n"
        "assert(empty.itemId == nil, 'the second slot is full')\n"
        "assert(countFromZero(empty.components) == 0, 'an empty slot listed components')\n"
        "assert(avatar.GetAlchemyDrumInfo(9) == nil, 'a drum that is not there')\n"
        "assert(avatar.IsAlchemyComponentsReady() == false, 'a half-filled drum is ready')\n"
        "Global('placed', 0)\n"
        "common.RegisterEventHandler(function() placed = placed + 1 end,"
        " 'EVENT_ALCHEMY_ITEM_PLACED')\n"
        "avatar.PutAlchemyItemToSlot(agent, 1)\n"
        "assert(avatar.GetAlchemyDrumInfo(1).itemId ~= nil, 'it did not go in')\n"
        "assert(avatar.IsAlchemyComponentsReady() == true, 'a full drum is not ready')\n"
        // Clearing is the same call with nil, and announces just as putting does.
        "avatar.PutAlchemyItemToSlot(nil, 1)\n"
        "assert(avatar.GetAlchemyDrumInfo(1).itemId == nil, 'the slot did not empty')\n"
        "assert(placed == 2, 'clearing was silent')\n"
        "local matched = avatar.GetAlchemyMatchedRecipe(0)\n"
        "assert(matched.perfectRecipe == true, 'the perfect arrangement')\n"
        "assert(avatar.GetAlchemyMatchedRecipe(1) == nil, 'a row that makes nothing')\n"
        "assert(avatar.IsAlchemyLineAvailable(-1) == true, 'the first row')\n"
        "assert(avatar.IsAlchemyLineAvailable(5) == false, 'a row that is not there')\n"
        "avatar.CancelAlchemy()\n"
        "assert(not avatar.GetActiveCraftingSkill())\n"
        "local component = avatar.GetComponentInfo(drum.components[0])\n"
        "assert(userMods.FromWString(component.name) == 'Трава', 'the component')\n"
        "assert(component.image ~= nil, 'its icon')\n"
        "assert(avatar.GetRecipeAfflatusItem(alchemy.recipes[0]) ~= nil, 'the insight item')\n"
        "assert(avatar.GetRecipeAfflatusItem(alchemy.recipes[1]) == nil, 'a recipe without "
        "one')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(runtime->world() != nullptr);
    QVERIFY(runtime->world()->metaDialogOpen());
}

void TestEmuWorldCharacter::mountSummonsUseTheCastClock() {
    const auto runtime = start(QStringLiteral(R"lua(
        Global("horse", mount.GetMounts()[0])
        Global("exo", mount.GetExoMount())
        Global("starts", 0)
        Global("ends", 0)
        common.RegisterEventHandler(function(p)
            starts = starts + 1
            assert(p.progress == 0 and p.spellId == nil)
            assert(p.duration == 1500 or p.duration == 3000)
        end, "EVENT_ACTION_PROGRESS_START")
        common.RegisterEventHandler(function() ends = ends + 1 end, "EVENT_ACTION_PROGRESS_FINISH")
        mount.Ride(mount.GetMountSkins(exo)[0])
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    auto& world = *runtime->world();
    const auto me = world.roster().avatarId();
    QVERIFY(world.castAction(me) && !world.castAction(me)->imageRef.isEmpty());
    runtime->step(1499);
    QVERIFY(!runtime->evaluate(
        QStringLiteral("assert(mount.GetActive() == horse and starts == 1 and ends == 0)")));
    runtime->step(1);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        assert(mount.GetActive() == exo and ends == 1)
        mount.Ride(mount.GetMountSkins(horse)[0])
    )lua")));
    runtime->step(2999);
    QVERIFY(!runtime->evaluate(
        QStringLiteral("assert(mount.GetActive() == exo) avatar.StopCasting()")));
    runtime->step(1);
    QVERIFY(!runtime->evaluate(QStringLiteral("assert(mount.GetActive() == exo and ends == 2)")));
    const auto summon = QStringLiteral("mount.Ride(mount.GetMountSkins(horse)[0])");
    QVERIFY(!runtime->evaluate(summon));
    world.setVitality(me, emu::WorldHost::Vitality::Dead);
    world.setVitality(me, emu::WorldHost::Vitality::Alive);
    runtime->step(3000);
    QCOMPARE(world.mounts().active(), 1U);
    QVERIFY(!runtime->evaluate(summon));
    runtime->step(2000);
    QVERIFY(!runtime->evaluate(summon));
    runtime->step(2999);
    QCOMPARE(world.mounts().active(), 1U);
    runtime->step(1);
    QVERIFY(!runtime->evaluate(QStringLiteral(R"lua(
        assert(mount.GetActive() == horse and mount.GetActiveSkin() == mount.GetMountSkins(horse)[0])
        assert(starts == 5 and ends == 5)
    )lua")));
    QVERIFY(runtime->handlerErrors().empty());

    auto fixture = WorldFixture::builtin();
    auto& horse = fixture.stable.mounts.front();
    horse.currentLevelStats.castTimeMs = 0;
    horse.skins.front().enabled = false;
    const auto instant = start(QStringLiteral(R"lua(
        local skins = mount.GetMountSkins(mount.GetActive())
        assert(not pcall(mount.SetSkin, skins[0]))
        mount.Dismount()
        mount.Ride(skins[0])
        assert(not mount.GetActive())
        mount.Ride(skins[1])
        assert(mount.GetActiveSkin() == skins[1])
    )lua"),
                               std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!instant->world()->castAction(instant->world()->roster().avatarId()));
}

// The last of the stable: the talent grid, the metamorph's price list, and the
// two numbers anybody can see of somebody else's animal.
void TestEmuWorldCharacter::theMountsTalentGridTheMetamorphAndWhatSomebodyElseIsRiding() {
    const auto runtime = start(QStringLiteral(
        "local horse = mount.GetMounts()[0]\n"
        "local slots = mount.GetAvailableTalents(horse)\n"
        // "список слотов под таланты(индексация с 1)" -- one-based, and the
        // talents inside a slot are one-based too.
        "assert(slots[1] ~= nil and slots[3] == nil, 'two slots, from one')\n"
        "assert(userMods.FromWString(slots[1].name) == 'Ход', 'the first slot')\n"
        "assert(slots[1].hasCustomRank == false and slots[2].hasCustomRank == true, 'ranks')\n"
        "assert(slots[2].description == nil, 'an unlabelled slot invented a description')\n"
        "assert(apitype(slots[1].talents[1]) == 'MountTalentId', 'a talent id')\n"
        "assert(slots[1].talents[3] == nil, 'the first slot offers two')\n"
        // A missing choice is false so the slot remains in the sequence.
        "local chosen = mount.GetSelectedTalents(horse)\n"
        "assert(chosen[1] ~= nil and chosen[2] == false, 'slot 1 filled, slot 2 empty')\n"
        "assert(chosen[1] == slots[1].talents[2], 'what is chosen')\n"
        // GetInfo answers a resource's name and description; the sysName is a
        // FactionId's own field, so identity is what tells two talents apart.
        "assert(userMods.FromWString(chosen[1]:GetInfo().name) == 'Выносливость', 'its name')\n"
        // An animal with no grid answers nothing at all, both ways.
        "local exo = mount.GetExoMount()\n"
        "assert(mount.GetAvailableTalents(exo) == nil, 'the exoskeleton grew a grid')\n"
        "assert(mount.GetSelectedTalents(exo) == nil, 'the exoskeleton chose a talent')\n"
        // What one talent costs and what gates it. NB no name here: that is the
        // resource id's own business.
        "local info = mount.GetTalentInfo(slots[1].talents[1])\n"
        "assert(info.price == 120, 'the price')\n"
        "assert(info.name == nil, 'GetTalentInfo answered a name it does not carry')\n"
        "assert(apitype(info.unlock) == 'UnlockId', 'the unlock')\n"
        "assert(apitype(info.talentGroups[0]) == 'MountTalentGroupId', 'its group')\n"
        "assert(info.conflictGroups[0] ~= nil and info.conflictGroups[1] == nil, 'one conflict')\n"
        "assert(mount.GetTalentInfo(nil) == nil, 'nil is a talent')\n"
        "assert(apitype(mount.GetTalentCurrency()) == 'CurrencyId', 'the alt currency')\n"
        // Choosing. The grid goes in as ONE request keyed by slot number from 1.
        "Global('changed', 0)\n"
        "common.RegisterEventHandler(function() changed = changed + 1 end,"
        " 'EVENT_STABLE_MOUNT_TALENTS_CHANGED')\n"
        // Charge rules out the Defence group, and the second slot's Barding is
        // in it -- so the pair is refused WHOLE, and a refusal leaves the old
        // grid exactly as it was. (The conflict has to span two slots to exist
        // at all: two talents of one slot are already exclusive.)
        "mount.SelectTalents(horse, { slots[1].talents[1], slots[2].talents[2] })\n"
        "assert(changed == 0, 'a conflicting pair was accepted')\n"
        "assert(mount.GetSelectedTalents(horse)[1] == slots[1].talents[2],"
        " 'the refusal changed the grid')\n"
        // A talent that slot does not offer is refused the same way.
        "mount.SelectTalents(horse, { slots[2].talents[1] })\n"
        "assert(changed == 0, 'a talent from another slot was accepted')\n"
        "mount.SelectTalents(horse, { slots[1].talents[2], slots[2].talents[1] })\n"
        "assert(changed == 1, 'a legal grid was refused')\n"
        "local after = mount.GetSelectedTalents(horse)\n"
        "assert(after[1] == slots[1].talents[2], 'slot 1 after')\n"
        "assert(after[2] == slots[2].talents[1], 'slot 2 after')\n"
        // The metamorph. Its name is the ANIMAL's, never the look it is wearing.
        "assert(userMods.FromWString(mount.GetMetamorphName()) == 'Метаморф', 'its name')\n"
        "local meta = mount.GetMetamorphBaseInfo()\n"
        "assert(meta.switchCost == 250, 'what a change of look costs')\n"
        // The docs spell the field with a lower-case c in the middle.
        "assert(apitype(meta.switchCostcurrencyId) == 'CurrencyId', 'in what')\n"
        "local looks = mount.GetMountSkins(mount.GetMetamorph())\n"
        "assert(mount.HasSwitchCost(looks[0]) == false, 'the free look')\n"
        "assert(mount.HasSwitchCost(looks[1]) == true, 'the paid look')\n"
        "assert(mount.HasSwitchCost(nil) == false, 'nil costs something')\n"
        // Somebody else's animal: two numbers, and a raise for anything that is
        // not a player at all.
        "local healer = group.GetMembers()[2].id\n"
        "local theirs = mount.GetUnitMountHealth(healer)\n"
        "assert(theirs.health == 640 and theirs.healthLimit == 900, 'their mount')\n"
        "local mine = mount.GetUnitMountHealth(avatar.GetId())\n"
        // The avatar's own is the animal in the stable, so the limit is the
        // level's own health stat rather than anything the unit carries.
        "assert(mine.health == 940 and mine.healthLimit == 1200, 'my own mount')\n"
        "assert(pcall(mount.GetUnitMountHealth, avatar.GetTarget()) == false,"
        " 'a training dummy answered for a mount')\n"
        "local wrapped = mount.GetValuedObject(horse)\n"
        "assert(wrapped:GetType() == VAL_OBJ_TYPE_MOUNT, 'the wrapper')\n"
        "assert(mount.GetValuedObject(nil) == nil, 'nil wrapped')\n"
        // One list with a flag on each entry, read from the other end.
        "local ctx = mount.GetActiveContextActions()\n"
        "assert(ctx[1] ~= nil and ctx[2] == nil, 'the mount action, from one')\n"
        "assert(userMods.FromWString(avatar.GetContextActionInfo(ctx[1]).name) == 'Рывок',"
        " 'the same action the avatar lists')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

} // namespace

QTEST_MAIN(TestEmuWorldCharacter)
#include "test_emu_world_character.moc"
