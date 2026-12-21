-- case estate.storage queue functions/GuildGetStorageActiveTab functions/GuildSetStorageActiveTab functions/GuildSetStorageTabParams
local head, officer = guild.GetRankInfo(0).resource, guild.GetRankInfo(1).resource
assert(guild.GetStorageActiveTab() == 1)
guild.SetStorageActiveTab(2)
guild.SetStorageActiveTab(1.5)
assert(guild.GetStorageActiveTab() == 2)
local w = userMods.ToWString
guild.SetStorageTabParams(2, w("Changed"), 2, {[head]=true})
assert(userMods.FromWString(guild.GetStorageTabsInfo()[2].name) == "Tools")
guild.SetStorageTabParams(2, w("Changed"), 2, {[head]=true, [officer]=true})
local tab = guild.GetStorageTabsInfo()[2]
assert(tab.color == 2 and tab.ranks[officer] and userMods.FromWString(tab.name) == "Changed")

-- case estate.banner queue functions/GuildDistributeTabard events/GuildMemberTabardChanged events/GuildTabardsChanged
local id, marks, member = guild.GetMembers()[2], 0
common.RegisterEventHandler(function(p) member = p end, "EVENT_GUILD_MEMBER_TABARD_CHANGED")
common.RegisterEventHandler(function() marks = marks+1 end, "EVENT_GUILD_TABARDS_CHANGED")
assert(guild.CanDistributeTabard(id))
guild.DistributeTabard(id, ENUM_TabardType_Common)
guild.DistributeTabard(id, ENUM_TabardType_Common)
assert(marks == 1 and member.id == id and userMods.FromWString(member.name) == "Rin")
assert(guild.GetMemberInfo(id).tabardType == ENUM_TabardType_Common)
assert(guild.GetDistributedTabards()[ENUM_TabardType_Common] == 1)

-- case estate.identity queue functions/GuildGetTexture events/GuildNeedRenameChanged
local needed
common.RegisterEventHandler(function() needed = guild.IsNeedRename() end, "EVENT_GUILD_NEED_RENAME_CHANGED")
assert(guild.IsNeedRename() and apitype(guild.GetTexture()) == "TextureId")
guild.Rename(userMods.ToWString("West"))
assert(needed == false and userMods.FromWString(guild.GetName()) == "West")

-- case estate.quests default functions/GuildGetBossInfo functions/GuildHallLibGetQuestReward functions/GuildBossLibGetQuestReward
local boss = guild.GetBossInfo()
assert(boss.hasBoss and boss.gearScore == 4200 and boss.experience == 76000)
assert(boss.states[2].experienceRequired == 50000 and boss.states[2].maxAvailableAbilities == 3)
local hall = guildHallLib.GetQuestReward(guildHallLib.GetQuests()[1].questId)
assert(hall.experience == 21000 and hall.money == 3000)
local reward = guildBossLib.GetQuestReward(guildBossLib.GetQuests()[1].questId)
assert(reward.experience == 84000 and reward.loyalty == 2 and reward.authority == 15)

-- case estate.hall queue functions/GuildHallLibCreate events/GuildHallStateChanged
local updates, w = 0, userMods.ToWString
common.RegisterEventHandler(function() updates = updates+1 end, "EVENT_GUILD_HALL_STATE_CHANGED")
assert(guildHallLib.CanCreate().result and not guildHallLib.IsExist())
guildHallLib.Create(w("Keep"), w("Bear"), 99)
assert(not guildHallLib.IsExist())
guildHallLib.Create(w("Keep"), w("Bear"), 1)
guildHallLib.Create(w("Other"), w("Wolf"), 1)
assert(updates == 1 and guildHallLib.IsExist() and not guildHallLib.CanCreate().result)
assert(userMods.FromWString(guildHallLib.GetName()) == "Keep")
assert(guildBossLib.IsExist() and userMods.FromWString(guildBossLib.GetSelfName()) == "Bear")

-- case estate.legacy_hall queue functions/GuildCreateGuildHall
guild.CreateGuildHall(userMods.ToWString("Outpost"))
assert(guildHallLib.IsExist() and userMods.FromWString(guildHallLib.GetName()) == "Outpost")
