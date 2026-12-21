#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>

struct lua_State;

namespace aoui::model {
class UITexture;
}

// The client's TextureId, as a run can honestly hand one out.
//
// An addon gets textures from its own descriptor -- a texture group names them
// and `common.GetAddonRelatedTextureGroup( ... ):GetTexture( name )` hands one
// over -- and then puts one on a widget with SetBackgroundTexture. Those two
// ends belong to different files (the groups live beside the addon's
// resources, the widget methods beside the widget binding), so the value that
// travels between them gets a home of its own.
//
// It carries the resolved picture rather than a name: the addon's textures are
// in the graph the run copied, so the canvas can draw the icon the addon asked
// for instead of announcing that it cannot.
namespace aoui::emu {

// Pushes a TextureId for `texture` (which may be null: the group declared the
// name but the descriptor points at nothing loadable) under `sysName`.
//
// `texture` is BORROWED for the whole run: the value keeps a pointer into the
// graph the runtime copied (or the game's resources the run was handed), which
// outlives the Lua state -- the runtime tears the state down first. `sysName`
// is COPIED into the value: most callers build it on the spot from a fixture's
// QString, so a borrowed pointer would dangle the moment this returns. The copy
// lives in the same userdata block, so the handle stays trivially destructible
// and Lua runs no __gc over it.
void pushTextureId(lua_State* L, const model::UITexture* texture, const std::string& sysName);

// Turns an in-game href ("/Interface/Icons/...(UITexture).xdb") into the
// picture it names, or null when this machine has no such resource. The
// client's own icons -- a spell's, a buff's, an item's -- are game resources,
// not the addon's, so the run is handed a way to find them rather than a copy.
// Whatever it returns must outlive the run, like the addon graph does.
using GameTextureResolver = std::function<const model::UITexture*(std::string_view href)>;

// Installs `resolver` for every TextureId this state hands out from here on.
// BORROWED: the runtime that owns the state owns it too. Null (the default)
// means no game resources, and every game icon stays without a picture. Not a
// pointer to const because Lua's light userdata cannot hold one, and a cast to
// strip the const on the way in would be the only one of its kind here.
void setGameTextureResolver(lua_State* L, GameTextureResolver* resolver);

// Every TextureId the run handed out with no picture behind it -- a game icon
// with no game resources configured, a fixture entry with no imageRef, a call
// the emulator has no picture for at all -- by NAME and distinct, so the number
// is a list of things that draw as an empty square and not a measure of how
// often an addon asked. The widget it lands on is drawn without the icon, and
// until this was counted nothing said so.
struct TextureTally {
    std::set<std::string> withoutPicture{};
};

// Installs `tally` for every TextureId this state hands out from here on.
// BORROWED, like the resolver: the runtime that owns the state owns it too.
void setTextureTally(lua_State* L, TextureTally* tally);

// Pushes the TextureId for one of the game's own pictures: a fixture names it
// symbolically (`sysName`, what tostring shows) and, optionally, by where the
// picture lives (`imageRef`). The picture is resolved when the state has a
// resolver and the href names something it can find; otherwise the id is
// pushed without one, exactly as pushTextureId(L, nullptr, sysName) would.
void pushGameTextureId(lua_State* L, const std::string& sysName, std::string_view imageRef);

// Whether the value at `index` is a TextureId at all.
[[nodiscard]] bool isTextureId(lua_State* L, int index);

// The picture behind the TextureId at `index`. Null both for a value that is
// not a TextureId and for one whose picture could not be resolved -- callers
// that must tell those apart ask isTextureId first; the one caller there is
// treats them the same, because neither gives it something to draw.
[[nodiscard]] const model::UITexture* textureIdAt(lua_State* L, int index);

} // namespace aoui::emu
