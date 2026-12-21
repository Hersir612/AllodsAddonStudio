#include "emu/texture_ids.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

#include <lua.hpp>

#include "emu/lua_string.h"

namespace aoui::emu {
namespace {

constexpr const char* kMetaKey = "aoui.textureid.meta";
constexpr const char* kTypeName = "TextureId";
constexpr const char* kInstancesKey = "aoui.textureid.instances";
// Where the state keeps its borrowed GameTextureResolver, as light userdata.
constexpr const char* kResolverKey = "aoui.textureid.resolver";
// And its borrowed TextureTally, the same way.
constexpr const char* kTallyKey = "aoui.textureid.tally";

// The picture is borrowed from the graph the run copied, which outlives the Lua
// state. The name and optional game path are copied immediately after the
// handle in the same userdata block. Lua's full userdata never
// moves, so the pointer stays good for the value's whole life, and nothing needs
// a destructor -- which is what Lua's memory (no __gc here) requires.
struct TextureHandle {
    const model::UITexture* texture = nullptr;
    const char* sysName = nullptr;
    std::string_view path{};
};
static_assert(std::is_trivially_destructible_v<TextureHandle>);

[[nodiscard]] const TextureHandle& checkTexture(lua_State* L) {
    return *static_cast<const TextureHandle*>(luaL_checkudata(L, 1, kMetaKey));
}

int textureToString(lua_State* L) {
    lua_pushfstring(L, "TextureId(%s)", checkTexture(L).sysName);
    return 1;
}

// Two ids for the same picture are the same texture, which is what an addon
// caching them by identity expects. Two ids with NO picture are told apart by
// name: "no picture" is what they share, not which texture they are, and a
// spell icon and a buff icon both missing theirs are still two icons.
int textureEquals(lua_State* L) {
    const auto& a = checkTexture(L);
    const auto* const b =
        isTextureId(L, 2) ? static_cast<const TextureHandle*>(lua_touserdata(L, 2)) : nullptr;
    const bool same =
        b != nullptr && a.texture == b->texture &&
        (a.texture != nullptr || std::string_view{a.sysName} == std::string_view{b->sysName});
    lua_pushboolean(L, same ? 1 : 0);
    return 1;
}

int textureGetInfo(lua_State* L) {
    static_cast<void>(checkTexture(L));
    // ResourceId:GetInfo always returns a table. TextureId declares no fields.
    lua_newtable(L);
    return 1;
}

int textureGetIntId(lua_State* L) {
    static_cast<void>(checkTexture(L));
    lua_pushnil(L); // Textures have no serializable integer id.
    return 1;
}

int textureGetPath(lua_State* L) {
    const auto path = checkTexture(L).path;
    if (path.empty())
        lua_pushnil(L);
    else
        pushLuaText(L, QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size())));
    return 1;
}

int textureGetInstanceId(lua_State* L) {
    const auto& handle = checkTexture(L);
    if (handle.texture != nullptr) {
        // Lua accepts only void*. This is an opaque key, never dereferenced
        // (см. docs/guideline-exceptions.md#15).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        lua_pushlightuserdata(L, const_cast<model::UITexture*>(handle.texture));
        return 1;
    }

    // Missing pictures compare by name. Pin a token for each name for the
    // life of the VM so the key survives collection of every TextureId wrapper.
    lua_getfield(L, LUA_REGISTRYINDEX, kInstancesKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kInstancesKey);
    }
    lua_getfield(L, -1, handle.sysName);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newuserdata(L, 1);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, handle.sysName);
    }
    lua_pushlightuserdata(L, lua_touserdata(L, -1));
    return 1;
}

void pushMetatable(lua_State* L) {
    if (luaL_newmetatable(L, kMetaKey) == 0)
        return; // already built
    lua_pushstring(L, kTypeName);
    lua_setfield(L, -2, "apitype");
    lua_pushcfunction(L, textureToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, textureEquals);
    lua_setfield(L, -2, "__eq");
    lua_newtable(L);
    lua_pushcfunction(L, textureGetInfo);
    lua_setfield(L, -2, "GetInfo");
    lua_pushcfunction(L, textureGetIntId);
    lua_setfield(L, -2, "GetIntId");
    lua_pushcfunction(L, textureGetPath);
    lua_setfield(L, -2, "GetPath");
    lua_pushcfunction(L, textureGetInstanceId);
    lua_setfield(L, -2, "GetInstanceId");
    lua_pushcfunction(L, textureEquals);
    lua_setfield(L, -2, "IsEqual");
    lua_setfield(L, -2, "__index");
}

void pushTextureHandle(lua_State* L, const model::UITexture* texture, const std::string& sysName,
                       std::string_view path) {
    const std::size_t blockSize = sizeof(TextureHandle) + sysName.size() + 1 + path.size();
    void* const block = lua_newuserdata(L, blockSize);
    const auto bytes =
        std::span<char>(static_cast<char*>(block), blockSize).subspan(sizeof(TextureHandle));
    const auto name = bytes.first(sysName.size() + 1);
    std::ranges::copy(sysName, name.begin());
    name.back() = '\0';
    const auto href = bytes.last(path.size());
    std::ranges::copy(path, href.begin());
    std::construct_at(static_cast<TextureHandle*>(block),
                      TextureHandle{.texture = texture,
                                    .sysName = name.data(),
                                    .path = std::string_view{href.data(), href.size()}});
    pushMetatable(L);
    lua_setmetatable(L, -2);
    if (texture == nullptr) {
        lua_getfield(L, LUA_REGISTRYINDEX, kTallyKey);
        auto* const tally = static_cast<TextureTally*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (tally != nullptr)
            tally->withoutPicture.insert(sysName);
    }
}

} // namespace

void pushTextureId(lua_State* L, const model::UITexture* texture, const std::string& sysName) {
    pushTextureHandle(L, texture, sysName, {});
}

void setTextureTally(lua_State* L, TextureTally* tally) {
    if (tally == nullptr)
        lua_pushnil(L);
    else
        lua_pushlightuserdata(L, tally);
    lua_setfield(L, LUA_REGISTRYINDEX, kTallyKey);
}

void setGameTextureResolver(lua_State* L, GameTextureResolver* resolver) {
    if (resolver == nullptr)
        lua_pushnil(L);
    else
        lua_pushlightuserdata(L, resolver);
    lua_setfield(L, LUA_REGISTRYINDEX, kResolverKey);
}

void pushGameTextureId(lua_State* L, const std::string& sysName, std::string_view imageRef) {
    const model::UITexture* picture = nullptr;
    if (!imageRef.empty()) {
        lua_getfield(L, LUA_REGISTRYINDEX, kResolverKey);
        const auto* const resolver = static_cast<const GameTextureResolver*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (resolver != nullptr && *resolver)
            picture = (*resolver)(imageRef);
    }
    pushTextureHandle(L, picture, sysName, imageRef);
}

bool isTextureId(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TUSERDATA || lua_getmetatable(L, index) == 0)
        return false;
    luaL_getmetatable(L, kMetaKey);
    const bool same = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return same;
}

const model::UITexture* textureIdAt(lua_State* L, int index) {
    if (!isTextureId(L, index))
        return nullptr;
    const auto* const handle = static_cast<const TextureHandle*>(lua_touserdata(L, index));
    return handle != nullptr ? handle->texture : nullptr;
}

} // namespace aoui::emu
