-- case units.kinds default functions/AvatarGetUnitList functions/ObjectGetName functions/ObjectIsUnit functions/ObjectIsExist functions/ObjectIsFar functions/ObjectIsPlayer functions/UnitIsPlayer functions/ObjectIsMob functions/ObjectHasMobVisual functions/ObjectIsAstralUnit
local me, dummy = avatar.GetId(), avatar.GetTarget()
local visible, seen = avatar.GetUnitList(), {}
assert(visible[0] == nil and visible[1] ~= nil)
for _, id in ipairs(visible) do
    assert(id ~= me and not seen[id] and object.IsUnit(id) and object.IsExist(id))
    assert(apitype(object.GetName(id)) == "WString" and unit.IsPlayer(id) == object.IsPlayer(id))
    seen[id] = userMods.FromWString(object.GetName(id))
    assert(object.IsAstralUnit(id) == (seen[id] == "Астральный хищник"))
end
assert(not object.IsFar(dummy) and seen[dummy] == "Тренировочный манекен" and object.IsMob(dummy) and object.HasMobVisual(dummy))
assert(object.IsPlayer(me) and not object.IsMob(me) and not object.HasMobVisual(me))
assert(not object.IsPlayer(dummy) and not unit.IsPlayer(dummy))

-- case units.pet default functions/UnitGetActivePet functions/UnitGetPetOwner functions/UnitGetFollowerMaster functions/UnitGetFollowers functions/UnitIsPet functions/ObjectIsPet functions/ObjectIsInCombat
local me = avatar.GetId()
local pet = unit.GetActivePet(me)
assert(pet and object.IsPet(pet) and unit.IsPet(pet) and not object.IsPet(me))
assert(unit.GetPetOwner(pet) == me and unit.GetFollowerMaster(pet) == me)
assert(unit.GetFollowerMaster(me) == nil and unit.GetActivePet(group.GetMembers()[2].id) == nil)
assert(userMods.FromWString(object.GetName(pet)) == "Волчок")
assert(object.IsInCombat(pet) and not object.IsInCombat(me))
local followers = unit.GetFollowers(me)
assert(followers[1] == pet and not followers[2])

-- case units.boss raid functions/UnitGetTarget functions/UnitGetPrimaryTarget functions/UnitCanSelectTarget functions/UnitHasBossPlate functions/UnitGetMobActionProgress functions/ObjectGetDistance
local boss
for _, id in ipairs(avatar.GetUnitList()) do
    if userMods.FromWString(object.GetName(id)) == "Бартош" then boss = id end
end
assert(boss and not object.IsPlayer(boss) and unit.HasBossPlate(boss))
assert(unit.CanSelectTarget(boss) and unit.GetMobActionProgress(boss) == nil)
assert(unit.GetPrimaryTarget(boss) == raid.GetMembers()[1][2].id)
assert(unit.GetTarget(avatar.GetId()) == nil and object.GetDistance(boss, true) == 20)

-- case units.range default functions/ObjectGetPos functions/ObjectGetDistance functions/ObjectIsInUsageRange functions/UnitGetTarget
local me, dummy = avatar.GetId(), avatar.GetTarget()
assert(unit.GetTarget(me) == dummy and unit.GetTarget(dummy) == nil)
local pos = object.GetPos(dummy)
assert(pos.posX == 1215 and pos.posY == 808 and pos.posZ == 30)
assert(object.GetDistance(dummy, true) == 17 and object.GetDistance(dummy, false) == 17)
assert(not object.IsInUsageRange(dummy) and object.IsInUsageRange(unit.GetActivePet(me)))

-- case units.transport default functions/UnitGetTransport functions/UnitGetZonesMapId functions/ObjectIsDevice functions/ObjectIsTransport functions/ObjectHasBuffManager
local me, dummy = avatar.GetId(), avatar.GetTarget()
local ship = unit.GetTransport(me)
assert(ship and object.IsTransport(ship) and unit.GetTransport(dummy) == nil)
assert(object.HasBuffManager(ship) and object.HasBuffManager(me))
assert(not object.HasBuffManager(avatar.GetSpellBook()[1]))
assert(object.IsDevice(transport.GetDevices(ship)[1]) and not object.IsDevice(dummy))
assert(not object.IsTransport(me) and unit.GetZonesMapId(dummy) == nil)
assert(cartographer.GetZonesMapInfo(unit.GetZonesMapId(me)).sysName == "ZoneLeague1")
assert(cartographer.GetZonesMapInfo(unit.GetZonesMapId(group.GetMembers()[2].id)).sysName == "ZoneLeague2")

-- case units.player default types/LuaSexInfoPart types/CharacterFormId functions/UnitGetSex functions/UnitGetClassId functions/UnitGetCharacterForm functions/UnitGetMoodEmoteId functions/UnitIsGreat functions/UnitIsRitualEnabled functions/UnitGetVeteranRank functions/UnitGetPlayerRegalia
local me, target = avatar.GetId(), avatar.GetTarget()
assert(object.IsPlayer(me) and unit.IsGreat(me) and unit.IsRitualEnabled(me))
local sex = unit.GetSex(me)
assert(sex.sex == 1 and apitype(sex.name) == "WString" and apitype(sex.raceSexName) == "WString")
assert(unit.GetClassId(me):GetInfo().className == "WARRIOR" and unit.GetClassId(target) == nil)
assert(unit.GetClassId(group.GetMembers()[2].id):GetInfo().className == "PRIEST")
local form = unit.GetCharacterForm(me)
assert(apitype(form) == "CharacterFormId" and form == unit.GetCharacterForm(me))
local info = form:GetInfo()
assert(info.sysName == "CharacterForm_BattleStance" and apitype(info.name) == "WString")
assert(apitype(info.image) == "TextureId")
assert(avatar.GetEmoteInfo(unit.GetMoodEmoteId(me)).sysName == "Emote_Sit")
local rank = unit.GetVeteranRank(me)
assert(userMods.FromWString(rank.name) == "Ветеран Лиги")
assert(userMods.FromWString(rank.description) == "Три года в строю.")
assert(apitype(unit.GetPlayerRegalia(me, ENUM_PLAYER_REGALIA_TITLE)) == "TitleId")

-- case units.members default functions/UnitGetTrioInfo functions/UnitGetGuildInfo functions/UnitIsAfk functions/UnitIsPlayerSameShard
local members = group.GetMembers()
local healer, scout = members[2].id, members[3].id
local guildInfo = unit.GetGuildInfo(healer)
assert(userMods.FromWString(guildInfo.name) == "Тихая Гавань" and guildInfo.guildId == 8100)
assert(guildInfo.rank == 3 and guildInfo.level == 5 and unit.IsPlayerSameShard(healer))
assert(unit.IsAfk(scout) and not unit.IsAfk(healer) and not unit.IsAfk(avatar.GetTarget()))
assert(unit.GetTrioInfo(healer) == nil)
local trio = unit.GetTrioInfo(scout)
assert(userMods.FromWString(trio.name2) == "Разведчица" and userMods.FromWString(trio.name3) == "Разведчик-младший")

-- case units.patron default functions/UnitGetFairyInfo functions/UnitGetFairyPowerBonus functions/UnitGetFairyZodiacSignInfo
local me = avatar.GetId()
assert(unit.GetFairyPowerBonus(me) == 180)
local sign = unit.GetFairyZodiacSignInfo(me)
assert(sign.sysName == "Zodiac_Lion" and sign.image ~= nil)
assert(apitype(sign.name) == "WString" and apitype(sign.description) == "WString")
assert(unit.GetFairyInfo(group.GetMembers()[2].id).isExist == false)

-- case units.combat default functions/UnitGetHealAbsorbPoolInfo functions/UnitGetOvertipTexture functions/UnitGetQuality functions/UnitGetTitle
local me, dummy = avatar.GetId(), avatar.GetTarget()
assert(unit.GetQuality(me) == UNIT_QUALITY_COMMON and unit.GetQuality(dummy) == UNIT_QUALITY_ELITE)
assert(unit.GetOvertipTexture(dummy) ~= nil and unit.GetOvertipTexture(me) == nil)
assert(userMods.FromWString(unit.GetTitle(dummy)) == "")
local pool = unit.GetHealAbsorbPoolInfo(dummy)
assert(pool.healAbsorbValue == 1500 and pool.healAbsorbLimit == 4000 and pool.healAbsorbFactor == 0.35)
assert(unit.GetHealAbsorbPoolInfo(me) == nil)

-- case units.names default functions/UnitGetUnitValuedObject functions/UnitGetPlayerValuedObject
local me, dummy = avatar.GetId(), avatar.GetTarget()
local creature = unit.GetUnitValuedObject(dummy)
assert(apitype(creature) == "ValuedObjectLua" and creature:GetType() == VAL_OBJ_TYPE_CREATURE)
local name, shard = object.GetName(me), userMods.ToWString("Тенсес")
local player = unit.GetPlayerValuedObject(name, shard, avatar.GetUniqueId())
assert(player:GetType() == VAL_OBJ_TYPE_PLAYER and player:GetId() == avatar.GetUniqueId())
assert(userMods.FromWString(player:GetShardName()) == "Тенсес")

-- case units.vendor default functions/ObjectIsVendor functions/ObjectGetInteractorInfo functions/ObjectGetInteractorQuests functions/ObjectHasQuest functions/ObjectHasWorldSecret functions/UnitCanHaveEnemy functions/UnitIsTrainer functions/UnitGetTrainerClass
local vendor
for _, id in ipairs(avatar.GetUnitList()) do
    if userMods.FromWString(object.GetName(id)) == "Торговец Ждан" then vendor = id end
end
assert(vendor and object.IsVendor(vendor) and object.HasQuest(vendor) and object.HasWorldSecret(vendor))
local info = object.GetInteractorInfo(vendor)
assert(info.interactorId == vendor and info.isVendor and type(info.vendorType) == "number")
local quests = object.GetInteractorQuests(vendor)
for _, k in ipairs({"readyToGive","readyToAccept","soonToGive","soonToAccept"}) do assert(type(quests[k]) == "table", k) end
assert(unit.IsTrainer(vendor) and not unit.CanHaveEnemy(vendor) and unit.CanHaveEnemy(avatar.GetId()))
local class = unit.GetTrainerClass(vendor)
assert(class.className == "WARRIOR" and class.manaType == MANA_TYPE_ENERGY and apitype(class.name) == "WString")
assert(not unit.IsTrainer(avatar.GetTarget()) and unit.GetTrainerClass(avatar.GetTarget()) == nil)

-- case units.corpse default functions/ObjectIsDead functions/UnitIsFatalityDeath functions/UnitHasRelatedQuestObjectives functions/UnitGetRelatedQuestObjectives functions/UnitGetRelatedGoals functions/UnitGetFactionId functions/UnitGetReputationLevel
local wolf
for _, id in ipairs(avatar.GetUnitList()) do
    if userMods.FromWString(object.GetName(id)) == "Волк чащи" then wolf = id end
end
assert(wolf and object.IsDead(wolf) and unit.IsFatalityDeath(wolf))
assert(not object.IsDead(avatar.GetTarget()) and not unit.IsFatalityDeath(avatar.GetTarget()))
assert(apitype(unit.GetFactionId(wolf)) == "FactionId" and type(unit.GetReputationLevel(wolf)) == "number" and unit.GetReputationLevel(wolf) == REPUTATION_LEVEL_NEUTRAL)
assert(unit.HasRelatedQuestObjectives(wolf) and unit.GetRelatedGoals(wolf) == nil)
local goals = unit.GetRelatedQuestObjectives(wolf)
assert(goals[0] and avatar.GetQuestObjectiveInfo(goals[0]) and unit.HasRelatedQuestObjectives(wolf, goals[0]))

-- case buffs.list default functions/ObjectGetBuffs functions/ObjectGetBuffCount functions/ObjectGetBuffBySysName functions/ObjectGetBuffsWithProperties functions/ObjectGetBuffsInfo functions/ObjectGetBuffInfo functions/ObjectIsValidBuff
local me, dummy = avatar.GetId(), avatar.GetTarget()
local ids, infos = object.GetBuffs(me), object.GetBuffsInfo(me)
assert(ids[0] == nil and #ids == 3 and object.GetBuffCount(me) == #ids)
assert(#object.GetBuffsWithProperties(me, true, true) == 3)
local negative = object.GetBuffsWithProperties(dummy, false, true)
assert(#negative == 1 and negative[1] == object.GetBuffBySysName(dummy, "TrainingWeakness"))
assert(object.GetBuffBySysName(me, "TrainingWeakness") == nil)
local partial = object.GetBuffsInfo(ids, false)
for _, id in ipairs(ids) do
    local info = infos[id]
    assert(info.id == id and info.ownerId == me and object.IsValidBuff(id))
    assert(apitype(info.buffId) == "BuffId" and not object.IsValidBuff(info.buffId))
    assert(info.isPositive and info.isNeedVisualize and type(info.priority) == "number")
    assert(type(info.groups) == "table" and type(info.gainSpells) == "table")
    assert(partial[id].id == id and partial[id].ownerId == me and partial[id].name == nil)
    local resource = object.GetBuffInfo(id, true, true)
    assert(resource.id == nil and resource.ownerId == nil and resource.sysName == info.sysName)
    assert(object.GetBuffInfo(info.buffId).sysName == info.sysName)
end

-- case buffs.producers default functions/ObjectGetBuffProducer functions/ObjectGetBuffRanks
local me = avatar.GetId()
local stance = object.GetBuffBySysName(me, "WarriorBattleStance")
local food = object.GetBuffBySysName(me, "FoodWellFed")
local source = object.GetBuffProducer(stance)
assert(source.casterId == me and apitype(source.spellId) == "SpellId" and source.abilityId == nil)
local modifier = object.GetBuffProducer(food)
assert(modifier.casterId == nil and modifier.mapModifierId ~= nil)
local ranks = object.GetBuffRanks(object.GetBuffInfo(stance).buffId)
assert(#ranks == 3 and not ranks[0] and apitype(ranks[1]) == "BuffId")
assert(#object.GetBuffRanks(object.GetBuffInfo(food).buffId) == 1)

-- case buffs.remove default functions/ObjectRemoveBuff functions/ObjectIsValidBuff events/ObjectBuffRemoved
local me, dummy = avatar.GetId(), avatar.GetTarget()
local stance = object.GetBuffBySysName(me, "WarriorBattleStance")
local aura = object.GetBuffBySysName(me, "FactionExpeditionSupporter")
local weakness = object.GetBuffBySysName(dummy, "TrainingWeakness")
local info = object.GetBuffInfo(stance)
local removed
common.RegisterEventHandler(function(p) removed = p end, "EVENT_OBJECT_BUFF_REMOVED", {objectId=me})
object.RemoveBuff(aura)
object.RemoveBuff(weakness)
assert(not removed and object.IsValidBuff(aura) and object.IsValidBuff(weakness))
assert(select("#", object.RemoveBuff(stance)) == 0)
assert(not object.IsValidBuff(stance) and object.GetBuffCount(me) == 2)
assert(removed.objectId == me and removed.buffId == stance and removed.casterId == me)
assert(removed.sysName == info.sysName and removed.resourceId:IsEqual(info.buffId))
assert(removed.interfacePriority == info.priority and removed.isNeedVisualize == info.isNeedVisualize)
assert(userMods.FromWString(removed.buffName) == userMods.FromWString(info.name))

-- case buffs.tooltip default functions/ObjectGetBuffDynamicInfo functions/ObjectGetBuffTooltipInfo
local dummy = avatar.GetTarget()
local id = object.GetBuffBySysName(dummy, "TrainingWeakness")
local dynamic = object.GetBuffDynamicInfo(id)
assert(dynamic.stackCount == 3 and dynamic.remainingMs == 12500 and dynamic.durationMs == 20000)
local tip = object.GetBuffTooltipInfo(id)
assert(tip.ownerId == dummy and tip.stackCount == dynamic.stackCount and tip.isNeedVisualizeDuration)
assert(tip.durationMs == dynamic.durationMs and tip.remainingMs == dynamic.remainingMs)
assert(apitype(tip.description) == "ValuedText" and tip.texture ~= nil)
local raw = object.GetBuffTooltipInfo(object.GetBuffInfo(id).buffId)
assert(apitype(raw.description) == "WString" and raw.texture ~= nil)
assert(userMods.FromWString(raw.name) == userMods.FromWString(tip.name))
assert(raw.ownerId == nil and raw.durationMs == nil and raw.stackCount == nil)

-- case buffs.keys default functions/ObjectGetBuffInstances functions/ObjectGetBuffSysName enums/UIBuffPriority
local me = avatar.GetId()
local id = object.GetBuffBySysName(me, "FoodWellFed")
local info = object.GetBuffInfo(id)
assert(info.priority == ENUM_UIBuffPriority_Normal)
assert(ENUM_UIBuffPriority_Low < ENUM_UIBuffPriority_Normal and ENUM_UIBuffPriority_Normal < ENUM_UIBuffPriority_Medium)
assert(ENUM_UIBuffPriority_Medium < ENUM_UIBuffPriority_High and ENUM_UIBuffPriority_High < ENUM_UIBuffPriority_Absolute)
for _, key in ipairs({id, info.buffId}) do
    assert(object.GetBuffSysName(key) == "FoodWellFed")
end
for _, key in ipairs({info.sysName, info.buffId}) do
    local ids = object.GetBuffInstances(me, key)
    assert(#ids == 1 and ids[1] == id and not ids[0])
    assert(next(object.GetBuffInstances(avatar.GetTarget(), key)) == nil)
end
local same = object.GetBuffInstances(me, info.priority)
assert(#same == 3 and not same[0])
for _, buff in ipairs(same) do assert(object.GetBuffInfo(buff).priority == info.priority) end
assert(next(object.GetBuffInstances(me, ENUM_UIBuffPriority_High)) == nil)
assert(next(object.GetBuffInstances(me, tostring(info.priority))) == nil)

-- case units.tracking default functions/ObjectsGetTracks functions/ObjectsGetTrackInfo
local tracks = objects.GetTracks()
assert(tracks[0] and not tracks[1])
local info = objects.GetTrackInfo(tracks[0])
assert(info.id == tracks[0] and info.objectId == group.GetMembers()[2].id)
assert(info.sysName == "Track_Standard" and info.level == unit.GetLevel(info.objectId))
assert(userMods.FromWString(info.playerName) == "Хорунжий Лиги" and apitype(info.text) == "WString")
assert(info.durationMs == 600000 and info.remainingMs == 421000)

-- case units.projection default functions/ObjectAddToProjected functions/ObjectGetInstantProjectedInfo functions/ObjectGetProjectedInfo functions/ObjectRemoveFromProjected
local id = avatar.GetTarget()
local function check(info)
    assert(info.canProject == true and type(info.isLos) == "boolean")
    assert(math.abs(info.posX) <= 1 and math.abs(info.posY) <= 1)
    assert(info.playerDistance == object.GetDistance(id) and info.cameraDistance >= 0)
end
assert(object.GetProjectedInfo(id) == nil)
check(object.GetInstantProjectedInfo(id, ATTACHED_OBJECT_POS_UP))
assert(object.GetProjectedInfo(id) == nil)
assert(select("#", object.AddToProjected(id, ATTACHED_OBJECT_POS_UP)) == 0)
check(object.GetProjectedInfo(id))
assert(select("#", object.RemoveFromProjected(id)) == 0)
assert(object.GetProjectedInfo(id) == nil)

-- case units.attachment default functions/ObjectAttachWidget3D functions/ObjectDetachWidget3D functions/ObjectDetachAllWidgets3D
local id, me = avatar.GetTarget(), avatar.GetId()
local scene = mainForm:GetChildChecked("Control3D", false)
local a, b = mainForm:GetChildChecked("Panel", false), mainForm:GetChildChecked("Button", false)
assert(not pcall(object.AttachWidget3D, id, a, b, 0))
for _, widget in ipairs({a,b}) do
    scene:AddWidget3D(widget)
    assert(not widget:IsVisibleEx())
    assert(select("#", object.AttachWidget3D(id, scene, widget, 1)) == 0)
    assert(widget:IsVisibleEx())
end
object.DetachWidget3D(id, a)
assert(not a:IsVisibleEx() and b:IsVisibleEx() and scene:IsAddedAsWidget3D(a))
object.AttachWidget3D(id, scene, a, 0)
object.DetachAllWidgets3D(me)
assert(a:IsVisibleEx() and b:IsVisibleEx())
object.DetachAllWidgets3D(id)
assert(not a:IsVisibleEx() and not b:IsVisibleEx())

-- case units.marks default functions/ObjectAttachWidget2D functions/ObjectDetachWidget2D functions/ObjectHighlight functions/ObjectSetCutTerrainArea functions/ObjectStartCheckDiminishing functions/ObjectGetDiminishingState
local id = avatar.GetTarget()
assert(select("#", object.AttachWidget2D(id, mainForm, ATTACHED_OBJECT_POS_UP)) == 0)
assert(select("#", object.DetachWidget2D(id, mainForm)) == 0)
object.AttachWidget2D(id, mainForm, ATTACHED_OBJECT_POS_BOTTOM)
assert(select("#", object.DetachWidget2D(id)) == 0)
assert(select("#", object.Highlight(id, "SELECTION", {r=1,g=0,b=0,a=1})) == 0)
assert(select("#", object.Highlight(id, "SELECTION", nil)) == 0)
assert(select("#", object.SetCutTerrainArea(id, 1, 2)) == 0)
assert(select("#", object.SetCutTerrainArea(nil, 1, 2)) == 0)
assert(select("#", object.StartCheckDiminishing(id)) == 0)
assert(object.GetDiminishingState(id)[ENUM_DiminishingGroup_Stun] == 2)

-- case units.classId default functions/AvatarGetClassId functions/UnitGetClassId types/CharacterClassId
local class = avatar.GetClassId()
assert(apitype(class) == "CharacterClassId" and class.className == avatar.GetClass())
assert(class == unit.GetClassId(avatar.GetId()) and class:IsEqual(avatar.GetClassId()))
local priest = unit.GetClassId(group.GetMembers()[2].id)
local ids = {[class] = "WARRIOR", [priest] = "PRIEST"}
assert(ids[avatar.GetClassId()] == "WARRIOR" and ids[unit.GetClassId(group.GetMembers()[2].id)] == "PRIEST")
for id, expected in pairs(ids) do
    local info = id:GetInfo()
    assert(info.className == expected and id.className == expected and apitype(info.name) == "WString")
    assert(userMods.FromWString(info.name) == userMods.FromWString(id.name))
    assert(type(info.manaType) == "number" and string.match(info.sysManaType, "^ENUM_ManaType_"))
    assert(apitype(info.greatName) == "WString" and apitype(info.raceClassName) == "WString")
    assert(type(info.sharedAbilities) == "table" and type(info.sharedSpells) == "table")
    info.className = "changed"
    assert(id:GetInfo().className == expected)
end

-- case units.classSpells default functions/AvatarGetActionGroupSpells functions/AvatarGetActionGroupStatBonus functions/SpellLibGetActionGroups
local cleave = avatar.GetSpellBook()[1]
local groups = spellLib.GetActionGroups(cleave)
assert(groups[0] == nil and #groups == 1 and apitype(groups[1]) == "ActionGroupId")
local groupId = groups[1]
local templ = remortCreation.GetAvatarTemplatesRaceClassInfo(0,0,0).classId
assert(templ == avatar.GetClassId() and templ:GetInfo().className == "WARRIOR")
assert(avatar.GetActionGroupSpells(groupId, templ)[0] == cleave)
local spells = avatar.GetActionGroupSpells(groupId, avatar.GetClassId())
assert(spells[0] == cleave and apitype(spells[1]) == "SpellId" and not spells[2])
local priest = unit.GetClassId(group.GetMembers()[2].id)
assert(next(avatar.GetActionGroupSpells(groupId, priest)) == nil)
local bonus = avatar.GetActionGroupStatBonus(groupId)
assert(bonus[ENUM_InnateStats_Plain] == 12.5 and bonus[ENUM_InnateStats_Lethality] == 4)

-- case target.select default functions/AvatarGetTarget functions/AvatarIsTargetInMeleeRange functions/AvatarSelectTarget functions/AvatarTargetSelf functions/AvatarUnselectTarget events/AvatarTargetChanged
local before, me = avatar.GetTarget(), avatar.GetId()
assert(before ~= nil and before ~= me and not avatar.IsTargetInMeleeRange())
local updates = 0
common.RegisterEventHandler(function() updates = updates+1 end, "EVENT_AVATAR_TARGET_CHANGED")
avatar.TargetSelf()
assert(avatar.GetTarget() == me and updates == 1 and avatar.IsTargetInMeleeRange())
avatar.UnselectTarget()
assert(avatar.GetTarget() == nil and updates == 2 and not avatar.IsTargetInMeleeRange())
avatar.SelectTarget(before)
assert(avatar.GetTarget() == before and updates == 3 and not avatar.IsTargetInMeleeRange())
