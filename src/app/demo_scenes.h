#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <vector>

#include <QString>

#include "model/xdb_object.h"

// The scenes the editor builds for itself: what a smoke run, a screenshot of
// the documentation and a first launch with no addon at hand open. They are
// addons like any other -- built through the model and, where they reach the
// disk, written by the same save a real one goes through.
namespace aoui::app {

// Build a small demo addon (a Form with coloured child panels) on disk so the
// renderer has something to show. Returns the descriptor path, or why the
// addon is not there whole.
[[nodiscard]] std::expected<std::filesystem::path, QString>
buildDemoAddon(const std::filesystem::path& root);

// The textured scene: in memory, with a real DXT1 .bin written under `dir`.
// `keep` owns every object of it; the returned root points into `keep`.
[[nodiscard]] model::XdbObject*
buildTexturedScene(const std::filesystem::path& dir,
                   std::vector<std::unique_ptr<model::XdbObject>>& keep);

// The canvas-aids scene: in memory, colour layers only. Overlapping panels for
// X-Ray, an additive "glow" layer, and a button with a layer per state.
[[nodiscard]] model::XdbObject*
buildAidsScene(std::vector<std::unique_ptr<model::XdbObject>>& keep);

} // namespace aoui::app
