-- case events.filters default+step functions/CommonRegisterEventHandler functions/CommonUnRegisterEventHandler functions/CommonUnRegisterEvent functions/CommonOnEvent functions/CommonSendEvent
local event, all, matches, other = "SCRIPT_FILTER_TEST", 0, 0, 0
local function receiver(data)
    assert(type(data) == "table" and data.extra and data.n == 42)
    matches = matches + 1
end
local w = userMods.ToWString("name")
local conditions = {name=w, n=42, [0]=false, id=avatar.GetUniqueId()}
common.RegisterEventHandler(function() all = all + 1 end, event)
assert(select("#", common.RegisterEventHandler(receiver, event, conditions)) == 0)
conditions.n = 13
common.RegisterEventHandler(receiver, event, conditions)
common.UnRegisterEventHandler(receiver, event, {n=13})
common.UnRegisterEventHandler(receiver, event, {n=13, id=avatar.GetUniqueId(), [0]=false, name=w})
common.RegisterEventHandler(function() other = other + 1 end, "SCRIPT_OTHER")
common.UnRegisterEvent("SCRIPT_OTHER")
common.SendEvent("SCRIPT_OTHER", {})
for _,n in ipairs({13,42}) do
    common.SendEvent(event, {name=w, [0]=false, n=n, id=avatar.GetUniqueId(), extra=true})
end
common.SendEvent(event, {name=w, [0]=true, n=42, id=avatar.GetUniqueId(), extra=true})
common.SendEvent(event, {name=w, [0]=false, n=42, extra=true})
assert(all == 0)
Global("AouiAfterStep", function() assert(all == 4 and matches == 1 and other == 0) end)

-- case events.invalidFilter default functions/CommonRegisterEventHandler functions/CommonUnRegisterEventHandler
local event = "SCRIPT_FILTER_TYPES"
local function receive() end
for _, bad in ipairs({true, "name", {[false]=1}, {[1.5]=1}, {v={}}, {v=receive}, {v=common.CreateValuedText()}}) do
    assert(not pcall(common.RegisterEventHandler, receive, event, bad))
    assert(not pcall(common.UnRegisterEventHandler, receive, event, bad))
end
for _, good in ipairs({{}, {[0]=1.25}, {v=false}, {v="name"}, {v=userMods.ToWString("name")}, {v=mainForm}}) do
    assert(pcall(common.RegisterEventHandler, receive, event, good))
    assert(pcall(common.UnRegisterEventHandler, receive, event, good))
end

-- case events.filteredLimit default+step functions/CommonRegisterEventHandler functions/CommonUnRegisterEventHandler
local n, extra, other = 0, 0, 0
local function hit() n = n + 1 end
local function rest() extra = extra + 1 end
for i=1,501 do common.RegisterEventHandler(hit, "SCRIPT_LIMIT", {active=true}) end
common.RegisterEventHandler(rest, "SCRIPT_LIMIT", {})
common.RegisterEventHandler(rest, "SCRIPT_LIMIT")
common.RegisterEventHandler(function() other = other + 1 end, "SCRIPT_LIMIT_OTHER", {active=true})
common.UnRegisterEventHandler(hit, "SCRIPT_LIMIT", {active=true})
common.RegisterEventHandler(rest, "SCRIPT_LIMIT", {active=true})
common.SendEvent("SCRIPT_LIMIT", {active=true})
common.SendEvent("SCRIPT_LIMIT_OTHER", {active=true})
Global("AouiAfterStep", function() assert(n == 499 and extra == 3 and other == 1) end)

-- case events.personal default functions/CommonEnablePersonalEvent functions/CommonDisablePersonalEvent
local id = avatar.GetId()
for _, event in ipairs({
    "EVENT_UNIT_DAMAGE_RECEIVED", "EVENT_UNIT_HEAL_RECEIVED", "EVENT_DEVICE_DAMAGE_RECEIVED",
    "EVENT_DEVICE_HEAL_RECEIVED", "EVENT_OBJECT_BUFFS_CHANGED", "EVENT_OBJECT_BUFF_ADDED",
    "EVENT_OBJECT_BUFF_REMOVED", "EVENT_OBJECT_BUFF_CHANGED", "EVENT_OBJECT_HEALTH_CHANGED",
    "EVENT_OBJECT_MANA_CHANGED", "EVENT_MANA_RECEIVED"
}) do
    assert(select("#", common.EnablePersonalEvent(event, id)) == 0)
    assert(select("#", common.DisablePersonalEvent(event, id)) == 0)
end
for _, fn in ipairs({common.EnablePersonalEvent, common.DisablePersonalEvent}) do
    assert(not pcall(fn, "EVENT_GROUP_CHANGED", id))
    assert(not pcall(fn, "EVENT_OBJECT_MANA_CHANGED", "1"))
    assert(not pcall(fn, "EVENT_MANA_RECEIVED", 1.5))
end

-- case events.copy default+step functions/CommonSendEvent functions/CommonSendUserModsEvent
local received, event = 0, "SCRIPT_COPY"
local original = setmetatable({nested={value=7}, label=userMods.ToWString("test"), widget=mainForm}, {})
common.RegisterEventHandler(function(p)
    assert(getmetatable(p) == nil and p ~= original and p.nested ~= original.nested)
    assert(p.nested.value == 7 and p.label == original.label and p.widget == mainForm)
    p.nested.value = -1
    received = received + 1
end, event)
assert(userMods.SendEvent == nil)
assert(select("#", common.SendEvent(event, original)) == 0)
assert(select("#", common.SendUserModsEvent(event, original)) == 0)
original.nested.value = 42
Global("AouiAfterStep", function() assert(received == 2 and original.nested.value == 42) end)

-- case events.payloadLimits default+step functions/CommonSendEvent functions/CommonSendUserModsEvent
local received, event = 0, "SCRIPT_LIMITS"
common.RegisterEventHandler(function() received = received + 1 end, event)
local cycle = {}
cycle.self = cycle
local many = {}
for i=1,1024 do many[i]=i end
local deep = {}
for i=1,7 do deep={next=deep} end
for _, send in ipairs({common.SendEvent, common.SendUserModsEvent}) do
    assert(not pcall(send, "", {}))
    assert(not pcall(send, event, false))
    send(event, {[-2147483648]=true, [2147483647]=true, [string.rep("k",512)]=false})
    send(event, many)
    send(event, deep)
    for _, invalid in ipairs({cycle, {more=many}, {next=deep}, {[""]=1}, {[1.5]=true},
        {[string.rep("k",513)]=false}, {[2147483648]=1}, {[true]=1}, {callback=send}}) do
        send(event, invalid)
    end
end
Global("AouiAfterStep", function() assert(received == 6) end)

-- case events.frame default+step functions/CommonRegisterFrameHandler functions/CommonUnRegisterFrameHandler functions/CommonHitFrameHandler functions/CommonOnFrame functions/CommonGetAbsTimeMs
local called = 0
local start = common.GetAbsTimeMs()
common.RegisterFrameHandler(function(elapsed, now)
    assert(elapsed > 0 and now == start + elapsed and now == common.GetAbsTimeMs())
    called = called + 1
    common.UnRegisterFrameHandler()
end, true)
common.HitFrameHandler()
common.HitFrameHandler()
common.RegisterFrameHandler(function() called = -1 end, false)
Global("AouiAfterStep", function() assert(called == 1) end)

-- case events.unarmed default+step functions/CommonRegisterFrameHandler functions/CommonHitFrameHandler
local called = false
common.RegisterFrameHandler(function() called = true end, true)
Global("AouiAfterStep", function() assert(not called) end)

-- case events.delayed default+step functions/CommonDelayedCall functions/CommonCancelDelayedCall functions/CommonGetDelayedCalls functions/CommonGetAbsTimeMs
local fired = 0
local callback = function(a,b,c)
    assert(a == 3 and b == nil and c == false)
    fired = fired + 1
end
Global("AouiAfterStep", function()
    assert(fired == 1 and #common.GetDelayedCalls() == 0)
end)
local ref = common.DelayedCall(1, callback, 3, nil, false)
local list = common.GetDelayedCalls()
assert(type(ref) == "number" and #list == 1 and list[1].functionRef == ref)
assert(list[1]["function"] == callback and list[1].executeTimestamp == common.GetAbsTimeMs()+1)
assert(list[1].arguments[1] == 3 and list[1].arguments[3] == false)
local cancelled = common.DelayedCall(1, function() error("cancelled callback") end)
assert(common.CancelDelayedCall(cancelled) and not common.CancelDelayedCall(cancelled))
assert(not pcall(common.DelayedCall, 1, callback, 1,2,3,4,5,6,7,8,9,10,11))

-- case events.loot default functions/LootGetLootScheme functions/LootSetLootScheme functions/LootGetMinItemQualityForLootScheme functions/LootSetMinItemQualityForLootScheme events/GroupLootSchemeChanged events/GroupItemQualityChanged
local scheme, quality
common.RegisterEventHandler(function() scheme = loot.GetLootScheme() end, "EVENT_GROUP_LOOT_SCHEME_CHANGED")
common.RegisterEventHandler(function() quality = loot.GetMinItemQualityForLootScheme() end, "EVENT_GROUP_ITEM_QUALITY_CHANGED")
loot.SetLootScheme(LOOT_SCHEME_TYPE_FREE_FOR_ALL)
loot.SetLootScheme(LOOT_SCHEME_TYPE_MASTER)
assert(scheme == LOOT_SCHEME_TYPE_MASTER)
loot.SetMinItemQualityForLootScheme(ITEM_QUALITY_COMMON)
loot.SetMinItemQualityForLootScheme(ITEM_QUALITY_RARE)
assert(quality == ITEM_QUALITY_RARE)
