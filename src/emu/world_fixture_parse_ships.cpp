// The ship-domain parsers of WorldFixture::fromJson: ships and the astral
// hangar, battle objectives and the match-making queues.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>

#include "emu/world_astral.h"
#include "emu/world_battle.h"
#include "emu/world_fixture_parse.h"
#include "emu/world_items.h"
#include "emu/world_queue.h"
#include "emu/world_rules.h"
#include "emu/world_ships.h"

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {

namespace {

// One item as a fixture writes it. Enum members are NAMED, never numbered: the
// numbers are the emulator's own, and a fixture spelling one out would be
// writing down something it has no way to check.
// The item-kind flags, read by name from a "kinds" object. By NAME rather than
// as a positional list for the same reason every enum here is read by name: a
// fixture that spelled out an order would be writing down something it has no
// way to check, and the order is ours.
[[nodiscard]] FixtureShipDevice shipDeviceFrom(const QJsonObject& object) {
    FixtureShipDevice device;
    device.maxHealth = std::max(1, intOr(object, "maxHealth"_L1, device.maxHealth));
    device.health = std::clamp(intOr(object, "health"_L1, device.maxHealth), 0, device.maxHealth);
    device.name = stringOr(object, "name"_L1, device.name);
    device.description = stringOr(object, "description"_L1, device.description);
    device.mass = doubleOr(object, "mass"_L1, device.mass);
    device.count = std::max(1, intOr(object, "count"_L1, device.count));
    device.slot = std::max(0, intOr(object, "slot"_L1, device.slot));
    // By name and checked against the family, so a typo answers with the
    // documented default rather than reaching lua_getglobal with a name that
    // nothing declared -- which is how a wall number gets into a widget name.
    if (const QString side = stringOr(object, "side"_L1, QString());
        memberFromName<ShipSide>(kShipSideNames, side).has_value())
        device.side = side;
    device.sysSlotType = stringOr(object, "sysSlotType"_L1, device.sysSlotType);
    device.cooldownMs = int64Or(object, "cooldownMs"_L1, device.cooldownMs);
    device.offline = boolOr(object, "offline"_L1, device.offline);
    device.quality = intOr(object, "quality"_L1, device.quality);
    device.techLevel = intOr(object, "techLevel"_L1, device.techLevel);
    device.category = stringOr(object, "category"_L1, device.category);
    device.sysCategoryName = stringOr(object, "sysCategoryName"_L1, device.sysCategoryName);
    device.sysDebugName = stringOr(object, "sysDebugName"_L1, device.sysDebugName);
    device.imageSysName = stringOr(object, "image"_L1, device.imageSysName);
    // No usable type means passive armour rather than something with a trigger,
    // which is what device.IsUsable answers.
    if (const auto usable = memberFromName<UsableDevice>(
            kUsableDeviceNames, stringOr(object, "usable"_L1, QString())))
        device.usable = usable;
    for (const QJsonValue value : object.value("actions"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureDeviceAction action;
        action.name = stringOr(fields, "name"_L1, action.name);
        if (action.name.isEmpty())
            continue;
        action.description = stringOr(fields, "description"_L1, action.description);
        action.imageSysName = stringOr(fields, "image"_L1, action.imageSysName);
        action.enabled = boolOr(fields, "enabled"_L1, action.enabled);
        action.cost = std::max(0, intOr(fields, "cost"_L1, action.cost));
        action.pointed = boolOr(fields, "pointed"_L1, action.pointed);
        action.radius = doubleOr(fields, "radius"_L1, action.radius);
        action.range = doubleOr(fields, "range"_L1, action.range);
        action.minRange = doubleOr(fields, "minRange"_L1, action.minRange);
        device.actions.push_back(std::move(action));
    }
    if (object.contains("activeAction"_L1)) {
        const int at = intOr(object, "activeAction"_L1, -1);
        if (at >= 0 && std::cmp_less(at, device.actions.size()))
            device.activeAction = static_cast<std::size_t>(at);
    }
    device.usedBy = stringOr(object, "usedBy"_L1, device.usedBy);
    device.cannonTarget = stringOr(object, "cannonTarget"_L1, device.cannonTarget);
    device.installedItem = stringOr(object, "installedItem"_L1, device.installedItem);
    device.shieldRegenerating =
        boolOr(object, "shieldRegenerating"_L1, device.shieldRegenerating);
    return device;
}

[[nodiscard]] FixtureShip shipFrom(const QJsonObject& object) {
    FixtureShip ship;
    ship.name = stringOr(object, "name"_L1, ship.name);
    ship.hullName = stringOr(object, "hullName"_L1, ship.hullName);
    ship.hullDescription = stringOr(object, "hullDescription"_L1, ship.hullDescription);
    ship.skinName = stringOr(object, "skinName"_L1, ship.skinName);
    ship.techLevel = intOr(object, "techLevel"_L1, ship.techLevel);
    ship.quality = intOr(object, "quality"_L1, ship.quality);
    ship.gearScore = intOr(object, "gearScore"_L1, ship.gearScore);
    ship.enhanced = boolOr(object, "enhanced"_L1, ship.enhanced);
    ship.active = boolOr(object, "active"_L1, ship.active);
    ship.energy = intOr(object, "energy"_L1, ship.energy);
    ship.energyLimit = std::max(1, intOr(object, "energyLimit"_L1, ship.energyLimit));
    ship.energyChangeRate = doubleOr(object, "energyChangeRate"_L1, ship.energyChangeRate);
    ship.health = intOr(object, "health"_L1, ship.health);
    ship.healthMaximum = intOr(object, "healthMaximum"_L1, ship.healthMaximum);
    ship.shieldStrength = intOr(object, "shieldStrength"_L1, ship.shieldStrength);
    ship.mass = doubleOr(object, "mass"_L1, ship.mass);
    ship.horizontalSpeed = doubleOr(object, "horizontalSpeed"_L1, ship.horizontalSpeed);
    ship.verticalSpeed = doubleOr(object, "verticalSpeed"_L1, ship.verticalSpeed);
    ship.angularSpeed = doubleOr(object, "angularSpeed"_L1, ship.angularSpeed);
    ship.posX = doubleOr(object, "posX"_L1, ship.posX);
    ship.posY = doubleOr(object, "posY"_L1, ship.posY);
    ship.posZ = doubleOr(object, "posZ"_L1, ship.posZ);
    ship.direction = doubleOr(object, "direction"_L1, ship.direction);
    ship.hullSysName = stringOr(object, "hull"_L1, ship.hullSysName);
    ship.skinSysName = stringOr(object, "skin"_L1, ship.skinSysName);
    ship.cannonVisualType = stringOr(object, "cannonVisualType"_L1, ship.cannonVisualType);
    ship.summoned = boolOr(object, "summoned"_L1, ship.active);
    ship.borrowed = boolOr(object, "borrowed"_L1, ship.borrowed);
    ship.lent = boolOr(object, "lent"_L1, ship.lent);
    for (const QJsonValue device : object.value("devices"_L1).toArray())
        if (device.isObject())
            ship.devices.push_back(shipDeviceFrom(device.toObject()));
    return ship;
}

} // namespace

// The powered-weapon container: its event, the fake items that may land in it,
// what is worn out of it, and what stands in for a power item per item class.
[[nodiscard]] FixturePoweredWeapons poweredWeaponsFrom(const QJsonObject& object) {
    FixturePoweredWeapons powered;
    powered.event = stringOr(object, "event"_L1, powered.event);
    for (const QJsonValue value : object.value("items"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        const QString item = stringOr(fields, "item"_L1, QString());
        if (item.isEmpty())
            continue;
        powered.items.push_back(FixturePoweredWeapon{
            .item = item, .inactiveItem = stringOr(fields, "inactive"_L1, QString())});
    }
    powered.equipped = namesFrom(object.value("equipped"_L1).toArray());
    for (const QJsonValue value : object.value("replacements"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        powered.replacements.push_back(FixturePoweredReplacement{
            .powerItem = stringOr(fields, "powerItem"_L1, QString()),
            .itemClass = stringOr(fields, "itemClass"_L1, QString()),
            .replacement = stringOr(fields, "replacement"_L1, QString())});
    }
    return powered;
}

namespace {

// The astral map: the sectors, the points on them, the regions they sit in and
// whatever is standing in the hub the ship is parked in.
//
// Sectors are named by RESOURCE NAME rather than by place in the list, and
// everything that points at one (an edge, a point of interest, a wormhole, the
// astrolabe's target) does so by that name -- because a fixture writes the map
// in reading order and an edge regularly points at a sector written later.
void astralFrom(const QJsonObject& object, FixtureAstral& astral) {
    astral.inSector = boolOr(object, "inSector"_L1, astral.inSector);
    astral.sector = stringOr(object, "sector"_L1, astral.sector);
    astral.inHub = boolOr(object, "inHub"_L1, astral.inHub);
    astral.hubRadius = doubleOr(object, "hubRadius"_L1, astral.hubRadius);
    astral.hubX = doubleOr(object, "hubX"_L1, astral.hubX);
    astral.hubY = doubleOr(object, "hubY"_L1, astral.hubY);
    astral.hubZ = doubleOr(object, "hubZ"_L1, astral.hubZ);
    astral.playerUnlockLevel = intOr(object, "playerUnlockLevel"_L1, astral.playerUnlockLevel);
    for (const QJsonValue value : object.value("addons"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        astral.addons.push_back(
            FixtureAstralAddon{.name = stringOr(fields, "name"_L1, QString()),
                               .description = stringOr(fields, "description"_L1, QString()),
                               .x1 = doubleOr(fields, "x1"_L1, 0.0),
                               .y1 = doubleOr(fields, "y1"_L1, 0.0),
                               .x2 = doubleOr(fields, "x2"_L1, 0.0),
                               .y2 = doubleOr(fields, "y2"_L1, 0.0),
                               .levelOffset = intOr(fields, "levelOffset"_L1, 0),
                               .isSphere = boolOr(fields, "isSphere"_L1, false)});
    }
    for (const QJsonValue value : object.value("sectors"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAstralSector sector;
        sector.sysName = stringOr(fields, "sysName"_L1, sector.sysName);
        if (sector.sysName.isEmpty())
            continue; // a sector with no resource name has no identity
        sector.name = stringOr(fields, "name"_L1, sector.name);
        sector.description = stringOr(fields, "description"_L1, sector.description);
        sector.techLevel = intOr(fields, "techLevel"_L1, sector.techLevel);
        sector.quality = intOr(fields, "quality"_L1, sector.quality);
        sector.requiredUnlock = intOr(fields, "requiredUnlock"_L1, sector.requiredUnlock);
        sector.ticketsCount = intOr(fields, "ticketsCount"_L1, sector.ticketsCount);
        sector.maxServerProgress =
            intOr(fields, "maxServerProgress"_L1, sector.maxServerProgress);
        sector.number = intOr(fields, "number"_L1, sector.number);
        sector.x = doubleOr(fields, "x"_L1, sector.x);
        sector.y = doubleOr(fields, "y"_L1, sector.y);
        sector.astrolabeVisible = boolOr(fields, "astrolabeVisible"_L1, sector.astrolabeVisible);
        sector.mapVisible = boolOr(fields, "mapVisible"_L1, sector.mapVisible);
        sector.allowChoiceLoot = boolOr(fields, "allowChoiceLoot"_L1, sector.allowChoiceLoot);
        sector.unlockLevel = intOr(fields, "unlockLevel"_L1, sector.unlockLevel);
        sector.jumpAvailable = boolOr(fields, "jumpAvailable"_L1, sector.jumpAvailable);
        sector.directPoi = stringOr(fields, "directPoi"_L1, sector.directPoi);
        sector.edges = namesFrom(fields.value("edges"_L1).toArray());
        sector.relatedQuests = namesFrom(fields.value("quests"_L1).toArray());
        if (const int addon = fields.value("addon"_L1).toInt(-1);
            addon >= 0 && static_cast<std::size_t>(addon) < astral.addons.size())
            sector.addon = static_cast<std::size_t>(addon);
        astral.sectors.push_back(std::move(sector));
    }
    for (const QJsonValue value : object.value("pois"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAstralPoi poi;
        poi.sysName = stringOr(fields, "sysName"_L1, poi.sysName);
        if (poi.sysName.isEmpty())
            continue;
        poi.sector = stringOr(fields, "sector"_L1, poi.sector);
        poi.name = stringOr(fields, "name"_L1, poi.name);
        poi.description = stringOr(fields, "description"_L1, poi.description);
        poi.visibleOnMap = boolOr(fields, "visibleOnMap"_L1, poi.visibleOnMap);
        poi.canJump = boolOr(fields, "canJump"_L1, poi.canJump);
        poi.imageSysName = stringOr(fields, "image"_L1, poi.imageSysName);
        const QJsonObject trade = fields.value("trade"_L1).toObject();
        if (!trade.isEmpty()) {
            poi.trades = true;
            poi.prodPrice = intOr(trade, "prodPrice"_L1, poi.prodPrice);
            poi.rawPrice = intOr(trade, "rawPrice"_L1, poi.rawPrice);
            poi.prodStockpile = intOr(trade, "prodStockpile"_L1, poi.prodStockpile);
            poi.rawStockpile = intOr(trade, "rawStockpile"_L1, poi.rawStockpile);
            poi.maxProdStockpile = intOr(trade, "maxProdStockpile"_L1, poi.maxProdStockpile);
            poi.maxRawStockpile = intOr(trade, "maxRawStockpile"_L1, poi.maxRawStockpile);
        }
        astral.pois.push_back(std::move(poi));
    }
    for (const QJsonValue value : object.value("objects"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAstralObject one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.posX = doubleOr(fields, "posX"_L1, one.posX);
        one.posY = doubleOr(fields, "posY"_L1, one.posY);
        one.posZ = doubleOr(fields, "posZ"_L1, one.posZ);
        one.enabled = boolOr(fields, "enabled"_L1, one.enabled);
        one.wormholeSector = stringOr(fields, "wormhole"_L1, one.wormholeSector);
        one.imageSysName = stringOr(fields, "image"_L1, one.imageSysName);
        one.collisionIconSysName = stringOr(fields, "collisionIcon"_L1, one.collisionIconSysName);
        // "Если значение не задано, то вернет nil" -- so a radius the fixture
        // never wrote is absent rather than zero.
        if (fields.contains("collisionRadius"_L1))
            one.collisionRadius = intOr(fields, "collisionRadius"_L1, 0);
        astral.objects.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("units"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        astral.units.push_back(
            FixtureAstralUnit{.name = stringOr(fields, "name"_L1, QString()),
                              .level = intOr(fields, "level"_L1, 1),
                              .aggro = boolOr(fields, "aggro"_L1, false),
                              .imageSysName = stringOr(fields, "image"_L1, QString())});
    }
    for (const QJsonValue value : object.value("scanned"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAstralScan scan;
        scan.type = stringOr(fields, "type"_L1, scan.type);
        scan.posX = doubleOr(fields, "posX"_L1, scan.posX);
        scan.posY = doubleOr(fields, "posY"_L1, scan.posY);
        scan.posZ = doubleOr(fields, "posZ"_L1, scan.posZ);
        scan.durationMs = intOr(fields, "durationMs"_L1, scan.durationMs);
        scan.elapsedMs = intOr(fields, "elapsedMs"_L1, scan.elapsedMs);
        astral.scanned.push_back(std::move(scan));
    }
    const QJsonObject astrolabe = object.value("astrolabe"_L1).toObject();
    astral.astrolabe.jumpSpell = stringOr(astrolabe, "jumpSpell"_L1, astral.astrolabe.jumpSpell);
    astral.astrolabe.chargedJumpSpell =
        stringOr(astrolabe, "chargedJumpSpell"_L1, astral.astrolabe.chargedJumpSpell);
    astral.astrolabe.target = stringOr(astrolabe, "target"_L1, astral.astrolabe.target);
    astral.astrolabe.withoutCoins = namesFrom(astrolabe.value("withoutCoins"_L1).toArray());
    astral.astrolabe.withoutFairies = namesFrom(astrolabe.value("withoutFairies"_L1).toArray());
    const QJsonObject island = object.value("island"_L1).toObject();
    if (!island.isEmpty()) {
        astral.island.onIsland = boolOr(island, "onIsland"_L1, true);
        astral.island.collapseDurationMs = intOr(island, "durationMs"_L1, 0);
        astral.island.collapseRemainingMs = intOr(island, "remainingMs"_L1, 0);
        astral.island.deathLimit = intOr(island, "deathLimit"_L1, 0);
        astral.island.deathCount = intOr(island, "deathCount"_L1, 0);
    }
}

// "если прогрес был запрошен" -- a build or a repair nobody asked the NPC
// about. The whole record is absent rather than zeroed, which is what the
// hangar answers nil for.
[[nodiscard]] FixtureShipProgress shipProgressFrom(const QJsonObject& object) {
    FixtureShipProgress progress;
    if (object.isEmpty())
        return progress;
    progress.known = true;
    progress.percent = std::clamp(intOr(object, "percent"_L1, progress.percent), 0, 100);
    progress.days = intOr(object, "d"_L1, progress.days);
    progress.hours = intOr(object, "h"_L1, progress.hours);
    progress.minutes = intOr(object, "m"_L1, progress.minutes);
    progress.seconds = intOr(object, "s"_L1, progress.seconds);
    return progress;
}

// A list of places in the hangar's device store. Out-of-range entries are
// dropped rather than kept: an index nothing stands at would let a slot offer
// a device the hangar does not hold.
[[nodiscard]] std::vector<std::size_t> deviceIndexesFrom(const QJsonArray& array,
                                                         std::size_t limit) {
    std::vector<std::size_t> indexes;
    for (const QJsonValue value : array) {
        const int at = value.toInt(-1);
        if (at >= 0 && std::cmp_less(at, limit))
            indexes.push_back(static_cast<std::size_t>(at));
    }
    return indexes;
}

// The half of the hangar that is not its ships: what it stores, what it sells,
// what it is dressing and what it is building. Read separately from the ships
// because it arrived long after them, and because every one of these lists is
// "получить только после разговора с НПС" -- absent is a real state here.
void shipyardFrom(const QJsonObject& object, FixtureHangar& hangar) {
    for (const QJsonValue device : object.value("devices"_L1).toArray())
        if (device.isObject())
            hangar.devices.push_back(shipDeviceFrom(device.toObject()));
    for (const QJsonValue offer : object.value("allowed"_L1).toArray()) {
        if (!offer.isObject())
            continue;
        const QJsonObject fields = offer.toObject();
        const int device = fields.value("device"_L1).toInt(-1);
        if (device < 0 || static_cast<std::size_t>(device) >= hangar.devices.size())
            continue;
        hangar.allowed.push_back(FixtureAllowedDevice{
            .device = static_cast<std::size_t>(device),
            .currency = stringOr(fields, "currency"_L1, QString()),
            .amount = intOr(fields, "amount"_L1, 0)});
    }
    const QJsonObject customization = object.value("customization"_L1).toObject();
        hangar.insight = std::max(0, intOr(object, "insight"_L1, hangar.insight));
hangar.canCustomize = boolOr(customization, "can"_L1, hangar.canCustomize);
    hangar.customizing = boolOr(customization, "active"_L1, hangar.customizing);
    hangar.customizationCurrency =
        stringOr(customization, "currency"_L1, hangar.customizationCurrency);
    for (const QJsonValue slot : customization.value("slots"_L1).toArray()) {
        if (!slot.isObject())
            continue;
        const QJsonObject fields = slot.toObject();
        FixtureCustomizationSlot one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.cost = intOr(fields, "cost"_L1, one.cost);
        one.devices = deviceIndexesFrom(fields.value("devices"_L1).toArray(),
                                        hangar.devices.size());
        for (const auto& [key, field] : std::initializer_list<
                 std::pair<QLatin1StringView, std::optional<std::size_t> FixtureCustomizationSlot::*>>{
                 {"current"_L1, &FixtureCustomizationSlot::currentDevice},
                 {"initial"_L1, &FixtureCustomizationSlot::initialDevice}}) {
            const int device = fields.value(key).toInt(-1);
            if (device >= 0 && static_cast<std::size_t>(device) < hangar.devices.size())
                one.*field = static_cast<std::size_t>(device);
        }
        hangar.customizationSlots.push_back(std::move(one));
    }
    const QJsonObject replacing = object.value("replacing"_L1).toObject();
    if (!replacing.isEmpty()) {
        hangar.replacing.active = true;
        hangar.replacing.shipDevice =
            static_cast<std::size_t>(std::max(0, intOr(replacing, "shipDevice"_L1, 0)));
        hangar.replacing.canRemove = boolOr(replacing, "canRemove"_L1, true);
        hangar.replacing.devices =
            deviceIndexesFrom(replacing.value("devices"_L1).toArray(), hangar.devices.size());
    }
    hangar.build = shipProgressFrom(object.value("build"_L1).toObject());
    hangar.repair = shipProgressFrom(object.value("repair"_L1).toObject());
    hangar.repairTickPercent = intOr(object, "repairTickPercent"_L1, hangar.repairTickPercent);
    hangar.hulls = namesFrom(object.value("hulls"_L1).toArray());
    hangar.skins = namesFrom(object.value("skins"_L1).toArray());
    hangar.randomNameStem = stringOr(object, "randomNameStem"_L1, hangar.randomNameStem);
    hangar.canLendShip = boolOr(object, "canLendShip"_L1, hangar.canLendShip);
    const QJsonObject spells = object.value("spells"_L1).toObject();
    for (const auto& [key, field] :
         std::initializer_list<std::pair<QLatin1StringView, QString FixtureHangar::*>>{
             {"summon"_L1, &FixtureHangar::summonSpell},
             {"unsummon"_L1, &FixtureHangar::unsummonSpell},
             {"lend"_L1, &FixtureHangar::lendSpell},
             {"returnLended"_L1, &FixtureHangar::returnLendedSpell},
             {"takeAway"_L1, &FixtureHangar::takeAwaySpell},
             {"switchHull"_L1, &FixtureHangar::switchHullSpell},
             {"switchSkin"_L1, &FixtureHangar::switchSkinSpell}})
        hangar.*field = stringOr(spells, key, hangar.*field);
}

} // namespace

[[nodiscard]] FixtureHangar hangarFrom(const QJsonObject& object) {
    FixtureHangar hangar;
    hangar.exists = true;
    for (const QJsonValue ship : object.value("ships"_L1).toArray())
        if (ship.isObject())
            hangar.ships.push_back(shipFrom(ship.toObject()));
    // Only one ship may be in the sky; a fixture that marks two keeps the first.
    bool seen = false;
    for (FixtureShip& ship : hangar.ships) {
        if (ship.active && seen)
            ship.active = false;
        seen = seen || ship.active;
    }
    astralFrom(object.value("astral"_L1).toObject(), hangar.astral);
    shipyardFrom(object, hangar);
    return hangar;
}

// ---- inside a battle --------------------------------------------------------

[[nodiscard]] std::vector<FixtureCheckpoint> checkpointsFrom(const QJsonArray& array) {
    std::vector<FixtureCheckpoint> points;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureCheckpoint one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.icon = stringOr(fields, "icon"_L1, QString()).toStdString();
        if (const auto state = memberFromName<CheckpointState>(
                kCheckpointStateNames, stringOr(fields, "state"_L1, QString())))
            one.state = *state;
        if (const auto state = memberFromName<CheckpointState>(
                kCheckpointStateNames, stringOr(fields, "prevState"_L1, QString())))
            one.previousState = *state;
        one.owner = stringOr(fields, "owner"_L1, one.owner);
        one.previousOwner = stringOr(fields, "prevOwner"_L1, one.previousOwner);
        one.linked = stringOr(fields, "linked"_L1, one.linked);
        one.oldMechanics = boolOr(fields, "oldMechanics"_L1, one.oldMechanics);
        one.enabled = boolOr(fields, "enabled"_L1, one.enabled);
        one.radius = doubleOr(fields, "radius"_L1, one.radius);
        for (const auto& [key, into] :
             std::initializer_list<std::pair<QLatin1StringView, std::optional<int>*>>{
                 {"capturedTimeMs"_L1, &one.capturedTimeMs},
                 {"captureDurationMs"_L1, &one.captureDurationMs},
                 {"gain"_L1, &one.gain},
                 {"defendersCount"_L1, &one.defendersCount},
                 {"attackersCount"_L1, &one.attackersCount}})
            if (fields.contains(key))
                *into = std::max(0, intOr(fields, key, 0));
        if (one.captureDurationMs && one.capturedTimeMs)
            one.capturedTimeMs = std::min(*one.capturedTimeMs, *one.captureDurationMs);
        points.push_back(std::move(one));
    }
    return points;
}

[[nodiscard]] std::vector<FixtureDominationObjective> dominationFrom(const QJsonArray& array) {
    std::vector<FixtureDominationObjective> objectives;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureDominationObjective one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.disabled = boolOr(fields, "disabled"_L1, one.disabled);
        one.radius = doubleOr(fields, "radius"_L1, one.radius);
        if (const auto team = memberFromName<DominationTeam>(
                kDominationTeamNames, stringOr(fields, "owner"_L1, QString())))
            one.owner = *team;
        if (const auto team = memberFromName<DominationTeam>(
                kDominationTeamNames, stringOr(fields, "actualOwner"_L1, QString())))
            one.actualOwner = *team;
        if (const auto state = memberFromName<DominationState>(
                kDominationStateNames, stringOr(fields, "state"_L1, QString())))
            one.state = *state;
        one.progress = intOr(fields, "progress"_L1, one.progress);
        one.progressToCapture = intOr(fields, "progressToCapture"_L1, one.progressToCapture);
        one.timeSwitchedMs = int64Or(fields, "timeSwitchedMs"_L1, one.timeSwitchedMs);
        one.timeToCaptureMs = int64Or(fields, "timeToCaptureMs"_L1, one.timeToCaptureMs);
        one.firstTeam = namesFrom(fields.value("firstTeam"_L1).toArray());
        one.secondTeam = namesFrom(fields.value("secondTeam"_L1).toArray());
        objectives.push_back(std::move(one));
    }
    return objectives;
}

[[nodiscard]] std::vector<FixtureDungeonGoal> dungeonGoalsFrom(const QJsonArray& array) {
    std::vector<FixtureDungeonGoal> goals;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureDungeonGoal one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.scenario = stringOr(fields, "scenario"_L1, one.scenario);
        one.objective = stringOr(fields, "objective"_L1, one.objective);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.hasTimer = boolOr(fields, "hasTimer"_L1, one.hasTimer);
        one.durationMs = int64Or(fields, "durationMs"_L1, one.durationMs);
        one.startTimeMs = int64Or(fields, "startTimeMs"_L1, one.startTimeMs);
        if (const auto state = memberFromName<GoalState>(
                kGoalStateNames, stringOr(fields, "state"_L1, QString())))
            one.state = *state;
        if (const auto type = memberFromName<GoalType>(
                kGoalTypeNames, stringOr(fields, "type"_L1, QString())))
            one.type = type;
        if (fields.contains("count"_L1))
            one.count = intOr(fields, "count"_L1, 0);
        if (fields.contains("total"_L1))
            one.total = intOr(fields, "total"_L1, 0);
        if (fields.contains("escort"_L1))
            one.escort = boolOr(fields, "escort"_L1, false);
        for (const QJsonValue point : fields.value("points"_L1).toArray()) {
            if (!point.isObject())
                continue;
            const QJsonObject where = point.toObject();
            one.points.push_back({doubleOr(where, "posX"_L1, 0.0), doubleOr(where, "posY"_L1, 0.0),
                                  doubleOr(where, "posZ"_L1, 0.0)});
        }
        goals.push_back(std::move(one));
    }
    return goals;
}

// ---- the queues -------------------------------------------------------------

namespace {

[[nodiscard]] FixtureQueueReward queueRewardFrom(const QJsonObject& object) {
    FixtureQueueReward reward;
    reward.money = int64Or(object, "money"_L1, reward.money);
    reward.experience = int64Or(object, "experience"_L1, reward.experience);
    reward.loyalty = intOr(object, "loyalty"_L1, reward.loyalty);
    reward.authority = intOr(object, "authority"_L1, reward.authority);
    reward.mandatoryItems = namesFrom(object.value("items"_L1).toArray());
    reward.alternativeItems = namesFrom(object.value("alternativeItems"_L1).toArray());
    reward.mandatoryItemsCount = intOr(object, "itemsCount"_L1,
                                       static_cast<int>(reward.mandatoryItems.size()));
    reward.unlocks = namesFrom(object.value("unlocks"_L1).toArray());
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView,
                                         std::vector<std::pair<QString, int>>*>>{
             {"reputations"_L1, &reward.reputations}, {"currencies"_L1, &reward.currencies}})
        for (const QJsonValue value : object.value(key).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            into->emplace_back(stringOr(fields, "name"_L1, QString()),
                               intOr(fields, "value"_L1, 0));
        }
    return reward;
}

[[nodiscard]] std::vector<FixtureRequirement> requirementsFrom(const QJsonArray& array) {
    std::vector<FixtureRequirement> requirements;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        requirements.push_back(
            FixtureRequirement{.success = boolOr(fields, "success"_L1, true),
                               .cause = intOr(fields, "cause"_L1, 0),
                               .sysCause = stringOr(fields, "sysCause"_L1,
                                                    QStringLiteral("ENUM_ActionFailCause_NoFail")),
                               .text = stringOr(fields, "text"_L1, QString())});
    }
    return requirements;
}

[[nodiscard]] std::vector<FixtureTimeInterval> startTimesFrom(const QJsonArray& array) {
    std::vector<FixtureTimeInterval> times;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureTimeInterval one;
        const auto kind = memberFromName<IntervalKind>(
            kIntervalKindNames, fields.contains("kind"_L1) ? fields.value("kind"_L1).toString()
                                                           : QStringLiteral("daily"));
        if (!kind || *kind == IntervalKind::Cyclic) // Cyclic is only defined for rules.
            continue;
        one.kind = *kind;
        one.start = timePointFrom(fields);
        times.push_back(one);
    }
    return times;
}

[[nodiscard]] std::vector<FixtureBattleAchievement> battleAchievementsFrom(
    const QJsonArray& array) {
    std::vector<FixtureBattleAchievement> achievements;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureBattleAchievement one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.weight = intOr(fields, "weight"_L1, one.weight);
        one.finalWeight = intOr(fields, "finalWeight"_L1, one.finalWeight);
        one.value = intOr(fields, "value"_L1, one.value);
        one.showInTable = boolOr(fields, "showInTable"_L1, one.showInTable);
        achievements.push_back(std::move(one));
    }
    return achievements;
}

[[nodiscard]] std::vector<BattleScore> scoresFrom(const QJsonArray& array) {
    std::vector<BattleScore> scored;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        const auto name = stringOr(fields, "name"_L1, QString());
        scored.push_back({.name = name,
                          .amount = intOr(fields, "value"_L1, 0),
                          .sysName = stringOr(fields, "sysName"_L1, QString()),
                          .description = stringOr(fields, "description"_L1, name)});
    }
    return scored;
}

} // namespace

[[nodiscard]] std::vector<FixtureInstancedEvent> instancedEventsFrom(const QJsonArray& array) {
    std::vector<FixtureInstancedEvent> events;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureInstancedEvent event;
        event.sysName = stringOr(fields, "sysName"_L1, event.sysName);
        if (const auto roles = fields.value("roles"_L1); roles.isArray()) {
            auto& assigned = event.roles.emplace();
            for (const auto role : roles.toArray())
                if (const auto found = memberFromName<LfgRole>(kLfgRoleNames, role.toString());
                    found && !std::ranges::contains(assigned, *found))
                    assigned.push_back(*found);
        }
        event.resource = stringOr(fields, "resource"_L1, event.sysName);
        event.category = stringOr(fields, "category"_L1, event.category);
        event.name = stringOr(fields, "name"_L1, event.name);
        event.rawName = stringOr(fields, "rawName"_L1, event.rawName);
        event.description = stringOr(fields, "description"_L1, event.description);
        for (const auto& [key, into] :
             std::initializer_list<std::pair<QLatin1StringView, bool*>>{
                 {"available"_L1, &event.available},
                 {"pve"_L1, &event.pve},
                 {"raid"_L1, &event.raid},
                 {"highPriority"_L1, &event.highPriority},
                 {"exclusive"_L1, &event.exclusive},
                 {"leaderOnly"_L1, &event.leaderOnly},
                 {"leaderDepartOnly"_L1, &event.leaderDepartOnly},
                 {"soloMode"_L1, &event.soloMode},
                 {"ignoreFactions"_L1, &event.ignoreFactions},
                 {"allowQuickExit"_L1, &event.allowQuickExit},
                 {"hasDoubleBonus"_L1, &event.hasDoubleBonus},
                 {"freePass"_L1, &event.freePass},
                 {"canJoinActiveEvent"_L1, &event.canJoinActiveEvent},
                 {"commonShard"_L1, &event.commonShard}})
            *into = boolOr(fields, key, *into);
        event.failCause = stringOr(fields, "failCause"_L1,
                                   QStringLiteral("ENUM_ActionFailCause_NoFail"));
        if (const auto mechanics = memberFromName<MatchMechanics>(
                kMatchMechanicsNames, stringOr(fields, "mechanics"_L1, QString())))
            event.mechanics = *mechanics;
        if (const auto kind = memberFromName<EventTypeKind>(
                kEventTypeNames, stringOr(fields, "type"_L1, QString())))
            event.typeKind = *kind;
        if (const auto difficulty = memberFromName<LfgDifficulty>(
                kLfgDifficultyNames, stringOr(fields, "difficultyMode"_L1, QString())))
            event.difficulty = *difficulty;
        event.capacity = intOr(fields, "capacity"_L1, event.capacity);
        event.minAvatarsCount = intOr(fields, "minAvatarsCount"_L1, event.minAvatarsCount);
        event.minAvatarLevel = intOr(fields, "minAvatarLevel"_L1, event.minAvatarLevel);
        event.maxVisitsPerDay = intOr(fields, "maxVisitsPerDay"_L1, event.maxVisitsPerDay);
        event.maxVisitsPerWeek = intOr(fields, "maxVisitsPerWeek"_L1, event.maxVisitsPerWeek);
        if (fields.contains("todayVisits"_L1))
            event.todayVisits = intOr(fields, "todayVisits"_L1, 0);
        if (fields.value("weeklyVisits"_L1).isDouble())
            event.weeklyVisits = intOr(fields, "weeklyVisits"_L1, 0);
        event.durationMs = std::max<std::int64_t>(0, int64Or(fields, "durationMs"_L1, 0));
        event.inviteTimeoutMs = intOr(fields, "inviteTimeoutMs"_L1, event.inviteTimeoutMs);
        event.activeEventJoinPeriod =
            intOr(fields, "activeEventJoinPeriod"_L1, event.activeEventJoinPeriod);
        event.ticketItem = stringOr(fields, "ticket"_L1, event.ticketItem);
        event.requiredItem = stringOr(fields, "requiredItem"_L1, event.requiredItem);
        event.requiredCurrency = stringOr(fields, "requiredCurrency"_L1, event.requiredCurrency);
        event.difficultyText = stringOr(fields, "difficulty"_L1, event.difficultyText);
        event.joinEstimateMinutes =
            intOr(fields, "joinEstimateMinutes"_L1, event.joinEstimateMinutes);
        event.autoDepartMs = int64Or(fields, "autoDepartMs"_L1, event.autoDepartMs);
        event.winCounter = std::max(0, intOr(fields, "winCounter"_L1, 0));
        event.startTimes = startTimesFrom(fields.value("startTimes"_L1).toArray());
        event.achievements = battleAchievementsFrom(fields.value("achievements"_L1).toArray());
        event.requirements = requirementsFrom(fields.value("requirements"_L1).toArray());
        event.reward = queueRewardFrom(fields.value("reward"_L1).toObject());
        events.push_back(std::move(event));
    }
    return events;
}

[[nodiscard]] std::vector<FixtureLfgDestination> lfgDestinationsFrom(const QJsonArray& array) {
    std::vector<FixtureLfgDestination> destinations;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureLfgDestination one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.category = stringOr(fields, "category"_L1, one.category);
        one.available = boolOr(fields, "available"_L1, one.available);
        one.departAvailable = boolOr(fields, "departAvailable"_L1, one.departAvailable);
        one.freePass = boolOr(fields, "freePass"_L1, one.freePass);
        one.groupQueueTimeMs = int64Or(fields, "groupQueueTimeMs"_L1, one.groupQueueTimeMs);
        one.timeForDepartMs = int64Or(fields, "timeForDepartMs"_L1, one.timeForDepartMs);
        one.groupStabilizationTimeMs =
            int64Or(fields, "groupStabilizationTimeMs"_L1, one.groupStabilizationTimeMs);
        one.maxVisitsPerDay = intOr(fields, "maxVisitsPerDay"_L1, one.maxVisitsPerDay);
        one.maxVisitsPerWeek = intOr(fields, "maxVisitsPerWeek"_L1, one.maxVisitsPerWeek);
        if (fields.contains("todayVisits"_L1))
            one.todayVisits = intOr(fields, "todayVisits"_L1, 0);
        if (fields.contains("weeklyVisits"_L1))
            one.weeklyVisits = intOr(fields, "weeklyVisits"_L1, 0);
        one.departRequirements = requirementsFrom(fields.value("departRequirements"_L1).toArray());
        one.entryRequirements = requirementsFrom(fields.value("requirements"_L1).toArray());
        one.reward = queueRewardFrom(fields.value("reward"_L1).toObject());
        destinations.push_back(std::move(one));
    }
    return destinations;
}

[[nodiscard]] FixtureBattleProgress battleProgressFrom(const QJsonObject& object) {
    FixtureBattleProgress progress;
    if (object.isEmpty())
        return progress;
    progress.exists = true;
    progress.waitForScenario = boolOr(object, "waitForScenario"_L1, false);
    progress.completed = boolOr(object, "completed"_L1, progress.completed);
    progress.durationMs = std::max<std::int64_t>(0, int64Or(object, "durationMs"_L1, 0));
    progress.elapsedMs = std::max<std::int64_t>(0, int64Or(object, "elapsedMs"_L1, 0));
    progress.round = intOr(object, "round"_L1, 0);
    progress.winnerMark = stringOr(object, "winnerMark"_L1, progress.winnerMark);
    progress.winnerFaction = stringOr(object, "winnerFaction"_L1, progress.winnerFaction);
    for (const QJsonValue value : object.value("members"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureBattleMember member;
        member.name = stringOr(fields, "name"_L1, member.name);
        member.shardName = stringOr(fields, "shardName"_L1, member.shardName);
        member.unitName = stringOr(fields, "unit"_L1, member.unitName);
        member.faction = stringOr(fields, "faction"_L1, member.faction);
        member.raceClass = stringOr(fields, "raceClass"_L1, member.raceClass);
        member.mark = stringOr(fields, "mark"_L1, member.mark);
        member.present = boolOr(fields, "present"_L1, member.present);
        member.achievements = scoresFrom(fields.value("achievements"_L1).toArray());
        progress.members.push_back(std::move(member));
    }
    for (const QJsonValue value : object.value("teams"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        progress.teamScores.emplace_back(stringOr(fields, "mark"_L1, QString()),
                                         scoresFrom(fields.value("achievements"_L1).toArray()));
    }
    return progress;
}

FixtureRatingSeason ratingSeasonFrom(const QJsonObject& fields) {
    FixtureRatingSeason season;
    season.games = intOr(fields, "games"_L1, season.games);
    season.wins = intOr(fields, "wins"_L1, season.wins);
    season.score = intOr(fields, "score"_L1, season.score);
    season.top = intOr(fields, "top"_L1, season.top);
    season.timeSpentMs = int64Or(fields, "timeSpentMs"_L1, season.timeSpentMs);
    season.difficulty = stringOr(fields, "difficulty"_L1, season.difficulty);
    return season;
}

[[nodiscard]] std::vector<FixtureRatingSeason> ratingSeasonsFrom(const QJsonArray& array) {
    std::vector<FixtureRatingSeason> seasons;
    for (const QJsonValue value : array)
        seasons.push_back(ratingSeasonFrom(value.toObject()));
    return seasons;
}

} // namespace aoui::emu
