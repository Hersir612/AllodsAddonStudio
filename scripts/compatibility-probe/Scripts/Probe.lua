local sequence = 0
local function log(label, ...)
    sequence = sequence + 1
    LogInfo("AOUIPROBE\t" .. sequence .. "\t" .. label .. "\t" .. table.concat({...}, "\t"))
end

local function apiType(value)
    local ok, kind = pcall(apitype, value)
    return ok and kind or type(value)
end

local function pack(...)
    return {n = select("#", ...), ...}
end

local function valueText(value)
    local kind = type(value)
    if kind == "string" then
        return kind .. ":" .. string.format("%q", value)
    elseif kind == "number" or kind == "boolean" or kind == "nil" then
        return kind .. ":" .. tostring(value)
    end
    return kind .. ":" .. tostring(apiType(value))
end

local function recordCall(label, fn, ...)
    local result = pack(pcall(fn, ...))
    if not result[1] then
        log(label, "error", string.format("%q", tostring(result[2])))
        return
    end
    local fields = {"returns=" .. (result.n - 1)}
    for index = 2, result.n do
        fields[#fields + 1] = valueText(result[index])
    end
    log(label, unpack(fields))
    return result[2]
end

local function categoryProbe()
    local items = recordCall("inventory", avatar.GetInventoryItemIds) or {}
    local categorized, uncategorized
    for _, id in pairs(items) do
        local category = itemLib.GetCategory(id)
        if category and not categorized then
            local info = itemLib.GetCategoryInfo(category)
            if info and info.sysName then
                categorized = id
                log("category.reference", valueText(info.sysName), valueText(category))
                local actual = recordCall("category.categorized", itemLib.GetCategorySysName, id)
                log("category.comparison", tostring(actual == info.sysName), tostring(actual == category))
            end
        elseif not category and not uncategorized then
            uncategorized = id
            recordCall("category.uncategorized", itemLib.GetCategorySysName, id)
        end
        if categorized and uncategorized then
            break
        end
    end
    if not categorized then log("category.categorized", "unavailable") end
    if not uncategorized then log("category.uncategorized", "unavailable") end
    recordCall("category.invalid", itemLib.GetCategorySysName, nil)
end

local previousPet = {}
local function petEvent(name, params)
    params = params or {}
    local owner = params.playerId or avatar.GetId()
    local pet = unit.GetActivePet(owner)
    local fields = {}
    for key, value in pairs(params) do
        local rendered = type(value) == "number" and string.find(string.lower(key), "id", 1, true)
                             and "number:ObjectId" or valueText(value)
        fields[#fields + 1] = tostring(key) .. "=" .. rendered
    end
    table.sort(fields)
    log(name, owner == avatar.GetId() and "self" or "member",
        pet and "pet=present" or "pet=absent", tostring(previousPet[owner] ~= pet),
        table.concat(fields, ","))
    previousPet[owner] = pet
end

local function auctionEvent(name, params)
    params = params or {}
    local fields = {}
    for key, value in pairs(params) do
        local rendered = key == "id" and type(value) == "number" and "number:ObjectId" or valueText(value)
        fields[#fields + 1] = tostring(key) .. "=" .. rendered
    end
    table.sort(fields)
    log(name, unpack(fields))
    if name == "EVENT_AUCTION_PROPERTIES" then
        local properties = recordCall("auction.properties.after", auction.GetProperties)
        if properties then
            log("auction.properties.fields", valueText(properties.searchPageSize),
                valueText(properties.bidStepInPercent), valueText(properties.pawnFactorPercent))
        end
    elseif name == "EVENT_AUCTION_SEARCH_RESULT" then
        recordCall("auction.search.pending.after", auction.IsSearchInProgress)
        local lots = recordCall("auction.search.lots", auction.GetAuctions)
        if lots and lots[0] then
            local info = recordCall("auction.search.lot", auction.GetAuctionInfo, lots[0])
            if info then
                log("auction.lot.types", valueText(info.itemId), valueText(info.timeLeftSeconds),
                    valueText(info.timeLeft))
            end
        end
    end
end

for _, name in ipairs({
    "EVENT_ACTIVE_PET_CHANGED", "EVENT_ACTIVE_PET_EXIST_CHANGED",
    "EVENT_PARTY_MEMBER_ACTIVE_PET_CHANGED", "EVENT_RAID_MEMBER_ACTIVE_PET_CHANGED",
}) do
    local event = name
    recordCall("subscribe." .. event, common.RegisterEventHandler,
        function(params) petEvent(event, params) end, event)
end

for _, name in ipairs({
    "EVENT_AUCTION_PROPERTIES", "EVENT_AUCTION_SEARCH_RESULT", "EVENT_AUCTION_CREATION_RESULT",
    "EVENT_AUCTION_BID_RESULT", "EVENT_AUCTION_DISCARD_RESULT", "EVENT_AUCTION_UPDATE_RESULT",
}) do
    local event = name
    recordCall("subscribe." .. event, common.RegisterEventHandler,
        function(params) auctionEvent(event, params) end, event)
end

common.RegisterEventHandler(function()
    local npc = avatar.GetInteractorInfo()
    if not npc or not npc.isAuction or not npc.auctions or not npc.auctions[1] then
        return
    end
    recordCall("auction.open", auction.Open, npc.auctions[1])
    recordCall("auction.properties.open", auction.GetProperties)
    recordCall("auction.search", auction.Search, {}, AUCTION_ORDERFIELD_NONE, true, 1)
    recordCall("auction.search.pending", auction.IsSearchInProgress)
end, "EVENT_INTERACTION_STARTED")

common.DelayedCall(0, function()
    recordCall("api.version", common.GetApiVersion)
    categoryProbe()
    recordCall("auction.properties.first", auction.GetProperties)
    log("ready")
end)
