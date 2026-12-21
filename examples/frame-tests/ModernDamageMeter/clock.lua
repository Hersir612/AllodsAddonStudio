local start = MDM:GetTime()
return {
    [2] = function()
        local elapsed = MDM:GetTime() - start
        assert(math.abs(elapsed - 0.066) < 0.000001, "meter clock must follow virtual frames")
    end
}
