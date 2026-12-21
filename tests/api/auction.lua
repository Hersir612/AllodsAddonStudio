-- case auction.trade default+step+step+step+step functions/AuctionGetProperties functions/AuctionSearch functions/AuctionGetAuctionInfo functions/AuctionIsSearchInProgress functions/AuctionGetAuctionState functions/AuctionGetAuctionsPage functions/AuctionGetAuctionsPageCount functions/AuctionGetAuctionsCount functions/AuctionGetAuctions functions/AuctionBid functions/AuctionBuyout events/AuctionProperties events/AuctionSearchResult events/AuctionBidResult enums/AuctionDescriptorParticipationStatus enums/AuctionGetParamsResultMsgStatus enums/AuctionSearchResultMsgResult enums/AuctionBidResultMsgResult
local props, search, bid, rich, cheap, standing
common.RegisterEventHandler(function(p) props = p end, 'EVENT_AUCTION_PROPERTIES')
common.RegisterEventHandler(function(p)
    assert(not auction.IsSearchInProgress())
    search = p
end, 'EVENT_AUCTION_SEARCH_RESULT')
common.RegisterEventHandler(function(p) bid = p end, 'EVENT_AUCTION_BID_RESULT')
assert(auction.GetProperties() == nil and not props)
auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
assert(auction.IsSearchInProgress() and not search)
auction.Search({name = userMods.ToWString("Not a lot")}, AUCTION_ORDERFIELD_NONE, false, 1)
local turn = 0
Global("AouiAfterStep", function()
    turn = turn + 1
    if turn == 1 then
        assert(props.sysResult == "ENUM_AuctionGetParamsResultMsgStatus_SUCCESS")
        assert(auction.GetProperties().bidStepInPercent > 0 and auction.GetProperties().searchPageSize > 0)
        assert(search.sysResult == "ENUM_AuctionSearchResultMsgResult_SUCCESS")
        assert(search.totalPagesCount == 1 and auction.GetAuctionsPageCount() == 1)
        assert(auction.GetAuctionsCount() == 2 and auction.GetAuctionsPage() == 1)
        local page = auction.GetAuctions()
        rich, cheap = page[0], page[1]
        assert(rich ~= cheap and not page[2])
        local lot = auction.GetAuctionInfo(rich)
        assert(lot.id == rich and apitype(lot.sellerName) == 'WString' and lot.timeLeftSeconds == 0)
        standing = lot.currentBid
        auction.Bid(rich, standing * 100)
        assert(auction.GetAuctionState(rich).bidInProgress and not bid)
    elseif turn == 2 then
        assert(bid.id == rich and bid.sysResult == "ENUM_AuctionBidResultMsgResult_NOMONEY")
        assert(not auction.GetAuctionState(rich).bidInProgress and auction.GetAuctionInfo(rich).currentBid == standing)
        auction.Bid(rich, standing * 2)
    elseif turn == 3 then
        assert(bid.id == rich and bid.sysResult == "ENUM_AuctionBidResultMsgResult_SUCCESS")
        local lot = auction.GetAuctionInfo(rich)
        assert(lot.currentBid == standing * 2 and lot.participationStatus == "ENUM_AuctionDescriptorParticipationStatus_WINNER")
        auction.Buyout(cheap)
        assert(auction.GetAuctionState(cheap).bidInProgress and not auction.GetAuctionState(cheap).discarded)
    else
        assert(bid.id == cheap and bid.sysResult == "ENUM_AuctionBidResultMsgResult_SUCCESS")
        assert(auction.GetAuctionState(cheap).discarded)
    end
end)

-- case auction.sale default+step+step+step functions/AuctionCreateForItem functions/AuctionIsCreationInProgress functions/AuctionGetItemForegroundLevel functions/AuctionCanCreateForItem functions/AuctionDiscard events/AuctionCreationResult events/AuctionDiscardResult enums/AuctionCreateResultMsg enums/AuctionDiscardResultMsgResult
local potion = avatar.GetInventoryItemId(0)
assert(auction.CanCreateForItem(potion) and auction.GetItemForegroundLevel(potion) == 40)
assert(not auction.CanCreateForItem(avatar.GetInventoryItemId(8)))
local created, discarded, id
common.RegisterEventHandler(function(p) created = p.sysResult end, "EVENT_AUCTION_CREATION_RESULT")
common.RegisterEventHandler(function(p) discarded = p end, "EVENT_AUCTION_DISCARD_RESULT")
auction.CreateForItem(potion, 0, 100, AUCTION_CREATETIME_HOURS24)
assert(not auction.IsCreationInProgress())
auction.CreateForItem(potion, 500, -1, AUCTION_CREATETIME_HOURS24)
auction.CreateForItem(potion, 600, -1, AUCTION_CREATETIME_HOURS24)
assert(auction.IsCreationInProgress() and not created)
local turn = 0
Global("AouiAfterStep", function()
    turn = turn + 1
    if turn == 1 then
        assert(not auction.IsCreationInProgress() and created == "ENUM_AuctionCreateResultMsgResult_SUCCESS")
        auction.Search({onlyMyAuctions = true}, AUCTION_ORDERFIELD_NONE, true, 1)
    elseif turn == 2 then
        assert(auction.GetAuctionsCount() == 1)
        id = auction.GetAuctions()[0]
        local lot = auction.GetAuctionInfo(id)
        assert(lot.startPrice == 500 and lot.buyoutPrice == 0)
        auction.Discard(id)
        assert(not discarded and auction.GetAuctionState(id).discardInProgress)
    else
        assert(discarded.id == id and discarded.sysResult == "ENUM_AuctionDiscardResultMsgResult_SUCCESS")
        assert(auction.GetAuctionState(id).discarded)
    end
end)

-- case auction.open auction+step+step9999+step+step functions/AuctionOpen functions/AuctionGetProperties types/AuctionId events/AuctionProperties enums/AuctionGetParamsResultMsgStatus
local replies = {}
common.RegisterEventHandler(function(p) replies[#replies+1] = p.sysResult end, 'EVENT_AUCTION_PROPERTIES')
assert(auction.GetProperties() == nil)
local turn = 0
Global("AouiAfterStep", function()
    turn = turn + 1
    if turn == 1 then
        assert(replies[1] == "ENUM_AuctionGetParamsResultMsgStatus_ERROR")
        assert(auction.GetProperties() == nil)
    elseif turn == 2 then
        assert(auction.GetProperties() == nil and #replies == 1)
    elseif turn == 3 then
        assert(auction.GetProperties() == nil and #replies == 1)
        local npc
        for _,id in pairs(avatar.GetUnitList()) do
            if userMods.FromWString(object.GetName(id)) == "Auctioneer" then npc = id end
        end
        avatar.StartInteract(npc)
        avatar.RequestInteractions()
        local houses = avatar.GetInteractorInfo().auctions
        assert(apitype(houses[2]) == 'AuctionId' and houses[1] ~= houses[2])
        local info = houses[2]:GetInfo()
        assert(apitype(info.name) == 'WString' and apitype(info.description) == 'WString' and apitype(info.image) == 'TextureId')
        auction.Open(houses[2])
        auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
    else
        assert(replies[2] == "ENUM_AuctionGetParamsResultMsgStatus_SUCCESS")
        assert(auction.GetAuctionsCount() == 1)
        local lot = auction.GetAuctionInfo(auction.GetAuctions()[0])
        assert(lot.timeLeftSeconds > 0 and lot.timeLeftSeconds <= 60)
        avatar.StopInteract()
        assert(auction.GetAuctionsCount() == 0 and not auction.GetAuctionInfo(lot.id))
    end
end)
