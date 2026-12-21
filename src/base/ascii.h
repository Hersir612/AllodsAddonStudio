#pragma once

#include <cctype>
#include <string>

// ASCII-only text helpers with no Qt dependency. In base/ because both the
// exporter and the validator lower-case identifiers the same way, and two
// private copies of the same loop is one more than a rule needs.
namespace aoui::base {

[[nodiscard]] inline std::string toLower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace aoui::base
