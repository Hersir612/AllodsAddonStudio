#include "emu/resource_ids.h"

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

#include <lua.hpp>

#include "emu/host_world.h"
#include "emu/lua_string.h"
#include "emu/texture_ids.h"
#include "emu/world_catalogues.h"
#include "emu/world_fixture.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

constexpr const char* kCacheKey = "aoui.resourceid.cache";

// One borrowed pointer plus the kind that says how to read it. Trivially
// destructible, which is what Lua's memory requires of a userdata with no __gc.
struct ResourceHandle {
    ResourceKind kind = ResourceKind::Faction;
    const ResourceInfo* info = nullptr;
};
static_assert(std::is_trivially_destructible_v<ResourceHandle>);

[[nodiscard]] std::string metaKeyOf(ResourceKind kind) {
    return std::string("aoui.resourceid.") + resourceTypeName(kind);
}

[[nodiscard]] const ResourceHandle* handleAt(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA)
        return nullptr;
    // Authenticate the userdata itself, before reading a ResourceHandle. Other
    // API objects can have smaller storage, even when the Lua value is userdata.
    lua_pushvalue(L, index);
    lua_getfield(L, LUA_REGISTRYINDEX, kCacheKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 2);
        return nullptr;
    }
    lua_insert(L, -2);
    lua_rawget(L, -2);
    const bool ours = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return ours ? static_cast<const ResourceHandle*>(lua_touserdata(L, index)) : nullptr;
}

[[nodiscard]] const ResourceHandle& checkHandle(lua_State* L) {
    const ResourceHandle* const handle = handleAt(L, 1);
    if (handle == nullptr) {
        luaL_error(L, "resource id expected");
        std::unreachable();
    }
    return *handle;
}

void pushOptionalText(lua_State* L, const QString& text, const char* key) {
    if (text.isEmpty())
        return; // "or nil" in the docs means the key is absent, not nil-valued
    pushWString(L, text);
    lua_setfield(L, -2, key);
}

// These types require description and image even when a fixture has no
// localized text or the client texture cannot be resolved.
void pushResourceDetails(lua_State* L, const ResourceInfo& info, const QString& description,
                         const QString& imageRef = {}) {
    pushWString(L, description);
    lua_setfield(L, -2, "description");
    if (info.image != nullptr || !info.imageSysName.empty())
        pushTextureId(L, info.image, info.imageSysName);
    else
        pushGameTextureId(L, info.sysName.toStdString(), imageRef.toStdString());
    lua_setfield(L, -2, "image");
}

void pushCurrencyFields(lua_State* L, const ResourceInfo& info) {
    auto& host = worldOf(L);
    int maximum = 0;
    for (const auto& currency : host.settings().currencies) {
        if (currency.sysName != info.sysName)
            continue;
        maximum = currency.maxValue;
        if (!currency.category.isEmpty()) {
            const auto& id = host.resources().intern(
                ResourceKind::CurrencyCategory, currency.category,
                ResourceInfo{.name = currency.category, .sysName = currency.category});
            pushResourceId(L, ResourceKind::CurrencyCategory, id);
            lua_setfield(L, -2, "category");
        }
        break;
    }
    pushResourceDetails(L, info, info.description);
    pushLuaText(L, info.sysName);
    lua_setfield(L, -2, "sysName");
    lua_pushinteger(L, maximum);
    lua_setfield(L, -2, "maxValue");
    // The fixture models ordinary visible currencies in the avatar's purse.
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "hideMaxValue");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "isCoupon");
    constexpr auto storage = "ENUM_CURRENCY_STORAGE_AVATAR";
    constexpr auto mode = "ENUM_CURRENCY_VISUALIZE_MODE_SHOW";
    lua_getglobal(L, storage);
    lua_setfield(L, -2, "storage");
    lua_pushstring(L, storage);
    lua_setfield(L, -2, "sysStorage");
    lua_getglobal(L, mode);
    lua_setfield(L, -2, "visualizeMode");
    lua_pushstring(L, mode);
    lua_setfield(L, -2, "sysVisualizeMode");
}

void pushSkillFields(lua_State* L, const ResourceInfo& info) {
    const auto& host = worldOf(L);
    const auto* skill = host.sheet().skillNamed(info.sysName);
    pushResourceDetails(L, info, info.description);
    pushLuaText(L, info.sysName);
    lua_setfield(L, -2, "sysName");
    lua_pushboolean(L, skill && skill->exp.has_value() ? 1 : 0);
    lua_setfield(L, -2, "useLevels");
    const auto& settings = host.settings();
    if (!settings.alchemy.skill.isEmpty() && info.sysName == settings.alchemy.skill)
        lua_getglobal(L, "CRAFTING_SKILL_ALCHEMY");
    else if (!settings.craftSkill.isEmpty() && info.sysName == settings.craftSkill)
        lua_getglobal(L, "CRAFTING_SKILL_DICE_CRAFT");
    else
        lua_getglobal(L, "CRAFTING_SKILL_UNKNOWN");
    lua_setfield(L, -2, "type");
}

void pushRecipeFields(lua_State* L, const ResourceInfo& info) {
    const auto& host = worldOf(L);
    QString name = info.name;
    QString description = info.description;
    QString result;
    if (const auto* dice = host.craft().diceRecipe(info.sysName)) {
        name = dice->name;
        description = dice->description;
        result = dice->defaultItemSysName;
    } else if (const auto* alchemy = host.alchemyRecipe(info.sysName)) {
        name = alchemy->name;
        description = alchemy->description;
        result = alchemy->result;
    }
    if (!name.isEmpty()) {
        pushWString(L, name);
        lua_setfield(L, -2, "name");
    }
    const auto* item = result.isEmpty() ? nullptr : host.items().uniqueResourceBySysName(result);
    pushResourceDetails(L, info, description, item ? item->imageRef : QString{});
}

void pushCharacterClassFields(lua_State* L, const ResourceInfo& info) {
    pushLuaText(L, info.sysName);
    lua_setfield(L, -2, "className");

    // The fixture records these properties per player. In roster order the
    // avatar supplies the defaults for their own class.
    const FixtureUnit* member = nullptr;
    for (const auto* slot : worldOf(L).roster().live()) {
        if (slot->unit.player && slot->unit.className == info.sysName) {
            member = &slot->unit;
            break;
        }
    }
    const auto mana = member != nullptr ? member->manaType : ManaType::None;
    lua_pushinteger(L, std::to_underlying(mana));
    lua_setfield(L, -2, "manaType");
    // The class card gives the prefix. Use the suffixes of MANA_TYPE_*.
    switch (mana) {
    case ManaType::Mana:
        lua_pushliteral(L, "ENUM_ManaType_MANA");
        break;
    case ManaType::Energy:
        lua_pushliteral(L, "ENUM_ManaType_ENERGY");
        break;
    case ManaType::None:
        lua_pushliteral(L, "ENUM_ManaType_NONE");
        break;
    }
    lua_setfield(L, -2, "sysManaType");
    pushWString(L, member != nullptr ? member->greatClassLabel : QString{});
    lua_setfield(L, -2, "greatName");
    pushWString(L, member != nullptr ? member->raceClassLabel : QString{});
    lua_setfield(L, -2, "raceClassName");
    // Fixtures currently list no abilities or spells shared with incarnations.
    lua_newtable(L);
    lua_setfield(L, -2, "sharedAbilities");
    lua_newtable(L);
    lua_setfield(L, -2, "sharedSpells");
}

void pushMedalDetails(lua_State* L, const ResourceHandle& handle) {
    const auto& info = *handle.info;
    pushResourceDetails(L, info, info.description);
    for (const auto& medal : worldOf(L).catalogues().medals()) {
        if (handle.kind == ResourceKind::Medal && medal.sysName == info.sysName) {
            lua_pushboolean(L, medal.canLink ? 1 : 0);
            lua_setfield(L, -2, "canLink");
            return;
        }
        if (handle.kind != ResourceKind::MedalRank)
            continue;
        for (const auto& rank : medal.ranks) {
            if (rank.sysName != info.sysName)
                continue;
            lua_pushinteger(L, rank.completeProgress);
            lua_setfield(L, -2, "completeProgress");
            lua_pushinteger(L, rank.score);
            lua_setfield(L, -2, "score");
            lua_newtable(L);
            pushWString(L, rank.rewardDescription);
            lua_setfield(L, -2, "description");
            lua_setfield(L, -2, "reward");
            return;
        }
    }
}

void pushMountTalentFields(lua_State* L, const ResourceInfo& info) {
    auto& host = worldOf(L);
    const auto* talent = host.mounts().talent(info.sysName);
    if (!talent)
        return;
    lua_pushinteger(L, talent->price);
    lua_setfield(L, -2, "price");
    const auto resource = [&](ResourceKind kind, const QString& name) {
        pushResourceId(
            L, kind,
            host.resources().intern(kind, name, ResourceInfo{.name = name, .sysName = name}));
    };
    if (!talent->unlock.isEmpty()) {
        resource(ResourceKind::Unlock, talent->unlock);
        lua_setfield(L, -2, "unlock");
    }
    lua_newtable(L);
    int index = 0;
    for (const auto& item : talent->unlockItems) {
        resource(ResourceKind::Item, item);
        lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, -2, "unlockItems");
}

void pushFactionFields(lua_State* L, const ResourceInfo& info) {
    // "sysName: string or nil", "hide", "hideNotification"
    if (!info.sysName.isEmpty()) {
        pushLuaText(L, info.sysName);
        lua_setfield(L, -2, "sysName");
    }
    lua_pushboolean(L, info.hide ? 1 : 0);
    lua_setfield(L, -2, "hide");
    lua_pushboolean(L, info.hideNotification ? 1 : 0);
    lua_setfield(L, -2, "hideNotification");
}

void pushLfgDestinationFields(lua_State* L, const ResourceInfo& info) {
    auto& host = worldOf(L);
    const auto& queues = host.queues();
    const auto index = queues.destinationNamed(info.sysName);
    if (const auto* destination = index ? queues.destination(*index) : nullptr;
        destination && !destination->category.isEmpty()) {
        const auto kind = ResourceKind::LfgDestinationCategory;
        const auto& name = destination->category;
        pushResourceId(
            L, kind,
            host.resources().intern(kind, name, ResourceInfo{.name = name, .sysName = name}));
        lua_setfield(L, -2, "category");
    }
}

void pushGoalFields(lua_State* L, const ResourceInfo& info) {
    pushWString(L, info.name);
    lua_setfield(L, -2, "title");
    pushWString(L, info.description);
    lua_setfield(L, -2, "description");
    pushOptionalText(L, info.shortDescription, "shortDescription");
    lua_newtable(L);
    int at = 0;
    for (const ResourceInfo& stage : info.goalStages) {
        pushResourceId(L, ResourceKind::Goal, stage);
        lua_rawseti(L, -2, ++at);
    }
    lua_setfield(L, -2, "stages");
}

void pushVisualShipFields(lua_State* L, const ResourceInfo& info) {
    // The hull adds the one field no other resource has: which way the
    // interface draws this ship's cannons.
    pushOptionalText(L, info.description, "description");
    if (info.image != nullptr || !info.imageSysName.empty()) {
        pushTextureId(L, info.image, info.imageSysName);
        lua_setfield(L, -2, "image");
    }
    if (!info.sysCannonVisualType.isEmpty()) {
        pushLuaText(L, info.sysCannonVisualType);
        lua_setfield(L, -2, "sysCannonVisualType");
        lua_getglobal(L, info.sysCannonVisualType.toUtf8().constData());
        lua_setfield(L, -2, "cannonVisualType");
    }
}

void pushSocketFields(lua_State* L, const ResourceInfo& info) {
    lua_pushinteger(L, info.gemSlot);
    lua_setfield(L, -2, "gemSlot");
    lua_getglobal(L, info.socketQuality.toUtf8().constData());
    lua_setfield(L, -2, "quality");
}

void pushItemFields(lua_State* L, const ResourceInfo& info) {
    const auto* item = worldOf(L).items().findByResourceId(info.key);
    pushResourceDetails(L, info, item ? item->description : info.description,
                        item ? item->imageRef : QString{});
}

void pushBattlegroundMarkFields(lua_State* L, const ResourceInfo& info) {
    pushLuaText(L, info.sysName);
    lua_setfield(L, -2, "sysName");
    // BattlegroundMarkId uses a wide icon identifier, not a TextureId.
    pushWString(L, QString::fromStdString(info.imageSysName));
    lua_setfield(L, -2, "image");
}

// Which fields this kind's GetInfo() publishes. A switch without a default, so
// that a kind added to the enum stops compiling here rather than quietly
// answering with a faction's shape.
void pushResourceInfo(lua_State* L, const ResourceHandle& handle) {
    const ResourceInfo& info = *handle.info;
    lua_newtable(L);
    if (handle.kind != ResourceKind::Tutorial && handle.kind != ResourceKind::TutorialCategory &&
        handle.kind != ResourceKind::MountTalentGroup) {
        pushWString(L, info.name);
        lua_setfield(L, -2, "name");
    }
    switch (handle.kind) {
        case ResourceKind::Faction:
            pushFactionFields(L, info);
            break;
        case ResourceKind::CharacterForm:
            pushLuaText(L, info.sysName);
            lua_setfield(L, -2, "sysName");
            [[fallthrough]];
        case ResourceKind::Glossary:
            pushTextureId(L, info.image,
                          info.imageSysName.empty() ? info.sysName.toStdString()
                                                    : info.imageSysName);
            lua_setfield(L, -2, "image");
            break;
        case ResourceKind::UnlockCategory:
            pushLuaText(L, info.name);
            lua_setfield(L, -2, "name");
            pushLuaText(L, info.sysName);
            lua_setfield(L, -2, "sysName");
            break;
        case ResourceKind::Rule:
        case ResourceKind::GuildRank:
            pushLuaText(L, info.sysName);
            lua_setfield(L, -2, "sysName");
            pushWString(L, info.description);
            lua_setfield(L, -2, "description");
            break;
        case ResourceKind::BattlegroundMark:
            pushBattlegroundMarkFields(L, info);
            break;
        case ResourceKind::InstancedEventCategory:
            // The deprecated free pass is unavailable on 18.0.
            lua_pushboolean(L, 0);
            lua_setfield(L, -2, "allowDummyPass");
            [[fallthrough]];
        case ResourceKind::LfgDestinationCategory:
            pushLuaText(L, info.sysName);
            lua_setfield(L, -2, "sysName");
            break;
        case ResourceKind::LfgDestination:
            pushLfgDestinationFields(L, info);
            break;
        case ResourceKind::CharacterClass:
            pushCharacterClassFields(L, info);
            break;
        case ResourceKind::CurrencyCategory:
            pushLuaText(L, info.description);
            lua_setfield(L, -2, "description");
            pushLuaText(L, info.sysName);
            lua_setfield(L, -2, "sysName");
            break;
        case ResourceKind::Currency:
            pushCurrencyFields(L, info);
            break;
        case ResourceKind::Skill:
            pushSkillFields(L, info);
            break;
        case ResourceKind::Recipe:
            pushRecipeFields(L, info);
            break;
        case ResourceKind::Socket:
            pushSocketFields(L, info);
            break;
        case ResourceKind::Item:
            pushItemFields(L, info);
            break;
        case ResourceKind::ItemClass:
        case ResourceKind::Spell:
        case ResourceKind::Ability:
        case ResourceKind::Unlock:
        case ResourceKind::Emote:
        case ResourceKind::MapModifier:
        case ResourceKind::MapMarker:
        case ResourceKind::OrderBonus:
        case ResourceKind::BillingBonus:
        case ResourceKind::Wishmaster:
        case ResourceKind::InstancedEvent:
        case ResourceKind::ShipSkin:
        case ResourceKind::AstralSector:
        case ResourceKind::Buff:
        case ResourceKind::Variable:
        case ResourceKind::SpecialStat:
        case ResourceKind::ActionGroup:
        case ResourceKind::ComponentProperty:
        case ResourceKind::ItemCategory:
        case ResourceKind::ZodiacSign:
        case ResourceKind::SetBonus:
        case ResourceKind::LootGroup:
        case ResourceKind::Quest:
            // "description: WString - описание" + "image: TextureId - иконка"
            pushOptionalText(L, info.description, "description");
            if (info.image != nullptr) {
                pushTextureId(L, info.image, info.imageSysName);
                lua_setfield(L, -2, "image");
            }
            break;
        case ResourceKind::Goal:
            pushGoalFields(L, info);
            break;
        case ResourceKind::MountTalent:
            pushOptionalText(L, info.description, "description");
            pushMountTalentFields(L, info);
            break;
        case ResourceKind::MountTalentGroup:
            break;
        case ResourceKind::VisualShip:
            pushVisualShipFields(L, info);
            break;
        case ResourceKind::MedalRank:
        case ResourceKind::Medal:
            pushMedalDetails(L, handle);
            break;
        case ResourceKind::Auction:
            pushResourceDetails(L, info, info.description);
            break;
        case ResourceKind::Banner:
        case ResourceKind::Portrait:
            pushWString(L, info.description);
            lua_setfield(L, -2, "description");
            pushTextureId(L, info.image,
                          info.imageSysName.empty() ? info.name.toStdString() : info.imageSysName);
            lua_setfield(L, -2, handle.kind == ResourceKind::Portrait ? "portrait" : "banner");
            break;
        case ResourceKind::Title:
        case ResourceKind::Tutorial:
        case ResourceKind::TutorialCategory:
        case ResourceKind::PostType:
        case ResourceKind::ForgeRecipe:
        case ResourceKind::ForgeTier:
        case ResourceKind::ReforgeResource:
        case ResourceKind::CheckroomCategory:
        case ResourceKind::CheckroomCollection:
        case ResourceKind::Decal:
            break;
    }
}

int resourceGetInfo(lua_State* L) {
    pushResourceInfo(L, checkHandle(L));
    return 1;
}

// "путь к ресурсу" -- debug information, and a run that does not know it says
// so by not answering rather than by making one up.
int resourceGetPath(lua_State* L) {
    const ResourceHandle& handle = checkHandle(L);
    if (handle.info->path.isEmpty())
        return 0;
    pushLuaText(L, handle.info->path);
    return 1;
}

// The identity behind the id, as a value that can key a table. The handle is
// already one object per resource, so this is that object's address rather
// than an invented number.
int resourceGetInstanceId(lua_State* L) {
    // const_cast: Lua's light userdata is a void*, and this pointer is only
    // ever compared, never written through (см. docs/guideline-exceptions.md#15).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    lua_pushlightuserdata(L, const_cast<ResourceInfo*>(checkHandle(L).info));
    return 1;
}

[[nodiscard]] bool sameResource(lua_State* L) {
    const ResourceHandle* const a = handleAt(L, 1);
    const ResourceHandle* const b = handleAt(L, 2);
    return a != nullptr && b != nullptr && a->kind == b->kind && a->info == b->info;
}

int resourceIsEqual(lua_State* L) {
    lua_pushboolean(L, sameResource(L) ? 1 : 0);
    return 1;
}

int resourceEquals(lua_State* L) {
    lua_pushboolean(L, sameResource(L) ? 1 : 0);
    return 1;
}

int resourceToString(lua_State* L) {
    const ResourceHandle& handle = checkHandle(L);
    lua_pushfstring(L, "%s(%s)", resourceTypeName(handle.kind),
                    handle.info->sysName.isEmpty()
                        ? handle.info->name.toUtf8().constData()
                        : handle.info->sysName.toUtf8().constData());
    return 1;
}

// Keep direct reads of the two fields the old class table exposed.
// All other keys use the same resource methods as any other ResourceId.
int classIndex(lua_State* L) {
    const auto& handle = checkHandle(L);
    const auto key = luaTextAt(L, 2);
    if (key == u"className")
        pushLuaText(L, handle.info->sysName);
    else if (key == u"name")
        pushWString(L, handle.info->name);
    else {
        lua_pushvalue(L, 2);
        lua_rawget(L, lua_upvalueindex(1));
    }
    return 1;
}

void pushMetatable(lua_State* L, ResourceKind kind) {
    if (luaL_newmetatable(L, metaKeyOf(kind).c_str()) == 0)
        return; // already built for this kind
    lua_pushstring(L, resourceTypeName(kind));
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, resourceToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, resourceEquals);
    lua_setfield(L, -2, "__eq");
    // __index is a TABLE of functions, as everywhere else in this emulator:
    // the client's own scripts decide whether a name is a method with
    // `type(value[key]) == "function"`.
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"GetInfo", resourceGetInfo},
             {"GetPath", resourceGetPath},
             {"GetInstanceId", resourceGetInstanceId},
             {"GetIntId", resourceIntId},
             {"IsEqual", resourceIsEqual}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    if (kind == ResourceKind::CharacterClass)
        lua_pushcclosure(L, classIndex, 1);
    lua_setfield(L, -2, "__index");
}

} // namespace

const char* resourceTypeName(ResourceKind kind) noexcept {
    switch (kind) {
        case ResourceKind::Title:       return "TitleId";
        case ResourceKind::GuildRank:   return "GuildRankId";
        case ResourceKind::Auction:     return "AuctionId";
        case ResourceKind::Banner:      return "BannerId";
        case ResourceKind::Portrait:    return "PortraitId";
        case ResourceKind::Faction:     return "FactionId";
        case ResourceKind::Item:        return "ItemId";
        case ResourceKind::Socket:
            return "SocketId";
        case ResourceKind::ItemClass:   return "ItemClassId";
        case ResourceKind::Spell:       return "SpellId";
        case ResourceKind::Ability:     return "AbilityId";
        case ResourceKind::Unlock:      return "UnlockId";
        case ResourceKind::Emote:       return "EmoteId";
        case ResourceKind::MapModifier: return "MapModifierId";
        case ResourceKind::MapMarker:   return "InterfaceMapMarkerId";
        case ResourceKind::Quest:       return "QuestId";
        case ResourceKind::Currency:    return "CurrencyId";
        case ResourceKind::CheckroomCategory:   return "CheckRoomCategoryId";
        case ResourceKind::CheckroomCollection: return "CheckRoomCollectionId";
        case ResourceKind::Medal:               return "MedalId";
        case ResourceKind::Tutorial:            return "TutorialId";
        case ResourceKind::TutorialCategory:    return "TutorialCategoryId";
        case ResourceKind::PostType:            return "PostTypeId";
        case ResourceKind::Recipe:              return "RecipeId";
        case ResourceKind::ForgeRecipe:         return "ForgeRecipeId";
        case ResourceKind::ForgeTier:           return "ForgeResourceId";
        case ResourceKind::ReforgeResource:     return "ReforgeResourceId";
        case ResourceKind::Rule:                return "RuleId";
        case ResourceKind::OrderBonus:          return "OrderBonusId";
        case ResourceKind::BillingBonus:        return "BillingBonusId";
        case ResourceKind::Wishmaster:          return "WishmasterResourceId";
        case ResourceKind::InstancedEvent:      return "InstancedEventResourceId";
        case ResourceKind::InstancedEventCategory: return "InstancedEventCategoryId";
        case ResourceKind::LfgDestination:      return "LfgDestinationId";
        case ResourceKind::LfgDestinationCategory: return "LfgDestinationCategoryId";
        case ResourceKind::BattlegroundMark:    return "BattlegroundMarkId";
        case ResourceKind::VisualShip:          return "VisualShipId";
        case ResourceKind::ShipSkin:            return "ShipSkinId";
        case ResourceKind::AstralSector:        return "AstralSectorId";
        case ResourceKind::Buff:                return "BuffId";
        case ResourceKind::Skill:               return "SkillId";
        case ResourceKind::Variable:            return "VariableId";
        case ResourceKind::SpecialStat:         return "SpecialStatId";
        case ResourceKind::Glossary:            return "GlossaryId";
        case ResourceKind::UnlockCategory:      return "UnlockCategoryId";
        case ResourceKind::CurrencyCategory:    return "CurrencyCategoryId";
        case ResourceKind::ActionGroup:         return "ActionGroupId";
        case ResourceKind::CharacterClass:      return "CharacterClassId";
        case ResourceKind::ComponentProperty:   return "ComponentPropertyId";
        case ResourceKind::ItemCategory:        return "ItemCategoryId";
        case ResourceKind::ZodiacSign:          return "ZodiacSignId";
        case ResourceKind::CharacterForm:       return "CharacterFormId";
        case ResourceKind::Goal:                return "GoalId";
        case ResourceKind::SetBonus:            return "SetBonusId";
        case ResourceKind::MountTalent:         return "MountTalentId";
        case ResourceKind::MountTalentGroup:    return "MountTalentGroupId";
        case ResourceKind::LootGroup:           return "LootGroupId";
        case ResourceKind::MedalRank:           return "MedalRankId";
        case ResourceKind::Decal:               return "DecalObjectId";
    }
    std::unreachable();
}

// `info` is taken BY VALUE on purpose: it is moved into the map on the very
// next line, so a caller with a temporary pays one move, not a copy. The check
// does not follow the move through try_emplace's forwarding and reads the
// parameter as const-reference-only (см. docs/guideline-exceptions.md#19).
// The signature does not fit one line, so the range form carries the waiver.
// NOLINTBEGIN(performance-unnecessary-value-param)
const ResourceInfo& ResourceTable::intern(ResourceKind kind, const QString& key,
                                          ResourceInfo info) {
    const auto [at, inserted] = byKey_.try_emplace(std::pair{kind, key}, std::move(info));
    if (inserted) {
        at->second.key = at->first.second;
        if (at->second.intId > 0) {
            const auto [entry, unique] = byIntId_.try_emplace(at->second.intId, kind, &at->second);
            if (!unique)
                at->second.intId = 0;
        }
    }
    return at->second;
}
// NOLINTEND(performance-unnecessary-value-param)

const ResourceInfo* ResourceTable::find(ResourceKind kind, const QString& key) const {
    const auto it = byKey_.find(std::pair{kind, key});
    return it == byKey_.end() ? nullptr : &it->second;
}

bool ResourceTable::pushByIntId(lua_State* L, int id) const {
    const auto found = byIntId_.find(id);
    if (found == byIntId_.end())
        return false;
    const auto [kind, info] = found->second;
    pushResourceId(L, kind, *info);
    return true;
}

int resourceIntId(lua_State* L) {
    const ResourceHandle* const handle = handleAt(L, 1);
    if (handle == nullptr || handle->info->intId <= 0)
        return 0;
    lua_pushinteger(L, handle->info->intId);
    return 1;
}

void ResourceTable::loadGoals(std::span<const FixtureGoal> goals) {
    const auto internGoal = [this](const FixtureGoal& goal) -> const ResourceInfo& {
        return intern(ResourceKind::Goal, goal.sysName,
                      ResourceInfo{.name = goal.title,
                                   .sysName = goal.sysName,
                                   .description = goal.description,
                                   .shortDescription = goal.shortDescription});
    };
    // A stage may also be listed in its own right. Intern the definitions
    // before their references so a shorter stage record never masks the full one.
    for (const FixtureGoal& goal : goals)
        static_cast<void>(internGoal(goal)); // creates the node linked below
    for (const FixtureGoal& goal : goals) {
        auto& stages = byKey_.at({ResourceKind::Goal, goal.sysName}).goalStages;
        if (!stages.empty())
            continue;
        for (const FixtureGoal& stage : goal.stages)
            stages.emplace_back(internGoal(stage));
    }
}

void pushResourceId(lua_State* L, ResourceKind kind, const ResourceInfo& info) {
    // reinterpret_cast: the address is used only as a cache key -- one userdata
    // per resource per run, which is what a table keyed by resource needs
    // (см. docs/guideline-exceptions.md#15).
    const std::string key =
        std::string(resourceTypeName(kind)) + ':' +
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        std::to_string(reinterpret_cast<std::uintptr_t>(&info));
    lua_getfield(L, LUA_REGISTRYINDEX, kCacheKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kCacheKey);
    }
    lua_getfield(L, -1, key.c_str());
    if (lua_isuserdata(L, -1) != 0) {
        lua_remove(L, -2); // the cache; the id stays
        return;
    }
    lua_pop(L, 1);

    auto* const storage = static_cast<ResourceHandle*>(lua_newuserdata(L, sizeof(ResourceHandle)));
    std::construct_at(storage, ResourceHandle{.kind = kind, .info = &info});
    pushMetatable(L, kind);
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_pushboolean(L, 1);
    lua_rawset(L, -4); // reverse lookup for handleAt; this cache already owns every id
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, key.c_str());
    lua_remove(L, -2); // the cache
}

bool copyResourceId(lua_State* from, int at, lua_State* to) {
    const auto* handle = handleAt(from, at);
    if (handle == nullptr)
        return false;
    pushResourceId(to, handle->kind, *handle->info);
    return true;
}

bool isResourceId(lua_State* L, int index, std::optional<ResourceKind> kind) {
    const ResourceHandle* const handle = handleAt(L, index);
    return handle != nullptr && (!kind.has_value() || handle->kind == *kind);
}

const ResourceInfo* resourceIdAt(lua_State* L, int index, std::optional<ResourceKind> kind) {
    const ResourceHandle* const handle = handleAt(L, index);
    return handle != nullptr && (!kind || handle->kind == *kind) ? handle->info : nullptr;
}

} // namespace aoui::emu
