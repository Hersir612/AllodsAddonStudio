#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

// Which documented API name each registered C function stands for.
//
// Two instruments need this and neither may keep its own copy: a profile names
// the calls it counts, and the debugger resolves a breakpoint written as
// `avatar.GetId` to the addresses that name was installed at. A second walk
// would be a second chance to differ -- and, worse, a second chance to get the
// traversal wrong, which here means waking the emulator's read guards and
// reporting the instrument's own walk as the addon reading an unknown name.
namespace aoui::emu {

class ApiIndex {
public:
    // Walks _G and one level of library tables RAW (lua_next/lua_rawget, never
    // a metamethod: the read guards live on __index). Call it once the
    // libraries are installed and before any script runs -- that is the one
    // moment at which the whole API is present and none of it has been called.
    //
    // Building allocates, and allocation moves later userdata addresses, which
    // a corpus run can see (pairs() over widget keys walks by address). So this
    // is built only for a run that asked for an instrument, never by default.
    void build(lua_State* state);

    [[nodiscard]] bool built() const noexcept { return built_; }

    // The documented name that address stands for, or an empty view. The view
    // is borrowed from this index and dies with it.
    [[nodiscard]] std::string_view nameOf(const void* address) const;

    // Every address installed under `name`. One documented name can stand
    // behind more than one address (a method installed on two classes), so a
    // breakpoint on a name has to arm all of them, not the first one found.
    [[nodiscard]] std::vector<const void*> addressesOf(std::string_view name) const;

    // Address to name, in address order. Read by the profiler to seed its own
    // per-address cost table without walking anything a second time.
    [[nodiscard]] const std::map<const void*, std::string>& names() const noexcept {
        return names_;
    }

private:
    std::map<const void*, std::string> names_;
    bool built_ = false;
};

} // namespace aoui::emu
