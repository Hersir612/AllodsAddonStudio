#pragma once

// The session's view of the client's .pak archives.
//
// One index per process, built on first use and never at startup: it is ~45 MB
// and reading 711 central directories takes about half a second, which is fine
// to pay when somebody opens the browser and rude to pay when they open the
// application. It is cached on disk between runs, keyed by the packs folder,
// so the second launch is a single read.
//
// Split from io::PakIndex for the same reason app/game_root.h is split from
// io::GameResources: the io layer answers questions, and this is where the
// settings and the one shared instance live.

#include <filesystem>
#include <memory>
#include <optional>

#include <QCryptographicHash>
#include <QSettings>
#include <QStandardPaths>

#include "app/game_root.h"
#include "base/fs_util.h"
#include "io/game_resources.h"
#include "io/pak_index.h"
#include "io/pak_resources.h"

namespace aoui::app {

// An explicit packs folder, overriding what the game root implies.
inline constexpr auto kPacksDirKey = "resources/packsDir";

// Where the client's archives are, for a session that may have no addon open.
// The setting wins; otherwise the game root decides, and `addonDir` only helps
// when the root itself is being auto-detected from an open addon.
[[nodiscard]] inline std::optional<std::filesystem::path> packsDirFor(
    const std::filesystem::path& addonDir = {}) {
    const QString configured = QSettings().value(QString::fromLatin1(kPacksDirKey)).toString();
    if (!configured.isEmpty())
        return io::toPath(configured);
    if (const std::optional<std::filesystem::path> root = gameRootFor(addonDir))
        return io::GameResources::packsIn(*root);
    return std::nullopt;
}

// Per-packs-folder scratch space: the index cache and the texture-geometry
// answers. Keyed by a hash of the folder so two clients do not share one.
[[nodiscard]] inline std::filesystem::path pakCacheDirFor(const std::filesystem::path& packsDir) {
    const QByteArray key =
        QCryptographicHash::hash(io::toQString(packsDir).toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(16);
    return io::toPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)) /
           "pak-cache" / io::toPath(QString::fromLatin1(key));
}

// Where the chosen geometry of pak textures is remembered. One file, named
// here rather than in two places: the browser writes a person's answer into
// it and the resource layer draws the canvas from it, and those two disagreeing
// would mean a corrected texture that stays wrong everywhere but the browser.
[[nodiscard]] inline std::filesystem::path pakTextureDimsFile(
    const std::filesystem::path& packsDir) {
    return pakCacheDirFor(packsDir) / "texture-dims.json";
}

// The shared index over `packsDir`, built (or loaded from cache) on demand.
// `progress` is only consulted on a real build. Null when the folder holds no
// paks or does not exist.
[[nodiscard]] std::shared_ptr<const io::PakIndex> sharedPakIndex(
    const std::filesystem::path& packsDir, const io::PakIndex::Progress& progress = {});

// The shared index ONLY if it is already built for `packsDir`; never builds
// one. For callers that may ask often and must not pay for the answer -- the
// command palette types a query per keystroke, and a scope that quietly spent
// half a second reading 711 archives would be a scope nobody wanted.
[[nodiscard]] std::shared_ptr<const io::PakIndex> existingPakIndex(
    const std::filesystem::path& packsDir);

// Forget it, so the next call rebuilds: the packs folder or the game root
// changed, or the user asked for a rebuild outright.
void resetPakIndex();

// Whether in-game hrefs the disk cannot answer should be served out of the
// paks. On by default; a person who wants the editor to see exactly what a
// bare addon folder sees can turn it off in one click.
inline constexpr auto kUsePaksKey = "resources/usePaks";

// The pak layer for `packsDir`, ready to hand to GameResources::setFallback.
// Null when the setting is off, the folder holds no paks, or the index is not
// built yet -- resolution then behaves exactly as it did before this existed.
[[nodiscard]] std::shared_ptr<const io::ResourceFallback> pakFallbackFor(
    const std::filesystem::path& addonDir);

// The same layer, named outright rather than found through the settings --
// what a headless run uses, where there is no application identity to read a
// setting from and the game root came in on the command line.
[[nodiscard]] std::shared_ptr<const io::ResourceFallback> pakFallbackIn(
    const std::filesystem::path& packsDir);

} // namespace aoui::app
