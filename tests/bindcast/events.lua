-- Synthetic client notifications are only for testing evidence attribution.
-- Never inject them into the game or count them as measured cast results.
local panel = mainForm:GetChildChecked("Probe")
local function value(name)
    return userMods.FromWString(panel:GetChildChecked(name):GetValuedText():ToWString())
end

local function expect(status)
    assert(value("Heading"):find(status, 1, true), value("Heading"))
end

local function launch(id, unit)
    common.SendEvent("EVENT_ACTION_RESULT_SPECIAL_SPELL", {
        spellId=id, unitId=unit, sysId="ENUM_ACTION_RESULT_SPECIAL_LAUNCHED"
    })
end

local book = avatar.GetSpellBook
local bind = binding.GetBind
local owner = avatar.GetId()

return {
    [1] = function(ui)
        ui.mark()
        ui.click("Next")
        ui.click("Pushing")
        avatar.GetSpellBook = function() return {} end
        binding.GetBind = function() return nil end
        common.SendEvent("EVENT_SPELLBOOK_CHANGED", {})
        common.SendEvent("EVENT_BINDING_CHANGED", {})
    end,
    [2] = function(ui)
        expect("INCONCLUSIVE")
        assert(not value("Bindings"):find("Ctrl+", 1, true))
        ui.click("Cast")
        avatar.GetSpellBook, binding.GetBind = book, bind
        common.SendEvent("EVENT_BINDING_CHANGED", {})
        ui.click("Mouse")
        expect("NOT_READY")
        ui.limit("avatar.RunSpell", 0)
    end,
    [3] = function(ui)
        assert(value("Bindings"):find("Ctrl+F7", 1, true))
        ui.click("Next")
        ui.click("Mouse")
        ui.click("Cast")
        launch(book()[2], owner)
        launch(book()[1], owner + 1)
        common.SendEvent("EVENT_ACTION_FAILED_SPELL", {
            spellId=book()[2], unitId=owner, sysId="WRONG_SPELL"
        })
    end,
    [4] = function()
        expect("CAST_STARTED")
        launch(book()[1], owner)
        launch(book()[1], owner)
    end,
    [5] = function()
        expect("CAST_CONFIRMED")
    end,
    [96] = function(ui)
        ui.click("Mouse")
        ui.click("Cast")
        common.SendEvent("EVENT_ACTION_FAILED_SPELL", {
            spellId=book()[1], unitId=owner, sysId="ENUM_ActionFailCause_NotEnoughMana"
        })
        launch(book()[1], owner)
    end,
    [97] = function(ui)
        expect("REJECTED")
        ui.limit("avatar.RunSpell", 2)
    end
}
