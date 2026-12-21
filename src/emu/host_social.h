#pragma once

#include <cstddef>
#include <optional>

namespace aoui::emu {

class LuaVm;
class WorldHost;
class SocialWorld;

[[nodiscard]] bool canVisitBestFriend(const SocialWorld& social, std::optional<std::size_t> entry);
void visitBestFriend(WorldHost& world, std::optional<std::size_t> entry);
void returnFromBestFriend(WorldHost& world);

// social.* -- the friend and ignore lists -- plus the queue libraries an addon
// asks about before it draws anything: matchmaking, looking-for-group,
// battlegrounds, the order, mentoring, the dressing room.
//
// One installer because they answer one question between them: "is there
// anything of this kind going on". In a run the answer is almost always no, and
// saying so honestly is the point -- an addon that draws a queue panel must be
// able to reach its "nothing queued" branch, which a wall of stubs never lets
// it do.
void installSocialLibraries(LuaVm& vm);

} // namespace aoui::emu
