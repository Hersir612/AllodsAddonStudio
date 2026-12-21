-- case av.currency merchant functions/CurrencyExchangeCalcBuyCost functions/CurrencyExchangeCalcSellCost functions/CurrencyExchangeCanBuy functions/CurrencyExchangeCanSell functions/CurrencyExchangeIsServiceActive
local c = currencyExchange
assert(c.IsServiceActive() == true)
local buy, sell = c.CalcBuyCost(4), c.CalcSellCost(4)
assert(buy == 4*c.CalcBuyRate() and sell == 4*c.CalcSellRate() and buy > sell)
assert(c.CanBuy(4,buy) and not c.CanBuy(4,0) and not c.CanBuy(0,0))
assert(c.CanSell(4,sell) and not c.CanSell(4,sell*100) and not c.CanSell(0,0))

-- case av.exchange default+step functions/InteractionCancelExchange functions/InteractionGetExchangeInvited functions/InteractionGetExchangeInviter functions/InteractionHasExchange functions/InteractionInviteToExchange functions/InteractionIsAvatarExchangeInviter functions/InteractionIsExchangeInInvitation functions/InteractionIsExchangeInProgress functions/InteractionRemoveExchangeItem events/ItemsExchangeStarted events/ItemsExchangeFinished events/ItemsExchangeStateChanged events/ItemsExchangeOfferItemsChanged events/ItemsExchangeError types/ItemsExchangeState enums/ExchangeResult
local x, me = interaction, avatar.GetId()
local started, finished, changed, offer, failure = 0, nil, 0
common.RegisterEventHandler(function() started = started+1 end, 'EVENT_ITEMS_EXCHANGE_STARTED')
common.RegisterEventHandler(function(p) finished = p.state end, 'EVENT_ITEMS_EXCHANGE_FINISHED')
common.RegisterEventHandler(function() changed = changed+1 end, 'EVENT_ITEMS_EXCHANGE_STATE_CHANGED')
common.RegisterEventHandler(function(p) offer = p.offerId end, 'EVENT_ITEMS_EXCHANGE_OFFER_ITEMS_CHANGED')
common.RegisterEventHandler(function(p) failure = p end, 'EVENT_ITEMS_EXCHANGE_ERROR')
assert(not currencyExchange.IsServiceActive() and not x.HasExchange())
assert(x.GetExchangeInviter() == nil and x.GetExchangeInvited() == nil)
local missing = userMods.ToWString("Нет такого")
x.InviteToExchange(missing)
assert(failure.inviter == object.GetName(me) and failure.invited == missing and not x.HasExchange())
assert(failure.error == 'ENUM_MsgStartExchangeResultResult_INVITEDAVATARNOTFOUND')
local name = userMods.ToWString("Лекарь")
x.InviteToExchange(name)
assert(x.HasExchange() and x.IsExchangeInInvitation() and x.IsAvatarExchangeInviter())
assert(not x.IsExchangeInProgress() and started == 1 and changed == 1)
Global("AouiAfterStep", function()
    assert(x.IsExchangeInProgress() and not x.IsExchangeInInvitation() and changed == 2)
    local mine, theirs = x.GetExchangeInviter(), x.GetExchangeInvited()
    assert(mine.playerId == me and mine.money == 0 and not mine.primaryConfirmed and not mine.finalConfirmed)
    assert(object.GetName(theirs.playerId) == name and theirs.money == 12500)
    assert(itemLib.GetItemInfo(theirs.items[1]).sysName == "ExchangeBoarChop")
    assert(mine.items[0] == avatar.GetInventoryItemId(0) and mine.items[3] == avatar.GetInventoryItemId(1))
    x.RemoveExchangeItem(0)
    assert(offer == me and x.GetExchangeInviter().items[0] == nil)
    assert(x.GetExchangeInviter().items[3] == mine.items[3] and avatar.GetInventoryItemId(0) == mine.items[0])
    x.CancelExchange()
    assert(finished == ItemsExchangeState_CANCELED and not x.HasExchange() and changed == 3)
    x.CancelExchange()
    assert(not x.IsExchangeInProgress() and x.GetExchangeInvited() == nil and changed == 3)
end)

-- case av.invited merchant+step events/ItemsExchangeInvited
local invited = 0
common.RegisterEventHandler(function() invited = invited+1 end, 'EVENT_ITEMS_EXCHANGE_INVITED')
Global("AouiAfterStep", function()
    assert(invited == 1 and interaction.HasExchange() and interaction.IsExchangeInInvitation())
    assert(not interaction.IsAvatarExchangeInviter() and not interaction.IsExchangeInProgress())
    interaction.CancelExchange()
    assert(not interaction.HasExchange())
end)

-- case av.premium default functions/PremiumLibGetBonusInfo functions/PremiumLibGetNextStage functions/PremiumLibGetStageInfo types/BuffId
local stage = premiumLib.GetInfo().stageNumber
assert(stage == 3 and premiumLib.GetNextStage() == stage+1)
local third = premiumLib.GetStageInfo(stage)
assert(userMods.FromWString(third.description) == 'Третья ступень.')
assert(third.buffs[0] == nil and #third.buffs == 2 and apitype(third.buffs[1]) == 'BuffId')
assert(third.buffs[1] ~= third.buffs[2] and apitype(third.buffs[1]:GetInfo().name) == 'WString')
assert(premiumLib.GetStageInfo(2).buffs == nil and premiumLib.GetStageInfo(0) == nil)
local extra = premiumLib.GetBonusInfo()
assert(extra.bonus == 2 and extra.removeTime.y > 2000)

-- case av.wheel default functions/WheelOfLootGetInfo functions/WheelOfLootRequestItems events/WheelOfLootItems
local a, b = wheelOfLoot.GetList()[0], wheelOfLoot.GetList()[1]
local login = wheelOfLoot.GetInfo(a)
assert(login.wheelId == 770001 and login.sysName == "Wheel_LoginEvent")
assert(login.lifeTime == 1787000600000 and login.price == 150 and login.rollsCount == 2)
assert(login.maxRollsCount == 5 and login.itemPriceId == avatar.GetInventoryItemId(0))
assert(login.isLoginEvent and not login.isManual and wheelOfLoot.GetInfo(b).isManual)
local result
common.RegisterEventHandler(function(p) result = p end, "EVENT_WHEELOFLOOT_ITEMS")
wheelOfLoot.RequestItems(0)
assert(not result)
wheelOfLoot.RequestItems(a)
assert(result.wheelId == a and type(result.slots[0]) == 'number' and type(result.prizes[0]) == 'number')
assert(result.slots[0] ~= result.prizes[0])
wheelOfLoot.RequestItems(b)
assert(result.wheelId == b and next(result.slots) == nil and next(result.prizes) == nil)
