-- case guild.presence default functions/GuildGetAvatarMemberId functions/GuildGetMemberInfo functions/GuildGetMember enums/AvatarOnlineStatus enums/TabardType
local me = guild.GetMemberInfo(guild.GetAvatarMemberId())
local offline = guild.GetMemberInfo(guild.GetMember(userMods.ToWString("Милана")))
assert(me.onlineStatus == "ENUM_AvatarOnlineStatus_Online" and me.playerId == avatar.GetId())
assert(offline.onlineStatus == "ENUM_AvatarOnlineStatus_Offline" and offline.playerId == nil)
assert(offline.sysTabardType == "ENUM_TabardType_None" and offline.tabardType == ENUM_TabardType_None)

-- case zone.danger default functions/UnitGetZonePvPDanger enums/ZoneDanger
local value = unit.GetZonePvPDanger(avatar.GetId())
assert(value == "ENUM_ZoneDanger_Neutral" or value == "ENUM_ZoneDanger_Friend" or value == "ENUM_ZoneDanger_Enemy")

-- case zone.kick default functions/AvatarGetMapInstanceKick enums/AvatarKickCause
local kick = avatar.GetMapInstanceKick()
assert(kick.sysCause == "ENUM_AvatarKickCause_NoRaid" and kick.remainingMs == 45000)

-- case sales.tags default functions/aAvatarGetTargetSales enums/SaleTag
local sales = avatar.GetTargetSales()
assert(sales[1].tag == "ENUM_SaleTag_Discount" and sales[2].tag == "ENUM_SaleTag_None")

-- case spells.element default functions/SpellLibGetProperties enums/SubElement
local found = false
for _,id in pairs(avatar.GetSpellBook()) do
    if spellLib.GetDescription(id).name == userMods.ToWString("Рассечение") then
        local properties = spellLib.GetProperties(id)
        assert(properties.sysSubElement == "ENUM_SubElement_PHYSICAL")
        found = true
    end
end
assert(found)

-- case board.refusal default functions/BulletinBoardCanAddText enums/ActionFailCause
local result = bulletinBoard.CanAddText(avatar.GetId())
assert(not result.isCanAdd and not result.isMsgLimitReached)
assert(result.sysCause == "ENUM_ActionFailCause_NoFail" and not result.isInNotPredicate)
