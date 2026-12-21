-- case interaction.devices default functions/AvatarGetDeviceList functions/ObjectIsDevice functions/TransportGetDevices
local visible, ship = avatar.GetDeviceList(), unit.GetTransport(avatar.GetId())
assert(visible[0] == nil and visible[1] ~= nil)
local seen = {}
for position, id in pairs(visible) do
    assert(position >= 1 and position <= #visible and not seen[id] and object.IsDevice(id))
    assert(apitype(object.GetName(id)) == "WString")
    seen[id] = true
end
for _, id in ipairs(transport.GetDevices(ship)) do assert(seen[id]) end

-- case interaction.talk default functions/AvatarIsTalking functions/AvatarGetInterlocutor functions/AvatarStartInteract functions/AvatarStopInteract functions/AvatarRequestInteractions functions/AvatarGetInteractorInfo functions/AvatarIsInteractorTrainer functions/AvatarIsInteractorVendor functions/AvatarHasInteractorQuest functions/AvatarHasInteractorCue functions/AvatarGetInteractorCue functions/AvatarGetInteractorNextCues functions/AvatarSelectInteractorCue functions/AvatarReturnToStartCue functions/AvatarIsInteractorRootCue events/TalkStarted events/InteractionStarted events/TalkStopped
local vendor
for _,id in ipairs(avatar.GetUnitList()) do
    if object.GetName(id) == userMods.ToWString("Торговец Ждан") then vendor = id end
end
local received = {}
for _,event in ipairs({"EVENT_TALK_STARTED","EVENT_INTERACTION_STARTED","EVENT_TALK_STOPPED"}) do
    common.RegisterEventHandler(function() table.insert(received, event) end, event)
end
assert(vendor and not avatar.IsTalking() and avatar.GetInterlocutor() == nil)
assert(avatar.GetInteractorInfo() == nil and not avatar.HasInteractorCue())
avatar.StartInteract(vendor)
assert(avatar.IsTalking() and avatar.GetInterlocutor() == vendor and received[1] == "EVENT_TALK_STARTED")
avatar.RequestInteractions()
assert(received[2] == "EVENT_INTERACTION_STARTED")
local info = avatar.GetInteractorInfo()
assert(info.interactorId == vendor and info.isVendor and info.hasCues)
assert(avatar.IsInteractorVendor() and not avatar.IsInteractorTrainer() and avatar.HasInteractorQuest())
local first = avatar.GetInteractorCue()
assert(avatar.HasInteractorCue() and avatar.IsInteractorRootCue() and first.isSpecial == false)
assert(apitype(first.name) == "WString" and first.text == userMods.ToWString("Чего надо?"))
local replies = avatar.GetInteractorNextCues()
assert(replies[0].isSpecial and replies[0].data[0].money == 45000)
assert(replies[1].data[1].string ~= nil)
avatar.SelectInteractorCue(0)
assert(not avatar.IsInteractorRootCue() and avatar.GetInteractorCue().text == userMods.ToWString("Вот что есть."))
avatar.ReturnToStartCue()
assert(avatar.IsInteractorRootCue() and avatar.GetInteractorCue().text == first.text)
avatar.StopInteract()
assert(received[#received] == "EVENT_TALK_STOPPED" and not avatar.IsTalking())
assert(avatar.GetInterlocutor() == nil and avatar.GetInteractorCue() == nil)

-- case interaction.shelf default functions/AvatarRequestVendor functions/AvatarGetVendorList functions/AvatarGetSecondhandList functions/AvatarGetVendorBuyback functions/AvatarBuy functions/AvatarBuyToSlot events/VendorListUpdated
for _,id in ipairs(avatar.GetUnitList()) do
    if object.GetName(id) == userMods.ToWString("Торговец Ждан") then avatar.StartInteract(id) end
end
avatar.RequestInteractions()
assert(not next(avatar.GetVendorList()))
avatar.RequestVendor()
local shelf = avatar.GetVendorList()
assert(shelf[0].quantity == 5 and shelf[0].price == 300 and shelf[1].quantity == -1)
assert(shelf[0].alternativePrices[0].value == 3 and shelf[0].requiredAchievements[1].achievement == 50)
local used, back = avatar.GetSecondhandList(), avatar.GetVendorBuyback()
assert(used[0].isSecondhand and used[0].isBound and used[0].counter == 4 and back[0].isSecondhand == nil)
local changes = 0
common.RegisterEventHandler(function() changes = changes+1 end,"EVENT_VENDOR_LIST_UPDATED")
avatar.Buy(shelf[0].id,2)
assert(avatar.GetVendorList()[0].quantity == 3 and changes == 1)
avatar.Buy(shelf[0].id,9)
local occupied = avatar.GetInventoryItemId(12)
avatar.BuyToSlot(shelf[1].id,4,12)
assert(occupied and occupied == avatar.GetInventoryItemId(12) and changes == 1)
avatar.BuyToSlot(shelf[1].id,4,23)
assert(itemLib.GetStackInfo(avatar.GetInventoryItemId(23)).count == 4)
assert(avatar.GetVendorList()[1].quantity == -1 and changes == 2)

-- case interaction.teleport default functions/AvatarGetTeleportLocations functions/AvatarIsTeleportLocationValid functions/AvatarGetTeleportLocationInfo functions/AvatarGetInteractorTeleportLocations functions/AvatarGetInteractorCurrentLocations
local known = avatar.GetTeleportLocations()
assert(known[0] == nil and #known == 2 and avatar.IsTeleportLocationValid(known[1]))
local where = avatar.GetTeleportLocationInfo(known[1])
assert(where.name == userMods.ToWString("Новоград") and where.isHighPriority and where.maxLevel == 20)
assert(not next(avatar.GetInteractorTeleportLocations()))
for _,id in ipairs(avatar.GetUnitList()) do
    if object.GetName(id) == userMods.ToWString("Мастер телепорта Ирма") then avatar.StartInteract(id) end
end
avatar.RequestInteractions()
local offered = avatar.GetInteractorTeleportLocations()
assert(offered[0] == nil and #offered == 2 and offered[2] ~= known[2])
assert(avatar.GetInteractorCurrentLocation() == known[1])
