#pragma once

#include <QVariant>
#include <QVariantMap>

struct lua_State;

namespace aoui::plugin {

class CommandRegistry;
class PluginHost;

// Installs `aoui.<group>.<verb>` for every command in the catalog, dispatching
// into `registry`.
//
// Generated from the catalog rather than written one binding per command. That
// is not laziness: the id IS the Lua path (command_registry.h), so a
// hand-written binding would be a second copy of the catalog carrying the same
// names, and the day the two disagree is the day a recorded macro exports to a
// plugin that calls a function nobody has.
//
// A refused command answers `nil, "why"` -- the Lua convention -- instead of
// raising. A refusal is an answer ("no addon is open", "the run is busy"), and
// raising would count a strike against a plugin that did nothing wrong.
void installCommandApi(PluginHost& host, CommandRegistry& registry);

// The two halves of the conversion, exposed because every other binding in the
// editor's API needs them too.
[[nodiscard]] QVariant toVariant(lua_State* state, int index, int depth = 0);
void pushVariant(lua_State* state, const QVariant& value);

// Ensures `aoui` exists as a global table and `aoui.<name>` as a table inside
// it, and leaves that inner table on the stack.
void pushApiTable(lua_State* state, const char* group);

} // namespace aoui::plugin
