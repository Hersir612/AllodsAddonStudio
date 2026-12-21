#include "emu/host_ships.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] ShipWorld& shipsOf(lua_State* L) { return worldOf(L).ships(); }

[[nodiscard]] const FixtureShip* shipAt(lua_State* L, int at) {
    const std::optional<ShipRef> ref = objectIdShipAt(L, at);
    return ref.has_value() ? shipsOf(L).at(ref->ship) : nullptr;
}

// A device names its ship, so one lookup finds both.
struct FoundDevice {
    const FixtureShip* ship = nullptr;
    const FixtureShipDevice* device = nullptr;
    ShipDeviceRef ref;
};

[[nodiscard]] FoundDevice deviceAt(lua_State* L, int at) {
    const std::optional<ShipDeviceRef> ref = objectIdShipDeviceAt(L, at);
    if (!ref.has_value())
        return {};
    const FixtureShip* const ship = shipsOf(L).at(ref->ship);
    const FixtureShipDevice* const device = shipsOf(L).mountedDevice(*ref);
    if (device == nullptr)
        return {};
    return {.ship = ship, .device = device, .ref = *ref};
}

// The device the hangar STORES at this id, or null. Deliberately narrow: a
// ship's device answers nothing here, because the hangar's writers would then
// happily sell a cannon that is already bolted on.
[[nodiscard]] const FixtureShipDevice* storedDeviceAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdHangarAt(L, at, HangarList::Device);
    return which.has_value() ? shipsOf(L).deviceInHangar(*which) : nullptr;
}

[[nodiscard]] const FixtureCustomizationSlot* slotAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdHangarAt(L, at, HangarList::Slot);
    return which.has_value() ? shipsOf(L).slot(*which) : nullptr;
}

// ---- hangar.* --------------------------------------------------------------

// "список (индексированная числами от 1 таблица)".
int hangarGetShips(lua_State* L) {
    const ShipWorld& ships = shipsOf(L);
    lua_newtable(L);
    for (std::size_t at = 0; at < ships.count(); ++at) {
        pushShipId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int hangarGetActiveShip(lua_State* L) {
    const std::optional<std::size_t> active = shipsOf(L).active();
    if (!active.has_value())
        return 0;
    pushShipId(L, *active);
    return 1;
}

int hangarGetShipInfo(lua_State* L) {
    const std::optional<ShipRef> ref = objectIdShipAt(L, 1);
    const FixtureShip* const ship = ref.has_value() ? shipsOf(L).at(ref->ship) : nullptr;
    if (ship == nullptr)
        return 0;
    lua_newtable(L);
    pushShipId(L, ref->ship);
    lua_setfield(L, -2, "id");
    pushWString(L, ship->name);
    lua_setfield(L, -2, "name");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"techLevel", ship->techLevel},
             {"quality", ship->quality},
             {"gearScore", ship->gearScore}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, ship->enhanced ? 1 : 0);
    lua_setfield(L, -2, "isEnhanced");
    lua_pushboolean(L, ship->summoned ? 1 : 0);
    lua_setfield(L, -2, "isSummoned");
    lua_pushnumber(L, ship->mass);
    lua_setfield(L, -2, "mass");
    if (!ship->hullSysName.isEmpty()) {
        pushTextureId(L, nullptr, ship->hullSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    // "markers: table или nil ... с ключом, являющимся одним из элементов
    // ENUM_ShipInfoMarker_... и значением true". A NUMERIC enum, so the key is
    // the constant rather than its name -- and a ship nothing marks answers no
    // table at all, which is the documented nil.
    if (!ship->borrowed && !ship->lent)
        return 1;
    lua_newtable(L);
    for (const auto& [marked, marker] : std::initializer_list<std::pair<bool, ShipMarker>>{
             {ship->borrowed, ShipMarker::BorrowedFromBestFriend},
             {ship->lent, ShipMarker::LentToBestFriend}}) {
        if (!marked)
            continue;
        lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(marker)));
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "markers");
    return 1;
}

// "информация по устройству, находящемуся в ангаре" -- so the id may name
// either pile: one the hangar stores, or one bolted to a ship parked in it.
// The record is the same for both, which is why one reader answers for both;
// what differs is `count`, and a ship carries exactly one of whatever it wears.
int hangarGetDeviceInfo(lua_State* L) {
    const FoundDevice mounted = deviceAt(L, 1);
    const FixtureShipDevice* const device =
        mounted.device != nullptr ? mounted.device : storedDeviceAt(L, 1);
    if (device == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "id");
    pushWString(L, device->name);
    lua_setfield(L, -2, "name");
    // "description: ValuedText or nil - описание с подставленными текущими
    // значениями параметров" -- a ValuedText, not a WString.
    pushPlainValuedText(L, device->description);
    lua_setfield(L, -2, "description");
    lua_pushnumber(L, device->mass);
    lua_setfield(L, -2, "mass");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"count", device->count},
             {"quality", device->quality},
             {"techLevel", device->techLevel}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    // "type: number (enum USDEV_...)". A device with no usable type is passive
    // armour, and the family names that at zero rather than leaving it out.
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(
                           device->usable.value_or(UsableDevice::NotUsable))));
    lua_setfield(L, -2, "type");
    if (!device->imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, device->imageSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    // The last three are "or nil": a device the fixture said nothing about does
    // not belong to a category and has no debug name.
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"category", &device->category}}) {
        if (text->isEmpty())
            continue;
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"sysCategoryName", &device->sysCategoryName},
             {"sysDebugName", &device->sysDebugName}}) {
        if (text->isEmpty())
            continue;
        pushLuaText(L, *text);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The hangar has one catalogue of hulls and skins. Both lists change
// between nil and a table only when entering or leaving the active state.
void announceActiveShip(WorldHost& world, std::optional<std::size_t> previous) {
    const bool listsChanged = previous.has_value() != world.ships().active().has_value();
    world.announceShips();
    world.announceHangar("EVENT_HANGAR_ACTIVE_SHIP_CHANGED");
    world.announceHangar("EVENT_AVATAR_BINDED_TRANSPORT_CHANGED");
    if (listsChanged) {
        world.announceHangar("EVENT_HANGAR_ACTIVE_SHIP_HULLS_CHANGED");
        world.announceHangar("EVENT_HANGAR_ACTIVE_SHIP_SKINS_CHANGED");
    }
}

int hangarSummonShip(lua_State* L) {
    const std::optional<ShipRef> ref = objectIdShipAt(L, 1);
    if (!ref.has_value())
        return 0;
    worldOf(L).summonShip(ref->ship);
    return 0;
}

int hangarUnsummonShip(lua_State* L) {
    worldOf(L).summonShip(std::nullopt);
    return 0;
}

// "function Rename( name )" -- ONE argument, and the ship it renames is the
// avatar's transport rather than any ship named on the call. This took a ship
// id before, which meant every script that called it the documented way
// renamed nothing and was told nothing about it.
int hangarRename(lua_State* L) {
    const std::optional<QString> name = asText(L, 1);
    if (!name.has_value())
        return 0;
    ShipWorld& ships = shipsOf(L);
    const std::optional<std::size_t> flying = ships.active();
    const bool renamed = flying.has_value() && ships.rename(*flying, *name);
    // The reply comes either way: "в случае, если не удалось переименовать" is
    // an answer with success = false, not silence.
    worldOf(L).announceRenameReply(
        renamed, QString::fromLatin1(renamed ? kNameAccepted : kNameTooShort), *name);
    if (renamed) {
        worldOf(L).announceShips();
        worldOf(L).fireEvent(
            "EVENT_TRANSPORT_SHIP_INFO_CHANGED",
            EventPayload{}.set("objectId", SubjectRef{.subject = ShipRef{.ship = *flying}}));
    }
    return 0;
}


// ---- the shipyard ----------------------------------------------------------
//
// Everything under this line happens with the ship parked: buying and bolting
// devices, dressing the hull, watching a build or a repair tick down, and
// lending the whole thing to a friend. The hangar's own lists are what these
// answer with -- a device the hangar STORES is not the device bolted to a ship,
// and only the first can be bought, thrown away or stood in a slot.

void pushShipResource(lua_State* L, ResourceKind kind, const QString& sysName,
                      const QString& cannonVisualType = QString()) {
    ResourceInfo info{.name = sysName, .sysName = sysName, .sysCannonVisualType = cannonVisualType};
    if (kind == ResourceKind::VisualShip || kind == ResourceKind::ShipSkin) {
        // Either the active appearance or the catalogue can intern this id first.
        info.imageSysName = sysName.toStdString();
        for (const auto& ship : shipsOf(L).hangar().ships) {
            if (kind == ResourceKind::VisualShip && ship.hullSysName == sysName) {
                if (!ship.hullName.isEmpty())
                    info.name = ship.hullName;
                info.description = ship.hullDescription;
                info.sysCannonVisualType = ship.cannonVisualType;
                break;
            }
            if (kind == ResourceKind::ShipSkin && ship.skinSysName == sysName) {
                if (!ship.skinName.isEmpty())
                    info.name = ship.skinName;
                break;
            }
        }
    }
    pushResourceId(L, kind, worldOf(L).resources().intern(kind, sysName, std::move(info)));
}

// A spell the shipyard reports for one of its own acts. "nil если нет
// информации" -- a run that was told no spell name says so by not answering.
int pushHangarSpell(lua_State* L, const QString& sysName) {
    if (sysName.isEmpty())
        return 0;
    pushShipResource(L, ResourceKind::Spell, sysName);
    return 1;
}

template <QString FixtureHangar::* Field>
int hangarSpell(lua_State* L) {
    return pushHangarSpell(L, shipsOf(L).hangar().*Field);
}

// "table[1] of ObjectId - таблица идентификаторов устройств" -- what the hangar
// holds, which is a different pile from what is bolted to the ship in the sky.
int hangarGetHangarDevices(lua_State* L) {
    const ShipWorld& ships = shipsOf(L);
    lua_newtable(L);
    for (std::size_t at = 0; at < ships.hangar().devices.size(); ++at) {
        pushHangarId(L, HangarList::Device, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "устройств ... которые можно поставить в определенный слот ... Возможно
// получить только после запроса у требуемого слота" -- the offer that belongs
// to the slot currently being replaced, and nothing when none is.
int hangarGetSlotDevices(lua_State* L) {
    const FixtureReplaceMode& replacing = shipsOf(L).hangar().replacing;
    lua_newtable(L);
    if (!replacing.active)
        return 1;
    for (const auto& [at, device] : std::views::enumerate(replacing.devices)) {
        pushHangarId(L, HangarList::Device, device);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "индексированный с 1 список устройств для продажи ... deviceId, currencyId,
// amount". The currency is absent when the price is in copper, which is what
// "currencyId ... Иначе стоимость выражена в меди" asks for.
int hangarGetAllowedDeviceTypes(lua_State* L) {
    const FixtureHangar& hangar = shipsOf(L).hangar();
    lua_newtable(L);
    for (const auto& [at, offer] : std::views::enumerate(hangar.allowed)) {
        lua_newtable(L);
        pushHangarId(L, HangarList::Device, offer.device);
        lua_setfield(L, -2, "deviceId");
        if (!offer.currency.isEmpty()) {
            pushShipResource(L, ResourceKind::Currency, offer.currency);
            lua_setfield(L, -2, "currencyId");
        }
        lua_pushinteger(L, offer.amount);
        lua_setfield(L, -2, "amount");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// The hull and the skin of the ship in flight, as resources. Absent when
// nothing is flying, which is the documented "если активного корабля нет, то nil".
template <QString FixtureShip::* Field, ResourceKind Kind>
int hangarActiveAppearance(lua_State* L) {
    const ShipWorld& ships = shipsOf(L);
    const std::optional<std::size_t> flying = ships.active();
    if (!flying.has_value())
        return 0;
    const FixtureShip& ship = *ships.at(*flying);
    if ((ship.*Field).isEmpty())
        return 0;
    pushShipResource(L, Kind, ship.*Field,
                     Kind == ResourceKind::VisualShip ? ship.cannonVisualType : QString());
    return 1;
}

template <QStringList FixtureHangar::* Field, ResourceKind Kind>
int hangarAvailableAppearance(lua_State* L) {
    const ShipWorld& ships = shipsOf(L);
    if (!ships.active().has_value())
        return 0;
    const QStringList& names = ships.hangar().*Field;
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(names)) {
        pushShipResource(L, Kind, name);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "table or nil - если ... имеет правильный тип" -- the record behind a hull or
// a skin id. The resource carries it, so this is the resource's own GetInfo
// under another name, which is exactly what the client does.
template <ResourceKind Kind>
int hangarAppearanceInfo(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, Kind);
    if (resource == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, resource->name);
    lua_setfield(L, -2, "name");
    pushWString(L, resource->description);
    lua_setfield(L, -2, "description");
    if (!resource->imageSysName.empty()) {
        pushTextureId(L, resource->image, resource->imageSysName);
        lua_setfield(L, -2, "image");
    }
    return 1;
}

int hangarSwitchShipMasterHull(lua_State* L) {
    const ResourceInfo* const hull = resourceIdAt(L, 1, ResourceKind::VisualShip);
    if (hull == nullptr || !shipsOf(L).switchHull(hull->sysName))
        return 0;
    worldOf(L).announceHangar("EVENT_HANGAR_ACTIVE_HULL_CHANGED");
    return 0;
}

int hangarSwitchShipSkin(lua_State* L) {
    const ResourceInfo* const skin = resourceIdAt(L, 1, ResourceKind::ShipSkin);
    if (skin == nullptr || !shipsOf(L).switchSkin(skin->sysName))
        return 0;
    worldOf(L).announceHangar("EVENT_HANGAR_ACTIVE_SKIN_CHANGED");
    return 0;
}

// ---- the visual customization ----

int hangarCanCustomize(lua_State* L) {
    lua_pushboolean(L, shipsOf(L).hangar().canCustomize ? 1 : 0);
    return 1;
}

int hangarGetCustomizationSlots(lua_State* L) {
    const FixtureHangar& hangar = shipsOf(L).hangar();
    lua_newtable(L);
    if (!hangar.customizing)
        return 1;
    for (std::size_t at = 0; at < hangar.customizationSlots.size(); ++at) {
        pushHangarId(L, HangarList::Slot, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int hangarGetCustomizationSlotInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdHangarAt(L, 1, HangarList::Slot);
    const FixtureCustomizationSlot* const slot = slotAt(L, 1);
    if (slot == nullptr)
        return 0;
    lua_newtable(L);
    pushHangarId(L, HangarList::Slot, *which);
    lua_setfield(L, -2, "id");
    pushLuaText(L, slot->sysName);
    lua_setfield(L, -2, "sysName");
    for (const auto& [key, device] : std::initializer_list<
             std::pair<const char*, std::optional<std::size_t>>>{
             {"currentDeviceId", slot->currentDevice},
             {"initialDeviceId", slot->initialDevice}}) {
        if (!device.has_value())
            continue;
        pushHangarId(L, HangarList::Device, *device);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int hangarGetCustomizationSlotDevices(lua_State* L) {
    const FixtureCustomizationSlot* const slot = slotAt(L, 1);
    lua_newtable(L);
    if (slot == nullptr)
        return 1;
    for (const auto& [at, device] : std::views::enumerate(slot->devices)) {
        pushHangarId(L, HangarList::Device, device);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// "number - сколько стоит". A slot nothing names costs nothing, and the card
// types the answer as a number rather than "number or nil".
int hangarGetCustomizationCost(lua_State* L) {
    const FixtureCustomizationSlot* const slot = slotAt(L, 1);
    lua_pushinteger(L, slot == nullptr ? 0 : slot->cost);
    return 1;
}

int hangarGetCustomizationCurrency(lua_State* L) {
    const QString& currency = shipsOf(L).hangar().customizationCurrency;
    if (currency.isEmpty())
        return 0;
    pushShipResource(L, ResourceKind::Currency, currency);
    return 1;
}

// "deviceId: ObjectId or nil - ... или nil, если надо снять устройства с этого
// слота" -- so a missing second argument is an instruction, not an omission.
int hangarChangeSlotCustomization(lua_State* L) {
    const std::optional<std::size_t> slot = objectIdHangarAt(L, 1, HangarList::Slot);
    if (!slot.has_value())
        return 0;
    const std::optional<std::size_t> device = objectIdHangarAt(L, 2, HangarList::Device);
    if (!shipsOf(L).changeSlotCustomization(*slot, device))
        return 0;
    worldOf(L).announceHangar("EVENT_SHIP_CUSTOMIZING_CHANGED");
    return 0;
}

enum class Customization : std::uint8_t { Apply, Revert };

template <Customization Which>
int hangarFinishCustomization(lua_State* L) {
    ShipWorld& ships = shipsOf(L);
    if (!(Which == Customization::Apply ? ships.applyCustomization()
                                        : ships.revertCustomization()))
        return 0;
    worldOf(L).announceHangar("EVENT_SHIP_CUSTOMIZING_FINISHED");
    return 0;
}

// ---- devices in the hangar ----

int hangarCanRemoveDevice(lua_State* L) {
    const FixtureReplaceMode& replacing = shipsOf(L).hangar().replacing;
    lua_pushboolean(L, replacing.active && replacing.canRemove ? 1 : 0);
    return 1;
}

int hangarRemoveDevice(lua_State* L) {
    worldOf(L).refitDevice(std::nullopt);
    return 0;
}

int hangarReplaceDevice(lua_State* L) {
    const std::optional<std::size_t> device = objectIdHangarAt(L, 1, HangarList::Device);
    if (device)
        worldOf(L).refitDevice(device);
    return 0;
}

int hangarPurchaseDevice(lua_State* L) {
    const std::optional<std::size_t> device = objectIdHangarAt(L, 1, HangarList::Device);
    if (!device.has_value() || !shipsOf(L).purchaseDevice(*device))
        return 0;
    worldOf(L).announceHangar("EVENT_HANGAR_DEVICES_RECEIVED");
    return 0;
}

int hangarPreviewPurchasedDevice(lua_State* L) {
    const std::optional<std::size_t> device = objectIdHangarAt(L, 1, HangarList::Device);
    if (device.has_value())
        static_cast<void>(shipsOf(L).previewDevice(*device));
    return 0;
}

int hangarResetDevicePreview(lua_State* L) {
    shipsOf(L).resetPreview();
    return 0;
}

int hangarRemoveDeviceFromHangar(lua_State* L) {
    const std::optional<std::size_t> device = objectIdHangarAt(L, 1, HangarList::Device);
    if (!device.has_value())
        return 0;
    if (!shipsOf(L).removeDeviceFromHangar(*device, indexArgument(L, 2)))
        return 0;
    worldOf(L).announceHangar("EVENT_HANGAR_DEVICES_RECEIVED");
    return 0;
}

// ---- building, repairing, lending ----

// "nil or table - если прогрес был запрошен ... percent, timeLeft{d,h,m,s}".
template <FixtureShipProgress FixtureHangar::* Field>
int hangarProgress(lua_State* L) {
    const FixtureShipProgress& progress = shipsOf(L).hangar().*Field;
    if (!progress.known)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, progress.percent);
    lua_setfield(L, -2, "percent");
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"d", progress.days},
             {"h", progress.hours},
             {"m", progress.minutes},
             {"s", progress.seconds}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "timeLeft");
    return 1;
}

int hangarRepairReply(lua_State* L) {
    const bool positive = lua_toboolean(L, 1) != 0;
    // The question precedes the reply. Sending it here would recursively
    // invoke any handler that answers the question.
    static_cast<void>(shipsOf(L).repairReply(positive, indexArgument(L, 2)));
    return 0;
}

int hangarCanLendShip(lua_State* L) {
    lua_pushboolean(L, shipsOf(L).hangar().canLendShip ? 1 : 0);
    return 1;
}

// "friendId: ObjectId - ... тот, который выдаёт social.GetFriendList()". The
// friend is checked and then not kept: this world models the loan on the SHIP
// (the ship is lent, and its marker says so), because that is the only half of
// it the hangar library ever reports back.
int hangarLendShip(lua_State* L) {
    const std::optional<SocialEntryRef> friendId = objectIdSocialAt(L, 1);
    if (!friendId.has_value() || friendId->kind != SocialList::Friends)
        return 0;
    worldOf(L).lendShip();
    return 0;
}

int hangarTakeAwayShip(lua_State* L) {
    const std::optional<ShipRef> ref = objectIdShipAt(L, 1);
    if (!ref.has_value() || !shipsOf(L).takeAwayShip(ref->ship))
        return 0;
    worldOf(L).announceShips();
    return 0;
}

int hangarGetRandomName(lua_State* L) {
    pushWString(L, shipsOf(L).randomName());
    return 1;
}

// ---- transport.* -----------------------------------------------------------
// The same ship, in flight. Every one of these takes the transport's own id,
// which is the ship id the hangar handed out -- that is what makes the two
// libraries two views rather than two models.

template <double FixtureShip::* Field>
int transportNumber(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    lua_pushnumber(L, ship->*Field);
    return 1;
}

template <int FixtureShip::* Field>
int transportInteger(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    lua_pushinteger(L, ship->*Field);
    return 1;
}

int transportGetEnergy(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, ship->energy);
    lua_setfield(L, -2, "value");
    lua_pushinteger(L, ship->energyLimit);
    lua_setfield(L, -2, "limit");
    lua_pushnumber(L, ship->energyChangeRate);
    lua_setfield(L, -2, "changeRate");
    return 1;
}

int transportGetVelocities(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"horizontal", ship->horizontalSpeed},
             {"vertical", ship->verticalSpeed},
             {"angular", ship->angularSpeed}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int transportGetPosition(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"posX", ship->posX}, {"posY", ship->posY}, {"posZ", ship->posZ}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int transportGetShipInfo(lua_State* L) {
    const FixtureShip* const ship = shipAt(L, 1);
    if (ship == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    lua_newtable(L);
    pushWString(L, ship->name);
    lua_setfield(L, -2, "name");
    pushWString(L, world.avatar().name);
    lua_setfield(L, -2, "ownerName");
    // "ownerGuildName: WString or nil - если он в гильдии". Absent when not,
    // which is the branch an addon draws differently.
    if (world.guild().guild().exists) {
        pushWString(L, world.guild().guild().name);
        lua_setfield(L, -2, "ownerGuildName");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"gearScore", ship->gearScore},
             {"techLevel", ship->techLevel},
             {"quality", ship->quality}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, ship->enhanced ? 1 : 0);
    lua_setfield(L, -2, "isEnhanced");
    return 1;
}

int transportGetDevices(lua_State* L) {
    const std::optional<ShipRef> ref = objectIdShipAt(L, 1);
    pushMountedDeviceList(L, shipsOf(L), ref ? std::optional{ref->ship} : std::nullopt);
    return 1;
}

// ---- device.* --------------------------------------------------------------

int deviceGetTransport(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr)
        return 0;
    // The whole point of keeping one model: the ship a device belongs to is a
    // field, not a search.
    pushShipId(L, found.ref.ship);
    return 1;
}

// "table or nil: interfaceSlot / side / sysSlotType". ShipControlZ builds the
// name of a panel out of the first two -- "2:1:1" -- and asks its own form for
// that child, so a number invented here does not compare wrong quietly, it asks
// for a widget that was never authored.
int deviceGetShipSlotInfo(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, found.device->slot);
    lua_setfield(L, -2, "interfaceSlot");
    // Declared beside the enum by this file's installer, for the reason above.
    lua_getglobal(L, found.device->side.toUtf8().constData());
    lua_setfield(L, -2, "side");
    // "недоступно на _FINALRELEASE" -- a debug name, so a fixture that does not
    // give one leaves it absent rather than inventing a string to fill it.
    if (!found.device->sysSlotType.isEmpty()) {
        pushLuaText(L, found.device->sysSlotType);
        lua_setfield(L, -2, "sysSlotType");
    }
    return 1;
}

int deviceGetUsableDeviceInfo(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr || !found.device->usable.has_value())
        return 0;
    lua_newtable(L);
    pushShipDeviceId(L, found.ref);
    lua_setfield(L, -2, "id");
    pushWString(L, found.device->name);
    lua_setfield(L, -2, "name");
    lua_getglobal(L, enumName(kUsableDeviceNames, *found.device->usable));
    lua_setfield(L, -2, "type");
    // Only a gun needs aiming, which is what the flag is for -- and the docs
    // list two of them, so the beam cannon has a crosshair as much as the shot
    // one does.
    lua_pushboolean(L,
                    *found.device->usable == UsableDevice::Cannon ||
                            *found.device->usable == UsableDevice::BeamCannon
                        ? 1
                        : 0);
    lua_setfield(L, -2, "hasCrosshair");
    // How many buttons the client draws for it -- and the range
    // GetUsableDeviceActionInfo's index has to fall in, so it is counted off
    // the list rather than stated beside it.
    lua_pushinteger(L, static_cast<lua_Integer>(found.device->actions.size()));
    lua_setfield(L, -2, "actionsCount");
    return 1;
}

int deviceGetUsableDeviceType(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    const auto kind = found.device == nullptr
                          ? UsableDevice::NotUsable
                          : found.device->usable.value_or(UsableDevice::NotUsable);
    lua_getglobal(L, enumName(kUsableDeviceNames, kind));
    return 1;
}

int deviceIsUsable(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    lua_pushboolean(L, found.device != nullptr && found.device->usable.has_value() ? 1 : 0);
    return 1;
}

int deviceIsOffline(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    lua_pushboolean(L, found.device != nullptr && found.device->offline ? 1 : 0);
    return 1;
}

// The fixture describes the predicted cooldown. No timer is running.
void pushDeviceCooldown(lua_State* L, std::int64_t predicted) {
    lua_newtable(L);
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "remainingMs");
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "durationMs");
    if (predicted > 0) {
        lua_pushnumber(L, static_cast<lua_Number>(predicted));
        lua_setfield(L, -2, "predictedCooldown");
    }
}

int deviceGetCooldown(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (!found.device || !found.device->usable || found.device->usable == UsableDevice::NotUsable ||
        !atOrNull(found.device->actions, indexArgument(L, 2)))
        return luaL_error(L, "device.GetCooldown: invalid device or action");
    pushDeviceCooldown(L, 0);
    return 1;
}

int deviceGetMass(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr)
        return 0;
    lua_pushnumber(L, found.device->mass);
    return 1;
}

// A fixture specifies the full strength. With explicit shield devices the
// strength applies to their faces only. Otherwise the shield covers all faces.
int pushShieldStrength(lua_State* L, int strength) {
    lua_newtable(L);
    lua_pushinteger(L, strength);
    lua_setfield(L, -2, "value");
    lua_pushinteger(L, strength);
    lua_setfield(L, -2, "maxValue");
    return 1;
}

int transportGetShieldStrength(lua_State* L) {
    const auto* ship = shipAt(L, 1);
    if (!ship)
        return luaL_error(L, "transport.GetShieldStrength: invalid ship");
    const auto side = indexArgument(L, 2);
    bool equipped = false;
    for (const auto& device : ship->devices) {
        if (!device.mounted || device.usable != UsableDevice::Shield)
            continue;
        equipped = true;
        if (const auto* name = atOrNull(kShipSideNames, side);
            name != nullptr && device.side == QString::fromLatin1(*name))
            return pushShieldStrength(L, ship->shieldStrength);
    }
    return pushShieldStrength(L, equipped ? 0 : ship->shieldStrength);
}

int deviceGetShieldStrength(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (!found.device || found.device->usable != UsableDevice::Shield)
        return luaL_error(L, "device.GetShieldStrength: invalid shield");
    return pushShieldStrength(L, found.ship->shieldStrength);
}

int deviceGetTitle(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr)
        return 0;
    pushWString(L, found.device->name);
    return 1;
}


// ---- what a device DOES ------------------------------------------------------

// One action of a device, as the client describes it to a button. Whether this
// is the one the device is running is the caller's to say: it is the only thing
// about an action that its PLACE in the list decides, and both callers hold that
// place already.
void pushDeviceAction(lua_State* L, const FixtureDeviceAction& action, bool active,
                      std::int64_t cooldown) {
    lua_newtable(L);
    if (cooldown > 0) {
        pushDeviceCooldown(L, cooldown);
        lua_setfield(L, -2, "cooldown");
    }
    pushWString(L, action.name);
    lua_setfield(L, -2, "name");
    if (!action.description.isEmpty()) {
        pushPlainValuedText(L, action.description);
        lua_setfield(L, -2, "description");
    }
    if (!action.imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, action.imageSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    lua_pushboolean(L, action.enabled ? 1 : 0);
    lua_setfield(L, -2, "enabled");
    lua_pushboolean(L, active ? 1 : 0);
    lua_setfield(L, -2, "active");
    // "cost ... ЕСЛИ ОНИ ТРЕБУЮТСЯ" -- a free action carries no field at all.
    if (action.cost > 0) {
        lua_pushinteger(L, action.cost);
        lua_setfield(L, -2, "cost");
    }
    lua_pushboolean(L, action.pointed ? 1 : 0);
    lua_setfield(L, -2, "isPointed");
    // "ЕСЛИ ТРЕБУЕТ, то заданы следующие параметры" -- the three belong to the
    // flag, and an action that needs no point on the ground has no radius.
    if (!action.pointed)
        return;
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"radius", action.radius}, {"range", action.range}, {"minRange", action.minRange}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
}

// "actionIndex ... должен попадать в диапазон [0:actionsCount-1]".
int deviceGetUsableDeviceActionInfo(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    const int at = indexArgument(L, 2);
    const FixtureDeviceAction* const action =
        found.device == nullptr ? nullptr : atOrNull(found.device->actions, at);
    if (action == nullptr)
        return 0;
    pushDeviceAction(L, *action, found.device->activeAction == static_cast<std::size_t>(at),
                     found.device->cooldownMs);
    return 1;
}

// "ключ - индекс действия (начинается с 0)".
int deviceGetUsableDeviceActionsInfo(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr || found.device->actions.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, action] : std::views::enumerate(found.device->actions)) {
        pushDeviceAction(L, action, found.device->activeAction == static_cast<std::size_t>(at),
                         found.device->cooldownMs);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

// "Используется ли устройство кем-либо в текущий момент."
int deviceIsInUse(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    lua_pushboolean(L, found.device != nullptr && !found.device->usedBy.isEmpty() ? 1 : 0);
    return 1;
}

// "Можно ли ПОПЫТАТЬСЯ использовать устройство в текущий момент."
//
// Three things stop it, and each is the client's: a device with no trigger is
// not something to use, one that is offline answers nothing, and one somebody
// else is already at is taken -- unless the avatar is the one at it.
int deviceCanUse(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr || !found.device->usable.has_value() || found.device->offline) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const QString& user = found.device->usedBy;
    lua_pushboolean(L, user.isEmpty() || user == worldOf(L).avatar().name ? 1 : 0);
    return 1;
}

// "Цель становится известна В МОМЕНТ ВЫСТРЕЛА и доступна только во время полёта
// снаряда" -- so an idle gun has none, and that is not a gap.
int deviceGetCannonTarget(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr || found.device->cannonTarget.isEmpty())
        return 0;
    const WorldRoster::UnitSlot* const target = unitNamed(L, found.device->cannonTarget);
    if (target == nullptr)
        return 0;
    pushObjectId(L, target->id);
    return 1;
}

int deviceGetItemInstalled(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr || found.device->installedItem.isEmpty())
        return 0;
    const std::optional<ItemId> item =
        worldOf(L).items().idBySysName(found.device->installedItem);
    if (!item.has_value())
        return 0;
    pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
    return 1;
}

int deviceIsShieldRegenInProgress(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    lua_pushboolean(L, found.device != nullptr && found.device->shieldRegenerating ? 1 : 0);
    return 1;
}

// ---- what a quest wants of a device ------------------------------------------

// The third reader of the same field family: itemLib asks the book what wants
// an ITEM, unit what wants a CREATURE, and this what wants a DEVICE. Same walk,
// same filter, different field of the objective.
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> objectivesAtDevice(
    lua_State* L, const QString& name) {
    std::vector<std::pair<std::size_t, std::size_t>> found;
    if (name.isEmpty())
        return found;
    const QuestWorld& quests = worldOf(L).quests();
    for (std::size_t which = 0; which < quests.count(); ++which) {
        const FixtureQuest& quest = *quests.at(which);
        if (quest.offered || quest.completed)
            continue;
        for (const auto& [at, objective] : std::views::enumerate(quest.objectives))
            if (objective.device == name)
                found.emplace_back(which, static_cast<std::size_t>(at));
    }
    return found;
}

int deviceHasRelatedQuestObjectives(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    bool has = false;
    if (found.device != nullptr) {
        const auto entries = objectivesAtDevice(L, found.device->name);
        const auto objective = objectIdQuestObjectiveAt(L, 2);
        const auto* quest = resourceIdAt(L, 2, ResourceKind::Quest);
        has = std::ranges::any_of(entries, [&](const auto& entry) {
            if (objective)
                return entry.first == objective->quest && entry.second == objective->objective;
            if (quest)
                return worldOf(L).quests().at(entry.first)->sysName == quest->sysName;
            return lua_isnoneornil(L, 2) != 0;
        });
    }
    lua_pushboolean(L, has ? 1 : 0);
    return 1;
}

int deviceGetRelatedQuestObjectives(lua_State* L) {
    const FoundDevice found = deviceAt(L, 1);
    if (found.device == nullptr)
        return 0;
    const std::vector<std::pair<std::size_t, std::size_t>> objectives =
        objectivesAtDevice(L, found.device->name);
    if (objectives.empty())
        return 0;
    lua_newtable(L);
    int at = 1;
    for (const auto& [quest, objective] : objectives) {
        pushQuestObjectiveId(L, quest, objective);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- the navigator -----------------------------------------------------------

// The ship or the astral unit a NavigatorMark names, pushed as its id. Nothing
// when the mark is empty or names something the world does not hold.
[[nodiscard]] int pushNavigatorMark(lua_State* L, const WorldHost::NavigatorMark& mark) {
    const WorldHost& world = worldOf(L);
    for (std::size_t ship = 0; ship < world.ships().count(); ++ship)
        if (world.ships().at(ship)->name == mark.transport) {
            pushShipId(L, ship);
            return 1;
        }
    for (const auto& [at, unit] : std::views::enumerate(world.ships().astral().units))
        if (unit.name == mark.astral) {
            pushAstralId(L, AstralList::Unit, static_cast<std::size_t>(at));
            return 1;
        }
    return 0;
}

// The mark an ObjectId argument stands for. A ship and an astral unit are the
// only two things a navigator watches, so anything else clears the mark --
// which is what the documented `nil` does too.
[[nodiscard]] WorldHost::NavigatorMark markAt(lua_State* L, int at) {
    const WorldHost& world = worldOf(L);
    if (const std::optional<ShipRef> ship = objectIdShipAt(L, at);
        ship.has_value() && ship->ship < world.ships().count())
        return {.transport = world.ships().at(ship->ship)->name, .astral = {}};
    const std::optional<std::size_t> unit = objectIdAstralAt(L, at, AstralList::Unit);
    const FixtureAstralUnit* const named =
        unit.has_value() ? atOrNull(world.ships().astral().units, *unit) : nullptr;
    if (named != nullptr)
        return {.transport = {}, .astral = named->name};
    return {};
}

// Whether the avatar is standing at a navigator right now. All four navigator
// calls are about "если главный игрок ИСПОЛЬЗУЕТ навигационное устройство", so
// none of them answers when nobody is at one.
[[nodiscard]] bool atNavigator(lua_State* L) {
    const WorldHost& world = worldOf(L);
    for (std::size_t ship = 0; ship < world.ships().count(); ++ship)
        for (const FixtureShipDevice& device : world.ships().at(ship)->devices)
            if (device.usable == UsableDevice::Navigator &&
                device.usedBy == world.avatar().name)
                return true;
    return false;
}

enum class NavigatorMarkKind : std::uint8_t { Target, Zoom };

template <NavigatorMarkKind Which>
int navigatorGet(lua_State* L) {
    const WorldHost& world = worldOf(L);
    return pushNavigatorMark(L, Which == NavigatorMarkKind::Target ? world.navigatorTarget()
                                                                   : world.navigatorZoom());
}

template <NavigatorMarkKind Which>
int navigatorSet(lua_State* L) {
    if (!atNavigator(L))
        return 0;
    WorldHost& world = worldOf(L);
    WorldHost::NavigatorMark mark = markAt(L, 1);
    if constexpr (Which == NavigatorMarkKind::Target) {
        world.setNavigatorTarget(std::move(mark));
        // "Информация об этой цели начнёт передаваться для всех членов команды".
        world.fireEvent("EVENT_TRANSPORT_NAVIGATOR_TARGET_CHANGED");
    } else {
        const bool changed = world.navigatorZoom().transport != mark.transport;
        const bool finished = changed && !world.navigatorZoom().transport.isEmpty();
        const bool started = changed && !mark.transport.isEmpty();
        world.setNavigatorZoom(std::move(mark));
        if (finished)
            world.fireEvent("EVENT_TRANSPORT_OBSERVING_FINISHED");
        if (started)
            world.fireEvent("EVENT_TRANSPORT_OBSERVING_STARTED");
    }
    return 0;
}

// "названия увиденных сундуков ЕСЛИ СУНДУКИ ЕСТЬ, иначе - nil", and only of
// whatever the visor is looking at: nothing watched, nothing seen.
int deviceGetNavigatorTargetChests(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const WorldHost::NavigatorMark& target = world.navigatorTarget();
    const QStringList& chests = world.settings().navigatorTargetChests;
    if (chests.isEmpty() || (target.transport.isEmpty() && target.astral.isEmpty()))
        return 0;
    lua_newtable(L);
    for (const auto& [at, chest] : std::views::enumerate(chests)) {
        pushWString(L, chest);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексирована с 1"
    }
    return 1;
}

// "nil, если НЕТ ВОЗМОЖНОСТИ отслеживать корабли-преследователи" -- a third
// answer, and the card's own example branches on all three.
int deviceHasNavigatorFollowedMarker(lua_State* L) {
    const std::optional<bool> followed = worldOf(L).settings().shipFollowed;
    if (!followed.has_value())
        return 0;
    lua_pushboolean(L, *followed ? 1 : 0);
    return 1;
}

// ---- transport.* -------------------------------------------------------------

// "это боевой корабль, на котором могут летать игроки и они могут им
// управлять" -- and what makes one is having something to steer with: a raft on
// rails carries no rudder and no engine.
int transportCanDrawInterface(lua_State* L) {
    const std::optional<ShipRef> ship = objectIdShipAt(L, 1);
    const FixtureShip* const found =
        ship.has_value() ? worldOf(L).ships().at(ship->ship) : nullptr;
    if (found == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const bool steerable = std::ranges::any_of(found->devices, [](const FixtureShipDevice& one) {
        return one.usable == UsableDevice::Rudder || one.usable == UsableDevice::RemoteRudder ||
               one.usable == UsableDevice::EngineHorizontal ||
               one.usable == UsableDevice::EngineVertical;
    });
    lua_pushboolean(L, steerable ? 1 : 0);
    return 1;
}

// "массу корабля, номинальную для двигателя ... ОТСУТСТВИЕ ДВИГАТЕЛЯ ДОПУСТИМО"
// -- so a ship with no engine answers nil, and a ship that is not there is the
// caller's mistake rather than an answer.
int transportGetAcceleratorNominalMass(lua_State* L) {
    const std::optional<ShipRef> ship = objectIdShipAt(L, 1);
    const FixtureShip* const found =
        ship.has_value() ? worldOf(L).ships().at(ship->ship) : nullptr;
    if (found == nullptr)
        return 0;
    for (const FixtureShipDevice& one : found->devices)
        if (one.usable == UsableDevice::EngineHorizontal ||
            one.usable == UsableDevice::EngineVertical) {
            // The engine's own mass is what it is rated to pull: a bigger
            // engine hauls more, which is the whole of what this number is for.
            constexpr double kMassPerEngine = 10.0;
            lua_pushnumber(L, one.mass * kMassPerEngine);
            return 1;
        }
    return 0;
}

// "Если аватар НЕ ОТНОСИТСЯ К КОМАНДЕ транспорта, то возвращает 0" -- and in a
// run the avatar is the crew of its own ship and of nobody else's.
int transportGetInsight(lua_State* L) {
    const std::optional<ShipRef> ship = objectIdShipAt(L, 1);
    const WorldHost& world = worldOf(L);
    const FixtureShip* const found = ship.has_value() ? world.ships().at(ship->ship) : nullptr;
    const bool crew = found != nullptr && found->active;
    lua_pushinteger(L, crew ? world.ships().hangar().insight : 0);
    return 1;
}

} // namespace

void WorldHost::summonShip(std::optional<std::size_t> ship) {
    shipChanges_.run([this, ship] {
        const auto previous = ships_.active();
        if (ships_.summon(ship))
            announceActiveShip(*this, previous);
    });
}

void WorldHost::lendShip() {
    shipChanges_.run([this] {
        const auto previous = ships_.active();
        if (ships_.lendShip())
            announceActiveShip(*this, previous);
    });
}

void installShipLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // The two families this file reports with. Whoever answers with a constant
    // declares it, or the wall mints its own number for the same name.
    for (const auto& family : {std::span<const char* const>(kUsableDeviceNames),
                               std::span<const char* const>(kShipSideNames),
                               std::span<const char* const>(kShipMarkerNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(L, "hangar",
                   {{"GetShips", hangarGetShips},
                    {"GetActiveShip", hangarGetActiveShip},
                    {"GetShipInfo", hangarGetShipInfo},
                    {"GetActiveShipHull",
                     hangarActiveAppearance<&FixtureShip::hullSysName, ResourceKind::VisualShip>},
                    {"GetActiveShipSkin",
                     hangarActiveAppearance<&FixtureShip::skinSysName, ResourceKind::ShipSkin>},
                    {"GetAvailableHulls",
                     hangarAvailableAppearance<&FixtureHangar::hulls, ResourceKind::VisualShip>},
                    {"GetAvailableSkins",
                     hangarAvailableAppearance<&FixtureHangar::skins, ResourceKind::ShipSkin>},
                    {"GetHullInfo", hangarAppearanceInfo<ResourceKind::VisualShip>},
                    {"GetSkinInfo", hangarAppearanceInfo<ResourceKind::ShipSkin>},
                    {"SwitchShipMasterHull", hangarSwitchShipMasterHull},
                    {"SwitchShipSkin", hangarSwitchShipSkin},
                    {"GetDevices", hangarGetHangarDevices},
                    {"GetSlotDevices", hangarGetSlotDevices},
                    {"GetAllowedDeviceTypes", hangarGetAllowedDeviceTypes},
                    {"GetDeviceInfo", hangarGetDeviceInfo},
                    {"PurchaseDevice", hangarPurchaseDevice},
                    {"PreviewPurchasedDevice", hangarPreviewPurchasedDevice},
                    {"ResetDevicePreview", hangarResetDevicePreview},
                    {"RemoveDevice", hangarRemoveDevice},
                    {"RemoveDeviceFromHangar", hangarRemoveDeviceFromHangar},
                    {"ReplaceDevice", hangarReplaceDevice},
                    {"CanRemoveDevice", hangarCanRemoveDevice},
                    {"CanCustomize", hangarCanCustomize},
                    {"GetCustomizationSlots", hangarGetCustomizationSlots},
                    {"GetCustomizationSlotInfo", hangarGetCustomizationSlotInfo},
                    {"GetCustomizationSlotDevices", hangarGetCustomizationSlotDevices},
                    {"GetCustomizationCost", hangarGetCustomizationCost},
                    {"GetCustomizationCurrency", hangarGetCustomizationCurrency},
                    {"ChangeSlotCustomization", hangarChangeSlotCustomization},
                    {"ApplyCustomization", hangarFinishCustomization<Customization::Apply>},
                    {"RevertCustomization", hangarFinishCustomization<Customization::Revert>},
                    {"GetBuildProgress", hangarProgress<&FixtureHangar::build>},
                    {"GetRepairProgress", hangarProgress<&FixtureHangar::repair>},
                    {"RepairReply", hangarRepairReply},
                    {"CanLendShip", hangarCanLendShip},
                    {"LendShip", hangarLendShip},
                    {"TakeAwayShip", hangarTakeAwayShip},
                    {"GetRandomName", hangarGetRandomName},
                    {"GetSummonShipSpellId", hangarSpell<&FixtureHangar::summonSpell>},
                    {"GetUnsummonShipSpellId", hangarSpell<&FixtureHangar::unsummonSpell>},
                    {"GetLendShipSpellId", hangarSpell<&FixtureHangar::lendSpell>},
                    {"GetReturnLendedShipSpellId",
                     hangarSpell<&FixtureHangar::returnLendedSpell>},
                    {"GetTakeAwaySpellId", hangarSpell<&FixtureHangar::takeAwaySpell>},
                    {"GetSwitchShipMasterHullSpellId",
                     hangarSpell<&FixtureHangar::switchHullSpell>},
                    {"GetSwitchShipSkinSpellId", hangarSpell<&FixtureHangar::switchSkinSpell>},
                    {"SummonShip", hangarSummonShip},
                    {"UnsummonShip", hangarUnsummonShip},
                    {"Rename", hangarRename}});

    installLibrary(L, "transport",
                   {{"GetShipInfo", transportGetShipInfo},
                    {"GetEnergy", transportGetEnergy},
                    {"GetVelocities", transportGetVelocities},
                    {"GetPosition", transportGetPosition},
                    {"GetDevices", transportGetDevices},
                    {"GetMass", transportNumber<&FixtureShip::mass>},
                    {"GetDirection", transportNumber<&FixtureShip::direction>},
                    {"GetHealthMaximum", transportInteger<&FixtureShip::healthMaximum>},
                    {"GetShieldStrength", transportGetShieldStrength},
                    // The interface is always drawable in a run, and neither of
                    // the last two is a property a fixture describes.
                    {"CanDrawInterface", transportCanDrawInterface},
                    {"GetAcceleratorNominalMass", transportGetAcceleratorNominalMass},
                    {"GetInsight", transportGetInsight}});

    installLibrary(L, "device",
                   {{"GetTransport", deviceGetTransport},
                    {"GetUsableDeviceInfo", deviceGetUsableDeviceInfo},
                    {"GetUsableDeviceType", deviceGetUsableDeviceType},
                    {"IsUsable", deviceIsUsable},
                    {"IsOffline", deviceIsOffline},
                    {"GetCooldown", deviceGetCooldown},
                    {"GetMass", deviceGetMass},
                    {"GetShieldStrength", deviceGetShieldStrength},
                    {"GetTitle", deviceGetTitle},
                    // Nothing here is firing, navigating or regenerating: no
                    // device has a target, no chest is being steered towards,
                    // and no shield is coming back up.
                    {"CanUse", deviceCanUse},
                    {"IsInUse", deviceIsInUse},
                    {"IsShieldRegenInProgress", deviceIsShieldRegenInProgress},
                    {"GetCannonTarget", deviceGetCannonTarget},
                    {"GetItemInstalled", deviceGetItemInstalled},
                    {"GetShipSlotInfo", deviceGetShipSlotInfo},
                    {"GetUsableDeviceActionInfo", deviceGetUsableDeviceActionInfo},
                    {"GetUsableDeviceActionsInfo", deviceGetUsableDeviceActionsInfo},
                    {"GetNavigatorTargetChests", deviceGetNavigatorTargetChests},
                    {"GetRelatedQuestObjectives", deviceGetRelatedQuestObjectives},
                    {"HasRelatedQuestObjectives", deviceHasRelatedQuestObjectives},
                    {"HasNavigatorFollowedMarker", deviceHasNavigatorFollowedMarker},
                    {"NavigatorGetTarget", navigatorGet<NavigatorMarkKind::Target>},
                    {"NavigatorSetTarget", navigatorSet<NavigatorMarkKind::Target>},
                    {"NavigatorGetZoomedObject", navigatorGet<NavigatorMarkKind::Zoom>},
                    {"NavigatorZoom", navigatorSet<NavigatorMarkKind::Zoom>}});

}

} // namespace aoui::emu
