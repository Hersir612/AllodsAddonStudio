-- case av.loot default functions/AvatarCloseLootBag functions/LootCanSetLootScheme functions/LootSelectLootGroup types/LootGroupId events/LootselectorChanged events/LootBagOpenStateChanged
local variant, opened = 0, nil
common.RegisterEventHandler(function() variant = variant+1 end, 'EVENT_LOOTSELECTOR_CHANGED')
common.RegisterEventHandler(function(p) opened = p.customFilter end, 'EVENT_LOOT_BAG_OPEN_STATE_CHANGED')
assert(loot.CanSetLootScheme() == true and avatar.IsLootBagOpen())
avatar.CloseLootBag()
assert(opened == 0 and not avatar.IsLootBagOpen())
local all = loot.GetCommonInfo().allLoot
assert(apitype(all[0]) == 'LootGroupId' and apitype(all[0]:GetInfo().name) == 'WString')
assert(all[2] and all[3] == nil and loot.GetLootGroupPartInfo().lootGroup == all[0])
loot.SelectLootGroup(all[1])
assert(variant == 1 and loot.GetLootGroupPartInfo().lootGroup == all[1])
loot.SelectLootGroup(avatar.GetId())
assert(variant == 1 and loot.GetLootGroupPartInfo().lootGroup == all[1])

-- case av.rolls default+step functions/LootGetGreedNeedTimeRemainingMs functions/LootSelectGreedNeedForLoot functions/LootSelectWinnerForLoot functions/LootSwitchToGreedNeed events/LootForGreedNeed events/LootToDistribute events/GreedNeedSelected
local masters, greeds, chosen = {}, {}, nil
common.RegisterEventHandler(function(p) masters[#masters+1] = p end,'EVENT_LOOT_TO_DISTRIBUTE')
common.RegisterEventHandler(function(p) greeds[#greeds+1] = p end,'EVENT_LOOT_FOR_GREED_NEED')
common.RegisterEventHandler(function(p) chosen = p end,'EVENT_GREED_NEED_SELECTED')
local start = common.GetAbsTimeMs()
Global("AouiAfterStep",function()
    local elapsed = common.GetAbsTimeMs()-start
    assert(#masters == 2 and #greeds == 1 and greeds[1].count == 1)
    assert(itemLib.IsItem(masters[1].itemId) and itemLib.IsItem(greeds[1].itemId))
    assert(apitype(masters[1].looters[0]) == 'UniqueId' and masters[1].looters[2] and not masters[1].looters[3])
    local first, second, roll = masters[1].rollId, masters[2].rollId, greeds[1].rollId
    assert(loot.GetGreedNeedTimeRemainingMs(roll) == 12000-elapsed)
    loot.SelectGreedNeedForLoot(first, CHOICE_GREED_NEED_NEED)
    assert(not chosen)
    loot.SelectGreedNeedForLoot(roll, CHOICE_GREED_NEED_NEED)
    assert(chosen.rollId == roll and chosen.looterId == avatar.GetId())
    assert(chosen.looterName == object.GetName(avatar.GetId()) and chosen.choice == CHOICE_GREED_NEED_NEED)
    loot.SelectWinnerForLoot(first, group.GetMembers()[2].id)
    assert(loot.GetGreedNeedTimeRemainingMs(first) == 0)
    loot.SwitchToGreedNeed(second)
    loot.SwitchToGreedNeed(second)
    assert(#greeds == 2 and greeds[2].rollId == second)
    loot.SelectWinnerForLoot(second, group.GetMembers()[2].id)
    assert(loot.GetGreedNeedTimeRemainingMs(second) == 20000-elapsed)
end)
