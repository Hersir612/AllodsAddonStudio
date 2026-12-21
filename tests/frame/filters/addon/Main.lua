Global("Invites", {seen = 0, accepted = {}})
common.RegisterEventHandler(function()
    Invites.seen = Invites.seen + 1
end, "SCRIPT_INVITE")
common.RegisterEventHandler(function(p)
    table.insert(Invites.accepted, p.token)
end, "SCRIPT_INVITE", {kind = "party", allowed = true, sender = group.GetMembers()[2].id})
