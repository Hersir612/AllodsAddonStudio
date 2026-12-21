#include "emu/host_options.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/world_ids.h"
#include "emu/world_options.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] OptionWorld& optionsOf(lua_State* L) { return worldOf(L).options(); }

void pushOptionId(lua_State* L, OptionLevel level, std::size_t entry) {
    pushObjectId(L, ObjectSubject{OptionEntryRef{.kind = level, .entry = entry}});
}

// Client 18 id lists are Lua sequences. Option value indices remain zero-based.
void pushIdList(lua_State* L, OptionLevel level, const std::vector<std::size_t>& entries) {
    lua_newtable(L);
    for (const auto& [at, entry] : std::views::enumerate(entries)) {
        pushOptionId(L, level, entry);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
}

// The children of one collection, when the id names the level that HAS that
// kind of child. GetGroupIds takes a page and GetBlockIds a group: handing
// either the other's id is a question about something that does not exist, and
// the empty list is the answer -- an addon walking the tree tests the list, not
// the id it passed.
template <OptionLevel Parent, OptionLevel Child>
int optionsGetChildIds(lua_State* L) {
    const std::optional<std::size_t> entry = objectIdOptionAt(L, 1, Parent);
    const FixtureOptionCollection* const collection =
        entry.has_value() ? optionsOf(L).collection(Parent, *entry) : nullptr;
    if (collection == nullptr) {
        lua_newtable(L);
        return 1;
    }
    pushIdList(L, Child, collection->children);
    return 1;
}

int optionsGetPageIds(lua_State* L) {
    const OptionWorld& options = optionsOf(L);
    std::vector<std::size_t> all;
    all.reserve(options.pages().size());
    for (std::size_t at = 0; at < options.pages().size(); ++at)
        all.push_back(at);
    pushIdList(L, OptionLevel::Page, all);
    return 1;
}

// The three fields every collection and every option shares, in the order both
// cards list them.
// Named at the call, because three bools in a row are three chances to pass
// them in the wrong order.
struct SharedFlags {
    bool enabled = false;
    bool needPreview = false;
    bool previewing = false;
};

void pushSharedFlags(lua_State* L, SharedFlags flags) {
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isEnabled", flags.enabled},
             {"isNeedPreview", flags.needPreview},
             {"isPreview", flags.previewing}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
}

int optionsGetCollectionInfo(lua_State* L) {
    const std::optional<OptionEntryRef> ref = objectIdOptionAt(L, 1);
    if (!ref.has_value() || ref->kind == OptionLevel::Option)
        return 0; // an option is not a collection; GetOptionInfo describes it
    const OptionWorld& options = optionsOf(L);
    const FixtureOptionCollection* const collection = options.collection(ref->kind, ref->entry);
    if (collection == nullptr)
        return 0;
    lua_newtable(L);
    pushSharedFlags(L, {.enabled = collection->enabled,
                        .needPreview = collection->needPreview,
                        .previewing = options.isPreviewing(ref->kind, ref->entry)});
    pushLuaText(L, collection->sysCustomType);
    lua_setfield(L, -2, "sysCustomType");
    pushWString(L, collection->name);
    lua_setfield(L, -2, "name");
    pushWString(L, collection->description);
    lua_setfield(L, -2, "description");
    return 1;
}

// "values: таблица - описание и данные для всех элементов диапазона значений
// опции ... если данная таблица не используется - она пуста". Indexed from 0,
// because currentIndex indexes INTO it and the range is documented as
// [0..valueCount - 1].
void pushOptionValues(lua_State* L, const FixtureOption& option) {
    lua_newtable(L);
    for (const auto& [at, value] : std::views::enumerate(option.values)) {
        lua_newtable(L);
        pushWString(L, value.name);
        lua_setfield(L, -2, "name");
        pushWString(L, value.description);
        lua_setfield(L, -2, "description");
        pushLuaText(L, value.stringValue);
        lua_setfield(L, -2, "stringValue");
        lua_pushnumber(L, value.floatValue);
        lua_setfield(L, -2, "floatValue");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "values");
}

[[nodiscard]] std::optional<std::size_t> optionArgument(lua_State* L) {
    return lua_type(L, 1) == LUA_TSTRING ? optionsOf(L).byCustomId(checkLuaText(L, 1))
                                         : objectIdOptionAt(L, 1, OptionLevel::Option);
}

int optionsGetOptionInfo(lua_State* L) {
    const auto entry = optionArgument(L);
    const OptionWorld& options = optionsOf(L);
    const FixtureOption* const option = entry.has_value() ? options.option(*entry) : nullptr;
    if (option == nullptr)
        return 0;
    // The state vector is built one-per-option, so a live option has one --
    // but this id came from an addon, and a nil deref would be its way to
    // crash the editor if that ever stopped holding.
    const OptionWorld::State* const state = options.state(*entry);
    if (state == nullptr)
        return 0;
    lua_newtable(L);
    pushSharedFlags(L, {.enabled = option->enabled,
                        .needPreview = option->needPreview,
                        .previewing = state->preview});
    lua_getglobal(L, enumName(kOptionDataNames, option->data));
    lua_setfield(L, -2, "dataType");
    lua_getglobal(L, enumName(kOptionViewNames, option->view));
    lua_setfield(L, -2, "viewType");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"sysCustomId", &option->sysCustomId}, {"sysCustomType", &option->sysCustomType}}) {
        pushLuaText(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"name", &option->name},
             {"description", &option->description},
             {"useAttemptWarning", &option->useAttemptWarning},
             {"minName", &option->minName},
             {"minDescription", &option->minDescription},
             {"maxName", &option->maxName},
             {"maxDescription", &option->maxDescription}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"currentIndex", state->currentIndex},
             {"defaultIndex", option->defaultIndex},
             {"baseIndex", state->baseIndex},
             {"valueCount", OptionWorld::rangeOf(*option)}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    pushOptionValues(L, *option);
    lua_pushboolean(L, option->restartToApply ? 1 : 0);
    lua_setfield(L, -2, "isRestartToApply");
    return 1;
}

enum class OptionRead : std::uint8_t { Enabled, Index, Value };

template <OptionRead Which>
int optionsRead(lua_State* L) {
    const auto entry = optionArgument(L);
    const auto* option = entry ? optionsOf(L).option(*entry) : nullptr;
    const auto* state = entry ? optionsOf(L).state(*entry) : nullptr;
    if (option == nullptr || state == nullptr)
        return 0;
    if constexpr (Which == OptionRead::Enabled) {
        if (option->data != OptionData::Boolean)
            return 0;
        lua_pushboolean(L, state->baseIndex != 0);
    } else {
        if (option->data != OptionData::Discrete && option->data != OptionData::DiscreteFloat)
            return 0;
        if constexpr (Which == OptionRead::Value) {
            const auto* value = atOrNull(option->values, state->baseIndex);
            if (value == nullptr)
                return 0;
            lua_pushnumber(L, value->floatValue);
            pushLuaText(L, value->stringValue);
            return 2;
        }
        lua_pushinteger(L, state->baseIndex);
    }
    return 1;
}

// Every option a writer moved, told to whoever is listening. The list comes
// from the world and names only options it changed, so an option whose value
// stayed put says nothing.
void announceAll(WorldHost& world, const std::vector<std::size_t>& changed) {
    for (const std::size_t entry : changed)
        if (const FixtureOption* const option = world.options().option(entry))
            world.announceOptionChanged(option->sysCustomId);
}

enum class OptionWrite : std::uint8_t { Enabled, Index };
template <OptionWrite Which>
int optionsWrite(lua_State* L) {
    const auto entry = optionArgument(L);
    const auto* option = entry ? optionsOf(L).option(*entry) : nullptr;
    if (option == nullptr || option->data == OptionData::Fixed ||
        ((option->data == OptionData::Boolean) != (Which == OptionWrite::Enabled)))
        return 0;
    if constexpr (Which == OptionWrite::Enabled)
        luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (!lua_isnoneornil(L, 3))
        luaL_checktype(L, 3, LUA_TBOOLEAN);
    const bool apply = lua_toboolean(L, 3) != 0;
    const int value = Which == OptionWrite::Enabled ? lua_toboolean(L, 2) : indexArgument(L, 2);
    if (optionsOf(L).setCurrent(*entry, value) && apply)
        announceAll(worldOf(L), optionsOf(L).apply(OptionLevel::Option, *entry));
    return 0;
}

// Apply is the one writer that puts something IN FORCE, so it is the one that
// announces: EVENT_OPTION_CHANGED carries the sysCustomId of what changed.
int optionsApply(lua_State* L) {
    const std::optional<OptionEntryRef> ref = objectIdOptionAt(L, 1);
    if (!ref.has_value())
        return 0;
    WorldHost& world = worldOf(L);
    announceAll(world, world.options().apply(ref->kind, ref->entry));
    return 0;
}

// Cancel and ResetToDefault move values BACK. The client's own event says
// "текущие значения больше недействительны и необходимо полное обновление",
// which is exactly what a reset is, so both announce on the same terms as Apply.
enum class Reverting : std::uint8_t { ToBase, ToDefault };

template <Reverting Where>
int optionsRevert(lua_State* L) {
    const std::optional<OptionEntryRef> ref = objectIdOptionAt(L, 1);
    if (!ref.has_value())
        return 0;
    WorldHost& world = worldOf(L);
    announceAll(world, Where == Reverting::ToDefault
                           ? world.options().resetToDefault(ref->kind, ref->entry)
                           : world.options().cancel(ref->kind, ref->entry));
    return 0;
}

template <OptionWorld::Previewing State>
int optionsPreview(lua_State* L) {
    const std::optional<OptionEntryRef> ref = objectIdOptionAt(L, 1);
    if (!ref.has_value())
        return 0;
    // No event: preview does not change what is in force, and the card is
    // explicit that settings are not even saved while it is on.
    optionsOf(L).preview(ref->kind, ref->entry, State);
    return 0;
}

int optionsUpdate(lua_State* L) {
    // The reader an addon calls BEFORE reading, after the client told it the
    // values went stale. It puts every option back to its applied value,
    // so it announces nothing: the addon is
    // already reading.
    optionsOf(L).update();
    return 0;
}

} // namespace

void installOptionLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it: GetOptionInfo answers with one of
    // each family, and a number an addon cannot compare against a name is a
    // number it cannot branch on.
    for (const auto& family : {std::span<const char* const>(kOptionDataNames),
                               std::span<const char* const>(kOptionViewNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(L, "options",
                   {{"GetPageIds", optionsGetPageIds},
                    {"GetGroupIds", optionsGetChildIds<OptionLevel::Page, OptionLevel::Group>},
                    {"GetBlockIds", optionsGetChildIds<OptionLevel::Group, OptionLevel::Block>},
                    {"GetOptionIds", optionsGetChildIds<OptionLevel::Block, OptionLevel::Option>},
                    {"GetCollectionInfo", optionsGetCollectionInfo},
                    {"GetOptionInfo", optionsGetOptionInfo},
                    {"IsOptionEnabled", optionsRead<OptionRead::Enabled>},
                    {"GetOptionIndex", optionsRead<OptionRead::Index>},
                    {"GetOptionValue", optionsRead<OptionRead::Value>},
                    {"SetOptionEnabled", optionsWrite<OptionWrite::Enabled>},
                    {"SetOptionIndex", optionsWrite<OptionWrite::Index>},
                    {"Apply", optionsApply},
                    {"Cancel", optionsRevert<Reverting::ToBase>},
                    {"ResetToDefault", optionsRevert<Reverting::ToDefault>},
                    {"Preview", optionsPreview<OptionWorld::Previewing::On>},
                    {"CancelPreview", optionsPreview<OptionWorld::Previewing::Off>},
                    {"Update", optionsUpdate}});
}

} // namespace aoui::emu
