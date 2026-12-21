local function widget(name) return mainForm:GetChildChecked(name, true) end
return {
    [3] = function(ui)
        assert(#TL.history == 2, "two distinct links")
        assert(TL.history[1].url == "https://example.org/a?b=1")
        assert(TL.history[1].channel ~= TL.history[2].channel)
        for i = 1, 101 do
            assert(TL.Receive({msg=userMods.ToWString("example.org/" .. i), chatType=CHAT_TYPE_RAID}))
        end
        assert(#TL.history == 100 and TL.history[100].url == "https://example.org/2")
        ui.click("Launch")
    end,
    [5] = function(ui)
        assert(widget("Window"):IsVisible())
        ui.click("Next")
        ui.click("Clear")
        assert(widget("Confirm"):IsVisible())
        ui.click("Cancel")
        assert(#TL.history == 100 and widget("Prev"):IsVisible())
        ui.click("Clear")
        ui.click("Confirm")
        assert(#TL.history == 0 and widget("Empty"):IsVisible())
    end
}
