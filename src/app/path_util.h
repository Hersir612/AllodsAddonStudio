#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "base/fs_util.h"

namespace aoui::app {

// The extension test lives in base/fs_util.h -- the search engine needs it too,
// and io/ cannot depend on app/. Pulled in by name so the ten call sites here
// read as they always did.
using io::hasExtension;

// The addon's widget folder: an existing "Widgets" in ANY case (addons are
// Windows-authored; on a case-sensitive FS "widgets/" must not spawn a second
// parallel folder), else the canonical new "Widgets".
[[nodiscard]] inline std::filesystem::path widgetsDirOf(const std::filesystem::path& addonRoot) {
    return io::resolveCaseInsensitive(addonRoot / "Widgets");
}

// Where an asset lands when nobody was asked where to put it -- a texture
// dropped onto the canvas. Case-insensitive for the same reason: the addons
// this editor opens were written on Windows.
[[nodiscard]] inline std::filesystem::path texturesDirOf(const std::filesystem::path& addonRoot) {
    return io::resolveCaseInsensitive(addonRoot / "Textures");
}

// And where the addon's sound bank lives when "Add sounds" was not told
// otherwise -- the folder every published addon with sounds already uses.
[[nodiscard]] inline std::filesystem::path soundsDirOf(const std::filesystem::path& addonRoot) {
    return io::resolveCaseInsensitive(addonRoot / "Sounds");
}

} // namespace aoui::app
