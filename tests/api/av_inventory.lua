-- case av.pockets default functions/AvatarInventoryCanPlaceItemToSlot functions/AvatarInventoryGetBaseBagSlotCount functions/AvatarInventoryGetItemPocket functions/AvatarInventoryGetPocketIndexBySlot functions/AvatarInventoryGetPocketInfo functions/AvatarInventoryGetPocketsCount
local a, bag = avatar, containerLib.GetItems(ITEM_CONT_INVENTORY)
local base, size = a.InventoryGetBaseBagSlotCount(), containerLib.GetSize(ITEM_CONT_INVENTORY)
assert(base == 15 and a.InventoryGetPocketsCount() == 1)
local first = a.InventoryGetPocketInfo(0)
assert(first.firstIndex == base and first.size + base == size and a.InventoryGetPocketInfo(1) == nil)
assert(apitype(first.name) == 'WString' and apitype(first.description) == 'WString')
assert(a.InventoryGetItemPocket(bag[0]) == 0 and a.InventoryGetItemPocket(bag[7]) == -1)
for slot=0,size-1 do
    assert(a.InventoryGetPocketIndexBySlot(slot) == (slot < base and -1 or 0))
    assert(a.InventoryCanPlaceItemToSlot(bag[0],slot) == (slot >= base))
    assert(a.InventoryCanPlaceItemToSlot(bag[7],slot) == (slot < base))
end
assert(not a.InventoryCanPlaceItemToSlot(bag[0],size))

-- case av.stacks default functions/AvatarIsItemsStackable
local c, bag = containerLib, ITEM_CONT_INVENTORY
local from = c.GetItem(bag,0)
assert(not avatar.IsItemsStackable(from,c.GetItem(bag,1)))
c.MoveItem(from,bag,2,4)
local split = c.GetItem(bag,2)
assert(avatar.IsItemsStackable(from,split) and not avatar.IsItemsStackable(from,from))
assert(c.CheckMoveItem(split,bag,0,4))
c.MoveItem(split,bag,0,2)
assert(itemLib.GetStackInfo(from).count == 10 and itemLib.GetStackInfo(split).count == 2)
c.MoveItem(split,bag,0)
assert(c.GetItem(bag,2) == nil and itemLib.GetStackInfo(from).count == 12)
assert(not avatar.IsItemsStackable(split,from))

-- case av.use default functions/AvatarCheckCanUseItem functions/AvatarCheckCanUseItemOnPoint functions/AvatarUseItemOnPoint functions/AvatarUseItemOnItemAndTakeActions functions/AvatarUseItemOnMountAndTakeActions events/InventoryChanged
local a, b = avatar, containerLib.GetItems(ITEM_CONT_INVENTORY)
local point, changes = {posX=11,posY=42,posZ=1}, 0
common.RegisterEventHandler(function() changes=changes+1 end,'EVENT_INVENTORY_CHANGED')
assert(a.CheckCanUseItem(b[14],false) and not a.CheckCanUseItem(b[0],false))
assert(a.CheckCanUseItemOnPoint(b[14],point,false) and not a.CheckCanUseItemOnPoint(b[14],nil,false))
a.UseItemOnPoint(b[14],nil)
assert(changes == 0 and a.GetInventoryItemId(14) == b[14])
a.UseItemOnPoint(b[14],point)
assert(changes == 1 and not a.GetInventoryItemId(14))
a.UseItemOnItemAndTakeActions(b[6],b[7],2)
assert(changes == 2 and itemLib.GetStackInfo(b[6]).count == 4198)
a.UseItemOnMountAndTakeActions(b[29],a.GetId())
assert(changes == 2)
a.UseItemOnMountAndTakeActions(b[29],mount.GetMounts()[0])
assert(changes == 3 and itemLib.GetStackInfo(b[29]).count == 2)

-- case av.activation default functions/AvatarCanActivateItem functions/AvatarActivateItem functions/AvatarUseItemAndTakeActions
local a, b = avatar, containerLib.GetItems(ITEM_CONT_INVENTORY)
a.UseItemAndTakeActions(b[14])
assert(not a.GetInventoryItemId(14))
assert(a.CanActivateItem(b[7],b[29]) and not a.CanActivateItem(b[7],b[1]))
a.ActivateItem(b[7],b[1])
assert(itemLib.GetActivationInfo(b[7]).isInactive)
a.ActivateItem(b[7],b[29])
assert(not itemLib.GetActivationInfo(b[7]).isInactive and not a.CanActivateItem(b[7],b[29]))

-- case av.alternative merchant functions/AvatarCanActivateItemAlternative functions/AvatarActivateItemAlternative events/CurrencyValueChanged
local b = containerLib.GetItems(ITEM_CONT_INVENTORY)
local coins, marks = unpack(avatar.GetCurrencies())
assert(avatar.CanActivateItemAlternative(b[5],coins) and avatar.CanActivateItemAlternative(b[5],marks))
local delta = {}
common.RegisterEventHandler(function(p)
    assert(p.sysName == p.id:GetInfo().sysName)
    delta[p.id] = p.delta
end, 'EVENT_CURRENCY_VALUE_CHANGED')
avatar.ActivateItemAlternative(b[5])
assert(not itemLib.GetActivationInfo(b[5]).isInactive and not avatar.CanActivateItemAlternative(b[5],coins))
assert(avatar.GetCurrencyValue(coins).value == 0 and avatar.GetCurrencyValue(marks).value == 50)
assert(delta[coins] == -35 and delta[marks] == -10)
avatar.ActivateItemAlternative(b[5])
assert(avatar.GetCurrencyValue(marks).value == 50)

-- case av.disassemble merchant functions/AvatarCanDisassembleItem
local b = containerLib.GetItems(ITEM_CONT_INVENTORY)
assert(avatar.CanDisassembleItem(b[7],b[6]) and not avatar.CanDisassembleItem(b[6],b[7]))
assert(not avatar.CanDisassembleItem(b[7],b[0]) and not avatar.CanDisassembleItem(b[1],b[6]))

-- case av.box default functions/AvatarOpenBox events/BoxOperationResult enums/BoxOperationResult
local b = containerLib.GetItems(ITEM_CONT_INVENTORY)
local result
common.RegisterEventHandler(function(p) result = p.sysResult end, 'EVENT_BOX_OPERATION_RESULT')
avatar.OpenBox(b[1])
assert(result == 'ENUM_BoxOperationResult_ItemIsNotBox' and itemLib.GetStackInfo(b[1]).count == 5)
avatar.OpenBox(b[11],2)
assert(result == 'ENUM_BoxOperationResult_WrongStackCount' and avatar.GetInventoryItemId(11) == b[11])
avatar.OpenBox(b[11])
assert(result == 'ENUM_BoxOperationResult_OperationSuccess' and avatar.GetInventoryItemId(11) == nil)

-- case av.unequip default functions/AvatarGetDressSlotInfo functions/AvatarUnequipItem functions/AvatarUnequipItemToSlot events/UnitEquipmentChanged events/UnequipFailed
local a = avatar
assert(a.GetDressSlotInfo(DRESS_SLOT_HELM).minLevel == 1)
assert(a.GetDressSlotInfo(DRESS_SLOT_TABARD).minLevel == 40 and a.GetDressSlotInfo(-1) == nil)
local armour = containerLib.GetItem(ITEM_CONT_EQUIPMENT,DRESS_SLOT_ARMOR)
local failed, changes = nil,0
common.RegisterEventHandler(function(p) failed = p end,'EVENT_UNEQUIP_FAILED')
common.RegisterEventHandler(function(p)
    assert(p.unitId == a.GetId() and p.slotType == ITEM_CONT_EQUIPMENT)
    changes=changes+1
end,'EVENT_UNIT_EQUIPMENT_CHANGED')
a.UnequipItemToSlot(armour,0)
assert(failed.slot == 0 and failed.sysCode == 'ENUM_DressResult_NoSpace' and changes == 0)
a.UnequipItemToSlot(armour,10)
assert(a.GetInventoryItemId(10) == armour and changes == 1)
a.EquipItemById(armour)
a.UnequipItem(armour)
assert(a.GetInventoryItemId(2) == armour and changes == 3)

-- case av.sales default functions/aAvatarRejectTargetSale events/TargetSalesChanged
local sale, n = avatar.GetTargetSales(),0
common.RegisterEventHandler(function() n=n+1 end, 'EVENT_TARGET_SALES_CHANGED')
assert(#sale == 2)
avatar.RejectTargetSale(sale[1].id)
assert(n == 1 and avatar.GetTargetSales()[1].id == sale[2].id)
avatar.RejectTargetSale(sale[2].id)
assert(n == 2 and avatar.GetTargetSales() == nil)
