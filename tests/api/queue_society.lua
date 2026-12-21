-- case order.membership default functions/OrderGetMainPlayerOrder functions/OrderGetOrderInfo functions/OrderIsOrderAvailable functions/OrderGetOrdersList functions/OrderLeaveOrder functions/OrderGetOrderStats functions/OrderSetMainPlayerOrder events/OrderChanged events/AvailableOrdersChanged events/OrderCanVoteChanged
local updates, available, vote = 0, 0, {}
common.RegisterEventHandler(function() updates = updates+1 end, "EVENT_ORDER_CHANGED")
common.RegisterEventHandler(function() available = available+1 end, "EVENT_AVAILABLE_ORDERS_CHANGED")
common.RegisterEventHandler(function(p) table.insert(vote, p.canVote) end, "EVENT_ORDER_CAN_VOTE_CHANGED")
local n = order.GetMainPlayerOrder()
local info = order.GetOrderInfo(n)
assert(n == 1 and not order.IsOrderAvailable() and info.sysName == "Order_Storm")
assert(userMods.FromWString(order.GetOrdersList()[n]) == userMods.FromWString(info.name))
assert(not order.GetOrderInfo(2).isAvailable)
order.LeaveOrder()
assert(order.GetMainPlayerOrder() == nil and order.GetOrderStats() == nil and order.IsOrderAvailable())
order.SetMainPlayerOrder(2)
assert(order.GetMainPlayerOrder() == nil)
order.SetMainPlayerOrder(0)
assert(order.GetMainPlayerOrder() == 0 and updates == 2 and available == 2)
assert(vote[1] == false and vote[2] == true)

-- case order.ballot default functions/OrderRequestOrderInfo functions/OrderGetOrderStats functions/OrderGetBonusVoitingList functions/OrderGetMainPlayerVoteWeight functions/OrderGetMaxAvatarVotesCount functions/OrderCanVote functions/OrderGetOrderBonus functions/OrderGetVotedBonuses functions/OrderGetOrderBonusInfo functions/OrderSendBonusVotes events/OrderVoteAnswer events/OrderCanVoteChanged events/OrderInfoChanged
local result, changed, vote = nil, 0
common.RegisterEventHandler(function(p) result = p end, "EVENT_ORDER_VOTE_ANSWER")
common.RegisterEventHandler(function(p) vote = p.canVote end, "EVENT_ORDER_CAN_VOTE_CHANGED")
common.RegisterEventHandler(function() changed = changed+1 end, "EVENT_ORDER_INFO_CHANGED")
order.RequestOrderInfo()
assert(changed == 1 and order.GetOrderStats().orderTopPosition == 7)
local list = order.GetBonusVoitingList()
assert(order.GetMainPlayerVoteWeight() == 3 and order.GetMaxAvatarVotesCount() == 2)
assert(order.CanVote() and list[0].disabled and order.GetOrderBonus() == list[0].id)
assert(order.GetVotedBonuses()[0] == list[0].id)
local bonus = order.GetOrderBonusInfo(list[0].id)
assert(bonus.id == list[0].id and apitype(bonus.image) == "TextureId")
order.SendBonusVotes({list[0].id})
assert(result.isOk == false and type(result.result) == "string" and order.CanVote())
order.SendBonusVotes({list[1].id, list[2].id})
assert(result.isOk and not order.CanVote() and vote == false and changed == 2)
assert(order.GetBonusVoitingList()[1].voteCount == list[1].voteCount+3)

-- case order.standings default functions/OrderRequestRatingAchivements functions/OrderGetRatingSections functions/OrderRequestPrestigeAchivements functions/OrderGetPrestigeSections functions/OrderGetAchievements functions/OrderGetPreviousAchievementTop functions/OrderGetSeasonStartDate functions/OrderGetBattleEvents events/OrderAchievementsChanged
local count = 0
common.RegisterEventHandler(function() count = count+1 end, "EVENT_ORDER_ACHIEVEMENTS_CHANGED")
order.RequestRatingAchivements()
assert(count == 1 and order.GetRatingSections()[0].raitingEventId)
order.RequestPrestigeAchivements()
local key = order.GetPrestigeSections()[0].raitingEventId
local top = order.GetAchievements(key)
assert(count == 2 and top.mainPlayerAchievement == 1240 and top[2].isMainPlayer)
assert(order.GetPreviousAchievementTop(key).achievement == 9800)
local day = order.GetSeasonStartDate()
assert(day.d == 3 and day.m == 8 and day.y == 2026 and day.sysMonth == "ENUM_Month_August")
local events = order.GetBattleEvents()
assert(type(events.trainingEvent) == "number" and type(events.ratingEvent) == "number" and events.trainingEvent ~= events.ratingEvent)

-- case calendar.rules default types/QuestLocation types/RuleId functions/RulesGetEvents functions/RulesGetEventInfo functions/RulesGetEventBySysName functions/RulesGetEventByRuleId functions/RulesGetEventCounter functions/RulesGetEventTimeIntervals functions/RulesGetNotificationInfo functions/RulesGetZonesMaps
local list = rules.GetEvents()
local id, hidden = list[0], rules.GetEvents(true)[3]
assert(list[3] == nil and hidden)
local secret = rules.GetEventInfo(hidden)
assert(rules.GetEventBySysName(secret.sysName) == nil and rules.GetEventBySysName(secret.sysName, true) == hidden)
local info = rules.GetEventInfo(id)
assert(info.id == id and info.isActive and info.rating == 3 and info.reward.money == 5000)
assert(apitype(info.resourceId) == "RuleId" and rules.GetEventByRuleId(info.resourceId) == id)
local res = info.resourceId:GetInfo()
assert(res.sysName ~= "" and type(res.sysName) == "string" and apitype(res.description) == "WString")
local loc = info.location
assert(loc.zonesMapId == info.zonesMapId and loc.position.posX == 1180 and not loc.isIndoor and loc.radius == nil)
local count = rules.GetEventCounter(id)
assert(count.value == 4 and count.limit == 10)
local times = rules.GetEventTimeIntervals(id)
assert(times[0].daily.start.hour == 18 and times[0].daily.finish.hour == 20 and times[0].daily.durationMs == 7200000)
assert(times[1].weekly and times[1].daily == nil)
local note = rules.GetNotificationInfo(id)
assert(note.type == ENUM_RuleNotificationType_Chest and note.sysType == "ENUM_RuleNotificationType_Chest")
assert(type(rules.GetZonesMaps()[0]) == "number")

-- case calendar.billing default types/BillingBonusId enums/MsgGetBonusListResultResult functions/RulesBillingInfoGetBonuses functions/RulesBillingInfoGetBonusInfo functions/RulesBillingInfoUpdate events/BillingInfoBonusStatusChanged
local id, status = rules.BillingInfoGetBonuses()[0]
assert(apitype(id) == "BillingBonusId")
local bonus = rules.BillingInfoGetBonusInfo(id)
assert(bonus.bonusPercent == 15 and not bonus.isSinglePayment and bonus.limitUnused == nil)
common.RegisterEventHandler(function(p) status = p.status end, "EVENT_BILLINGINFO_BONUS_STATUS_CHANGED")
rules.BillingInfoUpdate()
assert(status == "ENUM_MsgGetBonusListResultResult_Success")
assert(rules.BillingInfoGetBonusInfo(id).limitUnused == bonus.limitTotal)

-- case calendar.lamp default types/WishmasterResourceId functions/RulesGetWishmaster functions/RulesWishmasterRollMultiplying events/WishmasterMultiplying
local lamp = rules.GetWishmaster()[0]
assert(lamp.paymentMultiplier == 1.5 and lamp.bonusPaymentLimit == 5000)
local item = rules.GetWishmasterMultiplyingInfos()[0]
assert(apitype(item.resourceId) == "WishmasterResourceId")
local changed
common.RegisterEventHandler(function(p) changed = p.resourceId end, "EVENT_WISHMASTER_MULTIPLYING")
rules.WishmasterRollMultiplying(item.resourceId)
local after = rules.GetWishmasterMultiplyingInfos()[0]
assert(changed == item.resourceId and after.stepsLeft == item.stepsLeft-1)
assert(after.currentBonusValue == item.currentBonusValue * (after.isPreviousStepSuccess and item.stepMultiplier or 1))

-- case mentor.subjects default functions/MentorGetManagerInfo functions/MentorGetApprentices functions/MentorGetPlayerInfo functions/MentorGetPlayerReward
local me = mentor.GetManagerInfo()
local pupils = mentor.GetApprentices(me.mentorId)
local near = mentor.GetPlayerInfo(pupils[0])
assert(near.id == pupils[0] and near.isOnline and near.playerId ~= near.id and near.mentorId == me.mentorId)
assert(near.offlineInfo.startTime.overallMs == 1786000000000)
local far = mentor.GetPlayerInfo(pupils[1])
assert(not far.isOnline and far.playerId == nil and far.offlineInfo.level == 12)
local pay = mentor.GetPlayerReward(pupils[0])
assert(pay.realMoney == 2400 and pay.moneyPercent == 10 and pay.items[0].realCount == 3)
assert(itemLib.GetItemInfo(pay.items[0].itemId).sysName == "Item_HealingPotion")
assert(mentor.GetPlayerReward(me.mentorId) == nil)

-- case mentor.flags default functions/MentorGetManagerInfo functions/MentorSetMentorFlag functions/MentorSetMessage functions/MentorGetMessage functions/MentorGetCooldownsInfo functions/MentorGetPredictedCooldownsInfo functions/MentorGetApprentices functions/MentorRefuseApprentice events/MentorDataChanged events/MentorMessageChanged
local changed, writer = 0
common.RegisterEventHandler(function() changed = changed+1 end, "EVENT_MENTOR_DATA_CHANGED")
common.RegisterEventHandler(function(p) writer = p.mentorId end, "EVENT_MENTOR_MESSAGE_CHANGED")
local me = mentor.GetManagerInfo()
assert(me.mentorFlag and me.canBeMentor and not me.canBeApprentice)
mentor.SetMentorFlag(false)
mentor.SetMentorFlag(false)
assert(not mentor.GetManagerInfo().mentorFlag and changed == 1)
mentor.SetMessage(userMods.ToWString("Recruiting"))
assert(writer == me.mentorId and userMods.FromWString(mentor.GetMessage(writer)) == "Recruiting")
assert(mentor.GetCooldownsInfo().apprenticeRefuseRemainingMs == 600000)
assert(mentor.GetPredictedCooldownsInfo().mentorFlagRemainingMs == 1800000)
local pupil = mentor.GetApprentices(writer)[0]
mentor.RefuseApprentice(pupil)
assert(mentor.GetApprentices(writer)[0] == pupil)

-- case mentor.release queue functions/MentorGetManagerInfo functions/MentorSetApprenticeFlag functions/MentorGetApprentices functions/MentorRefuseApprentice functions/MentorGetPlayerInfo functions/MentorRefuseMentor events/MentorApprenticeRemoved events/MentorPlayerInfoChanged events/ApprenticeMentorChanged
local removed, player, teacher = nil, nil, 0
common.RegisterEventHandler(function(p) removed = p end, "EVENT_MENTOR_APPRENTICE_REMOVED")
common.RegisterEventHandler(function(p) player = p.mentorPlayerId end, "EVENT_MENTOR_PLAYER_INFO_CHANGED")
common.RegisterEventHandler(function() teacher = teacher+1 end, "EVENT_APPRENTICE_MENTOR_CHANGED")
local me = mentor.GetManagerInfo()
mentor.SetApprenticeFlag(true)
assert(mentor.GetManagerInfo().apprenticeFlag and me.apprenticeMentorId)
local student = mentor.GetApprentices(me.mentorId)[0]
mentor.RefuseApprentice(student)
assert(removed.mentorId == me.mentorId and removed.mentorPlayerId == student and player == student)
assert(mentor.GetPlayerInfo(student).mentorId == nil)
mentor.RefuseMentor()
assert(teacher == 1 and mentor.GetManagerInfo().apprenticeMentorId == nil)

-- case family.distant default functions/FamilyIsExist functions/FamilyGetSpouseId functions/FamilyGetSpouseName functions/FamilyIsSpouse functions/FamilyGetSpellInfo
local me = avatar.GetId()
assert(family.IsExist(me) and family.GetSpouseId(me) == nil)
local name = family.GetSpouseName(me)
assert(userMods.FromWString(name) == "Милана" and family.IsSpouse(name))
assert(not family.IsExist(avatar.GetTarget()) and family.GetSpouseName(avatar.GetTarget()) == nil)
local progress
for _, spell in pairs(avatar.GetSpellBook()) do
    if userMods.FromWString(spell:GetInfo().name) == "Клич" then progress = family.GetSpellInfo(spell) end
end
assert(progress.level == 3 and progress.experience == 4200 and progress.nextLevelExperience == 6500)

-- case family.near queue functions/FamilyGetSpouseId functions/FamilyIsSpouse functions/FamilyGetSpouseName
local me = avatar.GetId()
local partner = family.GetSpouseId(me)
assert(partner == group.GetMembers()[2].id and family.IsSpouse(partner) and not family.IsSpouse(me))
assert(family.GetSpouseId(partner) == me and userMods.FromWString(family.GetSpouseName(partner)) == "Alex")
