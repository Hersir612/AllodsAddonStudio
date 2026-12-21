-- LibDnD saves virtual placement under a key derived from the runtime path.
local x, y
return {
    [2] = function(ui)
        x, y = ui.position("Copy")
        ui.drag("Copy", 45, 33)
    end,
    [3] = function(ui)
        local a, b = ui.position("StatsCopy/Copy")
        assert(a == x + 45 and b == y + 33)
        local settings = userMods.GetGlobalConfigSection("StatsCopy")
        local saved = settings["DnD:StatsCopy.Copy"]
        assert(saved.posX == a and saved.posY == b)
        ui.beginDrag("Copy", 40, 50)
        assert(DnD.IsDragging())
        ui.cancel()
        assert(not DnD.IsDragging())
        local afterX, afterY = ui.position("Copy")
        assert(afterX == a and afterY == b)
    end
}
