Global("Roster", {})
local function refresh()
    Roster.canManage = raid.IsLeader()
    for group, members in ipairs(raid.GetMembers()) do
        for _, member in ipairs(members) do
            local name = userMods.FromWString(member.name)
            Roster[name] = group
            if raid.IsLeader(member.uniqueId) then Roster.leader = name end
        end
    end
end
common.RegisterEventHandler(refresh, "EVENT_RAID_CHANGED")
common.RegisterEventHandler(refresh, "EVENT_RAID_LEADER_CHANGED")
refresh()
