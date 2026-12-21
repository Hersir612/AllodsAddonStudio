-- case av.identity default functions/AvatarGetServerId functions/AvatarIsExist functions/AvatarGetExpToLevel functions/AvatarGetShardLevelCap functions/AvatarGetKills functions/AvatarGetPos functions/AvatarIsFastLevelUpAvailable functions/AvatarIsNextLevelLocked functions/AvatarGetNextLevelUnlockInfo functions/AvatarGetGearScoreInfo
local a = avatar
assert(a.IsExist() and type(a.GetServerId()) == 'number' and a.GetServerId() == a.GetServerId())
assert(a.GetExpToLevel(60) == 40000000 and a.GetExpToLevel(61) == 45000000)
assert(a.GetShardLevelCap() == 95 and a.GetKills() == 137)
local pos = a.GetPos()
assert(pos.posX == 1200 and pos.posY == 800 and pos.posZ == object.GetPos(a.GetId()).posZ)
assert(a.IsFastLevelUpAvailable() and a.IsNextLevelLocked())
local unlock = a.GetNextLevelUnlockInfo()
assert(userMods.FromWString(unlock.unlockName) == 'Печать судьбы' and apitype(unlock.unlockDescription) == 'WString')
local gear = a.GetGearScoreInfo()
assert(gear.currentValue == unit.GetGearScore(a.GetId()) and type(gear.levelsPass) == 'table' and type(gear.levelsRecipe) == 'table')

-- case av.standing merchant functions/AvatarGetAchievementValue functions/AvatarGetFactionInfo functions/AvatarGetReputationInfo functions/AvatarGetReputationsList functions/AvatarGetReputationValue types/FactionId enums/ReputationLevel
local rule = poweredLSWeaponsLib.GetEvent()
assert(apitype(rule) == 'RuleId' and avatar.GetAchievementValue(rule) == 120)
local faction = avatar.GetReputationsList()[0].factionId
assert(apitype(faction) == 'FactionId')
local info, attitude = faction:GetInfo(), avatar.GetFactionInfo(faction)
assert(info.sysName == "Faction_Fair" and apitype(info.name) == 'WString' and not info.hide and not info.hideNotification)
assert(attitude.isSame and attitude.isFriend and attitude.isPassive)
local rep = avatar.GetReputationInfo(faction)
assert(rep.factionId == faction and rep.rep == 12000 and rep.level == 4 and rep.nextLevel == 5)
local threshold = avatar.GetReputationValue
assert(threshold(REPUTATION_LEVEL_NEUTRAL) == 0 and threshold(REPUTATION_LEVEL_ENEMY) == -20000)
assert(threshold(REPUTATION_LEVEL_KINDLY) == 10000 and threshold(REPUTATION_LEVEL_FRIENDLY) == 20000)
assert(threshold(faction) == nil and threshold(-9999) == nil and threshold(0.5) == nil)

-- case av.stats default functions/AvatarCanImproveInnateStats functions/AvatarGetFreeStatPointsToDistribute functions/AvatarImproveInnateStat functions/AvatarDistributeStatPoints functions/AvatarGetStatPointsToDistribute functions/AvatarGetImprovedInnateStats functions/AvatarGetInnateStatDescription events/AvatarStatsChanged types/InnateStatSecondary
local a, n = avatar, 0
common.RegisterEventHandler(function() n=n+1 end,'EVENT_AVATAR_STATS_CHANGED')
local stats = a.GetImprovedInnateStats()
local derived = stats[ENUM_InnateStats_Plain].secondary.current
assert(not derived.isLow and type(derived.isReduced) == 'boolean')
for i=1,4 do assert(type(derived['N'..i]) == 'number') end
assert(stats[ENUM_InnateStats_Plain].base == 123 and stats[ENUM_InnateStats_Vitality].base == 70)
assert(apitype(a.GetInnateStatDescription('ENUM_InnateStats_Plain')) == 'ValuedText')
assert(a.GetInnateStatDescription('ENUM_InnateStats_Endurance') == nil)
assert(a.CanImproveInnateStats() and a.GetFreeStatPointsToDistribute() == 5)
a.ImproveInnateStat(1,3)
a.ImproveInnateStat(2,3)
assert(a.GetFreeStatPointsToDistribute() == 2 and a.GetStatPointsToDistribute()[1] == 3)
a.DistributeStatPoints()
assert(n == 1 and a.GetFreeStatPointsToDistribute() == 2 and next(a.GetStatPointsToDistribute()) == nil)
a.DistributeStatPoints()
assert(n == 1)

-- case av.patron default functions/AvatarGetFairyMechanicsInfo functions/AvatarChangeFairyBonus functions/AvatarGetStatsBonusesPart events/FairyBonusChanged
local patron = avatar.GetFairyMechanicsInfo()
local group = patron.groups[0]
assert(apitype(patron.description) == 'WString' and apitype(group.spells[0]) == 'SpellId')
assert(group.entries[1].durationMod == 1.25 and group.entries[0].fairyRank == 1)
local bonus = avatar.GetStatsBonusesPart().fairyBonus
assert(bonus.currentStat == 1 and bonus.statPointsCount == 25 and #bonus.stats == 2)
assert(apitype(bonus.stats[1].id) == 'SpecialStatId' and bonus.stats[2].isAllowed)
local n = 0
common.RegisterEventHandler(function() n=n+1 end,'EVENT_FAIRY_BONUS_CHANGED')
avatar.ChangeFairyBonus(2)
avatar.ChangeFairyBonus(9)
assert(n == 1 and avatar.GetStatsBonusesPart().fairyBonus.currentStat == 2)

-- case av.skills default functions/AvatarGetMaxSkillScore functions/AvatarGetCurrentMaxSkillScore functions/AvatarGetActiveCraftingSkill functions/AvatarGetProficiencyInfo functions/AvatarGetVariableInfo
local a = avatar
local skill = a.GetSkills()[0]
assert(a.GetActiveCraftingSkill() == skill and a.GetCurrentMaxSkillScore(skill) == 225)
assert(a.GetMaxSkillScore(skill) == 300 and a.GetProficiencyInfo(skill) == nil)
local list = a.GetProficiencies()
local armour = a.GetProficiencyInfo(list[0])
assert(armour.id == list[0] and userMods.FromWString(armour.name) == 'Тяжёлая броня')
assert(apitype(armour.image) == 'TextureId' and a.GetProficiencyInfo(list[1]).image == nil)
local power = a.GetVariableInfo(a.GetVariables()[0])
assert(power.value == 3 and power.minValue == 0 and power.maxValue == 5 and power.hasRelatedSpell)
assert(a.GetVariableInfo(power.sysName).id == power.id and a.GetVariableInfo("Unknown") == nil)

-- case av.unlocks default functions/AvatarGetUnlockCategories functions/AvatarGetUnlockInfo functions/AvatarHasUnlock functions/AvatarGetUnlocksInCategory functions/AvatarGetInfiniteUnlockCategories functions/AvatarGetInfiniteUnlocksInCategory functions/AvatarGetTemporaryUnlockCategories functions/AvatarGetTemporaryUnlocksInCategory functions/AvatarGetGlossaryDescription types/GlossaryId types/UnlockCategoryId
local a = avatar
local categories = a.GetUnlockCategories()
assert(categories[0] == nil and #categories == 2 and apitype(categories[1]) == 'UnlockCategoryId')
assert(#a.GetInfiniteUnlockCategories() == 2 and a.GetTemporaryUnlockCategories()[1] == categories[2])
local first = a.GetUnlocksInCategory(categories[1])[1]
local torch = a.GetUnlockInfo(first)
assert(torch.id == first and torch.sysName == 'Unlock_Torchbearer' and torch.category.categoryId == categories[1])
local category = categories[1]:GetInfo()
assert(category.sysName == "UnlockCategory_Adventure" and category.name == "Приключения")
assert(apitype(torch.sourceDescription:GetInfo().image) == "TextureId")
assert(a.HasUnlock(torch.unlockId) and a.GetUnlockInfo(torch.unlockId).name == torch.name)
assert(torch.isBoundToRemort and torch.endTime == nil and apitype(torch.sourceDescription) == 'GlossaryId')
assert(apitype(a.GetGlossaryDescription(torch.sourceDescription)) == 'ValuedText')
local timed, eternal = a.GetTemporaryUnlocksInCategory(categories[2]), a.GetInfiniteUnlocksInCategory(categories[2])
assert(#timed == 1 and #eternal == 1 and timed[1] ~= eternal[1])
assert(a.GetUnlockInfo(timed[1]).endTime.y > 2000 and a.GetUnlockInfo(eternal[1]).endTime == nil)

-- case av.abilities default functions/AvatarGetAbilityInfo functions/AvatarGetAbilityValuedObject functions/AvatarGetBuffValuedObject types/AbilityId
local id = avatar.GetAbilities()[1]
local skill = avatar.GetAbilityInfo(id)
assert(apitype(id) == "AbilityId" and skill.id == id and skill.rank == 2 and skill.level == 10)
assert(skill.hasReplacementSpell and apitype(skill.description) == "ValuedText" and apitype(skill.texture) == "TextureId")
local wrap = avatar.GetAbilityValuedObject(id)
assert(wrap:GetType() == VAL_OBJ_TYPE_ABILITY and wrap:GetId() == id and wrap:GetText() == skill.name)
local buff = spellLib.GetDurationBuffId(avatar.GetSpellBook()[1])
local effect = avatar.GetBuffValuedObject(buff)
assert(effect:GetType() == VAL_OBJ_TYPE_BUFF and effect:GetId() == buff and apitype(effect:GetText()) == "WString")

-- case av.mechanics default functions/AvatarGetWarriorDamagePoolInfo functions/AvatarGetStalkerDamagePoolInfo functions/AvatarGetDruidPetCommandPoints functions/AvatarSetPetAggroMode functions/AvatarSetPetMoveMode functions/AvatarIsPetInCombat functions/AvatarPetAttack events/ActivePetStateChanged
local a, n = avatar,0
local pool = a.GetWarriorDamagePoolInfo()
assert(pool.value == 1840 and pool.limit == 5000)
local barriers = a.GetStalkerDamagePoolInfo()
assert(barriers[1].damage == 4200 and barriers[1].internalId == 7)
local points = a.GetDruidPetCommandPoints()
assert(points.value == 3 and points.minValue == 0 and points.maxValue == 5)
common.RegisterEventHandler(function() n=n+1 end,'EVENT_ACTIVE_PET_STATE_CHANGED')
assert(a.GetPetAggroMode() == PET_AGGRO_DEFENSIVE and a.GetPetMoveMode() == PET_MOVE_FOLLOW)
a.SetPetAggroMode(PET_AGGRO_PASSIVE)
a.SetPetMoveMode(PET_MOVE_STAY)
assert(a.GetPetMoveMode() == PET_MOVE_STAY and a.GetPetAggroMode() == PET_AGGRO_PASSIVE and n == 2)
a.SetPetMoveMode(PET_MOVE_FOLLOW)
assert(not a.IsPetInCombat())
a.PetAttack()
assert(a.IsPetInCombat() and n >= 3)

-- case av.contacts merchant functions/AvatarGetPsionicContacts
local contacts = avatar.GetPsionicContacts()
local first = contacts[PSIONIC_CONTACT_NORMAL]
assert(first.durationMs == 60000 and first.remainingMs == 21000 and contacts[PSIONIC_CONTACT_CRUDE] == nil)
assert(object.GetName(first.unitId) == userMods.ToWString("Ювелир"))

-- case av.pvp default functions/AvatarSwitchPvPFlag events/UnitPvPFlagChanged
local id,n = avatar.GetId(),0
common.RegisterEventHandler(function(p) assert(p.unitId == id) n=n+1 end,'EVENT_UNIT_PVP_FLAG_CHANGED')
assert(not unit.GetPvPFlagInfo(id).isOn)
avatar.SwitchPvPFlag(true)
avatar.SwitchPvPFlag(true)
assert(n == 1 and unit.GetPvPFlagInfo(id).playerFlag)
avatar.SwitchPvPFlag(false)
assert(n == 2 and not unit.GetPvPFlagInfo(id).isOn)

-- case av.respawn fallen+step functions/AvatarCallSpark functions/AvatarFinallyRespawn functions/AvatarGetSparkCost functions/AvatarGetSparkReturnDelay functions/AvatarGetTimeAfterRespawn functions/AvatarIsAlive functions/AvatarIsInRespawn functions/AvatarIsReadyForFinallyRespawn functions/AvatarRespawn events/RespawnStarted events/ReadyForFinallyRespawn events/CallSparkFailed events/RespawnFromGraveyard events/AvatarAliveChanged events/UnitDeadChanged
local a, log = avatar,{}
for _,name in ipairs({'RESPAWN_STARTED','READY_FOR_FINALLY_RESPAWN','CALL_SPARK_FAILED','RESPAWN_FROM_GRAVEYARD','AVATAR_ALIVE_CHANGED','UNIT_DEAD_CHANGED'}) do
    common.RegisterEventHandler(function(p) log[name] = p or true end,'EVENT_'..name)
end
assert(not a.IsAlive() and not a.IsInRespawn() and a.GetTimeAfterRespawn() == nil)
a.Respawn()
assert(log.RESPAWN_STARTED and a.IsInRespawn() and not a.IsReadyForFinallyRespawn())
assert(a.GetSparkCost() == 15 and a.GetSparkReturnDelay() == 1 and a.GetTimeAfterRespawn() == 0)
a.CallSpark()
assert(log.CALL_SPARK_FAILED and a.IsInRespawn() and not log.READY_FOR_FINALLY_RESPAWN)
Global('AouiAfterStep',function()
    assert(log.READY_FOR_FINALLY_RESPAWN and a.IsReadyForFinallyRespawn())
    a.FinallyRespawn()
    assert(a.IsAlive() and not a.IsInRespawn() and a.GetSparkCost() == nil)
    assert(log.RESPAWN_FROM_GRAVEYARD and log.AVATAR_ALIVE_CHANGED.alive)
    assert(log.UNIT_DEAD_CHANGED.unitId == a.GetId())
end)
