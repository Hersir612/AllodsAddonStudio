local function opened() return mainForm:GetChildChecked("MAWindow", true):IsVisible() end
return {
    [2] = function(ui)
        assert(not opened())
        ui.press("MAButton")
        assert(not opened(), "ReactionOnUp fired on press")
    end,
    [3] = function(ui)
        ui.release("MAButton")
        assert(opened(), "release must open settings exactly once")
        ui.click("MAButton")
        assert(not opened())
    end,
    [5] = function(ui)
        ui.drag("MAButton", 42, 30)
        assert(not opened(), "drag activated button")
        ui.beginDrag("MAButton", 20, 20)
        ui.cancel()
        assert(not opened() and not DnD.IsDragging())
    end
}
