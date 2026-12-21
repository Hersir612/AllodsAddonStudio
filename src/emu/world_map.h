#pragma once

// The world map: the blocks of interface maps, the maps themselves, what is
// marked on them, and the calls for help drawn over them.
//
// Its own domain because the client's map is a CATALOGUE rather than a property
// of the zone the avatar stands in. cartographer.GetMapBlocks walks every block
// the client ships ("{Кания, Хадаган, Карты мира}"), each holding the zone maps
// under it -- and eight addons of the corpus read that catalogue on their very
// first frame to work out which language the client runs in, by looking for a
// block whose name they know a translation of. A world whose only map is the
// one under the avatar's feet cannot answer them at all.
//
// Nothing here is written by a script: the documented library is twenty-six
// readers and no writer, so this world is const once built. What moves is the
// avatar, and the projection moves with it.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"

namespace aoui::emu {

// The rectangle of the world a map's texture covers: its lower-left corner and
// its size in world units, exactly as the Geodata type describes it ("x, y --
// мировые координаты точки левого нижнего угла карты; width, height -- размер
// зоны (в мировых единицах), охватываемой картой").
struct FixtureGeoRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

// A type of marker drawn on an interface map -- "идентификатор ресурса
// маркера", so two maps that both show a dungeon entrance show the same one and
// an addon caching marker icons by id caches one entry for both.
struct FixtureMapMarker {
    QString sysName;
    QString name;
    QString description;
    // "приоритет такого маркера. Используется, если для одного объекта
    // обнаружено несколько типов маркеров. Минимальный приоритет 0."
    int priority = 0;
    // The icon the client draws for it. std::string because a TextureId BORROWS
    // the name for the length of the run (texture_ids.h) and this world
    // outlives the Lua state; a QString would have to be converted per call and
    // the converted copy would die before the handle did.
    std::string icon;
};

// One thing standing on a map under a marker: where it is, and which marker
// type it wears.
struct FixtureMapMarkerObject {
    QString marker; // sysName of the marker type
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
};

// A modifier the map is running under -- a difficulty rune, a seasonal effect.
// A resource, like the marker: the same modifier is reported for everyone on
// the map, and UniverseMeter keys its own cache by the id.
struct FixtureMapModifier {
    QString sysName;
    QString name;
    QString description;
    int difficult = 0;
    // "finishTime: Number(int) or nil - дата окончания действия модификатора
    // если есть": absent unless the fixture gives one.
    std::optional<std::int64_t> finishTimeMs;
    std::string icon;
};

// One interface map of one zone: the thing GetZonesMapInfo describes and every
// projection is against.
struct FixtureZonesMap {
    QString sysName;
    QString name;
    QString description;
    QString block; // sysName of the block it belongs to, empty for none
    bool showInList = true;
    // "true, если на этой карте можно показывать объекты (для них можно
    // получить геодату)". False is what the world map and the purgatory answer,
    // and the Geodata card makes it the documented nil for every projection.
    bool showPositions = true;
    bool showQuestProgress = false;
    // "карта неизвестных мест (астрал, закрытые или ненайденные, ошибочные
    // области)" -- also a documented reason for geodata to be absent.
    bool unknown = false;
    bool needTeleportUnlock = false;
    std::optional<int> minLevel;
    std::optional<int> maxLevel;
    std::optional<int> zoneCeil;
    std::optional<int> zoneFloor;
    // Where the map sits in the world. Absent for a map the fixture places no
    // rectangle for -- see MapWorld::geodata for what that means.
    std::optional<FixtureGeoRect> geo;
    // "Можно ли найти путь для этой карты" -- cartographer.CanNavigateToPoint.
    bool navigable = true;
    // The three questions the library asks about the map the avatar is standing
    // on: whether it hides who is on it, whether it is a rift, and whether it is
    // shared across servers. Properties of the MAP rather than of the run,
    // because that is what the cards ask ("является ли карта, на которой
    // находится персонаж, анонимной") -- and because a character who walks into
    // a rift walks onto a different map.
    bool anonymized = false;
    bool rift = false;
    bool common = false;
    // Which zones this map covers, by their system names. What makes a map the
    // CURRENT one, and what decides whether a point in the world can be shown
    // on it at all.
    QStringList zones;
    QStringList modifiers; // sysNames of the modifiers running on it
    std::vector<FixtureMapMarkerObject> markerObjects;
    // Whether the calendar offers this map, which is the whole of what
    // rules.GetZonesMaps answers with.
    bool inCalendar = false;
    std::string texture;
};

// A block of maps: "в блок Кания входят {Новоград, Светлолесье, Сиверия}".
struct FixtureMapBlock {
    QString sysName;
    QString name;
    QString description;
    bool showInList = true;
};

// A call for help: "объект на карте -- 'призыв о помощи', который появляется
// при использовании специального фейрверка другим игроком фракции главного
// игрока".
struct FixtureSos {
    QString requesterName;
    QString message;
    QString zonesMap; // sysName of the map it was planted on
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    std::int64_t durationMs = 0;
    std::int64_t remainingMs = 0;
};

// A tracked object in the zone -- "такие объекты, например, могут обозначать
// хорунжего". Not a marker: a marker is a place on a map, a track is somebody
// moving through the world with a countdown over their head.
struct FixtureTrack {
    QString sysName;
    QString playerName;
    QString text;
    // The creature it follows, by name, when the roster holds one -- then the
    // track reports that creature's ObjectId and the panel can target it.
    QString unitName;
    int level = 0;
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    std::int64_t durationMs = 0;
    std::int64_t remainingMs = 0;
};

// The run's map catalogue.
//
// Const after construction, with one exception made at construction time: a
// fixture that names a current map the catalogue does not describe gets a map
// synthesized for it, so that the smallest useful fixture ("zone": {"mapSysName":
// "Novograd"}) still has a map to project against.
class MapWorld {
public:
    MapWorld(std::vector<FixtureMapBlock> blocks, std::vector<FixtureZonesMap> maps,
             std::vector<FixtureMapMarker> markers, std::vector<FixtureMapModifier> modifiers,
             std::vector<FixtureSos> sos, std::vector<FixtureTrack> tracks,
             const QString& currentMapSysName, const QString& currentMapName,
             const QString& currentZoneSysName);

    [[nodiscard]] const std::vector<FixtureMapBlock>& blocks() const { return blocks_; }
    [[nodiscard]] const std::vector<FixtureZonesMap>& maps() const { return maps_; }
    [[nodiscard]] const std::vector<FixtureMapMarker>& markers() const { return markers_; }
    [[nodiscard]] const std::vector<FixtureMapModifier>& modifiers() const { return modifiers_; }
    [[nodiscard]] const std::vector<FixtureSos>& sos() const { return sos_; }
    [[nodiscard]] const std::vector<FixtureTrack>& tracks() const { return tracks_; }

    [[nodiscard]] const FixtureMapBlock* block(std::size_t index) const {
        return atOrNull(blocks_, index);
    }
    [[nodiscard]] const FixtureZonesMap* map(std::size_t index) const {
        return atOrNull(maps_, index);
    }
    [[nodiscard]] const FixtureSos* call(std::size_t index) const {
        return atOrNull(sos_, index);
    }
    [[nodiscard]] const FixtureTrack* track(std::size_t index) const {
        return atOrNull(tracks_, index);
    }

    // The SOS calls and tracks whose countdowns ran out this tick, DESCENDING,
    // so the caller can announce and remove each without moving the rest under
    // its own feet. The map only reports: the events are the host's to send,
    // and BEFORE the removal, so the id in the payload still resolves.
    struct ExpiredMarks {
        std::vector<std::size_t> sos;
        std::vector<std::size_t> tracks;
    };
    [[nodiscard]] ExpiredMarks tickTimers(std::int64_t deltaMs);

    // Takes one entry out. Everything past it renumbers -- the same rule the
    // social lists follow: an addon rebuilds its list from the event.
    void removeSos(std::size_t index);
    void removeTrack(std::size_t index);

    // Which map, block, marker or modifier a system name refers to.
    [[nodiscard]] std::optional<std::size_t> mapNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> blockNamed(const QString& sysName) const;
    [[nodiscard]] const FixtureMapMarker* markerNamed(const QString& sysName) const;
    [[nodiscard]] const FixtureMapModifier* modifierNamed(const QString& sysName) const;

    // The map the avatar is standing on, when the fixture names one. Nothing is
    // the documented "or nil" of GetCurrentZoneInfo().zonesMapId, and the whole
    // reason a fixture may leave it out: a character in a place the client has
    // no interface map for really has none.
    [[nodiscard]] std::optional<std::size_t> current() const { return current_; }
    void setCurrent(const QString& name) {
        current_ = name.isEmpty() ? std::nullopt : mapNamed(name);
    }

    // The maps of one block, in catalogue order.
    [[nodiscard]] std::vector<std::size_t> mapsOfBlock(const QString& blockSysName) const;

    // Where a map sits in the world, or nothing when no projection against it is
    // possible.
    //
    // Absent for exactly the three reasons the Geodata card gives -- the map
    // shows no positions, it is a map of unknown places, or the run has no
    // rectangle for it -- and present otherwise. The CURRENT map without a
    // rectangle of its own gets one built around where the fixture put the
    // avatar (see kMapSpanUnits): that is not the game's map, and it does not
    // claim to be, but a minimap addon projecting against it puts its pin
    // exactly where the fixture says the creature stands, which is the whole of
    // what it is doing with the number.
    [[nodiscard]] std::optional<FixtureGeoRect> geodata(std::size_t index, double avatarX,
                                                        double avatarY) const;

    // The side of the square a mapless current zone is projected through.
    static constexpr double kMapSpanUnits = 1000.0;

private:
    std::vector<FixtureMapBlock> blocks_;
    std::vector<FixtureZonesMap> maps_;
    std::vector<FixtureMapMarker> markers_;
    std::vector<FixtureMapModifier> modifiers_;
    std::vector<FixtureSos> sos_;
    std::vector<FixtureTrack> tracks_;
    std::optional<std::size_t> current_;
};

} // namespace aoui::emu
