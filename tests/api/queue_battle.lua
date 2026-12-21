-- case battle.points default functions/BattlegroundGetCheckpoints functions/BattlegroundIsCheckpoint functions/BattlegroundGetCheckpointInfo functions/BattlegroundGetCheckpointTeam functions/BattlegroundGetLinkedCheckpoint functions/BattlegroundGetHeroesArenaQuitSpell functions/BattlegroundGetHeroesArenaStartStageSpell
local points = battleground.GetCheckpoints()
assert(battleground.IsCheckpoint(points[0]) and not battleground.IsCheckpoint(avatar.GetId()))
local mill = battleground.GetCheckpointInfo(points[0])
assert(mill.state == "ENUM_RecapturablePlayerSpawnPlaceState_Captured" and apitype(mill.textureId) == "TextureId")
assert(mill.radius == 12.5 and mill.ownerMarkId == battleground.GetCheckpointTeam(points[0]))
local linked = battleground.GetLinkedCheckpoint(points[0])
assert(linked and battleground.GetCheckpointTeam(linked) == nil)
local second = battleground.GetCheckpointInfo(points[1])
assert(second.capturedTime == 9000 and second.captureDuration == 30000 and second.attackersCount == 3)
assert(apitype(battleground.GetHeroesArenaQuitSpell()) == "SpellId")
assert(apitype(battleground.GetHeroesArenaStartStageSpell()) == "SpellId")

-- case battle.sides yar functions/BattlegroundGetAvatarMark functions/BattlegroundGetPlayerMark
local mark = battleground.GetAvatarMark()
assert(apitype(mark) == "BattlegroundMarkId" and battleground.GetPlayerMark(avatar.GetId()) == mark)
local target = battleground.GetPlayerMark(avatar.GetTarget())
assert(target and target ~= mark)

-- case battle.objectives default functions/DominationLibGetObjectives functions/DominationLibGetObjectiveInfo
local id = dominationLib.GetObjectives()[0]
local obj = dominationLib.GetObjectiveInfo(id)
assert(obj.id == id and obj.state == ENUM_DominationAreaState_UnderAssault)
assert(obj.owner == ENUM_DominationFightTeam_First and obj.actualOwner == ENUM_DominationFightTeam_Null)
assert(obj.firstTeam[0] and obj.firstTeam[1] and next(obj.secondTeam) == nil)
assert(obj.progress == 40 and obj.progressToCapture == 100 and not obj.disabled)

-- case battle.dungeon default enums/EventGoalState enums/EventGoalType functions/ProceduralDungeonLibIsExist functions/ProceduralDungeonLibGetScenarios functions/ProceduralDungeonLibGetScenarioInfo functions/ProceduralDungeonLibGetGoals functions/ProceduralDungeonLibGetGoalInfo functions/ProceduralDungeonLibGetPoints functions/ProceduralDungeonLibGetRunScenarioSpell functions/ProceduralDungeonLibGetStopScenarioSpell functions/ProceduralDungeonLibGetEscapeSpell
assert(proceduralDungeonLib.IsExist())
local id = proceduralDungeonLib.GetScenarios()[1]
local scenario = proceduralDungeonLib.GetScenarioInfo(id)
local goals = proceduralDungeonLib.GetGoals()
assert(scenario.scenarioId == id and scenario.state == ENUM_EventGoalState_Active)
assert(scenario.goals[1] == goals[1] and scenario.goals[2] == goals[2])
local hunt = proceduralDungeonLib.GetGoalInfo(goals[1])
assert(hunt.type == ENUM_EventGoalType_KillMobs and hunt.count == 4 and hunt.total == 12)
assert(hunt.scenarioId == id and hunt.hasTimer and hunt.duration == 600000 and hunt.startTime.y == 2026)
local escort = proceduralDungeonLib.GetGoalInfo(goals[2])
assert(escort.type == ENUM_EventGoalType_DefenceMobs and escort.isEscort and escort.count == nil)
assert(proceduralDungeonLib.GetPoints(goals[1])[1].posX == 1100 and #proceduralDungeonLib.GetPoints() == 2)
for _, values in ipairs({
    {ENUM_EventGoalState_Active, ENUM_EventGoalState_Success, ENUM_EventGoalState_Failed},
    {ENUM_EventGoalType_KillMobs, ENUM_EventGoalType_DefenceMobs, ENUM_EventGoalType_Survive, ENUM_EventGoalType_ElementProgress}
}) do
    local seen = {}
    for _, value in pairs(values) do
        assert(type(value) == "number" and not seen[value])
        seen[value] = true
    end
end
assert(apitype(proceduralDungeonLib.GetRunScenarioSpell()) == "SpellId")
assert(apitype(proceduralDungeonLib.GetStopScenarioSpell()) == "SpellId")
assert(apitype(proceduralDungeonLib.GetEscapeSpell()) == "SpellId")

-- case battle.choice default functions/DungeonChoiceGetDungeonReward functions/DungeonChoiceIsActive functions/DungeonChoiceChooseDungeon
local rewards = dungeonChoice.GetDungeonReward(0)
assert(dungeonChoice.IsActive() and rewards[1].index == 1 and rewards[1].count == 50)
dungeonChoice.ChooseDungeon(0, 1)
assert(not dungeonChoice.IsActive())

-- case dominion.ladder default functions/MWarGetLadderInfo functions/MWarGetGuildHistory functions/MWarReplicateLadder functions/MWarGetGuildInfo functions/MWarGetQueueInfo events/MWarLadderChanged
local changes = 0
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_MWAR_LADDER_CHANGED")
assert(mwar.GetLadderInfo() == nil and mwar.GetGuildHistory() == nil)
mwar.ReplicateLadder(true)
local ladder = mwar.GetLadderInfo()
local guild = mwar.GetGuildInfo(ladder.guilds[1])
assert(guild.guildId == ladder.guilds[1] and guild.rating == 2100)
local fight = mwar.GetGuildHistory().combats[0]
assert(fight.winnerId == guild.guildId and fight.winnerScore == 1500 and fight.loserScore == 1200)
local queue = mwar.GetQueueInfo()
assert(queue.isRaid and queue.targetGuildId == guild.guildId and apitype(queue.event) == "InstancedEventResourceId")
mwar.ReplicateLadder(false)
assert(changes == 2 and mwar.GetLadderInfo() == nil)

-- case dominion.timing default types/TimeEntry functions/MWarGetCommonInfo functions/MWarGetCommonMatchMakingInfo functions/MWarGetEventStartTimeEntries functions/MWarGetRatingProgressInfo
local config = mwar.GetCommonInfo()
assert(config.serviceResourceExchangeCost == 1500 and apitype(config.serviceResource) == "CurrencyId")
local events = mwar.GetCommonMatchMakingInfo()
local raid, group = mwar.GetEventStartTimeEntries(events.raidEventResource), mwar.GetEventStartTimeEntries(events.groupEventResource)
assert(raid[0].weekly.type == "weekly" and raid[0].weekly.day == 3 and raid[0].weekly.hour == 20)
assert(group[0].hourly.type == "hourly" and group[0].hourly.minute == 0 and not group[0].daily)
assert(mwar.GetRatingProgressInfo() == nil)

-- case dominion.progress queue functions/MWarGetRatingProgressInfo functions/MWarGetGuildInfo
local sides = mwar.GetRatingProgressInfo()
assert(apitype(sides[0].key) == "BattlegroundMarkId" and sides[0].key ~= sides[1].key)
assert(sides[0].value.isRaid and sides[0].value.leaderRating == 1100)
assert(mwar.GetGuildInfo(sides[1].value.guildId).rating == 1200)

-- case dominion.bid default functions/MWarStake functions/MWarGetLadderInfo events/MWarLadderChanged
mwar.ReplicateLadder(true)
local ladder = mwar.GetLadderInfo()
local before = ladder.auction.targetsToStakes[0].value
local bids = 0
common.RegisterEventHandler(function() bids = bids+1 end, "EVENT_MWAR_LADDER_CHANGED")
mwar.Stake(ladder.guilds[0])
assert(bids == 0)
mwar.Stake(ladder.guilds[1])
local after = mwar.GetLadderInfo().auction.targetsToStakes[0].value
assert(bids == 1 and after.stakeOwner == ladder.guilds[0] and after.targetGuild == ladder.guilds[1])
assert(after.stakeValue > before.stakeValue)

-- case dominion.raid queue functions/MWarJoinRequestRaid functions/MWarGetQueueInfo events/MWarQueueChanched
mwar.ReplicateLadder(true)
local guilds = mwar.GetLadderInfo().guilds
local joined = {}
common.RegisterEventHandler(function() table.insert(joined, mwar.GetQueueInfo()) end, "EVENT_MWAR_QUEUE_CHANGED")
mwar.JoinRequestRaid(guilds[0])
assert(mwar.GetQueueInfo() == nil and #joined == 0)
mwar.JoinRequestRaid(guilds[1])
mwar.JoinRequestRaid(guilds[1])
assert(#joined == 1 and joined[1].targetGuildId == guilds[1] and joined[1].isRaid)
assert(userMods.FromWString(joined[1].targetGuildName) == "South")
assert(joined[1].event == mwar.GetCommonMatchMakingInfo().raidEventResource)
