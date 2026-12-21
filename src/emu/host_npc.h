#pragma once

namespace aoui::emu {

class LuaVm;

// The NPC screen: the conversation, the shop, the teleport list and the offers
// the store pushes.
//
// Split across two libraries in the docs and joined here, because they are two
// views of one thing: object.* asks ABOUT an interactive object (is that thing
// over there a vendor?), avatar.* asks about the one being talked to. Both
// answer from the same record, which is what makes "the target is a vendor" and
// "I am shopping" agree.
void installNpcLibraries(LuaVm& vm);

} // namespace aoui::emu
