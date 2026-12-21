local log = mainForm.wtTextContainer:GetRaw()
return {
    [0] = function(ui) ui.chat("/console.log") end,
    [1] = function()
        assert(mainForm:IsVisible())
        assert(log:GetElementLimit() == 15)
    end,
    [2] = function()
        for i = 1, 16 do
            common.SendEvent("CONSOLE_USERADDON_SEND_DATA", {data = "line " .. i})
        end
    end,
    [4] = function()
        assert(log:GetElementCount() == 15)
    end,
    [5] = function(ui)
        local size = log:GetPlacementPlain()
        ui.drag("DragBottomRight", 50, 30)
        local resized = log:GetPlacementPlain()
        assert(resized.sizeX > size.sizeX and resized.sizeY > size.sizeY)
    end
}
