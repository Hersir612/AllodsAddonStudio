-- case common.types default functions/CommonGetApiType functions/Apitype functions/CommonIsWidget functions/CommonCreateValuedObject types/TypeValuedObject widgets/FactoryCache
local w = userMods.ToWString
assert(common.GetApiType(nil) == "nil")
for _, value in ipairs{true, 23, "s", {}, function() end} do
    assert(common.GetApiType(value) == type(value) and not common.IsWidget(value))
end
local v = common.CreateValuedText{format="<html>hello</html>"}
local obj = common.CreateValuedObject(v, {})
assert(common.GetApiType(v) == "ValuedText" and common.GetApiType(obj) == "ValuedObjectLua")
assert(obj:GetText() == w("hello") and common.GetApiType(w("x")) == "WString")
assert(common.IsWidget(mainForm) and common.GetApiType(mainForm) == "FormSafe")
assert(not common.IsWidget(obj) and not common.IsWidget(v))
local cache = mainForm:GetFactoryCache()
assert(apitype(cache) == "FactoryCacheSafe" and not common.IsWidget(cache))
local again = mainForm:GetFactoryCache()
assert(cache:GetId() == again:GetId() and cache:GetInstanceId() == again:GetInstanceId())
assert(not cache:IsEqual(cache) and not cache:IsEqual(again) and cache ~= again)
assert(cache:IsValid() and cache.Show == nil and cache.DestroyWidget == nil)
local fake = setmetatable({}, {apitype="WString"})
assert(apitype(fake) == "table" and common.GetApiType(fake) == "table")

-- case common.addon default functions/CommonGetAddonName functions/CommonGetAddonSysName functions/CommonGetAddonInfo functions/CommonGetAddonMainForm
local sys = common.GetAddonSysName()
local info = common.GetAddonInfo(sys)
assert(common.GetAddonInfo("UserAddon/Missing_Aoui") == false)
assert(common.GetAddonMainForm("UserAddon/Missing_Aoui") == nil)
assert(info.sysName == sys and info.rawSysName == common.GetAddonName())
assert(info.userAddon and info.managed and info.autoStart == false and info.useCommonScripts == false)
assert(info.state == ADDON_STATE_LOADED and type(info.state) == "number")
for _, key in ipairs{"name", "description", "license", "sourceUrl", "supportUrl"} do
    assert(apitype(info[key]) == "WString", key)
end
assert(type(info.version) == "string" and type(info.author) == "string")
assert(type(info.apiVersion) == "number" and type(info.buildTime) == "number")
assert(common.GetAddonMainForm(sys) == mainForm)

-- case common.config default functions/UserModsSetGlobalConfigSection functions/UserModsSetAvatarConfigSection functions/UserModsGetGlobalConfigSection functions/UserModsGetAvatarConfigSection
local mods = userMods
for _, pair in ipairs{{mods.SetGlobalConfigSection, mods.GetGlobalConfigSection},
                       {mods.SetAvatarConfigSection, mods.GetAvatarConfigSection}} do
    local save, load = pair[1], pair[2]
    local key = "aoui_config"
    assert(select("#", save(key, {visible=false, font="Mono", sizes={12, 14}})) == 0)
    local cfg = load(key)
    assert(cfg.visible == false and cfg.font == "Mono" and cfg.sizes[2] == 14)
    save(key, {scale=0.25})
    assert(load(key).scale == 0.25 and load(key).sizes == nil)
    assert(not pcall(save, key, true) and not pcall(save, key, "wrong"))
    assert(load(key).scale == 0.25)
    save(key, nil)
    assert(load(key) == nil and select("#", load(key)) == 1)
end

-- case common.scriptconfig default functions/CommonGetScriptCfgVar
assert(common.GetScriptCfgVar("show_tutorial") == true)
assert(common.GetScriptCfgVar("chat_size") == 14 and common.GetScriptCfgVar("ui_scale") == 1.25)
assert(common.GetScriptCfgVar("locale") == "ru")
assert(common.GetScriptCfgVar("AouiMissingVar") == nil and select("#", common.GetScriptCfgVar("AouiMissingVar")) == 1)

-- case common.logs default functions/CommonLogInfo functions/CommonLogWarning functions/CommonLogError functions/UserModsSendSelfChatMessage
local w = userMods.ToWString
for _, log in ipairs{common.LogInfo, common.LogWarning, common.LogError} do
    assert(select("#", log("common", "left", w("middle"), "right")) == 0)
end
assert(select("#", userMods.SendSelfChatMessage(w("default"))) == 0)
for _, channel in ipairs{"message", "notice", "warning", "error"} do
    assert(select("#", userMods.SendSelfChatMessage(w("private"), channel)) == 0)
end

-- case common.locale default functions/CommonGetLocale functions/CommonGetLocaleList functions/CommonSetLocale functions/CommonIsCapsLockEnabled functions/CommonIsKeyEnabled functions/CommonGetClientArch
local arch = common.GetClientArch()
assert(type(arch) == "number" and (arch == CLIENT_ARCH_WIN32 or arch == CLIENT_ARCH_WIN64))
assert(type(common.IsCapsLockEnabled()) == "boolean" and type(common.IsKeyEnabled(65)) == "boolean")
local locales = common.GetLocaleList()
assert(locales[0] == nil and type(locales[1]) == "string")
for index, name in ipairs(locales) do
    common.SetLocale(name)
    assert(common.GetLocale() == name)
    common.SetLocale(index)
    assert(common.GetLocale() == name)
end

-- case common.screen default functions/CommonGetPosConverterParams functions/CommonIsUIRenderEnabled functions/CommonEnableUIRender functions/CommonGetCSSList
local p = common.GetPosConverterParams()
assert(p.fullVirtualSizeX >= p.referenceVirtualSizeX and p.fullVirtualSizeY >= p.referenceVirtualSizeY)
assert(p.realSizeX > 0 and p.realSizeY > 0 and p.referenceVirtualSizeX > 0 and p.referenceVirtualSizeY > 0)
local before = common.IsUIRenderEnabled()
assert(type(before) == "boolean")
common.EnableUIRender(not before)
assert(common.IsUIRenderEnabled() ~= before)
common.EnableUIRender(before)
assert(common.IsUIRenderEnabled() == before)
local css = common.GetCSSList()
assert(type(css) == "table" and css[0] == nil)
for _, name in ipairs(css) do assert(apitype(name) == "WString") end
assert(next(common.GetCSSList("aoui_missing_style")) == nil)

-- case common.clock default functions/CommonGetDateTimeFromMs functions/CommonGetMsFromDateTime functions/CommonGetLocalDateTimeMs functions/CommonGetLocalDateTime functions/CommonGetMks types/LuaFullDateTime
local from, to = common.GetDateTimeFromMs, common.GetMsFromDateTime
assert(to{y=1970, m=1, d=1} == 0)
local leap = to{y=2024, m=2, d=29, h=23, min=59, s=59, ms=999}
local t = from(leap)
assert(t.overallMs == leap and t.y == 2024 and t.m == 2 and t.d == 29)
assert(t.h == 23 and t.min == 59 and t.s == 59 and t.ms == 999)
assert(t.month == ENUM_Month_February and t.sysMonth == "ENUM_Month_February")
assert(t.wday >= 1 and t.wday <= 7 and from(leap+1).d == 1 and from(leap+1).m == 3)
assert(to(t) == leap and to(common.GetLocalDateTime()) == common.GetLocalDateTimeMs())
local us = common.GetMks()
assert(type(us) == "number" and us % 1 == 0 and common.GetMks() >= us)

-- case common.random default functions/CommonGetRandInt functions/CommonGetRandFloat
assert(common.GetRandInt(-7, -7) == -7 and common.GetRandFloat(1.25, 1.25) == 1.25)
for i=1,32 do
    local n = common.GetRandInt(-6, 8)
    local f = common.GetRandFloat(-1.5, 0.5)
    assert(n % 1 == 0 and n >= -6 and n <= 8 and f >= -1.5 and f <= 0.5)
end

-- case common.filters default functions/CommonIsAvatarNameValid functions/CommonIsTextFiltered functions/CommonIsFatalityPhraseFiltered functions/CommonGetFatalityPhraseLimits functions/EscapeWString
local w = userMods.ToWString
assert(common.IsAvatarNameValid(w("Sasha")) and not common.IsAvatarNameValid(w("")))
assert(type(common.IsTextFiltered(w("text"))) == "boolean")
local limits = common.GetFatalityPhraseLimits()
assert(limits.maxLength >= limits.minLength and limits.minLength >= 0)
local filter = common.IsFatalityPhraseFiltered(w("text"))
assert(type(filter.filtered) == "boolean" and (filter.reason == nil or type(filter.reason) == "table"))
assert(common.EscapeWString(w("<a>&")) == w("&lt;a&gt;&amp;"))

-- case common.goals default functions/CommonGetAllodsGoals functions/CommonGetAllodsGoalsOnLoadingScreen types/GoalId
local rows, active = common.GetAllodsGoals(), common.GetAllodsGoalsOnLoadingScreen()
assert(rows[0].state == 2 and rows[1].state == 1 and rows[2] == nil)
assert(active[0] == nil and #active == 1 and active[1] == rows[1].goalId)
assert(apitype(active[1]) == "GoalId")
local info = active[1]:GetInfo()
assert(#info.stages == 2 and info.stages[0] == nil and apitype(info.title) == "WString")
for i, id in ipairs(info.stages) do
    assert(rows[1].stages[i-1].goalId == id and next(id:GetInfo().stages) == nil)
end

-- case common.stats default functions/CommonGetSpecialStatInfo functions/CommonIsEqualStats functions/UserModsGetResourcePersistentId functions/CommonGetResourceFromIntId
local stat = avatar.GetSpecialStats()[1]
local info = common.GetSpecialStatInfo(stat.id)
assert(info.name == stat.name and type(info.type) == "number" and info.type == stat.type)
assert(apitype(info.tooltipName) == "WString" and apitype(info.shortDescription) == "WString")
assert(common.IsEqualStats(stat.id, avatar.GetSpecialStats()[1].id))
local persistent = userMods.GetResourcePersistentId
local key = persistent(stat.id)
assert(#key == 32 and key:match("^[0-9A-F]+$") and key == persistent(avatar.GetSpecialStats()[1].id))
assert(key ~= persistent(common.GetAllodsGoals()[0].goalId))
assert(common.GetResourceFromIntId(2147483647) == nil and select("#",common.GetResourceFromIntId(2147483647)) == 1)

-- case common.managed default events/AddonLoadStateChanged functions/CommonGetStateManagedAddons functions/CommonStateLoadManagedAddon functions/CommonStateUnloadManagedAddon functions/CommonStateReloadManagedAddon
local name = "Castbar"
local function state()
    for _, row in ipairs(common.GetStateManagedAddons()) do
        if row.name == name then return row.state end
    end
end
local changes = {}
common.RegisterEventHandler(function(p)
    assert(p.name == name and p.isUserAddon == false and p.state == state())
    changes[#changes+1] = p.state
end, "EVENT_ADDON_LOAD_STATE_CHANGED")
assert(state() == ADDON_STATE_LOADED)
common.StateUnloadManagedAddon(name)
assert(state() == ADDON_STATE_NOT_LOADED and common.GetAddonMainForm(name) == false)
common.StateReloadManagedAddon(name)
assert(state() == ADDON_STATE_NOT_LOADED and #changes == 1 and changes[1] == state())
common.StateLoadManagedAddon(name)
assert(#changes == 2 and changes[2] == ADDON_STATE_LOADED)
assert(state() == ADDON_STATE_LOADED and common.IsWidget(common.GetAddonMainForm(name)))
assert(select("#", common.StateReloadManagedAddon(name)) == 0 and state() == ADDON_STATE_LOADED)

-- case common.groups default types/RelatedResources functions/CommonGetAddonRelatedTextGroup functions/CommonGetAddonRelatedWidgetGroup functions/CommonGetAddonRelatedTextureGroup functions/CommonGetAddonRelatedSoundGroup functions/CommonGetStateRelatedTextGroup functions/CommonGetStateRelatedWidgetGroup functions/CommonGetStateRelatedTextureGroup functions/CommonGetStateRelatedSoundGroup functions/CommonGetStateRelatedResourceGroup types/RelatedTextsLua types/RelatedWidgetsLua types/RelatedTexturesLua types/RelatedSoundsLua functions/RelatedTextsLuaHasText functions/RelatedTextsLuaGetList functions/RelatedTextsLuaGetText functions/RelatedWidgetsLuaHasWidget functions/RelatedWidgetsLuaGetList functions/RelatedWidgetsLuaGetWidget functions/RelatedTexturesLuaHasTexture functions/RelatedTexturesLuaGetList functions/RelatedTexturesLuaGetTexture functions/RelatedSoundsLuaHasSound functions/RelatedSoundsLuaGetList functions/RelatedSoundsLuaGetSound types/TypeWidgetDesc
for class, expected in pairs{Text="WString", Widget="WidgetDesc", Texture="TextureId", Sound="Sound2DId"} do
    for _, scope in ipairs{"Addon", "State"} do
        local get = common["Get"..scope.."Related"..class.."Group"]
        assert(get("Missing_Aoui", true) == nil)
        local group = get("ApiCoverage", false)
        assert(apitype(group) == "Related"..class.."sLua")
        local list = group:GetList()
        local key = "Coverage"..class
        assert(#list == 1 and list[0] == nil and list[1] == key)
        local has, item = group["Has"..class], group["Get"..class]
        assert(has(group, key) and not has(group, "Missing_Aoui"))
        assert(apitype(item(group, key)) == expected)
        if class == "Texture" then
            local ok, err = pcall(item, group, "Missing_Aoui")
            assert(not ok and err:find("Can't find related texture with key 'Missing_Aoui'", 1, true))
            local fallback = has(group, "Missing_Aoui") and "Missing_Aoui" or key
            assert(apitype(item(group, fallback)) == expected)
        else
            assert(item(group, "Missing_Aoui") == nil)
        end
    end
end
assert(common.GetStateRelatedResourceGroup("Missing_Aoui", true) == nil)

-- case common.sound default types/Sound2DId functions/CommonCreateSound functions/CommonCreateProlongedStateSound functions/CommonIsSoundEnabled functions/Sound2DLuaGetVolume functions/Sound2DLuaSetVolume functions/Sound2DLuaPlay functions/Sound2DLuaStop functions/Sound2DLuaSetMuted functions/Sound2DLuaIsMuted functions/Sound2DLuaIsPlaying functions/Sound2DLuaIsPaused functions/Sound2DLuaSetPaused
local id = common.GetAddonRelatedSoundGroup("ApiCoverage"):GetSound("CoverageSound")
assert(apitype(id) == "Sound2DId" and common.IsSoundEnabled())
local s = common.CreateSound(id)
assert(apitype(s) == "Sound2DLua" and not s:IsPlaying())
s:SetVolume(0.25)
s:Play()
s:SetMuted(true)
assert(s:IsPlaying() and s:IsMuted() and s:GetVolume() == 0.25)
s:SetPaused(true)
assert(s:IsPaused())
s:SetPaused(false)
s:SetMuted(false)
assert(s:IsPlaying() and not s:IsPaused() and not s:IsMuted())
s:Stop(true)
assert(not s:IsPlaying())
local a, b = common.CreateProlongedStateSound(id, 0), common.CreateProlongedStateSound(id, 20)
a:Play()
b:Play()
local nextSound = common.CreateProlongedStateSound(id, 0)
assert(not nextSound:IsPlaying() and not a:IsPlaying() and b:IsPlaying())
