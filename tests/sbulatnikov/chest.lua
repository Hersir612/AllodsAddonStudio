local chest, removed
common.RegisterEventHandler(function(p)
    assert(p.itemId == chest and p.isRemovedItem and p.slot == 3)
    removed = true
end, "EVENT_CONTAINER_ITEM_REMOVED")
return {
    [0] = function(ui)
        chest = assert(avatar.GetInventoryItemId(3))
        assert(not containerLib.IsItemEnabled(chest))
        ML.db.auto = true
        ML.Core.SetChest(ML.Core.me, "coral")
        ui.mark()
    end,
    [10] = function(ui)
        ui.limit("avatar.UseItemAndTakeActions", 0)
    end,
    [24] = function()
        assert(not containerLib.IsItemEnabled(chest) and itemLib.GetStackInfo(chest).count == 4)
        assert(not ML.Core.Char().chestGot and not removed)
    end,
    [42] = function(ui)
        assert(removed and not avatar.GetInventoryItemId(3))
        local me = ML.Core.Char()
        assert(me.chestGot and me.chestCount == 4, "removal did not confirm the whole stack")
        ui.limit("avatar.UseItemAndTakeActions", 1)
    end
}
