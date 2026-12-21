local defence, offence = ENUM_SpecialStatType_Defence, ENUM_SpecialStatType_Offence
local requests = {}
common.RegisterEventHandler(function(p)
    table.insert(requests, p)
end, "SCRIPT_APPLY")
local function confirm(kind)
    common.SendEvent("SCRIPT_CONFIRMED", {kind = kind})
end
return {
    [0] = function()
        assert(Copy.pending == defence)
        confirm(offence)
    end,
    [1] = function()
        assert(Copy.completed == 0 and #requests == 1)
        assert(requests[1].kind == defence and requests[1].value == 45)
        confirm(defence)
        confirm(defence)
    end,
    [2] = function()
        assert(Copy.completed == 1 and Copy.pending == offence)
    end,
    [3] = function()
        assert(#requests == 2 and requests[2].kind == offence and requests[2].value == 12)
        confirm(offence)
    end,
    [4] = function()
        assert(Copy.completed == 2 and not Copy.pending and #requests == 2)
    end
}
