#include "emu/host_conditions.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"

namespace aoui::emu {
namespace {

int avatarGetItemClassList(lua_State* L) {
    auto& world = worldOf(L);
    const auto items = world.items().entries();
    lua_newtable(L);
    int index = 0;
    for (const QString& name : world.avatar().itemClasses) {
        const auto example = std::ranges::find(items, name, &FixtureItem::itemClassSysName);
        const auto label = example == items.end() ? name : example->itemClassName;
        const auto& resource = world.resources().intern(
            ResourceKind::ItemClass, name, ResourceInfo{.name = label, .sysName = name});
        pushResourceId(L, ResourceKind::ItemClass, resource);
        lua_rawseti(L, -2, index++);
    }
    return 1;
}

enum class Destination : std::uint8_t { Item, Slot };

template <Destination To>
int itemDressConditions(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    const auto& world = worldOf(L);
    const FixtureItem* const item = id ? world.items().find(*id) : nullptr;
    if (item == nullptr)
        return 0;
    const std::optional<DressSlot> slot =
        To == Destination::Slot ? std::optional{enumAt(indexArgument(L, 2), DressSlot::Undressable)
                                                    .value_or(DressSlot::Undressable)}
                                : std::nullopt;
    auto failed = dressFailures(world, *item, slot);
    constexpr int kIgnored = To == Destination::Slot ? 3 : 2;
    if (lua_istable(L, kIgnored)) {
        lua_pushnil(L);
        while (lua_next(L, kIgnored) != 0) {
            if (const auto name = luaTextAt(L, -1))
                failed.removeAll(*name);
            lua_pop(L, 1);
        }
    }
    lua_newtable(L);
    if (failed.isEmpty())
        lua_pushliteral(L, "ENUM_DressResult_Success");
    else
        pushLuaText(L, failed.front());
    lua_setfield(L, -2, "sysFirstCondition");
    lua_newtable(L);
    for (const auto& code : failed) {
        pushLuaText(L, code);
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "failedConditions");
    return 1;
}

int objectSetControl3DForProjected(lua_State* L) {
    bindingFor(L).setProjectionControl(WidgetBinding::checkControl3D(L, 1));
    return 0;
}

} // namespace

QStringList dressFailures(const WorldHost& world, const FixtureItem& item,
                          std::optional<DressSlot> slot) {
    const auto& avatar = world.avatar();
    const auto target = slot.value_or(item.dressSlot.value_or(DressSlot::Undressable));
    const auto named = QString::fromLatin1(enumName(kDressSlotNames, target));
    QStringList failed;
    if (target == DressSlot::Undressable ||
        (target != item.dressSlot && !item.compatibleSlots.contains(named)))
        failed << (slot ? QStringLiteral("ENUM_DressResult_WrongSlot")
                        : QStringLiteral("ENUM_DressResult_Undressable"));
    if (!avatar.itemClasses.isEmpty() && !item.itemClassSysName.isEmpty() && item.dressSlot &&
        !avatar.itemClasses.contains(item.itemClassSysName))
        failed << QStringLiteral("ENUM_DressResult_WrongCharacterClass");
    const auto* level = atOrNull(world.settings().dressSlotLevels, std::to_underlying(target));
    if (item.requiredLevel > avatar.level || (level && *level > avatar.level))
        failed << QStringLiteral("ENUM_DressResult_WrongCreatureLevel");
    const auto unlock = std::ranges::find(avatar.slotUnlocks, named, &FixtureSlotUnlock::slot);
    if (unlock != avatar.slotUnlocks.end() && !unlock->fullyUnlocked &&
        !unlock->qualities.contains(QString::fromLatin1(enumName(kItemQualityNames, item.quality))))
        failed << QStringLiteral("ENUM_DressResult_SlotLocked");
    if (avatar.inCombat)
        failed << QStringLiteral("ENUM_DressResult_InCombat");
    return failed;
}

void installConditionLibraries(LuaVm& vm) {
    lua_State* const state = vm.state();
    installLibrary(state, "avatar", {{"GetItemClassList", avatarGetItemClassList}});
    installLibrary(state, "itemLib",
                   {{"GetDressConditions", itemDressConditions<Destination::Item>},
                    {"GetDressToSlotConditions", itemDressConditions<Destination::Slot>}});
    installLibrary(state, "object", {{"SetControl3DForProjected", objectSetControl3DForProjected}});
}

} // namespace aoui::emu
