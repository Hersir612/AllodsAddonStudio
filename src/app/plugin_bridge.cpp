// The commands and the hooks: what a plugin may do here, and what it may hear.
//
// Every handler goes through the window's own door -- addChildWidget, not the
// model; startEmulator, not EmulatorSession::start -- for the reason the MCP
// service states in its header: the shortcuts leave the window showing a
// document the run is not moving, and they skip the refusals the editor spent
// releases learning to make.

#include "app/plugin_bridge.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <vector>

#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include "app/AddonDocument.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/PluginService.h"
#include "app/document_lookup.h"
#include "app/mcp_json.h"
#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/debugger.h"
#include "emu/host_common.h"
#include "io/project.h"
#include "plugin/command_api.h"
#include "plugin/command_registry.h"
#include "plugin/hook_registry.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"

namespace aoui::app {

namespace {

using plugin::HookInvoker;

[[nodiscard]] QString textOf(const QVariantMap& args, const char* name) {
    return args.value(QString::fromLatin1(name)).toString();
}

[[nodiscard]] int numberOf(const QVariantMap& args, const char* name, int fallback) {
    const QVariant given = args.value(QString::fromLatin1(name));
    return given.isValid() ? given.toInt() : fallback;
}

// The refusal every widget lookup gives, worded once. The lookup itself is
// left at each call site rather than wrapped: a wrapper would have to hand back
// a pointer it never writes through, and the handlers that DO write through it
// are the reason it is not const.
[[nodiscard]] QString noWidgetNamed(const QString& name) {
    return QStringLiteral("no widget named \"%1\"").arg(name);
}

[[nodiscard]] QLatin1StringView stateName(EmulatorSession::State state) {
    switch (state) {
    case EmulatorSession::State::Stopped:
        return QLatin1StringView("stopped");
    case EmulatorSession::State::Running:
        return QLatin1StringView("running");
    case EmulatorSession::State::Paused:
        return QLatin1StringView("paused");
    case EmulatorSession::State::Broken:
        return QLatin1StringView("broken");
    }
    return QLatin1StringView("stopped");
}

} // namespace

void installPluginCommands(PluginService& service) {
    plugin::CommandRegistry& registry = service.commands();
    PluginService* const owner = &service;

    // --- reading the document -------------------------------------------------

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.info"),
        [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
            const AddonDocument& document = owner->document();
            QVariantMap out{{QStringLiteral("open"), document.isOpen()}};
            if (const model::Widget* const form = formOf(document); form != nullptr)
                out.insert(QStringLiteral("form"), QString::fromStdString(form->Name));
            if (document.isOpen() && document.project() != nullptr)
                out.insert(QStringLiteral("location"),
                           io::toQString(document.project()->location()));
            return QVariant{out};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.tree"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            const model::Widget* root = formOf(owner->document());
            if (const QString named = textOf(args, "root"); !named.isEmpty()) {
                root = widgetNamed(formOf(owner->document()), named);
                if (root == nullptr)
                    return std::unexpected(noWidgetNamed(named));
            }
            if (root == nullptr)
                return std::unexpected(QStringLiteral("no addon is open"));
            const int depth = numberOf(args, "depth", mcpjson::kDefaultTreeDepth);
            return QVariant{mcpjson::widgetJson(*root, depth).toVariantMap()};
        }));

    static_cast<void>(
        registry.addHandler(QStringLiteral("document.properties"),
                            [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
                                // propertiesJson walks the reflective inspector, which takes the
                                // object by non-const reference even to read it.
                                model::Widget* const widget =
                                    widgetNamed(formOf(owner->document()), textOf(args, "widget"));
                                if (widget == nullptr)
                                    return std::unexpected(noWidgetNamed(textOf(args, "widget")));
                                return QVariant{mcpjson::propertiesJson(*widget).toVariantList()};
                            }));

    // --- changing the document ------------------------------------------------

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.addWidget"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            model::Widget* const parent =
                widgetNamed(formOf(owner->document()), textOf(args, "parent"));
            if (parent == nullptr)
                return std::unexpected(noWidgetNamed(textOf(args, "parent")));
            const std::expected<QString, QString> added =
                owner->window().addChildWidget(*parent, textOf(args, "tag"), textOf(args, "name"));
            if (!added)
                return std::unexpected(added.error());
            return QVariant{*added};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.deleteWidget"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            model::Widget* const widget =
                widgetNamed(formOf(owner->document()), textOf(args, "widget"));
            if (widget == nullptr)
                return std::unexpected(noWidgetNamed(textOf(args, "widget")));
            const std::expected<void, QString> gone = owner->window().removeWidget(*widget);
            if (!gone)
                return std::unexpected(gone.error());
            return QVariant{true};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.renameWidget"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            model::Widget* const widget =
                widgetNamed(formOf(owner->document()), textOf(args, "widget"));
            if (widget == nullptr)
                return std::unexpected(noWidgetNamed(textOf(args, "widget")));
            const auto done = owner->window().renameWidgetTo(*widget, textOf(args, "name"));
            if (!done)
                return std::unexpected(done.error());
            return QVariant{QVariantMap{{QStringLiteral("scriptReplacements"), done->replacements},
                                        {QStringLiteral("scriptFiles"), done->files},
                                        {QStringLiteral("saveErrors"), done->saveErrors}}};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.setProperty"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            model::Widget* const widget =
                widgetNamed(formOf(owner->document()), textOf(args, "widget"));
            if (widget == nullptr)
                return std::unexpected(noWidgetNamed(textOf(args, "widget")));
            const std::expected<void, QString> set = owner->window().setWidgetProperty(
                *widget, textOf(args, "property"), args.value(QStringLiteral("value")).toString());
            if (!set)
                return std::unexpected(set.error());
            return QVariant{true};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("document.save"),
        [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
            const std::expected<int, QString> errors = owner->window().saveOpenAddon();
            if (!errors)
                return std::unexpected(errors.error());
            return QVariant{*errors};
        }));

    // --- the canvas -----------------------------------------------------------

    static_cast<void>(
        registry.addHandler(QStringLiteral("canvas.select"),
                            [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
                                const std::expected<void, QString> done =
                                    owner->window().selectWidgetNamed(textOf(args, "widget"));
                                if (!done)
                                    return std::unexpected(done.error());
                                return QVariant{true};
                            }));

    static_cast<void>(
        registry.addHandler(QStringLiteral("canvas.selectNone"),
                            [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
                                owner->window().clearWidgetSelection();
                                return QVariant{true};
                            }));

    static_cast<void>(
        registry.addHandler(QStringLiteral("canvas.selection"),
                            [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
                                return QVariant{owner->window().selectedWidgetNames()};
                            }));

    // --- the run --------------------------------------------------------------

    static_cast<void>(registry.addHandler(
        QStringLiteral("run.start"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            if (owner->session().active())
                return std::unexpected(QStringLiteral("a run is already in progress"));
            if (formOf(owner->document()) == nullptr)
                return std::unexpected(QStringLiteral("no addon is open"));
            if (const QString fixture = textOf(args, "fixture"); !fixture.isEmpty())
                owner->session().setFixturePath(fixture);
            // POSTED, for the reason the MCP service measured: with a breakpoint
            // in a script's top-level code startEmulator does not RETURN until
            // the stop is let go, and this call is inside a plugin's callback,
            // which is inside whatever raised it. The plugin learns how it went
            // from the emulator.stateChanged hook.
            QTimer::singleShot(0, owner, [owner] { owner->window().startEmulator(); });
            return QVariant{true};
        }));

    static_cast<void>(
        registry.addHandler(QStringLiteral("run.stop"),
                            [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
                                if (!owner->session().active())
                                    return std::unexpected(QStringLiteral("nothing is running"));
                                owner->window().stopEmulator();
                                return QVariant{true};
                            }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("run.stepFrame"),
        [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
            if (!owner->session().active() || owner->session().busy())
                return std::unexpected(QStringLiteral("the run cannot be stepped right now"));
            owner->session().stepFrame();
            return QVariant{true};
        }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("run.status"),
        [owner](const QVariantMap&) -> std::expected<QVariant, QString> {
            const EmulatorSession& session = owner->session();
            return QVariant{
                QVariantMap{{QStringLiteral("state"), QString(stateName(session.state()))},
                            {QStringLiteral("virtualMs"), static_cast<double>(session.nowMs())},
                            {QStringLiteral("insideLua"), session.busy()}}};
        }));

    static_cast<void>(
        registry.addHandler(QStringLiteral("run.eval"),
                            [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
                                if (!owner->session().active() || owner->session().busy())
                                    return std::unexpected(QStringLiteral("nothing is running"));
                                owner->session().evaluate(textOf(args, "lua"));
                                return QVariant{true};
                            }));

    static_cast<void>(registry.addHandler(
        QStringLiteral("run.log"),
        [owner](const QVariantMap& args) -> std::expected<QVariant, QString> {
            const emu::AddonRuntime* const runtime = owner->session().runtime();
            if (runtime == nullptr)
                return std::unexpected(QStringLiteral("nothing is running"));
            constexpr int kDefaultLogLines = 100;
            const auto& transcript = runtime->transcript();
            const auto limit =
                static_cast<std::size_t>(std::max(1, numberOf(args, "limit", kDefaultLogLines)));
            QVariantList lines;
            const std::size_t from = transcript.size() > limit ? transcript.size() - limit : 0;
            for (std::size_t at = from; at < transcript.size(); ++at)
                lines.append(transcript.at(at).text);
            return QVariant{lines};
        }));
}

void installPluginHooks(PluginService& service) {
    plugin::HookRegistry& hooks = service.hooks();
    const MainWindow* const window = &service.window();
    const EmulatorSession* const session = &service.session();

    hooks.add(QStringLiteral("editor.addonOpened"), [window](const HookInvoker& invoke,
                                                             QObject* guard) {
        QObject::connect(window, &MainWindow::addonOpened, guard, [invoke](const QString& path) {
            invoke([path](lua_State* state) {
                plugin::pushQString(state, path);
                return 1;
            });
        });
    });

    hooks.add(QStringLiteral("editor.addonSaved"), [window](const HookInvoker& invoke,
                                                            QObject* guard) {
        QObject::connect(window, &MainWindow::addonSaved, guard, [invoke](const QString& where) {
            invoke([where](lua_State* state) {
                plugin::pushQString(state, where);
                return 1;
            });
        });
    });

    hooks.add(QStringLiteral("canvas.selectionChanged"),
              [window](const HookInvoker& invoke, QObject* guard) {
                  QObject::connect(window, &MainWindow::widgetSelectionChanged, guard,
                                   [invoke](const QStringList& names) {
                                       invoke([names](lua_State* state) {
                                           plugin::pushVariant(state, QVariant{names});
                                           return 1;
                                       });
                                   });
              });

    hooks.add(QStringLiteral("emulator.stateChanged"),
              [session](const HookInvoker& invoke, QObject* guard) {
                  QObject::connect(session, &EmulatorSession::stateChanged, guard,
                                   [invoke](EmulatorSession::State state) {
                                       invoke([state](lua_State* lua) {
                                           plugin::pushQString(lua, QString(stateName(state)));
                                           return 1;
                                       });
                                   });
              });

    hooks.add(QStringLiteral("emulator.logged"),
              [session](const HookInvoker& invoke, QObject* guard) {
                  // A log can arrive from an addon Lua frame. Queue the hook so
                  // a plugin's stop command cannot destroy that frame on this stack.
                  QObject::connect(
                      session, &EmulatorSession::logged, guard,
                      [session = QPointer<const EmulatorSession>(session), guard, invoke](
                          const emu::LogLine& line) {
                          const auto generation = session->runGeneration();
                          const auto deliver = [session, generation, invoke, line] {
                              if (!session || session->runGeneration() != generation)
                                  return;
                              const QVariantMap one{
                                  {QStringLiteral("text"), line.text},
                                  {QStringLiteral("subject"), line.subject},
                                  {QStringLiteral("level"),
                                   QString(mcpjson::levelName(line.level))}};
                              invoke([one](lua_State* lua) {
                                  plugin::pushVariant(lua, QVariant{one});
                                  return 1;
                              });
                          };
                          // The guard owns this delivery; unloading the plugin drops it.
                          static_cast<void>(
                              QMetaObject::invokeMethod(guard, deliver, Qt::QueuedConnection));
                      });
              });

    hooks.add(QStringLiteral("emulator.eventFired"),
              [session](const HookInvoker& invoke, QObject* guard) {
                  QObject::connect(session, &EmulatorSession::eventsFired, guard,
                                   [invoke](const QStringList& names) {
                                       // One call per event, not one call with a
                                       // list: a plugin asked to be told when an
                                       // event fired, and handing it a batch
                                       // would make every plugin write the same
                                       // loop.
                                       for (const QString& name : names)
                                           invoke([name](lua_State* lua) {
                                               plugin::pushQString(lua, name);
                                               return 1;
                                           });
                                   });
              });

    hooks.add(QStringLiteral("debugger.breakpointHit"), [session](const HookInvoker& invoke,
                                                                  QObject* guard) {
        QObject::connect(session, &EmulatorSession::stoppedAt, guard,
                         [invoke](const emu::StopEvent& stop) {
                             const QVariantMap one = mcpjson::stopJson(stop).toVariantMap();
                             invoke([one](lua_State* lua) {
                                 plugin::pushVariant(lua, QVariant{one});
                                 return 1;
                             });
                         });
    });

    hooks.add(QStringLiteral("debugger.resumed"),
              [session](const HookInvoker& invoke, QObject* guard) {
                  QObject::connect(session, &EmulatorSession::resumedRun, guard,
                                   [invoke] { invoke(nullptr); });
              });
}

} // namespace aoui::app
