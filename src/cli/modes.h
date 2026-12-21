#pragma once

#include <QLatin1StringView>
#include <QString>
#include <QStringList>

#include "io/texture_source.h"

// The entry point of each headless mode, for the dispatch (cli/dispatch.cpp).
// Each takes the arguments it reads and returns the process's exit code; what a
// mode does and prints is told where it is defined.
namespace aoui::cli {
[[nodiscard]] int checkRelease(const QStringList& args);

// cli/update_cli.cpp -- the update package, for the release scripts.
[[nodiscard]] int genUpdateKey(const QString& privPath, const QString& snippetPath);
[[nodiscard]] int makeUpdate(const QString& version, const QString& bundleDir,
                             const QString& outPath, const QString& privPath);
[[nodiscard]] int verifyUpdate(const QString& pkgPath);

// cli/convert_cli.cpp -- textures and sound banks.
[[nodiscard]] int convertTexture(const QString& image, const QString& outXdb, const QString& type,
                                 io::Mipmaps mips);
[[nodiscard]] int exportTexture(const QString& inXdb, const QString& outPng);
[[nodiscard]] int convertSounds(const QStringList& a);

// cli/addon_cli.cpp -- an addon looked at without running it.
// The --screenshot command line. The dispatcher prints it too: a short command
// line is answered before any display is needed.
inline constexpr QLatin1StringView kScreenshotUsage{
    "usage: --screenshot <AddonDesc.(UIAddon).xdb | addon folder> <out.png> [WxH]\n"};
[[nodiscard]] int screenshotAddon(const QStringList& args, const QString& pathArg,
                                  const QString& outPng, const QString& sizeArg);
[[nodiscard]] int pluginsCheckCli(const QString& folderArg);
[[nodiscard]] int exportAddonCli(const QStringList& args);
[[nodiscard]] int validateAddonCli(const QStringList& args, const QString& pathArg, bool strict);

// cli/emulate_cli.cpp -- an addon run as the game would run it.
[[nodiscard]] int emulateAddonCli(const QStringList& args);

// cli/api_cli.cpp -- what the emulator knows of the client's Lua API.
[[nodiscard]] int apiConformanceCli(const QStringList& args);
[[nodiscard]] int apiCoverageCli(const QStringList& args);
[[nodiscard]] int apiNamesCli(const QStringList& args);
[[nodiscard]] int lintStdCli(const QStringList& args);
[[nodiscard]] int apiStubsCli(const QStringList& args);

} // namespace aoui::cli
