-- case queue.category default types/InstancedEventCategoryId functions/MatchMakingGetEventCategories functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingGetEventInfo functions/MatchMakingGetEventsByCategory
matchMaking.ListenEvents(true)
local categories = matchMaking.GetEventCategories()
local id = matchMaking.GetEvents()[1]
local category = matchMaking.GetEventInfo(id).category
assert(categories[1] == category and categories[0] == nil)
assert(apitype(category) == "InstancedEventCategoryId")
local info = category:GetInfo()
assert(info.sysName == "EventCategory_Raid" and apitype(info.name) == "WString" and info.allowDummyPass == false)
assert(matchMaking.GetEventsByCategory(category, "pve")[1] == id)
assert(next(matchMaking.GetEventsByCategory(category, "pvp")) == nil)

-- case queue.destination default types/LfgDestinationCategoryId types/LfgDestinationId functions/LfgLibGetDestinationCategories functions/LfgLibGetDestinations functions/LfgLibGetDestinationsInCategory
local category = lfgLib.GetDestinationCategories()[0]
local target = lfgLib.GetDestinations()[1]
assert(apitype(category) == "LfgDestinationCategoryId" and apitype(target) == "LfgDestinationId")
assert(apitype(target:GetInfo().name) == "WString")
assert(apitype(category:GetInfo().name) == "WString" and category:GetInfo().sysName ~= "")
assert(lfgLib.GetDestinationsInCategory(category)[0] == target and target:GetInfo().category == category)

-- case queue.rank default types/GuildRankId
local rank = guild.GetRankInfo(1)
assert(apitype(rank.resource) == "GuildRankId")
local info = rank.resource:GetInfo()
assert(info.sysName == rank.sysName and info.sysName ~= "")
local read = userMods.FromWString
assert(read(info.name) == read(rank.name) and read(info.description) == read(rank.description))

-- case queue.team yar types/BattlegroundMarkId types/LuaRaceClassInfoPart types/FactionId functions/MatchMakingGetEventProgressInfo
local member = matchMaking.GetEventProgressInfo().members[0]
local mark = member.battlegroundMarkId
assert(apitype(mark) == "BattlegroundMarkId")
assert(apitype(mark:GetInfo().image) == "WString" and mark:GetInfo().sysName == "League")
assert(apitype(member.factionId) == "FactionId")
local f = member.factionId:GetInfo()
assert(f.sysName == "League" and apitype(f.name) == "WString")
assert(type(f.hide) == "boolean" and type(f.hideNotification) == "boolean")

local rc = member.raceClass
assert(rc.sysName == "WARRIOR" and rc.sysClassName == "WARRIOR" and rc.sysRaceName == "Kanian")
for _, key in ipairs({"name", "description", "className", "raceName"}) do
    assert(apitype(rc[key]) == "WString")
end

-- case queue.bossSlots default enums/GuildBossAbilitySlot
local slots = guildBossLib.GetAbilitiesSlots()
assert(apitype(slots[ENUM_GuildBossAbilitySlot_CommonActive].spells[1]) == "SpellId")
assert(apitype(slots[ENUM_GuildBossAbilitySlot_CommonPassive].abilities[1]) == "AbilityId")
assert(slots[ENUM_GuildBossAbilitySlot_RarePassive] == nil and slots[ENUM_GuildBossAbilitySlot_RareActive] == nil)
assert(slots[ENUM_GuildBossAbilitySlot_LegendaryPassive] == nil and slots[ENUM_GuildBossAbilitySlot_LegendaryActive] == nil)
