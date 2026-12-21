#include "cli/common.h"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>


#include <QByteArray>
#include <QDir>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include "app/pak_session.h"
#include "base/fs_util.h"
#include "emu/texture_ids.h"
#include "io/archive_extract.h"
#include "io/game_resources.h"
#include "io/game_texture_source.h"
#include "io/pak.h"
#include "io/project.h"

namespace aoui::cli {

namespace fs = std::filesystem;

// Where "/Mods/..." references resolve for a headless run. The GUI reads this
// from its settings, which a CLI invocation has no business touching (it runs
// before the application identity is set), so it is either named outright or
// found next to the addon.
[[nodiscard]] std::optional<aoui::io::GameResources> cliGameResources(const QStringList& args,
                                                                     const fs::path& addonDir) {
    const qsizetype at = args.indexOf(QStringLiteral("--game-root"));
    std::optional<fs::path> root;
    if (at >= 0 && at + 1 < args.size())
        root = aoui::io::toPath(args.at(at + 1));
    else
        root = aoui::io::GameResources::autoDetect(addonDir);
    if (!root.has_value())
        return std::nullopt;
    aoui::io::GameResources resources{*root};
    // The client keeps most of its interface inside .pak archives, so a
    // headless run resolves the same names the GUI does. Named outright
    // rather than read from settings: a CLI invocation has no identity to
    // read one from.
    if (const std::optional<fs::path> packs = aoui::io::GameResources::packsIn(*root))
        resources.setFallback(aoui::app::pakFallbackIn(*packs));
    return resources;
}

// The game's own icons for a headless run, from the same resources the addon's
// "/..." hrefs resolve against. Null when there are none; the run's icons then
// carry no picture, as they always did. Owned by the caller for the whole run:
// the runtime's TextureIds point into it.
[[nodiscard]] std::unique_ptr<aoui::io::GameTextureSource>
cliGameTextures(const QStringList& args, const fs::path& addonDir) {
    std::optional<aoui::io::GameResources> resources = cliGameResources(args, addonDir);
    if (!resources.has_value())
        return nullptr;
    return std::make_unique<aoui::io::GameTextureSource>(std::move(*resources));
}

// What RunOptions::gameTexture wants, over a source that may be absent.
[[nodiscard]] aoui::emu::GameTextureResolver resolverOver(aoui::io::GameTextureSource* source) {
    if (source == nullptr)
        return {};
    return [source](std::string_view href) { return source->find(href); };
}

// A CLI path argument as a descriptor on disk. Three shapes are accepted, the
// same three the GUI's Open takes: the descriptor itself, a folder holding it,
// or an archive (.zip/.rar/.7z/.pak) -- published addons ship as the last, and
// a headless run had no way to reach one before.
//
// An archive is unpacked into `scratch`, which the caller owns: the returned
// path stays valid only while that directory lives.
[[nodiscard]] std::optional<fs::path> resolveAddonArg(const QString& pathArg,
                                                      std::unique_ptr<QTemporaryDir>& scratch,
                                                      QTextStream& out) {
    fs::path rootFile = aoui::io::toPath(pathArg);
    std::error_code ec;
    if (aoui::io::isAddonArchive(rootFile)) {
        const bool isPak =
            aoui::io::lowerAscii(aoui::io::pathToUtf8(rootFile.extension())) == ".pak";
        if (isPak && !aoui::io::pakHoldsAddonDesc(rootFile)) {
            out << pathArg << " is a client resource pak, not an addon\n";
            return std::nullopt;
        }
        scratch = std::make_unique<QTemporaryDir>(
            QDir::temp().filePath(QStringLiteral("aoui-addon-XXXXXX")));
        if (!scratch->isValid()) {
            out << "cannot create a temporary folder for " << pathArg << "\n";
            return std::nullopt;
        }
        const fs::path destDir =
            aoui::io::addonExtractionDir(aoui::io::toPath(scratch->path()), rootFile);
        const auto res = isPak ? aoui::io::extractPak(rootFile, destDir)
                               : aoui::io::extractArchive(pathArg, destDir);
        if (!res) {
            out << "cannot extract " << pathArg << ": " << res.error() << "\n";
            return std::nullopt;
        }
        rootFile = destDir;
    }
    if (fs::is_directory(rootFile, ec)) {
        const std::optional<fs::path> desc = aoui::io::findAddonDesc(rootFile);
        if (!desc.has_value()) {
            out << "no AddonDesc.(UIAddon).xdb under " << pathArg << "\n";
            return std::nullopt;
        }
        rootFile = *desc;
    }
    // Whole, so the descriptor's folder is a folder: a bare
    // "AddonDesc.(UIAddon).xdb" typed inside the addon has an empty parent, and
    // the folder is the addon's system name ("UserAddon/" + FOLDER_NAME).
    if (fs::path whole = fs::absolute(rootFile, ec); !ec)
        rootFile = std::move(whole);
    return rootFile;
}

// Every value given for a REPEATABLE flag, in the order they were written.
// `option()` above answers with the first occurrence only, which is right for
// the flags that name one thing and useless for --addon, which names a set.
[[nodiscard]] QStringList repeatedOption(const QStringList& args, const QString& name) {
    QStringList values;
    for (qsizetype at = 0; at + 1 < args.size(); ++at)
        if (args.at(at) == name)
            values << args.at(at + 1);
    return values;
}

// Refuses a flag this verb does not recognise.
//
// Options are read by looking each name up in argv, which means a
// misspelling is simply never found: `--tikcs 500` used to run the DEFAULT
// sixty frames and say nothing, and the report it printed was a true report of
// the wrong run. Anything that silently ignores half its instructions cannot be
// used to compare two runs, which is what this whole surface is for.
//
// A REQUIRED value is consumed whatever it looks like -- a --log-point message
// or a --break-if expression may begin with two dashes, and the option reader
// would take it either way. An OPTIONAL one is consumed only when it does not,
// which is exactly the rule the option reader already applies to it.
[[nodiscard]] bool refuseUnknownFlags(const QStringList& args, std::span<const FlagSpec> known,
                                      QTextStream& out) {
    for (qsizetype at = 1; at < args.size(); ++at) {
        const QString& token = args.at(at);
        if (!token.startsWith(QLatin1String("--")))
            continue; // a positional, or a value already stepped over
        const auto spec = std::ranges::find_if(
            known, [&token](const FlagSpec& candidate) { return token == candidate.name; });
        if (spec == known.end()) {
            out << "unknown option " << token << "\n";
            return false;
        }
        if (spec->value == FlagValue::Required)
            ++at;
        else if (spec->value == FlagValue::Optional && at + 1 < args.size()
                 && !args.at(at + 1).startsWith(QLatin1String("--")))
            ++at;
    }
    return true;
}

// Writes `text` to `path` whole or not at all, or to stdout when there is no
// path. The generators' shared tail: a run that fails halfway must not leave a
// half-written list where a whole one was.
int writeGenerated(QTextStream& out, const QString& path, const QByteArray& text) {
    if (path.isEmpty()) {
        out << QString::fromUtf8(text);
        return 0;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
        out << "could not write " << path << ": " << file.errorString() << "\n";
        return 2;
    }
    out << "wrote " << path << "\n";
    return 0;
}

} // namespace aoui::cli
