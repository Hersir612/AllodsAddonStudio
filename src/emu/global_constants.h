#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace aoui::emu {
class LuaVm;

// Reserved even for an addon without a form: a later member can have one.
inline constexpr const char* kMainFormGlobal = "mainForm";

// These values are masks shared by Lua and the canvas. Any is a bind wildcard.
enum class KeyboardFlag : std::uint8_t {
    None = 0,
    Shift = 1U << 0U,
    Alt = 1U << 1U,
    Ctrl = 1U << 2U,
    Any = 1U << 3U,
};

[[nodiscard]] constexpr unsigned keyboardMask(KeyboardFlag flag) noexcept {
    return static_cast<unsigned>(flag);
}

// A single run's constant namespace. Joined VMs keep it alive and leave it
// before their Lua state closes; ordinary globals still belong to one VM.
class GlobalConstants {
public:
    GlobalConstants() = default;
    GlobalConstants(const GlobalConstants&) = delete ("a namespace belongs to one run");
    GlobalConstants& operator=(const GlobalConstants&) = delete ("a namespace belongs to one run");
    GlobalConstants(GlobalConstants&&) =
        delete ("member VMs borrow the address of their namespace");
    GlobalConstants&
    operator=(GlobalConstants&&) = delete ("member VMs borrow the address of their namespace");
    ~GlobalConstants() = default;

    enum class Definition : std::uint8_t { Added, Occupied, Unavailable };
    [[nodiscard]] std::optional<int> find(std::string_view name) const;
    // No answer if a protected lookup in one of the members failed.
    [[nodiscard]] std::optional<bool> occupied(std::string_view name) const;
    [[nodiscard]] Definition define(std::string_view name, int value);

private:
    friend class LuaVm;
    std::map<std::string, int, std::less<>> values_;
    std::vector<lua_State*> members_;
};

// Used by both global guards. A coroutine shares its VM's registry.
[[nodiscard]] std::optional<int> userGlobalConstant(lua_State* L, int key);
} // namespace aoui::emu
