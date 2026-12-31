-- BindCastProbe 0.1.0. Only an armed reaction may issue one synchronous request.
local panel = mainForm:GetChildChecked("Probe", false)
local captions = common.GetAddonRelatedTextGroup("Captions")
local function child(name)
    return panel:GetChildChecked(name, false)
end
local heading, spellLine, stateLine = child("Heading"), child("Spell"), child("State")
local bindings, counts, logView = child("Bindings"), child("Counts"), child("Log")
local wide, plain = userMods.ToWString, userMods.FromWString
local blue = {r=0.09, g=0.23, b=0.40, a=1}
local green = {r=0.04, g=0.37, b=0.32, a=1}
local muted = {r=0.14, g=0.18, b=0.23, a=1}
panel:SetBackgroundColor({r=0.035, g=0.065, b=0.11, a=0.96})
for _, key in ipairs({"Previous", "Next", "Direct", "Pushing", "Mouse", "Cast", "Finish", "Reset"}) do
    local button = child(key)
    button:SetBackgroundColor(muted)
    button:GetChildChecked("Label", false):SetVal("title", captions:GetText(key))
end

local selected, attempt
local serial = 0
local history, totals = {}, {}
local function status(label)
    heading:SetVal("status", wide(label))
    for _, key in ipairs({"Direct", "Pushing", "Mouse"}) do
        child(key):SetBackgroundColor(attempt and attempt.route == key and green or blue)
    end
    child("Cast"):SetBackgroundColor(attempt and attempt.armed and attempt.route ~= "Direct" and green or muted)
end

local function report(label, details)
    local prefix = string.format("[BCP] #%d %.0f %s ", serial, common.GetAbsTimeMs(),
                                 attempt and attempt.route or "-")
    local line = prefix .. label .. (details and " " .. details or "")
    history[#history + 1] = line
    if #history > 4 then table.remove(history, 1) end
    logView:SetVal("entries", wide(table.concat(history, "\n")))
    userMods.SendSelfChatMessage(wide(line), "notice")
    common.LogInfo("common", line)
end

local function count(key)
    totals[key] = totals[key] + 1
    counts:SetVal(key, wide(tostring(totals[key])))
end

local function reset()
    selected, attempt, history = nil, nil, {}
    for _, key in ipairs({"reactions", "requests", "confirmed", "rejected"}) do
        totals[key] = 0
        counts:SetVal(key, wide("0"))
    end
    logView:SetVal("entries", wide(""))
    status("IDLE")
end

-- Both arrays returned by binding.GetBind are zero-based.
local function assigned(command)
    local info = binding.GetBind("mission_usermods", command)
    local choices = {}
    local i = 0
    while info and info.keys[i] do
        local combo, keys = info.keys[i], {}
        local j = 0
        while combo[j] do
            keys[#keys + 1] = plain(combo[j])
            j = j + 1
        end
        if #keys > 0 then choices[#choices + 1] = table.concat(keys, "+") end
        i = i + 1
    end
    if #choices == 0 then return captions:GetText("Unbound") end
    return wide(table.concat(choices, " / "))
end

local function refreshBindings()
    bindings:SetVal("first", assigned("usermods_01"))
    bindings:SetVal("second", assigned("usermods_02"))
end

local function finish(result, details)
    report(result, details)
    attempt = nil
    status(result)
end

local function bookAndIndex()
    local book = avatar.GetId() and avatar.GetSpellBook() or {}
    for i, id in ipairs(book) do
        if id == selected then return book, i end
    end
    if selected then
        selected = nil
        if attempt then finish("INCONCLUSIVE", "spell removed") end
    end
    return book
end

-- Eligibility does not cover the current action, cooldowns or target validity.
local function refresh()
    local book, index = bookAndIndex()
    if not index then
        spellLine:SetVal("spell", captions:GetText(#book == 0 and "Empty" or "Choose"))
        stateLine:SetVal("details", wide("-"))
        return
    end
    local info = spellLib.GetDescription(selected)
    if not info then
        selected = nil
        if attempt then finish("INCONCLUSIVE", "no description") end
        spellLine:SetVal("spell", captions:GetText("Choose"))
        stateLine:SetVal("details", wide("-"))
        return
    end
    spellLine:SetVal("spell", wide(index .. "/" .. #book .. "  " .. plain(info.name)
                                    .. "  [" .. info.sysName .. "]"))
    local state, cd = spellLib.GetState(selected), spellLib.GetCooldown(selected)
    local gcd, eligible = avatar.GetGlobalCooldown(), spellLib.CanRunAvatar(selected)
    local details = string.format("id=%s enabled=%s canRun=%s CD=%s ms GCD=%s ms",
        tostring(selected), tostring(state and state.enabled), tostring(eligible),
        tostring(cd and cd.remainingMs), tostring(gcd and gcd.remaining))
    stateLine:SetVal("details", wide(details))
    local ready = state and state.enabled and eligible and cd and cd.remainingMs == 0
                  and gcd and (gcd.remaining == 0 or cd.ignoreGlobalCooldown)
    return ready, details
end

local function choose(delta)
    if attempt then return end
    local book, index = bookAndIndex()
    if #book > 0 then
        index = index or (delta == 1 and 0 or 1)
        selected = book[(index + delta - 1) % #book + 1]
    end
    refresh()
    status(selected and "SELECTED" or "IDLE")
end

local function arm(route)
    if attempt then return end
    local ready, details = refresh()
    if not ready then
        status("NOT_READY")
        report("NOT_READY", details or "select spell")
        return
    end
    serial = serial + 1
    attempt = {route=route, id=selected, owner=avatar.GetId(), armed=true}
    status("ARMED / " .. route)
    report("ARMED", details)
end

local function activate(p)
    local current = attempt
    if not current or not current.armed or p.active == false then return end
    if current.route == "Direct" then
        if p.name ~= "usermods_01" then return end
    elseif p.name ~= "BCP_Cast" or p.sender ~= "Cast" then
        return
    end
    -- Disarm before updating the display or calling into the client. A button
    -- reaction alone cannot distinguish the physical mouse from a pushing bind.
    current.armed = false
    count("reactions")
    report("REACTION_RECEIVED", string.format("name=%s sender=%s active=%s count=%s kbFlags=%s",
        tostring(p.name), tostring(p.sender), tostring(p.active), tostring(p.count), tostring(p.kbFlags)))
    local ready, details = refresh()
    if current ~= attempt then return end
    if not ready or selected ~= current.id or avatar.GetId() ~= current.owner then
        finish("INCONCLUSIVE", "state changed")
        return
    end
    count("requests")
    status("REQUESTED")
    report("REQUESTED", "avatar.RunSpell " .. details)
    current.requested = true
    avatar.RunSpell(current.id)
end

local function matches(p, id)
    return attempt and attempt.requested and id == attempt.id and avatar.GetId() == attempt.owner
           and (not p.unitId or p.unitId == attempt.owner)
end

local function started(p)
    if not matches(p, p.spellId) or attempt.started then return end
    attempt.started = true
    report("CAST_STARTED", tostring(p.spellId))
    status("CAST_STARTED")
end

local function result(p)
    if not matches(p, p.spellId) or p.unitId ~= attempt.owner then return end
    if p.sysId == "ENUM_ACTION_RESULT_SPECIAL_LAUNCHED" then
        count("confirmed")
        finish("CAST_CONFIRMED", p.sysId)
    elseif p.sysId == "ENUM_ACTION_RESULT_SPECIAL_STARTED" then
        started(p)
    else
        report("SPECIAL", tostring(p.sysId))
    end
end

local function failed(p)
    if not matches(p, p.spellId) or p.unitId ~= attempt.owner then return end
    count("rejected")
    finish("REJECTED", "sysId=" .. tostring(p.sysId))
end

local function effect(p)
    if not matches(p, p.id) then return end
    report("EFFECT", "type=" .. tostring(p.effect) .. " remaining=" .. tostring(p.remaining))
    refresh()
end

local function closeAttempt()
    if not attempt then return end
    -- Only the operator can attest that a key was pressed but went unheard.
    finish(attempt.armed and "REACTION_MISSING" or "INCONCLUSIVE")
end

local function onButton(name, handler)
    common.RegisterReactionHandler(function(p)
        if p.active ~= false then handler() end
    end, "BCP_" .. name)
end

onButton("Previous", function() choose(-1) end)
onButton("Next", function() choose(1) end)
onButton("Direct", function() arm("Direct") end)
onButton("Pushing", function() arm("Pushing") end)
onButton("Mouse", function() arm("Mouse") end)
onButton("Finish", closeAttempt)
onButton("Reset", function() reset() refresh() end)
common.RegisterReactionHandler(activate, "usermods_01")
common.RegisterReactionHandler(activate, "BCP_Cast")
common.RegisterEventHandler(started, "EVENT_ACTION_PROGRESS_START")
common.RegisterEventHandler(result, "EVENT_ACTION_RESULT_SPECIAL_SPELL")
common.RegisterEventHandler(failed, "EVENT_ACTION_FAILED_SPELL")
common.RegisterEventHandler(effect, "EVENT_SPELLBOOK_ELEMENT_EFFECT")
common.RegisterEventHandler(refreshBindings, "EVENT_BINDING_CHANGED")
common.RegisterEventHandler(refresh, "EVENT_SPELLBOOK_CHANGED")
common.RegisterEventHandler(refresh, "EVENT_SECOND_TIMER")
common.RegisterEventHandler(function() reset() refresh() end, "EVENT_AVATAR_CREATED")
reset()
refreshBindings()
refresh()
