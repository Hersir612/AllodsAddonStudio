local scout = raid.GetMembers()[1][2].uniqueId
local mage = raid.GetMembers()[2][1].uniqueId
return {
    [0] = function()
        assert(Roster.canManage and Roster.leader == "Captain")
        assert(Roster.Scout == 1 and Roster.Mage == 2)
        raid.SwapMembers(scout, mage)
    end,
    [1] = function()
        assert(Roster.Scout == 2 and Roster.Mage == 1)
        raid.ChangeLeader(scout)
    end,
    [2] = function()
        assert(not Roster.canManage and Roster.leader == "Scout" and Roster.Scout == 2)
    end
}
