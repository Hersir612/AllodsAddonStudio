-- case container.slots default functions/ContainerLibGetSize functions/ContainerLibGetItems functions/ContainerLibGetItem functions/ContainerLibGetItemSlot functions/ContainerLibIsItemEnabled functions/ContainerLibIsItemSlotEnabled
local c, bag, equip = containerLib, ITEM_CONT_INVENTORY, ITEM_CONT_EQUIPMENT
local size, contents = c.GetSize(bag), c.GetItems(bag)
assert(size == 30 and contents[0] and contents[2] == nil and contents[29])
assert(select('#', c.GetItem(bag, 2)) == 1 and c.GetItem(bag, 2) == nil)
assert(not pcall(c.GetItem, bag, size) and not pcall(c.IsItemSlotEnabled, bag, -1))
assert(c.IsItemSlotEnabled(bag, 2) and c.IsItemEnabled(contents[0]))
for slot, id in pairs(contents) do
    assert(c.GetItem(bag, slot) == id)
    local container, position = c.GetItemSlot(id)
    assert(container == bag and position == slot)
    assert(select('#', c.GetItemSlot(id, bag)) == 2 and c.GetItemSlot(id, equip) == nil)
end
assert(c.GetItemSlot(avatar.GetId()) == nil)
local armour = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR, equip)
local category, slot = c.GetItemSlot(armour, nil)
assert(category == equip and slot == DRESS_SLOT_ARMOR)
assert(c.GetSize(equip) == DRESS_SLOT_UNDRESSABLE)
assert(c.GetItems(equip)[slot] == armour and c.GetItem(equip, slot) == armour)

-- case container.resources default functions/ContainerLibGetAllResourceItemIds functions/ContainerLibGetFirstResourceItemId functions/ContainerLibGetResourceItemStackCount functions/ContainerLibGetFirstSimilarItemId functions/ContainerLibGetAllSimilarItemIds functions/ContainerLibGetSimilarItemStackCount functions/ItemLibGetResourceId functions/ItemLibGetStackInfo
local c, bag, equip = containerLib, ITEM_CONT_INVENTORY, ITEM_CONT_EQUIPMENT
local sample = c.GetItem(bag, 0)
local resource = itemLib.GetResourceId(sample)
assert(apitype(resource) == 'ItemId')
local stack = itemLib.GetStackInfo(sample)
assert(stack.count == 12 and stack.limit == 20)
c.MoveItem(sample, bag, 2, 3)
local split = c.GetItem(bag, 2)
assert(split ~= sample and itemLib.GetStackInfo(split).count == 3)
for _, query in ipairs({sample, resource}) do
    assert(c.GetResourceItemStackCount(query, bag) == 12)
    assert(c.GetFirstResourceItemId(bag, query) == sample)
    local ids = c.GetAllResourceItemIds(bag, query)
    assert(ids[0] == nil and #ids == 2 and ids[1] == sample and ids[2] == split)
    assert(c.GetAllResourceItemIds(equip, query) == nil)
    assert(c.GetFirstResourceItemId(equip, query) == nil)
end
assert(c.GetSimilarItemStackCount(split, bag) == 12)
assert(c.GetFirstSimilarItemId(bag, split) == sample)
local similar = c.GetAllSimilarItemIds(bag, split)
assert(similar[0] == nil and #similar == 2 and similar[1] == sample and similar[2] == split)
assert(c.GetAllSimilarItemIds(equip, split) == nil and c.GetFirstSimilarItemId(equip, split) == nil)

-- case container.move default functions/ContainerLibCheckMoveItem functions/ContainerLibCheckMoveSlotItem functions/ContainerLibMoveItem functions/ContainerLibMoveSlotItem events/ContainerItemAdded events/ContainerItemRemoved events/ContainerItemChanged events/ContainerChanged
local c, bag = containerLib, ITEM_CONT_INVENTORY
local id = c.GetItem(bag, 0)
local can, lifetime = c.CheckMoveItem(id, bag, 2, nil)
assert(can == true and lifetime == false)
assert(not c.CheckMoveSlotItem(bag, 0, bag, 0, nil))
assert(not c.CheckMoveItem(id, bag, 2, 13))
assert(not c.CheckMoveSlotItem(bag, 2, bag, 0, 1))
assert(not pcall(c.CheckMoveItem, avatar.GetId(), bag, 2))
assert(not pcall(c.CheckMoveSlotItem, bag, -1, bag, 2))
assert(not pcall(c.MoveItem, id, bag, 0))
assert(not pcall(c.MoveSlotItem, bag, 0, bag, 2, 13))
assert(c.GetItem(bag, 0) == id)
local added, removed, changed, updated
common.RegisterEventHandler(function(e) added = e end, 'EVENT_CONTAINER_ITEM_ADDED')
common.RegisterEventHandler(function(e) removed = e end, 'EVENT_CONTAINER_ITEM_REMOVED')
common.RegisterEventHandler(function(e) changed = e end, 'EVENT_CONTAINER_ITEM_CHANGED')
common.RegisterEventHandler(function(e) updated = e end, 'EVENT_CONTAINER_CHANGED')
assert(select('#', c.MoveSlotItem(bag, 0, bag, nil)) == 0)
assert(c.GetItem(bag, 2) == id and c.GetItem(bag, 0) == nil)
assert(updated.slotType == bag and added.slot == 2 and removed.slot == 0)
for _, event in ipairs({added, removed}) do
    assert(event.ownerId == avatar.GetId() and event.itemId == id)
    assert(event.slotType == bag and event.sysName == 'HealPotionBig')
end
assert(added.isNewItem == false and removed.isRemovedItem == false)
assert(select('#', c.MoveItem(id, bag, 0, 1)) == 0)
assert(changed.slot == 2 and changed.itemId == id and changed.ownerId == avatar.GetId())
assert(changed.slotType == bag and added.slot == 0 and added.itemId ~= id)
assert(itemLib.GetStackInfo(id).count == 11)

-- case container.access default functions/ContainerLibIsOpen functions/ContainerLibIsInteracting functions/ContainerLibOpen functions/ContainerLibClose
local c = containerLib
for _, kind in ipairs({ITEM_CONT_INVENTORY, ITEM_CONT_EQUIPMENT_RITUAL, ITEM_CONT_EQUIPMENT,
        ITEM_CONT_GUILD_STORAGE, ITEM_CONT_INVENTORY_OVERFLOW, ITEM_CONT_POWEREDLSWEAPON}) do
    assert(c.IsInteracting(kind) and c.IsOpen(kind))
    assert(select('#', c.Close(kind)) == 0 and c.IsOpen(kind))
end
local book = ITEM_CONT_BESTIARY
assert(not c.IsOpen(book))
assert(select('#', c.Open(book)) == 0 and c.IsOpen(book))
c.Open(book)
assert(c.IsOpen(book))
c.Close(book)
assert(not c.IsOpen(book))
assert(not c.IsInteracting(ITEM_CONT_DEPOSITE) and not c.IsOpen(ITEM_CONT_DEPOSITE))

-- case items.price default functions/ItemLibGetPriceInfo functions/ItemLibGetAlternativePriceInfo
local c, bag = containerLib, ITEM_CONT_INVENTORY
local price = itemLib.GetPriceInfo(c.GetItem(bag, 0))
assert(price.sellPrice == 150 and type(price.auctionPrice) == 'number')
assert(type(price.basePrice) == 'number' and price.buyPrice == price.basePrice)
assert(price.altPrices == nil)
local mana = c.GetItem(bag, 1)
local currencies = itemLib.GetAlternativePriceInfo(mana)
local alternatives = itemLib.GetPriceInfo(mana).altPrices
for _, costs in ipairs({currencies, alternatives}) do
    assert(costs[0] == nil and #costs == 1 and costs[1].value == 4)
    assert(apitype(costs[1].currencyId) == 'CurrencyId')
end
assert(currencies[1].currencyId == alternatives[1].currencyId)
