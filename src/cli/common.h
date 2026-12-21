#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include <QByteArray>
#include <QLatin1StringView>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include "emu/texture_ids.h"
#include "io/game_resources.h"
#include "io/game_texture_source.h"

// What the headless modes share: where a run finds the game's resources, how a
// path argument becomes a descriptor, and the flag tables every verb checks its
// command line against.
namespace aoui::cli {

// Where "/Mods/..." references resolve for a headless run: named outright with
// --game-root, or found next to the addon. See the definition for why not the
// editor's settings.
[[nodiscard]] std::optional<io::GameResources>
cliGameResources(const QStringList& args, const std::filesystem::path& addonDir);

// The game's own icons for a headless run; null when there are none. Owned by
// the caller for the whole run: the runtime's TextureIds point into it.
[[nodiscard]] std::unique_ptr<io::GameTextureSource>
cliGameTextures(const QStringList& args, const std::filesystem::path& addonDir);

// What RunOptions::gameTexture wants, over a source that may be absent.
[[nodiscard]] emu::GameTextureResolver resolverOver(io::GameTextureSource* source);

// A CLI path argument as a descriptor on disk: the descriptor itself, a folder
// holding it, or an archive, which is unpacked into `scratch` -- the returned
// path stays valid only while that directory lives.
[[nodiscard]] std::optional<std::filesystem::path>
resolveAddonArg(const QString& pathArg, std::unique_ptr<QTemporaryDir>& scratch, QTextStream& out);

// Whether a flag carries a value, and whether that value is optional.
//
// An enum rather than two bools, because the third case is real: --profile may
// be followed by "count", by "time", or by nothing at all.
enum class FlagValue : std::uint8_t { None, Required, Optional };

struct FlagSpec {
    QLatin1StringView name;
    FlagValue value = FlagValue::None;
};

// Every value given for a REPEATABLE flag, in the order they were written.
[[nodiscard]] QStringList repeatedOption(const QStringList& args, const QString& name);

// Refuses a flag this verb does not recognise; says which on `out`.
[[nodiscard]] bool refuseUnknownFlags(const QStringList& args, std::span<const FlagSpec> known,
                                      QTextStream& out);

// Whether `usage` names every flag of `flags` as a flag -- followed by a space
// or a closing bracket, so "--break" is not found inside "--break-seam".
[[nodiscard]] consteval bool namesEveryFlag(std::string_view usage,
                                            std::span<const FlagSpec> flags) {
    for (const FlagSpec& flag : flags) {
        const std::string_view name{flag.name.data(), static_cast<std::size_t>(flag.name.size())};
        bool named = false;
        for (std::size_t at = usage.find(name); at != std::string_view::npos && !named;
             at = usage.find(name, at + 1)) {
            const std::size_t end = at + name.size();
            named = end < usage.size() && (usage.at(end) == ' ' || usage.at(end) == ']');
        }
        if (!named)
            return false;
    }
    return true;
}

// Writes `text` to `path` whole or not at all, or to stdout when there is no
// path. The generators' shared tail; the answer is the exit code.
[[nodiscard]] int writeGenerated(QTextStream& out, const QString& path, const QByteArray& text);

} // namespace aoui::cli
