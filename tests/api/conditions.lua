-- case dress.classes default functions/AvatarGetItemClassList functions/ItemLibGetClass functions/ItemLibGetClassInfo
local classes = avatar.GetItemClassList()
assert(apitype(classes[0]) == "ItemClassId" and classes[4] and not classes[5])
local weapon = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)
assert(classes[0]:IsEqual(itemLib.GetClass(weapon)))
local info = itemLib.GetClassInfo(classes[1])
assert(info.sysName == "Armor" and apitype(info.name) == "WString")
classes[0] = nil
assert(avatar.GetItemClassList()[0] and itemLib.GetClassInfo(weapon) == nil)

-- case dress.limits default functions/UnitGetEquipmentItemSlotUnlockedQualities functions/ItemLibGetDressSlot functions/ItemLibGetDressToSlotConditions functions/AvatarEquipItemByIdToSlot events/EquipFailed
local me, slot = avatar.GetId(), DRESS_SLOT_ARTIFACT3
local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)
local partial = unit.GetEquipmentItemSlotUnlockedQualities(me, slot)
assert(not partial.isFullyUnlocked and partial.qualities[0] == ITEM_QUALITY_RARE)
assert(partial.qualities[1] == ITEM_QUALITY_EPIC and partial.qualities[2] == nil)
assert(unit.GetEquipmentItemSlotUnlockedQualities(me, DRESS_SLOT_MAINHAND).isFullyUnlocked)
local closed = unit.GetEquipmentItemSlotUnlockedQualities(me, DRESS_SLOT_TABARD)
assert(not closed.isFullyUnlocked and next(closed.qualities) == nil)
assert(itemLib.GetDressSlot(bag[7]) == slot and itemLib.GetDressSlot(bag[0]) == DRESS_SLOT_UNDRESSABLE)
local blocked = itemLib.GetDressToSlotConditions(bag[7], slot)
assert(blocked.sysFirstCondition == "ENUM_DressResult_SlotLocked")
assert(blocked.failedConditions[blocked.sysFirstCondition] == true)
local failed
common.RegisterEventHandler(function(data) failed = data end, "EVENT_EQUIP_FAILED")
assert(select("#", avatar.EquipItemByIdToSlot(bag[7], slot)) == 0)
assert(failed.sysCode == blocked.sysFirstCondition and failed.itemId == bag[7])
assert(failed.slotType == ITEM_CONT_INVENTORY and failed.slot == nil)
assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 7) == bag[7])
local allowed = itemLib.GetDressToSlotConditions(bag[3], slot)
assert(allowed.sysFirstCondition == "ENUM_DressResult_Success" and next(allowed.failedConditions) == nil)
avatar.EquipItemByIdToSlot(bag[3], slot)
assert(unit.GetEquipmentItemId(me, slot, ITEM_CONT_EQUIPMENT) == bag[3])
