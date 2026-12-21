// MainWindow, the Tools menu's moving parts: what the Lua extensions added
// (Plugins), recorded macros, and the user's external commands -- the three
// submenus are rebuilt from their sources -- and the two ways a plugin talks
// to the person at the window.

#include "app/MainWindow.h"

#include <expected>
#include <functional>
#include <vector>

#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>

#include "app/InfoBar.h"
#include "app/PluginService.h"
#include "app/SettingsDialog.h"
#include "plugin/macro.h"

namespace aoui::app {

void MainWindow::rebuildPluginMenu() {
    if (m_pluginMenu == nullptr)
        return;
    m_pluginMenu->clear();
    const std::vector<PluginAction>& actions =
        m_plugins == nullptr ? std::vector<PluginAction>{} : m_plugins->actions();
    for (const PluginAction& one : actions) {
        QAction* const item = m_pluginMenu->addAction(one.title);
        item->setCheckable(one.checkable);
        item->setChecked(one.checked);
        if (!one.shortcut.isEmpty())
            item->setShortcut(QKeySequence(one.shortcut));
        const QString plugin = one.pluginId;
        const QString id = one.id;
        connect(item, &QAction::triggered, this,
                [this, plugin, id] { m_plugins->triggerAction(plugin, id); });
    }
    // The three things that are about plugins rather than from them. Always
    // enabled, and after a separator: a folder with nothing in it is the usual
    // state, and "New Plugin…" is how it stops being that.
    m_pluginMenu->setEnabled(true);
    if (!actions.empty())
        m_pluginMenu->addSeparator();
    m_pluginMenu->addAction(tr("&New Plugin…"), this, [this] {
        bool typed = false;
        const QString id = QInputDialog::getText(
            this, tr("New plugin"),
            tr("Plugin id (its folder name; lowercase letters, digits, '_' and '-'):"),
            QLineEdit::Normal, QStringLiteral("my-plugin"), &typed);
        if (!typed || id.isEmpty())
            return;
        const std::expected<QString, QString> made = m_plugins->createPlugin(id);
        if (!made) {
            log(tr("Plugins: %1").arg(made.error()), LogLevel::Error, LogCategory::Plugins);
            return;
        }
        log(tr("New plugin in %1 — open its .lua and the language server already knows the "
               "API.")
                .arg(*made),
            LogLevel::Info, LogCategory::Plugins);
        m_plugins->reload();
        openAddonFile(QDir(*made).absoluteFilePath(id + QStringLiteral(".lua")), 1);
    });
    m_pluginMenu->addAction(tr("&Open the Plugins Folder"), this, [this] {
        const QString where = m_plugins->root();
        QDir().mkpath(where);
        QDesktopServices::openUrl(QUrl::fromLocalFile(where));
    });
    m_pluginMenu->addAction(tr("&Reload Plugins"), this, [this] { m_plugins->reload(); });

    // The shortcut overrides walk the menu bar by title, so a plugin's item is
    // rebindable like any other -- but only once it is ON the bar, which is
    // why this runs again after every reload rather than once at start-up.
    applyShortcutOverrides(menuBar());
}

void MainWindow::rebuildMacroMenu() {
    if (m_macroMenu == nullptr || m_plugins == nullptr)
        return;
    m_macroMenu->clear();
    const bool recording = m_plugins->recording();
    const bool haveOne = !m_plugins->lastMacro().events.empty();

    if (recording) {
        m_macroMenu->addAction(tr("&Stop Recording"), this, [this] {
            const plugin::Macro macro = m_plugins->stopRecording();
            log(tr("Macro: %n step(s) recorded.", nullptr, static_cast<int>(macro.events.size())),
                LogLevel::Info, LogCategory::Plugins);
            rebuildMacroMenu();
        });
    } else {
        m_macroMenu->addAction(tr("&Record a Macro"), this, [this] {
            m_plugins->startRecording(tr("Macro"));
            log(tr("Macro: recording — every edit, selection and run command is written down."),
                LogLevel::Info, LogCategory::Plugins);
            rebuildMacroMenu();
        });
    }

    QAction* const play = m_macroMenu->addAction(tr("&Play the Last Macro"), this, [this] {
        if (const std::expected<void, QString> done = m_plugins->play(m_plugins->lastMacro());
            !done)
            log(tr("Macro: %1").arg(done.error()), LogLevel::Error, LogCategory::Plugins);
        else
            log(tr("Macro: %n step(s) replayed.", nullptr,
                   static_cast<int>(m_plugins->lastMacro().events.size())),
                LogLevel::Info, LogCategory::Plugins);
    });
    play->setEnabled(haveOne && !recording);

    QAction* const save = m_macroMenu->addAction(tr("&Save the Last Macro…"), this, [this] {
        const QString where = QFileDialog::getSaveFileName(
            this, tr("Save the macro"),
            QDir(PluginService::macroDir()).absoluteFilePath(QStringLiteral("macro.json")),
            tr("Macros (*.json)"));
        if (where.isEmpty())
            return;
        if (const std::expected<void, QString> done =
                m_plugins->writeMacro(m_plugins->lastMacro(), where);
            !done)
            log(tr("Macro: %1").arg(done.error()), LogLevel::Error, LogCategory::Plugins);
        else
            log(tr("Macro saved to %1").arg(where), LogLevel::Info, LogCategory::Plugins);
    });
    save->setEnabled(haveOne && !recording);

    m_macroMenu->addAction(tr("&Open a Macro…"), this, [this] {
        const QString where = QFileDialog::getOpenFileName(
            this, tr("Open a macro"), PluginService::macroDir(), tr("Macros (*.json)"));
        if (where.isEmpty())
            return;
        const std::expected<plugin::Macro, QString> macro = m_plugins->readMacro(where);
        if (!macro) {
            log(tr("Macro: %1").arg(macro.error()), LogLevel::Error, LogCategory::Plugins);
            return;
        }
        if (const std::expected<void, QString> done = m_plugins->play(*macro); !done)
            log(tr("Macro: %1").arg(done.error()), LogLevel::Error, LogCategory::Plugins);
        else
            log(tr("Macro: %n step(s) replayed.", nullptr, static_cast<int>(macro->events.size())),
                LogLevel::Info, LogCategory::Plugins);
    });

    // The point of the whole design: what was recorded is expressible as a
    // plugin, because a command's id is its Lua path and nothing translates
    // between the two.
    QAction* const asPlugin =
        m_macroMenu->addAction(tr("&Export the Last Macro as a Plugin…"), this, [this] {
            bool typed = false;
            const QString id = QInputDialog::getText(
                this, tr("Export as a plugin"),
                tr("Plugin id (its folder name; lowercase letters, digits, '_' and '-'):"),
                QLineEdit::Normal, QStringLiteral("my-macro"), &typed);
            if (!typed || id.isEmpty())
                return;
            const std::expected<QString, QString> made =
                m_plugins->exportAsPlugin(m_plugins->lastMacro(), id);
            if (!made) {
                log(tr("Macro: %1").arg(made.error()), LogLevel::Error, LogCategory::Plugins);
                return;
            }
            log(tr("Macro written as a plugin in %1 — it loads on the next reload.").arg(*made),
                LogLevel::Info, LogCategory::Plugins);
            m_plugins->reload();
        });
    asPlugin->setEnabled(haveOne && !recording);
}

void MainWindow::rebuildExternalToolsMenu() {
    m_externalMenu->clear();
    const std::vector<ExternalTool> tools = loadExternalTools();
    m_externalMenu->setEnabled(!tools.empty());
    for (const ExternalTool& tool : tools) {
        m_externalMenu->addAction(tool.name.isEmpty() ? tr("(unnamed)") : tool.name, this,
                                  [this, tool] {
            const auto expand = [this](const QString& s) { return m_macros.expand(s); };
            auto* process = new QProcess(this);
            const QString workDir = expand(tool.workingDir);
            if (!workDir.isEmpty())
                process->setWorkingDirectory(workDir);
            process->setProcessChannelMode(QProcess::MergedChannels);
            const QString name = tool.name;
            connect(process, &QProcess::finished, this,
                    [this, process, name](int code, QProcess::ExitStatus status) {
                        const QString out =
                            QString::fromLocal8Bit(process->readAll()).trimmed();
                        if (!out.isEmpty())
                            log(out, LogLevel::Info, LogCategory::Tools);
                        // A crash has no exit code to report: the number is
                        // whatever was left, and "finished with code 0" after a
                        // crash would be a lie.
                        if (status == QProcess::CrashExit)
                            log(tr("%1 crashed.").arg(name), LogLevel::Error, LogCategory::Tools);
                        else
                            log(tr("%1 finished with code %2.").arg(name).arg(code),
                                code == 0 ? LogLevel::Info : LogLevel::Warning, LogCategory::Tools);
                        process->deleteLater();
                    });
            // Only a start that failed ends here: every other error (a crash, a
            // broken pipe) is followed by `finished`, which reports it and lets
            // the process go.
            connect(process, &QProcess::errorOccurred, this,
                    [this, process, name](QProcess::ProcessError error) {
                        if (error != QProcess::FailedToStart)
                            return;
                        log(tr("%1 failed to start: %2").arg(name, process->errorString()),
                            LogLevel::Error, LogCategory::Tools);
                        process->deleteLater();
                    });
            log(tr("Running %1…").arg(name), LogLevel::Info, LogCategory::Tools);
            process->start(expand(tool.program),
                           QProcess::splitCommand(expand(tool.arguments)));
        });
    }
}

void MainWindow::askPluginPermission(const QString& id, const QString& text,
                                     const std::function<void(bool allow)>& decided) {
    // Not suppressible: "don't show again" on a permission question would leave
    // the plugin refused forever with nothing on screen saying why. Denying is
    // a real answer and it is one of the buttons.
    if (m_infoBar->isActive(id))
        return; // already asked; a second event must not stack a second strip
    std::vector<InfoBar::Button> buttons;
    buttons.push_back({.text = tr("Allow"), .onClick = [decided] { decided(true); }});
    buttons.push_back({.text = tr("Deny"), .onClick = [decided] { decided(false); }});
    m_infoBar->show(id, text, buttons);
}

void MainWindow::tellFromPlugin(const QString& id, const QString& text) {
    if (!m_infoBar->canShow(id))
        return;
    std::vector<InfoBar::Button> buttons;
    buttons.push_back({.text = tr("Dismiss"), .onClick = [this, id] { m_infoBar->dismiss(id); }});
    // Suppressible: a plugin that says the same thing every session is exactly
    // what "don't show again" is for, and this one is not a question.
    m_infoBar->show(id, text, buttons, InfoBar::Suppressible::Yes);
}

} // namespace aoui::app
