#pragma once

struct lua_State;

namespace aoui::model {
class UIAddon;
}

// The addon's localized strings, as the client hands them to scripts:
// common.GetAddonRelatedTextGroup returns a RelatedTextsLua object whose
// GetText/HasText/GetList read the .txt resources the descriptor's textsGroups
// point at. The client's own AddonBase wraps this in GetAddonText, which our
// prelude provides.
namespace aoui::emu {

class LuaVm;

// Points the text-group accessor at `addon`'s groups; a null addon leaves the
// accessor answering "no such group", which is what a run without a loaded
// descriptor should see. The addon must outlive the VM -- it is the sandbox
// copy the runtime owns.
void installTextGroups(LuaVm& vm, const model::UIAddon* addon);

} // namespace aoui::emu
