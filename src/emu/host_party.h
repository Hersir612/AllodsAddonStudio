#pragma once

namespace aoui::emu {

class LuaVm;

// The group and the raid: who leads, who may do what, and who has been asked
// to join.
//
// Split from host_world.cpp, which answers what a party frame redraws -- the
// member list, the bars, the ready check. This is the machinery underneath it:
// the invitation the avatar is holding, the leader that can be handed over, the
// rights a leader gives out, and which group of the raid a member stands in.
//
// The four readers that used to answer "the avatar leads and holds every right"
// live here too, because they now read the state these writers move -- and a
// reader in one file with its writer in another is how the two come apart.
void installPartyLibraries(LuaVm& vm);

} // namespace aoui::emu
