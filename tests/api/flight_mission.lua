-- case flight.chat default functions/MissionSetChatInputText functions/MissionSetChatInputArg functions/MissionSetChatInputType functions/MissionClearChatInput functions/MissionGetChatInputSimilarCommands
local w = userMods.ToWString
local all = mission.GetChatInputSimilarCommands(w(""))
assert(all[0].sysId == "party" and all[3] and all[4] == nil)
assert(mission.GetChatInputSimilarCommands(w("/invalid"))[0] == nil)
local matching = mission.GetChatInputSimilarCommands(w("/ги"))
assert(matching[0].sysId == "guild" and not matching[1] and apitype(matching[0].alias) == "WString")
mission.SetChatInputText(w("/guild here"), 0)
local old = mission.GetChatInput()
assert(old.hasPrefix and old.cmdName == w("guild") and old.cmdArg == w("here") and old.sysCmdType == "guild")
mission.SetChatInputArg(w("there"))
assert(mission.GetChatInput().cmdArg == w("there"))
mission.SetChatInputType("party")
local new = mission.GetChatInput()
assert(new.hasPrefix and new.sysCmdType == "party" and new.cmdName == all[0].alias)
assert(new.cmdArg == w("") and new.text == w(""))
mission.SetChatInputText(w("plain"), 0)
assert(not mission.GetChatInput().hasPrefix and mission.GetChatInput().text == w("plain"))
mission.ClearChatInput()
assert(mission.GetChatInput().text == w("") and mission.GetChatInput().cmdName == w(""))

-- case flight.history default functions/MissionSetChatInputHistoryMaxSize functions/MissionSetChatInputData functions/MissionSetChatInputPrevData functions/MissionSetChatInputNextData
local line = mainForm:GetChildChecked("EditLine", false)
local w = userMods.ToWString
mission.SetChatInputHistoryMaxSize(2)
for _, s in ipairs({"one", "two", "/party three"}) do
    line:SetText(w(s))
    mission.SetChatInputData(line)
end
assert(mission.GetChatInput().cmdArg == w("three"))
mission.SetChatInputPrevData(line)
assert(line:GetText() == w("/party three"))
mission.SetChatInputPrevData(line)
assert(line:GetText() == w("two") and mission.GetChatInput().text == w("two"))
mission.SetChatInputPrevData(line)
assert(line:GetText() == w("two"))
mission.SetChatInputNextData(line)
assert(line:GetText() == w("/party three") and mission.GetChatInput().hasPrefix)

-- case flight.account default functions/MissionGetMonthDaysCount functions/MissionGetUnstuckSpell functions/MissionGetWeakFactionBonus functions/MissionGetWeakFactionId types/TitleId
assert(mission.GetMonthDaysCount(2, 2000) == 29 and mission.GetMonthDaysCount(2, 1900) == 28)
assert(mission.GetMonthDaysCount(1, 2024) == 31 and mission.GetMonthDaysCount(4, 2024) == 30)
assert(apitype(mission.GetUnstuckSpell()) == "SpellId")
assert(apitype(mission.GetWeakFactionId()) == "FactionId" and mission.GetWeakFactionBonus().experienceFactor > 1)
local title = unit.GetPlayerRegalia(avatar.GetId(), ENUM_PLAYER_REGALIA_TITLE)
assert(apitype(title) == "TitleId" and apitype(title:GetInfo().name) == "WString")

-- case flight.logout default functions/MissionLogout functions/MissionCancelLogout events/AvatarLogoutCancelled
local cancelled = 0
common.RegisterEventHandler(function() cancelled = cancelled + 1 end, "EVENT_AVATAR_LOGOUT_CANCELLED")
mission.CancelLogout()
mission.Logout()
assert(cancelled == 0)
mission.CancelLogout()
mission.CancelLogout()
assert(cancelled == 1)

-- case flight.portraits default functions/MissionSetPortraitBackgroundTexture functions/MissionFreePortrait types/Portraits events/MissionFreePortraitSlot
local freed = {}
common.RegisterEventHandler(function(p) table.insert(freed, p.slot) end, "EVENT_MISSION_FREE_PORTRAIT_SLOT")
local me, other = avatar.GetId(), group.GetMembers()[2].id
mission.SetPortraitBackgroundTexture(3, false, mainForm, me)
mission.SetPortraitBackgroundTexture(3, false, mainForm, me)
mission.SetPortraitBackgroundTexture(15, true, mainForm, me)
assert(#freed == 0)
mission.SetPortraitBackgroundTexture(3, false, mainForm, other)
assert(#freed == 1 and freed[1] == 3)
mission.FreePortrait(3, false)
mission.SetPortraitBackgroundTexture(3, false, mainForm, me)
assert(#freed == 1)
assert(not pcall(mission.SetPortraitBackgroundTexture, 4, false, mainForm, me))
assert(not pcall(mission.FreePortrait, 16, true))

-- case flight.regalia vessel types/PortraitId types/BannerId
local me = avatar.GetId()
local portrait = unit.GetPlayerRegalia(me, ENUM_PLAYER_REGALIA_PORTRAIT)
local banner = unit.GetPlayerRegalia(me, ENUM_PLAYER_REGALIA_BANNER)
assert(apitype(portrait) == "PortraitId" and apitype(banner) == "BannerId")
local p, b = portrait:GetInfo(), banner:GetInfo()
assert(p.name == userMods.ToWString("Helmsman") and b.name == userMods.ToWString("Fleet"))
assert(apitype(p.description) == "WString" and apitype(b.description) == "WString")
assert(apitype(p.portrait) == "TextureId" and apitype(b.banner) == "TextureId" and p.portrait ~= b.banner)

-- case flight.lottery default functions/MissionGetLotteryInfo functions/MissionGetLotteryHistory functions/MissionRequestLotteryHistory
local l = mission.GetLotteryInfo()
assert(l.state == 2 and l.tickets[0] == 1204 and l.winners[0].key == 1205)
local r = l.lotteryResource
assert(r.maxWinners == 3 and apitype(r.ticketCounter) == "CurrencyId" and itemLib.GetName(r.ticketResource))
assert(r.prizes[0] == l.winners[0].value)
local before = mission.GetLotteryHistory()
assert(before[2] == nil and before[0].lotteryTime > before[1].lotteryTime and apitype(before[0].avatar) == "WString")
mission.RequestLotteryHistory()
local after = mission.GetLotteryHistory()
assert(after[0].avatar ~= before[0].avatar and after[1].avatar == before[0].avatar)
assert(after[2].prize == before[1].prize and after[0].lotteryResource.maxWinners == r.maxWinners)
local consolation = l.consolationPrizes[0]
assert(type(consolation.positions) == "number" and itemLib.GetName(consolation.prizes[0]))

-- case flight.login default functions/MissionGetLoginLotteryInfo functions/MissionLoginLotteryReceivePrizes
local login = mission.GetLoginLotteryInfo()
assert(apitype(login.comboCounter) == "CurrencyId")
assert(login.prizes[0].daysToReceive == 3 and login.prizes[1].daysToReceive == 7)
local reward = login.prizes[1]
assert(apitype(reward.counter) == "CurrencyId" and apitype(reward.prizes[0]) == "ItemId")
local claimed = mission.LoginLotteryReceivePrizes(reward.counter)
assert(claimed.comboCounter == login.comboCounter and claimed.prizes[1].counter == reward.counter)
assert(claimed.prizes[1].prizes[0] == reward.prizes[0])
