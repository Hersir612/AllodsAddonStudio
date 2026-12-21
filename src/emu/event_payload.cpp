#include "emu/event_payload.h"

#include <cstdint>
#include <type_traits>
#include <variant>

#include <lua.hpp>

#include "emu/lua_string.h"
#include "emu/resource_ids.h"
#include "emu/valued_object.h"
#include "emu/widget_binding.h"
#include "emu/world_ids.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {

namespace {

// One value, in the shapes the event docs name. Answers whether it wrote
// anything: a documented "or nil" field writes no key at all.
[[nodiscard]] bool pushValue(lua_State* L, const EventValue& value) {
    return std::visit(
            [L](const auto& held) {
                using Held = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<Held, std::monostate>) {
                    return false; // "or nil": the field is simply not there
                } else if constexpr (std::is_same_v<Held, bool>) {
                    lua_pushboolean(L, held ? 1 : 0);
                } else if constexpr (std::is_same_v<Held, std::int64_t>) {
                    lua_pushnumber(L, static_cast<lua_Number>(held));
                } else if constexpr (std::is_same_v<Held, double>) {
                    lua_pushnumber(L, held);
                } else if constexpr (std::is_same_v<Held, Ascii>) {
                    pushLuaText(L, held.text);
                } else if constexpr (std::is_same_v<Held, Wide>) {
                    pushWString(L, held.text);
                } else if constexpr (std::is_same_v<Held, ObjectRef>) {
                    // "or nil" for the buff half: an event about a creature
                    // and an event about one of its effects carry the same
                    // field, and which one it is decides the subject.
                    pushObjectId(L, held.buff.has_value()
                                        ? ObjectSubject{BuffRef{.unit = held.unit,
                                                                .buff = *held.buff}}
                                        : ObjectSubject{CreatureRef{.unit = held.unit}});
                } else if constexpr (std::is_same_v<Held, ItemObjectRef>) {
                    pushObjectId(L, ObjectSubject{emu::ItemRef{.item = held.item}});
                } else if constexpr (std::is_same_v<Held, UniqueRef>) {
                    pushUniqueId(L, held.unit);
                } else if constexpr (std::is_same_v<Held, ObjectList>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const SlotId unit : held.units) {
                        pushObjectId(L, unit);
                        lua_rawseti(L, -2, ++at);
                    }
                } else if constexpr (std::is_same_v<Held, UniqueList>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const SlotId unit : held.units) {
                        pushUniqueId(L, unit);
                        lua_rawseti(L, -2, at++); // "индексируется [0...]"
                    }
                } else if constexpr (std::is_same_v<Held, ValuedItem>) {
                    pushValuedObject(L,
                                     ValuedObjectContents{.type = ValuedObjectType::Item,
                                                          .subject = ItemRef{.item = held.item}});
                } else if constexpr (std::is_same_v<Held, RollResults>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const auto& result : held.entries) {
                        lua_newtable(L);
                        if (result.unit) {
                            pushObjectId(L, *result.unit);
                            lua_setfield(L, -2, "looterId");
                        }
                        pushWString(L, result.name);
                        lua_setfield(L, -2, "looterName");
                        lua_pushinteger(L, result.roll);
                        lua_setfield(L, -2, "roll");
                        lua_rawseti(L, -2, at++);
                    }
                } else if constexpr (std::is_same_v<Held, SubjectRef>) {
                    pushObjectId(L, held.subject);
                } else if constexpr (std::is_same_v<Held, ResourceRef>) {
                    // Null is the same "or nil" every other handle answers with:
                    // a resource the world never interned is not a resource.
                    if (held.info == nullptr)
                        return false;
                    pushResourceId(L, held.kind, *held.info);
                } else if constexpr (std::is_same_v<Held, WidgetRef>) {
                    // A null one is the docs' "WidgetSafe or nil" -- nothing
                    // under the cursor -- and writes no key at all, so a filter
                    // treats it the same way it treats every other absent field.
                    if (held.widget == nullptr)
                        return false;
                    pushWidget(L, *held.widget);
                } else if constexpr (std::is_same_v<Held, ResourceList>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const ResourceInfo* const info : held.infos) {
                        if (info == nullptr)
                            continue;
                        pushResourceId(L, held.kind, *info);
                        lua_rawseti(L, -2, ++at); // "индексация начинается с 1"
                    }
                } else if constexpr (std::is_same_v<Held, CraftDice>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const auto face : held.values) {
                        lua_pushinteger(L, face);
                        lua_rawseti(L, -2, at++); // one entry per slot, starting at zero
                    }
                } else if constexpr (std::is_same_v<Held, LfgRoles>) {
                    lua_newtable(L);
                    int at = 0;
                    for (const auto role : held.roles) {
                        lua_pushinteger(L, std::to_underlying(role));
                        lua_rawseti(L, -2, ++at); // same list shape as lfgLib.GetRoles()
                    }
                } else if constexpr (std::is_same_v<Held, ConstantRef>) {
                    // Through the guarded globals, on purpose: a name nobody
                    // declared is reported where every other undeclared read is,
                    // and the field is then simply absent.
                    lua_getglobal(L, held.name.toUtf8().constData());
                    if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        return false;
                    }
                }
                return true;
            },
            value);
}

} // namespace

void EventPayload::push(lua_State* L) const {
    // The events whose params ARE one value: see EventPayload::whole.
    if (whole_.has_value()) {
        if (!pushValue(L, *whole_))
            lua_newtable(L); // nothing to say still leaves a table, as every event does
        return;
    }
    lua_newtable(L);
    for (const auto& [name, value] : fields_) {
        if (!pushValue(L, value))
            continue;
        // AstralSectorCheckJumpResult wraps the avatar name in two one-based
        // arrays. The fixture models one per-player restriction, the tier.
        if (std::string_view{name} == "failEntries" && std::holds_alternative<Wide>(value)) {
            lua_createtable(L, 1, 0);
            lua_insert(L, -2);
            lua_rawseti(L, -2, 1);
            lua_createtable(L, 0, 2);
            lua_insert(L, -2);
            lua_setfield(L, -2, "names");
            lua_pushliteral(L, "ENUM_FailType_LowTierLevel");
            lua_setfield(L, -2, "failType");
            lua_createtable(L, 1, 0);
            lua_insert(L, -2);
            lua_rawseti(L, -2, 1);
        }
        lua_setfield(L, -2, name);
    }
}

} // namespace aoui::emu
