-- case progression.rates default functions/AvatarGetGlobalRates enums/GlobalScalerType
local rates, seen = avatar.GetGlobalRates(), {}
for i=0,10 do
    local rate = rates[i]
    if rate.isCustom then
        assert(rate.title == "Праздник" and type(rate.description) == "string")
        assert(rate.value == 2 and rate.type == nil and rate.sysType == nil)
    else
        assert(rate.isCustom == false and type(rate.type) == "number")
        assert(not seen[rate.sysType] and _G[rate.sysType] == rate.type)
        assert(rate.title == nil and rate.description == nil)
        seen[rate.sysType] = true
        if rate.sysType == "ENUM_GlobalScalerType_MobExp" then
            assert(rate.value == 1.5 and rate.remainingMs == 3600000)
        else
            assert(rate.value == 1 and rate.remainingMs == nil)
        end
    end
end
assert(rates[11] == nil)
for _, suffix in ipairs({"MobExp","Authority","QuestExp","Reputation","QuestLoot","AstralLoot",
                        "GoldAndTrashDrop","WorldDrop","QuestMoney","PersonalDrop"}) do
    assert(seen["ENUM_GlobalScalerType_"..suffix], suffix)
end

-- case progression.pools default functions/AvatarGetBonusPools enums/DevelopmentTrack
local pools, seen = avatar.GetBonusPools(), {}
for i=0,1 do
    local p = pools[i]
    assert(not seen[p.type] and p.type == _G[p.sysType])
    assert(p.left >= 0 and p.left <= p.total)
    seen[p.type] = true
end
assert(seen[ENUM_DevelopmentTrack_Experience] and seen[ENUM_DevelopmentTrack_Reputation])
assert(pools[2] == nil)
