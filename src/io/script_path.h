#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <system_error>

#include "base/fs_util.h"

// Resolving a declared script path against what is actually on disk.
//
// AddonDesc always lists sources (`Scripts/Foo.lua`), but the client loads a
// compiled `Foo.luac` when the source is absent -- that is how most published
// addons ship (Universe and UniverseMeter carry only bytecode, with the
// sources parked in a folder the descriptor never mentions). Anything that
// reasons about an addon's scripts has to follow the same substitution, or a
// perfectly valid addon reads as twenty missing files.
namespace aoui::io {

// Extensions tried for a declared `.lua` entry, in the client's precedence:
// the source first (it carries the line numbers a stripped dump lacks), then
// the plain dump, then the per-architecture dumps documented for dual-arch
// addons -- x64 before x86, since that is what this build runs.
inline constexpr std::array kScriptSuffixes{"", ".luac", ".luac.x64", ".luac.x86"};

// The file that satisfies `declared`, or nullopt when nothing does.
[[nodiscard]] inline std::optional<std::filesystem::path>
resolveScriptPath(const std::filesystem::path& declared) {
    for (const char* const suffix : kScriptSuffixes) {
        std::filesystem::path candidate = declared;
        if (*suffix != '\0') {
            candidate.replace_extension();                    // drop ".lua"
            candidate += std::filesystem::path(suffix);       // ".luac[.xNN]"
        }
        // Not const: it is returned, and const would copy instead of moving.
        std::filesystem::path resolved = resolveCaseInsensitive(candidate);
        std::error_code ec;
        if (std::filesystem::is_regular_file(resolved, ec))
            return resolved;
    }
    return std::nullopt;
}

// Whether `resolved` is a compiled substitute rather than readable source.
[[nodiscard]] inline bool isCompiledScript(const std::filesystem::path& resolved) {
    const std::string name = lowerAscii(pathToUtf8(resolved.filename()));
    return name.ends_with(".luac") || name.ends_with(".luac.x64") || name.ends_with(".luac.x86");
}

} // namespace aoui::io
