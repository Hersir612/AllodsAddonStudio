-- case queue.subscriptions default functions/MatchMakingIsEventListValid functions/MatchMakingCanUseMatchMaking functions/MatchMakingGetEvents functions/MatchMakingListenEvents functions/MatchMakingIsEventIdExist events/MatchMakingEventsChanged
local changes = {}
common.RegisterEventHandler(function()
    table.insert(changes, matchMaking.IsEventListValid())
end, "EVENT_MATCH_MAKING_EVENTS_CHANGED")
assert(matchMaking.CanUseMatchMaking() and not matchMaking.IsEventListValid() and matchMaking.GetEvents() == nil)
matchMaking.ListenEvents(true)
matchMaking.ListenEvents(true)
local events = matchMaking.GetEvents()
assert(#events == 3 and events[0] == nil)
assert(matchMaking.IsEventIdExist(events[3]) and not matchMaking.IsEventIdExist(avatar.GetId()))
matchMaking.ListenEvents(false)
assert(matchMaking.GetEvents() == nil and #changes == 2 and changes[1] and changes[2] == false)

-- case queue.raid default enums/LFGEventDifficulty types/InstancedEventResourceId functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingGetEventInfo functions/MatchMakingIsPvE functions/MatchMakingIsRaid functions/MatchMakingIsFreePass
matchMaking.ListenEvents(true)
local events = matchMaking.GetEvents()
local id = events[1]
local info = matchMaking.GetEventInfo(id)
assert(info.id == id and info.eventType == "lfgRaid" and type(info.eventTypeInfo) == "table")
assert(info.capacity == 24 and info.minAvatarsCount == 10 and type(info.isLowPriority) == "boolean")
assert(apitype(info.resourceId) == "InstancedEventResourceId" and info.duration == 7200000)
assert(info.startTimes[0].weekly.day == 2 and info.startTimes[0].weekly.hour == 20)
assert(info.difficultyMode == ENUM_LFGEventDifficulty_Hard and info.sysDifficultyMode == "ENUM_LFGEventDifficulty_Hard")
assert(matchMaking.GetEventInfo(events[2]).difficultyMode == ENUM_LFGEventDifficulty_Normal)
assert(type(ENUM_LFGEventDifficulty_Easy) == "number" and ENUM_LFGEventDifficulty_Easy ~= info.difficultyMode)
assert(matchMaking.IsPvE(id) and matchMaking.IsRaid(id) and not matchMaking.IsFreePass(id))
local arena = matchMaking.GetEventInfo(events[3])
assert(arena.eventType == "ratingPvP" and arena.eventTypeInfo.ratingType == ENUM_RatingArenaType_3x3)
assert(arena.eventTypeInfo.isRatingShuffle == false and not matchMaking.IsFreePass(events[2]))

-- case queue.rewards default functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingGetEventInfo functions/MatchMakingGetJoinRequirements functions/MatchMakingGetEventReward
matchMaking.ListenEvents(true)
local id = matchMaking.GetEvents()[1]
local ref = matchMaking.GetEventInfo(id).resourceId
local req = matchMaking.GetJoinRequirements(ref).requirements
assert(req[0].success and not req[1].success and req[1].sysCause == "ENUM_ActionFailCause_Cooldown")
local reward = matchMaking.GetEventReward(id)
assert(reward.money == 40000 and reward.loyalty == 10 and reward.experience == 120000)
assert(reward.currencies[0].value == 250 and apitype(reward.currencies[0].currencyId) == "CurrencyId")
assert(reward.reputations[0].value == 500 and apitype(reward.unlocks[1]) == "UnlockId")
assert(reward.mandatoryItemsCount == 3 and itemLib.GetItemInfo(reward.mandatoryItems[0]).sysName == "Item_RaidToken")

-- case queue.estimates default functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingGetEventJoinTimeEstimate functions/MatchMakingGetAutoDepartTime functions/MatchMakingGetEventInfo functions/MatchMakingCanJoinInstancedEvent
matchMaking.ListenEvents(true)
local events = matchMaking.GetEvents()
assert(matchMaking.GetEventJoinTimeEstimate(events[1]).time == 12)
assert(matchMaking.GetAutoDepartTime(events[2]) == nil)
local ref = matchMaking.GetEventInfo(events[1]).resourceId
assert(matchMaking.GetAutoDepartTime(ref).overallMs == 1787403600000)
assert(matchMaking.CanJoinInstancedEvent(nil) and matchMaking.CanJoinInstancedEvent(ref))
assert(not matchMaking.CanJoinInstancedEvent(events[2]) and not matchMaking.CanJoinInstancedEvent(events[3]))

-- case queue.leave default functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingIsAvatarJoinedAnyEvent functions/MatchMakingGetEventInfo functions/MatchMakingIsAvatarJoinedAnySpecificEvent functions/MatchMakingLeaveInstancedEventQueue events/MatchMakingEventQueueRemoved
matchMaking.ListenEvents(true)
local id = matchMaking.GetEvents()[2]
local removed
common.RegisterEventHandler(function(p) removed = p.eventId end, "EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED")
assert(matchMaking.IsAvatarJoinedAnyEvent() and matchMaking.GetEventInfo(id).isAvatarJoined)
assert(matchMaking.IsAvatarJoinedAnySpecificEvent(false) and not matchMaking.IsAvatarJoinedAnySpecificEvent(true))
matchMaking.LeaveInstancedEventQueue(id)
assert(removed == id and not matchMaking.IsAvatarJoinedAnyEvent())
assert(not pcall(matchMaking.LeaveInstancedEventQueue, id))

-- case queue.leave_resource default functions/MatchMakingListenEvents functions/MatchMakingGetEvents functions/MatchMakingGetEventInfo functions/MatchMakingLeaveInstancedEventQueueById
matchMaking.ListenEvents(true)
local id = matchMaking.GetEvents()[2]
local ref = matchMaking.GetEventInfo(id).resourceId
assert(matchMaking.GetEventInfo(id).isAvatarJoined)
matchMaking.LeaveInstancedEventQueueById(ref)
assert(not matchMaking.GetEventInfo(id).isAvatarJoined)

-- case queue.rating default functions/MatchMakingIsRatingPvPScoreAvailable functions/MatchMakingGetRatingPvPScoreByUnitId functions/MatchMakingGetRatingURL
local ladder = ENUM_RatingArenaType_3x3
assert(matchMaking.IsRatingPvPScoreAvailable())
local score = matchMaking.GetRatingPvPScoreByUnitId(ladder, avatar.GetId())
assert(score.currentSeason.wins == 27 and score.currentSeason.over_game == 42)
assert(score.currentSeason.score == 1840 and score.lastSeason.score == 1520)
assert(matchMaking.GetRatingPvPScoreByUnitId(ladder, avatar.GetTarget()) == nil)
assert(userMods.FromWString(matchMaking.GetRatingURL(ladder)) == "https://ratings.example/arena")

-- case queue.battle yar functions/MatchMakingGetCurrentBattleInfo functions/MatchMakingIsEventProgressExist functions/MatchMakingCanJoinInstancedEvent functions/MatchMakingGetEventProgressInfo functions/MatchMakingGetEventScore
local info = matchMaking.GetCurrentBattleInfo()
assert(info.duration == 60000 and info.winCounter == 1500 and info.isRatingShuffle == false)
assert(info.achievements[0].sysName == "kills" and info.achievements[4].finalWeight == 5)
assert(matchMaking.IsEventProgressExist() and not matchMaking.CanJoinInstancedEvent())
local progress = matchMaking.GetEventProgressInfo()
assert(progress.round == 0 and not progress.completed and progress.members[0].id == avatar.GetId())
assert(progress.members[0].present and not progress.members[19].present)
local team = matchMaking.GetEventScore()[0]
assert(team.teamMarkId == progress.members[0].battlegroundMarkId)
assert(team.teamAchievements[0].amount == 0 and team.teamAchievements[0].sysName == "points")

-- case queue.away yar functions/MatchMakingGetEventProgressInfo functions/MatchMakingCanAwayBattleEvent functions/MatchMakingCanReturnToBattle functions/MatchMakingAwayBattleEvent functions/MatchMakingReturnToBattle events/MatchMakingCurrentBattleChanged
local updates = {}
common.RegisterEventHandler(function()
    table.insert(updates, matchMaking.GetEventProgressInfo().members[0].present)
end, "EVENT_MATCH_MAKING_CURRENT_BATTLE_CHANGED")
assert(matchMaking.CanAwayBattleEvent() and not matchMaking.CanReturnToBattle())
matchMaking.AwayBattleEvent()
assert(not matchMaking.CanAwayBattleEvent() and matchMaking.CanReturnToBattle())
matchMaking.ReturnToBattle()
assert(matchMaking.CanAwayBattleEvent() and not matchMaking.CanReturnToBattle())
assert(#updates == 2 and updates[1] == false and updates[2] == true)

-- case queue.destinations default functions/LfgLibEnableReplicateDestinations functions/LfgLibIsAvailable functions/LfgLibGetDestinations functions/LfgLibIsFreePass functions/LfgLibIsDestinationAvailable functions/LfgLibIsDepartAvailable functions/LfgLibGetDestinationRequirements functions/LfgLibGetDepartRequirements events/LfgDestinationsListChanged
local updates = 0
common.RegisterEventHandler(function() updates = updates+1 end, "EVENT_LFG_DESTINATIONS_LIST_CHANGED")
lfgLib.EnableReplicateDestinations(true)
lfgLib.EnableReplicateDestinations(true)
assert(updates == 1 and lfgLib.IsAvailable())
local d = lfgLib.GetDestinations()
assert(#d == 2 and not lfgLib.IsFreePass(d[1]))
assert(lfgLib.IsDestinationAvailable(d[2]) and not lfgLib.IsDepartAvailable(d[2]))
assert(next(lfgLib.GetDestinationRequirements(d[2]).requirements) == nil)
local condition = lfgLib.GetDepartRequirements(d[2]).requirements[0]
assert(not condition.success and condition.sysCause == "ENUM_ActionFailCause_NotInGroup")

-- case queue.visits default functions/LfgLibGetDestinations functions/LfgLibGetDestinationVisits functions/LfgLibGetDestinationTimers functions/LfgLibGetDestinationReward
local target = lfgLib.GetDestinations()[1]
local visits = lfgLib.GetDestinationVisits(target)
assert(visits.todayVisits == 1 and visits.maxVisitsPerDay == 3 and visits.weeklyVisits == nil)
local timers = lfgLib.GetDestinationTimers(target)
assert(timers.groupQueueTime == 300000 and timers.timeForDepart == 120000 and timers.groupStabilizationTime == 60000)
local reward = lfgLib.GetDestinationReward(target)
assert(reward.money == 5000 and reward.experience == 15000 and next(reward.mandatoryItems) == nil)

-- case queue.search default functions/LfgLibGetRoles functions/LfgLibIsRoleAvailable functions/LfgLibGetDestinations functions/LfgLibGetCurrentDestination functions/LfgLibJoin functions/MatchMakingGetMembersRoles functions/LfgLibLeave events/LfgJoin events/LfgDestinationChanged events/LfgLeave events/MatchMakingMembersRolesChanged
local roles = lfgLib.GetRoles()
assert(roles[1] == ENUM_LFGRole_Tank and lfgLib.IsRoleAvailable(roles[1]).success)
local d, join, changed, left, assignments = lfgLib.GetDestinations()[1], nil, nil, 0, 0
common.RegisterEventHandler(function(p) join = p end, "EVENT_LFG_JOIN")
common.RegisterEventHandler(function(p) changed = p.destination end, "EVENT_LFG_DESTINATION_CHANGED")
common.RegisterEventHandler(function() left = left+1 end, "EVENT_LFG_LEAVE")
common.RegisterEventHandler(function() assignments = assignments+1 end, "EVENT_MATCH_MAKING_MEMBERS_ROLES_CHANGED")
assert(not lfgLib.GetCurrentDestination())
lfgLib.Join(d, {roles[1], roles[1]})
assert(join.destination == d and #join.roles == 1 and join.roles[1] == roles[1])
assert(changed == d and lfgLib.GetCurrentDestination() == d)
local members = matchMaking.GetMembersRoles()
assert(#members == 1 and members[1].id == avatar.GetId() and members[1].role == roles[1])
lfgLib.Leave()
assert(not lfgLib.GetCurrentDestination() and left == 1 and assignments == 2)

-- case queue.depart default enums/LfgActionFail functions/LfgLibGetDestinations functions/LfgLibJoin functions/LfgLibDepart functions/LfgLibGetCurrentDestination events/LfgActionFail
local d, errors = lfgLib.GetDestinations(), {}
common.RegisterEventHandler(function(p) table.insert(errors, p.cause) end, "EVENT_LFG_ACTION_FAIL")
lfgLib.Join(d[2], {})
lfgLib.Join(d[2], {ENUM_LFGRole_Any})
lfgLib.Depart(d[2])
assert(errors[1] == ENUM_LfgActionFail_InvalidRole and errors[2] == ENUM_LfgActionFail_InvalidDestination)
assert(type(ENUM_LfgActionFail_LeaderRequire) == "number" and ENUM_LfgActionFail_LeaderRequire ~= errors[2])
assert(lfgLib.GetCurrentDestination() == d[2])
lfgLib.Depart(d[1])
assert(#errors == 2 and not lfgLib.GetCurrentDestination())
