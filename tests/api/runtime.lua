-- case globals.declare default functions/Global
assert(select("#", Global("AouiTestDeclared", nil)) == 0)
assert(AouiTestDeclared == nil)
AouiTestDeclared = {42}
assert(AouiTestDeclared[1] == 42)

-- case globals.constants default functions/GlobalConst functions/HasGlobalConst
assert(HasGlobalConst("AOUI_TEST_CONST") == false)
assert(select("#", GlobalConst("AOUI_TEST_CONST", -7)) == 0)
assert(HasGlobalConst("AOUI_TEST_CONST") and AOUI_TEST_CONST == -7)
assert(not pcall(GlobalConst, "AOUI_TEST_CONST", 10))
assert(not pcall(GlobalConst, "AOUI_TEST_FRACTION", 2.5))
assert(AOUI_TEST_CONST == -7 and not HasGlobalConst("AOUI_TEST_FRACTION"))

-- case avatar.identity default types/LuaApiTypes functions/AvatarGetId functions/AvatarGetUniqueId types/ObjectId types/UniqueId
local id, uid = avatar.GetId(), avatar.GetUniqueId()
assert(type(id) == "number" and id % 1 == 0 and object.IsExist(id))
assert(type(uid) == "userdata" and apitype(uid) == "UniqueId")
assert(avatar.GetId() == id and avatar.GetUniqueId() == uid)
assert(group.GetMembers()[1].uniqueId == uid)

-- case avatar.nearby default functions/AvatarGetUnitList functions/UnitGetFollowers
local all = avatar.GetUnitList()
local seen = {}
assert(#all > 0 and all[0] == nil)
for i,id in pairs(all) do
    assert(i >= 1 and i <= #all and id ~= avatar.GetId() and not seen[id])
    assert(type(id) == "number" and object.IsExist(id))
    seen[id] = true
end
local followers = unit.GetFollowers(avatar.GetId())
assert(type(followers) == "table" and followers[0] == nil)
for _,id in ipairs(followers) do assert(seen[id]) end
local invalid = unit.GetFollowers(-1)
assert(type(invalid) == "table" and next(invalid) == nil)

-- case resources.keys default types/ResourceId types/SpecialStatId functions/ResourceIdIsEqual functions/ResourceIdGetInstanceId functions/ResourceIdGetInfo functions/CommonGetIntIdFromResource functions/ResourceIdGetIntId
local id = avatar.GetSpecialStats()[1].id
local again = avatar.GetSpecialStats()[1].id
assert(type(id) == "userdata" and apitype(id) == "SpecialStatId")
assert(id:IsEqual(again) and isindexableudata(id))
assert(type(id:GetInfo()) == "table")
local key = id:GetInstanceId()
assert(type(key) == "userdata" and key == again:GetInstanceId())
assert(({[id] = 123})[again] == 123)
local number = id:GetIntId()
assert((number == nil or type(number) == "number") and number == common.GetIntIdFromResource(id))
assert(mainForm:IsEqual(mainForm) and mainForm:GetInstanceId() ~= key)

-- case config.scopes default functions/UserModsSetGlobalConfigSection functions/UserModsSetAvatarConfigSection functions/UserModsGetGlobalConfigSection functions/UserModsGetAvatarConfigSection
local key = "aoui-audit"
assert(userMods.GetAvatarConfigSection(key) == nil and userMods.GetGlobalConfigSection(key) == nil)
userMods.SetAvatarConfigSection(key, {a={b=41}})
userMods.SetGlobalConfigSection(key, {a={b=42}})
assert(userMods.GetAvatarConfigSection(key).a.b == 41)
assert(userMods.GetGlobalConfigSection(key).a.b == 42)

-- case enums.priority default enums/UIBuffPriority
assert(ENUM_UIBuffPriority_Low < ENUM_UIBuffPriority_Normal)
assert(ENUM_UIBuffPriority_Normal < ENUM_UIBuffPriority_Medium)
assert(ENUM_UIBuffPriority_Medium < ENUM_UIBuffPriority_High)
assert(ENUM_UIBuffPriority_High < ENUM_UIBuffPriority_Absolute)

-- case items.conditions default functions/ItemLibGetDressConditions functions/ItemLibGetDressToSlotConditions enums/DressResult
local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
local invalid = itemLib.GetDressConditions(bag[0])
assert(invalid.failedConditions.ENUM_DressResult_Undressable == true)
local good = itemLib.GetDressConditions(bag[3])
assert(good.sysFirstCondition == "ENUM_DressResult_Success" and next(good.failedConditions) == nil)
local wrong = itemLib.GetDressToSlotConditions(bag[3], DRESS_SLOT_MAINHAND)
assert(wrong.sysFirstCondition == "ENUM_DressResult_WrongSlot" and wrong.failedConditions[wrong.sysFirstCondition])
local ignored = itemLib.GetDressToSlotConditions(bag[3], DRESS_SLOT_MAINHAND, {wrong.sysFirstCondition})
assert(not ignored.failedConditions[wrong.sysFirstCondition])

-- case stats.regeneration default functions/AvatarGetHealthRegen functions/AvatarGetManaRegen
for _,stat in ipairs({avatar.GetHealthRegen(),avatar.GetManaRegen()}) do
    assert(type(stat) == "table" and stat.sysName == nil)
    assert(stat.tickMs > 0 and stat.tickMs % 1 == 0)
    assert(stat.effective == stat.base + stat.talents + stat.equipment + stat.buffs)
end

-- case debug.frames default functions/UserModsGetCallStack
local function readFrames(n)
    if n > 0 then
        local frames = readFrames(n-1)
        return frames
    end
    local frames = userMods.GetCallStack()
    return frames
end
local frames = readFrames(15)
assert(type(frames) == "table" and frames[0] == nil and #frames >= 16)
for _,line in ipairs(frames) do assert(type(line) == "string" and #line > 0) end

-- case unit.race default functions/UnitGetRace
local race = unit.GetRace(avatar.GetId())
assert(race.sysCreatureRace == "ENUM_CreatureRace_HUMANOID")
assert(type(race.creatureRace) == "number" and race.creatureRace == ENUM_CreatureRace_HUMANOID)
assert(race.sysCharacterRaceName == "Kanian" and apitype(race.characterRace) == "WString")

-- case unit.pools default functions/ObjectGetHealthInfo functions/ObjectGetManaInfo
local id = avatar.GetId()
local health = object.GetHealthInfo(id)
assert(health.isInvulnerable == false and health.limit > 0)
local mana = object.GetManaInfo(id)
assert(type(mana) == "table" and mana.isInvulnerable == nil)
for _, pool in ipairs({health, mana}) do
    assert(pool.value >= 0 and pool.value <= pool.limit)
    assert(pool.valuePercents >= 0 and pool.valuePercents <= 100)
end

-- case runtime.extensions default types/LuaApiRuntime
assert(type(bit) == "table" and type(math) == "table" and type(string) == "table")
assert(math.sign(-1) == -1 and math.sign(0) == 0 and math.sign(12) == 1)
assert(math.round(1.7) == 2 and math.round(1299, -2) == 1300)
assert(math.clamp(1, 2) == 2 and math.clamp(9, nil, 7) == 7)
assert(math.wrap(-1, 0, 3) == 2 and math.wrap(3, 0, 3) == 0)
local original = {[0]=false, t={}}
local copy = table.clone(original)
assert(copy ~= original and copy[0] == false and copy.t == original.t)
for _, key in ipairs({"getfenv","setfenv","load","loadfile","dofile","newproxy","ffi"}) do
    assert(rawget(_G, key) == nil, key)
end
assert(not pcall(function() AouiMissingGlobal = 1 end), "undeclared write")
