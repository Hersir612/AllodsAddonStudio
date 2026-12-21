local form = common.GetAddonMainForm("LFG")
local list = form:GetChildChecked("LFG", false)
local popup = form:GetChildChecked("VotePopup", false)
local outline = BAA.W("BAARoleOutline")

local function check(role)
    local card = list:GetChildChecked("EventInfo", true)
    local target = card:GetChildChecked(role, false)
    local icon = card:GetChildChecked("Current", false):GetChildChecked("Icon", false)
    local texture = target:GetBackgroundTexture()
    assert(texture and icon:GetBackgroundTexture() == texture, "wrong icon for " .. role)
    assert(card:IsVisibleEx() and target:IsVisibleEx() and outline:IsVisibleEx(), "hidden " .. role)
    -- Compare centres in pixels, allowing for rounding both virtual edges.
    local rect, outer = target:GetRealRect(), outline:GetRealRect()
    assert(math.abs(rect.x1 + rect.x2 - outer.x1 - outer.x2) < 4 and
           math.abs(rect.y1 + rect.y2 - outer.y1 - outer.y2) < 4, "offset " .. role)
end

return {
    [0] = function()
        BAA.cfg.react.all = true
        BAA.cfg.accCd.activity = 1
        list:Show(true)
    end,
    [2] = function(ui) ui.click("TabPvP") end,
    [8] = function() check("Tank") end,
    [17] = function() check("Healer") end,
    [25] = function() assert(popup:IsVisibleEx(), "vote not shown") end,
    [66] = function()
        assert(list:IsVisibleEx() and not popup:IsVisibleEx(), "wrong popup state")
        check("Healer")
    end
}
