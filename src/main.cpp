#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>

#include <QApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QString>
#include <QTranslator>

#include "app/MainWindow.h"
#include "app/bundled_fonts.h"
#include "app/crash_handler.h"
#include "app/game_root.h"
#include "app/pak_session.h"
#include "app/profile_migration.h"
#include "app/startup_hooks.h"
#include "app/theme.h"
#include "cli/cli.h"

namespace {

// Exit code for an exception that reached `main`, kept apart from the 0/1/2 the
// CLI commands already spend.
constexpr int kFatalExitCode = 3;

} // namespace

// A function-try-block, not a bare body: an exception that reaches `main`
// would otherwise unwind past it into std::terminate with no diagnostic. The
// handlers name the failure on stderr and leave a distinct exit code.
int main(int argc, char** argv) try {
    // First thing: the crash trap (Windows writes crash-<pid>.txt to
    // %LOCALAPPDATA%/AllodsAddonStudio with a module+offset stack).
    aoui::app::installCrashHandler();

    if (const std::optional<int> code = aoui::cli::runHeadless(argc, argv))
        return *code;

    QApplication app(argc, argv);
    // In-game hrefs the disk cannot answer fall through to the client's .pak
    // archives. Installed here so the layer is the application's choice and
    // not a link-time dependency of everything that loads an addon.
    aoui::app::setIngameFallbackProvider(&aoui::app::pakFallbackFor);
    aoui::app::initializeProfile();
    QApplication::setApplicationDisplayName(QStringLiteral("Allods Addon Studio"));
#ifdef AOUI_VERSION
    QApplication::setApplicationVersion(QStringLiteral(AOUI_VERSION));
#endif

    // UI language: a saved preference (View ▸ Language) overrides the system
    // locale; "ru" installs the bundled Russian translation plus Qt's own
    // (qtbase_ru, for the standard dialog buttons). Default English needs none.
    {
        QString lang = QSettings().value(QStringLiteral("ui/language")).toString();
        if (lang.isEmpty())
            lang = QLocale::system().name().section(QLatin1Char('_'), 0, 0);
        if (lang == QLatin1String("ru")) {
            auto* uiTr = new QTranslator(&app);
            if (uiTr->load(QStringLiteral(":/i18n/aouieditor_ru")))
                QApplication::installTranslator(uiTr);
            auto* qtTr = new QTranslator(&app);
            // Windows places translations beside the executable and the
            // Linux bundle one level above bin/. CWD belongs to the user.
            const QDir bin(QCoreApplication::applicationDirPath());
            const QString qtCatalog = QStringLiteral("qtbase_ru");
            if (qtTr->load(qtCatalog, bin.filePath(QStringLiteral("translations"))) ||
                qtTr->load(qtCatalog, bin.filePath(QStringLiteral("../translations"))) ||
                qtTr->load(qtCatalog, QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
                QApplication::installTranslator(qtTr);
        }
    }

    // Apply the saved theme before any widget is built so the whole UI (docks,
    // tree, inspector, script editor) comes up in the chosen palette.
    aoui::app::applyThemeById(aoui::app::savedThemeId());

    // Crash resilience: mark the session dirty now, clean again after a normal
    // exit. If the previous session never reached the clean mark AND the
    // graphics backend was left on auto, fall back to OpenGL — a real crash
    // report showed the fault inside d3d11.dll during Qt's frame flush, and
    // OpenGL sidesteps the driver path entirely. The user can switch back via
    // View ▸ Graphics backend.
    // Not in a smoke run, though: those are killed by their own timeouts often
    // enough, and one such kill would otherwise pin the shared test config to
    // OpenGL — which has no display to talk to under offscreen and hangs, so
    // every later run in that build tree would hang too.
    {
        QSettings settings;
        const bool selfTest = std::getenv("AOUI_SELFTEST") != nullptr;
        const bool cleanExit = settings.value(QStringLiteral("ui/cleanExit"), true).toBool();
        if (!cleanExit && !selfTest &&
            settings.value(QStringLiteral("ui/rhiBackend"), QStringLiteral("auto")).toString() ==
                QLatin1String("auto")) {
            settings.setValue(QStringLiteral("ui/rhiBackend"), QStringLiteral("opengl"));
            settings.setValue(QStringLiteral("ui/backendFellBack"), true); // MainWindow logs it
        }
        settings.setValue(QStringLiteral("ui/cleanExit"), false);
        settings.sync();
    }

    aoui::app::loadBundledFonts();

    aoui::app::MainWindow window;
    window.show();

    if (const std::optional<int> code = aoui::app::runStartupHooks(window, app))
        return *code;

    const int rc = QApplication::exec();
    QSettings().setValue(QStringLiteral("ui/cleanExit"), true);
    return rc;
} catch (const std::exception& e) {
    // fputs and not std::println: the report itself must not throw. An
    // exception leaving a handler of main is std::terminate with no diagnostic
    // at all -- the same bargain the contract abort path strikes (реестр #2).
    std::fputs("fatal: ", stderr);
    std::fputs(e.what(), stderr);
    std::fputs("\n", stderr);
    return kFatalExitCode;
} catch (...) {
    std::fputs("fatal: unknown exception\n", stderr);
    return kFatalExitCode;
}
