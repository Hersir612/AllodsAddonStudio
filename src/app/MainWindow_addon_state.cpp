// MainWindow, the part that remembers an addon between sessions: what
// QSettings keeps under the addon's own key (app/addon_settings_key.h) --
// canvas guides, the tree's hidden types, the open script and its caret, and
// what the emulator dock was set to.

#include <optional>
#include <utility>
#include <vector>

#include <QSettings>

#include "app/AddonDocument.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/RenderView.h"
#include "app/ScriptEditor.h"
#include "app/addon_settings_key.h"
#include "base/fs_util.h"
#include "emu/lua_mode.h"
#include "emu/screen_geometry.h"
#include "emu/spell_input.h"

namespace aoui::app {

void MainWindow::loadGuides() {
    const QString key = guidesSettingsKey(m_doc->project());
    if (key.isEmpty()) {
        m_render->setGuides({}, {});
        return;
    }
    const QSettings settings;
    std::vector<float> vertical;
    std::vector<float> horizontal;
    for (const QVariant& v : settings.value(key + QStringLiteral("/v")).toList())
        vertical.push_back(v.toFloat());
    for (const QVariant& v : settings.value(key + QStringLiteral("/h")).toList())
        horizontal.push_back(v.toFloat());
    // Headless/screenshot hook: AOUI_GUIDES="x1,x2;y1,y2" seeds extra guides
    // (vertical Xs before the ';', horizontal Ys after).
    if (const QByteArray env = qgetenv("AOUI_GUIDES"); !env.isEmpty()) {
        const QList<QByteArray> parts = env.split(';');
        for (const QByteArray& v : parts.value(0).split(','))
            if (!v.trimmed().isEmpty())
                vertical.push_back(v.trimmed().toFloat());
        for (const QByteArray& h : parts.value(1).split(','))
            if (!h.trimmed().isEmpty())
                horizontal.push_back(h.trimmed().toFloat());
    }
    m_render->setGuides(std::move(vertical), std::move(horizontal));
}

void MainWindow::saveGuides() {
    // A screenshot run seeded extra guides via AOUI_GUIDES — never persist
    // those into the user's stored per-addon set.
    if (qEnvironmentVariableIsSet("AOUI_GUIDES"))
        return;
    const QString key = guidesSettingsKey(m_doc->project());
    if (key.isEmpty())
        return;
    QSettings settings;
    QVariantList vertical;
    QVariantList horizontal;
    for (const float g : m_render->verticalGuides())
        vertical.push_back(static_cast<double>(g));
    for (const float g : m_render->horizontalGuides())
        horizontal.push_back(static_cast<double>(g));
    settings.setValue(key + QStringLiteral("/v"), vertical);
    settings.setValue(key + QStringLiteral("/h"), horizontal);
}

void MainWindow::saveTreeTypeFilter() {
    const QString key = addonSettingsKey(m_doc->project(), QLatin1StringView("treeHiddenTypes"));
    if (key.isEmpty())
        return;
    QSettings settings;
    // An empty filter is the default: store nothing rather than an empty list,
    // so a config file only carries choices somebody actually made.
    if (const QStringList hidden = m_treePanel->hiddenTypes(); hidden.isEmpty())
        settings.remove(key);
    else
        settings.setValue(key, hidden);
}

// --- the session of one addon -----------------------------------------------
//
// Guides, tree flags, breakpoints, watches and profile notes already come back
// with an addon. What did not was the plainest part of all: which script was
// open and where the caret stood. Coming back to an addon should mean coming
// back to the work.

void MainWindow::saveSession() {
    const QString key = addonSettingsKey(m_doc->project(), QLatin1StringView("session"));
    if (key.isEmpty() || m_scriptEditor == nullptr)
        return;
    const QString script = m_scriptEditor->currentFilePath();
    QSettings settings;
    if (script.isEmpty()) {
        settings.remove(key);
        return;
    }
    settings.setValue(key + QStringLiteral("/script"), script);
    settings.setValue(key + QStringLiteral("/line"), m_scriptEditor->currentLine());
}

void MainWindow::loadSession() {
    const QString key = addonSettingsKey(m_doc->project(), QLatin1StringView("session"));
    if (key.isEmpty() || m_scriptEditor == nullptr)
        return;
    const QSettings settings;
    const QString script = settings.value(key + QStringLiteral("/script")).toString();
    if (script.isEmpty())
        return;
    // A script that is gone (or no longer belongs to this addon) is not an
    // error: the dock simply stays on whatever it opened by itself.
    static_cast<void>(m_scriptEditor->openFile(
        io::toPath(script), settings.value(key + QStringLiteral("/line")).toInt()));
}

// The emulator dock, restored.
//
// Two scopes, because the state has two kinds. The knobs are about how somebody
// likes to run things -- speed, whether a run is measured or watched, whether
// the canvas clips and hides the way the game does -- and those follow the
// person, not the addon. Watches and the chosen fight are about THIS addon's
// code and THIS addon's fight, and follow it, keyed exactly as the guides, the
// tree flags and the breakpoints already are.
void MainWindow::loadEmulatorState() {
    if (m_emuSession == nullptr || m_emuPanel == nullptr)
        return;
    const QSettings settings;
    const auto flag = [&settings](QLatin1StringView key, bool fallback) {
        return settings.value(QString::fromLatin1(key.data(), key.size()), fallback).toBool();
    };
    m_emuSession->setSpeed(
        settings.value(QStringLiteral("emu/speed"), m_emuSession->speed()).toDouble());
    m_emuSession->setProfiling(flag(QLatin1StringView("emu/profile"), false)
                                   ? EmulatorSession::Profiling::On
                                   : EmulatorSession::Profiling::Off);
    m_emuSession->setDebugging(flag(QLatin1StringView("emu/debug"), false)
                                   ? EmulatorSession::Debugging::On
                                   : EmulatorSession::Debugging::Off);
    m_emuSession->setClipFidelity(flag(QLatin1StringView("emu/clipLikeGame"), true)
                                      ? EmulatorSession::ClipFidelity::AsTheGameDoes
                                      : EmulatorSession::ClipFidelity::AsDeclared);
    m_emuSession->setVisibilityFidelity(flag(QLatin1StringView("emu/showHidden"), false)
                                            ? EmulatorSession::VisibilityFidelity::ShowEverything
                                            : EmulatorSession::VisibilityFidelity::AsTheGameDoes);
    // "WxH", or absent for Auto. A value that does not read as a window --
    // hand-edited, or from a build that wrote something else -- is Auto too.
    m_emuSession->setMonitorSize(monitorPixels());
    const QStringList window =
        settings.value(QStringLiteral("emu/startWindow")).toString().split(QLatin1Char('x'));
    const QSize stored =
        window.size() == 2 ? QSize(window.front().toInt(), window.back().toInt()) : QSize();
    m_emuSession->setStartWindow(
        emu::ScreenGeometry::isWindowSize(static_cast<float>(stored.width()),
                                          static_cast<float>(stored.height()))
            ? std::optional(stored)
            : std::nullopt);

    const auto encodingKey =
        addonSettingsKey(m_doc->project(), QLatin1StringView("emuLuaEncoding"));
    m_emuSession->setLuaEncoding(
        encodingKey.isEmpty() ? std::nullopt
                              : emu::explicitEncoding(settings.value(encodingKey).toString()));
    m_emuSession->setSpellInputPolicy(
        emu::spellPolicyFromName(settings.value(QStringLiteral("emu/spellInputPolicy")).toString())
            .value_or(emu::SpellInputPolicy::Compatible));
    const QString watchKey = addonSettingsKey(m_doc->project(), QLatin1StringView("emuWatches"));
    m_emuPanel->setWatches(watchKey.isEmpty() ? QStringList()
                                              : settings.value(watchKey).toStringList());
    const QString noteKey =
        addonSettingsKey(m_doc->project(), QLatin1StringView("emuProfileNotes"));
    m_emuPanel->setProfileNotes(noteKey.isEmpty() ? QStringList()
                                                  : settings.value(noteKey).toStringList());
    const QString fightKey = addonSettingsKey(m_doc->project(), QLatin1StringView("emuFight"));
    if (!fightKey.isEmpty())
        m_emuPanel->setScenarioPath(settings.value(fightKey).toString());
    const QString worldKey = addonSettingsKey(m_doc->project(), QLatin1StringView("emuWorld"));
    if (!worldKey.isEmpty())
        m_emuPanel->setFixturePath(settings.value(worldKey).toString());
    const QString peerKey = addonSettingsKey(m_doc->project(), QLatin1StringView("emuTogether"));
    m_emuPanel->setPeers(peerKey.isEmpty() ? QStringList()
                                           : settings.value(peerKey).toStringList());
    // The knobs went onto the SESSION above; the dock shows the session, so it
    // has to be told to look again -- otherwise the boxes would say one thing
    // and the next run would do another.
    m_emuPanel->refreshSettings();
}

void MainWindow::saveEmulatorState() {
    if (m_emuSession == nullptr || m_emuPanel == nullptr)
        return;
    // The same reason saveBreakpoints refuses under AOUI_EMUDEBUG: a screenshot
    // run arms the profile and the debugger itself, and those are the camera's
    // choices, not a person's.
    if (qEnvironmentVariableIsSet("AOUI_EMUPROFILE") || qEnvironmentVariableIsSet("AOUI_EMUDEBUG"))
        return;
    QSettings settings;
    settings.setValue(QStringLiteral("emu/speed"), m_emuSession->speed());
    settings.setValue(QStringLiteral("emu/profile"),
                      m_emuSession->profiling() == EmulatorSession::Profiling::On);
    settings.setValue(QStringLiteral("emu/debug"),
                      m_emuSession->debugging() == EmulatorSession::Debugging::On);
    settings.setValue(QStringLiteral("emu/clipLikeGame"),
                      m_emuSession->clipFidelity() == EmulatorSession::ClipFidelity::AsTheGameDoes);
    settings.setValue(
        QStringLiteral("emu/showHidden"),
        m_emuSession->visibilityFidelity() == EmulatorSession::VisibilityFidelity::ShowEverything);
    if (const std::optional<QSize>& window = m_emuSession->startWindow(); window.has_value())
        settings.setValue(QStringLiteral("emu/startWindow"),
                          QStringLiteral("%1x%2").arg(window->width()).arg(window->height()));
    else
        settings.remove(QStringLiteral("emu/startWindow")); // Auto

    // Written only when there is something to write: an empty value stored as
    // one is `@Invalid()` in the file, which reads back the same as absent and
    // says nothing to whoever opens the config. "Nothing to write" is the value
    // being empty, so the caller does not have to say it twice.
    const auto keep = [&settings](const QString& key, const QVariant& value) {
        if (key.isEmpty())
            return;
        if (value.isNull() || value.toStringList().isEmpty())
            settings.remove(key);
        else
            settings.setValue(key, value);
    };
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuLuaEncoding")),
         m_emuSession->luaEncoding() ? emu::encodingName(m_emuSession->luaEncoding()) : QString());
    settings.setValue(QStringLiteral("emu/spellInputPolicy"),
                      emu::spellPolicyName(m_emuSession->spellInputPolicy()));
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuWatches")),
         m_emuPanel->watches());
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuProfileNotes")),
         m_emuPanel->profileNotes());
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuFight")),
         m_emuPanel->scenarioPath());
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuWorld")),
         m_emuPanel->fixturePath());
    keep(addonSettingsKey(m_doc->project(), QLatin1StringView("emuTogether")),
         m_emuPanel->peers());
}

} // namespace aoui::app
