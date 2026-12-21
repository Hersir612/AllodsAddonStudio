#include "app/startup_hooks.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <DockManager.h> // ADS: the AOUI_RAISE dock hook
#include <DockWidget.h>

#include <QApplication>
#include <QCompleter>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QScrollArea>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/PluginService.h"
#include "app/addon_context.h"
#include "app/demo_scenes.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "model/ref.h"
#include "render/layout.h"
#include "render/offscreen.h"

namespace aoui::app {

namespace fs = std::filesystem;

std::optional<int> runStartupHooks(MainWindow& window, QApplication& app) {
    // Headless hooks: AOUI_TEXDEMO=<dir> builds an in-memory textured scene;
    // AOUI_DEMO=<dir> builds & opens a colored demo addon; AOUI_OPEN=<file>
    // loads an existing one.
    if (qEnvironmentVariableIsSet("AOUI_ASYNC_TEST")) {
        const auto built = buildDemoAddon(io::toPath(qEnvironmentVariable("AOUI_ASYNC_TEST")));
        const auto* session = window.findChild<EmulatorSession*>();
        if (!built || !session)
            return 1;
        // Observe event-loop stalls even on the last tick, while the runtime takes
        // ownership of the prepared sandbox. Keep timings diagnostic on loaded CI hosts.
        struct Pulse {
            QElapsedTimer clock;
            qint64 preparation = 0;
            qint64 launch = 0;
            void tick(bool busy) {
                auto& longest = busy ? preparation : launch;
                longest = std::max(longest, clock.restart());
            }
        };
        const auto pulse = std::make_shared<Pulse>();
        auto* heartbeat = new QTimer(&window);
        QObject::connect(heartbeat, &QTimer::timeout, &window,
                         [pulse, &window] { pulse->tick(window.documentBusy()); });
        pulse->clock.start();
        heartbeat->start(16);
        QObject::connect(&window, &MainWindow::addonSaved, &window,
                         [&window] { window.startEmulator(); });
        QObject::connect(session, &EmulatorSession::stateChanged, &window, [session, pulse] {
            if (session->active())
                QTimer::singleShot(0, session, [pulse] {
                    pulse->tick(false);
                    const auto timing = QStringLiteral("AOUI_ASYNC_TEST: peak GUI interval (ms), "
                                                       "worker active %1, launch %2\n")
                                            .arg(pulse->preparation)
                                            .arg(pulse->launch);
                    std::fputs(qPrintable(timing), stderr);
                    QCoreApplication::exit(0);
                });
        });
        QObject::connect(session, &EmulatorSession::failed, &window,
                         [] { QCoreApplication::exit(1); });
        window.openProjectAsync(*built, [&window](bool ok) {
            if (!ok || !QMetaObject::invokeMethod(&window, "saveAddon") || !window.documentBusy())
                QCoreApplication::exit(1);
        });
        if (!window.documentBusy())
            return 1;
        QTimer::singleShot(90000, &window, [] { QCoreApplication::exit(1); });
        return std::nullopt;
    }
    static std::vector<std::unique_ptr<aoui::model::XdbObject>> demoKeep;
    aoui::model::XdbObject* inMemoryRoot = nullptr;
    // Paths come via qEnvironmentVariable (not getenv): on Windows the narrow
    // environment is ACP-encoded, which mangles non-ASCII (Cyrillic) paths.
    if (std::getenv("AOUI_AIDDEMO") != nullptr)
        window.openInMemoryRoot(inMemoryRoot = buildAidsScene(demoKeep));
    else if (const QString tdemo = qEnvironmentVariable("AOUI_TEXDEMO"); !tdemo.isEmpty())
        window.openInMemoryRoot(inMemoryRoot =
                                    buildTexturedScene(aoui::io::toPath(tdemo), demoKeep));
    else if (const QString demo = qEnvironmentVariable("AOUI_DEMO"); !demo.isEmpty()) {
        if (const std::expected<fs::path, QString> built = buildDemoAddon(aoui::io::toPath(demo)))
            window.openPath(*built);
        else
            qWarning().noquote() << "AOUI_DEMO:" << built.error();
    } else if (const QString open = qEnvironmentVariable("AOUI_OPEN"); !open.isEmpty())
        window.openPath(aoui::io::toPath(open));
    // Nobody named a document: come back to the one the last session was about
    // (the General page's "Reopen the last addon on start"). Only for a person
    // starting the editor -- a self-test or a screenshot run has said what it
    // wants by not asking for anything, and opening somebody's last addon
    // underneath it would change what it measures. (Measured: without the
    // AOUI_SHOT half of this guard, the Game Paks frame -- deliberately shot
    // with nothing open -- came back with the previous frame's addon loaded.)
    else if (std::getenv("AOUI_SELFTEST") == nullptr && std::getenv("AOUI_SHOT") == nullptr &&
             QSettings().value(QStringLiteral("files/reopenLastAddon"), true).toBool())
        static_cast<void>(window.reopenLastAddon());

    // AOUI_SELECT=<substr> selects the first matching tree node and raises the
    // Texture preview tab (for headless screenshots of the texture dock).
    if (const char* sel = std::getenv("AOUI_SELECT"))
        window.revealTexture(QString::fromUtf8(sel));

    // AOUI_PLAYSOUND=<file> loads a sound into the player and raises its tab.
    if (const QString snd = qEnvironmentVariable("AOUI_PLAYSOUND"); !snd.isEmpty())
        window.openSound(snd);

    // AOUI_VALIDATE=1 runs Validate Addon on the opened addon, log-only (no
    // dialogs) — for headless validator runs and crash triage.
    if (std::getenv("AOUI_VALIDATE") != nullptr)
        static_cast<void>(window.validateToLog()); // the hook's product is the log itself

    // AOUI_WALK=1 selects every tree node in turn (inspector/docks touch every
    // object) — a stress pass for crash triage.
    if (std::getenv("AOUI_WALK") != nullptr)
        window.walkTreeSelection();

    // AOUI_DOCKSTRESS=N: N tab-switch + float/re-dock cycles of the Editor dock
    // (the QRhiWidget reparent path) — a stress pass for crash triage.
    if (const int n = qEnvironmentVariableIntValue("AOUI_DOCKSTRESS"); n > 0)
        window.dockStress(n);

    // AOUI_ZOOMSTRESS=N: N wheel-like zoom steps (glyph textures re-rasterize
    // on every step) — a stress pass for crash triage.
    if (const int n = qEnvironmentVariableIntValue("AOUI_ZOOMSTRESS"); n > 0)
        window.zoomStress(n);

    // AOUI_EDITSTRESS=1: add/delete/undo/redo/save through the structural undo
    // stack — a headless smoke of graph commands and deferred writes.
    if (std::getenv("AOUI_EDITSTRESS") != nullptr && !window.editStress())
        return 1;

    // AOUI_EDITGUARD=1: the same stack, asked the opposite question -- that a
    // run's own graph records nothing at all.
    if (std::getenv("AOUI_EDITGUARD") != nullptr && !window.editDuringRunIsRefused())
        return 1;

    // AOUI_RUNCURSOR=client|system: the running addon's cursor is the canvas's
    // in Play only -- and is the client's own file, or the system's fallback.
    if (std::getenv("AOUI_RUNCURSOR") != nullptr && !window.runCursorIsWornInPlayOnly())
        return 1;

    // AOUI_GOTOPANEL=1: the Alt+digit panel keys cycle a panel shown → focused
    // → hidden, and none of the nine is bound twice.
    if (std::getenv("AOUI_GOTOPANEL") != nullptr && !window.goToPanelCycles())
        return 1;

    // AOUI_PERSPECTIVES=1: the four per-job layouts in the real window -- no
    // panel stranded by the switching, the debugger toolbar following the job,
    // and a hand-opened panel kept.
    if (std::getenv("AOUI_PERSPECTIVES") != nullptr && !window.perspectivesArrangeTheWindow())
        return 1;

    // AOUI_LAYOUT=1: the Tree has its own column and nothing closes it.
    if (std::getenv("AOUI_LAYOUT") != nullptr && !window.layoutKeepsTheTree())
        return 1;

    // AOUI_PINS=1: the values pinned to a script's lines -- placed beside the
    // text, dimmed when the run moves on, and taken away together.
    if (std::getenv("AOUI_PINS") != nullptr && !window.pinnedValuesRideTheEditor())
        return 1;

    // AOUI_AUTOSAVE=1: the draft of unsaved work, in the window that takes it.
    if (std::getenv("AOUI_AUTOSAVE") != nullptr && !window.draftSurvivesAnAbruptExit())
        return 1;

    // AOUI_SESSION=1: the per-addon session and the reopen the start-up rides on.
    if (std::getenv("AOUI_SESSION") != nullptr && !window.sessionComesBackWithTheAddon())
        return 1;

    // AOUI_WATCH=1: View ▸ Auto-reload follows its setting from start-up on.
    if (std::getenv("AOUI_WATCH") != nullptr && !window.autoReloadFollowsTheSetting())
        return 1;

    // AOUI_SAVEFAIL=1: a refused script write keeps the edit, on close and on a switch.
    if (std::getenv("AOUI_SAVEFAIL") != nullptr && !window.aFailedScriptSaveKeepsTheEdit())
        return 1;

    // AOUI_BOOKMARKS=1: a script's bookmarks belong to that script, not to its place in the list.
    if (std::getenv("AOUI_BOOKMARKS") != nullptr && !window.bookmarksStayWithTheirFile())
        return 1;

    // AOUI_GESTURE=1: a canvas drag cut short by a run start leaves no edit.
    if (std::getenv("AOUI_GESTURE") != nullptr && !window.aCutShortDragLeavesNoEdit())
        return 1;

    // AOUI_UNSAVED=1: the close question, itemized, with the script's diff in it.
    if (std::getenv("AOUI_UNSAVED") != nullptr && !window.unsavedIsItemized())
        return 1;

    // AOUI_ZOOM=<percent>: put the canvas at that zoom for a frame. Deferred by
    // a timer rather than applied here, because the fit that follows an open
    // happens in the FIRST painted frame -- setting the zoom before that would
    // either be overwritten by the fit or (worse) cancel it and leave the form
    // off the top-left corner with nothing in view.
    if (const int percent = qEnvironmentVariableIntValue("AOUI_ZOOM"); percent > 0) {
        constexpr std::chrono::milliseconds kAfterFirstFrame{1200};
        QTimer::singleShot(kAfterFirstFrame, &window, [&window, percent] {
            window.setCanvasZoom(static_cast<float>(percent) / 100.0f);
        });
    }

    // AOUI_DOCSTATS=1: the document-statistics window, for a documentation
    // frame. It is non-modal, so the screenshot timer still fires under it.
    if (qEnvironmentVariableIsSet("AOUI_DOCSTATS"))
        window.showDocumentStats();

    // AOUI_MULTISELECT=1: the inspector over a canvas multi-selection -- one
    // edit onto every selected widget, one undo step, and a negative control.
    if (std::getenv("AOUI_MULTISELECT") != nullptr && !window.multiSelectionEditsTogether())
        return 1;

    // AOUI_CORPUS=1: the Corpus dock over a real folder of published addons.
    if (std::getenv("AOUI_CORPUS") != nullptr && !window.corpusRunsFromTheWindow())
        return 1;

    // AOUI_MCP=1: the MCP endpoint through a real socket -- the token enforced,
    // a protocol agreed, tools offered, and a tool answering about this window.
    if (std::getenv("AOUI_MCP") != nullptr && !window.mcpAnswersOverTheSocket())
        return 1;

    // AOUI_PLUGINS_DEMO=<dir>: write the demo plugin, load it and LEAVE it
    // loaded -- the documentation frame. Separate from AOUI_PLUGINS because
    // that one is a self-test and ends by switching the plugin off again, which
    // is the one state a picture of the feature must not be in.
    if (const QString demoPlugins = qEnvironmentVariable("AOUI_PLUGINS_DEMO");
        !demoPlugins.isEmpty())
        window.loadDemoPlugin(demoPlugins);

    // AOUI_PLUGINS=1 (+ AOUI_PLUGINS_DIR): a folder on disk becomes a menu item
    // that runs Lua, and switching it off takes everything it added with it.
    if (std::getenv("AOUI_PLUGINS") != nullptr && !window.pluginsReachTheWindow())
        return 1;

    // AOUI_SOUNDS=1 (+ AOUI_DEMO): a sound file becomes a sound of the addon and
    // the press sound of its button, survives undo/redo and a save.
    if (std::getenv("AOUI_SOUNDS") != nullptr && !window.soundsGoFromFileToButton())
        return 1;

    // AOUI_MACROS=1 (+ AOUI_DEMO): a recording replays to the same graph, comes
    // back from its file unchanged, and prints as a plugin the scan accepts.
    if (std::getenv("AOUI_MACROS") != nullptr && !window.macrosReplayWhatTheyRecorded())
        return 1;

    // AOUI_INSERTPROTO=1: stamp the first embedded prototype under the Form of
    // the opened addon — reproduces the dangling-selection-on-reload crash.
    if (std::getenv("AOUI_INSERTPROTO") != nullptr && !window.insertPrototypeStress())
        return 1;

    // AOUI_EMULATE=N: run the open addon in the emulator for N nominal frames
    // and stop again — the headless smoke of the run transport (canvas handover,
    // the virtual clock, and giving the document its canvas back).
    // AOUI_EMULATE_HOLD=1 leaves the run open afterwards (paused, canvas still
    // showing it) -- what the documentation screenshots need.
    if (const int frames = qEnvironmentVariableIntValue("AOUI_EMULATE"); frames > 0) {
        const auto after = std::getenv("AOUI_EMULATE_HOLD") != nullptr
                               ? aoui::app::MainWindow::AfterFrames::KeepRunning
                               : aoui::app::MainWindow::AfterFrames::Stop;
        // Photographing a STOP needs the frames to run inside the event loop:
        // a breakpoint's stop spins a nested loop, and the shot timer below is
        // only armed after this point -- so run synchronously here (which is
        // what makes gui_emulate's frame count deterministic) unless this is a
        // debugger shot, and then defer by one tick so the camera exists while
        // the run is standing still.
        const bool photographingAStop = qEnvironmentVariableIsSet("AOUI_SHOT") &&
                                        qEnvironmentVariableIsSet("AOUI_EMUDEBUG");
        if (photographingAStop) {
            QTimer::singleShot(0, &window, [&window, frames, after] {
                if (!window.emulateFrames(frames, after)) {
                    std::fputs("AOUI_EMULATE: the run did not start or the clock disagreed\n",
                               stderr);
                    QCoreApplication::exit(1); // return 1 is not sayable from here
                }
            });
        } else if (!window.emulateFrames(frames, after)) {
            std::fputs("AOUI_EMULATE: the run did not start or the clock disagreed\n", stderr);
            return 1;
        }
    }

    // Headless offscreen render: AOUI_OFFSCREEN_SHOT=<png> renders the in-memory
    // scene to a PNG via a pure offscreen QRhi (no window/swapchain) and exits.
    if (const char* off = std::getenv("AOUI_OFFSCREEN_SHOT"); off != nullptr && inMemoryRoot) {
        using namespace aoui;
        const auto* w = dynamic_cast<model::Widget*>(inMemoryRoot);
        if (w == nullptr)
            if (const auto* a = dynamic_cast<model::UIAddon*>(inMemoryRoot))
                w = dynamic_cast<model::Widget*>(a->Form.target);
        if (w != nullptr) {
            const render::Layout lay = render::layoutWidget(*w, 1638.0f, 1024.0f); // ~1280x800
            if (render::OffscreenRenderer r; r.valid()) {
                r.setTextContext(
                    app::contextFromAddon(dynamic_cast<model::UIAddon*>(inMemoryRoot)));
                r.render(lay, QSize(1280, 800)).save(qEnvironmentVariable("AOUI_OFFSCREEN_SHOT"));
            }
        }
        QSettings().setValue(QStringLiteral("ui/cleanExit"), true);
        return 0; // pure offscreen path -- no event loop needed
    }

    // AOUI_HOVER=<widgetName> simulates hovering that widget once the first
    // layout has settled (needs a rendered frame's picks). Software GL at high
    // resolutions can take a while to produce that frame, so retry until the
    // pick resolves (bounded, ~3 s).
    if (const char* hov = std::getenv("AOUI_HOVER")) {
        const QString name = QString::fromUtf8(hov);
        static constexpr std::chrono::milliseconds kRetry{150};
        constexpr int kMaxTries = 20;
        const auto tryHover = [&window, name](this auto&& self, int triesLeft) -> void {
            QTimer::singleShot(kRetry, &window, [&window, name, triesLeft, self] {
                if (!window.hoverWidget(name) && triesLeft > 1)
                    self(triesLeft - 1);
            });
        };
        tryHover(kMaxTries);
    }

    // AOUI_RAISE=<dockObjectName> raises a dock tab (e.g. dock_scripts) before
    // the AOUI_SHOT grab — for documentation screenshots of non-default tabs.
    // Resolved through the dock manager: ADS reparents inactive tabs out of
    // the widget tree, so a plain findChild only sees the current ones.
    if (const char* raise = std::getenv("AOUI_RAISE")) {
        const QString dockName = QString::fromUtf8(raise);
        QTimer::singleShot(std::chrono::milliseconds{250}, &window, [&window, dockName] {
            const auto* manager = window.findChild<ads::CDockManager*>();
            auto* dock = manager != nullptr ? manager->findDockWidget(dockName) : nullptr;
            if (dock != nullptr) {
                dock->toggleView(true);
                dock->setAsCurrentTab();
            } else {
                std::fputs(qPrintable(QStringLiteral("AOUI_RAISE: no dock named '%1'\n").arg(dockName)),
                           stderr);
            }
        });
    }

    // AOUI_EMUEVENT=<text> types into the emulator dock's event field and opens
    // its completion list — the picture of what the field offers, and the
    // headless check that the list is wired to the documented names.
    if (const char* typed = std::getenv("AOUI_EMUEVENT")) {
        const QString text = QString::fromUtf8(typed);
        // Later than AOUI_RAISE's 250 ms: the field has to exist and its
        // completion list has to be parsed before either can be driven.
        QTimer::singleShot(std::chrono::milliseconds{600}, &window, [&window, text] {
            const auto* manager = window.findChild<ads::CDockManager*>();
            auto* dock = manager != nullptr
                             ? manager->findDockWidget(QStringLiteral("dock_emulator"))
                             : nullptr;
            if (dock == nullptr) {
                std::fputs("AOUI_EMUEVENT: no emulator dock\n", stderr);
                return;
            }
            dock->toggleView(true);
            dock->setAsCurrentTab();
            auto* field = dock->widget()->findChild<QLineEdit*>(QStringLiteral("emuEventName"));
            if (field == nullptr) {
                std::fputs("AOUI_EMUEVENT: no event field\n", stderr);
                return;
            }
            // ADS wraps a dock's widget in a scroll area; the event row sits
            // well down the panel, so scroll it into frame first.
            for (QWidget* up = field->parentWidget(); up != nullptr; up = up->parentWidget()) {
                if (auto* area = qobject_cast<QScrollArea*>(up)) {
                    area->ensureWidgetVisible(field);
                    break;
                }
            }
            field->setFocus();
            field->setText(text);
            if (QCompleter* const completer = field->completer(); completer != nullptr) {
                completer->setCompletionPrefix(text);
                completer->complete();
            }
        });
    }

    // AOUI_FLOAT=<dockObjectName> undocks a panel into its own window. The
    // headless check that a floating panel is closable: under Xvfb there is no
    // window manager at all, so whatever close button the picture shows is one
    // the application drew itself.
    if (const char* floatName = std::getenv("AOUI_FLOAT")) {
        const QString dockName = QString::fromUtf8(floatName);
        // Just after the layout settles, like the AOUI_RAISE hook above.
        QTimer::singleShot(std::chrono::milliseconds{300}, &window, [&window, dockName] {
            const auto* manager = window.findChild<ads::CDockManager*>();
            auto* dock = manager != nullptr ? manager->findDockWidget(dockName) : nullptr;
            if (dock != nullptr) {
                dock->toggleView(true);
                dock->setFloating();
                // A panel's sizeHint can be wider than the screen, which would
                // push the title bar's buttons out of the picture. Park it.
                constexpr QRect kFloatFrame{80, 80, 720, 360};
                if (QWidget* const frame = dock->window(); frame != nullptr)
                    frame->setGeometry(kFloatFrame);
            } else {
                std::fputs(qPrintable(QStringLiteral("AOUI_FLOAT: no dock named '%1'\n").arg(dockName)),
                           stderr);
            }
        });
    }

    // AOUI_PAKSEARCH=<needle> searches the Game Paks dock and selects the first
    // hit — documentation screenshots of a stock resource, and the headless
    // check that a pak texture really decodes.
    if (const char* needle = std::getenv("AOUI_PAKSEARCH")) {
        const QString text = QString::fromUtf8(needle);
        // 1500 ms, not 400: the dock lists the pak root the first time it
        // becomes visible, and under software GL at 4K that first pass can
        // land after a shorter timer -- re-listing the root over the match
        // this hook just revealed. The search has to be the last word.
        QTimer::singleShot(std::chrono::milliseconds{1500}, &window, [&window, text] { window.showPakEntry(text); });
    }

    // AOUI_SEARCH=<text> runs that query in the Search dock (screenshots, and
    // the headless check that the dock lists what the engine found). The addon
    // has to be loaded first, so it waits as the pak hook does.
    if (const char* needle = std::getenv("AOUI_SEARCH")) {
        const QString text = QString::fromUtf8(needle);
        QTimer::singleShot(std::chrono::milliseconds{600}, &window, [&window, text] { window.runSearchQuery(text); });
    }

    // AOUI_CORPUSRUN=<a,b,c> runs those addons in the Corpus dock (screenshots).
    // A picture of empty rows says nothing about what the dock is for, and a
    // headless shot can click neither a row nor a Run button.
    if (const char* names = std::getenv("AOUI_CORPUSRUN")) {
        const QStringList wanted =
            QString::fromUtf8(names).split(QLatin1Char(','), Qt::SkipEmptyParts);
        QTimer::singleShot(std::chrono::milliseconds{300}, &window, [&window, wanted] { window.runCorpusNamed(wanted); });
    }

    // AOUI_APIHELP=<symbol> shows that API card in the help dock (screenshots).
    if (const char* sym = std::getenv("AOUI_APIHELP")) {
        const QString name = QString::fromUtf8(sym);
        QTimer::singleShot(std::chrono::milliseconds{250}, &window, [&window, name] { window.showApiSymbol(name); });
    }

    // Screenshot hook: AOUI_SHOT=<png> grabs the window after layout settles.
    // AOUI_SHOT_DELAY_MS overrides the grace period (slow first frames under
    // software GL at high resolutions; hover retries).
    if (qEnvironmentVariableIsSet("AOUI_SHOT")) {
        const QString path = qEnvironmentVariable("AOUI_SHOT");
        const std::chrono::milliseconds delay{
            qEnvironmentVariableIsSet("AOUI_SHOT_DELAY_MS")
                ? std::max(1, qEnvironmentVariableIntValue("AOUI_SHOT_DELAY_MS"))
                : 400};
        // AOUI_SHOT_WINDOW=dialog photographs the separate top-level window a
        // hook has opened instead of the main one: window.grab() paints THIS
        // widget's tree, and a dialog is not in it. Explicit rather than
        // "grab whatever extra window is open", so no existing frame changes
        // meaning because something incidentally opened one.
        const bool shootDialog =
            qEnvironmentVariable("AOUI_SHOT_WINDOW") == QStringLiteral("dialog");
        QTimer::singleShot(delay, &app, [&window, path, shootDialog] {
            // grab() is non-const, and both sources hand out QWidget* already.
            QWidget* target = &window;
            if (shootDialog)
                for (QWidget* const top : QApplication::topLevelWidgets())
                    if (top != &window && top->isVisible() && top->isWindow())
                        target = top;
            target->grab().save(path);
            QApplication::quit();
        });
    } else if (std::getenv("AOUI_SELFTEST") != nullptr) {
        // Smoke-test hook: start the event loop and immediately quit so a
        // headless run exits cleanly (and flushes the startup log).
        QTimer::singleShot(0, &app, &QApplication::quit);
    }

    return std::nullopt;
}

} // namespace aoui::app
