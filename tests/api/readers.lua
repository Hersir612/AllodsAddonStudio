-- case reader.astral.GetAddons default functions/AstralGetAddons
local value = astral.GetAddons()
assert(type(value) == "table", "astral.GetAddons returned " .. type(value))

-- case reader.astral.GetAllPOIs default functions/AstralGetAllPOIs
local value = astral.GetAllPOIs()
assert(type(value) == "table", "astral.GetAllPOIs returned " .. type(value))

-- case reader.astral.GetAstrolabeDeniedPlayers default functions/AstralGetAstrolabeDeniedPlayers
local value = astral.GetAstrolabeDeniedPlayers()
assert(type(value) == "table", "astral.GetAstrolabeDeniedPlayers returned " .. type(value))

-- case reader.astral.GetAstrolabeInfoEx default functions/AstralGetAstrolabeInfoEx
local value = astral.GetAstrolabeInfoEx()
assert(type(value) == "table", "astral.GetAstrolabeInfoEx returned " .. type(value))

-- case reader.astral.GetHubRadius default functions/AstralGetHubRadius
local value = astral.GetHubRadius()
assert(type(value) == "number", "astral.GetHubRadius returned " .. type(value))

-- case reader.astral.GetIslandDeathLimit default functions/AstralGetIslandDeathLimit
local value = astral.GetIslandDeathLimit()
assert(type(value) == "table", "astral.GetIslandDeathLimit returned " .. type(value))
for _,key in ipairs({"limit","deathCount"}) do assert(value[key] ~= nil, key) end

-- case reader.astral.GetObjects default functions/AstralGetObjects
local value = astral.GetObjects()
assert(type(value) == "table", "astral.GetObjects returned " .. type(value))

-- case reader.astral.GetUnits default functions/AstralGetUnits
local value = astral.GetUnits()
assert(type(value) == "table", "astral.GetUnits returned " .. type(value))

-- case reader.auction.GetAuctions default functions/AuctionGetAuctions
local value = auction.GetAuctions()
assert(type(value) == "table", "auction.GetAuctions returned " .. type(value))

-- case reader.auction.GetAuctionsCount default functions/AuctionGetAuctionsCount
local value = auction.GetAuctionsCount()
assert(type(value) == "number", "auction.GetAuctionsCount returned " .. type(value))

-- case reader.auction.GetAuctionsPage default functions/AuctionGetAuctionsPage
local value = auction.GetAuctionsPage()
assert(type(value) == "number", "auction.GetAuctionsPage returned " .. type(value))

-- case reader.auction.GetAuctionsPageCount default functions/AuctionGetAuctionsPageCount
local value = auction.GetAuctionsPageCount()
assert(type(value) == "number", "auction.GetAuctionsPageCount returned " .. type(value))

-- case reader.auction.IsSearchNameValid default functions/AuctionIsSearchNameValid
local value = auction.IsSearchNameValid()
assert(type(value) == "boolean", "auction.IsSearchNameValid returned " .. type(value))

-- case reader.avatar.CalcCurrentGearScore default functions/AvatarCalcCurrentGearScore
local value = avatar.CalcCurrentGearScore()
assert(type(value) == "number", "avatar.CalcCurrentGearScore returned " .. type(value))

-- case reader.avatar.GetAbilities default functions/AvatarGetAbilities
local value = avatar.GetAbilities()
assert(type(value) == "table", "avatar.GetAbilities returned " .. type(value))

-- case reader.avatar.GetAvailableQuests default functions/AvatarGetAvailableQuests
local value = avatar.GetAvailableQuests()
assert(type(value) == "table", "avatar.GetAvailableQuests returned " .. type(value))

-- case reader.avatar.GetBarriersDelay default functions/AvatarGetBarriersDelay
local value = avatar.GetBarriersDelay()
assert(type(value) == "number", "avatar.GetBarriersDelay returned " .. type(value))

-- case reader.avatar.GetBarriersInfo default functions/AvatarGetBarriersInfo
local value = avatar.GetBarriersInfo()
assert(type(value) == "table", "avatar.GetBarriersInfo returned " .. type(value))

-- case reader.avatar.GetBaseTalentTableSize default functions/AvatarGetBaseTalentTableSize
local value = avatar.GetBaseTalentTableSize()
assert(type(value) == "table", "avatar.GetBaseTalentTableSize returned " .. type(value))

-- case reader.avatar.GetBonusPools default functions/AvatarGetBonusPools
local value = avatar.GetBonusPools()
assert(type(value) == "table", "avatar.GetBonusPools returned " .. type(value))

-- case reader.avatar.GetBuildsCount default functions/AvatarGetBuildsCount
local value = avatar.GetBuildsCount()
assert(type(value) == "number", "avatar.GetBuildsCount returned " .. type(value))

-- case reader.avatar.GetBuildsUnlockedCount default functions/AvatarGetBuildsUnlockedCount
local value = avatar.GetBuildsUnlockedCount()
assert(type(value) == "number", "avatar.GetBuildsUnlockedCount returned " .. type(value))

-- case reader.avatar.GetChannelsInfo default functions/AvatarGetChannelsInfo
local value = avatar.GetChannelsInfo()
assert(type(value) == "table", "avatar.GetChannelsInfo returned " .. type(value))

-- case reader.avatar.GetClass default functions/AvatarGetClass
local value = avatar.GetClass()
assert(type(value) == "string", "avatar.GetClass returned " .. type(value))

-- case reader.avatar.GetClassChangeData default functions/AvatarGetClassChangeData
local value = avatar.GetClassChangeData()
assert(type(value) == "table", "avatar.GetClassChangeData returned " .. type(value))

-- case reader.avatar.GetCurrencies default functions/AvatarGetCurrencies
local value = avatar.GetCurrencies()
assert(type(value) == "table", "avatar.GetCurrencies returned " .. type(value))

-- case reader.avatar.GetCurrencyCategories default functions/AvatarGetCurrencyCategories
local value = avatar.GetCurrencyCategories()
assert(type(value) == "table", "avatar.GetCurrencyCategories returned " .. type(value))

-- case reader.avatar.GetDestinyPoints default functions/AvatarGetDestinyPoints
local value = avatar.GetDestinyPoints()
assert(type(value) == "table", "avatar.GetDestinyPoints returned " .. type(value))
for _,key in ipairs({"total","bonus"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetDeviceList default functions/AvatarGetDeviceList
local value = avatar.GetDeviceList()
assert(type(value) == "table", "avatar.GetDeviceList returned " .. type(value))

-- case reader.avatar.GetDir default functions/AvatarGetDir
local value = avatar.GetDir()
assert(type(value) == "number", "avatar.GetDir returned " .. type(value))

-- case reader.avatar.GetEmotes default functions/AvatarGetEmotes
local value = avatar.GetEmotes()
assert(type(value) == "table", "avatar.GetEmotes returned " .. type(value))

-- case reader.avatar.GetEngineerPetCommands default functions/AvatarGetEngineerPetCommands
local value = avatar.GetEngineerPetCommands()
assert(type(value) == "table", "avatar.GetEngineerPetCommands returned " .. type(value))

-- case reader.avatar.GetExperience default functions/AvatarGetExperience
local value = avatar.GetExperience()
assert(type(value) == "table", "avatar.GetExperience returned " .. type(value))
for _,key in ipairs({"currentExp","currentLevelExp","nextLevelExp","extraExp","extraExpCap","bonus","pvpExp"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetFieldTalentTableSize default functions/AvatarGetFieldTalentTableSize
local value = avatar.GetFieldTalentTableSize()
assert(type(value) == "table", "avatar.GetFieldTalentTableSize returned " .. type(value))

-- case reader.avatar.GetGlobalCooldown default functions/AvatarGetGlobalCooldown
local value = avatar.GetGlobalCooldown()
assert(type(value) == "table", "avatar.GetGlobalCooldown returned " .. type(value))
for _,key in ipairs({"duration","remaining"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetGlobalRates default functions/AvatarGetGlobalRates
local value = avatar.GetGlobalRates()
assert(type(value) == "table", "avatar.GetGlobalRates returned " .. type(value))

-- case reader.avatar.GetHealthRegen default functions/AvatarGetHealthRegen
local value = avatar.GetHealthRegen()
assert(type(value) == "table", "avatar.GetHealthRegen returned " .. type(value))
for _,key in ipairs({"base","talents","equipment","buffs","effective","tickMs"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetHearthStoneCooldown default functions/AvatarGetHearthStoneCooldown
local value = avatar.GetHearthStoneCooldown()
assert(type(value) == "number", "avatar.GetHearthStoneCooldown returned " .. type(value))

-- case reader.avatar.GetHearthStoneLocator default functions/AvatarGetHearthStoneLocator
local value = avatar.GetHearthStoneLocator()
assert(apitype(value) == "WString", "avatar.GetHearthStoneLocator returned " .. type(value))

-- case reader.avatar.GetInfiniteUnlocks default functions/AvatarGetInfiniteUnlocks
local value = avatar.GetInfiniteUnlocks()
assert(type(value) == "table", "avatar.GetInfiniteUnlocks returned " .. type(value))

-- case reader.avatar.GetInnateStats default functions/AvatarGetInnateStats
local value = avatar.GetInnateStats()
assert(type(value) == "table", "avatar.GetInnateStats returned " .. type(value))

-- case reader.avatar.GetInspectInfo default functions/AvatarGetInspectInfo
local value = avatar.GetInspectInfo()
assert(type(value) == "table", "avatar.GetInspectInfo returned " .. type(value))

-- case reader.avatar.GetInteractorNextCues default functions/AvatarGetInteractorNextCues
local value = avatar.GetInteractorNextCues()
assert(type(value) == "table", "avatar.GetInteractorNextCues returned " .. type(value))

-- case reader.avatar.GetInteractorTeleportLocations default functions/AvatarGetInteractorTeleportLocations
local value = avatar.GetInteractorTeleportLocations()
assert(type(value) == "table", "avatar.GetInteractorTeleportLocations returned " .. type(value))

-- case reader.avatar.GetItemClassList default functions/AvatarGetItemClassList
local value = avatar.GetItemClassList()
assert(type(value) == "table", "avatar.GetItemClassList returned " .. type(value))

-- case reader.avatar.GetLootBagSlotCount default functions/AvatarGetLootBagSlotCount
local value = avatar.GetLootBagSlotCount()
assert(type(value) == "number", "avatar.GetLootBagSlotCount returned " .. type(value))

-- case reader.avatar.GetLootBagSlots default functions/AvatarGetLootBagSlots
local value = avatar.GetLootBagSlots()
assert(type(value) == "table", "avatar.GetLootBagSlots returned " .. type(value))

-- case reader.avatar.GetMainhandSpeed default functions/AvatarGetMainhandSpeed
local value = avatar.GetMainhandSpeed()
assert(type(value) == "table", "avatar.GetMainhandSpeed returned " .. type(value))
for _,key in ipairs({"base","effective"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetManaRegen default functions/AvatarGetManaRegen
local value = avatar.GetManaRegen()
assert(type(value) == "table", "avatar.GetManaRegen returned " .. type(value))
for _,key in ipairs({"base","talents","equipment","buffs","effective","tickMs"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetMaxActionCount default functions/AvatarGetMaxActionCount
local value = avatar.GetMaxActionCount()
assert(type(value) == "number", "avatar.GetMaxActionCount returned " .. type(value))

-- case reader.avatar.GetMoney default functions/AvatarGetMoney
local value = avatar.GetMoney()
assert(type(value) == "number", "avatar.GetMoney returned " .. type(value))

-- case reader.avatar.GetMoveToPointState default functions/AvatarGetMoveToPointState
local value = avatar.GetMoveToPointState()
assert(type(value) == "table", "avatar.GetMoveToPointState returned " .. type(value))
for _,key in ipairs({"isMoving"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetNecromancerBloodPool default functions/AvatarGetNecromancerBloodPool
local value = avatar.GetNecromancerBloodPool()
assert(type(value) == "table", "avatar.GetNecromancerBloodPool returned " .. type(value))

-- case reader.avatar.GetOffhandSpeed default functions/AvatarGetOffhandSpeed
local value = avatar.GetOffhandSpeed()
assert(type(value) == "table", "avatar.GetOffhandSpeed returned " .. type(value))
for _,key in ipairs({"base","effective"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetPetAggroMode default functions/AvatarGetPetAggroMode
local value = avatar.GetPetAggroMode()
assert(type(value) == "number", "avatar.GetPetAggroMode returned " .. type(value))

-- case reader.avatar.GetPetMoveMode default functions/AvatarGetPetMoveMode
local value = avatar.GetPetMoveMode()
assert(type(value) == "number", "avatar.GetPetMoveMode returned " .. type(value))

-- case reader.avatar.GetPetSpells default functions/AvatarGetPetSpells
local value = avatar.GetPetSpells()
assert(type(value) == "table", "avatar.GetPetSpells returned " .. type(value))

-- case reader.avatar.GetPower default functions/AvatarGetPower
local value = avatar.GetPower()
assert(type(value) == "table", "avatar.GetPower returned " .. type(value))

-- case reader.avatar.GetProficiencies default functions/AvatarGetProficiencies
local value = avatar.GetProficiencies()
assert(type(value) == "table", "avatar.GetProficiencies returned " .. type(value))

-- case reader.avatar.GetPsionicOrders default functions/AvatarGetPsionicOrders
local value = avatar.GetPsionicOrders()
assert(type(value) == "table", "avatar.GetPsionicOrders returned " .. type(value))

-- case reader.avatar.GetQuestBook default functions/AvatarGetQuestBook
local value = avatar.GetQuestBook()
assert(type(value) == "table", "avatar.GetQuestBook returned " .. type(value))

-- case reader.avatar.GetQuestHistory default functions/AvatarGetQuestHistory
local value = avatar.GetQuestHistory()
assert(type(value) == "table", "avatar.GetQuestHistory returned " .. type(value))

-- case reader.avatar.GetQuestShareInvitations default functions/AvatarGetQuestShareInvitations
local value = avatar.GetQuestShareInvitations()
assert(type(value) == "table", "avatar.GetQuestShareInvitations returned " .. type(value))

-- case reader.avatar.GetQuestsLimit default functions/AvatarGetQuestsLimit
local value = avatar.GetQuestsLimit()
assert(type(value) == "number", "avatar.GetQuestsLimit returned " .. type(value))

-- case reader.avatar.GetRangedSpeed default functions/AvatarGetRangedSpeed
local value = avatar.GetRangedSpeed()
assert(type(value) == "table", "avatar.GetRangedSpeed returned " .. type(value))
for _,key in ipairs({"base","effective"}) do assert(value[key] ~= nil, key) end

-- case reader.avatar.GetRecommendedStats default functions/AvatarGetRecommendedStats
local value = avatar.GetRecommendedStats()
assert(type(value) == "table", "avatar.GetRecommendedStats returned " .. type(value))
assert(type(value.commonGoldStats) == "table")
for _,record in pairs(value.commonGoldStats) do assert(apitype(record.resourceId) == "SpecialStatId") end

-- case reader.avatar.GetReputationsList default functions/AvatarGetReputationsList
local value = avatar.GetReputationsList()
assert(type(value) == "table", "avatar.GetReputationsList returned " .. type(value))

-- case reader.avatar.GetResistances default functions/AvatarGetResistances
local value = avatar.GetResistances()
assert(type(value) == "table", "avatar.GetResistances returned " .. type(value))

-- case reader.avatar.GetReturnableQuests default functions/AvatarGetReturnableQuests
local value = avatar.GetReturnableQuests()
assert(type(value) == "table", "avatar.GetReturnableQuests returned " .. type(value))

-- case reader.avatar.GetRitualActivePreset default functions/AvatarGetRitualActivePreset
local value = avatar.GetRitualActivePreset()
assert(type(value) == "number", "avatar.GetRitualActivePreset returned " .. type(value))

-- case reader.avatar.GetRubyStartLevel default functions/AvatarGetRubyStartLevel
local value = avatar.GetRubyStartLevel()
assert(type(value) == "number", "avatar.GetRubyStartLevel returned " .. type(value))

-- case reader.avatar.GetSecondhandList default functions/AvatarGetSecondhandList
local value = avatar.GetSecondhandList()
assert(type(value) == "table", "avatar.GetSecondhandList returned " .. type(value))

-- case reader.avatar.GetSecrets default functions/AvatarGetSecrets
local value = avatar.GetSecrets()
assert(type(value) == "table", "avatar.GetSecrets returned " .. type(value))

-- case reader.avatar.GetSkills default functions/AvatarGetSkills
local value = avatar.GetSkills()
assert(type(value) == "table", "avatar.GetSkills returned " .. type(value))

-- case reader.avatar.GetSpecialStats default functions/AvatarGetSpecialStats
local value = avatar.GetSpecialStats()
assert(type(value) == "table", "avatar.GetSpecialStats returned " .. type(value))

-- case reader.avatar.GetSpellBook default functions/AvatarGetSpellBook
local value = avatar.GetSpellBook()
assert(type(value) == "table", "avatar.GetSpellBook returned " .. type(value))

-- case reader.avatar.GetSpentTalentPoints default functions/AvatarGetSpentTalentPoints
local value = avatar.GetSpentTalentPoints()
assert(type(value) == "number", "avatar.GetSpentTalentPoints returned " .. type(value))

-- case reader.avatar.GetStalkerCartridge default functions/AvatarGetStalkerCartridge
local value = avatar.GetStalkerCartridge()
assert(type(value) == "table", "avatar.GetStalkerCartridge returned " .. type(value))

-- case reader.avatar.GetStalkerDamagePoolSize default functions/AvatarGetStalkerDamagePoolSize
local value = avatar.GetStalkerDamagePoolSize()
assert(type(value) == "number", "avatar.GetStalkerDamagePoolSize returned " .. type(value))

-- case reader.avatar.GetStamina default functions/AvatarGetStamina
local value = avatar.GetStamina()
assert(type(value) == "table", "avatar.GetStamina returned " .. type(value))

-- case reader.avatar.GetTalentSelectMinLevel default functions/AvatarGetTalentSelectMinLevel
local value = avatar.GetTalentSelectMinLevel()
assert(type(value) == "number", "avatar.GetTalentSelectMinLevel returned " .. type(value))

-- case reader.avatar.GetTeleportLocations default functions/AvatarGetTeleportLocations
local value = avatar.GetTeleportLocations()
assert(type(value) == "table", "avatar.GetTeleportLocations returned " .. type(value))

-- case reader.avatar.GetTemporaryUnlocks default functions/AvatarGetTemporaryUnlocks
local value = avatar.GetTemporaryUnlocks()
assert(type(value) == "table", "avatar.GetTemporaryUnlocks returned " .. type(value))

-- case reader.avatar.GetTransportList default functions/AvatarGetTransportList
local value = avatar.GetTransportList()
assert(type(value) == "table", "avatar.GetTransportList returned " .. type(value))

-- case reader.avatar.GetUnitList default functions/AvatarGetUnitList
local value = avatar.GetUnitList()
assert(type(value) == "table", "avatar.GetUnitList returned " .. type(value))

-- case reader.avatar.GetUnlocks default functions/AvatarGetUnlocks
local value = avatar.GetUnlocks()
assert(type(value) == "table", "avatar.GetUnlocks returned " .. type(value))

-- case reader.avatar.GetVariables default functions/AvatarGetVariables
local value = avatar.GetVariables()
assert(type(value) == "table", "avatar.GetVariables returned " .. type(value))

-- case reader.avatar.GetVendorBuyback default functions/AvatarGetVendorBuyback
local value = avatar.GetVendorBuyback()
assert(type(value) == "table", "avatar.GetVendorBuyback returned " .. type(value))

-- case reader.avatar.GetVendorList default functions/AvatarGetVendorList
local value = avatar.GetVendorList()
assert(type(value) == "table", "avatar.GetVendorList returned " .. type(value))

-- case reader.avatar.GetViewedBuildFreeRubyPoints default functions/AvatarGetViewedBuildFreeRubyPoints
local value = avatar.GetViewedBuildFreeRubyPoints()
assert(type(value) == "number", "avatar.GetViewedBuildFreeRubyPoints returned " .. type(value))

-- case reader.avatar.GetViewedBuildFreeStatPoints default functions/AvatarGetViewedBuildFreeStatPoints
local value = avatar.GetViewedBuildFreeStatPoints()
assert(type(value) == "number", "avatar.GetViewedBuildFreeStatPoints returned " .. type(value))

-- case reader.avatar.GetViewedBuildFreeTalentPoints default functions/AvatarGetViewedBuildFreeTalentPoints
local value = avatar.GetViewedBuildFreeTalentPoints()
assert(type(value) == "number", "avatar.GetViewedBuildFreeTalentPoints returned " .. type(value))

-- case reader.avatar.GetWisdom default functions/AvatarGetWisdom
local value = avatar.GetWisdom()
assert(type(value) == "table", "avatar.GetWisdom returned " .. type(value))

-- case reader.avatar.HasHearthStone default functions/AvatarHasHearthStone
local value = avatar.HasHearthStone()
assert(type(value) == "boolean", "avatar.HasHearthStone returned " .. type(value))

-- case reader.avatar.HasPsionicChannel default functions/AvatarHasPsionicChannel
local value = avatar.HasPsionicChannel()
assert(type(value) == "boolean", "avatar.HasPsionicChannel returned " .. type(value))

-- case reader.avatar.IsLootBagOpen default functions/AvatarIsLootBagOpen
local value = avatar.IsLootBagOpen()
assert(type(value) == "boolean", "avatar.IsLootBagOpen returned " .. type(value))

-- case reader.avatar.IsPassangerState default functions/AvatarIsPassangerState
local value = avatar.IsPassangerState()
assert(type(value) == "boolean", "avatar.IsPassangerState returned " .. type(value))

-- case reader.avatar.IsTalking default functions/AvatarIsTalking
local value = avatar.IsTalking()
assert(type(value) == "boolean", "avatar.IsTalking returned " .. type(value))

-- case reader.avatar.IsWalkMode default functions/AvatarIsWalkMode
local value = avatar.IsWalkMode()
assert(type(value) == "boolean", "avatar.IsWalkMode returned " .. type(value))

-- case reader.binding.GetRebindConflict default functions/BindingGetRebindConflict
local value = binding.GetRebindConflict()
assert(type(value) == "table", "binding.GetRebindConflict returned " .. type(value))
assert(value.isConflict == false and value.sysSection == nil and value.sysBind == nil)

-- case reader.binding.GetSections default functions/BindingGetSections
local value = binding.GetSections()
assert(type(value) == "table", "binding.GetSections returned " .. type(value))

-- case reader.binding.HasRebind default functions/BindingHasRebind
local value = binding.HasRebind()
assert(type(value) == "boolean", "binding.HasRebind returned " .. type(value))

-- case reader.binding.IsWaitingRebind default functions/BindingIsWaitingRebind
local value = binding.IsWaitingRebind()
assert(type(value) == "boolean", "binding.IsWaitingRebind returned " .. type(value))

-- case reader.bulletinBoard.GetSectionInfos default functions/BulletinBoardGetSectionInfos
local value = bulletinBoard.GetSectionInfos()
assert(type(value) == "table", "bulletinBoard.GetSectionInfos returned " .. type(value))

-- case reader.bulletinBoard.IsOperationInProgress default functions/BulletinBoardIsOperationInProgress
local value = bulletinBoard.IsOperationInProgress()
assert(type(value) == "boolean", "bulletinBoard.IsOperationInProgress returned " .. type(value))

-- case reader.cartographer.GetCurrentMapModifiers default functions/CartographerGetCurrentMapModifiers
local value = cartographer.GetCurrentMapModifiers()
assert(type(value) == "table", "cartographer.GetCurrentMapModifiers returned " .. type(value))

-- case reader.cartographer.GetCurrentZoneAttributes default functions/CartographerGetCurrentZoneAttributes
local value = cartographer.GetCurrentZoneAttributes()
assert(type(value) == "table", "cartographer.GetCurrentZoneAttributes returned " .. type(value))

-- case reader.cartographer.GetCurrentZoneInfo default functions/CartographerGetCurrentZoneInfo
local value = cartographer.GetCurrentZoneInfo()
assert(type(value) == "table", "cartographer.GetCurrentZoneInfo returned " .. type(value))
for _,key in ipairs({"allod","zoneName","sysZoneName","subZoneName","sysSubZoneName"}) do assert(value[key] ~= nil, key) end

-- case reader.cartographer.GetMapBlocks default functions/CartographerGetMapBlocks
local value = cartographer.GetMapBlocks()
assert(type(value) == "table", "cartographer.GetMapBlocks returned " .. type(value))

-- case reader.cartographer.GetSosObjects default functions/CartographerGetSosObjects
local value = cartographer.GetSosObjects()
assert(type(value) == "table", "cartographer.GetSosObjects returned " .. type(value))

-- case reader.common.GetAbsTimeMs default functions/CommonGetAbsTimeMs
local value = common.GetAbsTimeMs()
assert(type(value) == "number", "common.GetAbsTimeMs returned " .. type(value))

-- case reader.common.GetAddonName default functions/CommonGetAddonName
local value = common.GetAddonName()
assert(type(value) == "string", "common.GetAddonName returned " .. type(value))

-- case reader.common.GetAddonSysName default functions/CommonGetAddonSysName
local value = common.GetAddonSysName()
assert(type(value) == "string", "common.GetAddonSysName returned " .. type(value))

-- case reader.common.GetAllodsGoals default functions/CommonGetAllodsGoals
local value = common.GetAllodsGoals()
assert(type(value) == "table", "common.GetAllodsGoals returned " .. type(value))

-- case reader.common.GetApiVersion default functions/CommonGetApiVersion
local value = common.GetApiVersion()
assert(type(value) == "number", "common.GetApiVersion returned " .. type(value))

-- case reader.common.GetCredits default functions/CommonGetCredits
local value = common.GetCredits()
assert(type(value) == "table", "common.GetCredits returned " .. type(value))

-- case reader.common.GetDelayedCalls default functions/CommonGetDelayedCalls
local value = common.GetDelayedCalls()
assert(type(value) == "table", "common.GetDelayedCalls returned " .. type(value))

-- case reader.common.GetEmptyWString default functions/CommonGetEmptyWstring
local value = common.GetEmptyWString()
assert(apitype(value) == "WString", "common.GetEmptyWString returned " .. type(value))

-- case reader.common.GetFPSData default functions/CommonGetFPSData
local value = common.GetFPSData()
assert(type(value) == "table", "common.GetFPSData returned " .. type(value))
for _,key in ipairs({"min","max","avg","instant"}) do assert(value[key] ~= nil, key) end

-- case reader.common.GetLocalDateTime default functions/CommonGetLocalDateTime
local value = common.GetLocalDateTime()
assert(type(value) == "table", "common.GetLocalDateTime returned " .. type(value))

-- case reader.common.GetLocalDateTimeMs default functions/CommonGetLocalDateTimeMs
local value = common.GetLocalDateTimeMs()
assert(type(value) == "number", "common.GetLocalDateTimeMs returned " .. type(value))

-- case reader.common.GetLocalization default functions/CommonGetLocalization
local value = common.GetLocalization()
assert(type(value) == "string", "common.GetLocalization returned " .. type(value))

-- case reader.common.GetStateManagedAddons default functions/CommonGetStateManagedAddons
local value = common.GetStateManagedAddons()
assert(type(value) == "table", "common.GetStateManagedAddons returned " .. type(value))

-- case reader.common.GetStateName default functions/CommonGetStateName
local value = common.GetStateName()
assert(type(value) == "string", "common.GetStateName returned " .. type(value))

-- case reader.common.GetTerritoryInfo default functions/CommonGetTerritoryInfo
local value = common.GetTerritoryInfo()
assert(type(value) == "table", "common.GetTerritoryInfo returned " .. type(value))
for _,key in ipairs({"ignoreAutoShard","showZoneSelection","showRaitingInfo","showEula"}) do assert(value[key] ~= nil, key) end

-- case reader.common.IsOnPayToPlayShard default functions/CommonIsOnPayToPlayShard
local value = common.IsOnPayToPlayShard()
assert(type(value) == "boolean", "common.IsOnPayToPlayShard returned " .. type(value))

-- case reader.currencyExchange.CalcBuyRate default functions/CurrencyExchangeCalcBuyRate
local value = currencyExchange.CalcBuyRate()
assert(type(value) == "number", "currencyExchange.CalcBuyRate returned " .. type(value))

-- case reader.currencyExchange.CalcSellRate default functions/CurrencyExchangeCalcSellRate
local value = currencyExchange.CalcSellRate()
assert(type(value) == "number", "currencyExchange.CalcSellRate returned " .. type(value))

-- case reader.dungeonChoice.GetCategories default functions/DungeonChoiceGetCategories
local value = dungeonChoice.GetCategories()
assert(type(value) == "table", "dungeonChoice.GetCategories returned " .. type(value))

-- case reader.dungeonChoice.GetList default functions/DungeonChoiceGetList
local value = dungeonChoice.GetList()
assert(type(value) == "table", "dungeonChoice.GetList returned " .. type(value))

-- case reader.dungeonChoice.GetTimeout default functions/DungeonChoiceGetTimeout
local value = dungeonChoice.GetTimeout()
assert(type(value) == "table", "dungeonChoice.GetTimeout returned " .. type(value))
for _,key in ipairs({"durationMs","remainingMs"}) do assert(value[key] ~= nil, key) end

-- case reader.group.CanInvite default functions/GroupCanInvite
local value = group.CanInvite()
assert(type(value) == "boolean", "group.CanInvite returned " .. type(value))

-- case reader.group.CanKick default functions/GroupCanKick
local value = group.CanKick()
assert(type(value) == "boolean", "group.CanKick returned " .. type(value))

-- case reader.group.CanLeave default functions/GroupCanLeave
local value = group.CanLeave()
assert(type(value) == "boolean", "group.CanLeave returned " .. type(value))

-- case reader.group.GetInviteInfo default functions/GroupGetInviteInfo
local value = group.GetInviteInfo()
assert(type(value) == "table", "group.GetInviteInfo returned " .. type(value))

-- case reader.group.GetLeader default functions/GroupGetLeader
local value = group.GetLeader()
assert(apitype(value) == "UniqueId", "group.GetLeader returned " .. type(value))

-- case reader.group.IsExist default functions/GroupIsExist
local value = group.IsExist()
assert(type(value) == "boolean", "group.IsExist returned " .. type(value))

-- case reader.guild.GetBuffs default functions/GuildGetBuffs
local value = guild.GetBuffs()
assert(type(value) == "table", "guild.GetBuffs returned " .. type(value))

-- case reader.guild.GetCommonTalentsInfo default functions/GuildGetCommonTalentsInfo
local value = guild.GetCommonTalentsInfo()
assert(type(value) == "table", "guild.GetCommonTalentsInfo returned " .. type(value))

-- case reader.guild.GetCurrencies default functions/GuildGetCurrencies
local value = guild.GetCurrencies()
assert(type(value) == "table", "guild.GetCurrencies returned " .. type(value))

-- case reader.guild.GetDescription default functions/GuildGetDescription
local value = guild.GetDescription()
assert(apitype(value) == "WString", "guild.GetDescription returned " .. type(value))

-- case reader.guild.GetDropTalentCost default functions/GuildGetDropTalentCost
local value = guild.GetDropTalentCost()
assert(type(value) == "number", "guild.GetDropTalentCost returned " .. type(value))

-- case reader.guild.GetHistoryInfo default functions/GuildGetHistoryInfo
local value = guild.GetHistoryInfo()
assert(type(value) == "table", "guild.GetHistoryInfo returned " .. type(value))

-- case reader.guild.GetLimits default functions/GuildGetLimits
local value = guild.GetLimits()
assert(type(value) == "table", "guild.GetLimits returned " .. type(value))
for _,key in ipairs({"guildMembersLimit","guildMessageLimit","guildMemberDescrptionLimit","guildDescriptionLimit","maxGuildLoyalty","minGuildLoyalty","maxGuildLevel","tabardDistributionDelayMs"}) do assert(value[key] ~= nil, key) end

-- case reader.guild.GetMembers default functions/GuildGetMembers
local value = guild.GetMembers()
assert(type(value) == "table", "guild.GetMembers returned " .. type(value))

-- case reader.guild.GetMessage default functions/GuildGetMessage
local value = guild.GetMessage()
assert(apitype(value) == "WString", "guild.GetMessage returned " .. type(value))

-- case reader.guild.GetMoney default functions/GuildGetMoney
local value = guild.GetMoney()
assert(type(value) == "number", "guild.GetMoney returned " .. type(value))

-- case reader.guild.GetName default functions/GuildGetName
local value = guild.GetName()
assert(apitype(value) == "WString", "guild.GetName returned " .. type(value))

-- case reader.guild.GetRanksCount default functions/GuildGetRanksCount
local value = guild.GetRanksCount()
assert(type(value) == "number", "guild.GetRanksCount returned " .. type(value))

-- case reader.guild.GetStorageActiveTab default functions/GuildGetStorageActiveTab
local value = guild.GetStorageActiveTab()
assert(type(value) == "number", "guild.GetStorageActiveTab returned " .. type(value))

-- case reader.guild.GetStorageTabsInfo default functions/GuildGetStorageTabsInfo
local value = guild.GetStorageTabsInfo()
assert(type(value) == "table", "guild.GetStorageTabsInfo returned " .. type(value))

-- case reader.guild.GetStoredTalentsCount default functions/GuildGetStoredTalentsCount
local value = guild.GetStoredTalentsCount()
assert(type(value) == "number", "guild.GetStoredTalentsCount returned " .. type(value))

-- case reader.guildHallLib.CanCreate default functions/GuildHallLibCanCreate
local value = guildHallLib.CanCreate()
assert(type(value) == "table", "guildHallLib.CanCreate returned " .. type(value))
for _,key in ipairs({"result"}) do assert(value[key] ~= nil, key) end

-- case reader.guildHallLib.GetExperience default functions/GuildHallLibGetExperience
local value = guildHallLib.GetExperience()
assert(type(value) == "number", "guildHallLib.GetExperience returned " .. type(value))

-- case reader.guildHallLib.GetExperienceDaily default functions/GuildHallLibGetExperienceDaily
local value = guildHallLib.GetExperienceDaily()
assert(type(value) == "number", "guildHallLib.GetExperienceDaily returned " .. type(value))

-- case reader.guildHallLib.GetName default functions/GuildHallLibGetName
local value = guildHallLib.GetName()
assert(apitype(value) == "WString", "guildHallLib.GetName returned " .. type(value))

-- case reader.guild.HasStorage default functions/GuildHasStorage
local value = guild.HasStorage()
assert(type(value) == "boolean", "guild.HasStorage returned " .. type(value))

-- case reader.guild.IsExist default functions/GuildIsExist
local value = guild.IsExist()
assert(type(value) == "boolean", "guild.IsExist returned " .. type(value))

-- case reader.hangar.GetAllowedDeviceTypes default functions/HangarGetAllowedDeviceTypes
local value = hangar.GetAllowedDeviceTypes()
assert(type(value) == "table", "hangar.GetAllowedDeviceTypes returned " .. type(value))

-- case reader.hangar.GetCustomizationSlots default functions/HangarGetCustomizationSlots
local value = hangar.GetCustomizationSlots()
assert(type(value) == "table", "hangar.GetCustomizationSlots returned " .. type(value))

-- case reader.hangar.GetDevices default functions/HangarGetDevices
local value = hangar.GetDevices()
assert(type(value) == "table", "hangar.GetDevices returned " .. type(value))

-- case reader.hangar.GetRandomName default functions/HangarGetRandomName
local value = hangar.GetRandomName()
assert(apitype(value) == "WString", "hangar.GetRandomName returned " .. type(value))

-- case reader.hangar.GetShips default functions/HangarGetShips
local value = hangar.GetShips()
assert(type(value) == "table", "hangar.GetShips returned " .. type(value))

-- case reader.hangar.GetSlotDevices default functions/HangarGetSlotDevices
local value = hangar.GetSlotDevices()
assert(type(value) == "table", "hangar.GetSlotDevices returned " .. type(value))

-- case reader.interaction.GetExchangeSlotCount default functions/InteractionGetExchangeSlotCount
local value = interaction.GetExchangeSlotCount()
assert(type(value) == "number", "interaction.GetExchangeSlotCount returned " .. type(value))

-- case reader.itemLib.GetActivationInfo default functions/ItemLibGetActivationInfo
local value = itemLib.GetActivationInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetActivationInfo returned " .. type(value))
for _,key in ipairs({"isInactive","isItemActivator"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetBindingInfo default functions/ItemLibGetBindingInfo
local value = itemLib.GetBindingInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetBindingInfo returned " .. type(value))
for _,key in ipairs({"isBound","binding"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetCompatibleSlots default functions/ItemLibGetCompatibleSlots
local value = itemLib.GetCompatibleSlots(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetCompatibleSlots returned " .. type(value))

-- case reader.itemLib.GetCountInfo default functions/ItemLibGetCountInfo
local value = itemLib.GetCountInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetCountInfo returned " .. type(value))
for _,key in ipairs({"count","limit"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetDescription default functions/ItemLibGetDescription
local value = itemLib.GetDescription(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetDescription returned " .. type(value))

-- case reader.itemLib.GetExchangeInfo default functions/ItemLibGetExchangeInfo
local value = itemLib.GetExchangeInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetExchangeInfo returned " .. type(value))
for _,key in ipairs({"isRewardsExchange","canExchange"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetExtraDescs default functions/ItemLibGetExtraDescs
local value = itemLib.GetExtraDescs(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetExtraDescs returned " .. type(value))

-- case reader.itemLib.GetLevel default functions/ItemLibGetLevel
local value = itemLib.GetLevel(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "number", "itemLib.GetLevel returned " .. type(value))

-- case reader.itemLib.GetMetaInfo default functions/ItemLibGetMetaInfo
local value = itemLib.GetMetaInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetMetaInfo returned " .. type(value))
for _,key in ipairs({"isInactive","hasMetaState","isMetaEnchancer","isUniversalMetaEnchancer","isUpgradeAgent","isSingleUpgradeAgent","improvement"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetName default functions/ItemLibGetName
local value = itemLib.GetName(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(apitype(value) == "WString", "itemLib.GetName returned " .. type(value))

-- case reader.itemLib.GetOverallCount default functions/ItemLibGetOverallCount
local value = itemLib.GetOverallCount(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "number", "itemLib.GetOverallCount returned " .. type(value))

-- case reader.itemLib.GetOverallStackCount default functions/ItemLibGetOverallStackCount
local value = itemLib.GetOverallStackCount(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "number", "itemLib.GetOverallStackCount returned " .. type(value))

-- case reader.itemLib.GetOwnershipLimit default functions/ItemLibGetOwnershipLimit
local value = itemLib.GetOwnershipLimit(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "number", "itemLib.GetOwnershipLimit returned " .. type(value))

-- case reader.itemLib.GetPriceInfo default functions/ItemLibGetPriceInfo
local value = itemLib.GetPriceInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetPriceInfo returned " .. type(value))
for _,key in ipairs({"sellPrice","auctionPrice","buyPrice","basePrice"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetQuality default functions/ItemLibGetQuality
local value = itemLib.GetQuality(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetQuality returned " .. type(value))
for _,key in ipairs({"quality","isNeedVisualize","isCursed","hasSetBonus"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetRequiredLevel default functions/ItemLibGetRequiredLevel
local value = itemLib.GetRequiredLevel(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "number", "itemLib.GetRequiredLevel returned " .. type(value))

-- case reader.itemLib.GetRootCategories default functions/ItemLibGetRootCategories
local value = itemLib.GetRootCategories()
assert(type(value) == "table", "itemLib.GetRootCategories returned " .. type(value))

-- case reader.itemLib.GetStackInfo default functions/ItemLibGetStackInfo
local value = itemLib.GetStackInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetStackInfo returned " .. type(value))
for _,key in ipairs({"count","limit"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.GetSysName default functions/ItemLibGetSysName
local value = itemLib.GetSysName(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "string", "itemLib.GetSysName returned " .. type(value))

-- case reader.itemLib.GetUsageInfo default functions/ItemLibGetUsageInfo
local value = itemLib.GetUsageInfo(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "table", "itemLib.GetUsageInfo returned " .. type(value))
for _,key in ipairs({"isUseItemAndTakeAction","isUseOnItemAndTakeAction","isUseOnMountAndTakeAction","useStack","useAmount"}) do assert(value[key] ~= nil, key) end

-- case reader.itemLib.IsQuestRelated default functions/ItemLibIsQuestRelated
local value = itemLib.IsQuestRelated(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "boolean", "itemLib.IsQuestRelated returned " .. type(value))

-- case reader.itemLib.IsUnpackOnPickup default functions/ItemLibIsUnpackOnPickup
local value = itemLib.IsUnpackOnPickup(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT))
assert(type(value) == "boolean", "itemLib.IsUnpackOnPickup returned " .. type(value))

-- case reader.loot.GetCommonInfo default functions/LootGetCommonInfo
local value = loot.GetCommonInfo()
assert(type(value) == "table", "loot.GetCommonInfo returned " .. type(value))

-- case reader.loot.GetGreedNeedForLootTimeMs default functions/LootGetGreedNeedForLootTimeMs
local value = loot.GetGreedNeedForLootTimeMs()
assert(type(value) == "number", "loot.GetGreedNeedForLootTimeMs returned " .. type(value))

-- case reader.loot.GetLootGroupPartInfo default functions/LootGetLootGroupPartInfo
local value = loot.GetLootGroupPartInfo()
assert(type(value) == "table", "loot.GetLootGroupPartInfo returned " .. type(value))
for _,key in ipairs({"lootGroup"}) do assert(value[key] ~= nil, key) end

-- case reader.loot.GetLootScheme default functions/LootGetLootScheme
local value = loot.GetLootScheme()
assert(type(value) == "number", "loot.GetLootScheme returned " .. type(value))

-- case reader.loot.GetMinItemQualityForLootScheme default functions/LootGetMinItemQualityForLootScheme
local value = loot.GetMinItemQualityForLootScheme()
assert(type(value) == "number", "loot.GetMinItemQualityForLootScheme returned " .. type(value))

-- case reader.mailBox.GetInfo default functions/MailBoxGetInfo
local value = mailBox.GetInfo()
assert(type(value) == "table", "mailBox.GetInfo returned " .. type(value))
for _,key in ipairs({"totalMessages","unreadMessages"}) do assert(value[key] ~= nil, key) end

-- case reader.mailBox.GetLimits default functions/MailBoxGetLimits
local value = mailBox.GetLimits()
assert(type(value) == "table", "mailBox.GetLimits returned " .. type(value))
for _,key in ipairs({"maxMailItemsCount"}) do assert(value[key] ~= nil, key) end

-- case reader.mailBox.IsActive default functions/MailBoxIsActive
local value = mailBox.IsActive()
assert(type(value) == "boolean", "mailBox.IsActive returned " .. type(value))

-- case reader.mailBox.IsInteracting default functions/MailBoxIsInteracting
local value = mailBox.IsInteracting()
assert(type(value) == "boolean", "mailBox.IsInteracting returned " .. type(value))

-- case reader.mailBox.IsReady default functions/MailBoxIsReady
local value = mailBox.IsReady()
assert(type(value) == "boolean", "mailBox.IsReady returned " .. type(value))

-- case reader.matchMaking.GetEventCategories default functions/MatchMakingGetEventCategories
local value = matchMaking.GetEventCategories()
assert(type(value) == "table", "matchMaking.GetEventCategories returned " .. type(value))

-- case reader.matchMaking.IsAvatarInMatchMakingEvent default functions/MatchMakingIsAvatarInMatchMakingEvent
local value = matchMaking.IsAvatarInMatchMakingEvent()
assert(type(value) == "boolean", "matchMaking.IsAvatarInMatchMakingEvent returned " .. type(value))

-- case reader.mission.GetCameraDirection default functions/MissionGetCameraDirection
local value = mission.GetCameraDirection()
assert(type(value) == "number", "mission.GetCameraDirection returned " .. type(value))

-- case reader.mission.GetChatInput default functions/MissionGetChatInput
local value = mission.GetChatInput()
assert(type(value) == "table", "mission.GetChatInput returned " .. type(value))
for _,key in ipairs({"sysCmdType","hasPrefix","cmdName","cmdArg","text"}) do assert(value[key] ~= nil, key) end

-- case reader.mission.GetGlobalDateTime default functions/MissionGetGlobalDateTime
local value = mission.GetGlobalDateTime()
assert(type(value) == "table", "mission.GetGlobalDateTime returned " .. type(value))

-- case reader.mission.GetGlobalDateTimeMs default functions/MissionGetGlobalDateTimeMs
local value = mission.GetGlobalDateTimeMs()
assert(type(value) == "number", "mission.GetGlobalDateTimeMs returned " .. type(value))

-- case reader.mission.GetMaxCharacterSceneCount default functions/MissionGetMaxCharacterSceneCount
local value = mission.GetMaxCharacterSceneCount()
assert(type(value) == "number", "mission.GetMaxCharacterSceneCount returned " .. type(value))

-- case reader.mission.GetPlayTimeMs default functions/MissionGetPlayTimeMs
local value = mission.GetPlayTimeMs()
assert(type(value) == "number", "mission.GetPlayTimeMs returned " .. type(value))

-- case reader.mission.GetShardName default functions/MissionGetShardName
local value = mission.GetShardName()
assert(apitype(value) == "WString", "mission.GetShardName returned " .. type(value))

-- case reader.mission.GetWorldTimeMs default functions/MissionGetWorldTimeMs
local value = mission.GetWorldTimeMs()
assert(type(value) == "number", "mission.GetWorldTimeMs returned " .. type(value))

-- case reader.mount.GetActiveSatiation default functions/MountGetActiveSatiation
local value = mount.GetActiveSatiation()
assert(type(value) == "number", "mount.GetActiveSatiation returned " .. type(value))

-- case reader.mount.GetActiveSkin default functions/MountGetActiveSkin
local value = mount.GetActiveSkin()
assert(type(value) == "number", "mount.GetActiveSkin returned " .. type(value))

-- case reader.mount.GetMetamorphBaseInfo default functions/MountGetMetamorphBaseInfo
local value = mount.GetMetamorphBaseInfo()
assert(type(value) == "table", "mount.GetMetamorphBaseInfo returned " .. type(value))
for _,key in ipairs({"switchCost"}) do assert(value[key] ~= nil, key) end

-- case reader.mount.GetMounts default functions/MountGetMounts
local value = mount.GetMounts()
assert(type(value) == "table", "mount.GetMounts returned " .. type(value))

-- case reader.object.CanAttack default functions/ObjectCanAttack
local value = object.CanAttack(avatar.GetId())
assert(type(value) == "boolean", "object.CanAttack returned " .. type(value))

-- case reader.object.GetBuffs default functions/ObjectGetBuffs
local value = object.GetBuffs(avatar.GetId())
assert(type(value) == "table", "object.GetBuffs returned " .. type(value))

-- case reader.object.GetDetectors default functions/ObjectGetDetectors
local value = object.GetDetectors(avatar.GetId())
assert(type(value) == "table", "object.GetDetectors returned " .. type(value))

-- case reader.object.GetDiminishingState default functions/ObjectGetDiminishingState
local value = object.GetDiminishingState(avatar.GetId())
assert(type(value) == "table", "object.GetDiminishingState returned " .. type(value))

-- case reader.object.GetManaType default functions/ObjectGetManaType
local value = object.GetManaType(avatar.GetId())
assert(type(value) == "number", "object.GetManaType returned " .. type(value))

-- case reader.object.GetWorldSecrets default functions/ObjectGetWorldSecrets
local value = object.GetWorldSecrets(avatar.GetId())
assert(type(value) == "table", "object.GetWorldSecrets returned " .. type(value))

-- case reader.object.IsDetected default functions/ObjectIsDetected
local value = object.IsDetected(avatar.GetId())
assert(type(value) == "boolean", "object.IsDetected returned " .. type(value))

-- case reader.object.IsEnemy default functions/ObjectIsEnemy
local value = object.IsEnemy(avatar.GetId())
assert(type(value) == "boolean", "object.IsEnemy returned " .. type(value))

-- case reader.object.IsFriend default functions/ObjectIsFriend
local value = object.IsFriend(avatar.GetId())
assert(type(value) == "boolean", "object.IsFriend returned " .. type(value))

-- case reader.object.IsInteractable default functions/ObjectIsInteractable
local value = object.IsInteractable(avatar.GetId())
assert(type(value) == "boolean", "object.IsInteractable returned " .. type(value))

-- case reader.object.IsUsable default functions/ObjectIsUsable
local value = object.IsUsable(avatar.GetId())
assert(type(value) == "boolean", "object.IsUsable returned " .. type(value))

-- case reader.objects.GetTracks default functions/ObjectsGetTracks
local value = objects.GetTracks()
assert(type(value) == "table", "objects.GetTracks returned " .. type(value))

-- case reader.options.GetPageIds default functions/OptionsGetPageIds
local value = options.GetPageIds()
assert(type(value) == "table", "options.GetPageIds returned " .. type(value))

-- case reader.order.GetBonusDuration default functions/OrderGetBonusDuration
local value = order.GetBonusDuration()
assert(type(value) == "number", "order.GetBonusDuration returned " .. type(value))

-- case reader.poweredLSWeaponsLib.GetItems default functions/PoweredLSWeaponsLibGetItems
local value = poweredLSWeaponsLib.GetItems()
assert(type(value) == "table", "poweredLSWeaponsLib.GetItems returned " .. type(value))

-- case reader.premiumLib.GetInfo default functions/PremiumLibGetInfo
local value = premiumLib.GetInfo()
assert(type(value) == "table", "premiumLib.GetInfo returned " .. type(value))
for _,key in ipairs({"stageNumber","bonusStageNumber","totalStages","stageProgress","sumToNextStage","totalProgress","totalSum"}) do assert(value[key] ~= nil, key) end

-- case reader.questionLib.GetQuestions default functions/QuestionLibGetQuestions
local value = questionLib.GetQuestions()
assert(type(value) == "table", "questionLib.GetQuestions returned " .. type(value))

-- case reader.raid.GetInviteInfo raid functions/RaidGetInviteInfo
local value = raid.GetInviteInfo()
assert(type(value) == "table", "raid.GetInviteInfo returned " .. type(value))

-- case reader.raid.GetLeader raid functions/RaidGetLeader
local value = raid.GetLeader()
assert(apitype(value) == "UniqueId", "raid.GetLeader returned " .. type(value))

-- case reader.raid.GetMembers raid functions/RaidGetMembers
local value = raid.GetMembers()
assert(type(value) == "table", "raid.GetMembers returned " .. type(value))

-- case reader.raid.IsExist raid functions/RaidIsExist
local value = raid.IsExist()
assert(type(value) == "boolean", "raid.IsExist returned " .. type(value))

-- case reader.remortCreation.GetAvatarTemplatesInfo default functions/RemortCreationGetAvatarTemplatesInfo
local value = remortCreation.GetAvatarTemplatesInfo()
assert(type(value) == "table", "remortCreation.GetAvatarTemplatesInfo returned " .. type(value))
for _,key in ipairs({"growthCount"}) do assert(value[key] ~= nil, key) end

-- case reader.remortCreation.GetVariationsStatus default functions/RemortCreationGetVariationsStatus
local value = remortCreation.GetVariationsStatus()
assert(type(value) == "table", "remortCreation.GetVariationsStatus returned " .. type(value))
for _,key in ipairs({"isActual","isInProgress"}) do assert(value[key] ~= nil, key) end

-- case reader.remort.GetAbilitiesForSharing default functions/RemortGetAbilitiesForSharing
local value = remort.GetAbilitiesForSharing()
assert(type(value) == "table", "remort.GetAbilitiesForSharing returned " .. type(value))

-- case reader.remort.GetRemortsList default functions/RemortGetRemortsList
local value = remort.GetRemortsList()
assert(type(value) == "table", "remort.GetRemortsList returned " .. type(value))

-- case reader.remort.GetSharedAbilitiesCount default functions/RemortGetSharedAbilitiesCount
local value = remort.GetSharedAbilitiesCount()
assert(type(value) == "number", "remort.GetSharedAbilitiesCount returned " .. type(value))

-- case reader.rules.GetWishmasterMultiplyingInfos default functions/RulesGetWishmasterMultiplyingInfos
local value = rules.GetWishmasterMultiplyingInfos()
assert(type(value) == "table", "rules.GetWishmasterMultiplyingInfos returned " .. type(value))

-- case reader.runeLib.GetCommonInfo default functions/RuneLibGetCommonInfo
local value = runeLib.GetCommonInfo()
assert(type(value) == "table", "runeLib.GetCommonInfo returned " .. type(value))
for _,key in ipairs({"goldDust","crystalCrumb"}) do assert(value[key] ~= nil, key) end

-- case reader.social.GetFriendList default functions/SocialGetFriendList
local value = social.GetFriendList()
assert(type(value) == "table", "social.GetFriendList returned " .. type(value))

-- case reader.social.GetIgnoreList default functions/SocialGetIgnoreList
local value = social.GetIgnoreList()
assert(type(value) == "table", "social.GetIgnoreList returned " .. type(value))

-- case reader.soulProgressLib.GetCurrentExperience default functions/SoulProgressLibGetCurrentExperience
local value = soulProgressLib.GetCurrentExperience()
assert(type(value) == "number", "soulProgressLib.GetCurrentExperience returned " .. type(value))

-- case reader.soulProgressLib.GetInfo default functions/SoulProgressLibGetInfo
local value = soulProgressLib.GetInfo()
assert(type(value) == "table", "soulProgressLib.GetInfo returned " .. type(value))
for _,key in ipairs({"minSoulExpLevel"}) do assert(value[key] ~= nil, key) end

-- case reader.soulProgressLib.GetRerollPrice default functions/SoulProgressLibGetRerollPrice
local value = soulProgressLib.GetRerollPrice()
assert(type(value) == "number", "soulProgressLib.GetRerollPrice returned " .. type(value))

-- case reader.soulProgressLib.GetSelectedTalents default functions/SoulProgressLibGetSelectedTalents
local value = soulProgressLib.GetSelectedTalents()
assert(type(value) == "table", "soulProgressLib.GetSelectedTalents returned " .. type(value))

-- case reader.soulProgressLib.GetTalentGraph default functions/SoulProgressLibGetTalentGraph
local value = soulProgressLib.GetTalentGraph()
assert(type(value) == "table", "soulProgressLib.GetTalentGraph returned " .. type(value))
for _,key in ipairs({"version"}) do assert(value[key] ~= nil, key) end

-- case reader.unit.CanUse default functions/UnitCanUse
local value = unit.CanUse(avatar.GetId())
assert(type(value) == "boolean", "unit.CanUse returned " .. type(value))

-- case reader.unit.GetClass default functions/UnitGetClass
local value = unit.GetClass(avatar.GetId())
assert(type(value) == "table", "unit.GetClass returned " .. type(value))
assert(value.className == "WARRIOR" and type(value.manaType) == "number")
for _,key in ipairs({"name","greatName","raceClassName"}) do assert(apitype(value[key]) == "WString", key) end

-- case reader.unit.GetEquipmentSize default functions/UnitGetEquipmentSize
local value = unit.GetEquipmentSize(avatar.GetId())
assert(type(value) == "number", "unit.GetEquipmentSize returned " .. type(value))

-- case reader.unit.GetGearScore default functions/UnitGetGearScore
local value = unit.GetGearScore(avatar.GetId())
assert(type(value) == "number", "unit.GetGearScore returned " .. type(value))

-- case reader.unit.GetLevel default functions/UnitGetLevel
local value = unit.GetLevel(avatar.GetId())
assert(type(value) == "number", "unit.GetLevel returned " .. type(value))

-- case reader.unit.GetOvertipCustomView default functions/UnitGetOvertipCustomView
local value = unit.GetOvertipCustomView(avatar.GetId())
assert(type(value) == "number", "unit.GetOvertipCustomView returned " .. type(value))

-- case reader.unit.GetPlayerShardName default functions/UnitGetPlayerShardName
local value = unit.GetPlayerShardName(avatar.GetId())
assert(apitype(value) == "WString", "unit.GetPlayerShardName returned " .. type(value))

-- case reader.unit.GetPvPFlagInfo default functions/UnitGetPvPFlagInfo
local value = unit.GetPvPFlagInfo(avatar.GetId())
assert(type(value) == "table", "unit.GetPvPFlagInfo returned " .. type(value))
for _,key in ipairs({"isOn"}) do assert(value[key] ~= nil, key) end

-- case reader.unit.GetRage default functions/UnitGetRage
local value = unit.GetRage(avatar.GetId())
assert(type(value) == "number", "unit.GetRage returned " .. type(value))

-- case reader.unit.GetRitualActivePreset default functions/UnitGetRitualActivePreset
local value = unit.GetRitualActivePreset()
assert(type(value) == "number", "unit.GetRitualActivePreset returned " .. type(value))

-- case reader.unit.GetRuneWoundsComplexity default functions/UnitGetRuneWoundsComplexity
local value = unit.GetRuneWoundsComplexity(avatar.GetId())
assert(type(value) == "number", "unit.GetRuneWoundsComplexity returned " .. type(value))

-- case reader.unit.GetWill default functions/UnitGetWill
local value = unit.GetWill(avatar.GetId())
assert(type(value) == "number", "unit.GetWill returned " .. type(value))

-- case reader.unit.GetZonePvPDanger default functions/UnitGetZonePvPDanger
local value = unit.GetZonePvPDanger(avatar.GetId())
assert(type(value) == "string", "unit.GetZonePvPDanger returned " .. type(value))

-- case reader.unit.GetZonePvPType default functions/UnitGetZonePvPType
local value = unit.GetZonePvPType(avatar.GetId())
assert(type(value) == "number", "unit.GetZonePvPType returned " .. type(value))

-- case reader.unit.HasEquipment default functions/UnitHasEquipment
local value = unit.HasEquipment(avatar.GetId())
assert(type(value) == "boolean", "unit.HasEquipment returned " .. type(value))

-- case reader.unit.IsAggressive default functions/UnitIsAggressive
local value = unit.IsAggressive(avatar.GetId())
assert(type(value) == "boolean", "unit.IsAggressive returned " .. type(value))

-- case reader.unit.IsAvatarRelated default functions/UnitIsAvatarRelated
local value = unit.IsAvatarRelated(avatar.GetId())
assert(type(value) == "boolean", "unit.IsAvatarRelated returned " .. type(value))

-- case reader.unit.IsTagged default functions/UnitIsTagged
local value = unit.IsTagged(avatar.GetId())
assert(type(value) == "boolean", "unit.IsTagged returned " .. type(value))

-- case reader.unit.IsTaggedByMainPlayer default functions/UnitIsTaggedByMainPlayer
local value = unit.IsTaggedByMainPlayer(avatar.GetId())
assert(type(value) == "boolean", "unit.IsTaggedByMainPlayer returned " .. type(value))

-- case reader.unit.IsUsable default functions/UnitIsUsable
local value = unit.IsUsable(avatar.GetId())
assert(type(value) == "boolean", "unit.IsUsable returned " .. type(value))

-- case reader.userMods.GetAccountUniqueId default functions/UserModsGetAccountUniqueId
local value = userMods.GetAccountUniqueId()
assert(type(value) == "string", "userMods.GetAccountUniqueId returned " .. type(value))

-- case reader.userMods.GetCallStack default functions/UserModsGetCallStack
local value = userMods.GetCallStack()
assert(type(value) == "table", "userMods.GetCallStack returned " .. type(value))

-- case reader.wheelOfLoot.GetList default functions/WheelOfLootGetList
local value = wheelOfLoot.GetList()
assert(type(value) == "table", "wheelOfLoot.GetList returned " .. type(value))
