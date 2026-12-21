-- case questEvents.talk default events/QuestReceived events/QuestCompleted events/QuestAcceptError
local offer = avatar.GetAvailableQuests()[1]
local ready = avatar.GetReturnableQuests()[1]
local received, completed, errors = {}, {}, {}
common.RegisterEventHandler(function(p)
    assert(apitype(p.questId) == "QuestId" and avatar.GetQuestProgress(p.questId).state == QUEST_IN_PROGRESS)
    table.insert(received, p.questId)
end, "EVENT_QUEST_RECEIVED")
common.RegisterEventHandler(function(p)
    assert(apitype(p.questId) == "QuestId" and avatar.IsQuestFinished(p.questId))
    table.insert(completed, p.questId)
end, "EVENT_QUEST_COMPLETED")
common.RegisterEventHandler(function(p) table.insert(errors, p.result) end, "EVENT_QUEST_ACCEPT_ERROR")
avatar.AcceptQuest(offer)
avatar.ReturnQuest(ready, nil)
assert(#received == 0 and #completed == 0)
for _,id in ipairs(avatar.GetUnitList()) do
    if object.GetName(id) == userMods.ToWString("Торговец Ждан") then avatar.StartInteract(id) end
end
avatar.RequestInteractions()
avatar.AcceptQuest(offer)
avatar.AcceptQuest(offer)
assert(#received == 1 and received[1] == offer)
assert(#errors == 1 and type(errors[1]) == "number" and errors[1] == ACCEPT_ERROR_QUEST_IS_STARTED)
avatar.ReturnQuest(ready, nil)
avatar.ReturnQuest(ready, nil)
assert(#completed == 1 and completed[1] == ready)
avatar.AcceptQuest(ready)
assert(#errors == 2 and errors[2] == ACCEPT_ERROR_QUEST_IS_FINISHED and #received == 1)

-- case questEvents.share default events/QuestReceived
local invite, received = avatar.GetQuestShareInvitations()[1], {}
common.RegisterEventHandler(function(p) table.insert(received, p.questId) end, "EVENT_QUEST_RECEIVED")
avatar.AcceptShareQuest(invite.shareId)
avatar.AcceptShareQuest(invite.shareId)
assert(#received == 1 and received[1] == invite.questId)

-- case questEvents.discard default events/QuestDiscarded
local book, removed = avatar.GetQuestBook(), {}
local quest = book[1]
local name = avatar.GetQuestInfo(quest).name:ToWString()
common.RegisterEventHandler(function(p)
    assert(apitype(p.name) == "WString" and avatar.GetQuestProgress(quest) == nil)
    table.insert(removed, p.name)
end, "EVENT_QUEST_DISCARDED")
avatar.DiscardQuest(quest)
avatar.DiscardQuest(quest)
avatar.DiscardQuest(book[3])
assert(#removed == 1 and removed[1] == name)
