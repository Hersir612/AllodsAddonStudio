-- case group.leader default functions/GroupIsLeader functions/GroupGetLeader functions/GroupSetLeader events/GroupLeaderChanged events/GroupMemberChanged
local me, mate = group.GetMembers()[1], group.GetMembers()[2]
local changed, new, count = {}, nil, 0
common.RegisterEventHandler(function(p) changed[p.id] = p end, 'EVENT_GROUP_MEMBER_CHANGED')
common.RegisterEventHandler(function() count = count + 1; new = group.GetLeader() end, 'EVENT_GROUP_LEADER_CHANGED')
assert(group.GetLeader() == avatar.GetUniqueId() and group.IsLeader() and group.IsLeader(nil))
for _, id in ipairs({me.id, me.uniqueId, me.name}) do assert(group.IsLeader(id)) end
for _, id in ipairs({mate.id, mate.uniqueId, mate.name, avatar.GetTarget()}) do assert(not group.IsLeader(id)) end
group.SetLeader(mate.uniqueId)
assert(new == mate.uniqueId and changed[mate.id].uniqueId == new)
assert(userMods.FromWString(changed[mate.id].name) == userMods.FromWString(mate.name))
assert(not group.IsLeader() and not group.IsLeader(nil) and group.IsLeader(mate.name))
group.SetLeader(me.uniqueId)
assert(group.GetLeader() == new and count == 1)

-- case group.members default functions/GroupGetMembers functions/GroupGetMemberInfo functions/GroupGetMemberInfoByIndex functions/GroupIsCreatureInGroup functions/GroupIsExist
local members = group.GetMembers()
assert(group.IsExist() and #members == 3 and not members[0] and members[1].id == avatar.GetId())
assert(members[2].state == GROUP_MEMBER_STATE_NEAR and members[3].state == GROUP_MEMBER_STATE_AFK)
for i, m in ipairs(members) do
    assert(apitype(m.uniqueId) == 'UniqueId' and apitype(m.name) == 'WString')
    assert(type(m.level) == 'number' and type(m.isInCombat) == 'boolean')
    local indexed = group.GetMemberInfoByIndex(i)
    for _, key in ipairs({'state','id','uniqueId','isInCombat','className','level'}) do
        assert(indexed[key] == m[key], key)
    end
    for _, id in ipairs({m.id, m.uniqueId, m.name}) do
        assert(group.IsCreatureInGroup(id))
        local row = group.GetMemberInfo(id)
        assert(row.id == m.id and row.uniqueId == m.uniqueId and row.state == m.state)
        assert(userMods.FromWString(row.name) == userMods.FromWString(m.name))
    end
end
for _, i in ipairs({0,4,6,7}) do assert(group.GetMemberInfoByIndex(i) == nil) end
assert(group.GetMemberInfo(avatar.GetTarget()) == nil and not group.IsCreatureInGroup(avatar.GetTarget()))

-- case group.depart default functions/GroupLeave functions/GroupCanLeave functions/GroupKickMember functions/GroupCanKick functions/GroupCanKickMember functions/GroupIsAutomatic functions/GroupIsLeader functions/GroupGetMembers events/GroupDisappeared events/GroupMemberRemoved events/GroupChanged
local members, removed, sizes, gone = group.GetMembers(), {}, {}, 0
common.RegisterEventHandler(function(p)
    table.insert(removed, p)
    if #removed == 1 then group.Leave() end
end, 'EVENT_GROUP_MEMBER_REMOVED')
common.RegisterEventHandler(function()
    table.insert(sizes, #(group.GetMembers() or {}))
end, 'EVENT_GROUP_CHANGED')
common.RegisterEventHandler(function() gone = gone + 1 end, 'EVENT_GROUP_DISAPPEARED')
assert(group.CanKick() and group.CanKickMember() and group.CanLeave() and not group.IsAutomatic())
group.KickMember(members[2].name)
assert(#removed == 2 and #sizes == 2 and sizes[1] == 2 and sizes[2] == 0)
for i,p in ipairs(removed) do
    local mate = members[i+1]
    assert(p.id == mate.id and p.uniqueId == mate.uniqueId and p.name == mate.name)
end
assert(gone == 1 and not group.IsExist() and not group.IsLeader() and not group.IsLeader(avatar.GetId()))
assert(group.GetMembers() == nil and select('#', group.GetMembers()) == 1)
assert(not group.CanLeave() and not group.CanKick() and not group.CanKickMember())

-- case group.requests default functions/GroupCanInvite functions/GroupInvite functions/GroupInviteByName functions/GroupKickMember events/GroupInviteFailed events/GroupKickFailed enums/GroupInviteFailed enums/GroupKickFailed
local failure, kick
common.RegisterEventHandler(function(p) failure = p end, 'EVENT_GROUP_INVITE_FAILED')
common.RegisterEventHandler(function(p) kick = p end, 'EVENT_GROUP_KICK_FAILED')
local mate = group.GetMembers()[2]
assert(group.CanInvite())
group.Invite(avatar.GetId())
assert(failure.sysReason == 'ENUM_GROUP_INVITE_FAILED_CANT_INVITE_SELF')
group.InviteByName(mate.name)
assert(failure.sysReason == 'ENUM_GROUP_INVITE_FAILED_ALREADY_IN')
assert(userMods.FromWString(failure.name) == userMods.FromWString(mate.name))
group.SetLeader(mate.uniqueId)
assert(not group.CanInvite() and not group.CanKick())
group.KickMember(mate.name)
assert(kick.sysReason == 'ENUM_GROUP_KICK_FAILED_NOT_LEADER' and group.IsCreatureInGroup(mate.id))
assert(userMods.FromWString(kick.name) == userMods.FromWString(mate.name))

-- case group.accept default functions/GroupAccept functions/GroupGetInviteInfo events/GroupInviteEnd
local ended = 0
common.RegisterEventHandler(function() ended = ended + 1 end, 'EVENT_GROUP_INVITE_END')
local info = group.GetInviteInfo()
assert(info.invited and userMods.FromWString(info.inviterName) ~= '' and userMods.FromWString(info.inviterShardName) ~= '')
group.Accept()
local after = group.GetInviteInfo()
assert(ended == 1 and not after.invited)
assert(userMods.FromWString(after.inviterName) == '' and userMods.FromWString(after.inviterShardName) == '')

-- case group.decline default functions/GroupDecline functions/GroupGetInviteInfo events/GroupInviteEnd
local ended = 0
common.RegisterEventHandler(function() ended = ended + 1 end, 'EVENT_GROUP_INVITE_END')
assert(group.GetInviteInfo().invited)
group.Decline()
assert(not group.GetInviteInfo().invited and ended == 1)

-- case group.ready default functions/GroupGetReadyCheckInfo functions/GroupReportReadyCheck functions/GroupStartReadyCheck events/ReadyCheckStarted events/ReadyCheckInfoChanged events/ReadyCheckEnded
local who, changes, ended = nil, 0, 0
common.RegisterEventHandler(function(p) who = p.initiatorId end, 'EVENT_READY_CHECK_STARTED')
common.RegisterEventHandler(function() changes = changes + 1 end, 'EVENT_READY_CHECK_INFO_CHANGED')
common.RegisterEventHandler(function() ended = ended + 1 end, 'EVENT_READY_CHECK_ENDED')
assert(group.GetReadyCheckInfo() == nil)
group.StartReadyCheck()
local info = group.GetReadyCheckInfo()
assert(who == avatar.GetUniqueId() and info.initiatorId == who and info.isInProgress)
assert(info.remainingTimeMs > 0 and changes == 0 and ended == 0)
for i,m in ipairs(group.GetMembers()) do assert(m.uniqueId == info.members[i-1].uniqueId) end
assert(not info.members[3])
group.ReportReadyCheck(false)
assert(changes == 1 and group.GetReadyCheckInfo().members[0].state == READY_CHECK_READY_STATE_NOT_READY)
local members = group.GetMembers()
group.KickMember(members[2].name)
group.KickMember(members[3].name)
assert(ended == 1 and changes == 1 and not group.GetReadyCheckInfo().isInProgress)

-- case raid.leader raid functions/RaidGetLeader functions/RaidIsLeader functions/RaidChangeLeader functions/RaidIsAutomatic functions/RaidCanKick functions/RaidCanLeave functions/RaidLeave events/RaidLeaderChanged events/RaidMemberChanged events/RaidDisappeared
local me, nextLeader = raid.GetMembers()[1][1], raid.GetMembers()[2][1]
local changed, new, gone = {}, nil, 0
common.RegisterEventHandler(function(p) changed[p.id] = p end, 'EVENT_RAID_MEMBER_CHANGED')
common.RegisterEventHandler(function() new = raid.GetLeader() end, 'EVENT_RAID_LEADER_CHANGED')
common.RegisterEventHandler(function() gone = gone + 1 end, 'EVENT_RAID_DISAPPEARED')
assert(raid.IsLeader() and raid.IsLeader(nil) and raid.GetLeader() == me.uniqueId)
for _, id in ipairs({me.id, me.uniqueId, me.name}) do assert(raid.IsLeader(id)) end
assert(not raid.IsAutomatic() and raid.CanKick() and not raid.CanLeave())
raid.ChangeLeader(nextLeader.uniqueId)
assert(new == nextLeader.uniqueId and changed[nextLeader.id].uniqueId == new)
assert(not raid.IsLeader() and not raid.IsLeader(nil) and not raid.CanKick() and raid.CanLeave())
for _, id in ipairs({nextLeader.id, new, nextLeader.name}) do assert(raid.IsLeader(id)) end
raid.Leave()
assert(not raid.IsExist() and not raid.IsLeader() and not raid.IsLeader(me.id) and gone == 1)

-- case raid.members raid functions/RaidGetMemberInfo functions/RaidGetMembers functions/RaidGetMaxGroupCount functions/RaidIsExist functions/RaidIsPlayerInAvatarsRaid functions/RaidIsPlayerInAvatarsRaidGroup
local groups = raid.GetMembers()
assert(raid.IsExist() and raid.GetMaxGroupCount() == 5 and #groups == 5 and not groups[0])
assert(groups[1][1].id == avatar.GetId())
for i, g in ipairs(groups) do
    assert(#g == 5 and not g[0])
    for _, m in ipairs(g) do
        assert(m.state == RAID_MEMBER_STATE_NEAR and apitype(m.uniqueId) == 'UniqueId')
        assert(apitype(m.classLocalName) == 'WString' and type(m.className) == 'string')
        for _,id in ipairs({m.id, m.uniqueId, m.name}) do
            assert(raid.IsPlayerInAvatarsRaid(id) and raid.IsPlayerInAvatarsRaidGroup(id) == (i == 1))
            local row = raid.GetMemberInfo(id)
            assert(row.id == m.id and row.uniqueId == m.uniqueId and row.level == m.level)
            assert(type(row.isInCombat) == 'boolean' and row.state == m.state)
        end
    end
end

-- case raid.convert default functions/RaidCreate functions/RaidCreateSmall functions/RaidDisband functions/RaidIsExist functions/RaidGetMaxGroupCount functions/RaidIsLeader functions/RaidCanInvite events/GroupConverted events/RaidAppeared events/RaidDisappeared events/RaidChanged
local counts = {}
for _, name in ipairs({'EVENT_GROUP_CONVERTED','EVENT_RAID_APPEARED','EVENT_RAID_DISAPPEARED','EVENT_RAID_CHANGED'}) do
    common.RegisterEventHandler(function() counts[name] = (counts[name] or 0) + 1 end, name)
end
assert(not raid.IsLeader() and not raid.IsLeader(nil) and not raid.IsLeader(avatar.GetUniqueId()))
assert(not raid.IsExist() and not raid.CanInvite() and raid.GetMaxGroupCount() == nil)
raid.CreateSmall()
assert(raid.IsExist() and raid.GetMaxGroupCount() == 2 and #raid.GetMembers()[1] == 3)
assert(counts.EVENT_RAID_APPEARED == 1 and counts.EVENT_GROUP_CONVERTED == 1 and counts.EVENT_RAID_CHANGED)
raid.Disband()
assert(not raid.IsExist() and group.IsExist() and #group.GetMembers() == 3)
assert(counts.EVENT_RAID_DISAPPEARED == 1 and counts.EVENT_GROUP_CONVERTED == 2)
raid.Create()
assert(raid.IsExist() and counts.EVENT_RAID_APPEARED == 2 and raid.IsLeader())
raid.Disband()
local steps = {}
common.RegisterEventHandler(function()
    if raid.IsExist() then raid.Disband() end
end, 'EVENT_GROUP_CONVERTED')
common.RegisterEventHandler(function()
    table.insert(steps, raid.GetMaxGroupCount() or 0)
end, 'EVENT_RAID_APPEARED')
common.RegisterEventHandler(function()
    table.insert(steps, raid.GetMaxGroupCount() or 0)
end, 'EVENT_RAID_DISAPPEARED')
raid.CreateSmall()
assert(#steps == 2 and steps[1] == 2 and steps[2] == 0)
assert(not raid.IsExist() and #group.GetMembers() == 3)

-- case raid.rights raid functions/RaidGetLeaderHelpers functions/RaidGetLootMaster functions/RaidGetMemberRights functions/RaidAddRight functions/RaidRemoveRight events/RaidLeaderHelperChanged events/RaidLootMasterChanged
local row = raid.GetMembers()[1]
local player, old = row[2].uniqueId, row[3].uniqueId
local helper, loot
common.RegisterEventHandler(function(p) helper = p end, 'EVENT_RAID_LEADER_HELPER_CHANGED')
common.RegisterEventHandler(function(p) loot = p end, 'EVENT_RAID_LOOT_MASTER_CHANGED')
assert(raid.GetLootMaster() == old and next(raid.GetMemberRights(player)) == nil)
assert(#raid.GetLeaderHelpers() == 1)
raid.AddRight(player, RAID_MEMBER_RIGHT_LEADER_HELPER)
assert(#raid.GetLeaderHelpers() == 2 and helper.newLeaderHelper == player)
assert(raid.GetMemberRights(player)[RAID_MEMBER_RIGHT_LEADER_HELPER] == true)
raid.RemoveRight(player, RAID_MEMBER_RIGHT_LEADER_HELPER)
assert(helper.oldLeaderHelper == player and not helper.newLeaderHelper and #raid.GetLeaderHelpers() == 1)
raid.AddRight(player, RAID_MEMBER_RIGHT_LOOT_MASTER)
assert(loot.oldLootMaster == old and loot.newLootMaster == player and raid.GetLootMaster() == player)
assert(not raid.GetMemberRights(old)[RAID_MEMBER_RIGHT_LOOT_MASTER])
raid.RemoveRight(player, RAID_MEMBER_RIGHT_LOOT_MASTER)
assert(not raid.GetLootMaster() and loot.oldLootMaster == player and not loot.newLootMaster)

-- case raid.move default functions/RaidIsolateMember functions/RaidSwapMembers functions/RaidMoveMemberToGroup events/RaidChanged
raid.CreateSmall()
local a,b = raid.GetMembers()[1][2].uniqueId, raid.GetMembers()[1][3].uniqueId
local changes = 0
common.RegisterEventHandler(function() changes = changes + 1 end, 'EVENT_RAID_CHANGED')
raid.IsolateMember(a)
assert(raid.GetMembers()[2][1].uniqueId == a and #raid.GetMembers()[2] == 1)
raid.SwapMembers(a,b)
assert(raid.GetMembers()[2][1].uniqueId == b and raid.IsPlayerInAvatarsRaidGroup(a))
raid.MoveMemberToGroup(b,0)
assert(#raid.GetMembers()[2] == 0 and raid.IsPlayerInAvatarsRaidGroup(b) and changes == 3)

-- case raid.requests raid functions/RaidInvite functions/RaidInviteByName functions/RaidCanInvite functions/RaidGetInviteInfo functions/RaidKick events/RaidAlreadyIn events/RaidMemberRemoved events/RaidFailed enums/RaidFailed
local name, removed, reason
common.RegisterEventHandler(function(p) name = userMods.FromWString(p.declinerName) end, 'EVENT_RAID_ALREADY_IN')
common.RegisterEventHandler(function(p) removed = p end, 'EVENT_RAID_MEMBER_REMOVED')
common.RegisterEventHandler(function(p) reason = p.sysReason end, 'EVENT_RAID_FAILED')
local mate = raid.GetMembers()[1][2]
assert(not raid.GetInviteInfo().invited and userMods.FromWString(raid.GetInviteInfo().inviterName) == '')
assert(raid.CanInvite(nil) and not raid.CanInvite(mate.id))
raid.Invite(mate.id)
assert(name == userMods.FromWString(mate.name))
name = nil
raid.InviteByName(mate.name)
assert(name == userMods.FromWString(mate.name))
raid.Kick(mate.uniqueId)
assert(removed.id == mate.id and removed.uniqueId == mate.uniqueId and not raid.IsPlayerInAvatarsRaid(mate.id))
raid.Kick(mate.uniqueId)
assert(reason == 'ENUM_RAID_FAILED_PLAYER_IS_NOT_IN_RAID')

-- case raid.ready raid functions/RaidStartReadyCheck functions/RaidReportReadyCheck functions/RaidGetReadyCheckInfo events/ReadyCheckStarted events/ReadyCheckInfoChanged
local who, changes = nil, 0
common.RegisterEventHandler(function(p) who = p.initiatorId end, 'EVENT_READY_CHECK_STARTED')
common.RegisterEventHandler(function() changes = changes + 1 end, 'EVENT_READY_CHECK_INFO_CHANGED')
assert(raid.GetReadyCheckInfo() == nil)
raid.StartReadyCheck()
local info = raid.GetReadyCheckInfo()
assert(info.isInProgress and info.initiatorId == who and who == avatar.GetUniqueId() and info.remainingTimeMs > 0)
assert(info.members[0].uniqueId == who and info.members[24] and not info.members[25])
assert(group.GetReadyCheckInfo().members[4] and not group.GetReadyCheckInfo().members[5])
raid.ReportReadyCheck(true)
assert(raid.GetReadyCheckInfo().members[0].state == READY_CHECK_READY_STATE_READY and changes == 1)

-- case group.hireling invite functions/GroupKickMerc functions/GroupGetMembers events/GroupMemberRemoved
local removed
common.RegisterEventHandler(function(p) removed = p end, "EVENT_GROUP_MEMBER_REMOVED")
local members = group.GetMembers()
assert(#members == 3 and members[3].state == GROUP_MEMBER_STATE_MERC)
group.KickMerc(members[2].id)
assert(not removed and #group.GetMembers() == 3)
group.KickMerc(members[3].id)
assert(removed.id == members[3].id and removed.uniqueId == nil)
assert(#group.GetMembers() == 2 and group.GetMembers()[2].id == members[2].id)

-- case raid.inviteAccept invite functions/RaidAccept functions/RaidGetInviteInfo events/RaidInviteEnd
local ended = 0
common.RegisterEventHandler(function() ended = ended+1 end, "EVENT_RAID_INVITE_END")
local info = raid.GetInviteInfo()
assert(info.invited and info.inviterName == userMods.ToWString("Visitor"))
assert(info.inviterShardName == userMods.ToWString("Server"))
assert(select("#",raid.Accept()) == 0)
assert(not raid.GetInviteInfo().invited and ended == 1)

-- case raid.inviteDecline invite functions/RaidDecline functions/RaidGetInviteInfo events/RaidInviteEnd
local ended = 0
common.RegisterEventHandler(function() ended = ended+1 end, "EVENT_RAID_INVITE_END")
assert(raid.GetInviteInfo().invited)
assert(select("#",raid.Decline()) == 0)
local after = raid.GetInviteInfo()
assert(not after.invited and ended == 1)
assert(after.inviterName == userMods.ToWString("") and after.inviterShardName == userMods.ToWString(""))
