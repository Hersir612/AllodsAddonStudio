local guest = group.GetMembers()[2].id
local function invite(token, kind, allowed, sender)
    common.SendEvent("SCRIPT_INVITE", {token = token, kind = kind, allowed = allowed, sender = sender})
end
return {
    [0] = function()
        invite(1, "raid", true, guest)
        invite(2, "party", true, guest)
        invite(3, "party", false, guest)
        invite(4, "party", true, avatar.GetId())
        invite(5, "party", nil, guest)
        assert(Invites.seen == 0)
    end,
    [1] = function()
        assert(Invites.seen == 5)
        assert(#Invites.accepted == 1 and Invites.accepted[1] == 2)
    end
}
