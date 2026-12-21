-- case items.equipment default functions/UnitGetEquipmentItemId functions/UnitGetEquipmentItemIds functions/ItemLibGetCompatibleSlots
local me, bag = avatar.GetId(), ITEM_CONT_EQUIPMENT
local worn = unit.GetEquipmentItemIds(me, bag)
assert(worn[DRESS_SLOT_MAINHAND] and worn[DRESS_SLOT_ARMOR] and worn[DRESS_SLOT_ARTIFACT1])
for slot, id in pairs(worn) do
    assert(slot >= 0 and slot < DRESS_SLOT_UNDRESSABLE)
    assert(id == unit.GetEquipmentItemId(me, slot, bag))
end
local allowed = itemLib.GetCompatibleSlots(worn[DRESS_SLOT_ARTIFACT1])
assert(allowed[0] == DRESS_SLOT_ARTIFACT1 and allowed[1] == DRESS_SLOT_ARTIFACT2)
assert(allowed[2] == DRESS_SLOT_ARTIFACT3 and allowed[3] == nil)
assert(next(itemLib.GetCompatibleSlots(containerLib.GetItems(ITEM_CONT_INVENTORY)[0])) == nil)

-- case items.bonus default functions/ItemLibGetBonus functions/UnitGetEquipmentSlotBonus types/SpecialStatId
local me, bag = avatar.GetId(), ITEM_CONT_EQUIPMENT
local worn = unit.GetEquipmentItemIds(me, bag)
local weapon = itemLib.GetBonus(worn[DRESS_SLOT_MAINHAND])
assert(select('#', itemLib.GetBonus(me)) == 1 and itemLib.GetBonus(me) == nil)
assert(next(weapon.specStats) == nil)
local plain = weapon.innateStats[ENUM_InnateStats_Plain]
assert(plain.base == 48 and plain.enchants == 6 and plain.effective == 54)
local misc = weapon.miscStats
assert(misc.minDamage.base == 812 and misc.maxDamage.base == 1140 and misc.weaponSpeed == 2.4)
assert(misc.summondDps == false and misc.hideDPS == false)
for _, key in ipairs({'power','stamina','wisdom','minDamage','maxDamage',
                      'spellPower','minSpellPower','maxSpellPower'}) do
    local field = misc[key]
    assert(field.effective == field.base + field.enchants)
end
local armour = itemLib.GetBonus(worn[DRESS_SLOT_ARMOR])
assert(armour.resistances[RESISTANCE_ELEMENTAL].effective == 55)
assert(#armour.specStats == 1 and armour.specStats[0] == nil)
local stat = armour.specStats[1]
assert(apitype(stat.id) == 'SpecialStatId' and stat.value == 45)
assert(type(stat.type) == 'number' and stat.type == ENUM_SpecialStatType_Defence)
assert(userMods.FromWString(stat.name) == 'Решимость')
assert(userMods.FromWString(stat.tooltipName) == 'Решимость')
assert(apitype(stat.shortDescription) == 'WString')
local slot = unit.GetEquipmentSlotBonus(me, DRESS_SLOT_ARMOR, bag)
assert(slot.specStats[1].id == stat.id and slot.specStats[1].value == stat.value)
assert(slot.miscStats.stamina.effective == 152)

-- case items.categories default functions/ItemLibGetRootCategories functions/ItemLibGetChildCategories functions/ItemLibGetCategoryInfo functions/ItemLibGetCategory types/ItemCategoryId
local roots = itemLib.GetRootCategories()
assert(roots[4] == nil)
local parent
for i = 0, 3 do
    local info = itemLib.GetCategoryInfo(roots[i])
    assert(apitype(roots[i]) == 'ItemCategoryId' and info.rootId == nil)
    assert(apitype(info.name) == 'WString' and type(info.showAuction) == 'boolean')
    if info.sysName == 'Unlockers' then parent = roots[i] end
end
assert(itemLib.GetCategoryInfo(parent).root == true)
local children = itemLib.GetChildCategories(parent)
assert(children[3] == nil)
for i = 0, 2 do
    local info = itemLib.GetCategoryInfo(children[i])
    assert(info.rootId == parent and info.root == false)
end
local sword = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)
assert(itemLib.GetCategoryInfo(itemLib.GetCategory(sword)).sysName == 'Fortified')
assert(itemLib.GetCategory(containerLib.GetItems(ITEM_CONT_INVENTORY)[0]) == nil)

-- case items.groups default functions/ItemLibGetActionGroupsInfo functions/ItemLibGetBudgets types/ActionGroupId
local worn = unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)
local sword = worn[DRESS_SLOT_MAINHAND]
local groups = itemLib.GetActionGroupsInfo(sword)
assert(apitype(groups[0].actionGroupId) == 'ActionGroupId')
assert(groups[0].statBonuses[ENUM_InnateStats_Plain] == 12.5)
assert(groups[1].actionGroupId == nil and groups[1].statBonuses[ENUM_InnateStats_Lethality] == 30)
assert(groups[2] == nil and itemLib.GetActionGroupsInfo(worn[DRESS_SLOT_ARMOR]) == nil)
assert(itemLib.GetBudgets(sword)[ENUM_FloatingBudgetType_MainBudget] == 1180)
assert(itemLib.GetBudgets(containerLib.GetItems(ITEM_CONT_INVENTORY)[0]) == nil)

-- case items.sets default functions/ItemLibGetSetBonusRoot functions/ItemLibGetSetBonusInfo
local sets = itemLib.GetSetBonusRoot()
assert(sets[0] == nil and #sets == 2)
for _, set in ipairs(sets) do
    assert(apitype(set.name) == 'WString' and apitype(set.loreDescription) == 'WString')
    assert(apitype(set.description) == 'ValuedText' and apitype(set.sourceDescription) == 'GlossaryId')
end
local worn = unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)
local effect = itemLib.GetSetBonusInfo(worn[DRESS_SLOT_ARMOR])
assert(effect.hasSetBonus and userMods.FromWString(effect.name) == 'Строй Легиона')
local none = itemLib.GetSetBonusInfo(worn[DRESS_SLOT_MAINHAND])
assert(none.hasSetBonus == false and none.name == nil and none.description == nil)
assert(none.loreDescription == nil and none.sourceDescription == nil)

-- case items.change default functions/AvatarGetClassChangeData functions/AvatarGetClassChangerInfo functions/AvatarSetClassChangerInfo functions/AvatarGetClassChangerBonusStats functions/AvatarGetClassChangerRangeBonusStats events/CharacterClassChangerChanged
local info = avatar.GetClassChangerInfo()
assert(apitype(avatar.GetClassChangeData().freeClassChangeSpell) == 'SpellId')
assert(apitype(info.charClassId) == 'CharacterClassId' and #info.substs == 1)
local options = info.substs[1].itemSubstitutions
assert(#options == 2)
local choice = options[1].itemSubstituteParts[1][1]
assert(choice.isRemoved == false and next(choice.enchantsSubstitutions) == nil)
local id = choice.substItemId
assert(id and id ~= info.substs[1].itemId)
local sent = 0
common.RegisterEventHandler(function() sent = sent + 1 end, 'EVENT_CHARACTER_CLASS_CHANGER_CHANGED')
local bonus = avatar.GetClassChangerBonusStats({id})
assert(bonus.miscStats.power.effective == itemLib.GetBonus(id).miscStats.power.effective)
assert(avatar.GetClassChangerRangeBonusStats({id}).miscStats.power.effective == 0)
assert(avatar.GetClassChangerInfo().substs[1].itemId == info.substs[1].itemId)
avatar.SetClassChangerInfo({})
avatar.SetClassChangerInfo({id, id})
assert(sent == 0)
avatar.SetClassChangerInfo({id})
assert(sent == 1)

-- case items.cancel default functions/AvatarCancelClassChanger events/CharacterClassChangerChanged
assert(avatar.GetClassChangerInfo() ~= nil)
local sent = 0
common.RegisterEventHandler(function() sent = sent + 1 end, 'EVENT_CHARACTER_CLASS_CHANGER_CHANGED')
assert(select('#', avatar.CancelClassChanger()) == 0)
assert(avatar.GetClassChangerInfo() == nil and sent == 1)
avatar.CancelClassChanger()
assert(sent == 1)

-- case probes.category default functions/ItemLibGetCategorySysName
-- Record the stub on a known category until a client probe resolves the return type.
local sword = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)
assert(itemLib.GetCategoryInfo(itemLib.GetCategory(sword)).sysName == "Fortified")
assert(itemLib.GetCategorySysName(sword) == nil)
assert(itemLib.GetCategorySysName(containerLib.GetItems(ITEM_CONT_INVENTORY)[0]) == nil)
