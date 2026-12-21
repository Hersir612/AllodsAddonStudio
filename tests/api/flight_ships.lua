-- case flight.summon default functions/HangarGetActiveShip functions/HangarGetShipInfo functions/HangarSummonShip functions/HangarUnsummonShip events/HangarShipsChanged events/HangarActiveShipChanged events/AvatarBindedTransportChanged events/HangarActiveShipHullsChanged events/HangarActiveShipSkinsChanged
local ships = hangar.GetShips()
assert(ships[1] == hangar.GetActiveShip())
local active = hangar.GetShipInfo(ships[1])
assert(active.id == ships[1] and active.isSummoned and active.mass == 980 and active.markers == nil)
assert(apitype(active.name) == "WString" and apitype(active.image) == "TextureId")
local listChanged, activeChanged = 0, {}
common.RegisterEventHandler(function() listChanged = listChanged + 1 end, "EVENT_HANGAR_SHIPS_CHANGED")
common.RegisterEventHandler(function() table.insert(activeChanged, hangar.GetActiveShip() or false) end, "EVENT_HANGAR_ACTIVE_SHIP_CHANGED")
local binds, hulls, skins = {}, {}, {}
common.RegisterEventHandler(function() table.insert(binds, avatar.GetBindedTransport() or false) end, "EVENT_AVATAR_BINDED_TRANSPORT_CHANGED")
common.RegisterEventHandler(function() table.insert(hulls, hangar.GetAvailableHulls() or false) end, "EVENT_HANGAR_ACTIVE_SHIP_HULLS_CHANGED")
common.RegisterEventHandler(function() table.insert(skins, hangar.GetAvailableSkins() or false) end, "EVENT_HANGAR_ACTIVE_SHIP_SKINS_CHANGED")
hangar.SummonShip(ships[2])
assert(binds[1] == ships[2] and #hulls == 0 and #skins == 0)
assert(hangar.GetActiveShip() == ships[2] and hangar.GetShipInfo(ships[2]).isSummoned)
assert(activeChanged[1] == ships[2] and listChanged == 1 and hangar.GetActiveShipSkin() == nil)
hangar.UnsummonShip()
assert(binds[2] == false and hulls[1] == false and skins[1] == false)
assert(activeChanged[2] == false and listChanged == 2 and hangar.GetActiveShip() == nil)
assert(hangar.GetActiveShipHull() == nil and hangar.GetAvailableSkins() == nil and hangar.GetAvailableHulls() == nil)
hangar.SummonShip(ships[1])
assert(activeChanged[3] == ships[1] and listChanged == 3)
assert(binds[3] == ships[1] and #hulls[2] == 3 and #skins[2] == 2)
hangar.SummonShip(ships[1])
assert(#binds == 3 and #hulls == 2 and #skins == 2)
-- A replacement requested by the first listener waits for every removal notification.
common.RegisterEventHandler(function()
    if not hangar.GetActiveShip() then hangar.SummonShip(ships[2]) end
end, "EVENT_HANGAR_SHIPS_CHANGED")
hangar.UnsummonShip()
assert(listChanged == 5 and #activeChanged == 5 and #binds == 5)
assert(activeChanged[4] == false and binds[4] == false and hulls[3] == false and skins[3] == false)
assert(activeChanged[5] == ships[2] and binds[5] == ships[2] and hangar.GetActiveShip() == ships[2])
assert(#hulls == 4 and #skins == 4 and #hulls[4] == 3 and #skins[4] == 2)

-- case flight.appearance default functions/HangarGetActiveShipHull functions/HangarGetActiveShipSkin functions/HangarGetAvailableHulls functions/HangarGetAvailableSkins functions/HangarGetHullInfo functions/HangarGetSkinInfo functions/HangarSwitchShipMasterHull functions/HangarSwitchShipSkin types/VisualShipId types/ShipSkinId events/HangarActiveHullChanged events/HangarActiveSkinChanged
local hulls, skins = hangar.GetAvailableHulls(), hangar.GetAvailableSkins()
assert(hulls[0] == nil and #hulls == 3 and hulls[1] == hangar.GetActiveShipHull())
assert(skins[0] == nil and #skins == 2 and skins[1] == hangar.GetActiveShipSkin())
assert(apitype(hulls[1]) == "VisualShipId" and apitype(skins[1]) == "ShipSkinId")
assert(hangar.GetHullInfo(skins[1]) == nil and hangar.GetSkinInfo(hulls[1]) == nil)
local hull, skin, record = hangar.GetHullInfo(hulls[1]), hangar.GetSkinInfo(skins[1]), hulls[1]:GetInfo()
assert(hull.name == record.name and hull.description == record.description and apitype(hull.description) == "WString")
assert(apitype(hull.image) == "TextureId" and record.image == hull.image)
assert(apitype(skin.image) == "TextureId" and apitype(skin.name) == "WString" and apitype(skin.description) == "WString")
assert(record.sysCannonVisualType == "ENUM_CANNON_VISUAL_TYPE_BRIG" and type(record.cannonVisualType) == "number")
local changedHull, changedSkin
common.RegisterEventHandler(function() changedHull = hangar.GetActiveShipHull() end, "EVENT_HANGAR_ACTIVE_HULL_CHANGED")
common.RegisterEventHandler(function() changedSkin = hangar.GetActiveShipSkin() end, "EVENT_HANGAR_ACTIVE_SKIN_CHANGED")
hangar.SwitchShipMasterHull(skins[1])
assert(changedHull == nil)
hangar.SwitchShipMasterHull(hulls[3])
hangar.SwitchShipSkin(skins[2])
assert(changedHull == hulls[3] and changedSkin == skins[2])

-- case flight.shipSpells default functions/HangarGetSummonShipSpellId functions/HangarGetUnsummonShipSpellId functions/HangarGetSwitchShipMasterHullSpellId functions/HangarGetSwitchShipSkinSpellId functions/HangarGetLendShipSpellId functions/HangarGetReturnLendedShipSpellId functions/HangarGetTakeAwaySpellId
local spells = {hangar.GetSummonShipSpellId(), hangar.GetUnsummonShipSpellId(),
    hangar.GetSwitchShipMasterHullSpellId(), hangar.GetSwitchShipSkinSpellId(),
    hangar.GetLendShipSpellId(), hangar.GetReturnLendedShipSpellId(), hangar.GetTakeAwaySpellId()}
for i=1,7 do
    assert(apitype(spells[i]) == "SpellId")
    for j=1,i-1 do assert(spells[j] ~= spells[i]) end
end

-- case flight.shipLoan default functions/HangarCanLendShip functions/HangarLendShip functions/HangarTakeAwayShip
local ship = hangar.GetActiveShip()
assert(hangar.CanLendShip() and not hangar.GetShipInfo(ship).markers)
hangar.LendShip(social.GetFriendList()[1])
assert(not hangar.CanLendShip() and hangar.GetActiveShip() == nil)
assert(hangar.GetShipInfo(ship).markers[ENUM_ShipInfoMarker_LentToBestFriend] == true)
hangar.TakeAwayShip(ship)
assert(hangar.GetShipInfo(ship).markers == nil and hangar.CanLendShip())

-- case flight.rename default functions/HangarRename events/TransportRenameReplyResult events/TransportShipInfoChanged enums/InvalidNameKind
local ship, reply, change = hangar.GetActiveShip()
local nextName, empty = userMods.ToWString("Aurora"), userMods.ToWString("")
common.RegisterEventHandler(function(p) reply = p end, "EVENT_TRANSPORT_RENAME_REPLY_RESULT")
common.RegisterEventHandler(function(p) change = p.objectId end, "EVENT_TRANSPORT_SHIP_INFO_CHANGED")
hangar.Rename(nextName)
assert(reply.success and reply.sysNameErrorKind == "ENUM_InvalidNameKind_None" and reply.name == nextName)
assert(transport.GetShipInfo(ship).name == nextName and change == ship)
change = nil
hangar.Rename(empty)
assert(not reply.success and reply.sysNameErrorKind == "ENUM_InvalidNameKind_InvalidLength" and reply.name == empty)
assert(hangar.GetShipInfo(ship).name == nextName and change == nil)

-- case flight.shipyard default functions/HangarGetBuildProgress functions/HangarGetRepairProgress functions/HangarRepairReply
local build, repair = hangar.GetBuildProgress(), hangar.GetRepairProgress()
assert(build.percent == 40 and build.timeLeft.d == 1 and build.timeLeft.h == 6 and build.timeLeft.m == 30)
assert(repair.percent == 55 and repair.timeLeft.h == 2 and repair.timeLeft.m == 15 and repair.timeLeft.s == 0)
hangar.RepairReply(true, 2)
assert(hangar.GetRepairProgress().percent == 75)
hangar.RepairReply(true, 100)
assert(hangar.GetRepairProgress().percent == 100)
hangar.RepairReply(false, 0)
assert(hangar.GetRepairProgress() == nil and hangar.GetBuildProgress().percent == 40)

-- case flight.customization default functions/HangarCanCustomize functions/HangarGetCustomizationCurrency functions/HangarGetCustomizationCost functions/HangarGetCustomizationSlotDevices functions/HangarGetCustomizationSlotInfo functions/HangarChangeSlotCustomization functions/HangarApplyCustomization functions/HangarRevertCustomization events/ShipCustomizationChanged events/ShipCustomizationFinished
local slots = hangar.GetCustomizationSlots()
local slot, empty = slots[1], slots[2]
assert(hangar.CanCustomize() and apitype(hangar.GetCustomizationCurrency()) == "CurrencyId")
assert(hangar.GetCustomizationCost(slot) == 800)
local original, choices = hangar.GetCustomizationSlotInfo(slot), hangar.GetCustomizationSlotDevices(slot)
assert(original.id == slot and original.sysName == "ENUM_Slot_Sails_01" and original.currentDeviceId == choices[1])
assert(choices[0] == nil and #choices == 2 and original.initialDeviceId == choices[1])
local changed, finished = 0, {}
common.RegisterEventHandler(function() changed = changed + 1 end, "EVENT_SHIP_CUSTOMIZING_CHANGED")
common.RegisterEventHandler(function() table.insert(finished, hangar.GetCustomizationSlotInfo(slot).initialDeviceId) end, "EVENT_SHIP_CUSTOMIZING_FINISHED")
hangar.ChangeSlotCustomization(slot, choices[2])
hangar.ChangeSlotCustomization(empty, choices[2])
assert(changed == 1 and hangar.GetCustomizationSlotInfo(empty).currentDeviceId == nil)
assert(hangar.GetCustomizationSlotInfo(slot).currentDeviceId == choices[2])
hangar.RevertCustomization()
assert(finished[1] == choices[1] and hangar.GetCustomizationSlotInfo(slot).currentDeviceId == choices[1])
hangar.ChangeSlotCustomization(slot, choices[2])
hangar.ApplyCustomization()
assert(finished[2] == choices[2] and changed == 2)

-- case flight.store default functions/HangarGetDeviceInfo functions/HangarPurchaseDevice functions/HangarRemoveDeviceFromHangar events/HangarDevicesReceived
local stored = hangar.GetDevices()
local offer, changes = hangar.GetAllowedDeviceTypes()[1], {}
assert(offer.deviceId == stored[1])
local item = hangar.GetDeviceInfo(offer.deviceId)
assert(item.id == stored[1] and item.count == 3 and item.type == USDEV_CANNON and item.techLevel == 4)
assert(apitype(item.description) == "ValuedText" and apitype(item.image) == "TextureId" and item.quality == 3)
assert(item.sysCategoryName == "DeviceCategory_Weapon" and item.sysDebugName == "Device_HeavyCannon")
common.RegisterEventHandler(function() table.insert(changes, hangar.GetDeviceInfo(stored[1]).count) end, "EVENT_HANGAR_DEVICES_RECEIVED")
hangar.PurchaseDevice(offer.deviceId)
hangar.PurchaseDevice(stored[4])
assert(#changes == 1 and changes[1] == 4 and hangar.GetDeviceInfo(stored[4]).count == 1)
hangar.RemoveDeviceFromHangar(stored[1], 2)
hangar.RemoveDeviceFromHangar(stored[1], 9)
assert(#changes == 2 and changes[2] == 2 and hangar.GetDeviceInfo(stored[1]).count == 2)

-- case flight.refit default functions/HangarCanRemoveDevice functions/HangarRemoveDevice functions/HangarReplaceDevice events/TransportDevicesChanged
local ship = hangar.GetActiveShip()
local old, spare = transport.GetDevices(ship)[1], hangar.GetSlotDevices()[1]
assert(hangar.CanRemoveDevice() and old ~= spare)
local notifications = {}
common.RegisterEventHandler(function(p) table.insert(notifications, p.id) end, "EVENT_TRANSPORT_DEVICES_CHANGED")
hangar.RemoveDevice()
assert(not object.IsExist(old) and not hangar.CanRemoveDevice() and #transport.GetDevices(ship) == 4)
hangar.ReplaceDevice(spare)
local replacement = transport.GetDevices(ship)[1]
assert(old ~= replacement and hangar.GetDeviceInfo(replacement).name == hangar.GetDeviceInfo(spare).name)
assert(device.GetShipSlotInfo(replacement).sysSlotType == "FrontCannon")
assert(notifications[1] == ship and notifications[2] == ship)
