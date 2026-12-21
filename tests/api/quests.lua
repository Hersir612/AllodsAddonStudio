-- case quests.book default functions/AvatarGetQuestBook functions/AvatarGetQuestsLimit functions/AvatarGetQuestInfo functions/AvatarGetQuestProgress functions/AvatarIsQuestFinished functions/AvatarGetQuestObjectiveInfo types/QuestId
local book = avatar.GetQuestBook()
local held, limit = avatar.GetQuestsLimit()
assert(book[0] == nil and #book == 4 and held == #book and limit >= held)
local id = book[1]
assert(apitype(id) == "QuestId" and avatar.GetQuestBook()[1] == id)
local info, state = avatar.GetQuestInfo(id), avatar.GetQuestProgress(id)
assert(info.id == id and info.sysName == "Quest_WolvesOfTheGlade" and apitype(info.name) == "ValuedText")
assert(info.requiredLevel == 40 and info.level == 42)
assert(state.id == id and state.state == QUEST_IN_PROGRESS and state.timerDurationMs == nil)
assert(avatar.GetQuestProgress(book[2]).state == QUEST_READY_TO_RETURN and not avatar.IsQuestFinished(book[2]))
local objective = avatar.GetQuestObjectiveInfo(state.objectives[0])
assert(objective.questId == id and objective.id == state.objectives[0] and objective.type == QUEST_COUNT_KILL)
assert(objective.progress == 7 and objective.required == 12 and apitype(objective.name) == "WString")
local hidden = avatar.GetQuestObjectiveInfo(state.objectives[2])
assert(hidden.isInternal and not hidden.showCounterValue)

-- case quests.tracking default functions/AvatarGetCurrentQuest functions/AvatarSetCurrentQuest functions/AvatarDiscardQuest functions/AvatarGetQuestProgress events/CurrentQuestChanged events/QuestBookChanged
local book, changes, tracking = avatar.GetQuestBook(), 0, 0
local old = avatar.GetQuestProgress(book[1]).objectives[0]
common.RegisterEventHandler(function(p)
    assert(p.questId == avatar.GetCurrentQuest())
    tracking = tracking+1
end,"EVENT_CURRENT_QUEST_CHANGED")
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_QUEST_BOOK_CHANGED")
avatar.SetCurrentQuest(book[1])
avatar.SetCurrentQuest(book[1])
assert(tracking == 1 and avatar.GetCurrentQuest() == book[1])
avatar.DiscardQuest(book[1])
assert(changes == 1 and tracking == 2 and avatar.GetCurrentQuest() == nil)
local after = avatar.GetQuestBook()
assert(#after == #book-1 and after[1] == book[2] and avatar.GetQuestsLimit() == #after)
assert(avatar.GetQuestProgress(book[1]) == nil and avatar.GetQuestObjectiveInfo(old) == nil)
assert(avatar.GetQuestInfo(book[1]).id == book[1])
avatar.DiscardQuest(book[1])
avatar.DiscardQuest(book[3])
assert(changes == 1 and #avatar.GetQuestBook() == #after)

-- case quests.turnin default functions/AvatarGetAvailableQuests functions/AvatarGetReturnableQuests functions/AvatarGetQuestHistory functions/AvatarAcceptQuest functions/AvatarReturnQuest events/QuestBookChanged
local initial = avatar.GetQuestsLimit()
local offered, ready = avatar.GetAvailableQuests()[1], avatar.GetReturnableQuests()[1]
local history, changes = #avatar.GetQuestHistory(),0
common.RegisterEventHandler(function() changes = changes+1 end,"EVENT_QUEST_BOOK_CHANGED")
avatar.AcceptQuest(offered)
assert(avatar.GetQuestsLimit() == initial and changes == 0)
for _,id in ipairs(avatar.GetUnitList()) do
    if object.GetName(id) == userMods.ToWString("Торговец Ждан") then avatar.StartInteract(id) end
end
avatar.RequestInteractions()
avatar.AcceptQuest(offered)
assert(avatar.GetQuestsLimit() == initial+1 and changes == 1 and not next(avatar.GetAvailableQuests()))
assert(avatar.GetQuestProgress(offered).state == QUEST_IN_PROGRESS)
avatar.SetCurrentQuest(ready)
avatar.ReturnQuest(ready,nil)
assert(avatar.GetQuestsLimit() == initial and changes == 2 and not avatar.GetCurrentQuest())
assert(#avatar.GetQuestHistory() == history+1 and not next(avatar.GetReturnableQuests()))
