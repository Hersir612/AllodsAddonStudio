#pragma once

// The hangar and the astral: the ships a player owns, the devices bolted to
// them, and the sector one is flying through.
//
// One domain rather than four files, because the four libraries the docs split
// this across are four views of the same thing: `hangar` is the ship at rest,
// `transport` the same ship in flight, `device` what is bolted to it, and
// `astral` where it is. A device asked for its transport has to answer with the
// ship the hangar listed, and splitting the state would make that a lookup
// between two models rather than a field.

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "emu/world_astral.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

// "type: number (enum USDEV_*)" -- what a usable device does, in the docs'
// order and with the docs' spelling (USDEV_SCANER has one N in the client, and
// the engines are split horizontal/vertical). The names travel with the values
// because the world reports one and declares the globals a script compares
// against.
//
// This list was six invented names before, which put USDEV_SHIELD at 2 where
// the client has it at 14 -- and ShipControlZ builds a widget name out of the
// number, so the mismatch asked its form for a child that was never authored.
enum class UsableDevice : std::uint8_t {
    NotUsable, Usable, BeamCannon, Cannon, EngineHorizontal, EngineVertical, Navigator, Reactor,
    RemoteRudder, RemoteEngineVertical, Repair, Rudder, Scaner, Visual, Shield,
};

// "side: number(enum SHIP_SIDE_...)" -- which face of the hull a slot is on, in
// the docs' order. Declared for the same reason every other reported family is:
// ShipControlZ builds a widget name out of this number, so a wall-minted 448
// does not merely compare wrong, it asks the form for a child nothing named.
enum class ShipSide : std::uint8_t { None, General, Front, Rear, Left, Right };

inline constexpr std::array<const char*, 6> kShipSideNames{
    "SHIP_SIDE_NONE", "SHIP_SIDE_GENERAL", "SHIP_SIDE_FRONT",
    "SHIP_SIDE_REAR", "SHIP_SIDE_LEFT",    "SHIP_SIDE_RIGHT"};
static_assert(reflect::namesCoverEnum<ShipSide>(kShipSideNames), "one name per enumerator");

// "markers ... каждый отдельный маркер ... с ключом, являющимся одним из
// элементов ENUM_ShipInfoMarker_..." -- a NUMERIC enum, so the key is the
// constant's value and not its name, and the value under it is always true.
// Two markers and no more: the docs name exactly these, and both are about
// lending a ship to a best friend.
enum class ShipMarker : std::uint8_t { BorrowedFromBestFriend, LentToBestFriend };

inline constexpr std::array<const char*, 2> kShipMarkerNames{
    "ENUM_ShipInfoMarker_BorrowedFromBestFriend", "ENUM_ShipInfoMarker_LentToBestFriend"};
static_assert(reflect::namesCoverEnum<ShipMarker>(kShipMarkerNames), "one name per enumerator");

// "sysNameErrorKind: string (enum \"ENUM_InvalidNameKind_...\")" -- why a name
// was refused. A TEXT enum: the client sends the name itself, not a number, so
// these are compared as strings and never declared as globals.
inline constexpr const char* kNameAccepted = "ENUM_InvalidNameKind_None";
inline constexpr const char* kNameTooShort = "ENUM_InvalidNameKind_InvalidLength";

inline constexpr std::array<const char*, 15> kUsableDeviceNames{
    "USDEV_NOT_USABLE_DEVICE", "USDEV_USABLE_DEVICE",  "USDEV_BEAM_CANNON",
    "USDEV_CANNON",            "USDEV_ENGINE_HORIZONTAL", "USDEV_ENGINE_VERTICAL",
    "USDEV_NAVIGATOR",         "USDEV_REACTOR",        "USDEV_REMOTE_RUDDER",
    "USDEV_REMOTE_ENGINE_VERTICAL", "USDEV_REPAIR",    "USDEV_RUDDER",
    "USDEV_SCANER",            "USDEV_VISUAL",         "USDEV_SHIELD"};
static_assert(reflect::namesCoverEnum<UsableDevice>(kUsableDeviceNames), "one name per enumerator");

// One thing a device can be told to do -- "например выстрел из пушки".
//
// A device with no actions is one the client draws no buttons for, which is
// what device.GetUsableDeviceInfo reports as actionsCount == 0.
struct FixtureDeviceAction {
    QString name;
    QString description; // ValuedText
    QString imageSysName;
    // "доступность. Можно ли В ПРИНЦИПЕ использовать это действие сейчас" --
    // false for the ones the ship's situation rules out, which is a state an
    // addon greys a button for rather than hides it.
    bool enabled = true;
    // "цена действия в эманациях, ЕСЛИ ОНИ ТРЕБУЮТСЯ" -- zero means free, and
    // the field is absent then.
    int cost = 0;
    // "требует ли действие указания точки на местности, ЕСЛИ ТРЕБУЕТ, то
    // заданы следующие параметры" -- so the three below belong to the flag and
    // mean nothing without it.
    bool pointed = false;
    double radius = 0.0;
    double range = 0.0;
    double minRange = 0.0;
};

// A mount point survives a refit; the ObjectId of its equipment does not.
struct ShipDeviceRef {
    std::size_t ship{};
    std::size_t device{};
    std::uint64_t generation{};
    [[nodiscard]] friend auto operator<=>(ShipDeviceRef, ShipDeviceRef) = default;
};

struct FixtureShipDevice {
    // Runtime state of a ship's mount point, never read from fixture JSON.
    std::uint64_t generation = 0;
    bool mounted = true;
    int maxHealth = 100;
    int health = 100;
    QString name{};
    QString description{};
    double mass = 0.0;
    int count = 1;
    // Which slot of the ship it sits in, and what it does when used. A device
    // with no usable type is passive armour rather than something with a
    // trigger, and device.IsUsable says so.
    //
    // The slot is a PAIR: which face of the hull, and the index within that
    // face. ShipControlZ concatenates the two into a widget name, so they are
    // separate fields rather than one number -- collapsing them would make the
    // pair unrecoverable and the name wrong.
    int slot = 0; // interfaceSlot
    QString side = QStringLiteral("SHIP_SIDE_GENERAL");
    // "sysSlotType: string (enum SlotName) - отладочное имя слота" -- the
    // engine's own name for the mount point.
    QString sysSlotType{};
    std::optional<UsableDevice> usable{};
    std::int64_t cooldownMs = 0;
    bool offline = false;
    // What hangar.GetDeviceInfo reports beside the name: a device is an item as
    // much as it is a machine, so it carries the item family's quality and the
    // hangar's own category. `count` above is part of the same record -- the
    // hangar stores several of a kind, and a ship carries exactly one.
    int quality = 0; // ITEM_QUALITY_...
    int techLevel = 1;
    QString category{};
    QString sysCategoryName{};
    QString sysDebugName{};
    QString imageSysName{};
    // What it can be told to do, and which of those is running.
    std::vector<FixtureDeviceAction> actions{};
    std::optional<std::size_t> activeAction{};
    // Who is at it right now, by roster name. Empty is nobody, which is what
    // device.IsInUse answers false to.
    QString usedBy{};
    // A cannon's target WHILE A SHOT IS IN THE AIR, by roster name: "цель
    // становится известна в момент выстрела и доступна только во время полёта
    // снаряда", so an idle gun has none and that is not a gap.
    QString cannonTarget{};
    // The item bolted into it, by item sysName.
    QString installedItem{};
    // A shield that is coming back up.
    bool shieldRegenerating = false;
};

// One slot of the visual customization, and what is standing in it.
//
// Two devices rather than one: the docs keep `currentDeviceId` (what the slot
// shows while the player is choosing) apart from `initialDeviceId` (what is
// really bolted on), and RevertCustomization exists precisely because the two
// can differ. Collapsing them would leave nothing for it to revert to.
struct FixtureCustomizationSlot {
    QString sysName; // ENUM_Slot_...
    std::optional<std::size_t> currentDevice;
    std::optional<std::size_t> initialDevice;
    int cost = 0;
    // Which of the hangar's devices fit here. Indices into FixtureHangar::devices.
    std::vector<std::size_t> devices;
};

// An entry of hangar.GetAllowedDeviceTypes: a device the hangar will sell, and
// what it wants for it. "amount ... в валюте, если есть currencyId, или в меди".
struct FixtureAllowedDevice {
    std::size_t device = 0;
    QString currency; // empty when the price is in copper
    int amount = 0;
};

// "nil or table - если прогрес был запрошен" -- a ship being built or repaired
// in the hangar. Absent until the player has asked the NPC, which is what
// `known` says: a progress nobody asked for is nil rather than zero percent.
struct FixtureShipProgress {
    bool known = false;
    int percent = 0;
    int days = 0;
    int hours = 0;
    int minutes = 0;
    int seconds = 0;
};

// The slot being replaced, while the hangar is in replace mode. Everything
// about RemoveDevice/ReplaceDevice is relative to it -- the docs say so in
// every one of those cards ("находясь в ангаре в режиме замены") -- so the mode
// is state rather than an argument each of them takes.
struct FixtureReplaceMode {
    bool active = false;
    std::size_t shipDevice = 0; // which device of the active ship is being replaced
    std::vector<std::size_t> devices; // what the hangar offers for it
    bool canRemove = false;
};

struct FixtureShip {
    QString name;
    QString hullName;
    QString hullDescription;
    QString skinName;
    int techLevel = 1;
    int quality = 0;
    int gearScore = 0;
    bool enhanced = false;
    // In flight, and therefore what transport.* answers about. Exactly one ship
    // may be active; the rest sit in the hangar.
    bool active = false;
    // The hull and the skin it wears, by resource name. Both are ResourceIds in
    // the docs (VisualShipId, ShipSkinId) rather than objects, which is why a
    // name is enough: the same hull on two ships is one resource.
    QString hullSysName;
    QString skinSysName;
    QString cannonVisualType; // ENUM_CANNON_VISUAL_TYPE_..., a property of the hull
    // "isSummoned: boolean - true, если корабль был уже вызван". Distinct from
    // `active`: a ship can have been summoned into the hangar without being the
    // one in flight.
    bool summoned = false;
    // The two markers. Borrowed and lent are opposite ends of the same loan, so
    // no ship is ever both.
    bool borrowed = false;
    bool lent = false;
    int energy = 0;
    int energyLimit = 100;
    double energyChangeRate = 0.0;
    int health = 0;
    int healthMaximum = 0;
    int shieldStrength = 0;
    double mass = 0.0;
    double horizontalSpeed = 0.0;
    double verticalSpeed = 0.0;
    double angularSpeed = 0.0;
    double posX = 0.0;
    double posY = 0.0;
    double posZ = 0.0;
    double direction = 0.0;
    std::vector<FixtureShipDevice> devices;
};

struct FixtureHangar {
    bool exists = false;
    std::vector<FixtureShip> ships;
    FixtureAstral astral;
    // ---- the shipyard: what the hangar holds beside the ships ----
    //
    // "Возможно получить только после разговора с НПС в ангаре" runs through
    // half these cards, and it is why each list is separately present or
    // absent: a hangar nobody has talked to answers an empty list, not a wrong
    // one.
    std::vector<FixtureShipDevice> devices;
    // NB not `slots`: that is a Qt macro, and a member called it turns into
    // "declaration does not declare anything" with no mention of Qt anywhere.
    std::vector<FixtureCustomizationSlot> customizationSlots;
    std::vector<FixtureAllowedDevice> allowed;
    FixtureReplaceMode replacing;
    QString customizationCurrency;
    // "количество эманации транспортного средства" -- what a ship's crew spends
    // on its devices' actions. A hangar-wide number rather than a per-ship one:
    // only the ship the avatar is flying is ever asked, and the avatar is the
    // crew of exactly one.
    int insight = 0;
    bool canCustomize = false;
    // Whether the player is inside the customization scene right now. Distinct
    // from canCustomize: the acts are refused outside it, and the slot lists
    // are "возможно получить только после начала процесса кастомизации".
    bool customizing = false;
    FixtureShipProgress build;
    FixtureShipProgress repair;
    // How much one accepted repair tick advances the work. Named by the fixture
    // because nothing in the docs fixes it and RepairReply is measured in ticks.
    int repairTickPercent = 0;
    // The hulls and skins the active ship may switch to, by resource name.
    QStringList hulls;
    QStringList skins;
    // The stem of hangar.GetRandomName: "имя-число ... имя зависит от фракции".
    QString randomNameStem;
    int randomNameCounter = 0;
    bool canLendShip = false;
    // The spells the shipyard reports for its own actions. Each is a resource
    // name; an empty one is a spell this run has no information about, which is
    // the documented nil.
    QString summonSpell;
    QString unsummonSpell;
    QString lendSpell;
    QString returnLendedSpell;
    QString takeAwaySpell;
    QString switchHullSpell;
    QString switchSkinSpell;
    // The device being previewed before purchase, if any.
    std::optional<std::size_t> previewed;
};

class ShipWorld {
public:
    explicit ShipWorld(FixtureHangar hangar) : hangar_(std::move(hangar)) {}

    [[nodiscard]] const FixtureHangar& hangar() const { return hangar_; }
    [[nodiscard]] std::size_t count() const { return hangar_.ships.size(); }

    // Place in the list is the identity an ObjectId carries, as everywhere else
    // here: nothing removes a ship from the middle.
    [[nodiscard]] const FixtureShip* at(std::size_t index) const {
        return atOrNull(hangar_.ships, index);
    }
    [[nodiscard]] FixtureShip* at(std::size_t index) {
        return atOrNull(hangar_.ships, index);
    }

    [[nodiscard]] std::optional<ShipDeviceRef> mountedId(std::size_t ship, std::size_t slot) const {
        const auto* hull = at(ship);
        const auto* device = hull != nullptr ? atOrNull(hull->devices, slot) : nullptr;
        if (device == nullptr || !device->mounted)
            return std::nullopt;
        return ShipDeviceRef{.ship = ship, .device = slot, .generation = device->generation};
    }

    [[nodiscard]] auto* mountedDevice(this auto& self, ShipDeviceRef ref) {
        auto* hull = self.at(ref.ship);
        auto* device = hull != nullptr ? atOrNull(hull->devices, ref.device) : nullptr;
        return device != nullptr && device->mounted && device->generation == ref.generation
                   ? device
                   : nullptr;
    }

    // The one in flight, if any.
    [[nodiscard]] std::optional<std::size_t> active() const;

    // The same ship reached rather than numbered. Every writer below acts on
    // "the ship in the sky" and wants the ship, not its place in the list; an
    // index handed back only to be subscripted again is one more place for the
    // bound to be got wrong.
    [[nodiscard]] FixtureShip* flying() {
        const std::optional<std::size_t> which = active();
        return which.has_value() ? at(*which) : nullptr;
    }

    // Summons a ship out of the hangar, or puts the active one away. Exactly
    // one may fly, so summoning another lands the first -- which is what the
    // client does rather than refusing.
    [[nodiscard]] bool summon(std::optional<std::size_t> which);

    // Renames a ship. Refused for a name the client would not accept, which is
    // an empty one: everything else is the server's business.
    [[nodiscard]] bool rename(std::size_t which, const QString& name);

    // ---- the shipyard ----

    [[nodiscard]] FixtureHangar& yard() { return hangar_; }

    // The device the hangar stores at `index`, or null past the end.
    [[nodiscard]] const FixtureShipDevice* deviceInHangar(std::size_t index) const {
        return atOrNull(hangar_.devices, index);
    }
    [[nodiscard]] const FixtureCustomizationSlot* slot(std::size_t index) const {
        return atOrNull(hangar_.customizationSlots, index);
    }

    // Stands `device` in `slot`, or empties it. Refused when the hangar is not
    // in customization at all, or when the device does not fit this slot --
    // GetCustomizationSlotDevices is the list of what does, and a writer that
    // ignored it would let a sail be bolted where an emblem goes.
    [[nodiscard]] bool changeSlotCustomization(std::size_t slot,
                                               std::optional<std::size_t> device);
    // Makes every slot's current choice its real one, or throws the choices
    // away. Both answer false when nothing was being customized.
    [[nodiscard]] bool applyCustomization();
    [[nodiscard]] bool revertCustomization();

    // Swaps the active ship's hull or skin for one of the available ones.
    // Refused for a name that is not on the list, which is the whole point of
    // there being a list.
    [[nodiscard]] bool switchHull(const QString& sysName);
    [[nodiscard]] bool switchSkin(const QString& sysName);

    // Whether the hangar is offering this stored device for sale.
    [[nodiscard]] bool isOffered(std::size_t device) const;
    // Buys one of the devices the hangar offers, which is what makes it a
    // device the hangar STORES: the count goes up by one.
    [[nodiscard]] bool purchaseDevice(std::size_t device);
    [[nodiscard]] bool previewDevice(std::size_t device);
    void resetPreview() { hangar_.previewed.reset(); }
    // Throws `count` of a stored device away. Refused for more than are held:
    // the client has no negative pile.
    [[nodiscard]] bool removeDeviceFromHangar(std::size_t device, int count);

    // Replace mode: unbolt what is in the slot being replaced, or bolt one of
    // the offered devices into it.
    [[nodiscard]] bool removeDevice();
    [[nodiscard]] bool replaceDevice(std::size_t device);

    // Lends the active ship to a best friend, and takes it back. `lend` is
    // refused when the hangar says the avatar cannot, which is the fact
    // CanLendShip reports.
    [[nodiscard]] bool lendShip();
    [[nodiscard]] bool takeAwayShip(std::size_t ship);

    // Accepts or refuses a repair, and speeds it by `ticks`. Refused when
    // nothing is being repaired -- there is no question to answer then.
    [[nodiscard]] bool repairReply(bool positive, int ticks);

    // ---- the astral map ----

    [[nodiscard]] const FixtureAstral& astral() const { return hangar_.astral; }

    // Virtual time passed: the collapsing island's countdown comes down by
    // `deltaMs`, quietly and to a floor of zero -- the client polls it through
    // astral.GetIslandInfo, and zero at load means no collapse is running.
    void tickTimers(std::int64_t deltaMs) {
        if (deltaMs <= 0)
            return;
        int& remaining = hangar_.astral.island.collapseRemainingMs;
        if (remaining > 0)
            remaining = static_cast<int>(
                std::max<std::int64_t>(0, std::int64_t{remaining} - deltaMs));
    }

    // Which sector or point of interest carries this resource name. Names
    // rather than indices are what the fixture writes with, because an edge
    // regularly points at a sector written later in the file.
    [[nodiscard]] std::optional<std::size_t> sectorNamed(const QString& sysName) const;
    [[nodiscard]] std::optional<std::size_t> poiNamed(const QString& sysName) const;

    // Jumps to the point of interest at `poi`, which moves the ship to the
    // sector that holds it. Refused for a point the astrolabe will not jump to
    // -- "canJump: false ... нельзя прыгнуть к этой POI с помощью астролябии".
    [[nodiscard]] bool astrolabeJump(std::size_t poi);

    // The next generated name. Advances a counter rather than drawing a random
    // number: a run has to be able to repeat itself.
    [[nodiscard]] QString randomName();

private:
    FixtureHangar hangar_;
};

} // namespace aoui::emu
