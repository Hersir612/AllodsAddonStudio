-- Run once in a test addon after entering the world. Enable the common log filter.
-- This only records types, comparisons and fixed examples, never IDs or paths.
local function probe(label, read)
    local ok, value = pcall(read)
    common.LogInfo("common", "API18 ", label, " ", ok and tostring(value) or "error")
end

local function kind(value)
    return type(value) .. "/" .. tostring(apitype(value))
end

probe("UniqueId", function() return kind(avatar.GetUniqueId()) end)
probe("UniqueId.GetInstanceId", function()
    local key = avatar.GetUniqueId():GetInstanceId()
    return kind(key) .. " hex=" .. tostring(string.match(tostring(key), "0x%x+") ~= nil)
end)
probe("avatar.GetBuildSwitchSpell", function() return kind(avatar.GetBuildSwitchSpell()) end)
probe("unit.GetSysRace", function() return kind(unit.GetSysRace(avatar.GetId())) end)
probe("CreatureRace.HUMANOID", function() return kind(ENUM_CreatureRace_HUMANOID) end)
probe("FormatInt", function()
    return userMods.FromWString(common.FormatInt(129876, "%dK5"))
end)
probe("FormatFloat", function()
    return userMods.FromWString(common.FormatFloat(129876, "%f3K5"))
end)
probe("friendly health", function()
    for _,member in pairs(group.GetMembers() or {}) do
        if member.id and member.id ~= avatar.GetId() and object.IsPlayer(member.id) then
            local hp = object.GetHealthInfo(member.id)
            if hp then
                return "value=" .. type(hp.value) .. " limit=" .. type(hp.limit)
            end
        end
    end
    return "no nearby party member"
end)
probe("item category", function()
    for _,id in pairs(containerLib.GetItems(ITEM_CONT_INVENTORY)) do
        local category = itemLib.GetCategory(id)
        if category then
            probe("ResourceId.GetPath", function() return kind(category:GetPath()) end)
            local sys = itemLib.GetCategorySysName(id)
            return kind(category) .. " vs " .. kind(sys) .. " equal=" .. tostring(sys == category)
        end
    end
    return "no item with a category"
end)
