return {
    [60] = function()
        assert(type(settings) == "table", "settings did not load")
        assert(settings == muiData.profile, "active profile was not applied")
    end
}
