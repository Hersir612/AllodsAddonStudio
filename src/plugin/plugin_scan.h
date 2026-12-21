#pragma once

#include <vector>

#include <QString>

#include "plugin/plugin_spec.h"

namespace aoui::plugin {

// Something wrong with one folder, said where the author can act on it.
struct ScanProblem {
    QString where{};   // absolute folder or file
    QString message{}; // already carries the plugin's name
};

struct ScanResult {
    // Load order: every plugin comes after the ones it depends on.
    std::vector<PluginSpec> ordered{};
    std::vector<ScanProblem> problems{};
};

// Reads every `<root>/<name>/<name>.lua` and orders what it found.
//
// The spec file is executed to be read -- there is no other way to get a Lua
// table -- but it is executed in a state with **no editor API at all** and with
// the watchdog armed. That is what turns "a spec file must only return a table"
// from a request into a rule: a spec that tries to do work reaches for `aoui`,
// finds nil, and fails as a load error naming its own line.
//
// A folder with no spec file of its own name is reported rather than skipped:
// silence there is indistinguishable from "the editor did not see my plugin",
// which is the first thing an author gets wrong.
[[nodiscard]] ScanResult scanPlugins(const QString& root);

// The ordering on its own, for callers that already have the specs (the tests,
// and a reload that keeps what it read). Plugins whose required dependency is
// missing, too old or circular are dropped with a problem each.
[[nodiscard]] ScanResult orderByDependencies(std::vector<PluginSpec> found);

} // namespace aoui::plugin
