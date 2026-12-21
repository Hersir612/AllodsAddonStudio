-- case flight.stable default functions/MountIsStableExist functions/MountIsMountExist functions/MountGetStableInfo functions/MountGetInfo functions/MountGetMountSkins functions/MountGetSkinInfo functions/MountGetUnitMountHealth functions/MountGetActiveContextActions
assert(mount.IsStableExist() and not mount.IsMountExist(avatar.GetId()))
local stable, horse = mount.GetStableInfo(), mount.GetMounts()[0]
assert(stable.slotsCount == 6 and stable.foodCount == 12 and stable.singleFeedSatiationTime == 1800000)
assert(stable.maxLevel == 10 and stable.maxGrade == 3 and stable.maxExperienceToday == 5000)
local animal, skins = mount.GetInfo(horse), mount.GetMountSkins(horse)
assert(mount.IsMountExist(horse) and animal.id == horse and animal.level == 4 and animal.grade == 2)
assert(animal.experience == 3200 and animal.levelExperience == 3000 and animal.nextLevelExperience == 4500)
assert(animal.currentLevelStats.speed == 9.5 and animal.currentLevelStats.health == 1200)
assert(animal.nextLevelStats.regen == 14 and animal.nextLevelStats.castTimeMs == 3000)
assert(animal.timeTotalLeftMs == nil and apitype(animal.description) == "ValuedText")
assert(skins[0] and skins[1] == mount.GetActiveSkin() and not skins[2])
local skin = mount.GetSkinInfo(skins[1])
assert(skin.id == skins[1] and skin.mountId == horse and skin.enabled and apitype(skin.name) == "WString")
assert(apitype(skin.description) == "WString" and apitype(skin.sourceDescription) == "WString")
local mine, other = mount.GetUnitMountHealth(avatar.GetId()), mount.GetUnitMountHealth(group.GetMembers()[2].id)
assert(mine.health == 940 and mine.healthLimit == animal.currentLevelStats.health)
assert(other.health == 640 and other.healthLimit == 900)
local actions = mount.GetActiveContextActions()
assert(actions[0] == nil and #actions == 1 and avatar.GetContextActionInfo(actions[1]).name)

-- case flight.loan default functions/MountGetInfo
local mine, theirs = mount.GetMounts()[1], mount.GetMounts()[2]
local friend = social.GetFriendList()[0]
assert(mount.GetInfo(theirs).hasLender and mount.GetInfo(theirs).lenderId == friend)
assert(not mount.GetInfo(mine).hasBorrower and not mount.GetInfo(mine).borrowerId)
social.LendMount(friend, mine)
assert(mount.GetInfo(mine).hasBorrower and mount.GetInfo(mine).borrowerId == friend)
social.GetBackMount(mine)
social.GiveBackMount(theirs)
assert(not mount.GetInfo(mine).hasBorrower and not mount.GetInfo(theirs).hasLender)

-- case flight.feed default functions/MountFeed events/StableFoodCountChanged
local horse, food = mount.GetActive(), mount.GetStableInfo().foodCount
local changed = {}
common.RegisterEventHandler(function() table.insert(changed, mount.GetStableInfo().foodCount) end, "EVENT_STABLE_FOOD_CHANGED")
mount.Feed(horse, 0)
mount.Feed(mount.GetExoMount(), 3)
assert(#changed == 0)
mount.Feed(horse, 1)
assert(#changed == 1 and changed[1] == food - 1 and mount.GetActiveSatiation() == mount.GetStableInfo().maxSatiationTime)
mount.Feed(horse)
assert(#changed == 1 and mount.GetStableInfo().foodCount == food - 1)

-- case flight.ride default+step1500 functions/MountGetActive functions/MountGetExoMount functions/MountGetActiveTimeLeftMs functions/MountRide functions/MountDismount functions/MountSetSkin events/ActiveMountChanged events/ActiveMountSkinChanged
local horse, exo = mount.GetActive(), mount.GetExoMount()
local skins = mount.GetMountSkins(horse)
local changes, looks = 0, 0
common.RegisterEventHandler(function() changes = changes + 1 end, "EVENT_ACTIVE_MOUNT_CHANGED")
common.RegisterEventHandler(function() looks = looks + 1 end, "EVENT_ACTIVE_MOUNT_SKIN_CHANGED")
assert(horse == mount.GetMounts()[0] and mount.GetActiveTimeLeftMs() == nil)
assert(mount.GetInfo(exo).isExoMount and mount.GetInfo(exo).timeTotalLeftMs == 86400000)
mount.SetSkin(skins[0])
assert(looks == 1 and mount.GetActiveSkin() == skins[0] and not pcall(mount.SetSkin, skins[0]))
mount.Dismount()
assert(changes == 1 and looks == 2 and mount.GetActive() == nil and mount.GetActiveSkin() == nil)
local look = mount.GetMountSkins(exo)[0]
mount.Ride(look)
assert(not mount.GetActive() and mount.GetInfo(exo).currentLevelStats.castTimeMs == 1500)
Global("AouiAfterStep", function()
    assert(mount.GetActive() == exo and mount.GetActiveSkin() == look and changes == 2 and looks == 3)
    assert(mount.GetActiveTimeLeftMs() == mount.GetInfo(exo).timeActivatedLeftMs and mount.GetActiveTimeLeftMs() > 0)
end)

-- case flight.metamorph vessel functions/MountGetMetamorph functions/MountGetMetamorphName functions/MountSetMetamorphSkin
local meta = mount.GetMetamorph()
local looks = mount.GetMountSkins(meta)
assert(meta == mount.GetActive() and mount.GetMetamorphName() == mount.GetInfo(meta).name)
assert(mount.GetActiveSkin() == looks[0])
mount.SetMetamorphSkin(looks[1])
assert(mount.GetActiveSkin() == looks[1] and mount.GetSkinInfo(looks[1]).name ~= mount.GetMetamorphName())

-- case flight.mountLabel default functions/MountGetValuedObject functions/MountHasSwitchCost
local id = mount.GetActive()
local looks = mount.GetMountSkins(mount.GetMetamorph())
assert(not mount.HasSwitchCost(looks[0]) and mount.HasSwitchCost(looks[1]))
local wrapped = mount.GetValuedObject(id)
assert(wrapped:GetType() == VAL_OBJ_TYPE_MOUNT and wrapped:GetText() == mount.GetInfo(id).name)
assert(wrapped:GetId() == wrapped:GetText() and apitype(wrapped:GetImage()) == "TextureId")
assert(not rawequal(wrapped, mount.GetValuedObject(id)) and mount.GetValuedObject(nil) == nil)

-- case flight.mountTalents default functions/MountGetTalentInfo functions/MountGetTalentCurrency functions/MountGetAvailableTalents functions/MountGetSelectedTalents functions/MountSelectTalents types/MountTalentId types/MountTalentGroupId events/StableMountTalentsChanged
local horse = mount.GetActive()
local slots = mount.GetAvailableTalents(horse)
assert(apitype(mount.GetTalentCurrency()) == "CurrencyId" and mount.GetAvailableTalents(mount.GetExoMount()) == nil)
assert(slots[0] == nil and #slots == 2 and slots[2].hasCustomRank and not slots[1].hasCustomRank)
local a, b = slots[1].talents, slots[2].talents
assert(a[0] == nil and #a == 2 and apitype(a[1]) == "MountTalentId")
local info, resource = mount.GetTalentInfo(a[1]), a[1]:GetInfo()
assert(info.price == 120 and info.price == resource.price and info.unlock == resource.unlock and apitype(info.unlock) == "UnlockId")
local unlock = a[2]:GetInfo().unlockItems[0]
assert(apitype(unlock) == "ItemId" and unlock == mount.GetTalentInfo(a[2]).unlockItems[0])
local group = info.conflictGroups[0]
assert(apitype(group) == "MountTalentGroupId" and next(group:GetInfo()) == nil)
assert(group == mount.GetTalentInfo(b[2]).talentGroups[0] and group ~= info.talentGroups[0])
local before = mount.GetSelectedTalents(horse)
assert(before[0] == nil and before[1] == a[2] and before[2] == false)
local changed = {}
common.RegisterEventHandler(function(p) table.insert(changed, p.id) end, "EVENT_STABLE_MOUNT_TALENTS_CHANGED")
mount.SelectTalents(horse, {a[1], b[2]})
assert(#changed == 0 and mount.GetSelectedTalents(horse)[1] == before[1])
mount.SelectTalents(horse, {a[2], b[1]})
local after = mount.GetSelectedTalents(horse)
assert(#changed == 1 and changed[1] == horse and after[1] == a[2] and after[2] == b[1])
