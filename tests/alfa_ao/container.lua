-- Runs after the upstream test.lua has populated the five example rows.
local panel = mainForm:GetChildChecked("Panel")
local lines = panel:GetChildChecked("ouText")
local border = lines:GetChildChecked("__Border")
local content = border:GetChildChecked("__Content")
local original, originalPanel
return {
    [0] = function()
        assert(lines:GetElementCount() == 5)
        assert(border:GetParent() == lines and content:GetParent() == border)
        local box = panel:GetPlacementPlain()
        local placement = lines:GetPlacementPlain()
        local extent = content:GetPlacementPlain()
        assert(placement.posX == 20 and placement.posY == 20)
        assert(placement.sizeX == 570 and box.sizeX == 610)
        assert(extent.sizeY > 0 and math.abs(box.sizeY - (40 + extent.posY + extent.sizeY)) < 0.01)
        original, originalPanel = extent.sizeY, box.sizeY
        lines:PushBackText(userMods.ToWString("One more row"))
        lines:ForceReposition()
        assert(content:GetPlacementPlain().sizeY > original)
        common.SendEvent("EVENT_POS_CONVERTER_CHANGED", {})
    end,
    [3] = function()
        local extent = content:GetPlacementPlain()
        assert(math.abs(panel:GetPlacementPlain().sizeY - (40 + extent.posY + extent.sizeY)) < 0.01)
        assert(panel:GetPlacementPlain().sizeY > originalPanel)
        lines:PopBack()
        lines:ForceReposition()
        assert(math.abs(content:GetPlacementPlain().sizeY - original) < 0.01)
        common.SendEvent("EVENT_POS_CONVERTER_CHANGED", {})
    end,
    [4] = function()
        assert(math.abs(panel:GetPlacementPlain().sizeY - originalPanel) < 0.01)

        -- A ValuedText supplies its own size even beside templated WStrings.
        local function withRow(row)
            lines:PushBackText(row)
            lines:ForceReposition()
            local height = content:GetPlacementPlain().sizeY
            lines:PopBack()
            lines:ForceReposition()
            assert(math.abs(content:GetPlacementPlain().sizeY - original) < 0.01)
            return height
        end
        local w = userMods.ToWString
        local normal = withRow(w("Size"))
        local large = common.CreateValuedText{
            format = w('<html><log fontsize="42"><r name="value"/></log></html>'),
            value = w("Size")
        }
        assert(withRow(large) > normal)
    end
}
