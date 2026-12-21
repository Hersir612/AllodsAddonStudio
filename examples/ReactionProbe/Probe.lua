-- Keep the two reference buttons free of drag handlers.
local function button(name, text, color)
    local widget = mainForm:GetChildChecked(name, false)
    widget:SetBackgroundColor(color)
    widget:GetChildChecked("Label", false):SetVal("title", userMods.ToWString(text))
    return widget
end

button("Down", "1  DOWN", {r=0.08, g=0.24, b=0.52, a=1})
button("Up", "2  UP", {r=0.04, g=0.35, b=0.26, a=1})
local drag = button("Drag", "3  DRAG", {r=0.45, g=0.18, b=0.06, a=1})
local serial = 0

local function report(text)
    serial = serial + 1
    local line = string.format("[RP %d] %.0f %s", serial, common.GetLocalDateTimeMs(), text)
    userMods.SendSelfChatMessage(userMods.ToWString(line), "notice")
end

local function reaction(p)
    report(string.format("%s %s active=%s count=%s", tostring(p.name),
        tostring(p.sender), tostring(p.active), tostring(p.count)))
end
common.RegisterReactionHandler(reaction, "RP_Left")
common.RegisterReactionHandler(reaction, "RP_Right")
common.RegisterReactionHandler(reaction, "RP_Middle")

local source = drag:DNDRegisterGeneric(true)
local start
common.RegisterEventHandler(function(p)
    if p.srcId ~= source then return end
    start = {x=p.posX, y=p.posY, rect=drag:GetRealRect(), placement=drag:GetPlacementPlain()}
    drag:DNDConfirmPickAttempt()
    report("Drag PICK")
end, "EVENT_DND_PICK_ATTEMPT")
common.RegisterEventHandler(function(p)
    if not start or p.srcId ~= source or p.outside then return end
    local s, r = common.GetPosConverterParams(), start.rect
    local x = math.max(0, math.min(r.x1 + p.posX - start.x, s.realSizeX - (r.x2 - r.x1)))
    local y = math.max(0, math.min(r.y1 + p.posY - start.y, s.realSizeY - (r.y2 - r.y1)))
    drag:SetPlacementPlain({
        alignX=WIDGET_ALIGN_LOW, alignY=WIDGET_ALIGN_LOW,
        posX=x * s.fullVirtualSizeX / s.realSizeX,
        posY=y * s.fullVirtualSizeY / s.realSizeY,
    })
end, "EVENT_DND_DRAG_TO")
common.RegisterEventHandler(function(p)
    if not start or p.srcId ~= source then return end
    start = nil
    drag:DNDConfirmDropAttempt()
    report("Drag DROP")
end, "EVENT_DND_DROP_ATTEMPT")
common.RegisterEventHandler(function()
    if not start then return end
    drag:SetPlacementPlain(start.placement)
    start = nil
    report("Drag CANCEL")
end, "EVENT_DND_DRAG_CANCELLED")
