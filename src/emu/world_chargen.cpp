#include "emu/world_chargen.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/indexing.h"
#include "emu/world_ids.h" // SceneRole, declared there to break the include cycle

namespace aoui::emu {

ChargenWorld::ChargenWorld(std::vector<FixtureChargenFaction> factions,
                           std::vector<FixtureRemort> remorts,
                           std::vector<FixtureSoulNode> soulNodes,
                           std::vector<FixtureSoulEdge> soulEdges,
                           std::vector<int> selectedSoulTalents,
                           std::map<QString, int> variationCounts, int growthCount,
                           int soulGraphVersion, int soulMaxLevel, int soulMinLevel,
                           std::int64_t soulRerollPrice)
    : factions_(std::move(factions)), remorts_(std::move(remorts)),
      soulNodes_(std::move(soulNodes)), soulEdges_(std::move(soulEdges)),
      selected_(std::move(selectedSoulTalents)), variationCounts_(std::move(variationCounts)),
      growthCount_(growthCount), soulGraphVersion_(soulGraphVersion), soulMaxLevel_(soulMaxLevel),
      soulMinLevel_(soulMinLevel), soulRerollPrice_(soulRerollPrice) {
    std::map<std::int64_t, std::size_t> reserved;
    std::size_t index = 0;
    for (const auto& remort : remorts_) {
        const auto id = remort.avatarServerId;
        if (id >= -kMaxRemortSwitchId && id <= kMaxRemortSwitchId)
            reserved.try_emplace(id, index);
        ++index;
    }
    // Preserve fixture IDs that round-trip as Lua numbers. Assign aliases to
    // the others and to duplicate IDs from fixtures that omit the ID field.
    remortSwitchIds_.reserve(remorts_.size());
    std::int64_t alias = 1;
    for (const auto& remort : remorts_) {
        const auto found = reserved.find(remort.avatarServerId);
        if (found != reserved.end() && found->second == remortSwitchIds_.size()) {
            remortSwitchIds_.push_back(found->first);
        } else {
            while (reserved.contains(alias))
                ++alias;
            remortSwitchIds_.push_back(alias++);
        }
    }
}

const FixtureRaceClass* ChargenWorld::raceClass(int faction, int race, int classAt) const {
    const FixtureChargenRace* const one = ChargenWorld::race(faction, race);
    return one == nullptr ? nullptr : atOrNull(one->classes, classAt);
}

const FixtureChargenRace* ChargenWorld::race(int faction, int race) const {
    const FixtureChargenFaction* const side = atOrNull(factions_, faction);
    return side == nullptr ? nullptr : atOrNull(side->races, race);
}

const FixtureRemort* ChargenWorld::activeRemort() const {
    const auto at = std::ranges::find(remorts_, true, &FixtureRemort::active);
    return at == remorts_.end() ? nullptr : &*at;
}

const FixtureRemort* ChargenWorld::remortNamed(const QString& name) const {
    const auto at = std::ranges::find(remorts_, name, &FixtureRemort::name);
    return at == remorts_.end() ? nullptr : &*at;
}

bool ChargenWorld::saveRemort(FixtureRemort character,
                              std::map<SceneRole, FixtureAppearance> appearance, int petIndex,
                              std::optional<std::int64_t> resetId) {
    if (character.name.trimmed().isEmpty())
        return false;
    const auto* duplicate = remortNamed(character.name);
    std::int64_t id = 1;
    if (resetId) {
        id = *resetId;
        const auto position = std::ranges::find(remortSwitchIds_, id);
        if (position == remortSwitchIds_.end())
            return false;
        auto& current = remorts_.at(static_cast<std::size_t>(position - remortSwitchIds_.begin()));
        if (current.primary || (duplicate != nullptr && duplicate != &current))
            return false;
        current.name = character.name;
        current.sysClassName = character.sysClassName;
        current.sysRaceName = character.sysRaceName;
        if (current.active) {
            appearance_ = appearance;
            petIndex_ = petIndex;
        }
    } else {
        if (duplicate != nullptr)
            return false;
        while (std::ranges::contains(remortSwitchIds_, id))
            ++id;
        character.avatarServerId = id;
        remortSwitchIds_.push_back(id);
        remorts_.push_back(std::move(character));
    }
    remortLooks_.insert_or_assign(id,
                                  Look{.characters = std::move(appearance), .petIndex = petIndex});
    return true;
}

// Exactly one character is active at a time -- it is the one being played, and
// two of them would mean the account is in two bodies at once.
bool ChargenWorld::switchTo(std::int64_t id, RemortVisibility visibility) {
    const auto at = std::ranges::find(remortSwitchIds_, id);
    if (at == remortSwitchIds_.end())
        return false;
    auto& wanted = remorts_.at(static_cast<std::size_t>(at - remortSwitchIds_.begin()));
    if (wanted.active)
        return false;
    for (const auto& [index, one] : std::views::enumerate(remorts_))
        if (one.active)
            remortLooks_.insert_or_assign(remortSwitchId(static_cast<std::size_t>(index)),
                                          Look{.characters = appearance_, .petIndex = petIndex_});
    if (const auto look = remortLooks_.find(id); look != remortLooks_.end()) {
        appearance_ = look->second.characters;
        petIndex_ = look->second.petIndex;
    }
    for (FixtureRemort& one : remorts_)
        one.active = &one == &wanted;
    wanted.anonymous = visibility == RemortVisibility::Anonymous && !wanted.primary;
    return true;
}

bool ChargenWorld::selectSoulTalents(const std::vector<int>& talents) {
    // Only nodes the graph actually has: a selection naming a node nobody drew
    // would make a panel highlight nothing and look like a bug in the addon.
    std::vector<int> kept;
    for (const int wanted : talents)
        if (std::ranges::any_of(soulNodes_,
                                [wanted](const FixtureSoulNode& node) { return node.id == wanted; }))
            kept.push_back(wanted);
    std::ranges::sort(kept);
    const auto duplicates = std::ranges::unique(kept);
    kept.erase(duplicates.begin(), duplicates.end());
    if (kept == selected_)
        return false;
    selected_ = std::move(kept);
    return true;
}

// A reroll clears the selection back to the start nodes, which is what makes it
// different from clearing it: a soul with no start node selected is a soul the
// player cannot build from.
bool ChargenWorld::rerollSoulTalents() {
    std::vector<int> starts;
    for (const FixtureSoulNode& node : soulNodes_)
        if (node.start)
            starts.push_back(node.id);
    if (starts == selected_)
        return false;
    selected_ = std::move(starts);
    return true;
}

const ChargenWorld::SceneFigure* ChargenWorld::figure(SceneRole role) const {
    const auto at = figures_.find(role);
    return at == figures_.end() ? nullptr : &at->second;
}

ChargenWorld::SceneFigure* ChargenWorld::figure(SceneRole role) {
    const auto at = figures_.find(role);
    return at == figures_.end() ? nullptr : &at->second;
}

// Far -> Middle -> Face -> Far. A cycle rather than a flip, because the docs ask
// two separate questions (IsZoomOnFace, IsZoomOnFar) and a flip could not have
// a state where both answer false.
void ChargenWorld::toggleZoom() {
    if (!zoomEnabled())
        return;
    switch (zoom_) {
        case ChargenZoom::Far:    zoom_ = ChargenZoom::Middle; break;
        case ChargenZoom::Middle: zoom_ = ChargenZoom::Face;   break;
        case ChargenZoom::Face:   zoom_ = ChargenZoom::Far;    break;
    }
}

void ChargenWorld::setCameraPath(QString path, QString target, double delaySeconds) {
    cameraPath_ = std::move(path);
    cameraTargetPath_ = std::move(target);
    cameraDelay_ = std::max(0.0, delaySeconds);
}

void ChargenWorld::setScene(QString name) {
    sceneName_ = std::move(name);
    // A new scene starts empty: whoever was standing on the old one is not on
    // this one, and leaving them would let GetSceneAvatarInfo name figures that
    // belong to a scene that is gone.
    removeSceneAvatar();
}

void ChargenWorld::removeScene() {
    sceneName_.clear();
    removeSceneAvatar();
    cameraPath_.clear();
    cameraTargetPath_.clear();
    cameraDelay_ = 0.0;
}

void ChargenWorld::setSceneAvatar(std::optional<int> avatarServerId, SceneCast cast) {
    if (!hasScene())
        return; // nothing to stand on
    figures_.clear();
    sceneAvatar_ = avatarServerId;
    figures_[SceneRole::Primary] = SceneFigure{};
    figures_[SceneRole::Pet] = SceneFigure{};
    if (cast == SceneCast::Trio) {
        figures_[SceneRole::Trio2] = SceneFigure{};
        figures_[SceneRole::Trio3] = SceneFigure{};
    }
    // Zoom cannot stay on a face that is no longer there, and a fresh cast is
    // looked at from the middle.
    zoom_ = ChargenZoom::Middle;
}

void ChargenWorld::removeSceneAvatar() {
    figures_.clear();
    sceneAvatar_.reset();
    zoom_ = ChargenZoom::Middle;
}

const FixtureAppearance* ChargenWorld::appearanceOf(SceneRole role) const {
    const auto found = appearance_.find(role);
    return found == appearance_.end() ? nullptr : &found->second;
}

void ChargenWorld::loadAppearance(std::map<SceneRole, FixtureAppearance> appearance,
                                  int petIndex, FixtureChangeRoomCosts costs) {
    appearance_ = std::move(appearance);
    petIndex_ = petIndex;
    costs_ = std::move(costs);
}

bool ChargenWorld::applyAppearance(SceneRole role, const std::map<QString, int>& variations,
                                   std::optional<int> sex) {
    const auto found = appearance_.find(role);
    if (found == appearance_.end())
        return false;
    bool moved = false;
    if (sex.has_value() && found->second.sex != *sex) {
        found->second.sex = *sex;
        moved = true;
    }
    for (const auto& [key, value] : variations) {
        // Only the keys the character already has: a hairdresser cannot give a
        // face to a race whose template does not offer one, and inventing the
        // key would make GetPlayerIndexes report a variation nothing draws.
        const auto slot = found->second.variations.find(key);
        if (slot == found->second.variations.end() || slot->second == value)
            continue;
        slot->second = value;
        moved = true;
    }
    return moved;
}

} // namespace aoui::emu
