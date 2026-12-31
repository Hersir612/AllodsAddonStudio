#include "emu/text_groups.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>

#include <QByteArrayView>
#include <QString>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/sound_2d.h"
#include "emu/texture_ids.h"
#include "emu/widget_binding.h"
#include "emu/wstring.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "render/text.h"

namespace aoui::emu {
namespace {

constexpr const char* kAddonKey = "aoui.textgroups.addon";
constexpr const char* kGroupMetaKey = "aoui.textgroup.meta";
constexpr const char* kGroupTypeName = "RelatedTextsLua";

[[nodiscard]] const model::UIAddon* addonOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kAddonKey);
    const auto* const addon = static_cast<const model::UIAddon*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return addon;
}

// The group userdata holds a borrowed pointer into the sandbox graph, which
// outlives the VM (the runtime destroys the state first).
struct GroupHandle {
    const model::UIRelatedTexts* texts = nullptr;
};
// Lua owns the memory and runs no __gc on it (see widget_binding.cpp).
static_assert(std::is_trivially_destructible_v<GroupHandle>);

[[nodiscard]] const model::UIRelatedTexts& checkGroup(lua_State* L) {
    const auto* const handle = static_cast<GroupHandle*>(luaL_checkudata(L, 1, kGroupMetaKey));
    if (handle == nullptr || handle->texts == nullptr) {
        luaL_error(L, "text group expected");
        std::unreachable();
    }
    return *handle->texts;
}

[[nodiscard]] const model::UITextResource* findText(const model::UIRelatedTexts& group,
                                                    std::string_view name) {
    for (const model::UITextResource& item : group.items)
        if (item.name == name)
            return &item;
    return nullptr;
}

int groupHasText(lua_State* L) {
    const model::UIRelatedTexts& group = checkGroup(L);
    lua_pushboolean(L, findText(group, luaL_checkstring(L, 2)) != nullptr ? 1 : 0);
    return 1;
}

// The .txt resources are UTF-16 with a BOM, and the trailing newline an editor
// leaves behind is not part of the string the game shows.
int groupGetText(lua_State* L) {
    const model::UIRelatedTexts& group = checkGroup(L);
    const model::UITextResource* const item = findText(group, luaL_checkstring(L, 2));
    if (item == nullptr)
        return 0; // "nil in case of an error (text not found)", as documented
    pushWString(L, render::readTextFile(item->resource.fullPath()).trimmed());
    return 1;
}

int groupGetList(lua_State* L) {
    const model::UIRelatedTexts& group = checkGroup(L);
    lua_newtable(L);
    int index = 0;
    for (const model::UITextResource& item : group.items) {
        lua_pushstring(L, item.name.c_str());
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

void pushGroupMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kGroupMetaKey) == 0)
        return; // already built
    lua_pushstring(L, kGroupTypeName);
    lua_setfield(L, -2, "apitype");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"HasText", groupHasText}, {"GetText", groupGetText}, {"GetList", groupGetList}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
}

// common.GetAddonRelatedTextGroup( sysGroup, optional ) -- nil when the addon
// declares no such group. `optional` only decides whether the client logs about
// it; the return is nil either way, and the caller (GetAddonText) is what turns
// a missing group into an empty string.
int hostAddonTextGroup(lua_State* L) {
    const char* const wanted = luaL_checkstring(L, 1);
    const model::UIAddon* const addon = addonOf(L);
    if (addon == nullptr)
        return 0;
    for (const model::UIRelatedTextsGroup& group : addon->textsGroups) {
        if (group.groupName != wanted)
            continue;
        const auto* const texts = dynamic_cast<const model::UIRelatedTexts*>(group.texts.target);
        if (texts == nullptr)
            return 0; // declared but not loaded -- the descriptor points nowhere
        auto* const storage = static_cast<GroupHandle*>(lua_newuserdata(L, sizeof(GroupHandle)));
        std::construct_at(storage, GroupHandle{.texts = texts});
        pushGroupMetatable(L);
        lua_setmetatable(L, -2);
        return 1;
    }
    return 0;
}

// ---- widget groups ---------------------------------------------------------
// The same shape for widget templates: common.GetAddonRelatedWidgetGroup gives
// a RelatedWidgetsLua whose GetWidget hands out a descriptor, which is what the
// client's own WidgetFactory clones from. An addon that builds its rows from
// grouped templates (UniverseMeter does) cannot start without this.

constexpr const char* kWidgetGroupMetaKey = "aoui.widgetgroup.meta";
constexpr const char* kWidgetGroupTypeName = "RelatedWidgetsLua";

struct WidgetGroupHandle {
    const model::UIRelatedWidgets* widgets = nullptr;
};
static_assert(std::is_trivially_destructible_v<WidgetGroupHandle>);

[[nodiscard]] const model::UIRelatedWidgets& checkWidgetGroup(lua_State* L) {
    const auto* const handle =
        static_cast<WidgetGroupHandle*>(luaL_checkudata(L, 1, kWidgetGroupMetaKey));
    if (handle == nullptr || handle->widgets == nullptr) {
        luaL_error(L, "widget group expected");
        std::unreachable();
    }
    return *handle->widgets;
}

[[nodiscard]] model::Widget* findWidget(const model::UIRelatedWidgets& group,
                                        std::string_view name) {
    for (const model::UIWidgetResource& item : group.items)
        if (item.name == name)
            return dynamic_cast<model::Widget*>(item.widget.target);
    return nullptr;
}

int groupHasWidget(lua_State* L) {
    lua_pushboolean(L, findWidget(checkWidgetGroup(L), luaL_checkstring(L, 2)) != nullptr ? 1 : 0);
    return 1;
}

int groupGetWidget(lua_State* L) {
    model::Widget* const widget = findWidget(checkWidgetGroup(L), luaL_checkstring(L, 2));
    if (widget == nullptr)
        return 0;
    WidgetBinding::pushDescriptor(L, *widget);
    return 1;
}

int groupGetWidgetList(lua_State* L) {
    const model::UIRelatedWidgets& group = checkWidgetGroup(L);
    lua_newtable(L);
    int index = 0;
    for (const model::UIWidgetResource& item : group.items) {
        lua_pushstring(L, item.name.c_str());
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

void pushWidgetGroupMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kWidgetGroupMetaKey) == 0)
        return;
    lua_pushstring(L, kWidgetGroupTypeName);
    lua_setfield(L, -2, "apitype");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"HasWidget", groupHasWidget},
             {"GetWidget", groupGetWidget},
             {"GetList", groupGetWidgetList}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
}

int hostAddonWidgetGroup(lua_State* L) {
    const char* const wanted = luaL_checkstring(L, 1);
    const model::UIAddon* const addon = addonOf(L);
    if (addon == nullptr)
        return 0;
    for (const model::UIRelatedWidgetsGroup& group : addon->widgetGroups) {
        if (group.groupName != wanted)
            continue;
        const auto* const widgets =
            dynamic_cast<const model::UIRelatedWidgets*>(group.widgets.target);
        if (widgets == nullptr)
            return 0;
        auto* const storage =
            static_cast<WidgetGroupHandle*>(lua_newuserdata(L, sizeof(WidgetGroupHandle)));
        std::construct_at(storage, WidgetGroupHandle{.widgets = widgets});
        pushWidgetGroupMetatable(L);
        lua_setmetatable(L, -2);
        return 1;
    }
    return 0;
}

// ---- texture groups --------------------------------------------------------
// The same shape again, for the addon's own pictures:
// common.GetAddonRelatedTextureGroup gives a RelatedTexturesLua whose
// GetTexture hands over a TextureId, and that TextureId is what
// SetBackgroundTexture puts on a widget. Unlike a texture id minted by the
// world, this one names a picture that IS in the graph the run copied -- so the
// canvas draws the icon rather than announcing that it cannot.

constexpr const char* kTextureGroupMetaKey = "aoui.texturegroup.meta";
constexpr const char* kTextureGroupTypeName = "RelatedTexturesLua";

struct TextureGroupHandle {
    const model::UIRelatedTextures* textures = nullptr;
};
static_assert(std::is_trivially_destructible_v<TextureGroupHandle>);

[[nodiscard]] const model::UIRelatedTextures& checkTextureGroup(lua_State* L) {
    const auto* const handle =
        static_cast<TextureGroupHandle*>(luaL_checkudata(L, 1, kTextureGroupMetaKey));
    if (handle == nullptr || handle->textures == nullptr) {
        luaL_error(L, "texture group expected");
        std::unreachable();
    }
    return *handle->textures;
}

[[nodiscard]] const model::UITextureResource* findTexture(const model::UIRelatedTextures& group,
                                                          std::string_view name) {
    for (const model::UITextureResource& item : group.Items)
        if (item.name == name)
            return &item;
    return nullptr;
}

int groupHasTexture(lua_State* L) {
    lua_pushboolean(L,
                    findTexture(checkTextureGroup(L), luaL_checkstring(L, 2)) != nullptr ? 1 : 0);
    return 1;
}

void pushRelatedTexture(lua_State* L, const model::UITextureResource& item) {
    // The same chain the renderer walks (render/draw_common.h::itemTexture),
    // spelled out here rather than reused: that header needs Qt's private RHI
    // and the emulator library deliberately does not link it.
    const auto* const textureItem =
        dynamic_cast<const model::UITextureItem*>(item.textureItem.target);
    pushTextureId(L,
                  textureItem != nullptr
                      ? dynamic_cast<const model::UITexture*>(textureItem->singleTexture.target)
                      : nullptr,
                  item.name);
}

int groupGetTexture(lua_State* L) {
    const char* const name = luaL_checkstring(L, 2);
    const auto* const item = findTexture(checkTextureGroup(L), name);
    if (item == nullptr)
        return luaL_error(L, "Can't find related texture with key '%s'", name);
    pushRelatedTexture(L, *item);
    return 1;
}

int groupGetTextureList(lua_State* L) {
    const model::UIRelatedTextures& group = checkTextureGroup(L);
    lua_newtable(L);
    int index = 0;
    for (const model::UITextureResource& item : group.Items) {
        lua_pushstring(L, item.name.c_str());
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

void pushTextureGroupMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kTextureGroupMetaKey) == 0)
        return;
    lua_pushstring(L, kTextureGroupTypeName);
    lua_setfield(L, -2, "apitype");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"HasTexture", groupHasTexture},
             {"GetTexture", groupGetTexture},
             {"GetList", groupGetTextureList}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
}

int hostAddonTextureGroup(lua_State* L) {
    const char* const wanted = luaL_checkstring(L, 1);
    const model::UIAddon* const addon = addonOf(L);
    if (addon == nullptr)
        return 0;
    for (const model::UIRelatedTexturesGroup& group : addon->texturesGroups) {
        if (group.groupName != wanted)
            continue;
        const auto* const textures =
            dynamic_cast<const model::UIRelatedTextures*>(group.textures.target);
        if (textures == nullptr)
            return 0; // declared but not loaded -- the descriptor points nowhere
        auto* const storage =
            static_cast<TextureGroupHandle*>(lua_newuserdata(L, sizeof(TextureGroupHandle)));
        std::construct_at(storage, TextureGroupHandle{.textures = textures});
        pushTextureGroupMetatable(L);
        lua_setmetatable(L, -2);
        return 1;
    }
    return 0;
}

// ---- sound groups ----------------------------------------------------------
// The fourth family, and the same shape once more: the addon's descriptor names
// a group of FMOD events, GetSound hands over a Sound2DId, and
// common.CreateSound turns that id into something with Play on it (sound_2d.h).
//
// The lookup answers whatever the group declares no matter what the audio
// settings say. That is deliberate and it is where this family parts from the
// two Create calls: reading the addon's own resource table is not playing
// anything, and the client's own note about a silent client is about the calls
// that ACT ("возврат nil без выполнения действий"). ModernBossMod's Sound.lua
// -- which is in the corpus, group and FMOD bank and all -- reads exactly this
// way: HasSound, then GetSound, then CreateSound, and only the last one is
// allowed to be the nil.

constexpr const char* kSoundGroupMetaKey = "aoui.soundgroup.meta";
constexpr const char* kSoundGroupTypeName = "RelatedSoundsLua";

struct SoundGroupHandle {
    const model::UIRelatedSounds* sounds = nullptr;
};
static_assert(std::is_trivially_destructible_v<SoundGroupHandle>);

[[nodiscard]] const model::UIRelatedSounds& checkSoundGroup(lua_State* L) {
    const auto* const handle =
        static_cast<SoundGroupHandle*>(luaL_checkudata(L, 1, kSoundGroupMetaKey));
    if (handle == nullptr || handle->sounds == nullptr) {
        luaL_error(L, "sound group expected");
        std::unreachable();
    }
    return *handle->sounds;
}

[[nodiscard]] const model::UISoundResource* findSound(const model::UIRelatedSounds& group,
                                                      std::string_view name) {
    for (const model::UISoundResource& item : group.Items)
        if (item.name == name)
            return &item;
    return nullptr;
}

int groupHasSound(lua_State* L) {
    lua_pushboolean(L, findSound(checkSoundGroup(L), luaL_checkstring(L, 2)) != nullptr ? 1 : 0);
    return 1;
}

// "Sound2DId or nil - звук или nil в случае ошибки (звук не найден)".
int groupGetSound(lua_State* L) {
    const model::UISoundResource* const item =
        findSound(checkSoundGroup(L), luaL_checkstring(L, 2));
    if (item == nullptr)
        return 0;
    pushSound2DId(L, &item->resource, item->name);
    return 1;
}

int groupGetSoundList(lua_State* L) {
    const model::UIRelatedSounds& group = checkSoundGroup(L);
    lua_newtable(L);
    int index = 0;
    for (const model::UISoundResource& item : group.Items) {
        lua_pushstring(L, item.name.c_str());
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

void pushSoundGroupMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kSoundGroupMetaKey) == 0)
        return;
    lua_pushstring(L, kSoundGroupTypeName);
    lua_setfield(L, -2, "apitype");
    lua_newtable(L);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"HasSound", groupHasSound},
             {"GetSound", groupGetSound},
             {"GetList", groupGetSoundList}}) {
        lua_pushcfunction(L, fn);
        lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "__index");
}

int hostAddonSoundGroup(lua_State* L) {
    const char* const wanted = luaL_checkstring(L, 1);
    const model::UIAddon* const addon = addonOf(L);
    if (addon == nullptr)
        return 0;
    for (const model::UIRelatedSoundsGroup& group : addon->soundsGroups) {
        if (group.groupName != wanted)
            continue;
        const auto* const sounds = dynamic_cast<const model::UIRelatedSounds*>(group.sounds.target);
        if (sounds == nullptr)
            return 0; // declared but not loaded -- the descriptor points nowhere
        auto* const storage =
            static_cast<SoundGroupHandle*>(lua_newuserdata(L, sizeof(SoundGroupHandle)));
        std::construct_at(storage, SoundGroupHandle{.sounds = sounds});
        pushSoundGroupMetatable(L);
        lua_setmetatable(L, -2);
        return 1;
    }
    return 0;
}

constexpr auto kStateResourceMeta = "aoui.stateresourcegroup.meta";
constexpr std::string_view kCommonGroup = "Common";
constexpr auto kDecalAliasName = "ENUM_UIAliasResourceType_DecalTemplate";
constexpr int kDecalAlias = 0;

struct StateResourceGroup {
    const model::UIRelatedTexts* texts = nullptr;
    const model::UIRelatedTextures* textures = nullptr;
    const model::UIRelatedSounds* sounds = nullptr;
    const model::UIRelatedDecalObjects* decals = nullptr;
};
static_assert(std::is_trivially_destructible_v<StateResourceGroup>);

[[nodiscard]] StateResourceGroup commonResources(const model::UIAddon& addon) {
    StateResourceGroup group{.decals = dynamic_cast<const model::UIRelatedDecalObjects*>(
                                 addon.decalObjects.target)};
    const auto texts = std::ranges::find(addon.textsGroups, kCommonGroup, &model::UIRelatedTextsGroup::groupName);
    if (texts != addon.textsGroups.end())
        group.texts = dynamic_cast<const model::UIRelatedTexts*>(texts->texts.target);
    const auto textures = std::ranges::find(addon.texturesGroups, kCommonGroup,
                                            &model::UIRelatedTexturesGroup::groupName);
    if (textures != addon.texturesGroups.end())
        group.textures = dynamic_cast<const model::UIRelatedTextures*>(textures->textures.target);
    const auto sounds = std::ranges::find(addon.soundsGroups, kCommonGroup,
                                          &model::UIRelatedSoundsGroup::groupName);
    if (sounds != addon.soundsGroups.end())
        group.sounds = dynamic_cast<const model::UIRelatedSounds*>(sounds->sounds.target);
    return group;
}

// Lua strings may contain NUL bytes. Match the entire key, including any suffix.
[[nodiscard]] std::string_view resourceKey(lua_State* L, int at) {
    std::size_t length = 0;
    const char* const data = luaL_checklstring(L, at, &length);
    return {data, length};
}

int stateResource(lua_State* L) {
    const auto* const group = static_cast<const StateResourceGroup*>(
        luaL_checkudata(L, 1, kStateResourceMeta));
    const auto name = resourceKey(L, 2);
    if (!lua_isnoneornil(L, 3)) {
        if (lua_type(L, 3) != LUA_TNUMBER || lua_tonumber(L, 3) != kDecalAlias)
            return 0;
        // Common belongs to the game state. An addon can supply its own
        // decal, but unit.Select's TargetSelect also exists without one.
        const model::UIDecalObjectResource* item = nullptr;
        if (group->decals != nullptr) {
            const auto& decals = group->decals->Items;
            const auto found = std::ranges::find(decals, name, &model::UIDecalObjectResource::name);
            if (found != decals.end() && found->resource.target != nullptr)
                item = &*found;
        }
        if (item == nullptr && name != "TargetSelect")
            return 0;
        const auto sysName = QString::fromUtf8(QByteArrayView(name));
        const auto path = item != nullptr ? QString::fromStdString(item->resource.href) : QString();
        pushResourceId(L, ResourceKind::Decal,
                       worldOf(L).resources().intern(ResourceKind::Decal, path.isEmpty() ? sysName : path,
                                                    ResourceInfo{.name = sysName, .sysName = sysName,
                                                                 .path = path}));
        return 1;
    }
    if (group->texts != nullptr) {
        if (const auto* item = findText(*group->texts, name)) {
            pushWString(L, render::readTextFile(item->resource.fullPath()).trimmed());
            return 1;
        }
    }
    if (group->textures != nullptr) {
        if (const auto* item = findTexture(*group->textures, name)) {
            pushRelatedTexture(L, *item);
            return 1;
        }
    }
    if (group->sounds != nullptr) {
        if (const auto* item = findSound(*group->sounds, name)) {
            pushSound2DId(L, &item->resource, item->name);
            return 1;
        }
    }
    return 0;
}

int hostStateResourceGroup(lua_State* L) {
    const auto wanted = resourceKey(L, 1);
    if (!lua_isnoneornil(L, 2))
        luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (wanted != kCommonGroup) {
        if (lua_toboolean(L, 2) == 0) {
            const auto name = QString::fromUtf8(QByteArrayView(wanted));
            if (firstSighting(L, QStringLiteral("state-resource-group:") + name))
                logLine(L, LogLine{.level = LogLine::Level::Warning,
                                   .kind = LogLine::Kind::Remark,
                                   .subject = QStringLiteral("common.GetStateRelatedResourceGroup"),
                                   .text = QStringLiteral("Missing required resource group '%1'").arg(name)});
        }
        return 0;
    }
    auto* const storage = static_cast<StateResourceGroup*>(lua_newuserdata(L, sizeof(StateResourceGroup)));
    const auto* addon = addonOf(L);
    std::construct_at(storage, addon != nullptr ? commonResources(*addon) : StateResourceGroup{});
    if (luaL_newmetatable(L, kStateResourceMeta) != 0) {
        lua_pushliteral(L, "RelatedResourcesLua");
        lua_setfield(L, -2, "apitype");
        lua_newtable(L);
        lua_pushcfunction(L, stateResource);
        lua_setfield(L, -2, "GetResource");
        lua_setfield(L, -2, "__index");
    }
    lua_setmetatable(L, -2);
    return 1;
}

} // namespace

void installTextGroups(LuaVm& vm, const model::UIAddon* addon) {
    lua_State* const L = vm.state();
    // A borrowed pointer: the sandbox addon belongs to the runtime, which
    // outlives the state. The const_cast is only for lua_pushlightuserdata's
    // void* parameter -- the pointer is read back as const and never written
    // through (см. docs/guideline-exceptions.md#15).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    lua_pushlightuserdata(L, const_cast<model::UIAddon*>(addon));
    lua_setfield(L, LUA_REGISTRYINDEX, kAddonKey);

    lua_getglobal(L, "common");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushcfunction(L, hostAddonTextGroup);
    lua_setfield(L, -2, "GetAddonRelatedTextGroup");
    lua_pushcfunction(L, hostAddonWidgetGroup);
    lua_setfield(L, -2, "GetAddonRelatedWidgetGroup");
    lua_pushcfunction(L, hostAddonTextureGroup);
    lua_setfield(L, -2, "GetAddonRelatedTextureGroup");
    lua_pushcfunction(L, hostAddonSoundGroup);
    lua_setfield(L, -2, "GetAddonRelatedSoundGroup");
    // The State* variants answer from the same groups, because a run IS one
    // state: the client splits an addon's resources between the addon itself
    // and the state it is running in, and an emulator that loads exactly one
    // addon into exactly one state has only the one set to give. Pointing them
    // at the same resolver is a true statement about this world; answering nil
    // would tell an addon its own declared group is missing.
    lua_pushcfunction(L, hostAddonTextGroup);
    lua_setfield(L, -2, "GetStateRelatedTextGroup");
    lua_pushcfunction(L, hostAddonWidgetGroup);
    lua_setfield(L, -2, "GetStateRelatedWidgetGroup");
    lua_pushcfunction(L, hostAddonTextureGroup);
    lua_setfield(L, -2, "GetStateRelatedTextureGroup");
    lua_pushcfunction(L, hostAddonSoundGroup);
    lua_setfield(L, -2, "GetStateRelatedSoundGroup");
    lua_pushcfunction(L, hostStateResourceGroup);
    lua_setfield(L, -2, "GetStateRelatedResourceGroup");
    lua_pop(L, 1);
    vm.declareGlobal(kDecalAliasName, [](lua_State* state) { lua_pushinteger(state, kDecalAlias); });
}

} // namespace aoui::emu
