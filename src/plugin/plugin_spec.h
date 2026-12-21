#pragma once

#include <expected>
#include <vector>

#include <QString>

struct lua_State;

// What a plugin says about itself.
//
// A plugin is a FOLDER whose spec file is named after it: `hello/hello.lua`.
// That file must do nothing but return a table -- it is read once, in a state
// with no editor API at all, so a spec that tries to work cannot. Everything a
// plugin actually does happens later, from `setup`, in its own state.
//
// The shape follows Qt Creator's Lua plugins closely enough that a reader of
// theirs recognises it, and differs where the difference is deliberate:
// `Id` must equal the folder name (see below), and there is no `Type`,
// `SoftLoadable` or `Mimetypes` -- this editor has no plugin kinds.
namespace aoui::plugin {

// One entry of `Dependencies`. A required dependency that is missing or too
// old refuses the plugin; an optional one only fixes the load order.
struct Dependency {
    QString id{};
    QString version{}; // minimum, compared component-wise; empty = any
    bool required = true;
};

struct PluginSpec {
    // Lowercase [a-z0-9_-], and EQUAL TO THE FOLDER NAME.
    //
    // Qt Creator lets the two differ and then has to carry both. Requiring
    // equality buys three things at no cost to the author: discovery needs no
    // second read to learn a plugin's name, two folders cannot claim one id,
    // and the folder a message names is the folder on disk.
    QString id{};
    QString name{};    // human-readable; defaults to id
    QString version{}; // "1.0.0"; component-wise ordering, missing parts are 0
    QString vendor{};
    QString category{};
    QString description{};
    // Off by default, on by the author's word -- for a plugin that is meant to
    // be switched on deliberately (an experiment, something slow).
    bool disabledByDefault = false;
    std::vector<Dependency> dependencies{};

    QString dir{};  // absolute folder
    QString file{}; // absolute <dir>/<id>.lua
};

// `a` against `b`, component-wise, missing components read as 0 ("1.2" == 1.2.0
// and 1.2 < 1.2.1). A component that is not a number sorts as 0 rather than
// refusing: a version string is decoration for the reader and a gate for
// dependencies, not a thing worth failing a load over.
[[nodiscard]] int compareVersions(const QString& a, const QString& b);

// Reads the table at `index` as a spec for the plugin whose folder is named
// `folder`. Leaves the stack as it found it.
//
// Refusals name the field, because the author is looking at their own file:
// "hello: Version must be a string, got number".
[[nodiscard]] std::expected<PluginSpec, QString> readSpecTable(lua_State* state, int index,
                                                               const QString& folder);

// Whether `id` is spellable as a folder and as a Lua identifier fragment.
[[nodiscard]] bool isValidPluginId(const QString& id);

} // namespace aoui::plugin
