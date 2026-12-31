local panel = mainForm:GetChildChecked("AstralTargeter", false)
return {
    [1] = function(ui)
        local ship = assert(unit.GetTransport(avatar.GetId()))
        assert(object.IsExist(ship) and object.HasBuffManager(ship) and panel:IsVisible())
        assert(next(object.GetBuffs(ship)) == nil)
        assert(next(object.GetBuffsWithProperties(ship, true, true)) == nil)
        assert(next(object.GetBuffsWithProperties(ship, false, true)) == nil)
        ui.click("ATButton")
    end,
    [2] = function(ui)
        assert(not panel:IsVisible())
        ui.click("ATButton")
    end,
    [3] = function() assert(panel:IsVisible()) end
}
