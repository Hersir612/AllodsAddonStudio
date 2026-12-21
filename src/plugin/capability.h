#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <QLatin1StringView>
#include <QStringView>

// What a plugin is allowed to do beyond looking.
//
// Qt Creator gates exactly two things (network and package install) and leaves
// the filesystem, `os.execute` and `package.loadlib` wide open; its own source
// carries two TODOs saying so. This editor has no network and no process
// spawning to gate at all -- what it has instead are the two doors that matter
// here: changing the user's addon, and touching files outside the plugin's own
// folder. Both are refused until granted, and the grant is per plugin.
namespace aoui::plugin {

enum class Capability : std::uint8_t {
    // Add/delete/rename a widget, set a property, save -- through the same undo
    // commands the hand uses.
    DocumentWrite,
    // Read or write a file that is neither in the plugin's folder nor in its
    // own data folder. (The open addon's folder is reachable without this: a
    // plugin that may change the addon through the document API is not made
    // safer by being unable to read the files it is changing.)
    FilesOutsideOwn,
};

enum class Grant : std::uint8_t { Ask, Allow, Deny };

inline constexpr std::array kCapabilities{Capability::DocumentWrite, Capability::FilesOutsideOwn};

// The settings key and the identity in a log line. Latin and untranslated: it
// is written into the config file and read back by a later version, possibly
// under another UI language.
[[nodiscard]] constexpr QLatin1StringView capabilityKey(Capability which) noexcept {
    switch (which) {
    case Capability::DocumentWrite:
        return QLatin1StringView{"documentWrite"};
    case Capability::FilesOutsideOwn:
        return QLatin1StringView{"filesOutsideOwn"};
    }
    return QLatin1StringView{""};
}

[[nodiscard]] constexpr std::optional<Capability> capabilityFromKey(QStringView key) noexcept {
    for (const Capability which : kCapabilities)
        if (key == capabilityKey(which))
            return which;
    return std::nullopt;
}

[[nodiscard]] constexpr QLatin1StringView grantKey(Grant grant) noexcept {
    switch (grant) {
    case Grant::Ask:
        return QLatin1StringView{"ask"};
    case Grant::Allow:
        return QLatin1StringView{"allow"};
    case Grant::Deny:
        return QLatin1StringView{"deny"};
    }
    return QLatin1StringView{"ask"};
}

[[nodiscard]] constexpr Grant grantFromKey(QStringView key) noexcept {
    if (key == grantKey(Grant::Allow))
        return Grant::Allow;
    if (key == grantKey(Grant::Deny))
        return Grant::Deny;
    return Grant::Ask;
}

} // namespace aoui::plugin
