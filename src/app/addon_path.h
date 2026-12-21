#pragma once

#include <filesystem>
#include <system_error>

namespace aoui::app {

// Results and language-server replies can outlive the project they describe.
// Check the resolved path as well, including links in intermediate directories.
[[nodiscard]] inline bool withinAddon(const std::filesystem::path& file,
                                      const std::filesystem::path& root) {
    if (file.empty() || root.empty())
        return false;
    std::error_code ec;
    const auto relative = std::filesystem::relative(file, root, ec);
    return !ec && !relative.empty() && relative != "." && *relative.begin() != "..";
}

} // namespace aoui::app
