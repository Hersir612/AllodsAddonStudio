#include "emu/world_ships.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>

#include "emu/indexing.h"

namespace aoui::emu {

std::optional<std::size_t> ShipWorld::active() const {
    for (const auto& [at, ship] : std::views::enumerate(hangar_.ships))
        if (ship.active)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

bool ShipWorld::summon(std::optional<std::size_t> which) {
    FixtureShip* const summoned = which.has_value() ? at(*which) : nullptr;
    if (which == active() || (which.has_value() && summoned == nullptr))
        return false;
    // One ship in the sky at a time. Landing the previous one is what the
    // client does when a second is summoned, rather than refusing the call.
    for (FixtureShip& ship : hangar_.ships)
        ship.active = false;
    if (summoned != nullptr) {
        summoned->active = true;
        summoned->summoned = true;
    }
    return true;
}

bool ShipWorld::rename(std::size_t which, const QString& name) {
    FixtureShip* const ship = at(which);
    if (ship == nullptr || name.isEmpty())
        return false;
    ship->name = name;
    return true;
}

// ---- the shipyard -----------------------------------------------------------

bool ShipWorld::changeSlotCustomization(std::size_t slot, std::optional<std::size_t> device) {
    FixtureCustomizationSlot* const which = atOrNull(hangar_.customizationSlots, slot);
    if (!hangar_.customizing || which == nullptr)
        return false;
    if (device.has_value() && !std::ranges::contains(which->devices, *device))
        return false;
    which->currentDevice = device;
    return true;
}

bool ShipWorld::applyCustomization() {
    if (!hangar_.customizing)
        return false;
    for (FixtureCustomizationSlot& slot : hangar_.customizationSlots)
        slot.initialDevice = slot.currentDevice;
    return true;
}

bool ShipWorld::revertCustomization() {
    if (!hangar_.customizing)
        return false;
    for (FixtureCustomizationSlot& slot : hangar_.customizationSlots)
        slot.currentDevice = slot.initialDevice;
    return true;
}

bool ShipWorld::switchHull(const QString& sysName) {
    FixtureShip* const ship = flying();
    if (ship == nullptr || !hangar_.hulls.contains(sysName))
        return false;
    ship->hullSysName = sysName;
    return true;
}

bool ShipWorld::switchSkin(const QString& sysName) {
    FixtureShip* const ship = flying();
    if (ship == nullptr || !hangar_.skins.contains(sysName))
        return false;
    ship->skinSysName = sysName;
    return true;
}

// Both of these take a device id and not a place on the offer list, because
// that is what the cards hand out: GetAllowedDeviceTypes reports `deviceId`,
// and the two writers take "идентификатор один из возвращенных" by it. The
// offer list is what makes a device buyable, so it is still consulted -- a
// device the hangar merely stores cannot be bought again.
bool ShipWorld::isOffered(std::size_t device) const {
    return std::ranges::any_of(hangar_.allowed, [device](const FixtureAllowedDevice& offer) {
        return offer.device == device;
    });
}

bool ShipWorld::purchaseDevice(std::size_t device) {
    FixtureShipDevice* const stored = atOrNull(hangar_.devices, device);
    if (stored == nullptr || !isOffered(device))
        return false;
    ++stored->count;
    // A bought device is no longer being looked at.
    hangar_.previewed.reset();
    return true;
}

bool ShipWorld::previewDevice(std::size_t device) {
    if (device >= hangar_.devices.size() || !isOffered(device))
        return false;
    hangar_.previewed = device;
    return true;
}

bool ShipWorld::removeDeviceFromHangar(std::size_t device, int count) {
    FixtureShipDevice* const stored = atOrNull(hangar_.devices, device);
    if (stored == nullptr || count <= 0 || count > stored->count)
        return false;
    stored->count -= count;
    return true;
}

bool ShipWorld::removeDevice() {
    FixtureShip* const ship = flying();
    if (!hangar_.replacing.active || !hangar_.replacing.canRemove || ship == nullptr)
        return false;
    FixtureShipDevice* const slot = atOrNull(ship->devices, hangar_.replacing.shipDevice);
    if (slot == nullptr)
        return false;
    // Unbolted rather than erased: a device's identity is its place in the
    // ship's list, and closing the hole would silently rename every device
    // after it. The slot stays, empty of anything usable.
    *slot = FixtureShipDevice{.generation = slot->generation,
                              .mounted = false,
                              .slot = slot->slot,
                              .side = slot->side,
                              .sysSlotType = slot->sysSlotType};
    hangar_.replacing.canRemove = false;
    return true;
}

bool ShipWorld::replaceDevice(std::size_t device) {
    FixtureShip* const ship = flying();
    if (!hangar_.replacing.active || ship == nullptr)
        return false;
    if (!std::ranges::contains(hangar_.replacing.devices, device))
        return false;
    const FixtureShipDevice* const stored = deviceInHangar(device);
    FixtureShipDevice* const slot = atOrNull(ship->devices, hangar_.replacing.shipDevice);
    if (stored == nullptr || slot == nullptr ||
        slot->generation == std::numeric_limits<std::uint64_t>::max())
        return false;
    // The mount point is the ship's and stays; everything about WHAT is bolted
    // to it comes from the hangar. A ship carries one of a kind, whatever the
    // pile it came from held.
    const int position = slot->slot;
    const QString side = slot->side;
    const QString mount = slot->sysSlotType;
    const auto nextGeneration = slot->generation + 1;
    *slot = *stored;
    slot->generation = nextGeneration;
    slot->count = 1;
    slot->slot = position;
    slot->side = side;
    slot->sysSlotType = mount;
    hangar_.replacing.canRemove = true;
    return true;
}

bool ShipWorld::lendShip() {
    FixtureShip* const ship = flying();
    if (!hangar_.canLendShip || ship == nullptr)
        return false;
    if (ship->lent || ship->borrowed)
        return false;
    ship->lent = true;
    // A lent ship is not one's own to fly.
    ship->active = false;
    hangar_.canLendShip = false;
    return true;
}

bool ShipWorld::takeAwayShip(std::size_t ship) {
    FixtureShip* const which = at(ship);
    if (which == nullptr || !which->lent)
        return false;
    which->lent = false;
    hangar_.canLendShip = true;
    return true;
}

bool ShipWorld::repairReply(bool positive, int ticks) {
    if (!hangar_.repair.known)
        return false;
    if (!positive) {
        // Refusing ends the question, and the repair stays where it was.
        hangar_.repair.known = false;
        return true;
    }
    const int advanced = hangar_.repair.percent + ticks * hangar_.repairTickPercent;
    hangar_.repair.percent = std::min(advanced, 100);
    return true;
}

// ---- the astral map ---------------------------------------------------------

std::optional<std::size_t> ShipWorld::sectorNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, sector] : std::views::enumerate(hangar_.astral.sectors))
        if (sector.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> ShipWorld::poiNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, point] : std::views::enumerate(hangar_.astral.pois))
        if (point.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

bool ShipWorld::astrolabeJump(std::size_t poi) {
    const FixtureAstralPoi* const point = atOrNull(hangar_.astral.pois, poi);
    if (point == nullptr || !point->canJump || !sectorNamed(point->sector).has_value())
        return false;
    hangar_.astral.sector = point->sector;
    hangar_.astral.inSector = true;
    hangar_.astral.inHub = false;
    // The jump is over the moment it lands: nothing is accelerating any more.
    hangar_.astral.astrolabe.target.clear();
    return true;
}

QString ShipWorld::randomName() {
    // "имя-число, например Касатка-2351". The number is generated, and a
    // generated number in a run that has to repeat itself is a counter: two
    // runs of one fixture must agree about every name they were offered.
    ++hangar_.randomNameCounter;
    constexpr int kFirstHullNumber = 1000;
    constexpr int kNumberStride = 451;
    const int number = kFirstHullNumber + hangar_.randomNameCounter * kNumberStride;
    return hangar_.randomNameStem + QStringLiteral("-") + QString::number(number);
}

} // namespace aoui::emu
