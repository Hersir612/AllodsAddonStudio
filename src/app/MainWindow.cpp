#include "app/MainWindow.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <DockManager.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDomDocument>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFont>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUrl>
#include <QWidget>

#include "app/AddonDocument.h"
#include "app/AddonFileWatch.h"
#include "app/ApiHelpPanel.h"
#include "app/BreakpointDialog.h"
#include "app/CorpusPanel.h"
#include "app/Dialogs.h"
#include "app/DiffView.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/InfoBar.h"
#include "app/InlineTextOverlay.h"
#include "app/IssuesPanel.h"
#include "app/LocaleMatrix.h"
#include "app/LspClient.h" // findServer(), for the About box
#include "app/McpService.h"
#include "app/ObjectTreePanel.h"
#include "app/OutputLog.h"
#include "app/OutputPane.h"
#include "app/PakBrowserPanel.h"
#include "app/PlacementToolbar.h"
#include "app/PluginService.h"
#include "app/ProgressToast.h"
#include "app/PropertyModel.h"
#include "app/RecentFiles.h"
#include "app/RenderView.h"
#include "app/ScriptEditor.h"
#include "app/SettingsDialog.h"
#include "app/SoundPlayer.h"
#include "app/StartPage.h"
#include "app/StatesStrip.h"
#include "app/TextFileEditor.h"
#include "app/TexturePreview.h"
#include "app/TreeIcons.h"
#include "app/UsagesView.h"
#include "app/addon_context.h"
#include "app/addon_settings_key.h"
#include "app/autosave.h"
#include "app/dependencies.h"
#include "app/doc_stats.h"
#include "app/dock_util.h"
#include "app/fading_indicator.h"
#include "app/game_root.h"
#include "app/issue.h"
#include "app/mainwindow_detail.h"
#include "app/manifest.h"
#include "app/pending_project.h"
#include "app/perspectives.h"
#include "app/standard_keys.h"
#include "app/tasks.h"
#include "app/text_inline.h"
#include "base/contracts.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "emu/addon_runtime.h"
#include "io/archive_extract.h"
#include "io/lua_text.h"
#include "io/pak.h"
#include "io/project.h"
#include "io/save_result.h"
#include "io/text_diff.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "plugin/macro.h"
#include "render/layout.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

QString typeName(const model::XdbObject& obj) {
    const auto sv = obj.xdbType();
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

// A categorized error line for the Output log (mirrors the C# Logger.LogError).
QString diagText(const io::Project::Diagnostic& d) {
    using K = io::Project::Diagnostic::Kind;
    const QString detail = QString::fromStdString(d.detail);
    switch (d.kind) {
        case K::MissingFile: return MainWindow::tr("[ ERROR ] missing file: %1").arg(detail);
        case K::ParseError: return MainWindow::tr("[ ERROR ] parse error: %1").arg(detail);
        case K::UnknownType: return MainWindow::tr("[ ERROR ] unknown type: %1").arg(detail);
        case K::TypeMismatch: return MainWindow::tr("[ ERROR ] type mismatch: %1").arg(detail);
        case K::SaveError: return MainWindow::tr("[ ERROR ] write failed: %1").arg(detail);
        // Not the addon's fault: the reference is to the game's own resources.
        case K::IngameUnresolved:
            return MainWindow::tr("[ WARNING ] game resource not resolved: %1").arg(detail);
        // Read anyway, through xml_repair.h -- but the file deserves a hand.
        case K::RepairedMarkup:
            return MainWindow::tr("[ WARNING ] mismatched closing tag repaired: %1").arg(detail);
        // The field took its default, and a save would write that default.
        case K::BadValue: return MainWindow::tr("[ WARNING ] value not understood: %1").arg(detail);
    }
    return MainWindow::tr("[ ERROR ] %1").arg(detail);
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      m_doc(new AddonDocument(this)) { // owns the graph; built before the docks use it
    setWindowTitle(tr("Allods Addon Studio — Qt6 / C++26[*]"));
    sizeStartWindow();
    registerMacroVariables();

    buildMenu();
    buildDocks();
    if (qEnvironmentVariableIsSet("AOUI_ASYNC_TEST") ||
        (!qEnvironmentVariableIsSet("AOUI_SELFTEST") && !qEnvironmentVariableIsSet("AOUI_SHOT"))) {
        Tasks::install(this, m_progress);
        connect(m_progress, &ProgressToast::operationFailed, this,
                [this](const QString& message) { log(message, LogLevel::Error); });
        for (auto* panel : std::initializer_list<QWidget*>{
                 m_treePanel, m_inspector, m_render, m_issuesPanel, m_apiHelp, m_pakBrowser,
                 m_texturePreview, m_usagesView, m_diffView})
            if (panel)
                panel->setProperty("aouiNavigation", true);
    }
    buildMenusAndToolbar();
    buildLocator();
    applyShortcutOverrides(menuBar()); // the Options page's persisted rebinds

    startFileWatchAndAutosave();
    startMcpService();
    startPluginService();
    buildStatusBar();
    captureFactoryLayout();
    restoreStoredLayout();
    sayReady();
}

void MainWindow::sizeStartWindow() {
    // Window size; AOUI_WINSIZE=WxH overrides (e.g. for high-resolution captures).
    // Keep room for the window manager even at high DPI. A lower bound
    // larger than the available work area used to hide the status bar.
    constexpr QSize kPreferredStart(1600, 900);
    QSize win = kPreferredStart;
    if (const QScreen* const monitor = screen(); monitor != nullptr)
        win = win.boundedTo(monitor->availableGeometry().size() * 0.9);
    if (const QByteArray ws = qgetenv("AOUI_WINSIZE"); ws.contains('x')) {
        const qsizetype sep = ws.indexOf('x');
        const int w = ws.left(sep).toInt();
        const int h = ws.mid(sep + 1).toInt();
        if (w > 0 && h > 0)
            win = QSize(w, h);
    }
    resize(win);
}

void MainWindow::registerMacroVariables() {
    // The %{...} vocabulary for external tools (Options lists it too).
    m_macros.registerVariable(QStringLiteral("addonDir"), tr("The open addon's folder"),
                              [this] {
                                  return m_doc->isOpen()
                                             ? io::toQString(m_doc->project()->location())
                                             : QString();
                              });
    m_macros.registerVariable(QStringLiteral("addonDesc"),
                              tr("The open addon's AddonDesc file"), [this] {
                                  return m_doc->isOpen()
                                             ? io::toQString(m_doc->root()->fullPath())
                                             : QString();
                              });
    m_macros.registerVariable(QStringLiteral("addonName"), tr("The open addon's name"),
                              [this] {
                                  const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root());
                                  return addon != nullptr
                                             ? QString::fromStdString(addon->Name)
                                             : QString();
                              });
    m_macros.registerVariable(
        QStringLiteral("selectedFile"), tr("The selected object's file"), [this] {
            const model::XdbObject* obj = m_treePanel->currentObject();
            return obj != nullptr && !obj->isIngame ? io::toQString(obj->fullPath())
                                                    : QString();
        });
    m_macros.registerVariable(QStringLiteral("script"),
                              tr("The script open in the Scripts dock"),
                              [this] { return m_scriptEditor->currentFilePath(); });
}

void MainWindow::startFileWatchAndAutosave() {
    // Live file-watch: reload prompt when the open addon changes on disk.
    m_fileWatch = new AddonFileWatch([this] { return m_doc->isOpen(); }, this);
    connect(m_fileWatch, &AddonFileWatch::changedOnDisk, this, &MainWindow::askToReloadFromDisk);
    applyWatchSetting(); // the View menu was built before the watch existed
    // The draft of what has not been saved yet (app/autosave.h). One timer for
    // the whole window: what a draft holds is the document, and there is one.
    m_autosaveTimer = new QTimer(this);
    connect(m_autosaveTimer, &QTimer::timeout, this, &MainWindow::takeDraft);
    reloadAutosaveSetting();
    m_log->reloadPopupSetting();
}

void MainWindow::startMcpService() {
    // The MCP server, so an agent can drive this window while a person watches
    // it. Off unless the settings say otherwise -- turning the editor into
    // something every local process can steer is a decision, not a default.
    // Built after the docks: it drives the run through m_emuSession.
    m_mcp = new McpService(*this, *m_doc, *m_emuSession, this);
    connect(m_mcp, &McpService::logged, this,
            [this](const QString& line) { log(line, LogLevel::Info); });
    // An agent's breakpoint is a breakpoint: drawn in the gutter, listed in the
    // dock and stored with the addon, the same as one set by hand.
    connect(m_mcp, &McpService::breakpointsEdited, this, [this] {
        showBreakpointsInEditor();
        saveBreakpoints();
        if (m_emuPanel != nullptr)
            m_emuPanel->refreshBreakpoints();
    });
    m_mcp->applySettings();
    // `--mcp-serve [port]` outranks the stored switch for this launch: a person
    // who typed it means this run, and having to also tick a box would make the
    // switch a lie. Port omitted (or unreadable) = the configured one.
    if (const QStringList args = QCoreApplication::arguments();
        args.contains(QStringLiteral("--mcp-serve"))) {
        const qsizetype at = args.indexOf(QStringLiteral("--mcp-serve"));
        bool numeric = false;
        const int given = args.value(at + 1).toInt(&numeric);
        m_mcp->serveOnce(
            numeric && given > 0 && given <= 65535
                ? static_cast<quint16>(given)
                : McpService::configuredPort());
    }
}

void MainWindow::startPluginService() {
    // The editor's own Lua extensions. After the MCP service and for the same
    // reason: they drive the run through m_emuSession and the document through
    // this window's own doors.
    m_plugins = new PluginService(*this, *m_doc, *m_emuSession, this);
    connect(m_plugins, &PluginService::logged, this, [this](const QString& line, LogLevel level) {
        log(line, level, LogCategory::Plugins);
    });
    connect(m_plugins, &PluginService::issuesChanged, this,
            [this](const QString& source, const std::vector<validate::Issue>& rows) {
                m_issuesPanel->setSourceIssues(source, rows);
            });
    connect(m_plugins, &PluginService::actionsChanged, this, &MainWindow::rebuildPluginMenu);
    // `--no-plugins` is the way back into an editor a plugin has broken, so it
    // has to work before anything is loaded rather than by unloading after.
    if (QCoreApplication::arguments().contains(QStringLiteral("--no-plugins"))) {
        m_plugins->forceOff();
        log(tr("Plugins are switched off for this run (--no-plugins)."), LogLevel::Warning,
            LogCategory::Plugins);
    } else {
        m_plugins->applySettings();
    }
}

void MainWindow::buildStatusBar() {
    // Status bar: the language-server indicator (menu: restart) + the
    // running version, always visible (the C# versionLabel).
    auto* lspStatus = new QToolButton(this);
    lspStatus->setAutoRaise(true);
    lspStatus->setPopupMode(QToolButton::InstantPopup);
    lspStatus->setText(QStringLiteral("LSP —"));
    lspStatus->setToolTip(tr("Lua language server: not running"));
    auto* lspMenu = new QMenu(lspStatus);
    lspStatus->setMenu(lspMenu);
    lspMenu->addAction(tr("Restart the language server"), this,
                       [this] { m_scriptEditor->restartLspServer(); });
    lspMenu->addAction(tr("Configure the Lua language server…"), this, [this] {
        const QString before = LspClient::findServer();
        openOptionsAt(SettingsDialog::tr("General"));
        if (before != LspClient::findServer())
            m_scriptEditor->restartLspServer();
    });
    connect(m_scriptEditor, &ScriptEditor::lspStateChanged, this,
            [this, lspStatus](LspClient::State state, const QString& detail) {
                switch (state) {
                case LspClient::State::Off:
                    lspStatus->setText(QStringLiteral("LSP —"));
                    lspStatus->setToolTip(tr("Lua language server: not running"));
                    break;
                case LspClient::State::Starting:
                    lspStatus->setText(QStringLiteral("LSP …"));
                    lspStatus->setToolTip(tr("Lua language server: starting %1").arg(detail));
                    break;
                case LspClient::State::Ready:
                    lspStatus->setText(QStringLiteral("LSP ✓"));
                    lspStatus->setToolTip(tr("Lua language server: %1").arg(detail));
                    break;
                case LspClient::State::FailedToStart:
                    lspStatus->setText(QStringLiteral("LSP ✗"));
                    lspStatus->setToolTip(tr("Cannot start the Lua language server (%1). "
                                             "Click LSP to check its path and try again.")
                                              .arg(detail));
                    log(lspStatus->toolTip(), LogLevel::Warning);
                    break;
                case LspClient::State::Retrying:
                    lspStatus->setText(QStringLiteral("LSP …"));
                    lspStatus->setToolTip(tr("Lua language server exited (%1). "
                                             "A restart is scheduled.")
                                              .arg(detail));
                    log(lspStatus->toolTip(), LogLevel::Warning);
                    break;
                case LspClient::State::Exhausted:
                    lspStatus->setText(QStringLiteral("LSP ✗"));
                    lspStatus->setToolTip(tr("Lua language server stopped (%1). "
                                             "No more automatic restarts. Click LSP to retry.")
                                              .arg(detail));
                    log(lspStatus->toolTip(), LogLevel::Warning);
                    break;
                }
            });
    connect(m_scriptEditor, &ScriptEditor::lspProgressChanged, this,
            [this](const QString& text) { statusBar()->showMessage(text, 0); });
    statusBar()->addPermanentWidget(lspStatus);
    auto* versionLabel =
        new QLabel(QStringLiteral("v") + QCoreApplication::applicationVersion(), this);
    statusBar()->addPermanentWidget(versionLabel);
}

void MainWindow::captureFactoryLayout() {
    // The factory layout, captured before any restore — View ▸ Reset window
    // layout returns to exactly this state.
    m_defaultWindowState = saveState();
    m_defaultDockState = m_dockManager->saveState();

    QSettings stored;
    stored.beginGroup(QStringLiteral("ui"));
    m_dockManager->loadPerspectives(stored);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (!m_firstShow)
        return;
    m_firstShow = false;
    // ADS replaces the splitters when restoring a layout. While the window
    // is hidden the new splitters report all zero sizes. Saving them then
    // shrinks the editor to its minimum on the first run. At the first
    // show the children have real geometry, also under Qt offscreen.
    repairCollapsedPerspective();
    seedWindowPerspectives();
    restorePerspective();
}

void MainWindow::restoreStoredLayout() {
    // Restore the previous session's window/dock layout (saved in closeEvent).
    // AOUI_WINSIZE (screenshot hooks) overrides the remembered geometry.
    const QSettings settings;
    if (qgetenv("AOUI_WINSIZE").isEmpty() &&
        restoreGeometry(settings.value(QStringLiteral("ui/geometry")).toByteArray()) &&
        !isMaximized() && !isFullScreen()) {
        // A saved window may be from a larger display. At this point the
        // platform has not necessarily reported its frame margins yet.
        if (const QScreen* const monitor = screen(); monitor != nullptr) {
            const QSize area = monitor->availableGeometry().size();
            if (width() >= area.width() || height() >= area.height())
                resize(size().boundedTo(area * 0.9));
        }
    }
    restoreState(settings.value(QStringLiteral("ui/windowState")).toByteArray());
    const QByteArray dockState = settings.value(QStringLiteral("ui/dockState")).toByteArray();
    if (!dockState.isEmpty())
        m_dockManager->restoreState(dockState);
    // A layout stored by an older generation of the factory layout is restored
    // like any other -- it is the user's -- and the new one is offered once the
    // window is up. With nobody to ask (a self-test, a documentation shot) the
    // new one is simply taken: those runs are about this build's layout.
    const bool unattended =
        qEnvironmentVariableIsSet("AOUI_SELFTEST") || qEnvironmentVariableIsSet("AOUI_SHOT");
    switch (layoutMigration(settings.value(QString(kLayoutVersionKey), 0).toInt(),
                            dockState.isEmpty() ? StoredLayout::None : StoredLayout::Present,
                            unattended ? Audience::Unattended : Audience::Person)) {
    case LayoutMigration::None:
        QSettings().setValue(QString(kLayoutVersionKey), kLayoutVersion);
        break;
    case LayoutMigration::ApplySilently:
        applyFactoryLayout();
        break;
    case LayoutMigration::Ask:
        // Queued, not called: a modal dialog inside a constructor runs an event
        // loop over a window that does not exist yet.
        QTimer::singleShot(0, this, &MainWindow::offerNewLayout);
        break;
    }
    // A layout saved before a panel existed (or under another language, back
    // when three docks took their object name from their translated title)
    // leaves that panel belonging to no dock area -- and ADS answers a later
    // "show it" for such a dock with a floating window, which on Linux comes up
    // with no close button anywhere. Give them their places back while the
    // window is still hidden; closed panels stay closed.
    rehomeUnassignedDocks();
    ensureTreePresent(); // a layout stored before the Tree became permanent
}

void MainWindow::restorePerspective() {
    const QSettings settings;
    // Which job the last session ended in. Naming it is all this does: the dock
    // state restored just above IS that perspective's layout, and opening it
    // here would restore the same bytes a second time.
    if (const std::optional<Perspective> last =
            perspectiveFromKey(settings.value(QStringLiteral("ui/perspective")).toString()))
        m_perspective = *last;
    // A documentation shot must photograph the layout it asked for, not the one
    // a run switched to underneath it: AOUI_PERSPECTIVE=<Name> names it, and
    // without it a shot run never follows the run at all (three existing frames
    // are of a run in the ordinary layout).
    if (const std::optional<Perspective> forced =
            perspectiveFromKey(qEnvironmentVariable("AOUI_PERSPECTIVE"))) {
        m_perspectiveFollow = false;
        setPerspective(*forced);
    } else if (qEnvironmentVariableIsSet("AOUI_SHOT")) {
        m_perspectiveFollow = false;
    }
    updatePerspectiveUi();
}

void MainWindow::sayReady() {
    log(tr("Ready. File ▸ New / Open an addon (AddonDesc.(UIAddon).xdb)."));

    // If the last session died inside the graphics driver, main() already
    // switched the backend to OpenGL — tell the user once.
    if (QSettings().value(QStringLiteral("ui/backendFellBack"), false).toBool()) {
        QSettings().remove(QStringLiteral("ui/backendFellBack"));
        log(tr("The previous session ended abnormally — the graphics backend was switched "
               "to OpenGL (View ▸ Graphics backend to change it back)."),
            LogLevel::Warning);
    }
}

void MainWindow::showWidgetContextMenu(QPoint globalPos, const model::XdbObject* under) {
    // A run's graph is read-only, and a menu of things that will each be
    // refused is worse than no menu.
    if (m_emuSession != nullptr && m_emuSession->active())
        return;
    if (!m_doc->isOpen())
        return;
    QMenu menu;
    if (const auto* const widget = dynamic_cast<const model::Widget*>(under)) {
        for (QAction* const action : std::as_const(m_widgetMenuActions)) {
            if (action == nullptr)
                menu.addSeparator();
            else
                menu.addAction(action);
        }
        menu.addSeparator();
        addSoundMenu(menu, *widget);
    } else {
        // Empty canvas, or a tree row that is not a widget (a layer, a texture,
        // a sound): what still makes sense is adding to the selection's parent,
        // pasting, and asking who uses the thing.
        menu.addAction(m_actAddWidget);
        menu.addAction(m_actPasteWidget);
        if (under != nullptr) {
            menu.addSeparator();
            menu.addAction(m_actFindUsages);
        }
    }
    menu.exec(globalPos);
}

void MainWindow::showInspectorContextMenu(const QPoint& pos) {
    const QModelIndex idx = m_inspector->indexAt(pos);
    if (!idx.isValid())
        return;
    QMenu menu;
    // Clearing an optional-backed value falls back to the prototype (or the
    // type default). Routed through setData so it is a normal undoable edit.
    if (const QModelIndex value = idx.siblingAtColumn(1); m_propModel->isResettableLeaf(value))
        menu.addAction(tr("Reset (inherit from prototype / default)"), this, [this, value] {
            m_propModel->setData(value, QString(), Qt::EditRole);
            m_render->update();
        });
    if (m_propModel->canAddItem(idx))
        menu.addAction(tr("Add Item"), this,
                       [this, idx] { m_propModel->addVectorItem(idx); m_render->update(); });
    if (m_propModel->canAddRefFromFile(idx))
        menu.addAction(tr("Add from File…"), this, [this, idx] {
            const QString f = QFileDialog::getOpenFileName(
                this, tr("Add reference"), QString(),
                tr("XDB files (*.xdb)"));
            if (f.isEmpty())
                return;
            if (model::XdbObject* obj = m_propModel->loadFile(f)) {
                m_propModel->addRefFromObject(idx, obj);
                m_treePanel->rebuild(m_doc->root());
                m_render->update();
            }
        });
    if (m_propModel->canAddTextRefFromFile(idx))
        menu.addAction(tr("Add from File…"), this, [this, idx] {
            const QString f = QFileDialog::getOpenFileName(
                this, tr("Add text / script"), QString(),
                tr("Text / Lua (*.txt *.lua)"));
            if (f.isEmpty())
                return;
            m_propModel->addTextRefFromFile(idx, f);
            m_render->update();
        });
    if (m_propModel->isVectorElement(idx)) {
        menu.addAction(tr("Remove Item"), this,
                       [this, idx] { m_propModel->removeVectorItem(idx); m_render->update(); });
        menu.addAction(tr("Move Up"), this,
                       [this, idx] { m_propModel->moveVectorItem(idx, -1); m_render->update(); });
        menu.addAction(tr("Move Down"), this,
                       [this, idx] { m_propModel->moveVectorItem(idx, +1); m_render->update(); });
    }
    if (const auto key = m_propModel->fieldKeyAt(idx); !key.name.isEmpty())
        menu.addAction(tr("Documentation (F1)"), this, [this] { showApiHelpForInspector(); });
    if (!menu.isEmpty())
        menu.exec(m_inspector->viewport()->mapToGlobal(pos));
}

void MainWindow::showApiSymbol(const QString& name) {
    m_apiHelp->showSymbol(name);
    showDock(m_apiHelpDock);
}

// F1 / context menu on an inspector row: open the official docs page for the
// field's declaring type in the API Help dock, scrolled to the field.
void MainWindow::showApiHelpForInspector() {
    const auto key = m_propModel->fieldKeyAt(m_inspector->currentIndex());
    if (key.ownerType.isEmpty() && key.name.isEmpty())
        return;
    m_apiHelp->showWidgetField(key.ownerType, key.name);
    showDock(m_apiHelpDock);
}

MainWindow::~MainWindow() {
    // An editor still open over the canvas is dropped, not saved: its focus-out
    // arrives while the window's children are being destroyed, and saving then
    // would log into and suppress the watch of a window that is already gone.
    if (m_inlineText != nullptr)
        m_inlineText->cancel();
}

void MainWindow::buildMenu() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    m_actNew = file->addAction(tr("&New Addon…"), QKeySequence::New, this, &MainWindow::newAddon);
    file->addAction(tr("&Generate AddonDesc…"), this, &MainWindow::generateAddonDesc);
    m_actOpen = file->addAction(tr("&Open Addon…"), QKeySequence::Open, this,
                                &MainWindow::openAddon);
    m_recent = new RecentFiles(*file->addMenu(tr("Open &Recent")), this);
    // Through openPath, so that archive entries (.zip/.rar/.7z) reach the
    // extractor instead of being handed to loadProject as a bogus root xdb.
    connect(m_recent, &RecentFiles::openRequested, this,
            [this](const QString& path) { openPath(io::toPath(path)); });
    m_recent->rebuild();
    m_actSave = file->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::saveAddon);
    QAction* const saveAs = file->addAction(tr("Save &As…"), this, &MainWindow::saveAddonAs);
    saveAs->setShortcuts(
        standardKeyOr(QKeySequence::SaveAs, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)));
    file->addAction(tr("Prepare Allods Open Addons release…"), this, [this] {
        if (const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root())) {
            const auto problems = deps::validate(io::toQString(addon->directory));
            if (!problems.empty()) {
                QMessageBox::warning(this, tr("Dependencies"), problems.join(u'\n'));
                return;
            }
            editManifest(this, io::toQString(addon->directory), QString::fromStdString(addon->Name),
                         QString::fromStdString(addon->userAddonInfo.author));
        } else
            QMessageBox::information(this, tr("Publication"), tr("Open an addon first."));
    });
    file->addAction(tr("&Export Addon…"), this, &MainWindow::exportAddon);
    file->addAction(tr("Export &Canvas as PNG…"), this, &MainWindow::exportCanvasPng);
    file->addSeparator();
    QAction* const quit = file->addAction(tr("E&xit"), this, &QWidget::close);
    quit->setShortcuts(standardKeyOr(QKeySequence::Quit, QKeySequence(Qt::CTRL | Qt::Key_Q)));
}

bool MainWindow::reopenLastAddon() {
    const QStringList recent =
        QSettings().value(QStringLiteral("files/reopenLastAddon"), true).toBool()
            ? RecentFiles::files()
            : QStringList{};
    for (const QString& f : recent) {
        if (!QFileInfo::exists(f))
            continue; // the next one down, rather than a failure dialog at startup
        openPath(io::toPath(f));
        return documentBusy() || m_doc->isOpen();
    }
    // A previous session may have ended with Scripts or Textures on top.
    // With no addon to restore, bring the start page and its actions back.
    if (!m_doc->isOpen() && !documentBusy())
        showDock(m_editorDock);
    return false;
}

std::vector<UnsavedDialog::Item> MainWindow::unsavedItems() const {
    std::vector<UnsavedDialog::Item> items;
    if (!m_doc->isOpen())
        return items;
    if (!m_propModel->undoStack()->isClean()) {
        // No diff for the graph: its "before" is a tree of files, not a text,
        // and the honest count of what changed is the undo stack's own.
        const QUndoStack* stack = m_propModel->undoStack();
        items.push_back(
            {.id = QStringLiteral("graph"),
             .title = m_doc->isTemporary() ? tr("Addon files") : tr("Widgets and properties"),
             .detail = stack->cleanIndex() < 0 ? tr("Unsaved changes")
                                               : tr("%n edit(s) since the last save", "",
                                                    std::abs(stack->index() - stack->cleanIndex())),
             .diff = {}});
    }
    if (m_scriptEditor != nullptr && m_scriptEditor->hasUnsavedChanges()) {
        const QString path = m_scriptEditor->currentFilePath();
        const std::optional<QString> buffer = m_scriptEditor->unsavedTextOf(io::toPath(path));
        // What is on disk against what is in the buffer: exactly what pressing
        // Discard would throw away, and the only one of the two that can be shown.
        //
        // Through io::readLuaText, and not QFile + fromUtf8: half the corpus
        // writes its .lua in cp1251, and reading one as UTF-8 turns every
        // Cyrillic comment into replacement characters -- the diff would then
        // claim that every line with a Russian word in it had changed. (The
        // global search shipped that exact bug once; this is the same reader it
        // was fixed to use.)
        const io::LuaText onDisk = io::readLuaText(io::toPath(path));
        const io::TextDiff diff = io::diffText(onDisk.text, buffer.value_or(QString()));
        items.push_back(
            {.id = QStringLiteral("script"),
             .title = QFileInfo(path).fileName(),
             .detail = tr("+%1 −%2 line(s)").arg(diff.stats.added).arg(diff.stats.removed),
             .diff = io::toUnifiedText(diff, tr("on disk"), tr("in the editor"))});
    }
    return items;
}

void MainWindow::updateModified() {
    setWindowModified(!m_propModel->undoStack()->isClean() ||
                      (m_scriptEditor != nullptr && m_scriptEditor->hasUnsavedChanges()));
}

bool MainWindow::canLeave(std::function<void()> resume, const std::function<void()>& aborted) {
    if (documentBusy()) {
        if (aborted)
            aborted();
        return false;
    }
    const auto items = unsavedItems();
    if (items.empty())
        return true;
    const auto destination = m_doc->isTemporary() ? UnsavedDialog::Destination::PermanentCopy
                                                  : UnsavedDialog::Destination::InPlace;
    UnsavedDialog dialog(items, this, destination);
    dialog.exec();
    if (dialog.answer() == UnsavedDialog::Answer::Discard)
        return true;
    const auto selected = dialog.checkedIds();
    if (dialog.answer() == UnsavedDialog::Answer::Save && !selected.isEmpty()) {
        // A save hook can make another edit before the continuation. Only
        // discard rows the user actually left unchecked, never a new edit.
        const bool keepGraph =
            selected.contains(QStringLiteral("graph")) || m_propModel->undoStack()->isClean();
        const bool keepScript =
            selected.contains(QStringLiteral("script")) || !m_scriptEditor->hasUnsavedChanges();
        saveAsync(
            [this, keepGraph, keepScript, resume = std::move(resume), aborted] {
                if ((keepGraph && !m_propModel->undoStack()->isClean()) ||
                    (keepScript && m_scriptEditor->hasUnsavedChanges())) {
                    if (aborted)
                        aborted();
                    return;
                }
                resume();
            },
            selected, aborted);
    } else if (aborted)
        aborted();
    return false;
}

bool MainWindow::documentBusy() const {
    return Tasks::writing();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (documentBusy()) {
        event->ignore();
        Tasks::current()->closeWhenIdle();
        return;
    }
    if (!std::exchange(m_closeSaved, false) && !canLeave([this] {
            // The async scheduler has released the document. Close now, so
            // queued input cannot slip between a successful save and close.
            const auto finish = [this] {
                m_closeSaved = true;
                close();
                m_closeSaved = false;
            };
            if (Tasks::current())
                finish();
            else
                QTimer::singleShot(0, this, finish);
        })) {
        event->ignore();
        return;
    }
    // Getting here is an answer, whichever button gave it: everything unsaved
    // was either written or knowingly dropped (and with nothing unsaved there
    // was no question). Either way a draft has nothing left to rescue, and
    // keeping one would offer back work that was just discarded on purpose.
    if (m_doc->isOpen())
        dropDraft();
    saveSession();
    saveEmulatorState();
    // Persist the window geometry, toolbar state and the ADS dock layout.
    QSettings settings;
    settings.setValue(QStringLiteral("ui/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("ui/windowState"), saveState());
    settings.setValue(QStringLiteral("ui/dockState"), m_dockManager->saveState());
    // The arrangement on screen belongs to the job it was arranged for; the
    // other three are as the user last left them.
    capturePerspective(*m_dockManager, m_perspective);
    settings.setValue(QStringLiteral("ui/perspective"), QString(perspectiveKey(m_perspective)));
    settings.beginGroup(QStringLiteral("ui"));
    m_dockManager->savePerspectives(settings);
    settings.endGroup();
    QMainWindow::closeEvent(event);
}

void MainWindow::logProjectDiagnosticsFrom(const io::Project& project, std::size_t firstIndex) {
    const auto& diags = project.diagnostics();
    for (const auto& d : std::span(diags).subspan(std::min(firstIndex, diags.size())))
        log(diagText(d), LogLevel::Error);
}

void MainWindow::logSaved(const io::SaveResult& saved) {
    if (!saved.ok()) {
        log(tr("Saved with %1 write error(s): %2 file(s) written, the files named above are not.")
                .arg(QString::number(saved.errors), QString::number(saved.written)),
            LogLevel::Error);
        return;
    }
    // Which files a save touched is the answer to "what will my version
    // control show" -- and "nothing" is an answer too.
    if (saved.written == 0) {
        log(tr("Saved: nothing had changed."));
        return;
    }
    // A file written whole lost its author's comments and layout; each is
    // named, with the reason, because that is not what a save does any more.
    const auto why = [](io::WhyRespelled reason) {
        switch (reason) {
        case io::WhyRespelled::NotUtf8:
            return tr("the file is not UTF-8");
        case io::WhyRespelled::NotRead:
            return tr("the file as it stands is not well-formed");
        case io::WhyRespelled::OtherType:
            return tr("the file holds an object of another type");
        case io::WhyRespelled::Unverified:
            return tr("with the changes made in it the file would not read back as the object");
        case io::WhyRespelled::Markup:
        case io::WhyRespelled::ListOnly:
            break;
        }
        return tr("the file's markup is not something to make changes in");
    };
    for (const io::RespelledFile& file : saved.respelled) {
        if (file.why == io::WhyRespelled::ListOnly)
            log(tr("A list written whole, in the editor's own spelling (its items could not be "
                   "told apart); the rest of the file is as its author wrote it: %1.")
                    .arg(QString::fromStdString(file.path)),
                LogLevel::Warning);
        else
            log(tr("Written whole, in the editor's own spelling: %1 — %2.")
                    .arg(QString::fromStdString(file.path), why(file.why)),
                LogLevel::Warning);
    }
    log(tr("Saved: %1 file(s) written (%2 with the changes made in the author's text), "
           "%3 left unchanged.")
            .arg(QString::number(saved.written), QString::number(saved.patched),
                 QString::number(saved.unchanged)));
}

io::SaveResult MainWindow::saveTreeLogged() {
    // An index into the diagnostics, so it is their COUNT -- not errorCount(),
    // which skips the warnings and made every save log the earlier ones again.
    const std::size_t before = m_doc->project()->diagnostics().size();
    const io::SaveResult saved = m_doc->saveTree();
    logProjectDiagnosticsFrom(*m_doc->project(), before);
    // The one place every save IN PLACE passes through -- the menu item, the
    // export that ships what the editor shows, the agent's document_save and
    // the operations that save before they reload. (Save As ends in a load of
    // the copy, and is heard as that.) A plugin subscribing here hears them
    // all, which is the point.
    emit addonSaved(io::toQString(m_doc->project()->location()));
    return saved;
}

// Re-sync the object tree and the inspector's Ref-candidate root from the
// document's current graph. Every load and every graph mutation routes through
// here, so those views can't be left stale. The canvas is handled separately:
// a mutation only needs a repaint, while loading a different addon changes the
// render root (resetCanvas) and would otherwise re-fit on every edit.
void MainWindow::refreshViews() {
    m_treePanel->rebuild(m_doc->root());
    // The rebuild re-resolves the eye/padlock paths against fresh pointers.
    m_render->setEditorFlags(m_treePanel->hiddenWidgets(), m_treePanel->lockedWidgets());
    // A drilled-into subtree that an edit detached (Delete Widget drops the
    // parent's ref) must not stay the canvas root — it would keep rendering
    // a widget the tree no longer reaches (and a dead pointer after reload).
    if (m_drillRoot != nullptr && !m_treePanel->knowsObject(m_drillRoot))
        drillTo(nullptr);
    m_propModel->setRoot(m_doc->root()); // whole tree, for Ref candidate enumeration
    refreshSoundPanel(); // the addon's sounds and how many widget slots play each
    // The canvas page once there is a graph to draw, the start page until then.
    m_editorPages->setCurrentIndex(m_doc->root() != nullptr ? kCanvasPage : kStartPage);
}

// Point the canvas at the current graph's widget tree (a loaded Widget directly,
// or a UIAddon's Form) and re-fit -- used when a different addon is loaded, not
// on in-place edits.
void MainWindow::resetCanvas() {
    const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root());
    m_drillRoot = nullptr; // a fresh graph invalidates any drilled subtree
    m_render->setTextContext(contextFromAddon(addon));
    // All the run hooks borrow a run's state, so they go when the document's
    // graph is back on the canvas -- a stale one would reach into a runtime
    // that no longer exists. They go as ONE value: when they were six setters,
    // the front layer's texture was missing here, outlived the run that made
    // it, and one repaint later the canvas was reading a freed runtime.
    m_render->setRunHooks({});
    m_render->setTooltipSource({});
    m_render->setClipPolicy(render::LayoutOptions::ClipPolicy::Ignore);
    m_render->setVisibilityPolicy(render::LayoutOptions::VisibilityPolicy::Ignore);
    m_render->setRunScreen(std::nullopt);
    m_render->setRunCursor(std::nullopt);
    m_runCursorAlias.clear();
    m_render->setRoot(formRenderRoot());
    m_statesStrip->setTextContext(contextFromAddon(addon));
    m_statesStrip->setButton(nullptr, nullptr);
    // The emulator dock lists what this graph declares while nothing runs.
    m_emuPanel->setDocumentRoot(formRenderRoot());
    updateCrumbBar();
}

model::Widget* MainWindow::formRenderRoot() const {
    const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root());
    auto* renderRoot = dynamic_cast<model::Widget*>(m_doc->root());
    if (renderRoot == nullptr && addon != nullptr)
        renderRoot = dynamic_cast<model::Widget*>(addon->Form.target);
    return renderRoot;
}

void MainWindow::drillTo(model::Widget* w) {
    m_drillRoot = (w == formRenderRoot()) ? nullptr : w;
    m_render->setRoot(m_drillRoot != nullptr ? m_drillRoot : formRenderRoot());
    m_render->fitAll();
    updateCrumbBar();
}

void MainWindow::updateCrumbBar() {
    CrumbBar* const bar = m_crumbBar;
    if (m_drillRoot == nullptr) {
        bar->setPath({}, {});
        return;
    }
    // The ancestor chain, root first (tree parents; names fall back to types).
    std::vector<model::Widget*> chain;
    for (model::XdbObject* cur = m_drillRoot; cur != nullptr;
         cur = m_treePanel->parentOf(cur))
        if (auto* w = dynamic_cast<model::Widget*>(cur))
            chain.push_back(w);
    std::ranges::reverse(chain);
    QStringList names;
    for (const model::Widget* w : chain)
        names << (w->Name.empty() ? typeName(*w) : QString::fromStdString(w->Name));
    bar->setPath(names, [this, chain](int index) {
        if (index >= 0 && std::cmp_less(index, chain.size()))
            drillTo(chain.at(static_cast<std::size_t>(index)));
    });
}

void MainWindow::setCanvasZoom(float zoom) { m_render->setZoom(zoom); }

void MainWindow::showDocumentStats() {
    if (!m_doc->isOpen()) {
        hint(tr("Open an addon first."));
        return;
    }
    // Non-modal on purpose: it is a report, not a question. Reading "eleven
    // widgets share four names" while clicking through the tree to find them
    // is the whole use, and a modal window would forbid exactly that. (It also
    // means a screenshot run can catch it: exec() would block the shot timer.)
    auto* dialog = new DocumentStatsDialog(stats::collect(m_doc->root()), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::loadProject(const fs::path& location, const fs::path& rootFile) {
    openProjectAsync(rootFile);
    static_cast<void>(location); // rootFile identifies the addon folder
}

void MainWindow::openProjectAsync(const fs::path& rootFile, std::function<void(bool)> done) {
    if (canLeave([this, rootFile, done] { beginOpen(rootFile, done); },
                 [done] {
                     if (done)
                         done(false);
                 }))
        beginOpen(rootFile, std::move(done));
}

void MainWindow::beginOpen(const fs::path& rootFile, std::function<void(bool)> done) {
    const auto result = std::make_shared<PendingProject>(rootFile);
    const bool archive = io::isAddonArchive(rootFile);
    m_render->cancelGesture();
    schedule(this,
             {.title = tr("Opening addon…"),
              .work =
                  [result, rootFile, archive](base::Job& job) {
                      fs::path file = rootFile;
                      if (archive) {
                          job.report(tr("Extracting archive…"));
                          const bool pak =
                              io::lowerAscii(io::pathToUtf8(file.extension())) == ".pak";
                          if (pak && !io::pakHoldsAddonDesc(file)) {
                              job.error() =
                                  tr("%1 is a client resource pak, not an addon — open it "
                                     "in the Game Paks panel.")
                                      .arg(io::toQString(file));
                              return;
                          }
                          result->archive = std::make_unique<QTemporaryDir>();
                          if (!result->archive->isValid()) {
                              job.error() = tr("Cannot create a temporary folder for the archive.");
                              return;
                          }
                          const auto dest =
                              io::addonExtractionDir(io::toPath(result->archive->path()), file);
                          auto extracted = pak ? io::extractPak(file, dest)
                                               : io::extractArchive(io::toQString(file), dest);
                          if (!extracted) {
                              job.error() = extracted.error();
                              return;
                          }
                          const auto desc = io::findAddonDesc(dest);
                          if (!desc) {
                              job.error() =
                                  tr("%1 holds no AddonDesc.(UIAddon).xdb — not an addon archive.")
                                      .arg(io::toQString(file));
                              return;
                          }
                          file = *desc;
                      }
                      result->descriptor = std::move(file);
                      result->read();
                  },
              .ready =
                  [this, result, rootFile, archive, done] {
                      if (!result->root) {
                          logProjectDiagnosticsFrom(*result->project, 0);
                          log(tr("Failed to load %1 — %2 error(s).")
                                  .arg(io::toQString(rootFile))
                                  .arg(result->project->errorCount()),
                              LogLevel::Error);
                          if (!m_doc->isOpen())
                              showDock(m_editorDock);
                          if (done)
                              done(false);
                          return;
                      }
                      // Discard only after the new graph is known to be usable.
                      if (isWindowModified())
                          dropDraft();
                      installPrepared(*result);
                      if (archive) {
                          m_recent->remember(io::toQString(rootFile));
                          log(tr("Opened from the archive into a temporary folder — use Save As to "
                                 "keep changes."),
                              LogLevel::Warning);
                      }
                      if (done)
                          done(true);
                  },
              .access = Access::Document,
              .aborted =
                  [this, rootFile, done = std::move(done)] {
                      log(tr("Could not open %1").arg(io::toQString(rootFile)), LogLevel::Warning);
                      if (!m_doc->isOpen())
                          showDock(m_editorDock);
                      if (done)
                          done(false);
                  }});
}

void PendingProject::read() {
    const auto dir = descriptor.parent_path();
    project = std::make_unique<io::Project>(dir, io::LoadedDocuments::Remember);
    project->setGameResources(gameResourcesFor(dir));
    root = project->load(descriptor);
    if (root && !base::canceled())
        scripts = ScriptEditor::indexFiles(dir);
}

void PendingProject::verify(base::Job& job) {
    if (!job.error().isEmpty() || job.canceled())
        return;
    afterWrite = true;
    read();
    if (!root && !job.canceled())
        job.error() = MainWindow::tr("Could not open %1").arg(io::toQString(descriptor));
}

void MainWindow::installPrepared(PendingProject& pending) {
    // A graph-only edit can reload the same addon while a Lua buffer is dirty.
    // Explicit open/revert keeps its own discard semantics.
    const bool preserve = pending.afterWrite && m_doc->isOpen() &&
                          m_doc->root()->fullPath() == pending.descriptor &&
                          m_scriptEditor->hasUnsavedChanges();
    const auto script = preserve ? io::toPath(m_scriptEditor->currentFilePath()) : fs::path{};
    const auto buffer = preserve ? m_scriptEditor->unsavedTextOf(script) : std::nullopt;
    releaseOutgoingAddon(pending.project->location());
    m_doc->adoptProject(std::move(pending.project), pending.root);
    if (pending.archive)
        m_doc->adoptArchive(std::move(pending.archive));
    m_scriptEditor->prepareIndex(std::move(pending.scripts));
    installLoaded(pending.descriptor);
    if (pending.afterWrite && m_doc->isTemporary())
        m_propModel->undoStack()->resetClean();
    if (buffer && !m_scriptEditor->restoreDraftText(script, *buffer))
        log(tr("Could not open %1").arg(io::toQString(script)), LogLevel::Error);
}

void MainWindow::installLoaded(const fs::path& rootFile) {
    detachViewsFromLostGraph();
    const int errors = reportLoadDiagnostics();
    if (m_doc->root() == nullptr) {
        showFailedLoad(rootFile, errors);
        return;
    }
    attachViewsToLoadedAddon(rootFile);
    announceLoadedAddon(rootFile, errors);
    rewatchAddon();
    // The script this addon was last worked on, and the line it was worked at.
    loadSession();
    // Last, and only once the addon is really open: a draft is offered against
    // the graph that is now on screen, and restoring one loads this addon again.
    offerDraftRecovery();
    emit addonOpened(io::toQString(rootFile));
}

void MainWindow::releaseOutgoingAddon(const fs::path& location) {
    // These actions close over file paths and drafts from the outgoing graph.
    m_infoBar->dismiss(QStringLiteral("autosave-draft"));
    m_infoBar->dismiss(QStringLiteral("autosave-restore-undo"));
    m_infoBar->dismiss(QStringLiteral("reload-on-disk-change"));
    // Everything the OUTGOING addon owns goes out with it. Breakpoints and
    // guides are written on every change already; the session and the emulator
    // dock's per-addon state were only written at exit, so switching addons
    // (or reloading this one) silently dropped a set of watches and a chosen
    // fight along with the caret.
    if (m_doc->isOpen()) {
        saveSession();
        saveEmulatorState();
    }
    // A run belongs to the addon that started it: its sandbox is a copy of a
    // graph that is about to be destroyed, and the canvas is about to be
    // pointed elsewhere anyway.
    stopEmulator();
    // Switching to another addon invalidates the create-widget dialog's
    // remembered target folder (the C# clears it on project close).
    if (m_doc->project() != nullptr &&
        m_doc->project()->location().lexically_normal() != location.lexically_normal())
        NewWidgetDialog::forgetLastLocation();
    m_widgetSounds.clear(); // pointers into the graph the load is about to destroy
    // So are the tree's rows and the canvas's multi-selection, and both are
    // READ by the detach just below: onObjectSelected(nullptr) ends in
    // selectedWidgetNames(), which asks the tree for its current object and
    // the canvas for its extra selection and dereferences each. With a widget
    // selected, opening another addon (or taking the "files changed on disk --
    // reload" offer) therefore read freed memory -- in the released builds
    // since the plugins' selection hook was added; it surfaced as a segfault
    // in the first self-test that reloads an addon with a widget selected.
    // Emptied while the old graph is still alive, so nothing dangles.
    m_render->setExtraSelection({});
    m_treePanel->rebuild(nullptr);
}

void MainWindow::detachViewsFromLostGraph() {
    // The previous graph is destroyed by the load. Detach every selection-fed
    // view from it immediately -- the tree rebuild below does NOT emit a
    // selection change (QTreeWidget::clear resets its selection model with
    // signals blocked), so without this the inspector, the preview panels and
    // the canvas keep dereferencing freed objects.
    onObjectSelected(nullptr);
    // Search results name files of the addon being closed; they are stale the
    // moment its graph dies.
    m_searchPanel->clearResults();
    m_usagesView->clearResults();
    // THE clearing point of the undo stack (with openInMemoryRoot): the old
    // graph is gone, so any command pointing into it must die now — including
    // on the failed-load return below. Selection changes no longer clear.
    m_propModel->setObject(nullptr);
}

int MainWindow::reportLoadDiagnostics() {
    // Surface every categorized load failure, then a count (the C# ErrorCount).
    // An unresolved game resource is not one of them -- the addon is fine, the
    // editor just has nowhere to look -- so it goes in as a warning.
    for (const auto& d : m_doc->project()->diagnostics())
        log(diagText(d), io::Project::Diagnostic::isError(d.kind) ? LogLevel::Error
                                                                  : LogLevel::Warning);
    const int errors = m_doc->project()->errorCount();
    if (const auto& resources = m_doc->project()->gameResources(); resources.has_value())
        log(tr("Game resources: %1").arg(io::toQString(resources->root())));
    return errors;
}

void MainWindow::showFailedLoad(const fs::path& rootFile, int errors) {
    // The failed load already destroyed the previous graph — detach the
    // views that keep raw pointers into it before returning. The canvas and
    // the tree included: leaving the old render root / tree items in place
    // would have the next paint walk freed objects.
    refreshViews();
    resetCanvas();
    m_scriptEditor->setAddon(nullptr, {});
    m_render->setGuides({}, {});
    m_localeMatrix->setAddon(nullptr);
    log(tr("Failed to load %1 — %2 error(s).")
            .arg(io::toQString(rootFile))
            .arg(errors),
        LogLevel::Error);
}

void MainWindow::attachViewsToLoadedAddon(const fs::path& rootFile) {
    refreshViews();
    resetCanvas();
    loadGuides();
    loadBreakpoints(); // keyed the same way, and restored at the same moment
    loadEmulatorState();
    // Same per-addon keying as the guides; the panel reloads its eye/padlock
    // sets and editorFlagsChanged pushes them onto the fresh graph's canvas.
    {
        const QString guidesKey = guidesSettingsKey(m_doc->project());
        m_treePanel->setFlagsKey(
            guidesKey.isEmpty()
                ? QString()
                : QStringLiteral("treeFlags/") + guidesKey.section(u'/', 1));
    }
    // The class filter is per addon for the same reason the eye and padlock
    // are: which classes are worth looking at is a fact about THIS form, not a
    // preference that should follow the person to the next addon.
    {
        const QString key =
            addonSettingsKey(m_doc->project(), QLatin1StringView("treeHiddenTypes"));
        const QSignalBlocker block(m_treePanel); // loading is not a change to re-save
        m_treePanel->setHiddenTypes(key.isEmpty() ? QStringList()
                                                  : QSettings().value(key).toStringList());
    }
    m_issuesPanel->clearExternalSources(); // the old addon's LSP rows are stale
    // Suppressed findings belong to the addon, and are keyed the way every
    // other per-addon store is.
    m_issuesPanel->setSuppressionKey(
        addonSettingsKey(m_doc->project(), QLatin1StringView("suppressions")));
    if (m_formatPainter != nullptr)
        m_formatPainter->setChecked(false); // the brush source no longer exists
    m_scriptEditor->setTemporary(m_doc->isTemporary());
    m_scriptEditor->setAddon(m_doc->root(), m_doc->project()->location());
    updateModified();
    m_localeMatrix->setAddon(dynamic_cast<model::UIAddon*>(m_doc->root()));
    // The pak browser derives the client's Packs folder from where the addon
    // sits when no explicit setting names it, and its "Extract into the addon"
    // action needs somewhere to write.
    m_pakBrowser->setAddonDir(m_doc->project()->location());
    m_pakBrowser->setAddonWritable(!m_doc->isTemporary());
    m_propModel->setObject(m_doc->root());
    showInspectorTitle(m_doc->root());
    if (!m_doc->isTemporary())
        m_recent->remember(io::toQString(rootFile));
}

void MainWindow::announceLoadedAddon(const fs::path& rootFile, int errors) {
    // Window title carries the open addon's name (the C# "AOUIEditor - Name").
    const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root());
    const QString addonName = addon != nullptr && !addon->Name.empty()
                                  ? QString::fromStdString(addon->Name)
                                  : io::toQString(rootFile.filename());
    setWindowTitle(m_doc->isTemporary()
                       ? tr("Allods Addon Studio — %1 (temporary archive copy)[*]").arg(addonName)
                       : QStringLiteral("Allods Addon Studio — %1[*]").arg(addonName));

    log(tr("Loaded %1 — tree top-level: %2, inspector rows: %3%4")
            .arg(io::toQString(rootFile))
            .arg(m_treePanel->topLevelCount())
            .arg(m_propModel->rowCount({}))
            .arg(errors > 0 ? tr(" (%1 error(s))").arg(errors) : QString()));
    if (errors > 0)
        log(tr("[ WARNING ] References to the failed files above will be dropped "
               "when you Save. Fix the files and reopen."),
            LogLevel::Warning);
}

void MainWindow::suppressWatch() {
    if (m_fileWatch != nullptr)
        m_fileWatch->suppress();
}

void MainWindow::rewatchAddon() {
    if (m_fileWatch == nullptr)
        return;
    m_fileWatch->rewatch(m_doc->isOpen() ? std::optional(m_doc->project()->location())
                                         : std::nullopt);
}

void MainWindow::applyWatchSetting() {
    AOUI_EXPECTS(m_fileWatch != nullptr);
    const bool on = watchFilesSetting();
    const bool was = m_fileWatch->enabled();
    m_fileWatch->setEnabled(on);
    if (m_watchAction != nullptr) {
        // The tick follows the setting; it must not write the setting back.
        const QSignalBlocker quiet(m_watchAction);
        m_watchAction->setChecked(on);
    }
    // Turning it on has nothing to watch until the paths are taken again, and
    // turning it off drops them. An Apply that changed nothing leaves the
    // watches be: retaking them is a gap a change on disk could fall into.
    if (on != was || (on && !m_fileWatch->watching()))
        rewatchAddon();
}

// The coalesced "files changed on disk" question -- or a quiet reload, when
// nothing is unsaved and the user asked for silence. A non-modal info strip,
// not a dialog: work continues while it's up.
void MainWindow::askToReloadFromDisk(const QStringList& removed) {
    const auto reload = [this] {
        if (!m_doc->isOpen())
            return;
        const fs::path rootFile = m_doc->root()->fullPath();
        loadProject(m_doc->project()->location(), rootFile);
    };
    // Nothing to lose, and the user asked not to be asked: just reload.
    const bool clean = m_propModel->undoStack()->isClean() &&
                       (m_scriptEditor == nullptr || !m_scriptEditor->hasUnsavedChanges());
    if (removed.isEmpty() && clean &&
        QSettings().value(QStringLiteral("files/reloadUnmodified"), false).toBool()) {
        log(tr("The addon's files changed on disk — reloaded (nothing was unsaved)."));
        reload();
        return;
    }
    const QString id = QStringLiteral("reload-on-disk-change");
    if (!m_infoBar->canShow(id))
        return; // already asking, or the user said "don't show again"
    std::vector<InfoBar::Button> buttons;
    buttons.push_back({.text = tr("Reload"), .onClick = reload});
    // "Unsaved edits will be lost" is a claim the bar could not back up
    // until there was a differ (the debt the output milestone left open).
    // The only unsaved thing with a text is the script buffer -- the graph
    // has no "before" to compare against, and the bar says so by not
    // offering the button when there is nothing to show.
    if (m_scriptEditor != nullptr && m_scriptEditor->hasUnsavedChanges())
        buttons.push_back({.text = tr("Diff"), .onClick = [this] {
                               const std::vector<UnsavedDialog::Item> items = unsavedItems();
                               for (const UnsavedDialog::Item& item : items)
                                   if (!item.diff.isEmpty()) {
                                       DiffTextDialog(item.title, item.diff, this).exec();
                                       return;
                                   }
                           }});
    QString text =
        tr("The open addon's files changed on disk. Reload? Unsaved edits will be lost.");
    if (!removed.isEmpty()) {
        // A file that vanished is a different question: the graph still
        // holds it, and saving writes it back.
        constexpr qsizetype kNamesShown = 3;
        QString names = removed.mid(0, kNamesShown).join(QStringLiteral(", "));
        if (removed.size() > kNamesShown)
            names += tr(" and %n more", "", static_cast<int>(removed.size() - kNamesShown));
        text = tr("%n file(s) of the open addon vanished from disk (%1). Reload without "
                  "them, or save to write them back?",
                  "", static_cast<int>(removed.size()))
                   .arg(names);
        buttons.push_back({.text = tr("Save"), .onClick = [this] { saveAddon(); }});
    }
    buttons.push_back(
        {.text = tr("Not now"), .onClick = [this, id] { m_infoBar->suppressForSession(id); }});
    m_infoBar->show(id, text, buttons, InfoBar::Suppressible::Yes);
}

void MainWindow::openPath(const fs::path& rootFile) {
    openProjectAsync(rootFile);
}

void MainWindow::openInMemoryRoot(model::XdbObject* root) {
    m_widgetSounds.clear();
    m_doc->setInMemoryRoot(root);
    refreshViews();
    resetCanvas();
    // setObject on purpose: the graph was replaced, the undo stack must die
    // here (the loadProject invariant).
    m_propModel->setObject(root);
    showInspectorTitle(root);
    log(tr("In-memory scene — tree top-level: %1").arg(m_treePanel->topLevelCount()));
}

void MainWindow::revealTexture(const QString& substr) {
    m_treePanel->revealByLabel(substr); // selects -> onObjectSelected -> showObject
    if (auto* d = m_dockManager->findDockWidget(QStringLiteral("dock_texture"))) {
        showDock(d);
    }
}

void MainWindow::openSound(const QString& path) {
    m_soundPlayer->openFile(path);
    if (auto* d = m_dockManager->findDockWidget(QStringLiteral("dock_sound"))) {
        showDock(d);
    }
}

void MainWindow::syncCanvasScrollBars() {
    m_syncingCanvasScroll = true;
    const QSizeF content = m_render->contentPixelSize();
    const QSizeF view = m_render->viewportPixelSize();
    const QPointF pan = m_render->pan();
    const auto syncAxis = [](QScrollBar* bar, qreal contentPx, qreal viewPx, qreal panPx) {
        const int max = std::max(0, static_cast<int>(std::lround(contentPx - viewPx)));
        bar->setRange(0, max);
        bar->setPageStep(static_cast<int>(viewPx));
        bar->setSingleStep(40);
        bar->setValue(std::clamp(static_cast<int>(std::lround(-panPx)), 0, max));
        bar->setEnabled(max > 0);
    };
    syncAxis(m_canvasHScroll, content.width(), view.width(), pan.x());
    syncAxis(m_canvasVScroll, content.height(), view.height(), pan.y());
    m_syncingCanvasScroll = false;
}

void MainWindow::onObjectSelected(model::XdbObject* obj) {
    // switchObject, not setObject: selection changes keep the undo history.
    // The stack is cleared only where the graph itself dies (loadProject /
    // openInMemoryRoot).
    m_propModel->switchObject(obj);
    // An armed style brush paints the newly selected widget and drops.
    if (m_formatPainter != nullptr && m_formatPainter->isChecked()) {
        auto* target = dynamic_cast<model::Widget*>(obj);
        // requireEditable here too: this is the one editing path that records a
        // command WITHOUT anybody choosing an action -- an armed brush paints
        // on the next selection, and during a run the next selection is a
        // widget of the sandbox.
        if (target != nullptr && target != m_brushSource &&
            m_doc->hasPropertyClipboard() && requireEditable(target)) {
            auto refresh = [this] {
                m_propModel->refresh();
                m_render->update();
            };
            m_propModel->undoStack()->push(new PastePropertiesCommand(
                target, *m_doc->propertyClipboard(), std::move(refresh)));
            fading::showText(m_render, tr("Style applied"));
            log(tr("Style brush: painted %1.")
                    .arg(QString::fromStdString(
                        target->Name.empty() ? target->file : target->Name)));
            m_formatPainter->setChecked(false);
        }
    }
    syncSelectionViews(obj, m_selectionSync == SelectionSync::TreeFollowsCanvas
                                ? CanvasSync::Leave
                                : CanvasSync::Follow);
}

// Inspector header (C# ToString of the object the inspector shows). Opening an
// addon points the inspector at the document root with nothing selected, and
// the header has to say so: "(no selection)" over a table full of the addon's
// own fields read as a table that belonged to nothing.
void MainWindow::showInspectorTitle(const model::XdbObject* shown) {
    if (shown == nullptr) {
        m_propTitle->setText(tr("(no selection)"));
        return;
    }
    const QString type = typeName(*shown);
    QString name;
    if (const auto* w = dynamic_cast<const model::Widget*>(shown))
        name = QString::fromStdString(w->Name);
    else if (const auto* a = dynamic_cast<const model::UIAddon*>(shown))
        name = QString::fromStdString(a->Name);
    m_propTitle->setText(name.isEmpty() ? type : QStringLiteral("%1 — %2").arg(name, type));
}

void MainWindow::syncSelectionViews(model::XdbObject* obj, CanvasSync canvas) {
    if (canvas == CanvasSync::Follow)
        m_render->setSelected(obj);
    m_texturePreview->showObject(obj);
    m_textEditor->showObject(obj);
    m_soundPlayer->showObject(obj);
    showSelectionSounds(obj);

    // The states filmstrip follows button selections (hidden otherwise).
    {
        const auto* addon = dynamic_cast<const model::UIAddon*>(m_doc->root());
        auto* renderRoot = dynamic_cast<model::Widget*>(m_doc->root());
        if (renderRoot == nullptr && addon != nullptr)
            renderRoot = dynamic_cast<model::Widget*>(addon->Form.target);
        m_statesStrip->setButton(renderRoot, dynamic_cast<model::WidgetButton*>(obj));
    }

    showInspectorTitle(obj);
    m_placementBar->setWidget(m_emuSession != nullptr && m_emuSession->active()
                                  ? nullptr
                                  : dynamic_cast<model::Widget*>(obj));
    syncMultiSelection(); // the header just written may be about to say "N widgets"
    // The one place both selection paths pass through -- a click on the tree and
    // a click on the canvas alike -- which is why the plugins' hook hangs here
    // and not off one of the two views.
    const QStringList selected = selectedWidgetNames();
    emit widgetSelectionChanged(selected);
    // A macro is a list of commands, and a click is the one editor gesture that
    // has a command but no code path through the registry: without this, a
    // recording made around a plugin's work would replay onto whatever happened
    // to be selected at the time.
    if (m_plugins != nullptr && m_plugins->recording() && !selected.isEmpty() &&
        !m_plugins->commands().dispatching())
        m_plugins->recorder().note(QStringLiteral("canvas.select"),
                                   {{QStringLiteral("widget"), selected.front()}});
}

void MainWindow::syncMultiSelection() {
    QList<model::XdbObject*> peers;
    for (model::Widget* const extra : m_render->extraSelection())
        peers.push_back(extra);
    m_propModel->setPeers(peers);
    if (peers.isEmpty())
        return;
    // The header stops naming one object as soon as the inspector is editing
    // several: a title that still said "MainPanel — WidgetPanel" over a
    // five-widget edit would be an invitation to a mistake.
    m_propTitle->setText(tr("%n widget(s) selected", nullptr, static_cast<int>(peers.size() + 1)));
}

void MainWindow::retargetInspector(model::XdbObject* obj) {
    // The model already switched to `obj` (stack intact) — only the tree and
    // the views follow. The blocker keeps the tree's selection change from
    // re-entering onObjectSelected.
    const QSignalBlocker block(m_treePanel);
    m_treePanel->select(obj);
    syncSelectionViews(obj);
    m_render->update();
}

void MainWindow::beginInlineTextEdit(model::WidgetTextView* tv, render::Rect rect) {
    m_inlineText->cancel();
    const auto targets = inline_text::editTargets(*tv);
    if (targets.empty()) {
        // No widget-local text: the format file / shared strings are edited in
        // the Text dock (they affect other widgets and locales).
        m_treePanel->select(tv);
        showDock(m_textDock);
        m_textEditor->showObject(tv);
        return;
    }
    // The editor covers the widget's rect; a tiny rect still gets a usable box.
    QRect geo = m_render->virtualToWidget(rect);
    geo.setWidth(std::max(geo.width(), 160));
    geo.setHeight(std::max(geo.height(), 44));
    if (targets.size() == 1) {
        m_inlineText->open(targets.front().tag, targets.front().file, geo);
        return;
    }
    QMenu menu(m_render);
    for (const auto& t : targets)
        menu.addAction(t.tag, this,
                       [this, t, geo] { m_inlineText->open(t.tag, t.file, geo); });
    menu.exec(QCursor::pos());
}

std::function<void(model::Widget*)> MainWindow::graphCommandRefresh() {
    return [this](model::Widget* select) {
        // The blocker keeps the rebuild's selection reset out of
        // onObjectSelected while the views are mid-rebuild.
        const QSignalBlocker block(m_treePanel);
        refreshViews();
        m_treePanel->select(select);
        m_propModel->switchObject(select);
        syncSelectionViews(select);
        m_render->update();
    };
}

model::XdbObject* MainWindow::objectForFile(const fs::path& file) const {
    if (!m_doc->isOpen())
        return nullptr;
    const auto norm = [](const fs::path& p) {
        std::string s = io::pathToUtf8(p.lexically_normal());
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = norm(file);
    model::XdbObject* found = nullptr;
    std::unordered_set<model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || found != nullptr || !seen.insert(obj).second)
            return;
        if (!obj->isIngame && norm(obj->fullPath()) == want) {
            found = obj;
            return;
        }
        obj->collectChildren([&](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(m_doc->root());
    return found;
}

void MainWindow::openAddonFile(const QString& file, int line) {
    if (file.endsWith(QLatin1String(".xdb"), Qt::CaseInsensitive))
        if (model::XdbObject* obj = objectForFile(io::toPath(file))) {
            showDock(m_treeDock);
            m_treePanel->select(obj);
            return;
        }
    // A script of the addon opens in the dock -- and the dock is also where the
    // user is taken when the edited buffer could not be saved on the way: the
    // edit and the reason are there, and an outside editor is not the answer.
    if (file.endsWith(QLatin1String(".lua"), Qt::CaseInsensitive) && m_scriptEditor != nullptr &&
        m_scriptEditor->openFile(io::toPath(file), line) != ScriptEditor::OpenOutcome::NotInAddon) {
        showDock(m_scriptDock);
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(file));
}

// Tools ▸ External Tools: user commands from the Options page. Variables
// expand against the open addon and the current selection; output (both
// streams) lands in the log when the process finishes.
void MainWindow::openOptionsAt(const QString& pageTitle) {
    std::vector<std::pair<QString, QString>> variables;
    for (const MacroExpander::Variable& v : m_macros.variables())
        variables.emplace_back(v.name, v.description);
    SettingsDialog dialog(menuBar(), variables, this);
    if (!pageTitle.isEmpty())
        dialog.showPage(pageTitle);
    connect(&dialog, &SettingsDialog::settingsApplied, this, &MainWindow::applyOptions);
    dialog.exec();
}

void MainWindow::applyOptions() {
    applyWatchSetting();
    m_log->reloadPopupSetting();
    reloadAutosaveSetting();
    rebuildExternalToolsMenu();
    if (m_corpusPanel != nullptr)
        m_corpusPanel->setCorpusDir(
            QSettings().value(QStringLiteral("corpus/dir")).toString().trimmed());
    if (m_scriptEditor != nullptr)
        m_scriptEditor->applyEditorSettings();
    if (m_mcp != nullptr)
        m_mcp->applySettings(); // start, stop or move the port to match the page
    if (m_plugins != nullptr)
        m_plugins->applySettings(); // a plugin switched on or off is reloaded here
}

RenderView::RunScreen runScreenOf(const emu::AddonRuntime& run) {
    return RenderView::RunScreen{.virtualSize =
                                     QSizeF(static_cast<qreal>(run.layout().screenWidth()),
                                            static_cast<qreal>(run.layout().screenHeight())),
                                 .scale = run.layout().pixelScale()};
}

QString MainWindow::systemInformation() const {
    QString version = QCoreApplication::applicationVersion();
    if (version.isEmpty())
        version = tr("(unknown)");
    QStringList lines;
    lines << tr("Allods Addon Studio %1").arg(version)
          << tr("Qt %1 (built against %2)")
                 .arg(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR))
          << tr("OS: %1 (%2, %3)")
                 .arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion(),
                      QSysInfo::currentCpuArchitecture());
    const QString graphics = m_render != nullptr ? m_render->graphicsDescription() : QString();
    if (!graphics.isEmpty())
        lines << tr("Graphics: %1").arg(graphics);
    else
        lines << tr("Graphics: %1 (no device yet)")
                     .arg(QSettings()
                              .value(QStringLiteral("ui/rhiBackend"), QStringLiteral("auto"))
                              .toString());
    const QString server = LspClient::findServer();
    lines << tr("Lua language server: %1")
                 .arg(server.isEmpty() ? tr("not found") : QDir::toNativeSeparators(server));
    const QString gameRoot = QSettings().value(QString::fromLatin1(kGameRootKey)).toString();
    lines << tr("Game resources: %1")
                 .arg(gameRoot.isEmpty() ? tr("not set") : QDir::toNativeSeparators(gameRoot));
    lines << tr("Addon: %1")
                 .arg(m_doc->isOpen()
                          ? QDir::toNativeSeparators(io::toQString(m_doc->project()->location()))
                          : tr("none"));
    lines << tr("Settings: %1").arg(QDir::toNativeSeparators(QSettings().fileName()));
    return lines.join(QLatin1Char('\n'));
}

void MainWindow::showAbout() {
    QString version = QCoreApplication::applicationVersion();
    if (version.isEmpty())
        version = tr("(unknown)");
    QMessageBox box(this);
    box.setWindowTitle(tr("About Allods Addon Studio"));
    box.setTextFormat(Qt::RichText);
    box.setText(tr("<h3>Allods Addon Studio %1 — Qt6 / C++26</h3>"
                   "<p>A native rewrite of the Allods Online UI-addon editor, using "
                   "C++26 static reflection to drive both XDB serialization and the "
                   "property inspector.</p>"
                   "<p>Port © Hersir. Original "
                   "<a href=\"https://github.com/Ootsutsuki22/AOUIEditor\">AOUIEditor</a> "
                   "© Ootsutsuki22 (MIT). Allods Online © Nival / My.Games.</p>"
                   "<p>Version %1, built with Qt %2.</p>")
                    .arg(version, QStringLiteral(QT_VERSION_STR)));
    // "Show Details…" holds what a bug report wants; the button puts it on
    // the clipboard in one go.
    const QString info = systemInformation();
    box.setDetailedText(info);
    const QPushButton* const copy = box.addButton(tr("Copy details"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Ok);
    box.exec();
    if (box.clickedButton() == copy) {
        QApplication::clipboard()->setText(info);
        fading::showText(this, tr("Copied"));
    }
}

void MainWindow::hint(const QString& message, LogLevel level) {
    log(message, level);
    // One slot: a second refusal replaces the first rather than stacking.
    fading::showText(m_dockManager, message, QStringLiteral("hint"));
    constexpr int kHintStatusMs = 8000;
    statusBar()->showMessage(message, kHintStatusMs);
}

void MainWindow::log(const QString& message, LogLevel level, LogCategory category) {
    m_log->append(message, level, category);
}

} // namespace aoui::app
