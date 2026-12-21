-- case spells.book default types/SpellId functions/SpellLibGetDescription functions/SpellLibGetObjectSpell functions/AvatarGetSpellBook functions/AvatarHasSpell functions/SpellLibGetSysName functions/SpellLibGetDescriptionParams functions/SpellLibGetActionGroupsDescriptions
local book = avatar.GetSpellBook()
assert(#book == 5 and book[0] == nil)
for index, id in ipairs(book) do
    assert(apitype(id) == 'SpellId' and avatar.HasSpell(id))
    assert(id == avatar.GetSpellBook()[index])
    local info = spellLib.GetDescription(id)
    assert(apitype(info.name) == 'WString' and apitype(info.description) == 'ValuedText')
    assert(type(info.objectId) == 'number' and info.objectId ~= id)
    assert(spellLib.GetObjectSpell(info.objectId) == id)
    assert(spellLib.GetObjectSpell(id) == nil and spellLib.GetObjectSpell(avatar.GetId()) == nil)
    assert(info.sysName == spellLib.GetSysName(id) and type(info.sysName) == 'string')
end
local id = book[1]
assert(spellLib.GetSysName(id) == 'Spell_Cleave')
assert(userMods.FromWString(spellLib.GetDescription(id).name) == 'Рассечение')
local descriptions = spellLib.GetActionGroupsDescriptions(id)
assert(descriptions[0] == nil and #descriptions == 1)
assert(userMods.FromWString(descriptions[1]) == 'Входит в группу ближнего боя.')
local fields, params = {}, spellLib.GetDescriptionParams(id)
assert(params[0] == nil and #params == 2)
for _, param in ipairs(params) do
    assert(apitype(param.key) == 'WString')
    fields[userMods.FromWString(param.key)] = param.value
end
assert(fields.damage == 812 and apitype(fields.school) == 'ValuedText')
assert(next(spellLib.GetDescriptionParams(book[2])) == nil)

-- case spells.images default functions/SpellLibGetValuedObject functions/SpellLibGetIcon
for _, id in ipairs(avatar.GetSpellBook()) do
    local icon = spellLib.GetIcon(id)
    assert(apitype(icon) == 'TextureId')
    local object = spellLib.GetValuedObject(id)
    assert(object:GetType() == VAL_OBJ_TYPE_SPELL and object:GetId() == id)
    assert(object:GetText() == spellLib.GetDescription(id).name and object:GetImage() == icon)
end
assert(spellLib.GetIcon(avatar.GetId()) == nil)

-- case spells.properties default functions/SpellLibGetProperties functions/SpellLibGetAESectorProps functions/SpellLibGetCurrentValues enums/SpellbookPage
local book = avatar.GetSpellBook()
local cleave, charge = spellLib.GetProperties(book[1]), spellLib.GetProperties(book[2])
assert(cleave.uiSpellBookPageType == SPELLBOOK_PAGE_NORMAL)
assert(spellLib.GetProperties(book[3]).uiSpellBookPageType == SPELLBOOK_PAGE_SPOUSE)
assert(cleave.level == 12 and cleave.rank == 3 and cleave.baseManaCostPercentage == 4.5)
assert(cleave.targetType == SPELL_TYPE_CURRENT_TARGET and cleave.sysSubElement == 'ENUM_SubElement_PHYSICAL')
assert(cleave.isHarmful == true and cleave.isHelpful == false)
assert(cleave.isChanneled == false and cleave.isFairySpell == false and cleave.launchWhenReady)
assert(cleave.typeAEMark == 2 and cleave.sysNameAEMark == nil)
assert(spellLib.GetAESectorProps(book[1]).angle == 90)
assert(charge.typeAEMark == 0 and spellLib.GetAESectorProps(book[2]) == nil)
assert(charge.targetType == SPELL_TYPE_CURRENT_TARGET_NOT_SELF and charge.radius == 0)
assert(charge.range == 25 and charge.minRange == 8)
local current = spellLib.GetCurrentValues(book[1])
assert(current.manaCost == 40 and current.prepareDuration == 0 and current.predictedCooldown == 8000)
assert(current.range == 5 and current.minRange == 0 and current.radius == 3.5)
assert(spellLib.GetCurrentValues(book[3]).prepareDuration == 1500)

-- case spells.requirements default functions/SpellLibGetRequiredResources functions/SpellLibGetDurationBuffId functions/SpellLibGetRequiredBuffs functions/SpellLibGetRequirements types/RequirementsTable
local cleave, charge = unpack(avatar.GetSpellBook())
local buffs = spellLib.GetRequiredBuffs(cleave)
assert(buffs[0] == nil and #buffs == 1 and buffs[1].stackCount == 1)
assert(apitype(buffs[1].buffId) == 'BuffId' and spellLib.GetDurationBuffId(cleave) == buffs[1].buffId)
assert(spellLib.GetDurationBuffId(charge) == nil and next(spellLib.GetRequiredBuffs(charge)) == nil)
local items = spellLib.GetRequiredResources(cleave)
assert(items[0] == nil and #items == 1 and items[1] == containerLib.GetItem(ITEM_CONT_INVENTORY, 0))
assert(next(spellLib.GetRequiredResources(charge)) == nil)
local needs = spellLib.GetRequirements(cleave)
for _, key in ipairs({'casterConditions', 'casterResources', 'targetConditions'}) do
    local group = needs[key]
    assert(group[0] == nil and #group == 1 and type(group[1]) == 'table')
    local req = group[1]
    assert(req.type == nil and req.isInNotPredicate == false and apitype(req.text) == 'WString')
    assert(req.success == true and req.cause == 0 and req.sysCause == 'ENUM_ActionFailCause_NoFail')
end
assert(userMods.FromWString(needs.casterResources[1].text) == 'Требуется зелье')
avatar.SelectTarget(avatar.GetId())
local self = spellLib.GetRequirements(cleave).targetConditions[1]
assert(self.success == false and self.sysCause == 'ENUM_ActionFailCause_NotEnemy')
assert(spellLib.CanRunAvatar(cleave))
object.RemoveBuff(object.GetBuffBySysName(avatar.GetId(), 'WarriorBattleStance'))
local missing = spellLib.GetRequirements(cleave).casterConditions[1]
assert(missing.success == false and missing.sysCause == 'ENUM_ActionFailCause_NoBuff')
assert(needs.casterConditions[1].success == true)

-- case spells.eligibility default functions/SpellLibGetState functions/SpellLibCanRunAvatar functions/SpellLibCanRunAvatarEx functions/AvatarPrepareSpell functions/AvatarDropSpell
local cleave, charge, shout, inactive, active = unpack(avatar.GetSpellBook())
assert(spellLib.GetCooldown(cleave).remainingMs > 0 and spellLib.CanRunAvatar(cleave))
assert(not spellLib.CanRunAvatar(shout, true) and spellLib.CanRunAvatarEx(shout))
assert(not spellLib.CanRunAvatarEx(avatar.GetId()))
local state = spellLib.GetState(shout)
assert(state.enabled == false and state.autocastOn == false and state.prepared == false)
assert(spellLib.GetState(active).isActive == true and spellLib.GetState(inactive).isActive == false)
assert(select('#', avatar.PrepareSpell(charge)) == 0)
assert(spellLib.GetProperties(charge).launchWhenReady and spellLib.GetState(charge).prepared == false)
assert(select('#', avatar.DropSpell(charge)) == 0 and spellLib.GetState(charge).prepared == false)

-- case spells.cast default functions/AvatarRunSpell functions/SpellLibGetCooldown functions/AvatarGetGlobalCooldown events/SpellbookElementEffect
local cleave, charge = unpack(avatar.GetSpellBook())
local gcd = avatar.GetGlobalCooldown()
assert(gcd.duration == 1500 and gcd.remaining == 400)
local events = {}
common.RegisterEventHandler(function(p) events[#events + 1] = p end, 'EVENT_SPELLBOOK_ELEMENT_EFFECT')
local blocked = spellLib.GetCooldown(cleave)
assert(blocked.durationMs == 8000 and blocked.remainingMs == 3000 and not blocked.ignoreGlobalCooldown)
avatar.RunSpell(cleave)
assert(#events == 0 and spellLib.GetCooldown(cleave).remainingMs == 3000)
assert(spellLib.GetCooldown(charge).ignoreGlobalCooldown and spellLib.GetCooldown(charge).remainingMs == 0)
assert(select('#', avatar.RunSpell(charge)) == 0)
local effect = events[1]
assert(#events == 1 and effect.id == charge and effect.effect == EFFECT_TYPE_COOLDOWN_STARTED)
local cd = spellLib.GetCooldown(charge)
assert(cd.durationMs == 20000 and cd.remainingMs == cd.durationMs)
assert(effect.duration == cd.durationMs and effect.remaining == cd.remainingMs)
assert(avatar.GetGlobalCooldown().remaining == gcd.remaining and spellLib.CanRunAvatar(charge))
avatar.RunSpell(charge)
assert(#events == 1)

-- case spells.point default functions/AvatarRunAESpell types/GamePosition
local charge = avatar.GetSpellBook()[2]
avatar.RunAESpell(charge, {posX = 1})
assert(spellLib.GetCooldown(charge).remainingMs == 0)
assert(select('#', avatar.RunAESpell(charge, {posX = 1215, posY = 808, posZ = 30})) == 0)
assert(spellLib.GetCooldown(charge).remainingMs == 20000)

-- case spells.panel default functions/AvatarBindSpellToActionPanel functions/AvatarGetActionInfo events/ActionPanelChanged
local book = avatar.GetSpellBook()
local count = 0
common.RegisterEventHandler(function() count = count + 1 end, 'EVENT_ACTION_PANEL_CHANGED')
assert(avatar.GetActionInfo(2) == nil)
assert(select('#', avatar.BindSpellToActionPanel(book[1], 2)) == 0)
assert(count == 1 and avatar.GetActionInfo(2).type == ACTION_TYPE_SPELL)
assert(avatar.GetActionInfo(2).id == spellLib.GetDescription(book[1]).objectId)
avatar.BindSpellToActionPanel(book[2], 2)
assert(spellLib.GetObjectSpell(avatar.GetActionInfo(2).id) == book[2])
assert(count == 2 and avatar.GetActionInfo(2).id ~= avatar.GetActionInfo(0).id)

-- case spells.pet default functions/AvatarGetPetSpells functions/AvatarGetPetActiveSpell functions/AvatarSetPetActiveSpell events/ActivePetSpellsChanged
local pet = avatar.GetPetSpells()
assert(apitype(pet[0]) == 'SpellId' and spellLib.GetSysName(pet[0]) == 'Spell_PetBite')
assert(pet[2] and not pet[3] and avatar.GetPetActiveSpell() == 1)
local changed = 0
common.RegisterEventHandler(function() changed = changed + 1 end, 'EVENT_ACTIVE_PET_SPELLS_CHANGED')
assert(select('#', avatar.SetPetActiveSpell(2)) == 0)
assert(avatar.GetPetActiveSpell() == 2 and changed == 1)
avatar.SetPetActiveSpell(2)
avatar.SetPetActiveSpell(3)
assert(avatar.GetPetActiveSpell() == 2 and changed == 1)

-- case spells.special default functions/AvatarGetAbilities functions/AvatarGetAbilityReplacementSpells functions/AvatarGetHearthStoneSpell
local stone = avatar.GetHearthStoneSpell()
assert(apitype(stone) == 'SpellId' and spellLib.GetSysName(stone) == 'Spell_HearthStone')
local abilities = avatar.GetAbilities()
assert(abilities[0] == nil and #abilities == 2 and apitype(abilities[1]) == 'AbilityId')
local substitutes = avatar.GetAbilityReplacementSpells(abilities[1])
assert(#substitutes == 2 and substitutes[0] == nil and apitype(substitutes[1]) == 'SpellId')
assert(spellLib.GetSysName(substitutes[1]) == 'Spell_HeavyStrikeReplacement')
assert(avatar.GetAbilityReplacementSpells(abilities[2]) == nil)
assert(avatar.HasSpell(substitutes[1]) == false and spellLib.GetDescription(substitutes[1]).objectId == nil)
