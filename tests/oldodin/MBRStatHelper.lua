return {
    [1] = function(ui) ui.click("AORBMButton") end,
    [2] = function(ui)
        assert(mainForm:GetChildChecked("ConfigForm", false):IsVisible())
        ui.click("calcButton1")
    end,
    [3] = function()
        local result = mainForm:GetChildChecked("resDiff", true)
        local text = userMods.FromWString(result:GetWString())
        assert(text:match("%d%%$"), text)
    end
}
