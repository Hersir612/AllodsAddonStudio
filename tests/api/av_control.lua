-- case av.walk default functions/AvatarIsAbleToMove functions/AvatarSetWalkMode functions/AvatarSetFollowTarget events/FollowModeChanged events/AvatarWalkModeChanged
local walks = 0
common.RegisterEventHandler(function() walks=walks+1 end,'EVENT_AVATAR_WALK_MODE_CHANGED')
local a, n, follow = avatar, 0, nil
common.RegisterEventHandler(function(p) n=n+1 follow=p.followObjectId end,'EVENT_FOLLOW_MODE_CHANGED')
assert(a.IsAbleToMove() and not a.IsWalkMode())
a.SetWalkMode(true)
a.SetWalkMode(true)
assert(a.IsWalkMode() and n == 0 and walks == 1)
a.SetFollowTarget(true)
assert(n == 1 and follow ~= nil and follow == a.GetTarget())
a.SetFollowTarget(false)
assert(n == 2 and follow == nil and a.IsWalkMode())
a.SetWalkMode(false)
assert(not a.IsWalkMode() and walks == 2)

-- case av.detectors default functions/AvatarEnableClientDetector functions/AvatarIsClientDetectorEnabled functions/AvatarGetDetectedObjects functions/AvatarIsConditionValid
local a, key = avatar,CLIENT_DETECTOR_QUEST_NPC
assert(not a.IsClientDetectorEnabled(key))
a.EnableClientDetector(key,true)
assert(a.IsClientDetectorEnabled(key) and not a.IsClientDetectorEnabled(CLIENT_DETECTOR_VENDOR_NPC))
a.EnableClientDetector(key,false)
assert(not a.IsClientDetectorEnabled(key))
local ids = a.GetDetectedObjects()
assert(ids[0] == nil and #ids == 2 and ids[1] ~= ids[2])
assert(userMods.FromWString(object.GetName(ids[1])) == 'Торговец Ждан')
assert(userMods.FromWString(object.GetName(ids[2])) == 'Мастер телепорта Ирма')
assert(a.IsConditionValid('PRESENT_IN_BAG') and not a.IsConditionValid('HAS_MOUNT'))
assert(not a.IsConditionValid('NEVER_DEFINED'))

-- case av.inspect default functions/AvatarIsInspectAllowed functions/AvatarStartInspect functions/AvatarIsTargetInspected functions/AvatarEndInspect events/InspectStarted events/InspectFinished
local a, started, finished = avatar,0,0
common.RegisterEventHandler(function() started=started+1 end,'EVENT_INSPECT_STARTED')
common.RegisterEventHandler(function() finished=finished+1 end,'EVENT_INSPECT_FINISHED')
assert(a.IsInspectAllowed())
a.StartInspect(a.GetTarget())
assert(not a.IsTargetInspected() and started == 0)
local mate = group.GetMembers()[2].id
a.SelectTarget(mate)
a.StartInspect(mate)
assert(started == 1 and finished == 0 and a.IsTargetInspected() and a.GetInspectInfo().playerId == mate)
a.EndInspect()
assert(finished == 1 and not a.IsTargetInspected() and a.GetInspectInfo().playerId == nil)
assert(a.GetTarget() == mate)

-- case av.observation default functions/AvatarGetBindedTransport functions/AvatarGetObservedTransport functions/AvatarGetObservedAstralUnit
local a, ship, mob = avatar, hangar.GetShips()[2], astral.GetUnits()[1]
assert(a.GetBindedTransport() == hangar.GetActiveShip() and ship ~= a.GetBindedTransport())
assert(ship and a.GetObservedTransport() == ship and a.GetObservedAstralUnit() == nil)
device.NavigatorZoom(mob)
assert(mob and a.GetObservedAstralUnit() == mob and a.GetObservedTransport() == nil)
assert(a.GetObservedAstralUnit() == device.NavigatorGetZoomedObject())
device.NavigatorZoom(nil)
assert(a.GetObservedTransport() == nil and a.GetObservedAstralUnit() == nil)

-- case av.device default functions/AvatarGetActiveUsableDevice functions/AvatarRunUsableDeviceAction functions/AvatarRunUsableDeviceActionPoint functions/AvatarDeactivateUsableDevice events/DeviceActiveActionChanged
local a, count, source = avatar, 0, nil
local rangeChanges = 0
common.RegisterEventHandler(function() rangeChanges=rangeChanges+1 end,'EVENT_USABLE_DEVICES_CHANGED')
local id = a.GetActiveUsableDevice()
assert(id and object.IsDevice(id))
common.RegisterEventHandler(function(p) count=count+1 source=p.id end,'EVENT_DEVICE_ACTIVE_ACTION_CHANGED')
a.RunUsableDeviceAction(0)
a.RunUsableDeviceActionPoint(0,nil)
a.RunUsableDeviceActionPoint(0,{posX=0})
assert(count == 1 and source == id)
a.RunUsableDeviceActionPoint(0,{posX=1,posY=2,posZ=3})
assert(count == 2 and source == id)
a.DeactivateUsableDevice()
assert(a.GetActiveUsableDevice() == nil and rangeChanges == 0)
a.RunUsableDeviceAction(0)
assert(count == 2)

-- case av.hearth default functions/AvatarUseHearthStone functions/AvatarUseHearthStoneToLocation events/AvatarZoneChanged
local a, changed = avatar, 0
common.RegisterEventHandler(function() changed=changed+1 end,'EVENT_AVATAR_ZONE_CHANGED')
a.UseHearthStone()
assert(changed == 1)
a.UseHearthStoneToLocation(a.GetId())
assert(changed == 1)
a.UseHearthStoneToLocation(a.GetTeleportLocations()[1])
assert(changed == 2)

-- case av.mood default functions/AvatarGetEmoteInfo functions/AvatarClearMood events/UnitMoodChanged
local me, changed = avatar.GetId(), nil
local id = unit.GetMoodEmoteId(me)
local emote = avatar.GetEmoteInfo(id)
assert(emote.id == id and emote.sysName == 'Emote_Sit' and emote.hasMood)
assert(userMods.FromWString(emote.name) == 'Сесть' and userMods.FromWString(emote.aliases[1]) == '/sit')
assert(apitype(emote.image) == 'TextureId' and apitype(emote.description) == 'WString')
common.RegisterEventHandler(function(p) changed=p.unitId end,'EVENT_UNIT_MOOD_CHANGED')
avatar.ClearMood()
assert(changed == me and unit.GetMoodEmoteId(me) == nil)

-- case av.regalia default functions/AvatarGetRegaliaList functions/AvatarSetRegalia events/PlayerRegaliaChanged types/TitleId enums/PlayerRegalia
local me, key = avatar.GetId(), ENUM_PLAYER_REGALIA_TITLE
local titles = avatar.GetRegaliaList(key)
assert(#titles == 2 and titles[1] ~= titles[2] and apitype(titles[1]) == 'TitleId')
assert(userMods.FromWString(titles[1]:GetInfo().name) == 'Покоритель Тэпа')
local changes, last = 0,nil
common.RegisterEventHandler(function(p) changes=changes+1 last=p end,'EVENT_PLAYER_REGALIA_CHANGED')
avatar.SetRegalia(key,titles[2])
assert(changes == 1 and last.playerId == me and last.type == key)
assert(unit.GetPlayerRegalia(me,key) == titles[2])
avatar.SetRegalia(key,titles[2])
assert(changes == 1)
avatar.SetRegalia(key,nil)
assert(changes == 2 and unit.GetPlayerRegalia(me,key) == nil)

-- case av.styles merchant types/BannerId types/PortraitId
local function check(key,kind,field)
    local list = avatar.GetRegaliaList(key)
    assert(#list == 1 and apitype(list[1]) == kind)
    local info = list[1]:GetInfo()
    assert(apitype(info.name) == 'WString' and apitype(info.description) == 'WString')
    assert(apitype(info[field]) == 'TextureId')
    avatar.SetRegalia(key,list[1])
    assert(unit.GetPlayerRegalia(avatar.GetId(),key) == list[1])
end
check(ENUM_PLAYER_REGALIA_BANNER,'BannerId','banner')
check(ENUM_PLAYER_REGALIA_PORTRAIT,'PortraitId','portrait')
