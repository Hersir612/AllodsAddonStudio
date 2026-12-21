-- case flight.forgeBook default functions/CraftGetForgeRecipes functions/CraftGetForgeRecipeInfo functions/CraftGetGoldenSlotsForgeRecipes functions/CraftGetGoldenSlotsForgeTiersOrder
local normal, all = craft.GetForgeRecipes(), craft.GetForgeRecipes(true)
assert(not normal[0] and #normal == 1 and #all == 2 and normal[1] == all[1])
local gold, tiers = craft.GetGoldenSlotsForgeRecipes(), craft.GetGoldenSlotsForgeTiersOrder()
assert(not gold[0] and #gold == 1 and apitype(gold[1]) == "ForgeRecipeId")
assert(apitype(tiers[0]) == "ForgeResourceId" and tiers[1] and tiers[2] == nil)
local open = craft.GetForgeRecipeInfo(normal[1])
assert(open.available and open.price == 12000 and open.tierResource == tiers[0] and open.requirements == nil)
assert(apitype(open.name) == "WString" and apitype(open.description) == "ValuedText")
assert(open.altCurrencies[1].count == 40 and apitype(open.altCurrencies[1].currency) == "CurrencyId")
local closed = craft.GetForgeRecipeInfo(all[2])
assert(not closed.available and next(closed.requirements) ~= nil)
assert(craft.GetForgeRecipeInfo(gold[1]).tierResource == tiers[1])
assert(#open.resources == 2 and itemLib.GetItemInfo(open.resources[1]).sysName == "Item_SteelIngot")
assert(itemLib.GetItemInfo(open.result).sysName == "Item_SteelBlade")

-- case flight.forge vessel functions/CraftMakeForge
local recipe = craft.GetForgeRecipes()[1]
local tier = craft.GetForgeRecipeInfo(recipe).tierResource
local bag = avatar.GetInventoryItemId
local first, second, coal = bag(0), bag(1), bag(2)
assert(not craft.MakeForge(tier, recipe, {[0]={first}, [1]={second}}))
assert(bag(0) == first and bag(1) == second and bag(2) == coal and avatar.GetMoney() == 500)
assert(craft.MakeForge(tier, recipe, {[0]={coal, second, first}, [1]={coal}}))
assert(bag(0) == first and avatar.GetMoney() == 380)
assert(itemLib.GetItemInfo(bag(1)).sysName == "AnchorItem" and not bag(2))

-- case flight.reforge vessel functions/CraftGetReforgeInfo functions/CraftGetReforgeRecipe functions/CraftSetReforgeRecipe functions/CraftGetReforgeComponent functions/CraftPutReforgeComponent functions/CraftMakeReforge functions/CraftGetReforgeVariants functions/CraftFinishReforge events/ReforgeResult events/ReforgeResultReady
local first, source, fuel = avatar.GetInventoryItemId(0), avatar.GetInventoryItemId(1), avatar.GetInventoryItemId(2)
assert(not craft.GetReforgeRecipe() and not craft.MakeReforge() and not craft.PutReforgeComponent(0, fuel))
local attack, defence = craft.GetReforgeInfo(source, true), craft.GetReforgeInfo(source, false)
assert(attack.price ~= defence.price and apitype(attack.recipe) == "ReforgeResourceId")
assert(#attack.resources == 1 and itemLib.GetItemInfo(attack.resources[1]))
local rolled, received
common.RegisterEventHandler(function() rolled = craft.GetReforgeVariants() end, "EVENT_REFORGE_RESULT")
common.RegisterEventHandler(function(p) received = p.itemId end, "EVENT_REFORGE_RESULT_READY")
assert(craft.SetReforgeRecipe(attack.recipe, source))
local current = craft.GetReforgeRecipe()
assert(current.recipe == attack.recipe and current.itemId == source and current.itemId ~= first)
assert(not craft.PutReforgeComponent(8, fuel) and not craft.MakeReforge())
assert(craft.PutReforgeComponent(0, first) and craft.GetReforgeComponent(0) == first)
assert(craft.PutReforgeComponent(0, nil) and not craft.GetReforgeComponent(0))
assert(craft.PutReforgeComponent(0, fuel) and craft.MakeReforge())
assert(rolled[0] == nil and #rolled == 3 and not received)
assert(itemLib.GetItemInfo(rolled[2]) and craft.GetReforgeVariants()[2] == rolled[2])
local retired = rolled
assert(craft.FinishReforge(0) and not itemLib.IsItem(retired[1]))
assert(craft.SetReforgeRecipe(attack.recipe, source))
assert(craft.PutReforgeComponent(0, fuel) and craft.MakeReforge())
local abandoned = rolled
assert(craft.SetReforgeRecipe(attack.recipe, source))
assert(craft.PutReforgeComponent(0, fuel) and craft.MakeReforge())
for i=1,3 do
    assert(not itemLib.GetItemInfo(retired[i]) and not itemLib.GetItemInfo(abandoned[i]))
    assert(rolled[i] ~= retired[i] and rolled[i] ~= abandoned[i])
end
assert(not craft.FinishReforge(4) and itemLib.IsItem(rolled[2]) and craft.FinishReforge(2))
assert(not itemLib.IsItem(rolled[1]) and itemLib.IsItem(rolled[2]) and not itemLib.IsItem(rolled[3]))
assert(received == rolled[2] and avatar.GetInventoryItemId(1) == received and avatar.GetInventoryItemId(0) == first)
assert(not craft.GetReforgeVariants() and not craft.GetReforgeRecipe() and not craft.FinishReforge(1))

-- case flight.diceBook default functions/CraftDiceCraftGetRecipes functions/CraftDiceCraftGetInspiredRecipes functions/CraftDiceCraftGetRecipeInspiration functions/CraftDiceCraftGetInspirationLevels functions/CraftGetDiceCraftRecipeResults functions/CraftDiceCraftGetDiceValues functions/CraftGetItemSlotsCount
local all, inspired = craft.DiceCraftGetRecipes(), craft.DiceCraftGetInspiredRecipes()
assert(all[0] == inspired[0] and apitype(all[0]) == "RecipeId" and all[1] and not all[2] and not inspired[1])
local levels = craft.DiceCraftGetInspirationLevels()
assert(levels[0] == 150 and not levels[1] and craft.DiceCraftGetRecipeInspiration(all[0]) == levels[0])
assert(craft.DiceCraftGetRecipeInspiration(all[1]) == nil)
local faces = craft.DiceCraftGetDiceValues()
assert(faces[0] == 1 and faces[5] == 6 and not faces[6] and craft.DiceCraftGetItemSlotsCount() == 3)
local book = craft.GetDiceCraftRecipeResults(all[0])
assert(book.results[0].diceValue == 6 and book.results[0].bonusQuantity == 1 and book.results[0].resultQuantity == 2)
assert(itemLib.GetItemInfo(book.defaultItemId).sysName == "Item_WeakDraught")
assert(itemLib.GetItemInfo(book.results[0].itemId).sysName == "Item_GreatDraught")

-- case flight.dice default functions/CraftDiceCraftState functions/CraftDiceCraftGetCurrentDices functions/CraftDiceCraftGetCurrentRecipe functions/CraftDiceCraftEmptySlot functions/CraftDiceCraftGetPlacedItems functions/CraftDiceCraftPutItem functions/CraftDiceCraftUseInspiration functions/CraftDiceCraftRecipeIsSameItem events/DiceCraftSlotChanged
local recipe = craft.DiceCraftGetRecipes()[0]
local parts = avatar.GetRecipeInfo(recipe).components
local base = craft.DiceCraftState()
assert(not base.inGame and base.rerolls == 2 and base.maxLockedDices == 2 and base.maxRecipeLevel == 5)
assert(not craft.DiceCraftGetCurrentRecipe() and not craft.DiceCraftGetCurrentDices())
assert(craft.DiceCraftRecipeIsSameItem(parts[1], parts[2]) and not craft.DiceCraftRecipeIsSameItem(parts[1], parts[3]))
local changes = {}
common.RegisterEventHandler(function(p) table.insert(changes, p) end, "EVENT_DICE_CRAFT_SLOT_CHANGED")
craft.DiceCraftPutItem(parts[1], 0, 1)
assert(craft.DiceCraftGetPlacedItems()[0] == parts[1] and changes[1].itemId == parts[1])
assert(changes[1].slot == 0 and changes[1].skillId == avatar.GetActiveCraftingSkill())
craft.DiceCraftEmptySlot(0)
assert(not craft.DiceCraftGetPlacedItems()[0] and changes[2].slot == 0 and changes[2].itemId == nil)
for i=1,3 do craft.DiceCraftPutItem(parts[i], i-1, 1) end
assert(craft.DiceCraftGetCurrentRecipe() == recipe and craft.DiceCraftState().currentDicesNumber == 3)
local dice = craft.DiceCraftGetCurrentDices()
for i=0,2 do assert(dice[i] >= 1 and dice[i] <= 6) end
assert(not dice[3] and craft.DiceCraftGetRecipeInspiration(recipe) == 150)
craft.DiceCraftUseInspiration()
assert(not craft.DiceCraftGetRecipeInspiration(recipe) and not craft.DiceCraftGetInspiredRecipes()[0])

-- case flight.joker vessel functions/CraftDiceCraftIsJoker
assert(craft.DiceCraftIsJoker(avatar.GetInventoryItemId(3)))
assert(not craft.DiceCraftIsJoker(avatar.GetInventoryItemId(2)))

-- case flight.qualification default functions/CraftIncreaseQualification events/DiceCraftScoreChanged
local changes = {}
common.RegisterEventHandler(function(p) table.insert(changes, p.skillId) end, "EVENT_DICE_CRAFT_SCORE_CHANGED")
craft.IncreaseQualification()
assert(#changes == 1 and changes[1] == avatar.GetActiveCraftingSkill() and apitype(changes[1]) == "SkillId")

-- case flight.reforgeLostSource vessel events/ReforgeResultFail
local source, fuel = avatar.GetInventoryItemId(1), avatar.GetInventoryItemId(2)
assert(craft.SetReforgeRecipe(craft.GetReforgeInfo(source, true).recipe, source))
assert(craft.PutReforgeComponent(0, fuel) and craft.MakeReforge())
local failed, ready = 0, 0
common.RegisterEventHandler(function() failed = failed + 1 end, "EVENT_REFORGE_RESULT_FAIL")
common.RegisterEventHandler(function() ready = ready + 1 end, "EVENT_REFORGE_RESULT_READY")
local recipe = craft.GetForgeRecipes()[1]
assert(craft.MakeForge(craft.GetForgeRecipeInfo(recipe).tierResource, recipe, {[0]={source}, [1]={fuel}}))
assert(failed == 0 and avatar.GetInventoryItemId(1) ~= source)
assert(not craft.FinishReforge(1) and failed == 1 and ready == 0)
assert(itemLib.GetItemInfo(avatar.GetInventoryItemId(1)).sysName == "AnchorItem")
