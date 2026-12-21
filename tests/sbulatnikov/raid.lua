-- Use the addon's own card editor, event listeners and placement command.
-- Server application, the addon's 150 ms poll and delivery are three instants.
local store = RPL.Store
local function firstMate()
    return userMods.FromWString(raid.GetMembers()[1][2].name)
end
local notices = 0
common.RegisterEventHandler(function() notices = notices + 1 end, "EVENT_RAID_CHANGED")
return {
    [0] = function(ui)
        assert(RPL.st.isLeader and RPL.st.kind == "small" and firstMate() == "Scout")
        local id = store.Add({
            kind = "small", leader = "Captain", assist = {},
            members = {{n="Captain", g=1, s=1}, {n="Old", g=1, s=2},
                       {n="Mage", g=1, s=3}, {n="Scout", g=2, s=1},
                       {n="Guest", g=2, s=2}}
        }, "Position")
        assert(store.EditMember(id, 1, 2, "Old"))
        assert(store.MemberAt(store.Get(id), 1, 2).n == "Mage")
        assert(not store.EditMember(id, 1, 2, "Old"), "stale edit removed a different member")
        RPL.link = id
        ui.click("RPLButton")
        assert(RPL.View.ui.window:IsVisible())
    end,
    [1] = function(ui)
        ui.mark()
        ui.click("PlaceAllButton")
    end,
    [2] = function()
        RPL.Refresh()
        assert(notices == 0 and RPL.placing > 0 and firstMate() == "Scout")
    end,
    [7] = function()
        assert(notices == 0 and firstMate() == "Mage", "late event blocked placement")
        assert(RPL.placing == 0 and RPL.st.byName.Scout.g == 2, "missed the new seats")
    end,
    [20] = function(ui)
        assert(notices == 1 and firstMate() == "Mage")
        ui.limit("raid.SwapMembers", 1)
        ui.limit("raid.InviteByName", 0)
        -- Only an explicit retry may send another invitation to Guest.
        ui.click("InviteAllButton")
        assert(RPL.asm and RPL.asm.active and #RPL.model.pending == 1)
        ui.limit("raid.InviteByName", 1)
        ui.click("InviteAllButton")
        ui.limit("raid.InviteByName", 2)
    end
}
