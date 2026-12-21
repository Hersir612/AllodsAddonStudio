-- case av.quests default functions/AvatarGetQuestImage functions/AvatarIsQuestAutoNavigationAllowed functions/AvatarGetQuestReward
local first, second = unpack(avatar.GetQuestBook())
assert(apitype(avatar.GetQuestImage(first)) == "TextureId" and avatar.GetQuestImage(second) == nil)
assert(avatar.IsQuestAutoNavigationAllowed(first) and not avatar.IsQuestAutoNavigationAllowed(second))
local reward = avatar.GetQuestReward(first)
assert(reward.money == 12500 and reward.experience == 84000 and reward.loyalty == 2 and reward.authority == 15)
assert(reward.mandatoryItemsCount == 0 and next(reward.mandatoryItems) == nil)
for _,field in ipairs({"alternativeItems","reputations","currencies","unlocks"}) do assert(next(reward[field]) == nil) end

-- case av.itemquests default functions/AvatarGetAvailableItemQuests functions/AvatarRequestQuestsForItem events/ItemQuestsReceived
local potion = avatar.GetInventoryItemId(0)
local quests = avatar.GetAvailableItemQuests(potion)
assert(quests[0] == nil and #quests == 1 and apitype(quests[1]) == 'QuestId')
assert(avatar.GetQuestInfo(quests[1]).sysName == 'Quest_FromScroll')
local reply
common.RegisterEventHandler(function(p) reply=p end,'EVENT_ITEM_QUESTS_RECEIVED')
avatar.RequestQuestsForItem(potion)
assert(reply.slot == 0 and reply.itemId == potion)

-- case av.accept default functions/AvatarAcceptShareQuest events/QuestShareInvitationResult types/QuestShareResult
local invite = avatar.GetQuestShareInvitations()[1]
local p, n = nil, #avatar.GetQuestBook()
common.RegisterEventHandler(function(result) p=result end,'EVENT_QUEST_SHARE_INVITATION_RESULT')
avatar.AcceptShareQuest(invite.shareId)
assert(#avatar.GetQuestBook() == n+1 and not next(avatar.GetQuestShareInvitations()))
assert(avatar.GetQuestProgress(invite.questId).state == QUEST_IN_PROGRESS)
assert(p.result == QuestShareResult_Success and p.sharerName == invite.sharerName)
assert(object.GetName(p.sharerId) == p.sharerName and userMods.FromWString(p.questName) == 'Ещё не выдан')

-- case av.decline default functions/AvatarDeclineShareQuest
local n, result = #avatar.GetQuestBook(),nil
local invite = avatar.GetQuestShareInvitations()[1]
common.RegisterEventHandler(function(p) result=p.result end,'EVENT_QUEST_SHARE_INVITATION_RESULT')
avatar.DeclineShareQuest(invite.shareId)
assert(not next(avatar.GetQuestShareInvitations()) and #avatar.GetQuestBook() == n)
assert(result == QuestShareResult_Decline)
avatar.AcceptShareQuest(invite.shareId)
assert(#avatar.GetQuestBook() == n)

-- case av.secrets default functions/AvatarGetSecretInfo functions/AvatarGetSecretComponents functions/AvatarFindCurrentSecretComponentQuest functions/AvatarFindNextSecretComponentQuest functions/AvatarFindNextQuest events/QuestFindNextResult
local a, n = avatar,0
local secret = a.GetSecrets()[1]
local info, parts = a.GetSecretInfo(secret), a.GetSecretComponents(secret)
assert(info.id == secret and apitype(info.image) == 'TextureId' and info.questId == a.GetQuestBook()[1])
assert(info.level == 40 and not info.finished and not info.closed and #parts == 3)
assert(parts[1].index == 0 and parts[1].closed and apitype(parts[1].text) == 'WString')
assert(parts[2].opened and not parts[2].closed and parts[2].text == nil and not parts[3].opened)
assert(a.FindCurrentSecretComponentQuest(info.questId,0) == a.GetQuestBook()[4])
assert(a.FindCurrentSecretComponentQuest(info.questId,2) == nil)
common.RegisterEventHandler(function(p) assert(p.questId == nil) n=n+1 end,'EVENT_QUEST_FIND_NEXT_RESULT')
assert(a.FindNextQuest(QUEST_FIND_NEXT_QUEST_MODE_ZONE) and n == 1)
a.FindNextSecretComponentQuest(info.questId,1)
assert(n == 2)
