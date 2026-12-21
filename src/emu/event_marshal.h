#pragma once

#include <QString>

struct lua_State;

namespace aoui::emu {

// Copies an event payload from one Lua state into another.
//
// Why this has to exist at all: a Lua table belongs to the state that made it,
// and two addons are two states. The client crosses that boundary for every
// common.SendEvent, and its card says so by listing exactly what a payload may
// contain -- "допустимые типы ключей: int32_t, string (непустые, длиной не
// более 512)", "таблицы не должны содержать метатаблиц (будут утрачены)",
// "циклические ссылки запрещены", "максимальная глубина вложенности таблиц - 8",
// "максимальное суммарное число ключей ... 1024". Those are not our limits: they
// are the shape of the copy the client itself makes, and an addon that exceeds
// one of them is doing something the game would refuse too.
//
// WString, UniqueId and resource userdata have explicit copy paths. ObjectId
// uses the numeric representation shared by the world. Functions, threads and
// userdata tied to one addon's graph are refused.
struct MarshalRefusal {
    // Empty when the copy went through.
    QString why;
    [[nodiscard]] bool ok() const { return why.isEmpty(); }
};

inline constexpr int kMaxPayloadDepth = 8;
inline constexpr int kMaxPayloadKeys = 1024;
inline constexpr int kMaxPayloadKeyLength = 512;

// Copies the table at `index` of `from` onto the top of `to`'s stack. On
// refusal nothing is pushed and `why` names what was wrong.
[[nodiscard]] MarshalRefusal copyEventPayload(lua_State* from, int index, lua_State* to);

} // namespace aoui::emu
