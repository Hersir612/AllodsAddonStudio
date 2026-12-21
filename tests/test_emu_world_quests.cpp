// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: quests, maps, missions, ships and the astral.

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/host_chat.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_mounts.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;

namespace {

class TestEmuWorldQuests : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theQuestBookKeepsResourcesAndObjectsApart();
    void aQuestHandlerCanChangeTrackingDuringDiscard();
    void aFullQuestBookRefusesBothSources();
    void aDeviceNamesTheShipTheHangarListed();
    void mapGeodataProjectsAroundWhereTheFixturePutTheAvatar();
    void theMapCatalogueIsWalkedFromBlocksDownToMarkers();
    void geodataIsAbsentExactlyWhereTheCardSaysItIs();
    void aMapsQuestsAreSplitIntoImportantAndLow();
    void theCallsForHelpAndTheTracksNameWhatTheyFollow();
    void devicePreviewDoesNotChangeTheStore();
    void theShipyardStoresSellsDressesAndLendsAShip();
    void theAstralIsAMapOfSectorsPointsAndWhatStandsInAHub();
    void theMissionScreenRemembersScenesMarksAndTheChatLine();
    void aWhisperTargetIsAPermanentIdNotALocalObject();
    void whatAShipsDevicesDoAndWhatItsNavigatorWatches();
    void aQuestCanBeInThreeListsBesideTheBookAndNoneOfThemIsTheBook();
    void theAchievementTreeTheTutorialBookAndTheBoardsRules();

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

void TestEmuWorldQuests::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

void TestEmuWorldQuests::aFullQuestBookRefusesBothSources() {
    auto fixture = WorldFixture::builtin();
    int held = 0;
    for (const auto& quest : fixture.quests)
        if (!quest.offered && !quest.completed)
            ++held;
    for (; held < emu::QuestWorld::kQuestLimit; ++held) {
        emu::FixtureQuest entry;
        entry.sysName = QStringLiteral("Quest_Filler_%1").arg(held);
        fixture.quests.push_back(std::move(entry));
    }
    const auto runtime = start(QStringLiteral(R"lua(
        local offered = avatar.GetAvailableQuests()[1]
        local invite = avatar.GetQuestShareInvitations()[1]
        local held, limit = avatar.GetQuestsLimit()
        assert(held == limit and invite.questId == offered)
        local rejected, causes, received = {}, {}, 0
        common.RegisterEventHandler(function(p)
            table.insert(rejected, p.questId)
        end, "EVENT_QUEST_START_FAILED_LOG_FULL")
        common.RegisterEventHandler(function(p)
            table.insert(causes, p.result)
        end, "EVENT_QUEST_ACCEPT_ERROR")
        common.RegisterEventHandler(function() received = received + 1 end, "EVENT_QUEST_RECEIVED")
        for _,id in ipairs(avatar.GetUnitList()) do
            if object.GetName(id) == userMods.ToWString("Торговец Ждан") then avatar.StartInteract(id) end
        end
        avatar.RequestInteractions()
        avatar.AcceptQuest(offered)
        avatar.AcceptShareQuest(invite.shareId)
        assert(received == 0 and avatar.GetQuestsLimit() == limit)
        assert(#rejected == 2 and #causes == 2 and type(ACCEPT_ERROR_TOO_MANY_ACTIVE_QUESTS) == "number")
        for i=1,2 do
            assert(rejected[i] == offered and causes[i] == ACCEPT_ERROR_TOO_MANY_ACTIVE_QUESTS)
        end
        avatar.DiscardQuest(avatar.GetQuestBook()[1])
        avatar.AcceptQuest(offered)
        assert(received == 1 and #rejected == 2 and avatar.GetQuestsLimit() == limit)
    )lua"),
                               std::move(fixture));
    QVERIFY2(runtime && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->handlerErrors().empty());
}

void TestEmuWorldQuests::aQuestHandlerCanChangeTrackingDuringDiscard() {
    const auto run = start(QStringLiteral(R"lua(
        local book = avatar.GetQuestBook()
        avatar.SetCurrentQuest(book[1])
        common.RegisterEventHandler(function(p)
            assert(p.questId == avatar.GetCurrentQuest())
            if not p.questId then
                assert(avatar.GetQuestProgress(book[1]) == nil)
                LogInfo('cleared')
                avatar.SetCurrentQuest(book[2])
            else
                assert(p.questId == book[2])
                LogInfo('selected')
            end
        end, 'EVENT_CURRENT_QUEST_CHANGED')
        common.RegisterEventHandler(function()
            assert(avatar.GetCurrentQuest() == book[2])
            LogInfo('book')
        end, 'EVENT_QUEST_BOOK_CHANGED')
        avatar.DiscardQuest(book[1])
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->handlerErrors().empty());
    QCOMPARE(testsupport::saidByTheAddon(*run),
             QStringList({QStringLiteral("cleared"), QStringLiteral("selected"), QStringLiteral("book")}));
}

// A quest is a RESOURCE and an objective is an OBJECT, and the docs keep them
// apart on purpose: GetQuestInfo takes a QuestId, GetQuestObjectiveInfo takes an
// ObjectId. Two characters on the same quest hold the same QuestId, which is
// what lets an addon compare them -- so the id has to survive a round trip
// through the book and still equal itself.
void TestEmuWorldQuests::theQuestBookKeepsResourcesAndObjectsApart() {
    const auto runtime = start(QStringLiteral(
        "local book = avatar.GetQuestBook()\n"
        // The book is what the avatar HOLDS: a quest an NPC is merely offering
        // and one finished long ago are in the world's list but not here.
        "assert(#book == 4, 'quests: ' .. tostring(#book))\n"
        "assert(book[1] ~= nil, 'the book is indexed from 1')\n"
        "assert(common.GetApiType(book[1]) == 'QuestId', 'a quest is a resource: '"
        " .. tostring(common.GetApiType(book[1])))\n"
        // The same quest asked for twice is the same id, and works as a key.
        "local t = {}\n"
        "t[book[1]] = 'stored'\n"
        "assert(t[avatar.GetQuestBook()[1]] == 'stored', 'a QuestId is not a stable key')\n"
        "local info = avatar.GetQuestInfo(book[1])\n"
        "assert(info.sysName == 'Quest_WolvesOfTheGlade', 'sysName: ' .. tostring(info.sysName))\n"
        "assert(info.id == book[1], 'the card names the quest it came from')\n"
        // "name / goal: ValuedText or nil" -- the TYPE matters: a caller does
        // :ToWString() on it, which a WString does not have.
        "assert(common.GetApiType(info.name) == 'ValuedText', 'the name is a ValuedText')\n"
        "assert(info.level == 42 and info.requiredLevel == 40, 'levels')\n"
        // Progress reports the state as the DECLARED constant, not a raw number.
        "local progress = avatar.GetQuestProgress(book[1])\n"
        "assert(progress.state == QUEST_IN_PROGRESS, 'state is not the declared constant')\n"
        "assert(avatar.GetQuestProgress(book[2]).state == QUEST_READY_TO_RETURN, 'second')\n"
        "assert(avatar.IsQuestFinished(book[2]) == false, 'ready to return is not finished')\n"
        // Objectives are indexed from ZERO while the book is indexed from one.
        // Both are what the cards say, and an addon walking them indexes each
        // differently.
        "assert(progress.objectives[0] ~= nil, 'objectives are indexed from 0')\n"
        "local first = avatar.GetQuestObjectiveInfo(progress.objectives[0])\n"
        "assert(first.progress == 7 and first.required == 12, 'counter')\n"
        "assert(first.type == QUEST_COUNT_KILL, 'objective type')\n"
        "assert(first.questId == book[1], 'an objective knows its quest')\n"
        // The third objective is internal: a tracker must be able to skip it.
        "local hidden = avatar.GetQuestObjectiveInfo(progress.objectives[2])\n"
        "assert(hidden.isInternal == true and hidden.showCounterValue == false, 'internal')\n"
        // The timer is absent unless the quest has one.
        "assert(avatar.GetQuestProgress(book[1]).timerDurationMs == nil, 'no timer')\n"
        "assert(avatar.GetQuestProgress(book[3]).timerDurationMs ~= nil, 'the timed one')\n"
        // Two returns, not a table.
        "local held, limit = avatar.GetQuestsLimit()\n"
        "assert(held == 4 and limit > held, 'limit: ' .. tostring(held) .. '/' .. "
        "tostring(limit))\n"
        // Tracking is a writer that reads back and announces itself.
        "Global('tracked', 0)\n"
        "common.RegisterEventHandler(function(p) assert(p.questId == avatar.GetCurrentQuest()); "
        "tracked = tracked + 1 end,"
        " 'EVENT_CURRENT_QUEST_CHANGED')\n"
        "assert(avatar.GetCurrentQuest() == nil, 'nothing is tracked to start with')\n"
        "avatar.SetCurrentQuest(book[2])\n"
        "assert(avatar.GetCurrentQuest() == book[2], 'tracking did not stick')\n"
        "avatar.SetCurrentQuest(book[2])\n"
        "assert(tracked == 1, 're-selecting a quest fired twice')\n"
        "avatar.SetCurrentQuest(nil)\n"
        "avatar.SetCurrentQuest(book[1])\n"
        // The journal shrinks while the remaining resources retain their IDs.
        "avatar.DiscardQuest(book[1])\n"
        "assert(tracked == 4 and avatar.GetCurrentQuest() == nil, 'discard did not clear "
        "current')\n"
        "assert(#avatar.GetQuestBook() == 3 and avatar.GetQuestBook()[1] == book[2])\n"
        "assert(avatar.GetQuestProgress(book[1]) == nil, 'discarded')\n"
        // The timed one says it cannot be cancelled, and is not.
        "avatar.DiscardQuest(book[3])\n"
        "assert(avatar.GetQuestProgress(book[3]).state == QUEST_FAILED, 'still failed')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The four ship libraries are four VIEWS of one thing, and the check that says
// so is that a device asked for its transport names the ship the hangar listed,
// and that the ship transport.* reports speeds for is the one hangar.* calls
// active. Four separate models would make each of those a coincidence.
void TestEmuWorldQuests::aDeviceNamesTheShipTheHangarListed() {
    const auto runtime = start(QStringLiteral(
        "local ships = hangar.GetShips()\n"
        "assert(#ships == 2, 'ships: ' .. tostring(#ships))\n"
        "local flying = hangar.GetActiveShip()\n"
        "assert(flying == ships[1], 'the first ship is the one in the sky')\n"
        "assert(userMods.FromWString(hangar.GetShipInfo(flying).name) == 'Буревестник', 'name')\n"
        "assert(hangar.GetShipInfo(flying).isEnhanced == true, 'enhanced')\n"
        // The hull is read through the ship, and the skin only exists on one.
        // The hull and the skin are RESOURCES, so the ship names one and the
        // resource describes it -- and the scout wears no skin to name.
        "local hull = hangar.GetActiveShipHull()\n"
        "assert(apitype(hull) == 'VisualShipId', 'a hull is a resource')\n"
        "assert(hangar.GetHullInfo(hull).name ~= nil, 'hull')\n"
        "assert(hull:GetInfo().sysCannonVisualType == 'ENUM_CANNON_VISUAL_TYPE_BRIG', 'cannons')\n"
        "assert(hangar.GetActiveShipSkin() ~= nil, 'the flagship wears a skin')\n"
        // THE point of one model: a device names its ship, and it is that ship.
        "local devices = transport.GetDevices(flying)\n"
        // Five: a cannon, a navigator, an armour plate and the two the ship is
        // steered with -- and having something to steer with is exactly what
        // transport.CanDrawInterface answers by.
        "assert(#devices == 5, 'devices: ' .. tostring(#devices))\n"
        "assert(device.GetTransport(devices[1]) == flying, 'a device lost its ship')\n"
        "assert(userMods.FromWString(hangar.GetDeviceInfo(devices[1]).name) =="
        " 'Носовое орудие', 'device name')\n"
        // Usable devices and passive armour are told apart, and only a cannon
        // needs a crosshair.
        "assert(device.IsUsable(devices[1]) == true, 'the cannon is not usable')\n"
        "assert(device.IsUsable(devices[3]) == false, 'the armour plate is usable')\n"
        "assert(device.GetUsableDeviceType(devices[1]) == USDEV_CANNON, 'device type')\n"
        "assert(device.GetUsableDeviceInfo(devices[1]).hasCrosshair == true, 'crosshair')\n"
        "assert(device.GetUsableDeviceInfo(devices[2]).hasCrosshair == false, 'navigator aims')\n"
        "assert(device.GetUsableDeviceInfo(devices[3]) == nil, 'armour is not a usable device')\n"
        // The two constant families this file REPORTS, so it must declare them.
        // Their numbers are not decoration: ShipControlZ concatenates a side and
        // a device type into the name of a panel in its own form, so a family
        // that is short, misordered, or misspelled does not compare wrong
        // quietly -- it asks for a child nothing authored. The docs list fifteen
        // USDEV names, and the shield is the LAST of them.
        "assert(USDEV_NOT_USABLE_DEVICE == 0 and USDEV_SHIELD == 14, 'the USDEV family')\n"
        "assert(USDEV_SCANER ~= nil, 'the client spells it with one N')\n"
        "assert(SHIP_SIDE_NONE == 0 and SHIP_SIDE_FRONT == 2 and SHIP_SIDE_RIGHT == 5, 'sides')\n"
        // A slot is a PAIR -- which face, and the index on it.
        "local slot = device.GetShipSlotInfo(devices[1])\n"
        "assert(slot.side == SHIP_SIDE_FRONT, 'the cannon is at the bow')\n"
        "assert(slot.interfaceSlot == 1 and slot.sysSlotType == 'FrontCannon', 'slot')\n"
        "assert(device.GetShipSlotInfo(devices[2]).side == SHIP_SIDE_REAR, 'the bridge is aft')\n"
        // The same ship in flight, read through transport.*.
        "assert(transport.GetEnergy(flying).value == 68, 'energy')\n"
        "assert(transport.GetEnergy(flying).changeRate < 0, 'cooling down')\n"
        "assert(transport.GetVelocities(flying).horizontal > 0, 'moving forward')\n"
        "assert(transport.GetPosition(flying).posX == 1200, 'position')\n"
        "local info = transport.GetShipInfo(flying)\n"
        "assert(userMods.FromWString(info.ownerName) =="
        " userMods.FromWString(object.GetName(avatar.GetId())), 'owner')\n"
        "assert(userMods.FromWString(info.ownerGuildName) == 'Стальные Клыки', 'owner guild')\n"
        // Summoning the other one lands the first: exactly one may fly.
        "Global('changed', 0)\n"
        "common.RegisterEventHandler(function() changed = changed + 1 end,"
        " 'EVENT_HANGAR_SHIPS_CHANGED')\n"
        "hangar.SummonShip(ships[2])\n"
        "assert(hangar.GetActiveShip() == ships[2], 'the second did not take off')\n"
        "assert(changed == 1, 'summoning was silent')\n"
        "assert(#transport.GetDevices(ships[2]) == 0, 'the scout carries no devices')\n"
        "assert(hangar.GetActiveShipSkin() == nil, 'the scout wears no skin')\n"
        "hangar.UnsummonShip()\n"
        "assert(hangar.GetActiveShip() == nil, 'nothing should be flying')\n"
        // The sector is a place on the map and not a property of the ship, so
        // it is still there with nothing in the sky. It used to be named by
        // whatever was flying, which made an empty hangar an empty astral.
        "assert(astral.GetCurrentSector() ~= nil, 'the sector went away with the ship')\n"
        "hangar.SummonShip(ships[1])\n"
        "assert(astral.GetSectorInfo(astral.GetCurrentSector()).techLevel == 1, 'sector')\n"
        "assert(astral.IsInHub() == false, 'in a sector, not a hub')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The geodata is not the game's map -- there is no map image in a fixture --
// but it has to be one an addon can project against, and the pin it computes
// has to land where the fixture says the creature stands. That is the contract,
// so the case does the projection the docs' own example does.
void TestEmuWorldQuests::mapGeodataProjectsAroundWhereTheFixturePutTheAvatar() {
    // A fixture that names no zones map has none, and without one there is no
    // geodata to have -- the documented nil, checked first. The shipped fixture
    // does name one, so the mapless branch needs a fixture that clears it.
    WorldFixture nowhere = WorldFixture::builtin();
    nowhere.mapSysName.clear();
    const auto mapless = start(
        QStringLiteral(
            "assert(cartographer.GetZonesMapInfo() == nil, 'a fixture with no map has one')\n"
            "assert(cartographer.GetCurrentZoneInfo().zonesMapId == nil, 'and no id for it')\n"
            "assert(cartographer.GetMapGeodata() == nil, 'nor geodata')\n"
            // The catalogue is still there: the client ships its maps whether or
            // not the character is standing on one of them.
            "assert(cartographer.GetMapBlocks()[0] ~= nil, 'the blocks went away too')\n"),
        std::move(nowhere));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(mapless);

    // A fixture naming a map the catalogue does not describe still gets one, so
    // that the smallest useful fixture has something to project against.
    WorldFixture mapped = WorldFixture::builtin();
    mapped.mapSysName = QStringLiteral("Novograd");
    const auto runtime = start(QStringLiteral(
        "local geo = cartographer.GetMapGeodata(cartographer.GetZonesMapInfo().id)\n"
        "assert(geo, 'the fixture names a map, so it has geodata')\n"
        "assert(geo.width > 0 and geo.height > 0, 'a map covers some ground')\n"
        "local pos = avatar.GetPos()\n"
        // The avatar is inside the rectangle...
        "assert(pos.posX >= geo.x and pos.posX <= geo.x + geo.width, 'x outside the map')\n"
        "assert(pos.posY >= geo.y and pos.posY <= geo.y + geo.height, 'y outside the map')\n"
        // ...and the docs' projection puts it in the middle of the texture.
        "local px = (pos.posX - (geo.x + geo.width / 2)) / geo.width\n"
        "local py = ((geo.y + geo.height / 2) - pos.posY) / geo.height\n"
        "assert(math.abs(px) < 0.001 and math.abs(py) < 0.001, 'the avatar is centred')\n"),
        std::move(mapped));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

// The walk eight addons of the corpus make on their first frame: blocks, then
// the maps under them, then what is painted on a map. They do it to work out
// which language the client speaks -- by comparing a block's NAME against a
// table of translations -- so an empty catalogue does not merely answer less,
// it answers "English" to a Russian client.
void TestEmuWorldQuests::theMapCatalogueIsWalkedFromBlocksDownToMarkers() {
    const auto runtime = start(QStringLiteral(
        "local blocks = cartographer.GetMapBlocks()\n"
        "assert(blocks[0] ~= nil, 'the block list is indexed from 0')\n"
        "local byName = {}\n"
        "local count = 0\n"
        "for i = 0, 31 do\n"
        "  local id = blocks[i]\n"
        "  if not id then break end\n"
        "  local info = cartographer.GetMapBlockInfo(id)\n"
        "  assert(info, 'a block id with no block behind it')\n"
        "  byName[userMods.FromWString(info.name)] = info\n"
        "  count = count + 1\n"
        "end\n"
        "assert(count == 3, 'blocks: ' .. tostring(count))\n"
        "local league = byName['Лига']\n"
        "assert(league, 'the localization sniff eight addons make finds nothing')\n"
        "assert(league.isShowInList == true, 'a block the client hides from its own list')\n"
        // The maps of a block, and the map of the zone the avatar is in.
        "assert(league.zonesMaps[0] ~= nil, 'the block holds no maps')\n"
        "local zone = cartographer.GetCurrentZoneInfo()\n"
        "assert(zone.zonesMapId ~= nil, 'the fixture stands nowhere')\n"
        "assert(userMods.FromWString(zone.allod) == 'Кания', 'the allod')\n"
        "assert(zone.sysZoneName == 'Novograd', 'the system name an addon gates on')\n"
        "local map = cartographer.GetZonesMapInfo(zone.zonesMapId)\n"
        "assert(map.sysName == 'ZoneLeague1', 'sysName')\n"
        "assert(map.mapBlockId ~= nil, 'the map names no block')\n"
        "assert(cartographer.GetMapBlockInfo(map.mapBlockId).name == league.name,\n"
        "       'the map named another block')\n"
        "assert(map.minLevel == 1 and map.maxLevel == 12, 'the comfortable levels')\n"
        "assert(map.texture ~= nil, 'no texture id to paint the minimap with')\n"
        // Asking with no argument at all is asking about the current map.
        "assert(cartographer.GetZonesMapInfo().sysName == map.sysName, 'the implicit map')\n"
        "assert(cartographer.GetZonesMapId('ZoneLeague1') == zone.zonesMapId, 'lookup by name')\n"
        "assert(cartographer.GetZonesMapId('NoSuchMap') == nil, 'a map that is not there')\n"
        // The zone's own string attributes, read exactly as the card's example
        // reads them.
        "assert(cartographer.GetCurrentZoneAttributes()['Goblinoball'], 'zone attributes')\n"
        "assert(cartographer.GetCurrentZoneAttributes()['Nothing'] == nil, 'a stray one')\n"
        // The markers on the map: a type list derived from what stands there,
        // and one entry per thing wearing the type.
        "local markers = cartographer.GetMapMarkers(zone.zonesMapId)\n"
        "assert(markers[0] ~= nil and markers[2] ~= nil, 'three marker types, from 0')\n"
        "assert(markers[3] == nil, 'a fourth marker type appeared')\n"
        "assert(common.GetApiType(markers[0]) == 'InterfaceMapMarkerId', 'marker id kind')\n"
        "local seen = {}\n"
        "for i = 0, 2 do\n"
        "  local info = cartographer.GetMarkerInfo(markers[i])\n"
        "  assert(info and info.syaName, 'the card spells the field syaName')\n"
        "  assert(info.image ~= nil, 'a marker with no icon to draw')\n"
        "  seen[info.syaName] = cartographer.GetMapMarkerObjects(zone.zonesMapId, markers[i])\n"
        "end\n"
        "assert(seen['Marker_Vendor'] and seen['Marker_Vendor'][1] ~= nil, 'two vendors')\n"
        "assert(seen['Marker_Vendor'][2] == nil, 'a third vendor')\n"
        "assert(seen['Marker_Mailbox'][1] == nil, 'one mailbox')\n"
        "local first = seen['Marker_Vendor'][0]\n"
        "assert(first.pos and first.pos.posX == 1150, 'the marked place moved')\n"
        "assert(first.geodata and first.geodata.width > 0, 'no geodata beside the marker')\n"
        // The modifier the map is running under, and its id kind.
        "local mods = cartographer.GetCurrentMapModifiers()\n"
        "assert(mods[0] ~= nil and mods[1] == nil, 'one modifier')\n"
        "assert(common.GetApiType(mods[0]) == 'MapModifierId', 'modifier id kind')\n"
        "local mod = cartographer.GetMapModifierInfo(mods[0])\n"
        "assert(mod.difficult == 1 and mod.image ~= nil, 'the modifier card')\n"
        "assert(mod.finishTime == nil, 'a modifier that never ends reported an end')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The Geodata card names three reasons for a projection to be impossible, and
// every one of them is a nil an addon branches on rather than an error.
void TestEmuWorldQuests::geodataIsAbsentExactlyWhereTheCardSaysItIs() {
    const auto runtime = start(QStringLiteral(
        "local here = cartographer.GetZonesMapId('ZoneLeague1')\n"
        "local astral = cartographer.GetZonesMapId('ZoneWorld_Astral')\n"
        "local elsewhere = cartographer.GetZonesMapId('ZoneLeague2')\n"
        // A map of unknown places that shows no positions has no geodata...
        "assert(cartographer.GetMapGeodata(astral) == nil, 'the astral projected')\n"
        "assert(cartographer.CanNavigateToPoint(astral) == false, 'a route into the astral')\n"
        "assert(cartographer.CanNavigateToPoint(here) == true, 'no route to the capital')\n"
        // ...and neither has a map the run has no rectangle for and nobody on.
        "assert(cartographer.GetMapGeodata(elsewhere) ~= nil, 'the neighbour has a rectangle')\n"
        // The avatar projects onto the map it is standing on and no other.
        "local me = avatar.GetId()\n"
        "assert(cartographer.GetObjectGeodata(me, here) ~= nil, 'the avatar does not project')\n"
        "assert(cartographer.GetObjectGeodata(me, elsewhere) == nil, 'projected elsewhere')\n"
        "assert(cartographer.GetObjectGeodata(me, astral) == nil, 'projected onto the astral')\n"
        "assert(cartographer.GetObjectGeodata(me) ~= nil, 'the implicit map')\n"
        // The three questions about the current map, each answered from the map
        // record rather than invented.
        "assert(cartographer.IsOnCommon() == false, 'the capital became cross-server')\n"
        "assert(cartographer.IsCurrentZoneRiftMap() == false, 'the capital became a rift')\n"
        "assert(cartographer.IsCurrentZoneAnonymizedMap() == false, 'anonymized')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

// A quest belongs to a map, and the map reports the important ones apart from
// the ones that do not count towards its progress. The final quest's state is
// read from the BOOK, so the two can never disagree.
void TestEmuWorldQuests::aMapsQuestsAreSplitIntoImportantAndLow() {
    const auto runtime = start(QStringLiteral(
        "local here = cartographer.GetZonesMapId('ZoneLeague1')\n"
        "local quests = cartographer.GetZonesMapQuests(here)\n"
        "assert(quests.totalCount == 2, 'important: ' .. tostring(quests.totalCount))\n"
        "assert(quests.currentCount == 1, 'active important quests')\n"
        "assert(quests.completedCount == 0, 'nothing is finished yet')\n"
        "assert(quests.currentQuests[1] ~= nil, 'the current list is indexed from 1')\n"
        "local info = avatar.GetQuestInfo(quests.currentQuests[1])\n"
        "assert(info.sysName == 'Quest_WolvesOfTheGlade', 'the wrong quest is on the map')\n"
        "local low = cartographer.GetZonesMapLowQuests(here)\n"
        "assert(low.totalCount == 1 and low.currentCount == 1, 'the unimportant one')\n"
        "assert(avatar.GetQuestInfo(low.currentQuests[1]).sysName == 'Quest_MessageToTheCaptain',\n"
        "       'the low list holds the wrong quest')\n"
        // A failed quest counts towards the total and is in neither list.
        "assert(quests.currentCount + quests.completedCount < quests.totalCount,\n"
        "       'the failed delivery slipped into a list')\n"
        "assert(cartographer.IsFinalQuestCompleted(here) == false, 'it is still in progress')\n"
        // The objective's points, and their projection onto this map. The third
        // point is on the neighbouring map, so it has no geodata HERE -- the
        // hole the card describes.
        "local progress = avatar.GetQuestProgress(quests.currentQuests[1])\n"
        "local first = progress.objectives[0]\n"
        "local objective = avatar.GetQuestObjectiveInfo(first)\n"
        "assert(objective.locations[0] ~= nil, 'the points are indexed from 0')\n"
        "assert(objective.locations[0].zonesMapId == here, 'the point names another map')\n"
        "assert(objective.locations[0].radius == 60, 'the radius')\n"
        "assert(objective.locations[1].radius == nil, 'a zero radius was reported')\n"
        "local geos = cartographer.GetQuestObjectiveGeodata(first, here)\n"
        "assert(geos[0] ~= nil and geos[1] ~= nil, 'the two points on this map')\n"
        "assert(geos[2] == nil, 'a point on another map projected here')\n"
        // And the return point, which is what GetQuestGeodata is for.
        "local ret = cartographer.GetQuestGeodata(quests.currentQuests[1], here)\n"
        "assert(ret and ret.returnGeodata, 'the return point does not project')\n"
        "local away = cartographer.GetQuestGeodata(quests.currentQuests[1],\n"
        "                                          cartographer.GetZonesMapId('ZoneLeague2'))\n"
        "assert(away and away.returnGeodata == nil, 'the return point went abroad')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

void TestEmuWorldQuests::theCallsForHelpAndTheTracksNameWhatTheyFollow() {
    const auto runtime = start(QStringLiteral(
        "local calls = cartographer.GetSosObjects()\n"
        "assert(calls[1] ~= nil and calls[2] == nil, 'one call, indexed from 1')\n"
        "local call = cartographer.GetSosInfo(calls[1])\n"
        "assert(userMods.FromWString(call.requesterName) == 'Следопыт Ланс', 'who is calling')\n"
        "assert(call.zonesMapId == cartographer.GetZonesMapId('ZoneLeague1'), 'the map it is on')\n"
        "assert(call.position.posX == 1320, 'where it is')\n"
        "assert(call.remainingMs < call.durationMs, 'a call that has not started counting')\n"
        // A track follows a creature by name, and reports that creature's id
        // and place -- so a panel drawing one can target what it draws.
        "local tracks = objects.GetTracks()\n"
        "assert(tracks[0] ~= nil and tracks[1] == nil, 'one track, indexed from 0')\n"
        "local track = objects.GetTrackInfo(tracks[0])\n"
        "assert(track.sysName == 'Track_Standard', 'the technical name')\n"
        "assert(track.objectId ~= nil, 'the followed creature is in the world')\n"
        "assert(object.GetName(track.objectId) ~= nil, 'and the id resolves')\n"
        "assert(track.level == unit.GetLevel(track.objectId), 'the level came from elsewhere')\n"
        "assert(track.position ~= nil, 'no place for the thing being followed')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

void TestEmuWorldQuests::devicePreviewDoesNotChangeTheStore() {
    const auto runtime =
        start(QStringLiteral("local id = hangar.GetAllowedDeviceTypes()[1].deviceId\n"
                             "local before = hangar.GetDeviceInfo(id).count\n"
                             "hangar.PreviewPurchasedDevice(id)\n"
                             "assert(hangar.GetDeviceInfo(id).count == before)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->world());
    const auto& hangar = runtime->world()->ships().hangar();
    QVERIFY(!hangar.allowed.empty());
    QVERIFY(hangar.previewed == hangar.allowed.front().device);
    QVERIFY(!runtime->evaluate(QStringLiteral("hangar.ResetDevicePreview()")));
    QVERIFY(!hangar.previewed);
}

// The hangar with the ship parked in it: what it stores is not what is bolted
// on, and every act here is refused unless the hangar is in the mode for it.
void TestEmuWorldQuests::theShipyardStoresSellsDressesAndLendsAShip() {
    const auto runtime = start(QStringLiteral(
        // Two piles, and they are different piles.
        "local stored = hangar.GetDevices()\n"
        "assert(#stored == 4, 'stored: ' .. tostring(#stored))\n"
        "local flying = hangar.GetActiveShip()\n"
        "assert(#transport.GetDevices(flying) == 5, 'the ship carries five')\n"
        "assert(stored[1] ~= transport.GetDevices(flying)[1], 'one pile, not two')\n"
        "local cannon = hangar.GetDeviceInfo(stored[1])\n"
        "assert(userMods.FromWString(cannon.name) == 'Тяжёлое орудие', 'stored name')\n"
        "assert(cannon.count == 3, 'the hangar holds three of them')\n"
        "assert(cannon.type == USDEV_CANNON and cannon.quality == 3, 'kind and quality')\n"
        "assert(cannon.techLevel == 4, 'tech level')\n"
        "assert(userMods.FromWString(cannon.category) == 'Вооружение', 'category')\n"
        "assert(cannon.sysCategoryName == 'DeviceCategory_Weapon', 'category by name')\n"
        "assert(cannon.sysDebugName == 'Device_HeavyCannon', 'debug name')\n"
        "assert(cannon.image ~= nil, 'an icon')\n"
        // A device bolted on answers the same record, and carries exactly one.
        "assert(hangar.GetDeviceInfo(transport.GetDevices(flying)[1]).count == 1, 'one aboard')\n"
        // The offer list, and what buying does to the pile.
        "local offers = hangar.GetAllowedDeviceTypes()\n"
        "assert(#offers == 2, 'two offers')\n"
        "assert(offers[1].deviceId == stored[1] and offers[1].currencyId == nil, 'in copper')\n"
        "assert(offers[1].amount == 45000, 'the price')\n"
        "assert(apitype(offers[2].currencyId) == 'CurrencyId', 'an alternative currency')\n"
        "hangar.PreviewPurchasedDevice(offers[1].deviceId)\n"
        "hangar.ResetDevicePreview()\n"
        "hangar.PurchaseDevice(offers[1].deviceId)\n"
        "assert(hangar.GetDeviceInfo(stored[1]).count == 4, 'buying added nothing')\n"
        // A device the hangar merely stores cannot be bought.
        "hangar.PurchaseDevice(stored[4])\n"
        "assert(hangar.GetDeviceInfo(stored[4]).count == 1, 'an unoffered device was sold')\n"
        "hangar.RemoveDeviceFromHangar(stored[1], 2)\n"
        "assert(hangar.GetDeviceInfo(stored[1]).count == 2, 'throwing two away')\n"
        "hangar.RemoveDeviceFromHangar(stored[1], 9)\n"
        "assert(hangar.GetDeviceInfo(stored[1]).count == 2, 'threw away more than it held')\n"
        // Replace mode: the offer belongs to the slot being replaced.
        "assert(#hangar.GetSlotDevices() == 1, 'what fits the slot being replaced')\n"
        "assert(hangar.CanRemoveDevice() == true, 'the slot can be emptied')\n"
        "Global('devicesChanged', 0)\n"
        "common.RegisterEventHandler(function() devicesChanged = devicesChanged + 1 end,"
        " 'EVENT_TRANSPORT_DEVICES_CHANGED')\n"
        "local removed = transport.GetDevices(flying)[1]\n"
        "hangar.RemoveDevice()\n"
        "assert(not object.IsExist(removed) and not device.IsUsable(removed), 'still armed')\n"
        "assert(#transport.GetDevices(flying) == 4, 'unbolted device still listed')\n"
        "assert(hangar.CanRemoveDevice() == false, 'an empty slot can be emptied again')\n"
        "hangar.ReplaceDevice(hangar.GetSlotDevices()[1])\n"
        "local bolted = hangar.GetDeviceInfo(transport.GetDevices(flying)[1])\n"
        "assert(userMods.FromWString(bolted.name) == 'Тяжёлое орудие', 'the swap')\n"
        "assert(bolted.count == 1, 'a ship carries one of a kind')\n"
        // The mount point is the ship's and survives the swap.
        "assert(device.GetShipSlotInfo(transport.GetDevices(flying)[1]).sysSlotType =="
        " 'FrontCannon', 'the mount point moved')\n"
        "assert(devicesChanged == 2, 'the two swaps were silent')\n"
        // The visual customization.
        "assert(hangar.CanCustomize() == true, 'nothing may be dressed')\n"
        "local slots = hangar.GetCustomizationSlots()\n"
        "assert(#slots == 2, 'two slots')\n"
        "local sails = hangar.GetCustomizationSlotInfo(slots[1])\n"
        "assert(sails.sysName == 'ENUM_Slot_Sails_01', 'which slot')\n"
        "assert(sails.currentDeviceId == sails.initialDeviceId, 'nothing chosen yet')\n"
        "assert(hangar.GetCustomizationSlotInfo(slots[2]).currentDeviceId == nil, 'empty')\n"
        "assert(hangar.GetCustomizationCost(slots[1]) == 800, 'what changing it costs')\n"
        "assert(apitype(hangar.GetCustomizationCurrency()) == 'CurrencyId', 'paid in')\n"
        "local fit = hangar.GetCustomizationSlotDevices(slots[1])\n"
        "assert(#fit == 2, 'two sails fit the sail slot')\n"
        "Global('dressed', 0)\n"
        "common.RegisterEventHandler(function() dressed = dressed + 1 end,"
        " 'EVENT_SHIP_CUSTOMIZING_CHANGED')\n"
        "hangar.ChangeSlotCustomization(slots[1], fit[2])\n"
        "assert(hangar.GetCustomizationSlotInfo(slots[1]).currentDeviceId == fit[2], 'chosen')\n"
        // A device that does not fit this slot is refused, not stood in it.
        "hangar.ChangeSlotCustomization(slots[2], fit[2])\n"
        "assert(hangar.GetCustomizationSlotInfo(slots[2]).currentDeviceId == nil, 'wrong slot')\n"
        "assert(dressed == 1, 'the refusal announced a change')\n"
        "hangar.RevertCustomization()\n"
        "assert(hangar.GetCustomizationSlotInfo(slots[1]).currentDeviceId == fit[1], 'reverted')\n"
        "hangar.ChangeSlotCustomization(slots[1], fit[2])\n"
        "hangar.ApplyCustomization()\n"
        "assert(hangar.GetCustomizationSlotInfo(slots[1]).initialDeviceId == fit[2], 'applied')\n"
        // The hull and the skin are switched by resource, and only to one on
        // the list.
        "local hulls = hangar.GetAvailableHulls()\n"
        "assert(#hulls == 3 and apitype(hulls[1]) == 'VisualShipId', 'the hulls')\n"
        "assert(#hangar.GetAvailableSkins() == 2, 'the skins')\n"
        "Global('hullChanged', 0)\n"
        "common.RegisterEventHandler(function() hullChanged = hullChanged + 1 end,"
        " 'EVENT_HANGAR_ACTIVE_HULL_CHANGED')\n"
        "hangar.SwitchShipMasterHull(hulls[3])\n"
        "assert(hangar.GetActiveShipHull() == hulls[3], 'the hull did not change')\n"
        "hangar.SwitchShipMasterHull(hangar.GetAvailableSkins()[1])\n"
        "assert(hangar.GetActiveShipHull() == hulls[3], 'a skin was bolted on as a hull')\n"
        "assert(hullChanged == 1, 'the refusal announced a hull change')\n"
        // Building and repairing: a progress the NPC was asked about.
        "assert(hangar.GetBuildProgress().percent == 40, 'the build')\n"
        "assert(hangar.GetBuildProgress().timeLeft.d == 1, 'a day left')\n"
        "assert(hangar.GetRepairProgress().percent == 55, 'the repair')\n"
        "hangar.RepairReply(true, 2)\n"
        "assert(hangar.GetRepairProgress().percent == 75, 'two ticks of repair')\n"
        "hangar.RepairReply(true, 100)\n"
        "assert(hangar.GetRepairProgress().percent == 100, 'a repair past done')\n"
        "hangar.RepairReply(false, 0)\n"
        "assert(hangar.GetRepairProgress() == nil, 'refusing left the question open')\n"
        // The name generator repeats itself across a run, and never twice.
        "local firstName = userMods.FromWString(hangar.GetRandomName())\n"
        "assert(firstName:find('Касатка%-') == 1, 'the stem: ' .. firstName)\n"
        "assert(userMods.FromWString(hangar.GetRandomName()) ~= firstName, 'the same twice')\n"
        // Renaming takes ONE argument and answers whether it worked.
        "Global('renamed', nil)\n"
        "common.RegisterEventHandler(function(params) renamed = params end,"
        " 'EVENT_TRANSPORT_RENAME_REPLY_RESULT')\n"
        "hangar.Rename(userMods.ToWString('Гроза'))\n"
        "assert(renamed ~= nil and renamed.success == true, 'no reply came')\n"
        "assert(renamed.sysNameErrorKind == 'ENUM_InvalidNameKind_None', 'the reason')\n"
        "assert(userMods.FromWString(hangar.GetShipInfo(flying).name) == 'Гроза', 'renamed')\n"
        "hangar.Rename(userMods.ToWString(''))\n"
        "assert(renamed.success == false, 'an empty name was accepted')\n"
        "assert(renamed.sysNameErrorKind == 'ENUM_InvalidNameKind_InvalidLength', 'why')\n"
        // The spells the shipyard reports for its own acts.
        "assert(apitype(hangar.GetSummonShipSpellId()) == 'SpellId', 'summon')\n"
        "for _, id in ipairs({ hangar.GetUnsummonShipSpellId(), hangar.GetLendShipSpellId(),\n"
        "                      hangar.GetReturnLendedShipSpellId(), hangar.GetTakeAwaySpellId(),\n"
        "                      hangar.GetSwitchShipMasterHullSpellId(),\n"
        "                      hangar.GetSwitchShipSkinSpellId() }) do\n"
        "  assert(apitype(id) == 'SpellId', 'a shipyard spell is missing')\n"
        "end\n"
        // Lending: the loan lives on the ship, and its marker says so.
        "local ships = hangar.GetShips()\n"
        "assert(hangar.GetShipInfo(ships[2]).markers"
        "[ENUM_ShipInfoMarker_LentToBestFriend] == true, 'the scout is out on loan')\n"
        "assert(hangar.GetShipInfo(ships[1]).markers == nil, 'the flagship is home')\n"
        "assert(hangar.CanLendShip() == true, 'nothing may be lent')\n"
        "local friends = social.GetFriendList()\n"
        "hangar.LendShip(friends[1])\n"
        "assert(hangar.GetActiveShip() == nil, 'a lent ship stayed in the sky')\n"
        "assert(hangar.GetShipInfo(ships[1]).markers"
        "[ENUM_ShipInfoMarker_LentToBestFriend] == true, 'the loan was not marked')\n"
        "assert(hangar.CanLendShip() == false, 'a second ship may be lent')\n"
        "hangar.TakeAwayShip(ships[1])\n"
        "assert(hangar.GetShipInfo(ships[1]).markers == nil, 'the loan was not taken back')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The astral map. A sector is a RESOURCE, so the same sector reached two ways
// is one sector -- and the readers that take "ObjectId or AstralSectorId" must
// answer for both or one of their callers is wrong.
void TestEmuWorldQuests::theAstralIsAMapOfSectorsPointsAndWhatStandsInAHub() {
    const auto runtime = start(QStringLiteral(
        "local here = astral.GetCurrentSector()\n"
        "assert(here ~= nil, 'the ship is in no sector')\n"
        "local info = astral.GetSectorInfo(here)\n"
        "assert(userMods.FromWString(info.name) == 'Сектор Тэп-3', 'which sector')\n"
        "assert(info.techLevel == 1 and info.number == 3, 'the sector record')\n"
        "assert(info.quality == 2 and info.requiredUnlock == 2, 'quality and unlock')\n"
        "assert(info.description ~= nil, 'a ValuedText description')\n"
        "assert(info.addonId ~= nil, 'which region holds it')\n"
        "assert(info.astrolabeVisible == true and info.allowChoiceLoot == false, 'flags')\n"
        // The deprecated reader answers the same record WITHOUT quality, and
        // takes the resource rather than the object.
        "assert(astral.GetSectorInfoById(here).quality == nil, 'the old reader grew a field')\n"
        "assert(astral.GetSectorInfo(here).quality ~= nil, 'the new one lost one')\n"
        // Edges, and a walk back: the graph closes.
        "local edges = astral.GetSectorEdges(here)\n"
        "assert(#edges == 2, 'two neighbours')\n"
        "assert(astral.GetSectorEdges(edges[1])[1] == here, 'the way back')\n"
        "assert(edges[1] ~= here and edges[2] ~= here, 'a sector is its own neighbour')\n"
        // The regions.
        "local addons = astral.GetAddons()\n"
        "assert(#addons == 2, 'two regions')\n"
        "local ring = astral.GetAddonInfo(addons[1])\n"
        "assert(userMods.FromWString(ring.name) == 'Кольцо Тэп', 'which region')\n"
        "assert(ring.rect.x1 == -500 and ring.rect.y2 == 500, 'the rectangle')\n"
        "assert(ring.isSphere == false and astral.GetAddonInfo(addons[2]).isSphere == true,"
        " 'round or square')\n"
        "assert(ring.levelOffset == 0, 'the level offset')\n"
        "assert(#astral.GetAddonSectors(addons[1]) == 2, 'two sectors in the near ring')\n"
        "assert(#astral.GetAddonSectors(addons[2]) == 1, 'one in the far one')\n"
        // The points of interest, and the trade only one of them does.
        "local all = astral.GetAllPOIs()\n"
        "assert(#all == 3, 'three points')\n"
        "local mine = astral.GetSectorPOIs(here)\n"
        "assert(#mine == 1, 'one point in this sector')\n"
        "local dock = astral.GetPOIInfo(mine[1])\n"
        "assert(userMods.FromWString(dock.name) == 'Причал Тэп', 'which point')\n"
        "assert(dock.sectorId == here, 'the point lost its sector')\n"
        "assert(dock.visibleOnMap == true and dock.canJump == true, 'flags')\n"
        "assert(dock.texture ~= nil, 'an icon')\n"
        "assert(astral.GetPOIInfo(all[3]).name == nil, 'an unnamed point')\n"
        "local trade = astral.GetPOITradeInfo(mine[1])\n"
        "assert(trade.prodPrice == 42 and trade.maxRawStockpile == 500, 'the trade')\n"
        "assert(astral.GetPOITradeInfo(all[2]) == nil, 'a point that trades nothing')\n"
        "assert(astral.GetSectorDirectPOI(here) == mine[1], 'the direct jump target')\n"
        "assert(astral.GetSectorDirectPOI(edges[1]) == nil, 'a sector with no direct point')\n"
        // The quests attached to a sector: the book's own id when it holds one.
        "local quests = astral.GetSectorRelatedQuests(here)\n"
        "assert(#quests == 2, 'two quests about this sector')\n"
        "assert(avatar.GetQuestInfo(quests[1]) ~= nil, 'a quest the book holds')\n"
        // The astrolabe.
        "local astrolabe = astral.GetAstrolabeInfo()\n"
        "assert(apitype(astrolabe.jumpSpellId) == 'SpellId', 'the jump spell')\n"
        "assert(astrolabe.chargedJumpSpellId ~= nil, 'the charged one')\n"
        "local levels = astral.GetAstrolabeInfoEx()\n"
        "assert(#levels == 1, 'one tech level can be jumped to')\n"
        "assert(levels[1].techLevel == 1 and #levels[1].sectors == 2, 'two sectors on it')\n"
        "assert(astral.GetAstrolabeTarget() ~= nil, 'a jump is under way')\n"
        "local denied = astral.GetAstrolabeDeniedPlayers()\n"
        "assert(#denied.withoutCoins == 1 and #denied.withoutFairies == 2, 'who is stopping it')\n"
        "assert(astral.GetSectorAstrolabeInfo(here).isAvailable == true, 'may jump here')\n"
        "assert(astral.GetSectorAstrolabeInfo(here).unlockLevel == 2, 'what it takes')\n"
        // Jumping moves the ship, and only with a spell the astrolabe reported.
        "Global('jumped', 0)\n"
        "common.RegisterEventHandler(function() jumped = jumped + 1 end,"
        " 'EVENT_ASTRAL_SECTOR_CHANGED')\n"
        "astral.AstrolabeJump(all[3], astrolabe.jumpSpellId)\n"
        "assert(astral.GetCurrentSector() == here, 'jumped to a point that refuses jumps')\n"
        "astral.AstrolabeJump(all[2], hangar.GetSummonShipSpellId())\n"
        "assert(astral.GetCurrentSector() == here, 'jumped on a spell that is not the astrolabe')\n"
        "assert(jumped == 0, 'a refused jump announced an arrival')\n"
        "astral.AstrolabeJump(all[2], astrolabe.jumpSpellId)\n"
        "assert(astral.GetCurrentSector() == edges[1], 'the jump landed nowhere')\n"
        "assert(jumped == 1, 'the jump was silent')\n"
        "assert(astral.GetAstrolabeTarget() == nil, 'still accelerating after landing')\n"
        // The check answers with an event and never a return value.
        "Global('checked', nil)\n"
        "common.RegisterEventHandler(function(params) checked = params end,"
        " 'EVENT_ASTRAL_SECTOR_CHECK_JUMP_RESULT')\n"
        "assert(astral.CheckJump(all[3], false) == nil, 'the check answered on the stack')\n"
        "assert(checked ~= nil and checked.isSuccess == false, 'no answer came')\n"
        "assert(checked.id == all[3], 'the answer is about another point')\n"
        "assert(apitype(checked.sectorId) == 'AstralSectorId', 'the sector, as a resource')\n"
        // What stands in the hub.
        "local objects = astral.GetObjects()\n"
        "assert(#objects == 2, 'two objects')\n"
        "local hole = astral.GetObjectInfo(objects[1])\n"
        "assert(userMods.FromWString(hole.name) == 'Червоточина', 'which object')\n"
        "assert(hole.position.posX == 300, 'where it is')\n"
        "assert(hole.isEnabled == true and hole.collisionRadius == 40, 'state and size')\n"
        "assert(hole.sectorId ~= nil, 'a wormhole leads nowhere')\n"
        "assert(hole.image ~= nil and hole.collisionIcon ~= nil, 'two textures')\n"
        "local buoy = astral.GetObjectInfo(objects[2])\n"
        "assert(buoy.isEnabled == false, 'the buoy is lit')\n"
        "assert(buoy.collisionRadius == nil, 'a radius nobody gave')\n"
        "assert(buoy.sectorId == nil, 'the buoy is a wormhole')\n"
        // The creatures, through their own library.
        "local units = astral.GetUnits()\n"
        "assert(#units == 2, 'two mobs')\n"
        "assert(astralUnit.GetLevel(units[1]) == 42, 'the level')\n"
        "assert(astralUnit.HasAggro(units[1]) == true, 'the predator is calm')\n"
        "assert(astralUnit.HasAggro(units[2]) == false, 'the plankton is angry')\n"
        "assert(astralUnit.GetImage(units[1]) ~= nil, 'an icon')\n"
        "assert(astralUnit.GetImage(units[2]) == nil, 'an icon nobody gave')\n"
        // A mob id is not a sector id, and neither library answers the other's.
        "assert(astralUnit.GetLevel(here) == nil, 'a sector has a level')\n"
        "assert(astral.GetSectorInfo(units[1]) == nil, 'a mob is a sector')\n"
        // The visor, the hub and the island.
        "local scanned = astral.GetScannedObjects()\n"
        "assert(#scanned == 1 and scanned[1].type == 'ENUM_HubScanInfoObjectType_Ship', 'scan')\n"
        "assert(scanned[1].elapsedMs == 4200 and scanned[1].position.posY == 60, 'when, where')\n"
        "assert(astral.IsInHub() == false, 'in a sector, not a hub')\n"
        "assert(astral.GetHubCenter() == nil, 'a hub centre outside a hub')\n"
        "assert(astral.GetHubRadius() == 2500, 'the hub radius')\n"
        "assert(astral.GetIslandCollapseTime().remainingMs == 540000, 'the island clock')\n"
        "assert(astral.GetIslandDeathLimit().limit == 5, 'the death limit')\n"
        // The unlock is per player, and a stranger gets zero.
        "assert(astral.GetPlayerUnlockLevel() == 4, 'the avatar unlock')\n"
        "assert(astral.GetPlayerUnlockLevel(avatar.GetId()) == 4, 'the avatar by id')\n"
        "assert(astral.GetPlayerUnlockLevel(avatar.GetTarget()) == 0, 'a stranger unlock')\n"
        "assert(astral.IsSectorKnownForPlayer(avatar.GetId(), here) == true, 'known')\n"
        "assert(astral.IsSectorKnownForGroup(avatar.GetId(), edges[2]) == false, 'unknown')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// mission.* is the screen rather than the world: the 3D scenes, the mark under
// the cursor, the marker on the ground and the chat line. Nothing here is
// drawn, so what is kept is the state an addon reads back and the ranges it
// can get wrong.
void TestEmuWorldQuests::aWhisperTargetIsAPermanentIdNotALocalObject() {
    const auto runtime = start(QString());
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
    runtime->vm().declareGlobal("farPlayer", [](lua_State* L) { emu::pushUniqueIdValue(L, 4999999999); });
    constexpr std::string_view source = R"(
        mission.SetChatInputTarget(farPlayer)
        mission.SetChatInputTarget(avatar.GetId())
        mission.SetChatInputTarget('1')
        mission.SetChatInputTarget(1.5)
    )";
    QVERIFY(runtime->vm().run(std::span<const char>(source), "whisper"));
    QCOMPARE(emu::chatInputTarget(runtime->vm().state()), std::optional<std::int64_t>{4999999999});
}

void TestEmuWorldQuests::theMissionScreenRemembersScenesMarksAndTheChatLine() {
    // The chat half of this needs a real edit line to write into: the history
    // walkers do not ANSWER with a line, they put it back into the widget.
    auto line = std::make_unique<model::WidgetEditLine>();
    line->Name = "ChatLine";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = line.get(), .href = {}});
    const auto runtime = start(QStringLiteral(
        // A scene holds one KIND of figure at a time, and each setter replaces
        // whatever was in it.
        "mission.SetCharacterScene(0, mainForm, avatar.GetId())\n"
        "mission.RotateCharacterScene(0, 0.5)\n"
        "mission.RotateCharacterScene(0, 0.25)\n"
        "mission.SetCharacterSceneSmoothRotation(0, false)\n"
        "local worn = unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)\n"
        "local dress = {}\n"
        "local at = 0\n"
        "for _, id in pairs(worn) do dress[at] = id at = at + 1 end\n"
        "assert(at > 0, 'the avatar wears nothing')\n"
        "mission.DressCharacterScene(0, dress)\n"
        // Scene 1 takes a mount skin instead, and the two do not mix.
        // Both of these lists are indexed from ZERO, as the stable's are.
        "local skins = mount.GetMountSkins(mount.GetMounts()[0])\n"
        "mission.SetMountScene(1, mainForm, skins[0])\n"
        "assert(not pcall(mission.SetMountScene, 1, mainForm, avatar.GetId()),"
        " 'a creature was hung on the mount scene')\n"
        "assert(not pcall(mission.SetVisObjectScene, 1, mainForm, nil), 'nil is a vis object')\n"
        // The astral-echo mark: the shape is the numbers.
        "mission.SetAEMarkRadius(10.0)\n"
        "mission.SetAEMarkRange(30.0)\n"
        "mission.SetAEMarkMinRange(5.0)\n"
        "mission.SetAESectorProps(40.0, 1.5)\n"
        "mission.SetAESectorVisObj(1, nil, nil, 2)\n"
        "mission.ShowAEMark(true)\n"
        "mission.ShowAESector(false)\n"
        "assert(not pcall(mission.SetAEMarkDecal, nil), 'a decal of nothing')\n"
        "mission.SetAEMarkDecal(1)\n"
        // The marker on the ground, placed and then taken away.
        "mission.SetMarkerObject(1, { posX = 10.0, posY = 20.0, posZ = 30.0 })\n"
        // Leaving, and taking it back.
        "mission.Logout()\n"
        // What the shard says about the losing side.
        "assert(apitype(mission.GetUnstuckSpell()) == 'SpellId', 'the way out')\n"
        "assert(apitype(mission.GetWeakFactionId()) == 'FactionId', 'the weaker side')\n"
        "assert(mission.GetWeakFactionBonus().experienceFactor > 1, 'what it is paid')\n"
        "assert(mission.GetCameraDirection() > 0.7, 'the camera yaw')\n"
        // The chat line: a parse, a history and a completion list.
        "mission.SetChatInputText(userMods.ToWString('/party собираемся'), 0)\n"
        "local input = mission.GetChatInput()\n"
        "assert(input.hasPrefix == true, 'a slash command was not seen')\n"
        "assert(userMods.FromWString(input.cmdName) == 'party', 'which command')\n"
        "assert(userMods.FromWString(input.cmdArg) == 'собираемся', 'its argument')\n"
        "mission.SetChatInputArg(userMods.ToWString('идём'))\n"
        "assert(userMods.FromWString(mission.GetChatInput().cmdArg) == 'идём', 'the new arg')\n"
        "mission.SetChatInputTarget(avatar.GetUniqueId())\n"
        // The history is what the line WAS, walked with the two steppers.
        "local line = mainForm:GetChildChecked('ChatLine', false)\n"
        "line:SetText(userMods.ToWString('первая'))\n"
        "mission.SetChatInputData(line)\n"
        "line:SetText(userMods.ToWString('вторая'))\n"
        "mission.SetChatInputData(line)\n"
        "mission.SetChatInputPrevData(line)\n"
        "assert(userMods.FromWString(line:GetText()) == 'вторая', 'one step back')\n"
        "mission.SetChatInputPrevData(line)\n"
        "assert(userMods.FromWString(line:GetText()) == 'первая', 'two steps back')\n"
        "mission.SetChatInputPrevData(line)\n"
        "assert(userMods.FromWString(line:GetText()) == 'первая', 'walked off the far end')\n"
        "mission.SetChatInputNextData(line)\n"
        "assert(userMods.FromWString(line:GetText()) == 'вторая', 'one step forward')\n"
        // Completion is indexed from ZERO. Counted by hand and not with #: the
        // card's own example walks it with GetTableSize, which is a CoreScripts
        // helper and not something a bare run has.
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local all = mission.GetChatInputSimilarCommands(userMods.ToWString(''))\n"
        "assert(all[0] ~= nil, 'the completion list is indexed from 1')\n"
        "assert(countFromZero(all) == 4, 'four commands')\n"
        "assert(all[0].sysId == 'party', 'the first command')\n"
        "assert(userMods.FromWString(all[0].alias) == 'группа', 'its alias')\n"
        "local some = mission.GetChatInputSimilarCommands(userMods.ToWString('/ги'))\n"
        "assert(countFromZero(some) == 1 and some[0].sysId == 'guild', 'the slash was matched')\n"
        "assert(countFromZero(mission.GetChatInputSimilarCommands(userMods.ToWString('ще')))"
        " == 0, 'a stem nothing starts with')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->world() != nullptr);
    const emu::WorldHost& world = *runtime->world();
    const emu::WorldHost::CharacterScene* const first = world.characterScene(0);
    QVERIFY(first != nullptr);
    QVERIFY(std::holds_alternative<emu::SlotId>(first->figure));
    // The turns ADD UP: rotation is a delta in the docs, which is why putting
    // it back is a separate call.
    QCOMPARE(first->rotation, 0.75);
    QVERIFY(!first->smoothRotation);
    QVERIFY(!first->dressed.empty());
    const emu::WorldHost::CharacterScene* const second = world.characterScene(1);
    QVERIFY(second != nullptr);
    QVERIFY(std::holds_alternative<emu::MountSkinRef>(second->figure));
    const emu::WorldHost::AstralEchoMark& echo = world.astralEchoMark();
    QCOMPARE(echo.radius, 10.0);
    QCOMPARE(echo.range, 30.0);
    QCOMPARE(echo.minRange, 5.0);
    QCOMPARE(echo.sectorRange, 40.0);
    QCOMPARE(echo.sectorAngle, 1.5);
    QCOMPARE(echo.sectorVisObjects, 2); // two of the four corners were given one
    QVERIFY(echo.markShown);
    QVERIFY(!echo.sectorShown);
    QVERIFY(echo.hasDecal);
    QVERIFY(!echo.hasVisObject);
    QVERIFY(world.marker().has_value());
    QCOMPARE(world.marker()->posY, 20.0);
    QVERIFY(world.loggingOut());
    QVERIFY(!runtime->evaluate(
        QStringLiteral("mission.CancelLogout()\n"
                       "mission.SetCharacterScenePosition(0, {posX=1, posY=-2, posZ=3})\n"
                       "mission.SetCharacterSceneScaleFactor(0, 0.5)\n"
                       "mission.ResetCharacterSceneRotation(0)\n"
                       "mission.DressCharacterScene(0, nil)\n"
                       "mission.SetGuildBossScene(1, mainForm, 2, 1)\n"
                       "mission.SetMarkerObject(nil)\n"
                       "mission.ShowAEMark(false)\n"
                       "mission.ShowAESector(true)\n"
                       "assert(not pcall(mission.SetAEMarkVisObj, nil))\n"
                       "mission.SetAEMarkVisObj(1)")));
    QVERIFY(!world.loggingOut());
    QVERIFY(!world.marker());
    QVERIFY(echo.hasVisObject && !echo.markShown && echo.sectorShown);
    QCOMPARE(first->posX, 1.0);
    QCOMPARE(first->posY, -2.0);
    QCOMPARE(first->posZ, 3.0);
    QCOMPARE(first->scale, 0.5);
    QCOMPARE(first->rotation, 0.0);
    QVERIFY(first->dressed.empty());
    const auto* boss = std::get_if<emu::WorldHost::GuildBossFigure>(&second->figure);
    QVERIFY(boss && boss->variation == 2 && boss->state == 1);
    QVERIFY(!runtime->evaluate(QStringLiteral("mission.ClearCharacterScene(0)\n"
                                              "mission.SetVisObjectScene(1, mainForm, 1)")));
    QVERIFY(std::holds_alternative<emu::WorldHost::EmptyScene>(first->figure));
    QVERIFY(std::holds_alternative<emu::WorldHost::VisObjectFigure>(second->figure));
}

// What a ship's devices do, and what its navigator is looking at.
//
// The navigator holds TWO facts and the docs keep them apart: what it is
// WATCHING and what its camera is ZOOMED on -- "влияет только на камеру, не
// затрагивая цель". Everything else here is a device answering about itself.
void TestEmuWorldQuests::whatAShipsDevicesDoAndWhatItsNavigatorWatches() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local flying = hangar.GetActiveShip()\n"
        "assert(flying ~= nil, 'nothing is in the sky')\n"
        "local devices = transport.GetDevices(flying)\n"
        "local cannon, navigator, plate = devices[1], devices[2], devices[3]\n"
        // What a device can be told to do. The active one is marked, and a free
        // action carries no price at all.
        "assert(device.GetUsableDeviceInfo(cannon).actionsCount == 2, 'the gun has two')\n"
        "local actions = device.GetUsableDeviceActionsInfo(cannon)\n"
        "assert(countFromZero(actions) == 2, 'and both are listed')\n"
        "assert(userMods.FromWString(actions[0].name) == 'Залп', 'the first of them')\n"
        "assert(actions[0].active == true and actions[1].active == false, 'which is running')\n"
        "assert(actions[0].cost == 15 and actions[1].cost == nil, 'a free action has no price')\n"
        "assert(actions[0].isPointed == true and actions[0].range == 80, 'and needs a point')\n"
        "assert(actions[1].isPointed == false and actions[1].radius == nil,"
        " 'the fields belong to the flag')\n"
        "assert(actions[1].enabled == false, 'reloading is not available now')\n"
        "assert(device.GetUsableDeviceActionInfo(cannon, 1) ~= nil, 'one action by index')\n"
        "assert(device.GetUsableDeviceActionInfo(cannon, 2) == nil, 'and only in range')\n"
        "assert(device.GetUsableDeviceActionsInfo(plate) == nil, 'armour does nothing')\n"
        // Who is at it, and what that makes possible.
        "assert(device.IsInUse(navigator) == true, 'the avatar is at the navigator')\n"
        "assert(device.IsInUse(cannon) == false, 'and nobody is at the gun')\n"
        "assert(device.CanUse(cannon) == true, 'so the gun is free')\n"
        "assert(device.CanUse(navigator) == true, 'and the avatar may go on using its own')\n"
        "assert(device.CanUse(plate) == false, 'armour has no trigger')\n"
        // What the gun is shooting at, what is bolted into it, and the shield.
        "assert(device.GetCannonTarget(cannon) ~= nil, 'a shot is in the air')\n"
        "assert(device.GetCannonTarget(navigator) == nil, 'a navigator shoots nothing')\n"
        "assert(apitype(device.GetItemInstalled(cannon)) == 'number', 'the loaded item')\n"
        "assert(device.GetItemInstalled(navigator) == nil, 'and nothing in the navigator')\n"
        "assert(device.IsShieldRegenInProgress(plate) == true, 'the plate is coming back')\n"
        "assert(device.IsShieldRegenInProgress(cannon) == false, 'a gun does not regenerate')\n"
        // What a quest wants done at one -- the third reader of the same field
        // family, after itemLib and unit.
        "assert(device.HasRelatedQuestObjectives(navigator) == true, 'a quest wants it')\n"
        "local wanted = device.GetRelatedQuestObjectives(navigator)\n"
        "assert(wanted[0] == nil and wanted[1] ~= nil, 'the list starts at one')\n"
        "assert(avatar.GetQuestObjectiveInfo(wanted[1]) ~= nil, 'which reads back')\n"
        "assert(device.HasRelatedQuestObjectives(cannon) == false, 'nothing wants the gun')\n"
        // The navigator: two marks, and they move apart.
        "local other = hangar.GetShips()[2]\n"
        "assert(device.NavigatorGetTarget() == other, 'the ship it watches')\n"
        "assert(device.NavigatorGetZoomedObject() == other, 'and the one it is zoomed on')\n"
        "assert(countFromZero(device.GetNavigatorTargetChests()) == 0, 'chests count from ONE')\n"
        "assert(#device.GetNavigatorTargetChests() == 2, 'two chests in its hold')\n"
        "assert(device.HasNavigatorFollowedMarker() == false, 'nobody is chasing us')\n"
        "device.NavigatorZoom(nil)\n"
        "assert(device.NavigatorGetZoomedObject() == nil, 'the camera pulled back')\n"
        "assert(device.NavigatorGetTarget() == other, 'and the target stayed put')\n"
        "device.NavigatorSetTarget(nil)\n"
        "assert(device.NavigatorGetTarget() == nil, 'and now it watches nothing')\n"
        "assert(device.GetNavigatorTargetChests() == nil, 'so it sees no hold either')\n"
        // The transport itself.
        "assert(transport.CanDrawInterface(flying) == true, 'it has a rudder and an engine')\n"
        "assert(transport.CanDrawInterface(other) == false, 'and the other is a hulk')\n"
        "assert(transport.GetAcceleratorNominalMass(flying) == 120, 'what the engine hauls')\n"
        "assert(transport.GetAcceleratorNominalMass(other) == nil, 'a ship with no engine')\n"
        "assert(transport.GetInsight(flying) == 240, 'the emanation aboard')\n"
        "assert(transport.GetInsight(other) == 0, 'and none on a ship it is not crewing')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// A quest can be in three lists BESIDE the book -- one an NPC is offering, one
// an NPC will take back, one the avatar finished long ago -- and it can be in
// the book and returnable at once, which is why they are flags and not a state.
void TestEmuWorldQuests::aQuestCanBeInThreeListsBesideTheBookAndNoneOfThemIsTheBook() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // Nobody is being talked to, so nothing is on offer.
        "assert(#avatar.GetAvailableQuests() == 1, 'the offered list')\n"
        "assert(#avatar.GetReturnableQuests() == 1, 'the returnable list')\n"
        "assert(#avatar.GetQuestHistory() == 1, 'the history')\n"
        "local offered = avatar.GetAvailableQuests()[1]\n"
        "local returnable = avatar.GetReturnableQuests()[1]\n"
        "assert(offered ~= nil, 'nothing is on offer')\n"
        // A quest's name is a ValuedText and not a WString, which is why it is
        // read through the text and not through userMods.
        "assert(userMods.FromWString(avatar.GetQuestInfo(offered).name:ToWString()) =="
        " 'Ещё не выдан', 'which quest is offered')\n"
        // "Вызывать можно только после RequestInteractions": until then, no.
        "Global('bookChanged', 0)\n"
        "common.RegisterEventHandler(function() bookChanged = bookChanged + 1 end,"
        " 'EVENT_QUEST_BOOK_CHANGED')\n"
        "avatar.AcceptQuest(offered)\n"
        "assert(bookChanged == 0, 'a quest was taken with nobody to take it from')\n"
        "local list = avatar.GetUnitList()\n"
        "local vendor = nil\n"
        "for _, id in pairs(list) do\n"
        "  if userMods.FromWString(object.GetName(id)) == 'Торговец Ждан' then vendor = id end\n"
        "end\n"
        "avatar.StartInteract(vendor)\n"
        "avatar.RequestInteractions()\n"
        "avatar.AcceptQuest(offered)\n"
        "assert(bookChanged == 1, 'taking it was silent')\n"
        "assert(#avatar.GetAvailableQuests() == 0, 'it is still on offer')\n"
        "avatar.AcceptQuest(offered)\n"
        "assert(bookChanged == 1, 'it was taken twice')\n"
        // Handing one back moves it into the history.
        "avatar.SetCurrentQuest(returnable)\n"
        "Global('cleared', 0)\n"
        "common.RegisterEventHandler(function(p) assert(p.questId == nil); cleared = cleared + 1 end,"
        " 'EVENT_CURRENT_QUEST_CHANGED')\n"
        "avatar.ReturnQuest(returnable, nil)\n"
        "assert(cleared == 1 and not avatar.GetCurrentQuest(), 'return did not clear current')\n"
        "assert(bookChanged == 2, 'handing it back was silent')\n"
        "assert(#avatar.GetQuestHistory() == 2, 'it did not reach the history')\n"
        "assert(#avatar.GetReturnableQuests() == 0, 'it can still be handed back')\n"
        // An item hands out quests too, and only its own.
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "local potion = nil\n"
        "for _, id in pairs(bag) do\n"
        "  if userMods.FromWString(itemLib.GetName(id)) == 'Большое зелье лечения' then\n"
        "    potion = id break\n"
        "  end\n"
        "end\n"
        "assert(#avatar.GetAvailableItemQuests(potion) == 1, 'the scroll quest')\n"
        "assert(#avatar.GetAvailableItemQuests(nil) == 0, 'a quest from no item')\n"
        "Global('itemQuests', 0)\n"
        "common.RegisterEventHandler(function() itemQuests = itemQuests + 1 end,"
        " 'EVENT_ITEM_QUESTS_RECEIVED')\n"
        "avatar.RequestQuestsForItem(potion)\n"
        "assert(itemQuests == 1, 'the request was silent')\n"
        // Sharing: only a shareable quest, and an invitation answered once.
        "local invitations = avatar.GetQuestShareInvitations()\n"
        "assert(#invitations == 1, 'one invitation')\n"
        "assert(userMods.FromWString(invitations[1].sharerName) == 'Лекарь', 'who shared it')\n"
        "assert(invitations[1].questId ~= nil and invitations[1].shareId ~= nil, 'both ids')\n"
        "Global('shares', 0)\n"
        "common.RegisterEventHandler(function() shares = shares + 1 end,"
        " 'EVENT_QUEST_SHARE_INVITATION_REMOVED')\n"
        "avatar.DeclineShareQuest(invitations[1].shareId)\n"
        "assert(#avatar.GetQuestShareInvitations() == 0, 'the invitation stayed')\n"
        "avatar.DeclineShareQuest(invitations[1].shareId)\n"
        "assert(shares == 1, 'it was answered twice')\n"
        "Global('offeredShare', 0)\n"
        "common.RegisterEventHandler(function() offeredShare = offeredShare + 1 end,"
        " 'EVENT_QUEST_SHARE_INVITATION_ADDED')\n"
        "avatar.ShareQuest(returnable)\n"
        "assert(offeredShare == 0, 'an unshareable quest was shared')\n"
        // Finding the next one answers on the stack AND through an event.
        "Global('found', 0)\n"
        "common.RegisterEventHandler(function() found = found + 1 end,"
        " 'EVENT_QUEST_FIND_NEXT_RESULT')\n"
        "assert(avatar.FindNextQuest(QUEST_FIND_NEXT_QUEST_MODE_ZONE) == true, 'the ask')\n"
        "assert(found == 1, 'the answer never came')\n"
        // The world secrets.
        "local secrets = avatar.GetSecrets()\n"
        "assert(secrets[0] == nil and #secrets == 1, 'one secret')\n"
        "local secret = avatar.GetSecretInfo(secrets[1])\n"
        "assert(secret.level == 40 and secret.finished == false, 'the book')\n"
        "assert(secret.questId ~= nil and secret.image ~= nil, 'its quest and its picture')\n"
        // `closed` is DERIVED: one line is still open, so the book is not.
        "assert(secret.closed == false, 'a book with an open line called itself closed')\n"
        "local parts = avatar.GetSecretComponents(secrets[1])\n"
        "assert(parts[0] == nil and #parts == 3, 'three lines')\n"
        "assert(parts[1].opened == true and parts[1].closed == true, 'the first is done')\n"
        "assert(parts[1].text ~= nil and parts[1].index == 0, 'its text and its number')\n"
        "assert(parts[3].opened == false and parts[3].text == nil, 'a line nobody opened')\n"
        "assert(parts[3].level == 50, 'when it opens')\n"
        "assert(avatar.FindCurrentSecretComponentQuest(secrets[1], 0) ~= nil, 'where it is')\n"
        "assert(avatar.FindCurrentSecretComponentQuest(secrets[1], 2) == nil, 'nowhere yet')\n"
        "assert(avatar.FindCurrentSecretComponentQuest(secrets[1], 9) == nil, 'no such line')\n"
        "avatar.FindNextSecretComponentQuest(secrets[1], 1)\n"
        "assert(found == 2, 'the secret request never answered')\n"
        // The picture and the auto-navigation flag. Read through the id caught
        // at the start: handing a quest back takes it OUT of the book, so an
        // index into the book means something else by now.
        "assert(avatar.GetQuestImage(returnable) ~= nil, 'the quest picture')\n"
        "assert(avatar.IsQuestAutoNavigationAllowed(returnable) == true, 'walk me there')\n"
        "assert(avatar.IsQuestAutoNavigationAllowed(avatar.GetQuestBook()[1]) == false,"
        " 'this one walks nowhere')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The last three catalogues: the achievement tree, the tutorial book's prose,
// and what the bulletin board will let a character do.
void TestEmuWorldQuests::theAchievementTreeTheTutorialBookAndTheBoardsRules() {
    const auto runtime = start(QStringLiteral(
        "Global('found', nil)\n"
        "common.RegisterEventHandler(function(p) found = p end, 'EVENT_MEDALS_SEARCH_RESULTS')\n"
        "Global('inspected', nil)\n"
        "common.RegisterEventHandler(function(p) inspected = p end,"
        " 'EVENT_INSPECT_AVATAR_MEDALS_RESULT')\n"
        "Global('searched', nil)\n"
        "common.RegisterEventHandler(function(p) searched = p end,"
        " 'EVENT_TUTORIAL_SEARCH_RESULT')\n"
        "Global('boardChanged', 0)\n"
        "common.RegisterEventHandler(function() boardChanged = boardChanged + 1 end,"
        " 'EVENT_BULLETIN_BOARD_CHANGED')\n"
        // The achievement tree: two levels, both by name, both built out of
        // what the medals say they belong to.
        "local cats = medalsLib.GetCategories()\n"
        "assert(userMods.FromWString(cats[0].name) == 'Сражения', 'the first category')\n"
        "assert(cats[1] ~= nil and cats[2] == nil, 'two categories, from zero')\n"
        "local sub = cats[0].subCategories[0]\n"
        "assert(userMods.FromWString(sub.name) == 'Дуэли', 'the subcategory')\n"
        // The card documents only `name` on a subcategory -- but its own example
        // reads subCategories[0].medals[0], so the medals are there too.
        "assert(sub.medals[0] == medalsLib.GetMedals()[0], 'the medal filed under it')\n"
        "local ranks = medalsLib.GetMedalRanks(sub.medals[0])\n"
        "assert(ranks[1] ~= nil and ranks[3] == nil, 'two ranks, from ONE')\n"
        "assert(ranks[1].completeProgress == 1 and ranks[2].completeProgress == 10, 'progress')\n"
        "assert(ranks[1].score == 10, 'the score')\n"
        "assert(userMods.FromWString(ranks[1].reward.description) == 'Титул «Задира»', 'reward')\n"
        // A rank that gives nothing still has the record: the card makes
        // `reward` unconditional.
        "assert(ranks[2].reward ~= nil, 'a rank with no reward lost its record')\n"
        "assert(ranks[1].image ~= nil, 'the rank picture')\n"
        "assert(medalsLib.GetMedalRanks(avatar.GetId()) == nil, 'a creature has no ranks')\n"
        // The two request-and-answer calls: a run answers at once, because
        // there is no server to wait for.
        "medalsLib.SearchMedals(userMods.ToWString('кров'))\n"
        "assert(found ~= nil, 'the search never answered')\n"
        // "поля: table of MedalRankId" and no field name -- the params ARE the
        // list, and it starts at one.
        "assert(apitype(found[1]) == 'MedalRankId', 'the search answered something else')\n"
        "assert(found[3] == nil, 'both ranks of one medal matched, and no more')\n"
        // "Слова длина которых менее трех символов не учитываются": a two-letter
        // word narrows nothing, so everything matches.
        "medalsLib.SearchMedals(userMods.ToWString('на'))\n"
        "assert(found[3] ~= nil, 'a short word was used to filter')\n"
        "medalsLib.SearchMedals(userMods.ToWString('кров'), 1)\n"
        "assert(found[1] ~= nil and found[2] == nil, 'the limit')\n"
        "medalsLib.InspectAvatarMedals(avatar.GetId())\n"
        "assert(inspected.unitId == avatar.GetId(), 'who was inspected')\n"
        "assert(next(inspected.medals) == nil, 'a fixture holds one medal case')\n"
        // The tutorial book. Three values and not a table, exactly as the seven
        // of GetTutorialInfo are.
        "local basics = tutorialLib.GetCategories()[1]\n"
        "local name, sysName, hidden = tutorialLib.GetCategoryInfo(basics)\n"
        "assert(userMods.FromWString(name) == 'Основы', 'the category name')\n"
        "assert(sysName == 'TutCat_Basics' and hidden == false, 'and its sysName')\n"
        "local tut = tutorialLib.GetTutorialBySysName('Tut_Movement')\n"
        "local tName, text, short, link, image, bind, popUps ="
        " tutorialLib.GetTutorialContent(tut)\n"
        "assert(userMods.FromWString(tName) == 'Как ходить', 'the tutorial name')\n"
        // "text: ValuedText or nil" -- the substitutable kind, not a WString.
        "assert(apitype(text) == 'ValuedText', 'the prose is not a ValuedText')\n"
        "assert(apitype(short) == 'ValuedText' and apitype(link) == 'ValuedText', 'the rest')\n"
        "assert(image == nil, 'an illustration nothing can draw')\n"
        "assert(bind.section == 'Движение' and bind.name == 'MoveForward', 'the bind')\n"
        "assert(popUps[1].target == 'wtMoveHint' and popUps[3] == nil, 'two popups, from 1')\n"
        // A tutorial the fixture wrote no prose for answers a name and six nils.
        "local bare = tutorialLib.GetTutorialBySysName('Tut_Bags')\n"
        "local bareName, bareText, _, _, _, bareBind = tutorialLib.GetTutorialContent(bare)\n"
        "assert(bareName ~= nil and bareText == nil and bareBind == nil, 'a bare tutorial')\n"
        "tutorialLib.SearchTutorial(userMods.ToWString('Сумки'))\n"
        "assert(userMods.FromWString(searched.request) == 'Сумки', 'the request came back')\n"
        "assert(apitype(searched.tutorials[1]) == 'TutorialId', 'what was found')\n"
        "assert(searched.tutorials[2] == nil, 'one match')\n"
        "assert(apitype(searched.categories[1]) == 'TutorialCategoryId', 'its category')\n"
        "assert(searched.id == searched.tutorials[1], 'the one the client scrolls to')\n"
        // The board. The first read of a section asks and answers nothing.
        "local sections = bulletinBoard.GetSectionInfos()\n"
        "local group = sections[0].postTypeId\n"
        "assert(bulletinBoard.ReadSection(group) == nil, 'the first read answered')\n"
        "assert(boardChanged == 1, 'the first read did not ask')\n"
        "local posts = bulletinBoard.ReadSection(group)\n"
        "assert(boardChanged == 1, 'the second read asked again')\n"
        "assert(posts[0] ~= nil and posts[1] == nil, 'one post in that section, from zero')\n"
        "assert(userMods.FromWString(bulletinBoard.GetPost(posts[0]).name) == 'Милана', 'whose')\n"
        "assert(bulletinBoard.ReadSection(avatar.GetId()) == nil, 'a section that is not one')\n"
        "local price = bulletinBoard.GetPostPriceInfo()\n"
        "assert(apitype(price.currencyId) == 'CurrencyId' and price.currencyValue == 500, 'price')\n"
        "assert(bulletinBoard.IsOperationInProgress() == false, 'nothing is being posted')\n"
        // Nobody in the fixture posts as the avatar, so the limit is not
        // reached and the record says exactly that -- all four fields, always.
        "local can = bulletinBoard.CanAddText(group)\n"
        "assert(can.isCanAdd == true and can.isMsgLimitReached == false, 'the avatar may post')\n"
        "assert(can.sysCause == 'ENUM_ActionFailCause_NoFail', 'and nothing is stopping it')\n"
        "assert(can.isInNotPredicate == false, 'the predicate flag')\n"
        "assert(bulletinBoard.CanAddText(avatar.GetId()).isCanAdd == false, 'a bad section')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

} // namespace

QTEST_MAIN(TestEmuWorldQuests)
#include "test_emu_world_quests.moc"
