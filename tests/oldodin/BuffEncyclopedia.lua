local search = mainForm:GetChildChecked("SearchForm", false)
return {
    [1] = function(ui)
        assert(not search:IsVisible())
        ui.click("BEButton")
    end,
    [2] = function(ui)
        assert(search:IsVisible())
        ui.click(search:GetChildChecked("closeMainButton", false))
    end,
    [3] = function() assert(not search:IsVisible()) end
}
