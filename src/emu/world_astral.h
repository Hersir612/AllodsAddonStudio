#pragma once

// The astral: the map a ship flies through, and everything drawn on it.
//
// Split from world_ships.h rather than added to it, and not because the two are
// separate domains -- they are not, which is why FixtureAstral still lives
// inside the hangar. It is that the map is a CATALOGUE (sectors, points of
// interest, addons, the objects and creatures in one hub) where the hangar is a
// handful of vessels, and a catalogue's records want a file of their own.
//
// The identities here are resources, not objects, wherever the docs type them
// so: "идентификатор астрального сектора - идентификатор его ресурса в базе".
// A sector is therefore named by its resource name in the fixture, and two
// sectors that name the same one ARE the same sector.

#include <cstddef>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

namespace aoui::emu {

// "ENUM_HubScanInfoObjectType..." -- a TEXT enum: the scan reports the name
// itself, so these are compared as strings and never declared as globals.
inline constexpr const char* kScannedMob = "ENUM_HubScanInfoObjectType_Mob";

// One sector of the astral map.
//
// The astrolabe's two facts (`unlockLevel`, `jumpAvailable`) live here rather
// than in a table of their own, because GetSectorAstrolabeInfo asks about ONE
// sector and answers exactly those two -- a separate list keyed by sector would
// be the same data with a chance of disagreeing with itself.
struct FixtureAstralSector {
    QString sysName; // AstralSectorId -- the identity
    QString name;
    QString description;
    int techLevel = 1;
    int quality = 0;
    int requiredUnlock = 0;
    int ticketsCount = 0;
    int maxServerProgress = 0;
    int number = 1;
    double x = 0.0;
    double y = 0.0;
    bool astrolabeVisible = true;
    bool mapVisible = true;
    bool allowChoiceLoot = false;
    // Which addon holds it, if the run knows: "addonId: ObjectId or nil - если
    // такая информация имеется".
    std::optional<std::size_t> addon;
    // The sectors reachable from this one, by resource name. Names rather than
    // indices because a fixture writes the map in reading order and an edge
    // regularly points forward.
    QStringList edges;
    // What the astrolabe wants for a jump here, and whether it will make one.
    int unlockLevel = 0;
    bool jumpAvailable = false;
    // The point of interest a "direct" jump goes to, by resource name.
    QString directPoi;
    // The avatar's quests that are about this sector, by resource name.
    QStringList relatedQuests;
};

// A point of interest: where an astral event is, and what it trades.
struct FixtureAstralPoi {
    QString sysName;
    QString sector; // which sector holds it, by resource name
    QString name;
    QString description;
    bool visibleOnMap = true;
    bool canJump = true;
    QString imageSysName;
    // "table or nil - если информация доступна" -- a point that trades nothing
    // answers no trade record at all rather than six zeroes.
    bool trades = false;
    int prodPrice = 0;
    int rawPrice = 0;
    int prodStockpile = 0;
    int rawStockpile = 0;
    int maxProdStockpile = 0;
    int maxRawStockpile = 0;
};

// A thing standing in the hub: a wormhole, a wreck, a beacon.
struct FixtureAstralObject {
    QString name;
    QString description;
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    bool enabled = true;
    // "если этот объект - червоточина, идентификатор сектора, в который ведёт".
    QString wormholeSector;
    // "collisionRadius ... Если значение не задано, то вернет nil."
    std::optional<int> collisionRadius;
    QString imageSysName;
    QString collisionIconSysName;
};

// A creature in the hub. Its own library (astralUnit.*) reports three facts
// about it, and none of them is anything the roster knows: an astral mob is
// not a unit the avatar can target.
struct FixtureAstralUnit {
    QString name;
    int level = 1;
    bool aggro = false;
    QString imageSysName;
};

// Something the ship's visor found that the eye cannot see. Not an object: the
// scan answers a TABLE and never an id, so there is nothing here to name.
struct FixtureAstralScan {
    QString type = QString::fromLatin1(kScannedMob);
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    int durationMs = 0;
    int elapsedMs = 0;
};

// A region of the map: a rectangle of sectors with one difficulty.
struct FixtureAstralAddon {
    QString name;
    QString description;
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    int levelOffset = 0;
    bool isSphere = false;
};

// The astrolabe: what it costs to use, who on board is stopping it, and where
// it is taking the ship right now.
struct FixtureAstrolabe {
    // Present only while the avatar may use it at all ("он на своем корабле и
    // является капитаном"), which is what an empty jump spell says.
    QString jumpSpell;
    QString chargedJumpSpell;
    QStringList withoutCoins;
    QStringList withoutFairies;
    // The sector being accelerated towards, by resource name. Empty when no
    // jump is under way.
    QString target;
};

// The island the avatar is standing on, while it is collapsing under them.
struct FixtureAstralIsland {
    bool onIsland = false;
    int collapseDurationMs = 0;
    int collapseRemainingMs = 0;
    int deathLimit = 0;
    int deathCount = 0;
};

// Where the ship is, and the map it is on.
//
// `inSector` and `inHub` are separate states and not one enum on purpose: the
// client treats "in a hub" as its own thing, and a ship can be in neither
// (parked in the hangar).
struct FixtureAstral {
    bool inSector = false;
    // Which sector, by resource name. The sector's own record carries
    // everything about it -- this is only which of them the ship is in.
    QString sector;
    bool inHub = false;
    double hubRadius = 0.0;
    double hubX = 0.0;
    double hubY = 0.0;
    double hubZ = 0.0;
    int playerUnlockLevel = 0;
    // The map.
    std::vector<FixtureAstralSector> sectors;
    std::vector<FixtureAstralPoi> pois;
    std::vector<FixtureAstralObject> objects;
    std::vector<FixtureAstralUnit> units;
    std::vector<FixtureAstralScan> scanned;
    std::vector<FixtureAstralAddon> addons;
    FixtureAstrolabe astrolabe;
    FixtureAstralIsland island;
};

} // namespace aoui::emu
