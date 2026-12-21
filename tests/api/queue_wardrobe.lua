-- case wardrobe.session default functions/ContainerLibGetItems functions/ContainerLibGetSize functions/CheckroomLibIsOpened functions/CheckroomLibOpen functions/CheckroomLibClose events/CheckroomChanged
local updates = {}
common.RegisterEventHandler(function() table.insert(updates, checkroomLib.IsOpened()) end, "EVENT_CHECKROOM_CHANGED")
local bag = ITEM_CONT_CHECKROOM
assert(not checkroomLib.IsOpened() and containerLib.GetSize(bag) == 0)
assert(not next(containerLib.GetItems(bag)))
checkroomLib.Open()
local collection = checkroomLib.GetCollections(checkroomLib.GetCategories()[1])[1]
local pair = checkroomLib.GetItems(collection)
local items = containerLib.GetItems(bag)
assert(containerLib.GetSize(bag) == 2 and items[0] == pair[1] and items[1] == pair[2])
checkroomLib.Close()
assert(containerLib.GetSize(bag) == 0 and not next(containerLib.GetItems(bag)))
assert(#updates == 2 and updates[1] and updates[2] == false)

-- case wardrobe.objects default functions/CheckroomLibOpen functions/CheckroomLibGetCategories functions/CheckroomLibGetCollections functions/CheckroomLibGetItems functions/CheckroomLibGetSortedItemsInfo functions/CheckroomLibGetItemCategories functions/CheckroomLibFindCheckroomItem functions/CheckroomLibIsCheckroomItem functions/CheckroomLibIsItemInCheckRoom functions/CheckroomLibIsItemsInCheckroom
checkroomLib.Open()
local categories = checkroomLib.GetCategories()
local collection = checkroomLib.GetCollections(categories[1])[1]
assert(apitype(categories[1]) == "CheckRoomCategoryId" and apitype(collection) == "CheckRoomCollectionId")
local items = checkroomLib.GetItems(collection)
local rows = checkroomLib.GetSortedItemsInfo(collection)
assert(type(items[1]) == "number" and rows[1].id == items[1])
assert(rows[1].resourceId == itemLib.GetResourceId(items[1]) and apitype(rows[1].resourceId) == "ItemId")
assert(rows[2].quality == ITEM_QUALITY_EPIC and rows[1].dressSlot == DRESS_SLOT_CLOAK)
local path = checkroomLib.GetItemCategories(items[1])
assert(path.categoryId == categories[1] and path.collectionId == collection)
local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)[0]
assert(checkroomLib.FindCheckroomItem(items[2]) == items[2] and checkroomLib.FindCheckroomItem(bag) == nil)
assert(checkroomLib.IsCheckroomItem(items[1]) and not checkroomLib.IsCheckroomItem(bag))
assert(checkroomLib.IsItemInCheckroom(items[1]) and not checkroomLib.IsItemInCheckroom(bag))
local set = checkroomLib.IsItemsInCheckroom({items[1],bag})
assert(set[items[1]] == true and set[bag] == false)

-- case wardrobe.outfit default functions/CheckroomLibOpen functions/CheckroomLibGetCollections functions/CheckroomLibGetCategories functions/CheckroomLibGetItems functions/CheckroomLibIsItemEquipped functions/CheckroomLibIsItemsEquipped functions/CheckroomLibEquipItem functions/CheckroomLibEquipItems events/CheckroomItemChanged
checkroomLib.Open()
local closet = checkroomLib.GetCollections(checkroomLib.GetCategories()[1])[1]
local pair = checkroomLib.GetItems(closet)
local first, second = pair[1], pair[2]
local changed = {}
common.RegisterEventHandler(function(p) changed[p.itemId] = checkroomLib.IsItemEquipped(p.itemId) end, "EVENT_CHECKROOM_ITEM_CHANGED")
local before = checkroomLib.IsItemsEquipped(pair)
assert(before[first] and not before[second])
checkroomLib.EquipItem(second)
assert(changed[first] == false and changed[second] == true)
checkroomLib.EquipItems({first})
assert(changed[first] == true and changed[second] == false)

-- case wardrobe.spells default functions/CheckroomLibOpen functions/CheckroomLibGetCategories functions/CheckroomLibGetSpells functions/CheckroomLibGetCollections functions/CheckroomLibIsHideSpellWhileNotLearned
checkroomLib.Open()
local gifts = checkroomLib.GetCategories()[3]
local spells = checkroomLib.GetSpells(checkroomLib.GetCollections(gifts)[1])
assert(apitype(spells[1]) == "SpellId" and not checkroomLib.IsHideSpellWhileNotLearned(spells[1]))
assert(checkroomLib.IsHideSpellWhileNotLearned(spells[3]))

-- case wardrobe.customize default functions/CustomizationLibGetActiveSlotInfo functions/CustomizationLibIsActive functions/CustomizationLibInstallItem functions/CustomizationLibUninstallItem events/CustomizationActiveSlotContentChanged
local changes = 0
common.RegisterEventHandler(function() changes = changes+1 end, "EVENT_CUSTOMIZATION_ACTIVE_SLOT_CONTENT_CHANGED")
local slot = customizationLib.GetActiveSlotInfo()
assert(customizationLib.IsActive() and slot.slot == DRESS_SLOT_ARTIFACT1 and slot.itemId == nil)
local item = containerLib.GetItems(ITEM_CONT_INVENTORY)[0]
customizationLib.InstallItem(item)
assert(customizationLib.GetActiveSlotInfo().itemId == item and changes == 1)
customizationLib.UninstallItem()
assert(customizationLib.GetActiveSlotInfo().itemId == nil and changes == 2)
