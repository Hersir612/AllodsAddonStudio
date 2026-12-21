-- case guild.members default functions/GuildGetMembers functions/GuildGetAvatarMemberId functions/GuildIsExist functions/GuildGetLeader functions/GuildIsLeader functions/GuildGetMember functions/GuildGetMemberInfo functions/GuildGetRank functions/GuildGetRanksCount functions/GuildGetRankInfo functions/GuildGetRights functions/GuildHasRight
local m, me = guild.GetMembers(), guild.GetAvatarMemberId()
assert(guild.IsExist() and #m == 4 and m[2] == me)
assert(guild.GetLeader() == m[1] and guild.IsLeader(m[1]))
assert(not guild.IsLeader() and not guild.IsLeader(me))
assert(guild.GetMember(guild.GetMemberInfo(me).name) == me)
local index, resource = guild.GetRank(me)
assert(index == 1 and resource and guild.GetRanksCount() == 4)
local rank = guild.GetRankInfo(index)
assert(rank.resource == resource and rank.rank == index)
assert(guild.GetRankInfo(resource).sysName == rank.sysName)
local right = GUILD_MEMBER_RIGHT_PROMOTE_DEMOTE
assert(guild.GetRights(me)[right] and guild.HasRight(right))
assert(not guild.HasRight(GUILD_MEMBER_RIGHT_MANAGE_GUILD_STORAGE))

-- case guild.absent raid functions/GuildIsExist functions/GuildIsLeader functions/GuildGetLeader functions/GuildGetAvatarMemberId functions/GuildGetProgress functions/GuildGetBankInfo functions/GuildGetHistoryInfo
assert(not guild.IsExist() and not guild.IsLeader())
assert(guild.GetLeader() == nil and guild.GetAvatarMemberId() == nil)
assert(guild.GetProgress() == nil and guild.GetBankInfo() == nil and guild.GetHistoryInfo() == nil)

-- case guild.notices default functions/GuildGetLimits functions/GuildSetMessage functions/GuildGetMessage functions/GuildSetDescription functions/GuildGetDescription functions/GuildCanRename functions/GuildIsNeedRename functions/GuildRename functions/GuildGetName events/GuildMessageChanged events/GuildDescriptionChanged events/GuildNameChanged
local w, read = userMods.ToWString, userMods.FromWString
local messages, descriptions, names = 0, 0, 0
common.RegisterEventHandler(function() messages = messages+1 end, "EVENT_GUILD_MESSAGE_CHANGED")
common.RegisterEventHandler(function() descriptions = descriptions+1 end, "EVENT_GUILD_DESCRIPTION_CHANGED")
common.RegisterEventHandler(function() names = names+1 end, "EVENT_GUILD_NAME_CHANGED")
local n = guild.GetLimits().guildMessageLimit
guild.SetMessage(w(string.rep("a", n+1)))
guild.SetMessage(w(string.rep("a", n)))
assert(read(guild.GetMessage()) == string.rep("a", n) and messages == 1)
guild.SetDescription(w("New description"))
assert(read(guild.GetDescription()) == "New description" and descriptions == 1)
assert(guild.CanRename() and not guild.IsNeedRename())
guild.Rename(w("Лига"))
guild.Rename(w("Лига"))
assert(read(guild.GetName()) == "Лига" and names == 1)

-- case guild.promotion default functions/GuildGetMembers functions/GuildSetMemberDescription functions/GuildGetMemberDescription functions/GuildGetMemberInfo functions/GuildChangeRank functions/GuildGetRank events/GuildMemberChanged events/GuildMemberRankChanged
local id = guild.GetMembers()[4]
local changed, promoted
common.RegisterEventHandler(function(p) changed = p end, "EVENT_GUILD_MEMBER_CHANGED")
common.RegisterEventHandler(function(p) promoted = p end, "EVENT_GUILD_MEMBER_RANK_CHANGED")
guild.SetMemberDescription(id, userMods.ToWString("Recruit"))
assert(changed.id == id and userMods.FromWString(changed.name) == "Тихомир")
assert(userMods.FromWString(guild.GetMemberDescription(id)) == "Recruit")
assert(userMods.FromWString(guild.GetMemberInfo(id).description) == "Recruit")
changed = nil
guild.ChangeRank(id, 2)
assert(promoted.id == id and changed.id == id and guild.GetRank(id) == 2)
promoted = nil
guild.ChangeRank(id, 1)
assert(guild.GetRank(id) == 2 and promoted == nil)

-- case guild.progress default functions/GuildGetCreationTime functions/GuildGetEnableTime functions/GuildGetProgress functions/GuildGetSeasonProgress functions/GuildGetRewardFactor functions/GuildGetRewards functions/GuildGetMissions functions/GuildGetMounts functions/GuildGetRankInfo functions/GuildGetCurrencies functions/GuildGetProfitableCurrencies functions/GuildGetBuffs functions/GuildGetTabards functions/GuildGetDistributedTabards functions/GuildGetTabardBonus functions/GuildGetRootInfo functions/GuildCanDistributeTabard functions/GuildGetAvatarMemberId
assert(guild.GetCreationTime().y == 2023 and guild.GetEnableTime().y == 2025)
assert(guild.GetProgress().level == 7 and guild.GetSeasonProgress().level == 2)
assert(guild.GetRewardFactor() == 1.25 and guild.GetRewards()[0].level == 5)
assert(guild.GetMissions()[1] and guild.GetMounts()[1].ranks[guild.GetRankInfo(0).resource])
assert(guild.GetCurrencies()[1] and guild.GetProfitableCurrencies()[1] and guild.GetBuffs()[0])
assert(guild.GetTabards()[ENUM_TabardType_Common] == 12)
assert(guild.GetDistributedTabards()[ENUM_TabardType_Common] == 4)
assert(guild.GetTabardBonus().alchemyDurationPercent == 15 and guild.GetRootInfo().tabard)
assert(not guild.CanDistributeTabard(guild.GetAvatarMemberId()))

-- case guild.bank default functions/GuildGetBankInfo functions/GuildGetMoney functions/GuildTransferMoney events/GuildBankMoneyChanged events/GuildBankHistoryChanged events/GuildBankOperationResult enums/TransferMoneyOperationDirection enums/GuildBankOperation
local bank = guild.GetBankInfo()
assert(bank.realMinimumTransaction == 1000 and bank.guildHistorySize == 2)
local money, changes, history, result = guild.GetMoney(), 0, 0
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_GUILD_BANK_MONEY_CHANGED")
common.RegisterEventHandler(function() history = history+1 end, "EVENT_GUILD_BANK_HISTORY_CHANGED")
common.RegisterEventHandler(function(p) result = p end, "EVENT_GUILD_BANK_OPERATION_RESULT")
local function transfer(amount, direction)
    guild.TransferMoney(amount, ENUM_MoneyChangeReason_DirectTransfer, direction, userMods.ToWString("Payment"))
end
transfer(500, ENUM_TransferMoneyOperationDirection_Avatar2GuildBank)
assert(not result.success and guild.GetMoney() == money and changes == 0)
transfer(10000, ENUM_TransferMoneyOperationDirection_Avatar2GuildBank)
assert(result.success and result.sysOperationType == "ENUM_GuildBankOperation_TransferMoney")
assert(guild.GetMoney() == money+10000 and guild.GetBankInfo().guildHistorySize == 3)
transfer(10000, ENUM_TransferMoneyOperationDirection_GuildBank2Avatar)
assert(guild.GetMoney() == money and changes == 2 and history == 2)

-- case guild.balance default functions/GuildGetAvatarMemberId functions/GuildGetMemberBalance functions/GuildCorrectMemberBalance functions/GuildSetMinimumTransaction functions/GuildGetBankInfo events/GuildMemberBalanceChanged events/GuildBankMinimumTransactionChanged
local me, balance, changes = guild.GetAvatarMemberId(), nil, 0
common.RegisterEventHandler(function(p) balance = p end, "EVENT_GUILD_MEMBER_BALANCE_CHANGED")
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_GUILD_BANK_MINIMUM_TRANSACTION_CHANGED")
assert(guild.GetMemberBalance(me) == 125000)
guild.CorrectMemberBalance(me, -25000, userMods.ToWString("Correction"))
assert(guild.GetMemberBalance(me) == 100000 and balance.id == me)
guild.SetMinimumTransaction(2000)
guild.SetMinimumTransaction(2000)
guild.SetMinimumTransaction(guild.GetBankInfo().maximumTransaction+1)
assert(guild.GetBankInfo().realMinimumTransaction == 2000 and changes == 1)

-- case guild.ledger default+step functions/GuildGetHistoryInfo functions/GuildGetOperationHistory functions/GuildGetSelfOperationHistory functions/GuildRequestOperationHistory functions/GuildRequestSelfOperationHistory functions/GuildGetAvatarMemberId events/GuildOperationHistoryReady events/GuildSelfOperationHistoryReady
local kind, order = ENUM_GuildHistoryType_Money, ENUM_GuildHistoryOrder_OPERATIONTIME
local info = guild.GetHistoryInfo()[kind]
assert(info.size == 2 and info.pageSize == 20)
local page, rows, personal
common.RegisterEventHandler(function(p)
    page, rows = p, guild.GetOperationHistory(p.historyType)
end, "EVENT_GUILD_OPERATION_HISTORY_READY")
common.RegisterEventHandler(function(p)
    personal = guild.GetSelfOperationHistory(p.historyType)
end, "EVENT_GUILD_SELF_OPERATION_HISTORY_READY")
guild.RequestOperationHistory(kind, 1, order, true)
guild.RequestSelfOperationHistory(kind)
assert(rows == nil and personal == nil)
Global("AouiAfterStep", function()
    assert(page.historyType == kind and page.orderBy == order and page.rearOrder and page.page == 1)
    assert(#rows == 2 and rows[1].balanceChange == 250000 and rows[2].balanceChange == -75000)
    assert(rows[1].actorMemberId == guild.GetAvatarMemberId() and rows[1].timeMs > rows[2].timeMs)
    assert(rows[1].operationType == ENUM_MoneyChangeReason_DirectTransfer)
    assert(rows[1].members[1].id == guild.GetAvatarMemberId() and rows[1].ranks[1] == 1)
    assert(rows[1].tabards[1] == ENUM_TabardType_Common)
    assert(personal[1].moneyChange == 250000 and personal[1].changeReason == ENUM_MoneyChangeReason_DirectTransfer)
    assert(guild.GetOperationHistory(kind) == nil and guild.GetSelfOperationHistory(kind) == nil)
end)

-- case guild.vendor default+step functions/GuildGetItemsInfo functions/GuildGetHistoryInfo functions/GuildGetOperationHistory functions/GuildRequestOperationHistory events/GuildOperationHistoryReady
local kind = ENUM_GuildHistoryType_Vendor
assert(guild.GetItemsInfo().guildHistorySize == 1 and guild.GetHistoryInfo()[kind].size == 1)
local rows, count = nil, 0
common.RegisterEventHandler(function(p)
    rows, count = guild.GetOperationHistory(p.historyType), count+1
end, "EVENT_GUILD_OPERATION_HISTORY_READY")
guild.RequestOperationHistory(kind, 1, ENUM_GuildItemsHistoryOrder_VENDOR, true)
guild.RequestOperationHistory(kind, 1, ENUM_GuildItemsHistoryOrder_TAB, true)
guild.RequestOperationHistory(kind, 0, ENUM_GuildItemsHistoryOrder_VENDOR, true)
guild.RequestOperationHistory(kind, 2, ENUM_GuildItemsHistoryOrder_VENDOR, true)
guild.RequestOperationHistory(kind, 1.5, ENUM_GuildItemsHistoryOrder_VENDOR, true)
Global("AouiAfterStep", function()
    assert(count == 1 and #rows == 1 and userMods.FromWString(rows[1].vendorName) ~= "")
    assert(type(rows[1].itemId) == "number" and itemLib.GetItemInfo(rows[1].itemId))
end)

-- case guild.talents default functions/GuildGetCommonTalentsInfo functions/GuildGetFieldInfo functions/GuildGetTalentInfo functions/GuildGetTalentsByGroup functions/GuildGetAbilityInfo functions/GuildCanLearnTalent functions/GuildCanDropTalent functions/GuildStoreTalent functions/GuildGetStoredTalentsCount functions/GuildIsStoredTalent functions/GuildClearStoredTalents functions/GuildApplyStoredTalents functions/GuildDropTalent functions/GuildGetDropTalentCost events/GuildTalentsChanged
local info = guild.GetCommonTalentsInfo()
assert(info.fieldsCount == 2 and info.rowsCount == 3 and info.learnTalentCurrency)
assert(guild.GetFieldInfo(0) and guild.GetFieldInfo(9) == nil)
local root = guild.GetTalentInfo(0, 1, 1)
assert(root.isLearned and root.isStart and guild.GetTalentsByGroup("Craft")[0])
local ability = guild.GetAbilityInfo(root.abilityId)
assert(ability.rank == 2 and ability.spells[1])
local changed = false
common.RegisterEventHandler(function() changed = true end, "EVENT_GUILD_TALENTS_CHANGED")
assert(guild.CanLearnTalent(0, 2, 2).result and not guild.CanDropTalent(0, 1, 1))
guild.StoreTalent(0, 2, 2)
guild.StoreTalent(0, 0, 0)
assert(guild.GetStoredTalentsCount() == 1 and guild.IsStoredTalent(0, 2, 2))
guild.ClearStoredTalents()
assert(guild.GetStoredTalentsCount() == 0)
guild.StoreTalent(0, 2, 2)
guild.ApplyStoredTalents()
assert(changed and guild.GetTalentInfo(0, 2, 2).isLearned and guild.CanDropTalent(0, 2, 2))
guild.DropTalent(0, 2, 2)
assert(not guild.GetTalentInfo(0, 2, 2).isLearned and guild.GetDropTalentCost() == 15000)

-- case guild.boss default functions/GuildBossLibGetInfo functions/GuildBossLibIsExist functions/GuildBossLibGetSelfName functions/GuildBossLibGetQuests functions/GuildBossLibGetQuestInfo functions/GuildBossLibGetAbilitiesSlots functions/GuildBossLibGetSelectedSpells functions/GuildBossLibGetSelectedAbilities functions/GuildBossLibGetVariations functions/GuildBossLibSelectAbilities events/GuildBossAbilitiesChanged events/GuildBossSpellsChanged events/GuildBossChanged
local boss = guildBossLib.GetInfo()
assert(guildBossLib.IsExist() and boss.currentState == 1 and boss.states[2].experienceLimit == 150000)
assert(userMods.FromWString(guildBossLib.GetSelfName()) == "Гранит")
local quest = guildBossLib.GetQuests()[1]
assert(quest.count == 1 and guildBossLib.GetQuestInfo(quest.questId))
local spells = guildBossLib.GetAbilitiesSlots()[ENUM_GuildBossAbilitySlot_CommonActive].spells
assert(guildBossLib.GetSelectedSpells()[1] == spells[1])
assert(guildBossLib.GetSelectedAbilities()[1] == guildBossLib.GetVariations()[1].abilities[1])
local a, s, b = 0, 0, 0
common.RegisterEventHandler(function() a = a+1 end, "EVENT_GUILD_BOSS_ABILITIES_CHANGED")
common.RegisterEventHandler(function() s = s+1 end, "EVENT_GUILD_BOSS_SPELLS_CHANGED")
common.RegisterEventHandler(function() b = b+1 end, "EVENT_GUILD_BOSS_CHANGED")
guildBossLib.SelectAbilities({spells[2]})
guildBossLib.SelectAbilities({spells[2]})
assert(guildBossLib.GetSelectedSpells()[1] == spells[2] and guildBossLib.GetSelectedAbilities() == nil)
assert(a == 1 and s == 1 and b == 1)

-- case guild.hall default functions/GuildHallLibIsExist functions/GuildHallLibCanCreate functions/GuildHallLibGetExperience functions/GuildHallLibGetExperienceDaily functions/GuildHallLibGetCurrentStateInfo functions/GuildHallLibGetStatesInfo functions/GuildHallLibGetTeleportSpell functions/GuildHallLibGetQuests functions/GuildHallLibGetQuestInfo
assert(guildHallLib.IsExist() and not guildHallLib.CanCreate().result)
assert(guildHallLib.GetExperience() == 32000 and guildHallLib.GetExperienceDaily() == 1800)
local state = guildHallLib.GetCurrentStateInfo()
assert(state.requiredExp == 25000 and state.prevRequiredExp == 0)
assert(guildHallLib.GetStatesInfo()[3] and guildHallLib.GetTeleportSpell())
local quest = guildHallLib.GetQuests()[1]
assert(quest.count == 2 and guildHallLib.GetQuestInfo(quest.questId))

-- case guild.funds default functions/GuildGetRankInfo functions/GuildGetBankInfo functions/GuildRaiseFunds events/GuildBankOperationResult
local result
common.RegisterEventHandler(function(p) result = p end, "EVENT_GUILD_BANK_OPERATION_RESULT")
local ranks, tabards = {guild.GetRankInfo(1).resource}, {ENUM_TabardType_Common}
local n = guild.GetBankInfo().guildHistorySize
guild.RaiseFunds(10000, userMods.ToWString("Raid"), ranks, tabards)
assert(guild.GetBankInfo().guildHistorySize == n+1)
assert(result.success and result.sysOperationType == "ENUM_GuildBankOperation_RaiseFunds")

-- case social.contacts default functions/SocialIsFriendListLoaded functions/SocialIsIgnoreListLoaded functions/SocialGetFriendList functions/SocialGetIgnoreList functions/SocialGetFriendInfo functions/SocialGetFriend functions/SocialGetIgnoreInfo functions/SocialIsIgnored
assert(social.IsFriendListLoaded() and social.IsIgnoreListLoaded())
local list, ignored = social.GetFriendList(), social.GetIgnoreList()
local best, plain = social.GetFriendInfo(list[0]), social.GetFriendInfo(list[1])
assert(best.isLogged and best.isBestFriend and not best.isSimpleFriend and best.isSpouse)
assert(best.id == list[0] and social.GetFriend(best.name) == best.id)
assert(plain.isSimpleFriend and not plain.isLogged and plain.level == 42)
assert(plain.lastOnlineTimeMs == 7200000 and social.GetFriendInfo(ignored[0]) == nil)
local actor = social.GetIgnoreInfo(ignored[0])
assert(actor.id == ignored[0] and userMods.FromWString(actor.name) == "Спамер")
assert(social.IsIgnored(actor.name) and not social.IsIgnored(best.name))

-- case social.friend default functions/SocialCanSocialize functions/SocialAddFriend functions/SocialGetFriendInfo functions/SocialGetFriend functions/SocialRemoveFriend events/AvatarFriendAdded events/AvatarFriendRemoved events/AvatarFriendListChanged
local mate = group.GetMembers()[2].id
local name = object.GetName(mate)
local added, removed, changes = nil, nil, 0
common.RegisterEventHandler(function(p) added = p end, "EVENT_AVATAR_FRIEND_ADDED")
common.RegisterEventHandler(function(p) removed = p end, "EVENT_AVATAR_FRIEND_REMOVED")
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_AVATAR_FRIEND_LIST_CHANGED")
assert(not social.CanSocialize(avatar.GetId()) and social.CanSocialize(mate))
social.AddFriend(name, userMods.ToWString("Ally"))
local info = social.GetFriendInfo(social.GetFriend(name))
assert(userMods.FromWString(added.name) == userMods.FromWString(name))
assert(userMods.FromWString(info.description) == "Ally" and not social.CanSocialize(mate))
social.RemoveFriend(name)
assert(userMods.FromWString(removed.name) == userMods.FromWString(name))
assert(social.GetFriend(name) == nil and changes == 2)

-- case social.ignore default functions/SocialAddIgnore functions/SocialGetIgnoreList functions/SocialIsIgnored functions/SocialGetIgnoreInfo functions/SocialRemoveIgnore events/AvatarIgnoreAdded events/AvatarIgnoreRemoved events/AvatarIgnoreListChanged
local mate = group.GetMembers()[2].id
local name = object.GetName(mate)
local added, removed, changes = nil, nil, 0
common.RegisterEventHandler(function(p) added = p end, "EVENT_AVATAR_IGNORE_ADDED")
common.RegisterEventHandler(function(p) removed = p end, "EVENT_AVATAR_IGNORE_REMOVED")
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_AVATAR_IGNORE_LIST_CHANGED")
social.AddIgnore(name, userMods.ToWString("Spam"))
assert(added.id == social.GetIgnoreList()[1] and social.IsIgnored(mate) and social.IsIgnored(name))
assert(userMods.FromWString(social.GetIgnoreInfo(added.id).description) == "Spam")
social.RemoveIgnore(name)
assert(userMods.FromWString(removed.name) == userMods.FromWString(name))
assert(not social.IsIgnored(mate) and changes == 2)

-- case social.travel default functions/SocialGetFriendshipInfo functions/SocialGetFriendList functions/SocialGetRevivalRollInfo functions/SocialGetTeleportSpell functions/SocialTeleportToBestFriend functions/SocialCanTeleport functions/SocialCanReturn functions/SocialReturnFromBestFriend functions/SocialEndFriendship events/BestFriendTeleportStateChanged events/BestFriendReturnStateChanged
local limits, list = social.GetFriendshipInfo(), social.GetFriendList()
assert(limits.bestFriendsLimit == 3 and limits.maxMountGrade == 3)
assert(social.GetRevivalRollInfo().maxActiveRolls == 2 and apitype(social.GetTeleportSpell()) == "SpellId")
local visits, returns = 0, 0
common.RegisterEventHandler(function() visits = visits+1 end, "EVENT_BEST_FRIEND_TELEPORT_STATE_CHANGED")
common.RegisterEventHandler(function() returns = returns+1 end, "EVENT_BEST_FRIEND_RETURN_STATE_CHANGED")
social.TeleportToBestFriend(list[1])
assert(visits == 0 and social.CanTeleport() and not social.CanReturn())
social.TeleportToBestFriend(list[0])
assert(not social.CanTeleport() and social.CanReturn())
social.ReturnFromBestFriend()
assert(social.CanTeleport() and not social.CanReturn() and visits == 2 and returns == 2)
social.EndFriendship(list[0])
assert(not social.CanTeleport() and visits == 3 and returns == 2)

-- case social.mounts default functions/SocialGetFriendList functions/SocialLendMount functions/SocialGetBackMount functions/SocialGiveBackMount events/StableMountChanged
local friends, mounts = social.GetFriendList(), mount.GetMounts()
local mine, borrowed = mounts[1]
for _, id in pairs(mounts) do
    if userMods.FromWString(mount.GetInfo(id).name) == "Одолженный бегун" then borrowed = id end
end
local changes = {}
common.RegisterEventHandler(function(p) table.insert(changes, p.id) end, "EVENT_STABLE_MOUNT_CHANGED")
social.LendMount(friends[1], mine)
social.LendMount(friends[0], mine)
social.GetBackMount(borrowed)
social.GiveBackMount(mine)
social.GetBackMount(mine)
social.GiveBackMount(borrowed)
assert(#changes == 3 and changes[1] == mine and changes[2] == mine and changes[3] == borrowed)

-- case guild.storage default functions/GuildHasStorage functions/GuildGetStorageTabsInfo functions/GuildGetAbilities functions/GuildGetSpells functions/GuildGetTitles functions/GuildGetLifestyle
assert(not guild.HasStorage() and next(guild.GetStorageTabsInfo()) == nil)
assert(next(guild.GetAbilities()) == nil and next(guild.GetSpells()) == nil)
assert(next(guild.GetTitles()) == nil and next(guild.GetLifestyle()) == nil)
