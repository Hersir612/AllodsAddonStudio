#include "emu/world_map.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace aoui::emu {
namespace {

// A map for a fixture that names one the catalogue does not describe. It shows
// positions and lists nothing: everything a projection needs, and no claim
// about a catalogue the fixture never wrote.
[[nodiscard]] FixtureZonesMap standInMap(const QString& sysName, const QString& name,
                                         const QString& zoneSysName) {
    FixtureZonesMap map;
    map.sysName = sysName;
    map.name = name.isEmpty() ? sysName : name;
    map.showInList = false;
    if (!zoneSysName.isEmpty())
        map.zones << zoneSysName;
    return map;
}

} // namespace

MapWorld::MapWorld(std::vector<FixtureMapBlock> blocks, std::vector<FixtureZonesMap> maps,
                   std::vector<FixtureMapMarker> markers,
                   std::vector<FixtureMapModifier> modifiers, std::vector<FixtureSos> sos,
                   std::vector<FixtureTrack> tracks, const QString& currentMapSysName,
                   const QString& currentMapName, const QString& currentZoneSysName)
    : blocks_(std::move(blocks)), maps_(std::move(maps)), markers_(std::move(markers)),
      modifiers_(std::move(modifiers)), sos_(std::move(sos)), tracks_(std::move(tracks)) {
    if (currentMapSysName.isEmpty())
        return; // a place the client has no interface map for
    current_ = mapNamed(currentMapSysName);
    if (current_.has_value())
        return;
    maps_.push_back(standInMap(currentMapSysName, currentMapName, currentZoneSysName));
    current_ = maps_.size() - 1;
}

std::optional<std::size_t> MapWorld::mapNamed(const QString& sysName) const {
    const auto found = std::ranges::find(maps_, sysName, &FixtureZonesMap::sysName);
    if (found == maps_.end())
        return std::nullopt;
    return static_cast<std::size_t>(std::ranges::distance(maps_.begin(), found));
}

std::optional<std::size_t> MapWorld::blockNamed(const QString& sysName) const {
    const auto found = std::ranges::find(blocks_, sysName, &FixtureMapBlock::sysName);
    if (found == blocks_.end())
        return std::nullopt;
    return static_cast<std::size_t>(std::ranges::distance(blocks_.begin(), found));
}

const FixtureMapMarker* MapWorld::markerNamed(const QString& sysName) const {
    const auto found = std::ranges::find(markers_, sysName, &FixtureMapMarker::sysName);
    return found == markers_.end() ? nullptr : &*found;
}

const FixtureMapModifier* MapWorld::modifierNamed(const QString& sysName) const {
    const auto found = std::ranges::find(modifiers_, sysName, &FixtureMapModifier::sysName);
    return found == modifiers_.end() ? nullptr : &*found;
}

std::vector<std::size_t> MapWorld::mapsOfBlock(const QString& blockSysName) const {
    std::vector<std::size_t> members;
    for (const auto& [at, map] : std::views::enumerate(maps_))
        if (map.block == blockSysName)
            members.push_back(static_cast<std::size_t>(at));
    return members;
}

std::optional<FixtureGeoRect> MapWorld::geodata(std::size_t index, double avatarX,
                                                double avatarY) const {
    const FixtureZonesMap* const map = this->map(index);
    if (map == nullptr)
        return std::nullopt;
    // "nil возвращается для тех интерфейсных карт зон, у которых флаг
    // isShowPositions = false ... также не возвращается для карт, указанных в
    // ресурсах, как карты неизвестного места."
    if (!map->showPositions || map->unknown)
        return std::nullopt;
    if (map->geo.has_value())
        return map->geo;
    if (current_ != index)
        return std::nullopt; // no rectangle, and nobody standing on it to build one from
    return FixtureGeoRect{.x = avatarX - kMapSpanUnits / 2,
                          .y = avatarY - kMapSpanUnits / 2,
                          .width = kMapSpanUnits,
                          .height = kMapSpanUnits};
}

MapWorld::ExpiredMarks MapWorld::tickTimers(std::int64_t deltaMs) {
    ExpiredMarks expired;
    if (deltaMs <= 0)
        return expired;
    // Descending on purpose (the header says why). Only an entry that DECLARES
    // an end -- durationMs > 0 -- counts down; parse defaults a fresh one to
    // its whole duration, and one without a duration stands forever.
    for (std::size_t at = sos_.size(); at-- > 0;) {
        FixtureSos& call = sos_.at(at);
        if (call.durationMs <= 0)
            continue;
        call.remainingMs = std::max<std::int64_t>(0, call.remainingMs - deltaMs);
        if (call.remainingMs == 0)
            expired.sos.push_back(at);
    }
    for (std::size_t at = tracks_.size(); at-- > 0;) {
        FixtureTrack& followed = tracks_.at(at);
        if (followed.durationMs <= 0)
            continue;
        followed.remainingMs = std::max<std::int64_t>(0, followed.remainingMs - deltaMs);
        if (followed.remainingMs == 0)
            expired.tracks.push_back(at);
    }
    return expired;
}

void MapWorld::removeSos(std::size_t index) {
    if (index < sos_.size())
        sos_.erase(sos_.begin() + static_cast<std::ptrdiff_t>(index));
}

void MapWorld::removeTrack(std::size_t index) {
    if (index < tracks_.size())
        tracks_.erase(tracks_.begin() + static_cast<std::ptrdiff_t>(index));
}

} // namespace aoui::emu
