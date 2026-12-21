-- case flight.map default functions/CartographerGetCurrentMapInfo functions/CartographerGetZonesMapInfo functions/CartographerGetZonesMapId functions/CartographerGetMapBlockInfo functions/CartographerIsOnCommon functions/CartographerIsCurrentZoneRiftMap functions/CartographerIsCurrentZoneAnonymizedMap
local current = cartographer.GetCurrentMapInfo()
assert(current.mapSysName == "ZoneLeague1" and current.zoneSysName == "Novograd")
assert(current.isTerrain and not current.isAstralIsland and not current.isStartInstance and current.size == 1000)
assert(cartographer.IsOnCommon() == false and cartographer.IsCurrentZoneRiftMap() == false)
assert(cartographer.IsCurrentZoneAnonymizedMap() == false)
local id = cartographer.GetZonesMapId(current.mapSysName)
assert(id == cartographer.GetZonesMapInfo().id and cartographer.GetZonesMapId("MissingZone") == nil)
local map = cartographer.GetZonesMapInfo(id)
assert(map.name == current.name and apitype(map.texture) == "TextureId")
assert(map.isShowInList and map.isShowPositions and map.isShowQuestProgress and not map.isUnknown)
assert(map.minLevel == 1 and map.maxLevel == 12 and map.zoneFloor == -50 and map.zoneCeil == 400)
local block = cartographer.GetMapBlockInfo(map.mapBlockId)
assert(block.id == map.mapBlockId and block.isShowInList and apitype(block.name) == "WString")
assert(block.zonesMaps[0] == id and cartographer.GetZonesMapInfo(block.zonesMaps[1]).mapBlockId == block.id)

-- case flight.projection default functions/CartographerGetObjectGeodata functions/CartographerGetMapGeodata functions/CartographerCanNavigateToPoint types/Geodata
local here = cartographer.GetZonesMapInfo().id
local nextZone = cartographer.GetZonesMapId("ZoneLeague2")
local void = cartographer.GetZonesMapId("ZoneWorld_Astral")
assert(cartographer.CanNavigateToPoint(here) and cartographer.CanNavigateToPoint(void) == false)
assert(cartographer.GetMapGeodata(void) == nil and cartographer.GetMapGeodata(nextZone) ~= nil)
local map, pos = cartographer.GetMapGeodata(here), avatar.GetPos()
local geo = cartographer.GetObjectGeodata(avatar.GetId(), here)
assert(geo.width == map.width and geo.height == map.height and geo.width > 0 and geo.height > 0)
assert(geo.x + geo.width / 2 == pos.posX and geo.y + geo.height / 2 == pos.posY)
assert(cartographer.GetObjectGeodata(avatar.GetId(), nextZone) == nil)
assert(cartographer.GetObjectGeodata(avatar.GetId(), void) == nil)

-- case flight.markers default functions/CartographerGetMapMarkers functions/CartographerGetMarkerInfo functions/CartographerGetMapMarkerObjects
local id = cartographer.GetZonesMapInfo().id
local markers = cartographer.GetMapMarkers(id)
assert(markers[0] and markers[2] and markers[3] == nil)
local locations = {}
for i=0,2 do
    assert(apitype(markers[i]) == "InterfaceMapMarkerId")
    local marker = cartographer.GetMarkerInfo(markers[i])
    assert(apitype(marker.image) == "TextureId" and apitype(marker.name) == "WString")
    assert(type(marker.priority) == "number" and type(marker.syaName) == "string")
    locations[marker.syaName] = cartographer.GetMapMarkerObjects(id, markers[i])
end
assert(locations.Marker_Vendor[1] and not locations.Marker_Vendor[2])
assert(locations.Marker_Mailbox[0] and not locations.Marker_Mailbox[1])
local shop = locations.Marker_Vendor[0]
assert(shop.pos.posX == 1150 and shop.geodata.width == cartographer.GetMapGeodata(id).width)

-- case flight.modifier default functions/CartographerGetMapModifierInfo functions/CartographerGetMapModifierValuedObject types/MapModifierId
local id = cartographer.GetCurrentMapModifiers()[0]
assert(apitype(id) == "MapModifierId" and type(id) == "userdata")
local mod = cartographer.GetMapModifierInfo(id)
assert(mod.difficult == 1 and mod.finishTime == nil and apitype(mod.image) == "TextureId")
local obj = cartographer.GetMapModifierValuedObject(id)
assert(obj:GetId() == id and obj:GetType() == VAL_OBJ_TYPE_MAP_MODIFIER)
assert(obj:GetImage() == mod.image and obj:GetText() == mod.name)
assert(not rawequal(obj, cartographer.GetMapModifierValuedObject(id)))

-- case flight.mapQuests default functions/CartographerGetZonesMapQuests functions/CartographerGetZonesMapLowQuests functions/CartographerIsFinalQuestCompleted functions/CartographerGetQuestGeodata functions/CartographerGetQuestObjectiveGeodata types/QuestLocation
local here, away = cartographer.GetZonesMapInfo().id, cartographer.GetZonesMapId("ZoneLeague2")
local major, minor = cartographer.GetZonesMapQuests(here), cartographer.GetZonesMapLowQuests(here)
assert(major.totalCount == 2 and major.currentCount == 1 and major.completedCount == 0)
assert(major.currentQuests[0] == nil and #major.currentQuests == 1 and #major.completedQuests == 0)
assert(minor.totalCount == 1 and minor.currentCount == 1 and minor.completedCount == 0)
assert(avatar.GetQuestInfo(minor.currentQuests[1]).sysName == "Quest_MessageToTheCaptain")
assert(cartographer.IsFinalQuestCompleted(here) == false)
local quest = major.currentQuests[1]
assert(avatar.GetQuestInfo(quest).sysName == "Quest_WolvesOfTheGlade")
local objective = avatar.GetQuestProgress(quest).objectives[0]
local points = avatar.GetQuestObjectiveInfo(objective).locations
assert(points[0].zonesMapId == here and points[0].isIndoor == false and points[0].position.posX)
assert(points[0].radius == 60 and points[1].radius == nil)
assert(apitype(objective) == "number")
local projected = cartographer.GetQuestObjectiveGeodata(objective, here)
assert(projected[0].width > 0 and projected[1].height > 0 and projected[2] == nil)
assert(cartographer.GetQuestGeodata(quest, here).returnGeodata.width == projected[0].width)
assert(cartographer.GetQuestGeodata(quest, away).returnGeodata == nil)

-- case flight.sos default functions/CartographerGetSosInfo
local id = cartographer.GetSosObjects()[1]
local call = cartographer.GetSosInfo(id)
assert(call.id == id and call.zonesMapId == cartographer.GetZonesMapInfo().id)
assert(call.position.posX == 1320 and call.remainingMs > 0 and call.remainingMs < call.durationMs)
assert(apitype(call.requesterName) == "WString" and apitype(call.message) == "WString")
