#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QStringList>

class QLineEdit;
class QListWidget;
class QMenuBar;
class QStackedWidget;
class QTreeWidget;

namespace aoui::app {

// Tools ▸ Options: a searchable settings dialog (Qt Creator's pattern in
// miniature). Categories on the left, pages on the right; the search field
// hides categories whose title/keywords don't match. Pages: General (language,
// theme, watcher, graphics backend), Keyboard (per-action shortcut overrides
// with conflict marking), Editor (what the script view shows: current line,
// change bars, whitespace, right margin, camel-case, zoom),
// Game data (where the client's resources live),
// Emulator (which common scripts and world fixture a run uses)
// and External Tools (user commands with %{...} vars).
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    // `menuBar` feeds the Keyboard page (every action, by menu path);
    // `variables` (name, description) feed the External Tools %{} chooser.
    explicit SettingsDialog(QMenuBar* menuBar,
                            std::vector<std::pair<QString, QString>> variables,
                            QWidget* parent = nullptr);

    // Translated once by the same page definitions both the dialog and locator use.
    [[nodiscard]] static QStringList pageTitles();

    // Open on the page with this title (the locator's "Options: …" entries).
    void showPage(const QString& title);

signals:
    // Emitted on OK/Apply after the pages wrote their QSettings: the window
    // re-applies shortcut overrides and rebuilds the external-tools menu.
    void settingsApplied();

private:
    struct Page {
        QString title{};
        QStringList keywords{}; // searchable, lowercase
        QWidget* widget = nullptr;
        std::function<void()> apply{};
    };

    struct PageSpec {
        QString title{};
        QWidget* (SettingsDialog::*build)(Page&) = nullptr;
    };
    [[nodiscard]] static std::vector<PageSpec> pageSpecs();

    void addPage(Page page);
    void applyAll();
    void refilter(const QString& needle);

    QWidget* buildGeneralPage(Page& page);
    QWidget* buildShortcutsPage(Page& page);
    QWidget* buildEditorPage(Page& page);
    QWidget* buildGameDataPage(Page& page);
    QWidget* buildEmulatorPage(Page& page);
    QWidget* buildMcpPage(Page& page);
    QWidget* buildPluginsPage(Page& page);
    QWidget* buildToolsPage(Page& page);
    QWidget* buildSnippetsPage(Page& page);

    QPointer<QMenuBar> m_menuBar;
    QTreeWidget* m_shortcuts = nullptr;
    QLineEdit* m_search = nullptr;
    QListWidget* m_categories = nullptr;
    QStackedWidget* m_stack = nullptr;
    std::vector<Page> m_pages;
    std::vector<std::pair<QString, QString>> m_variables; // %{} chooser content
};

// Read the backend selected in either the menu or Options, including the
// shorter OpenGL spelling used by earlier versions of the dialog.
[[nodiscard]] QString savedRhiBackend();

// The stable-ish id the shortcut overrides are stored under: the action's
// menu path with accelerators stripped ("Tools/Validate Addon"). NB the ids
// follow the UI language — switching languages parks old overrides.
[[nodiscard]] QString shortcutSettingsKey(const QString& menuPath, const QString& text);

// Apply the persisted shortcut overrides onto a live menu bar (startup and
// after the dialog applies).
void applyShortcutOverrides(QMenuBar* menuBar);

// One user-defined external tool (Tools ▸ External Tools).
struct ExternalTool {
    QString name{};
    QString program{};
    QString arguments{};  // %{addonDir} / %{addonDesc} / %{selectedFile} expand
    QString workingDir{}; // may be empty or contain the same variables
};
[[nodiscard]] std::vector<ExternalTool> loadExternalTools();
void saveExternalTools(const std::vector<ExternalTool>& tools);

} // namespace aoui::app
