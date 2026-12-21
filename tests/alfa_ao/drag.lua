local handle = "DragBottomRight"
local beforeX, beforeY
return {
    [2] = function(ui)
        beforeX, beforeY = ui.position(handle)
        ui.drag(handle, 40, 30)
    end,
    [4] = function(ui)
        local x, y = ui.position(handle)
        assert(x > beforeX and y > beforeY)
        ui.beginDrag(handle, -40, -30)
        assert(DnDManager:IsDragActive())
        ui.cancel()
        assert(not DnDManager:IsDragActive())
        local afterX, afterY = ui.position(handle)
        assert(afterX == x and afterY == y)
    end
}
