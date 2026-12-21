#pragma once

struct lua_State;

namespace aoui::emu {

class LuaVm;
class WorldHost;

void openPostbox(WorldHost& world);
void closePostbox(WorldHost& world);

// mailBox.*, binding.*, the action panel and the emote list.
//
// Installed after the honest-empty registrations they replace, so the duplicate
// check in installLibrary reports the overlap rather than letting it pass -- it
// has caught five stale placeholders that way already.
void installServiceLibraries(LuaVm& vm);
[[nodiscard]] bool mayReplaceActionPanel(lua_State* L);

} // namespace aoui::emu
