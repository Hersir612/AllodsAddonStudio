local seen, cancelled = 0, 0
common.RegisterEventHandler(function() seen = seen + 1 end, "EVENT_LFG_VOTE")
common.RegisterEventHandler(function() cancelled = cancelled + 1 end, "EVENT_LFG_VOTE_TERMINATE")
return {
    [0] = function(ui)
        BAA.cfg.react.all = true
        BAA.cfg.accCd.activity = 1
        ui.mark()
    end,
    [40] = function(ui)
        -- The first timer would have fired by now. The second is still pending.
        assert(seen == 2 and cancelled == 1)
        ui.limit("lfgLib.VoteYes", 0)
    end,
    [70] = function(ui)
        -- Terminating an answered vote never sends another cancellation.
        assert(cancelled == 1, "the delayed vote was not accepted")
        ui.limit("lfgLib.VoteYes", 1)
    end
}
