#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include <QSettings>
#include <QString>

#include "base/fs_util.h"
#include "io/game_resources.h"

// Where the game's own resources live, as far as this installation of the
// editor is concerned.
//
// The client resolves an addon's "/Mods/..." references against its data root,
// and its shared Lua scripts sit in the same tree. Both are the same setting,
// so an addon opened on the canvas and the same addon run by the emulator see
// one answer instead of two that can disagree.
namespace aoui::app {

inline constexpr auto kGameRootKey = "resources/gameRoot";

// The configured folder, or one auto-detected from where the addon sits.
// Nothing when neither applies: in-game references then stay unresolved, and
// the loader says so per reference.
[[nodiscard]] inline std::optional<std::filesystem::path> gameRootFor(
    const std::filesystem::path& addonDir) {
    const QString configured = QSettings().value(QString::fromLatin1(kGameRootKey)).toString();
    if (!configured.isEmpty())
        return io::toPath(configured);
    return io::GameResources::autoDetect(addonDir);
}

namespace detail {
// The layer of last resort for in-game hrefs -- in practice the client's .pak
// archives. Installed rather than included: this header is reached by almost
// everything, and linking a 45 MB pak index into every test that happens to
// load an addon would be a heavy price for a layer most of them never use.
using FallbackProvider =
    std::shared_ptr<const io::ResourceFallback> (*)(const std::filesystem::path&);
// The one process-wide slot, behind a function rather than a namespace-scope
// mutable variable (I.2): only the two functions below can reach it.
[[nodiscard]] inline FallbackProvider& fallbackProviderSlot() {
    static FallbackProvider provider = nullptr;
    return provider;
}
} // namespace detail

// Install (or clear) that layer. The application calls this once at startup;
// anything that does not stays exactly as it was before paks existed.
inline void setIngameFallbackProvider(detail::FallbackProvider provider) {
    detail::fallbackProviderSlot() = provider;
}

// The same as a resolver, ready to hand to io::Project -- with the installed
// fallback attached, so an href naming a stock resource that exists in no
// loose file can still find one.
[[nodiscard]] inline std::optional<io::GameResources> gameResourcesFor(
    const std::filesystem::path& addonDir) {
    const std::optional<std::filesystem::path> root = gameRootFor(addonDir);
    if (!root.has_value())
        return std::nullopt;
    io::GameResources resources{*root};
    if (const detail::FallbackProvider provider = detail::fallbackProviderSlot())
        resources.setFallback(provider(addonDir));
    return resources;
}

} // namespace aoui::app
