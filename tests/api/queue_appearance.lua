-- case remort.identity default functions/RemortCanGetRemortsList functions/RemortIsAlt functions/RemortGetMainName functions/RemortSwitchRemort
local bodies, id = remort.GetRemortsList(), avatar.GetId()
assert(remort.CanGetRemortsList() and #bodies == 3 and bodies[1].isPrimary and bodies[2].isActive)
assert(remort.IsAlt(id) and not remort.IsAlt(avatar.GetTarget()))
assert(userMods.FromWString(remort.GetMainName(id)) == userMods.FromWString(bodies[1].name))
assert(not pcall(remort.SwitchRemort, 0.5, true))
remort.SwitchRemort(bodies[3].id, true)
local current = remort.GetRemortsList()
assert(current[3].isActive and not current[2].isActive and remort.IsAlt(id) and remort.GetMainName(id) == nil)
remort.SwitchRemort(bodies[1].id, false)
assert(not remort.IsAlt(id) and remort.GetMainName(id) == nil)

-- case remort.requirements default functions/RemortGetRequirements functions/RemortGetCreateRemortRequirements functions/RemortGetResetRemortRequirements
local general = remort.GetRequirements()
assert(next(general.switchConditions) == nil and next(general.createConditions) == nil and next(general.resetConditions) == nil)
local create, reset = remort.GetCreateRemortRequirements(), remort.GetResetRemortRequirements()
for _, race in ipairs({"Elf","Kanian","Hadagan"}) do
    assert(type(create[race]) == "table" and type(reset[race]) == "table")
end

-- case remort.shared default functions/RemortCreationGetAvatarTemplatesRaceClassInfo functions/RemortGetClassAbilitiesForSharing functions/RemortChooseSharedAbilities
local class = remortCreation.GetAvatarTemplatesRaceClassInfo(0,0,0).classId
assert(apitype(class) == "CharacterClassId")
local list = remort.GetClassAbilitiesForSharing(class)
assert(list[0] == nil and apitype(list[1].spellId) == "SpellId" and not list[1].isSelected)
remort.ChooseSharedAbilities({list[1].spellId})
assert(remort.GetClassAbilitiesForSharing(class)[1].isSelected)
remort.ChooseSharedAbilities({class})
assert(remort.GetClassAbilitiesForSharing(class)[1].isSelected)
remort.ChooseSharedAbilities({})
assert(not remort.GetClassAbilitiesForSharing(class)[1].isSelected)

-- case remort.templates default functions/RemortCreationGetAvatarTemplatesRaceClassInfo functions/RemortCreationGetAvatarTemplate functions/RemortCreationRequestAllVariations events/RemortVariationsInfoChanged
local rc = remortCreation.GetAvatarTemplatesRaceClassInfo(0,0,1)
assert(rc.sysName == "Kanian_Priest" and apitype(rc.name) == "WString" and apitype(rc.description) == "WString")
assert(apitype(rc.classId) == "CharacterClassId" and remortCreation.GetAvatarTemplatesRaceClassInfo(0,0,9) == nil)
local elf = {faction=0, race=1, class=0, sex=0}
assert(not remortCreation.GetAvatarTemplate(elf).hasActualVariationInfo)
local updated
common.RegisterEventHandler(function() updated = remortCreation.GetAvatarTemplate(elf) end, "EVENT_REMORT_VARIATIONS_INFO_CHANGED")
remortCreation.RequestAllVariations()
assert(updated.hasActualVariationInfo and updated.isTrio and updated.pets[1])
assert(updated.maleVariationTemplateInfo.faces[5] == true and not updated.maleVariationTemplateInfo.faces[6])
assert(updated.femaleVariationTemplateInfo.skins[0] == true)

-- case remort.create default functions/RemortCreationCreateAvatar functions/RemortCreationResetAvatar functions/RemortSwitchRemort functions/ChangeRoomGetPlayerIndexes
local template = {faction=0,race=0,class=0,sex=0}
local look = {hairType=2,skinTexture=1,skinColor=0,hairColor=2,face=1,facialType=0,additional=0,morphPresetIndex=1}
local w, read = userMods.ToWString, userMods.FromWString
local bodies = remort.GetRemortsList()
remortCreation.CreateAvatar(bodies[1].name,template,look,nil,nil,nil,nil)
assert(#remort.GetRemortsList() == #bodies)
remortCreation.CreateAvatar(w("Alex"),template,look,nil,nil,nil,nil)
local created = remort.GetRemortsList()[4]
assert(read(created.name) == "Alex" and created.sysRaceName == "Kanian" and not created.isPrimary)
template.class, template.sex = 1, 1
remortCreation.ResetAvatar(w("Refused"),template,look,nil,nil,nil,nil,bodies[1].id)
assert(read(remort.GetRemortsList()[1].name) == read(bodies[1].name))
remortCreation.ResetAvatar(w("Beta"),template,look,nil,nil,nil,nil,created.id)
local reset = remort.GetRemortsList()[4]
assert(reset.id == created.id and read(reset.name) == "Beta" and reset.sysClassName == "PRIEST")
remort.SwitchRemort(created.id, false)
local changed = changeRoom.GetPlayerIndexes().primary
assert(read(changed.name) == "Beta" and changed.sexId == SEX_FEMALE and changed.variations.hair == 2)

-- case salon.variation default functions/ChangeRoomGetTicketCurrencyId functions/ChangeRoomGetAvatarTemplate functions/ChangeRoomGetPlayerIndexes functions/ChangeRoomUse
assert(apitype(changeRoom.GetTicketCurrencyId()) == "CurrencyId")
local template = changeRoom.GetAvatarTemplate(true)
assert(not template.isTrio and template.primaryVariationTemplateInfo.hairs[4] == true)
local before = changeRoom.GetPlayerIndexes().primary
assert(before.sexId == SEX_MALE and before.variations.hair == 4 and apitype(before.name) == "WString")
changeRoom.Use(true, {hairType=2,skinTexture=1,skinColor=0,hairColor=2,face=1,facialType=1,additional=0,morphPresetIndex=1}, nil, nil, nil, nil, 0)
local changed = changeRoom.GetPlayerIndexes().primary.variations
assert(changed.hair == 2 and changed.skin == 1 and changed.body == 1 and changed.facial == 1 and changed.face == 1)

-- case remort.cast default functions/RemortCreationSetScene functions/RemortCreationSetSceneAvatar functions/RemortCreationGetSceneAvatarInfo functions/RemortCreationRemoveSceneAvatar
remortCreation.SetScene(mainForm:GetChildChecked("Control3D",false), "Room")
remortCreation.SetSceneAvatar(remort.GetRemortsList()[1].id)
local cast = remortCreation.GetSceneAvatarInfo()
assert(cast.primaryId and not cast.trio2Id)
remortCreation.RemoveSceneAvatar()
assert(remortCreation.GetSceneAvatarInfo() == nil)

-- case remortCreation.camera default functions/RemortCreationIsZoomEnabled functions/RemortCreationGetSceneAvatarInfo functions/RemortCreationSetScene functions/RemortCreationSetSceneAvatarByTemplate functions/RemortCreationSetCameraPath functions/RemortCreationIsZoomOnFar functions/RemortCreationIsZoomOnFace functions/RemortCreationToggleZoom functions/RemortCreationRemoveScene events/RemortCharacterSceneCameraReady events/RemortZoomTriggerChanged
local ready, zoom = 0, 0
assert(not remortCreation.IsZoomEnabled() and remortCreation.GetSceneAvatarInfo() == nil)
remortCreation.SetScene(mainForm:GetChildChecked("Control3D", false), "Room")
remortCreation.SetSceneAvatarByTemplate({faction=0, race=1, class=0, sex=0}, true, false)
local trio = remortCreation.GetSceneAvatarInfo()
assert(trio.primaryId and trio.trio2Id and trio.trio3Id and trio.trio3Id ~= trio.trio2Id)
common.RegisterEventHandler(function() ready = ready + 1 end, "EVENT_REMORT_CHARACTER_SCENE_CAMERA_READY")
common.RegisterEventHandler(function() zoom = zoom + 1 end, "EVENT_REMORT_ZOOM_TRIGGER_CHANGED")
remortCreation.SetCameraPath("Camera", "Target", 0)
assert(ready == 1 and remortCreation.IsZoomEnabled() and not remortCreation.IsZoomOnFar() and not remortCreation.IsZoomOnFace())
remortCreation.ToggleZoom()
assert(zoom == 1 and remortCreation.IsZoomOnFace())
remortCreation.ToggleZoom()
assert(zoom == 2 and remortCreation.IsZoomOnFar())
remortCreation.RemoveScene()
assert(not remortCreation.IsZoomEnabled() and remortCreation.GetSceneAvatarInfo() == nil)

-- case changeRoom.camera default functions/ChangeRoomIsZoomEnabled functions/ChangeRoomGetSceneAvatarInfo functions/ChangeRoomSetScene functions/ChangeRoomSetSceneAvatarByTemplate functions/ChangeRoomSetCameraPath functions/ChangeRoomIsZoomOnFar functions/ChangeRoomIsZoomOnFace functions/ChangeRoomToggleZoom functions/ChangeRoomRemoveScene events/ChangeRoomCharacterSceneCameraReady events/ChangeRoomZoomTriggerChanged
local ready, zoom = 0, 0
assert(not changeRoom.IsZoomEnabled() and changeRoom.GetSceneAvatarInfo() == nil)
changeRoom.SetScene(mainForm:GetChildChecked("Control3D", false), "Room")
changeRoom.SetSceneAvatarByTemplate(true, true, false)
local trio = changeRoom.GetSceneAvatarInfo()
assert(trio.primaryId and trio.trio2Id and trio.trio3Id and trio.trio3Id ~= trio.trio2Id)
common.RegisterEventHandler(function() ready = ready + 1 end, "EVENT_CHANGE_ROOM_CHARACTER_SCENE_CAMERA_READY")
common.RegisterEventHandler(function() zoom = zoom + 1 end, "EVENT_CHANGE_ROOM_ZOOM_TRIGGER_CHANGED")
changeRoom.SetCameraPath("Camera", "Target", 0)
assert(ready == 1 and changeRoom.IsZoomEnabled() and not changeRoom.IsZoomOnFar() and not changeRoom.IsZoomOnFace())
changeRoom.ToggleZoom()
assert(zoom == 1 and changeRoom.IsZoomOnFace())
changeRoom.ToggleZoom()
assert(zoom == 2 and changeRoom.IsZoomOnFar())
changeRoom.RemoveScene()
assert(not changeRoom.IsZoomEnabled() and changeRoom.GetSceneAvatarInfo() == nil)
