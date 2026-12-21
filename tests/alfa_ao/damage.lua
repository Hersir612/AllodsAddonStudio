-- The dummy hits the avatar at 900ms. Combat ends at 37000ms.
local alert = mainForm.wtPanel.wtAlert
return {
    [15] = function() assert(not alert:IsVisible()) end,
    [32] = function() assert(alert:IsVisible()) end,
    [1200] = function() assert(not alert:IsVisible()) end
}
