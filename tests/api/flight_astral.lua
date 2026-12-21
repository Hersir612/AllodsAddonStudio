-- case flight.sectors default functions/AstralGetCurrentSector functions/AstralGetSectorInfo functions/AstralGetSectorEdges functions/AstralGetAddonInfo functions/AstralGetAddonSectors functions/AstralGetSectorRelatedQuests
local here = astral.GetCurrentSector()
local s = astral.GetSectorInfo(here)
assert(s.id == here and s.number == 3 and s.techLevel == 1 and s.quality == 2)
assert(s.x == 120 and s.y == -40 and s.maxServerProgress == 5 and s.ticketsCount == 0)
assert(apitype(s.description) == "ValuedText" and apitype(s.name) == "WString")
assert(s.mapVisible and s.astrolabeVisible and not s.allowChoiceLoot)
local region = astral.GetAddonInfo(s.addonId)
assert(region.id == s.addonId and not region.isSphere and region.levelOffset == 0)
assert(region.rect.x1 == -500 and region.rect.y2 == 500 and apitype(region.description) == "WString")
local members, edges = astral.GetAddonSectors(s.addonId), astral.GetSectorEdges(here)
assert(members[0] == nil and #members == 2 and members[1] == here and members[2] == edges[1])
assert(#edges == 2 and astral.GetSectorEdges(edges[1])[1] == here)
assert(astral.GetAddonInfo(astral.GetSectorInfo(edges[2]).addonId).isSphere)
local quests = astral.GetSectorRelatedQuests(here)
assert(quests[0] == nil and apitype(quests[1]) == "QuestId" and avatar.GetQuestInfo(quests[1]))

-- case flight.points default functions/AstralGetPOIInfo functions/AstralGetPOITradeInfo functions/AstralGetSectorPOIs functions/AstralGetSectorDirectPOI
local here = astral.GetCurrentSector()
local points = astral.GetSectorPOIs(here)
assert(points[0] == nil and #points == 1 and astral.GetSectorDirectPOI(here) == points[1])
local point = astral.GetPOIInfo(points[1])
assert(point.id == points[1] and point.sectorId == here and point.canJump and point.visibleOnMap)
assert(apitype(point.name) == "WString" and apitype(point.description) == "WString" and apitype(point.texture) == "TextureId")
local t = astral.GetPOITradeInfo(points[1])
assert(t.prodPrice == 42 and t.rawPrice == 17 and t.prodStockpile == 300 and t.rawStockpile == 80)
assert(t.maxProdStockpile == 500 and t.maxRawStockpile == 500)
local nextSector = astral.GetSectorEdges(here)[1]
assert(astral.GetSectorDirectPOI(nextSector) == nil)
assert(astral.GetPOITradeInfo(astral.GetSectorPOIs(nextSector)[1]) == nil)

-- case flight.navigation default functions/AstralGetPlayerUnlockLevel functions/AstralIsSectorKnownForGroup functions/AstralIsSectorKnownForPlayer functions/AstralGetSectorAstrolabeInfo
local me, here = avatar.GetId(), astral.GetCurrentSector()
local far = astral.GetSectorEdges(here)[2]
assert(astral.GetPlayerUnlockLevel(me) == 4 and astral.GetPlayerUnlockLevel(avatar.GetTarget()) == 0)
assert(astral.IsSectorKnownForPlayer(me, here) and astral.IsSectorKnownForGroup(me, here))
assert(not astral.IsSectorKnownForPlayer(me, far) and not astral.IsSectorKnownForGroup(me, far))
local near, remote = astral.GetSectorAstrolabeInfo(here), astral.GetSectorAstrolabeInfo(far)
assert(near.isAvailable and near.unlockLevel == 2 and not remote.isAvailable and remote.unlockLevel == 9)

-- case flight.jump default functions/AstralGetAstrolabeInfo functions/AstralGetAstrolabeTarget functions/AstralAstrolabeJump events/AstralSectorChanged events/TransportAccelerationTargetChanged
local here = astral.GetCurrentSector()
local target = astral.GetSectorEdges(here)[1]
local poi = astral.GetSectorPOIs(target)[1]
local spells = astral.GetAstrolabeInfo()
assert(apitype(spells.jumpSpellId) == "SpellId" and apitype(spells.chargedJumpSpellId) == "SpellId")
assert(astral.GetAstrolabeTarget() == target)
local changes, arrivals = {}, {}
common.RegisterEventHandler(function(p) arrivals[#arrivals+1] = p.id end, "EVENT_TRANSPORT_ACCELERATION_TARGET_CHANGED")
common.RegisterEventHandler(function() changes[#changes+1] = astral.GetCurrentSector() end, "EVENT_ASTRAL_SECTOR_CHANGED")
astral.AstrolabeJump(poi, hangar.GetSummonShipSpellId())
assert(#changes == 0 and #arrivals == 0 and astral.GetCurrentSector() == here)
astral.AstrolabeJump(poi, spells.jumpSpellId)
assert(#changes == 1 and changes[1] == target and astral.GetCurrentSector() == target)
assert(astral.GetAstrolabeTarget() == nil and arrivals[1] == hangar.GetActiveShip())
astral.AstrolabeJump(poi, spells.jumpSpellId)
assert(#changes == 1 and #arrivals == 1)

-- case flight.check default functions/AstralCheckJump functions/AstralGetSectorInfoById types/AstralSectorId events/AstralSectorCheckJumpResult enums/FailType
local result
common.RegisterEventHandler(function(p) result = p end, "EVENT_ASTRAL_SECTOR_CHECK_JUMP_RESULT")
local here = astral.GetCurrentSector()
local poi = astral.GetSectorDirectPOI(here)
assert(select("#", astral.CheckJump(poi, true)) == 0)
assert(result.id == poi and result.isSuccess and result.failEntries == nil)
assert(apitype(result.sectorId) == "AstralSectorId" and type(result.sectorId) == "userdata")
local old, current = astral.GetSectorInfoById(result.sectorId), astral.GetSectorInfo(result.sectorId)
assert(old.id == here and old.quality == nil and current.id == old.id and current.name == old.name)
local far = astral.GetSectorEdges(here)[2]
local denied = astral.GetSectorPOIs(far)[1]
astral.CheckJump(denied, false)
assert(result.id == denied and not result.isSuccess and astral.GetSectorInfo(result.sectorId).id == far)
assert(result.failEntries[0] == nil and #result.failEntries == 1)
local failure = result.failEntries[1]
assert(failure.failType == "ENUM_FailType_LowTierLevel")
assert(failure.names[0] == nil and #failure.names == 1 and failure.names[1] == object.GetName(avatar.GetId()))

-- case flight.hub default functions/AstralGetObjectInfo functions/AstralGetScannedObjects functions/AstralIsInHub functions/AstralGetHubCenter functions/AstralGetIslandCollapseTime functions/AstralUnitGetLevel functions/AstralUnitGetImage functions/AstralUnitHasAggro
assert(astral.IsInHub() == false and astral.GetHubCenter() == nil)
local objects, units = astral.GetObjects(), astral.GetUnits()
local gate, buoy = astral.GetObjectInfo(objects[1]), astral.GetObjectInfo(objects[2])
assert(gate.isEnabled and gate.position.posX == 300 and gate.collisionRadius == 40)
assert(gate.sectorId and apitype(gate.image) == "TextureId" and apitype(gate.collisionIcon) == "TextureId")
assert(not buoy.isEnabled and buoy.collisionRadius == nil and buoy.sectorId == nil)
assert(astralUnit.GetLevel(units[1]) == 42 and astralUnit.HasAggro(units[1]) and not astralUnit.HasAggro(units[2]))
assert(apitype(astralUnit.GetImage(units[1])) == "TextureId" and astralUnit.GetImage(units[2]) == nil)
local scan = astral.GetScannedObjects()
assert(scan[0] == nil and #scan == 1 and scan[1].type == "ENUM_HubScanInfoObjectType_Ship")
assert(scan[1].elapsedMs == 4200 and scan[1].durationMs == 30000 and scan[1].position.posY == 60)
local island = astral.GetIslandCollapseTime()
assert(island.remainingMs == 540000 and island.durationMs == 900000)
