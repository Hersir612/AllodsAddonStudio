#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QString>
#include <QStringList>
#include <QTextStream>

#include "app/bundled_fonts.h"
#include "app/dependencies.h"
#include "cli/cli.h"
#include "cli/modes.h"
#include "io/texture_source.h"

namespace aoui::cli {

namespace {

// Every headless mode this binary has, with the line that says what it is for.
//
// One table because two readers need the list -- the dispatch below and
// --help -- and of the two, the one that would drift unnoticed is the help:
// nothing rebuilds to check it. Each mode still prints its own usage; this says
// only which modes exist.
struct CliMode {
    std::string_view name;
    std::string_view summary;
};

constexpr std::array kCliModes{
    CliMode{.name = "--deps",
            .summary = "init|check|install|add|update|remove|restore|rollback <addon> [owner/repo] "
                       "[--tag vX] [--dry-run] [--offline] [--json]"},
    CliMode{.name = "--emulate", .summary = "run an addon, or a corpus of them, as the game would"},
    CliMode{.name = "--api-conformance",
            .summary = "test Lua API contracts [--subsystem NAME] [--card SYMBOL] [--json]"},
    CliMode{.name = "--api-coverage",
            .summary = "how much of the client's Lua API the emulator answers"},
    CliMode{.name = "--lint-std", .summary = "the client's global surface as a luacheck std"},
    CliMode{.name = "--api-names",
            .summary = "the emulator's API name list (resources/emu/api_names.txt)"},
    CliMode{.name = "--api-stubs",
            .summary = "the Lua API as LuaCATS stubs for lua-language-server"},
    CliMode{.name = "--check-release",
            .summary = "check <addon> --tag vX.Y.Z [--package file] [--source repository] [--test "
                       "file] [--json]"},
    CliMode{.name = "--export-addon", .summary = "package <addon> <out.zip|out.pak>"},
    CliMode{.name = "--validate", .summary = "check an addon's descriptor and widget tree"},
    CliMode{.name = "--plugins-check",
            .summary = "load a folder of Lua extensions and report what is wrong with them"},
    CliMode{.name = "--screenshot", .summary = "render an addon to a PNG"},
    CliMode{.name = "--convert-texture", .summary = "PNG/JPG/PSD -> .(UITexture).xdb"},
    CliMode{.name = "--export-texture", .summary = ".(UITexture).xdb -> PNG"},
    CliMode{.name = "--convert-sounds", .summary = "build an addon's sound bank"},
    CliMode{.name = "--gen-update-key", .summary = "generate the update signing keypair"},
    CliMode{.name = "--make-update", .summary = "build a signed .aouiupd package"},
    CliMode{.name = "--verify-update", .summary = "check a package's signature"},
};

// Switches that change how the WINDOW comes up rather than replacing it with a
// headless job. Kept apart from kCliModes because --help introduces that list
// as "the headless modes", and this is not one of them -- but isKnownSwitch
// still has to know them, or a real launch would be refused as a typo.
constexpr std::array kGuiSwitches{
    std::string_view{"--mcp-serve"},  // serve MCP this launch, on an optional port
    std::string_view{"--no-plugins"}, // start without the Lua extensions
};

// Qt's own switches, which reach QApplication rather than this dispatch. Named
// here so that refusing an unknown leading flag cannot refuse a launch that
// used to work: `--style=fusion` is not a mode of ours and never was a typo.
constexpr std::array kQtSwitches{
    std::string_view{"--platform"},     std::string_view{"--platformpluginpath"},
    std::string_view{"--platformtheme"}, std::string_view{"--plugin"},
    std::string_view{"--qmljsdebugger"}, std::string_view{"--qwindowgeometry"},
    std::string_view{"--qwindowicon"},   std::string_view{"--qwindowtitle"},
    std::string_view{"--reverse"},       std::string_view{"--session"},
    std::string_view{"--style"},         std::string_view{"--stylesheet"},
    std::string_view{"--widgetcount"},   std::string_view{"--display"},
    std::string_view{"--geometry"},      std::string_view{"--title"},
};

// The switch itself, without the "=value" some of Qt's accept.
[[nodiscard]] constexpr std::string_view switchName(std::string_view token) {
    const std::size_t at = token.find('=');
    return at == std::string_view::npos ? token : token.substr(0, at);
}

[[nodiscard]] bool isKnownSwitch(std::string_view token) {
    const std::string_view name = switchName(token);
    return std::ranges::any_of(kCliModes,
                               [name](const CliMode& mode) { return mode.name == name; }) ||
           std::ranges::contains(kGuiSwitches, name) || std::ranges::contains(kQtSwitches, name);
}

// A stale DISPLAY in CI must not make a headless command abort in
// QGuiApplication. Users can still select a GL-capable platform explicitly.
[[nodiscard]] bool explicitPlatform(std::span<char* const> arguments) {
#if defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN)
    if (!qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        return true;
    return std::ranges::any_of(arguments, [](const char* argument) {
        const auto one = switchName(argument);
        return one == "-platform" || one == "--platform" || one == "-display" || one == "--display";
    });
#else
    static_cast<void>(arguments); // The native platform is always available on these hosts.
    return true;
#endif
}

// `--help`: which modes exist, and where to ask about one of them.
int printCliHelp() {
    QTextStream out(stdout);
    out << "Allods Addon Studio"
#ifdef AOUI_VERSION
        << " " << QStringLiteral(AOUI_VERSION)
#endif
        << " -- editor and emulator for Allods Online addons\n\n"
           "usage: aas [<mode> ...]\n\n"
           "With no mode the editor opens. The headless modes are:\n\n";
    constexpr int kNameColumn = 19; // the widest mode name, plus a space
    for (const CliMode& mode : kCliModes)
        out << "  "
            << QString::fromUtf8(mode.name.data(), static_cast<qsizetype>(mode.name.size()))
                   .leftJustified(kNameColumn)
            << QString::fromUtf8(mode.summary.data(),
                                 static_cast<qsizetype>(mode.summary.size()))
            << "\n";
    out << "\n  --help             this list\n"
           "  --version          the version, and nothing else\n"
           "\nEach mode prints its own usage when called with no arguments:\n"
           "`aas --emulate` lists everything a run accepts.\n";
    return 0;
}

} // namespace

// The headless modes, tried before any window exists: the answer is the exit
// code of the mode that ran, or nothing when the launch is the editor's.
std::optional<int> runHeadless(int& argc, char** argv) {
    // Headless update-package commands for the release scripts -- handled before
    // the GUI QApplication so they run on a build server with no display.
    if (argc >= 2) {
        // argv is a (count, pointer) pair from the C runtime; the span is what
        // carries that count into every read of it.
        const std::span<char* const> arguments{argv, static_cast<std::size_t>(argc)};
        const std::string_view cmd = arguments.subspan(1).front();
        if (cmd == "--help" || cmd == "-h")
            return printCliHelp();
        if (cmd == "--version") {
            QTextStream out(stdout);
#ifdef AOUI_VERSION
            out << QStringLiteral(AOUI_VERSION) << "\n";
#else
            out << "unversioned build\n";
#endif
            return 0;
        }
        // A leading flag that names no mode is a mistake, and answering it with
        // a window is the worst of both: a headless caller waits on something it
        // cannot see, and a typo (`--verion`) looks like a success. Qt's own
        // switches are exempt -- they were never ours to recognise.
        if (cmd.starts_with("--") && !isKnownSwitch(cmd)) {
            QTextStream out(stdout);
            out << "unknown option "
                << QString::fromUtf8(cmd.data(), static_cast<qsizetype>(cmd.size()))
                << " (--help lists the modes)\n";
            return 2;
        }
        if (cmd == "--screenshot") {
            // Needs a QGuiApplication (fonts + GL surface), unlike the pure
            // CLI commands below. Whatever can be answered without one is
            // answered first: on a host with no display, building it is an
            // abort, and that used to be the answer to a short command line too.
            constexpr std::size_t kNeeded = 4; // the program, the mode, an addon, a PNG
            if (arguments.size() < kNeeded) {
                QTextStream(stdout) << kScreenshotUsage;
                return 2;
            }
            if (!explicitPlatform(arguments) && qEnvironmentVariableIsEmpty("DISPLAY") &&
                qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
                QTextStream(stdout) << "no display to render on (on a displayless host run "
                                       "under Xvfb, or set QT_QPA_PLATFORM)\n";
                return 1;
            }
            const QGuiApplication gui(argc, argv);
            aoui::app::loadBundledFonts();
            const QStringList a = QCoreApplication::arguments();
            return screenshotAddon(a, a.value(2), a.value(3), a.value(4));
        }
        if (cmd == "--deps" || cmd == "--gen-update-key" || cmd == "--make-update" ||
            cmd == "--verify-update" || cmd == "--convert-texture" || cmd == "--convert-sounds" ||
            cmd == "--export-texture" || cmd == "--check-release" || cmd == "--export-addon" ||
            cmd == "--validate" || cmd == "--emulate" || cmd == "--api-coverage" ||
            cmd == "--api-conformance" || cmd == "--lint-std" || cmd == "--api-names" ||
            cmd == "--api-stubs" || cmd == "--plugins-check") {
            std::unique_ptr<QCoreApplication> cli;
            if (cmd == "--check-release" || cmd == "--emulate" || cmd == "--validate" ||
                cmd == "--api-conformance") {
                if (!explicitPlatform(arguments))
                    qputenv("QT_QPA_PLATFORM", "offscreen");
                cli = std::make_unique<QGuiApplication>(argc, argv);
                aoui::app::loadBundledFonts();
            } else {
                cli = std::make_unique<QCoreApplication>(argc, argv);
            }
            const QStringList a = QCoreApplication::arguments();
            const auto at = [&](int i) { return i < a.size() ? a.at(i) : QString(); };
            if (cmd == "--deps")
                return app::deps::command(a.mid(2));
            if (cmd == "--convert-sounds")
                return convertSounds(a);
            if (cmd == "--gen-update-key")
                return genUpdateKey(at(2), at(3));
            if (cmd == "--make-update")
                return makeUpdate(at(2), at(3), at(4), at(5));
            if (cmd == "--convert-texture") {
                const aoui::io::Mipmaps mips = a.contains(QStringLiteral("--mips"))
                                                   ? aoui::io::Mipmaps::Generate
                                                   : aoui::io::Mipmaps::None;
                QString type = at(4);
                if (type == QLatin1String("--mips"))
                    type.clear(); // flag given in the type slot -> auto-detect type
                return convertTexture(at(2), at(3), type, mips);
            }
            if (cmd == "--export-texture")
                return exportTexture(at(2), at(3));
            if (cmd == "--check-release")
                return checkRelease(a);
            if (cmd == "--export-addon")
                return exportAddonCli(a);
            if (cmd == "--validate")
                return validateAddonCli(a, at(2), a.contains(QStringLiteral("--strict")));
            if (cmd == "--emulate")
                return emulateAddonCli(a);
            if (cmd == "--api-conformance")
                return apiConformanceCli(a);
            if (cmd == "--api-coverage")
                return apiCoverageCli(a);
            if (cmd == "--lint-std")
                return lintStdCli(a);
            if (cmd == "--api-names")
                return apiNamesCli(a);
            if (cmd == "--api-stubs")
                return apiStubsCli(a);
            if (cmd == "--plugins-check")
                return pluginsCheckCli(at(2));
            return verifyUpdate(at(2));
        }
    }
    return std::nullopt;
}

} // namespace aoui::cli
