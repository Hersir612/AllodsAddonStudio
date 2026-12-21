-- Each request waits for its own confirmation from the test.
Global("Copy", {completed = 0})
local values = {}
local item = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT)
for _, stat in ipairs(itemLib.GetBonus(item).specStats) do
    values[stat.type] = stat.value
end
local order = {ENUM_SpecialStatType_Defence, ENUM_SpecialStatType_Offence}
local function request()
    local kind = order[Copy.completed + 1]
    if not kind then return end
    Copy.pending = kind
    common.SendEvent("SCRIPT_APPLY", {kind = kind, value = values[kind]})
end
common.RegisterEventHandler(function(p)
    if not Copy.pending or p.kind ~= Copy.pending then return end
    Copy.pending = nil
    Copy.completed = Copy.completed + 1
    request()
end, "SCRIPT_CONFIRMED")
request()
