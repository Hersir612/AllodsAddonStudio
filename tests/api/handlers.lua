-- case handlers.unregister default+reaction+reaction+reaction functions/CommonOnReaction functions/CommonRegisterReactionHandler functions/CommonUnRegisterReaction functions/CommonUnRegisterReactionHandler
local calls, other, turn = 0, 0, 0
local function onReaction(p)
    assert(p.name == "api_sample" and p.widget == mainForm and p.sender == mainForm:GetName())
    assert(p.kbFlags == 0 and p.x == 0 and p.y == 0 and p.count == 1 and p.active == true)
    calls = calls + 1
end
common.RegisterReactionHandler(onReaction, "api_sample")
common.RegisterReactionHandler(function() other = other + 1 end, "api_sample")
Global("AouiAfterStep", function()
    turn = turn + 1
    assert(calls == 1 and other == math.min(turn, 2))
    if turn == 1 then
        common.UnRegisterReactionHandler(onReaction, "api_sample")
    else
        common.UnRegisterReaction("api_sample")
    end
end)

-- case handlers.mail default events/MailExtractMoneyResult events/MailReturnResult events/MailDeleteResult
local notified = {}
for _, name in ipairs({"EVENT_MAIL_EXTRACT_MONEY_RESULT", "EVENT_MAIL_RETURN_RESULT", "EVENT_MAIL_DELETE_RESULT"}) do
    common.RegisterEventHandler(function(p)
        assert(p.sysResult == "ENUM_MailServiceReply_Succeeded")
        notified[name] = p.mailId
    end, name)
end
mailBox.Open()
mailBox.RequestMails(0, 2)
local a, b = mailBox.GetMails()[0].mailId, mailBox.GetMails()[1].mailId
mailBox.ExtractMailMoney(a)
assert(notified.EVENT_MAIL_EXTRACT_MONEY_RESULT == a)
assert(mailBox.ReturnMailToSender(b))
assert(notified.EVENT_MAIL_RETURN_RESULT == b)
mailBox.RequestMails(0, 2)
mailBox.RequestMailGroupOperation(CmdMailGroupOperationOperationType_DELETE, {a})
assert(notified.EVENT_MAIL_DELETE_RESULT == a)

-- case events.afterlife fallen+step events/AvatarMapChanged events/AvatarMapInfoAvailable events/AvatarMapModifiersChanged events/UnitZonePvPTypeChanged
local seen = {}
local me = avatar.GetId()
local home = unit.GetZonePvPType(me)
local function listen(name)
    common.RegisterEventHandler(function(p)
        if name == "UNIT_ZONE_PVP_TYPE_CHANGED" then assert(p.unitId == me) end
        seen[name] = (seen[name] or 0) + 1
    end, "EVENT_" .. name)
end
listen("AVATAR_MAP_CHANGED")
listen("AVATAR_MAP_INFO_AVAILABLE")
listen("AVATAR_MAP_MODIFIERS_CHANGED")
listen("UNIT_ZONE_PVP_TYPE_CHANGED")
local function verify(count, zone)
    assert(unit.GetZonePvPType(me) == zone)
    assert(seen.AVATAR_MAP_CHANGED == count and seen.AVATAR_MAP_INFO_AVAILABLE == count)
    assert(seen.AVATAR_MAP_MODIFIERS_CHANGED == count and seen.UNIT_ZONE_PVP_TYPE_CHANGED == count)
end
avatar.Respawn()
verify(1, ZONE_TYPE_GRAVEYARD)
function AouiAfterStep()
    avatar.FinallyRespawn()
    verify(2, home)
end
