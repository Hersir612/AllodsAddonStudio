-- case av.talents default functions/AvatarApplyStoredTalents functions/AvatarCanUpdateBaseTalent functions/AvatarCanUpdateFieldTalent functions/AvatarClearStoredTalents functions/AvatarGetBaseTalentInfo functions/AvatarGetFieldTalentInfo functions/AvatarStoreBaseTalent functions/AvatarStoreFieldTalent functions/AvatarGetCommonFieldTalentInfo events/TalentsChanged
local a, n = avatar,0
common.RegisterEventHandler(function() n=n+1 end,'EVENT_TALENTS_CHANGED')
assert(a.GetBaseTalentInfo(0,0).isLearned and a.GetFieldTalentInfo(1,2,2).isEmpty)
assert(not a.CanUpdateBaseTalent(1,2) and not a.CanUpdateFieldTalent(9,9,9))
local field = a.GetCommonFieldTalentInfo(1)
assert(userMods.FromWString(field.name) == 'Оружие' and field.image and not a.GetCommonFieldTalentInfo(0))
local function mark()
    assert(a.CanUpdateBaseTalent(2,2) and a.CanUpdateFieldTalent(0,1,1))
    a.StoreBaseTalent(2,2)
    a.StoreFieldTalent(0,1,1)
end
local spent = a.GetSpentTalentPoints()
mark()
a.ClearStoredTalents()
a.ApplyStoredTalents()
assert(n == 0 and a.GetSpentTalentPoints() == spent)
mark()
assert(not a.GetBaseTalentInfo(2,2).isLearned and not a.GetFieldTalentInfo(0,1,1).isLearned)
a.ApplyStoredTalents()
assert(n == 1 and a.GetSpentTalentPoints() == spent+1)
assert(a.GetBaseTalentInfo(2,2).currentRank == 1 and a.GetFieldTalentInfo(0,1,1).isLearned)

-- case av.links merchant functions/AvatarGetLinkedTalents
local spell, linked = unpack(avatar.GetSpellBook())
local ability = avatar.GetAbilities()[1]
local pair = avatar.GetLinkedTalents(spell)
assert(#pair == 2 and pair[0] == nil and pair[1] == linked and pair[2] == ability)
assert(avatar.GetLinkedTalents(ability)[1] == spell and not next(avatar.GetLinkedTalents(linked)))

-- case av.build default functions/AvatarGetActiveBuild functions/AvatarGetViewedBuild functions/AvatarSetActiveBuild functions/AvatarSetViewedBuild
local a = avatar
assert(a.GetActiveBuild() == 0 and a.GetViewedBuild() == 0)
a.SetViewedBuild(2)
assert(a.GetActiveBuild() == 0 and a.GetViewedBuild() == 2)
a.SetViewedBuild(20)
assert(a.GetViewedBuild() == 2)
a.SetActiveBuild(1)
assert(a.GetViewedBuild() == 1 and a.GetActiveBuild() == 1)
a.SetActiveBuild(2)
assert(a.GetViewedBuild() == 1 and a.GetActiveBuild() == 1)

-- case av.preset default functions/AvatarSetRitualActivePreset events/EquipmentActivePresetChanged
local n, result = 0,nil
common.RegisterEventHandler(function(p) n=n+1 result=p.value end,'EVENT_EQUIPMENT_ACTIVE_PRESET_CHANGED')
avatar.SetRitualActivePreset(DUMMY_TYPE_PRIMARY)
assert(n == 0 and avatar.GetRitualActivePreset() == DUMMY_TYPE_PRIMARY)
avatar.SetRitualActivePreset(DUMMY_TYPE_SECONDARY)
assert(n == 1 and result == DUMMY_TYPE_SECONDARY and avatar.GetRitualActivePreset() == result)

-- case av.actions default functions/AvatarGetContextActions functions/AvatarGetContextActionInfo functions/AvatarGetContextActionShortInfo functions/AvatarGetContextActionCooldown
local a, actions = avatar,avatar.GetContextActions(false)
assert(#actions == 2 and actions[0] == nil and #a.GetContextActions() == 3)
local talk, skill = a.GetContextActionInfo(actions[1]),a.GetContextActionInfo(actions[2])
assert(talk.id == actions[1] and talk.sysType == 'ENUM_CONTEXT_ACTION_TYPE_NPC_TALK')
assert(talk.enabled and talk.priority == 10 and userMods.FromWString(talk.name) == 'Заговорить')
assert(talk.objectId and not a.GetContextActionShortInfo(actions[1]).cooldown)
assert(not skill.enabled and skill.spellId == a.GetSpellBook()[1])
local short, cd = a.GetContextActionShortInfo(actions[2]),a.GetContextActionCooldown(actions[2])
assert(short.name == nil and short.priority == nil and short.enabled == skill.enabled)
assert(cd.durationMs == 8000 and cd.remainingMs == 3200 and short.cooldown.remainingMs == cd.remainingMs)

-- case av.panel default functions/AvatarBindEmoteToActionPanel functions/AvatarBindItemToActionPanel functions/AvatarBindMountMetamorphToActionPanel functions/AvatarBindMountSkinToActionPanel functions/AvatarBindMountToActionPanel functions/AvatarSaveActionPanel functions/AvatarSwapActionsInActionPanel functions/AvatarUnBindFromActionPanel
local a, item, emote = avatar,avatar.GetInventoryItemId(1),avatar.GetEmotes()[1]
local horse = mount.GetMounts()[0]
local skin = mount.GetMountSkins(horse)[0]
local class = a.GetClass()
local before = a.SaveActionPanel(class,0)
a.BindItemToActionPanel(item,7)
a.BindEmoteToActionPanel(emote,8)
a.BindMountToActionPanel(horse,9)
a.BindMountSkinToActionPanel(skin,10)
a.BindMountMetamorphToActionPanel(11)
assert(a.GetActionInfo(7).id == item and a.GetActionInfo(8).id == emote)
assert(a.GetActionInfo(9).id == horse and a.GetActionInfo(10).id == skin)
assert(a.GetActionInfo(11).type == ACTION_TYPE_MOUNT_METAMORPH and a.GetActionInfo(11).id == mount.GetMetamorph())
a.SwapActionsInActionPanel(7,8)
assert(a.GetActionInfo(7).id == emote and a.GetActionInfo(8).id == item)
a.UnBindFromActionPanel(8)
assert(a.GetActionInfo(8) == nil and a.GetActionInfo(7).id == emote)
local edited = a.SaveActionPanel(class,0)
assert(type(edited) == 'string' and edited ~= before and edited == a.SaveActionPanel(class,0))

-- case av.talentCurrency merchant types/TalentCurrency
local a = avatar
local points, ruby = a.GetCurrencyId('TalentPoint'), a.GetCurrencyId('Ruby')
assert(points and ruby and points ~= ruby)
assert(points:GetInfo().sysName == 'TalentPoint' and ruby:GetInfo().sysName == 'Ruby')
local function expect(base,field)
    assert(a.GetViewedBuildFreeTalentPoints() == base and a.GetCurrencyValue(points).value == base)
    assert(a.GetViewedBuildFreeRubyPoints() == field and a.GetCurrencyValue(ruby).value == field)
end
expect(3,2)
assert(a.CanUpdateBaseTalent(0,0))
a.StoreBaseTalent(0,0)
a.ApplyStoredTalents()
expect(2,2)
assert(a.CanUpdateFieldTalent(0,0,0))
a.StoreFieldTalent(0,0,0)
a.ApplyStoredTalents()
expect(2,1)

-- case av.classForm fallen+step events/AvatarClassFormChanged
local a, n, form = avatar, 0, nil
common.RegisterEventHandler(function()
    n=n+1
    form=unit.GetCharacterForm(a.GetId())
end,'EVENT_AVATAR_CLASS_FORM_CHANGED')
a.Respawn()
Global('AouiAfterStep',function()
    a.FinallyRespawn()
    local spell = a.GetSpellBook()[1]
    assert(a.IsAlive() and unit.GetCharacterForm(a.GetId()) == nil and spellLib.CanRunAvatar(spell))
    a.RunSpell(spell)
    assert(n == 1 and form == unit.GetCharacterForm(a.GetId()) and form:GetInfo().sysName == 'CharacterForm_Shadow')
    a.RunSpell(spell)
    assert(n == 1 and not spellLib.CanRunAvatar(spell))
end)
