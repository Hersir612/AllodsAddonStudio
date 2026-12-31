#include "app/SettingsDialog.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QBrush>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "app/AddonFileWatch.h"
#include "app/McpService.h"
#include "app/PluginService.h"
#include "app/game_root.h"
#include "app/pak_session.h"
#include "app/settings_util.h"
#include "app/snippets.h"
#include "app/theme.h"
#include "app/todo_scan.h"
#include "mcp/tool_catalog.h"
#include "plugin/capability.h"
#include "plugin/plugin_scan.h"
#include "plugin/plugin_spec.h"

namespace aoui::app {

namespace {

constexpr auto kShortcutsGroup = "shortcuts";
constexpr auto kToolsArray = "externalTools";

// Every triggerable action of the menu bar with its display path.
struct ActionRow {
    QString path{};
    QString text{};
    QAction* action = nullptr;
};

[[nodiscard]] std::vector<ActionRow> collectActions(const QMenuBar* bar) {
    std::vector<ActionRow> rows;
    const auto walk = [&](this auto&& self, const QList<QAction*>& actions,
                          const QString& path) -> void {
        for (QAction* action : actions) {
            if (action->isSeparator())
                continue;
            QString text = action->text();
            text.remove(QLatin1Char('&'));
            if (text.isEmpty())
                continue;
            if (const QMenu* menu = action->menu()) {
                self(menu->actions(),
                     path.isEmpty() ? text : path + QLatin1Char('/') + text);
                continue;
            }
            rows.push_back({.path = path, .text = text, .action = action});
        }
    };
    walk(bar->actions(), {});
    return rows;
}

[[nodiscard]] QLabel* explanation(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    return label;
}

// CodeEdit claims Ctrl+D in ShortcutOverride before the window shortcut
// map runs. The script action and canvas action can therefore coexist.
[[nodiscard]] QString conflictKey(const QTreeWidgetItem& item) {
    QString seq = item.text(1);
    if (item.data(1, Qt::UserRole + 1).toInt() == Qt::WidgetWithChildrenShortcut &&
        QKeySequence(seq, QKeySequence::NativeText) == QKeySequence(Qt::CTRL | Qt::Key_D))
        seq.prepend(QStringLiteral("widget/"));
    return seq;
}

void markConflicts(const QTreeWidget& tree) {
    QHash<QString, int> counts;
    for (int i = 0; i < tree.topLevelItemCount(); ++i)
        counts[conflictKey(*tree.topLevelItem(i))]++;
    const QColor danger = colorSchemeOf(tree.palette()) == Qt::ColorScheme::Dark
                              ? QColor(255, 139, 135)
                              : QColor(183, 28, 28);
    for (int i = 0; i < tree.topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree.topLevelItem(i);
        const bool clash = !item->text(1).isEmpty() && counts.value(conflictKey(*item)) > 1;
        // An unset brush follows the live theme, including a change while the dialog is open.
        item->setForeground(1, clash ? QBrush(danger) : QBrush());
    }
}

// Plugin and external-tool actions can be destroyed on every Apply. Only
// values cross that boundary, never the action or its position in the menu.
void reloadShortcuts(QTreeWidget& tree, const QMenuBar& menuBar) {
    const QString selected = tree.currentItem() == nullptr
                                 ? QString()
                                 : tree.currentItem()->data(0, Qt::UserRole).toString();
    const int scroll = tree.verticalScrollBar()->value();
    tree.clear();
    for (const ActionRow& row : collectActions(&menuBar)) {
        const QString key = shortcutSettingsKey(row.path, row.text);
        const QString shortcut = row.action->shortcut().toString(QKeySequence::NativeText);
        auto* item = new QTreeWidgetItem(&tree, {row.path + QLatin1Char('/') + row.text, shortcut});
        item->setData(0, Qt::UserRole, key);
        item->setData(1, Qt::UserRole, shortcut);
        item->setData(1, Qt::UserRole + 1, static_cast<int>(row.action->shortcutContext()));
        if (key == selected)
            tree.setCurrentItem(item);
    }
    markConflicts(tree);
    tree.verticalScrollBar()->setValue(scroll);
}

} // namespace

QString savedRhiBackend() {
    const QString api =
        QSettings().value(QStringLiteral("ui/rhiBackend"), QStringLiteral("auto")).toString();
    return api == QLatin1String("gl") ? QStringLiteral("opengl") : api;
}

QString shortcutSettingsKey(const QString& menuPath, const QString& text) {
    QString clean = text;
    clean.remove(QLatin1Char('&'));
    return QLatin1String(kShortcutsGroup) + QLatin1Char('/') + menuPath +
           QLatin1Char('/') + clean;
}

// The bar is taken as mutable because this rewrites the shortcuts of its
// actions; Qt hands those out through a const bar all the same
// (см. docs/guideline-exceptions.md#22).
// NOLINTNEXTLINE(misc-const-correctness)
void applyShortcutOverrides(QMenuBar* menuBar) {
    const QSettings settings;
    for (const ActionRow& row : collectActions(menuBar)) {
        const QString key = shortcutSettingsKey(row.path, row.text);
        if (settings.contains(key))
            row.action->setShortcut(
                QKeySequence(settings.value(key).toString(), QKeySequence::PortableText));
    }
}

std::vector<ExternalTool> loadExternalTools() {
    std::vector<ExternalTool> tools;
    QSettings settings;
    const int n = settings.beginReadArray(kToolsArray);
    for (int i = 0; i < n; ++i) {
        settings.setArrayIndex(i);
        tools.push_back({.name = settings.value(QStringLiteral("name")).toString(),
                         .program = settings.value(QStringLiteral("program")).toString(),
                         .arguments = settings.value(QStringLiteral("arguments")).toString(),
                         .workingDir = settings.value(QStringLiteral("workingDir")).toString()});
    }
    settings.endArray();
    return tools;
}

void saveExternalTools(const std::vector<ExternalTool>& tools) {
    QSettings settings;
    settings.remove(kToolsArray);
    settings.beginWriteArray(kToolsArray, static_cast<int>(tools.size()));
    // The array index is the tool's position, so it comes out of the walk.
    for (const auto& [i, tool] : std::views::enumerate(tools)) {
        settings.setArrayIndex(static_cast<int>(i));
        settings.setValue(QStringLiteral("name"), tool.name);
        settings.setValue(QStringLiteral("program"), tool.program);
        settings.setValue(QStringLiteral("arguments"), tool.arguments);
        settings.setValue(QStringLiteral("workingDir"), tool.workingDir);
    }
    settings.endArray();
}

// --- dialog -------------------------------------------------------------

std::vector<SettingsDialog::PageSpec> SettingsDialog::pageSpecs() {
    return {{.title = tr("General"), .build = &SettingsDialog::buildGeneralPage},
            {.title = tr("Keyboard"), .build = &SettingsDialog::buildShortcutsPage},
            {.title = tr("Editor"), .build = &SettingsDialog::buildEditorPage},
            {.title = tr("Game data"), .build = &SettingsDialog::buildGameDataPage},
            {.title = tr("Emulator"), .build = &SettingsDialog::buildEmulatorPage},
            {.title = tr("MCP server"), .build = &SettingsDialog::buildMcpPage},
            {.title = tr("Plugins"), .build = &SettingsDialog::buildPluginsPage},
            {.title = tr("External Tools"), .build = &SettingsDialog::buildToolsPage},
            {.title = tr("Snippets"), .build = &SettingsDialog::buildSnippetsPage}};
}

QStringList SettingsDialog::pageTitles() {
    QStringList titles;
    for (const PageSpec& spec : pageSpecs())
        titles.push_back(spec.title);
    return titles;
}

SettingsDialog::SettingsDialog(QMenuBar* menuBar,
                               std::vector<std::pair<QString, QString>> variables, QWidget* parent)
    : QDialog(parent), m_menuBar(menuBar), m_search(new QLineEdit(this)),
      m_categories(new QListWidget(this)), m_stack(new QStackedWidget(this)),
      m_variables(std::move(variables)) {
    setWindowTitle(tr("Options"));
    constexpr QSize kPreferredSize(880, 560);
    const QScreen* const monitor = parent != nullptr ? parent->screen() : screen();
    resize(monitor == nullptr
               ? kPreferredSize
               : kPreferredSize.boundedTo(monitor->availableGeometry().size() * 0.9));

    m_search->setPlaceholderText(tr("Search settings…"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &SettingsDialog::refilter);

    connect(m_categories, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0)
            m_stack->setCurrentIndex(m_categories->item(row)->data(Qt::UserRole).toInt());
    });

    for (const PageSpec& spec : pageSpecs()) {
        Page page{.title = spec.title};
        page.widget = (this->*spec.build)(page);
        addPage(std::move(page));
    }
    // Leave room for a scroll bar even before the categories become scrollable.
    const int categoryWidth = m_categories->sizeHintForColumn(0) + 2 * m_categories->frameWidth() +
                              style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    m_categories->setFixedWidth(std::max(categoryWidth, m_search->sizeHint().width()));
    auto* noMatches =
        new QLabel(tr("No matching settings. Clear the search to see all pages."), m_stack);
    noMatches->setAlignment(Qt::AlignCenter);
    noMatches->setWordWrap(true);
    m_stack->addWidget(noMatches);
    m_categories->setCurrentRow(0);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        applyAll();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &SettingsDialog::applyAll);

    auto* left = new QVBoxLayout;
    left->addWidget(m_search);
    left->addWidget(m_categories, 1);
    auto* top = new QHBoxLayout;
    top->addLayout(left);
    top->addWidget(m_stack, 1);
    auto* box = new QVBoxLayout(this);
    box->addLayout(top, 1);
    box->addWidget(buttons);
}

void SettingsDialog::showPage(const QString& title) {
    for (int i = 0; i < m_categories->count(); ++i)
        if (m_categories->item(i)->text() == title) {
            m_categories->setCurrentRow(i);
            return;
        }
}

void SettingsDialog::addPage(Page page) {
    // A wide or tall page may scroll independently. The category list and
    // confirmation buttons always stay within the dialog.
    auto* scroll = new QScrollArea(m_stack);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(page.widget);
    auto* item = new QListWidgetItem(page.title, m_categories);
    item->setData(Qt::UserRole, m_stack->addWidget(scroll));
    m_pages.push_back(std::move(page));
}

void SettingsDialog::applyAll() {
    for (const Page& page : m_pages)
        if (page.apply)
            page.apply();
    emit settingsApplied();
    // The host has finished rebuilding its menus. Pick up additions, removals
    // and replacements, then repaint conflict colours for the current palette.
    if (m_menuBar) {
        applyShortcutOverrides(m_menuBar);
        reloadShortcuts(*m_shortcuts, *m_menuBar);
    }
}

void SettingsDialog::refilter(const QString& needle) {
    const QString n = needle.trimmed().toLower();
    int firstVisible = -1;
    // addPage() appends to the page list and to the category list in one step,
    // so a position names a row of each; walking the pages is what says that.
    for (const auto& [index, page] : std::views::enumerate(m_pages)) {
        const auto i = static_cast<int>(index);
        QListWidgetItem* item = m_categories->item(i);
        if (item == nullptr)
            continue;
        const bool matches = n.isEmpty() || page.title.toLower().contains(n) ||
                             std::ranges::any_of(page.keywords, [&](const QString& k) {
                                 return k.contains(n);
                             });
        item->setHidden(!matches);
        if (matches && firstVisible < 0)
            firstVisible = i;
    }
    if (firstVisible < 0) {
        m_categories->setCurrentRow(-1);
        m_stack->setCurrentIndex(m_stack->count() - 1); // no-match message
    } else if (m_categories->currentItem() == nullptr || m_categories->currentItem()->isHidden()) {
        m_categories->setCurrentRow(firstVisible);
    }
}

QWidget* SettingsDialog::buildGeneralPage(Page& page) {
    page.keywords = {tr("language").toLower(),   QStringLiteral("язык"),
                     QStringLiteral("lsp"),      QStringLiteral("lua"),
                     tr("theme").toLower(),      QStringLiteral("тема"),
                     tr("reload").toLower(),     QStringLiteral("перезагрузка"),
                     QStringLiteral("autosave"), QStringLiteral("автосохранение"),
                     tr("draft").toLower(),      QStringLiteral("черновик"),
                     QStringLiteral("watch"),    QStringLiteral("графика"),
                     QStringLiteral("output"),   QStringLiteral("вывод"),
                     tr("warnings").toLower(),   QStringLiteral("предупреждения"),
                     QStringLiteral("backend"),  QStringLiteral("d3d11"),
                     QStringLiteral("opengl"),   QStringLiteral("vulkan")};

    auto* widget = new QWidget(this);
    auto* form = new QFormLayout(widget);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const QSettings settings;

    auto* language = new QComboBox(widget);
    language->addItem(tr("System"), QString());
    language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    const QString curLang = settings.value(QStringLiteral("ui/language")).toString();
    language->setCurrentIndex(std::max(0, language->findData(curLang)));
    form->addRow(tr("Language (restart):"), language);

    auto* theme = new QComboBox(widget);
    for (const ThemeSpec& spec : availableThemes())
        theme->addItem(spec.name, spec.id);
    theme->setCurrentIndex(std::max(0, theme->findData(savedThemeId())));
    form->addRow(tr("Theme:"), theme);

    auto* watch = new QCheckBox(tr("Offer to reload when addon files change on disk"), widget);
    watch->setChecked(watchFilesSetting());
    form->addRow(watch);

    auto* reloadQuiet =
        new QCheckBox(tr("Reload without asking when there are no unsaved edits"), widget);
    reloadQuiet->setChecked(
        settings.value(QStringLiteral("files/reloadUnmodified"), false).toBool());
    form->addRow(reloadQuiet);

    auto* reopen = new QCheckBox(tr("Reopen the last addon on start"), widget);
    reopen->setChecked(settings.value(QStringLiteral("files/reopenLastAddon"), true).toBool());
    reopen->setToolTip(tr("Along with the script that was open in it and the line the caret "
                          "stood on"));
    form->addRow(reopen);

    // Autosave: the draft of unsaved work (app/autosave.h). Two controls, one
    // question -- whether the editor writes a draft, and how often.
    auto* autosave = new QCheckBox(tr("Keep a draft of unsaved changes"), widget);
    autosave->setChecked(settings.value(QStringLiteral("files/autosave"), true).toBool());
    autosave->setToolTip(tr("Written outside the addon; offered back the next time it is "
                            "opened, if the editor went away with something unsaved"));
    form->addRow(autosave);

    constexpr int kAutosaveDefaultMinutes = 5;
    constexpr int kAutosaveMaxMinutes = 120;
    auto* autosaveEvery = new QSpinBox(widget);
    autosaveEvery->setRange(1, kAutosaveMaxMinutes);
    autosaveEvery->setSuffix(tr(" min"));
    autosaveEvery->setValue(
        settings.value(QStringLiteral("files/autosaveMinutes"), kAutosaveDefaultMinutes).toInt());
    autosaveEvery->setEnabled(autosave->isChecked());
    connect(autosave, &QCheckBox::toggled, autosaveEvery, &QSpinBox::setEnabled);
    form->addRow(tr("Draft interval:"), autosaveEvery);

    auto* popup = new QComboBox(widget);
    popup->addItem(tr("Never"), QStringLiteral("never"));
    popup->addItem(tr("Always"), QStringLiteral("always"));
    popup->addItem(tr("On the first error of a run"), QStringLiteral("firstError"));
    popup->setCurrentIndex(std::max(
        0,
        popup->findData(
            settings.value(QStringLiteral("output/popup"), QStringLiteral("never")).toString())));
    form->addRow(tr("Open the Output panel on an error:"), popup);

    // Every "Don't show again" at once: the strips come back until dismissed anew.
    auto* resetWarnings = new QPushButton(tr("Reset all warnings"), widget);
    resetWarnings->setToolTip(
        tr("Show again every notification that was dismissed with \"Don't show again\""));
    resetWarnings->setEnabled(
        !settings.value(QStringLiteral("infobar/suppressed")).toStringList().isEmpty());
    connect(resetWarnings, &QPushButton::clicked, this, [resetWarnings] {
        QSettings().remove(QStringLiteral("infobar/suppressed"));
        resetWarnings->setEnabled(false);
    });
    form->addRow(resetWarnings);

    auto* luaServer = new QLineEdit(widget);
    luaServer->setPlaceholderText(tr("auto-detect (lua-language-server in PATH)"));
    luaServer->setText(settings.value(QStringLiteral("lsp/luaServer")).toString());
    form->addRow(tr("Lua language server:"), luaServer);

    auto* inlayHints = new QCheckBox(
        tr("Inlay hints in the script editor (parameter names, types)"), widget);
    inlayHints->setChecked(
        settings.value(QStringLiteral("lsp/inlayHints"), true).toBool());
    form->addRow(inlayHints);

    auto* backend = new QComboBox(widget);
    for (const auto& [label, value] : std::initializer_list<std::pair<QString, QString>>{
             {tr("Automatic"), QStringLiteral("auto")},
             {QStringLiteral("OpenGL"), QStringLiteral("opengl")},
             {QStringLiteral("Vulkan"), QStringLiteral("vulkan")},
             {QStringLiteral("Direct3D 11"), QStringLiteral("d3d11")},
             {QStringLiteral("Direct3D 12"), QStringLiteral("d3d12")}})
        backend->addItem(label, value);
    backend->setCurrentIndex(std::max(0, backend->findData(savedRhiBackend())));
    form->addRow(tr("Graphics backend (restart):"), backend);

    page.apply = [language, theme, watch, reloadQuiet, reopen, autosave, autosaveEvery, popup,
                  backend, luaServer, inlayHints] {
        QSettings s;
        s.setValue(QStringLiteral("ui/language"), language->currentData().toString());
        const QString themeId = theme->currentData().toString();
        if (themeId != savedThemeId()) {
            s.setValue(QStringLiteral("ui/theme"), themeId);
            applyThemeById(themeId);
        }
        s.setValue(kWatchFilesKey, watch->isChecked());
        s.setValue(QStringLiteral("files/reloadUnmodified"), reloadQuiet->isChecked());
        s.setValue(QStringLiteral("files/reopenLastAddon"), reopen->isChecked());
        s.setValue(QStringLiteral("files/autosave"), autosave->isChecked());
        s.setValue(QStringLiteral("files/autosaveMinutes"), autosaveEvery->value());
        s.setValue(QStringLiteral("output/popup"), popup->currentData().toString());
        s.setValue(QStringLiteral("ui/rhiBackend"), backend->currentData().toString());
        s.setValue(QStringLiteral("lsp/luaServer"), luaServer->text().trimmed());
        s.setValue(QStringLiteral("lsp/inlayHints"), inlayHints->isChecked());
    };
    return widget;
}

// The emulator's one setting so far: where the client's common scripts live.
// They belong to the game (an MIT editor cannot ship them), and without them a
// run only has the native layer -- which is enough for a script that talks to
// the API directly, but not for anything built on TWidget.
// Where the game's own resources live: the folder an addon's "/Mods/..."
// references resolve against, and the tree the client's shared scripts sit in.
// What the script editor SHOWS. Nothing here changes what a file contains --
// the toggles are about reading it, and each one is off in the widget until
// this page pushes it in (ScriptEditor::applyEditorSettings).
QWidget* SettingsDialog::buildEditorPage(Page& page) {
    page.keywords = {
        QStringLiteral("editor"),    QStringLiteral("редактор"), QStringLiteral("whitespace"),
        QStringLiteral("пробелы"),   QStringLiteral("margin"),   QStringLiteral("поле"),
        QStringLiteral("zoom"),      QStringLiteral("масштаб"),  QStringLiteral("camel"),
        QStringLiteral("camelcase"), QStringLiteral("font"),     QStringLiteral("шрифт"),
        QStringLiteral("line"),      QStringLiteral("строка")};

    auto* widget = new QWidget(this);
    auto* form = new QFormLayout(widget);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const QSettings settings;

    auto* currentLine = new QCheckBox(tr("Highlight the line the caret is on"), widget);
    currentLine->setChecked(
        settings.value(QStringLiteral("editor/highlightCurrentLine"), true).toBool());
    form->addRow(currentLine);

    auto* changed = new QCheckBox(tr("Mark changed lines in the gutter"), widget);
    changed->setChecked(settings.value(QStringLiteral("editor/showChangedLines"), true).toBool());
    changed->setToolTip(tr("Amber while the change is unsaved, green once it is written out"));
    form->addRow(changed);

    auto* whitespace = new QCheckBox(tr("Show tabs and spaces"), widget);
    whitespace->setChecked(settings.value(QStringLiteral("editor/showWhitespace"), false).toBool());
    form->addRow(whitespace);

    auto* camel = new QCheckBox(tr("Ctrl+Left/Right stop inside identifiers"), widget);
    camel->setChecked(settings.value(QStringLiteral("editor/camelCase"), true).toBool());
    camel->setToolTip(tr("GetChildChecked is three words, snake_case_x is three, v2Name is two"));
    form->addRow(camel);

    // The margin is one number where 0 means "no line", but a person thinks in
    // two decisions -- so the page asks them as two and stores the one.
    const int storedMargin = settings.value(QStringLiteral("editor/rightMargin"), 0).toInt();
    constexpr int kDefaultMarginColumn = 100;
    auto* marginRow = new QHBoxLayout;
    auto* marginOn = new QCheckBox(tr("Right margin at column"), widget);
    marginOn->setChecked(storedMargin > 0);
    auto* marginAt = new QSpinBox(widget);
    marginAt->setRange(20, 400);
    marginAt->setValue(storedMargin > 0 ? storedMargin : kDefaultMarginColumn);
    marginAt->setEnabled(marginOn->isChecked());
    connect(marginOn, &QCheckBox::toggled, marginAt, &QSpinBox::setEnabled);
    marginRow->addWidget(marginOn);
    marginRow->addWidget(marginAt);
    marginRow->addStretch(1);
    form->addRow(marginRow);

    auto* zoom = new QSpinBox(widget);
    zoom->setRange(-6, 16);
    zoom->setValue(settings.value(QStringLiteral("editor/fontDelta"), 0).toInt());
    zoom->setToolTip(tr("Also Ctrl+wheel, Ctrl+= / Ctrl+- / Ctrl+0 in the editor itself"));
    form->addRow(tr("Font size, points off the default:"), zoom);

    auto* todoWords = new QLineEdit(widget);
    todoWords->setText(
        settings.value(QStringLiteral("editor/todoKeywords"), todo::defaultKeywords())
            .toStringList()
            .join(QStringLiteral(", ")));
    todoWords->setPlaceholderText(tr("empty — do not scan"));
    todoWords->setToolTip(
        tr("Words the scripts are scanned for, inside comments only; the hits land in "
           "Problems under the TODO category"));
    form->addRow(tr("Note keywords:"), todoWords);

    page.apply = [currentLine, changed, whitespace, camel, marginOn, marginAt, zoom, todoWords] {
        QSettings s;
        s.setValue(QStringLiteral("editor/highlightCurrentLine"), currentLine->isChecked());
        s.setValue(QStringLiteral("editor/showChangedLines"), changed->isChecked());
        s.setValue(QStringLiteral("editor/showWhitespace"), whitespace->isChecked());
        s.setValue(QStringLiteral("editor/camelCase"), camel->isChecked());
        s.setValue(QStringLiteral("editor/rightMargin"),
                   marginOn->isChecked() ? marginAt->value() : 0);
        s.setValue(QStringLiteral("editor/fontDelta"), zoom->value());
        QStringList words;
        for (const QString& word : todoWords->text().split(u',', Qt::SkipEmptyParts))
            if (const QString bare = word.trimmed(); !bare.isEmpty())
                words << bare;
        s.setValue(QStringLiteral("editor/todoKeywords"), words);
    };
    return widget;
}

QWidget* SettingsDialog::buildGameDataPage(Page& page) {
    page.keywords = {QStringLiteral("game"),      QStringLiteral("игра"),
                     QStringLiteral("resources"), QStringLiteral("ресурсы"),
                     QStringLiteral("ingame"),    QStringLiteral("mods"),
                     QStringLiteral("client"),    QStringLiteral("клиент"),
                     QStringLiteral("stock"),     QStringLiteral("стоковые"),
                     QStringLiteral("textures"),  QStringLiteral("текстуры"),
                     QStringLiteral("pak"),       QStringLiteral("пак"),
                     QStringLiteral("packs"),     QStringLiteral("пакеты"),
                     QStringLiteral("archive"),   QStringLiteral("архив")};

    auto* widget = new QWidget(this);
    auto* form = new QFormLayout(widget);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const QSettings settings;

    auto* row = new QHBoxLayout;
    auto* dir = new QLineEdit(widget);
    dir->setPlaceholderText(tr("auto-detect (a Mods or SampleCommon folder above the addon)"));
    dir->setText(settings.value(QString::fromLatin1(kGameRootKey)).toString());
    row->addWidget(dir, 1);
    auto* browse = new QPushButton(tr("Browse…"), widget);
    connect(browse, &QPushButton::clicked, this, [this, dir] {
        const QString chosen =
            QFileDialog::getExistingDirectory(this, tr("Game resources folder"), dir->text());
        if (!chosen.isEmpty())
            dir->setText(chosen);
    });
    row->addWidget(browse);
    form->addRow(tr("Game resources folder:"), row);
    form->addRow(
        explanation(tr("The folder an addon's \"/Mods/…\" references point into: the game's data "
                       "folder (the one holding Mods/), or the official sample package, which is "
                       "the content of that Mods folder. Without it, widgets built on the client's "
                       "own layers and prototypes load with those references missing. Reopen the "
                       "addon after changing this."),
                    widget));

    auto* packsRow = new QHBoxLayout;
    auto* packs = new QLineEdit(widget);
    packs->setPlaceholderText(tr("auto-detect (Packs/ under the folder above)"));
    packs->setText(settings.value(QString::fromLatin1(kPacksDirKey)).toString());
    packsRow->addWidget(packs, 1);
    auto* browsePacks = new QPushButton(tr("Browse…"), widget);
    connect(browsePacks, &QPushButton::clicked, this, [this, packs] {
        const QString chosen =
            QFileDialog::getExistingDirectory(this, tr("Game .pak folder"), packs->text());
        if (!chosen.isEmpty())
            packs->setText(chosen);
    });
    packsRow->addWidget(browsePacks);
    auto* rebuild = new QPushButton(tr("Rebuild index"), widget);
    rebuild->setToolTip(tr("Forget the cached directory of every pak and read them again"));
    connect(rebuild, &QPushButton::clicked, this, [] { resetPakIndex(); });
    packsRow->addWidget(rebuild);
    form->addRow(tr("Game .pak folder:"), packsRow);
    form->addRow(explanation(
        tr("Where the client keeps its resource archives — normally Packs/ inside the "
           "folder above. The Game Paks panel browses them: stock textures, scripts and "
           "sounds, extractable into an addon. Note that paks carry no descriptors, so a "
           "texture's size and format are recovered from the pixels rather than read."),
        widget));

    auto* usePaks = new QCheckBox(
        tr("Resolve stock \"/Interface/…\" references out of the paks"), widget);
    usePaks->setChecked(settings.value(QString::fromLatin1(kUsePaksKey), true).toBool());
    usePaks->setToolTip(
        tr("The client keeps most of its interface inside .pak archives, so a reference "
           "to a stock texture matches no loose file. With this on, the editor reads it "
           "out of the pak and reconstructs the descriptor the game strips. Turn it off "
           "to see exactly what a bare addon folder sees. Reopen the addon after changing "
           "this."));
    form->addRow(usePaks);

    page.apply = [dir, packs, usePaks] {
        QSettings s;
        s.setValue(QString::fromLatin1(kGameRootKey), dir->text().trimmed());
        s.setValue(QString::fromLatin1(kPacksDirKey), packs->text().trimmed());
        s.setValue(QString::fromLatin1(kUsePaksKey), usePaks->isChecked());
        // The packs folder may have moved; the next look rebuilds.
        resetPakIndex();
    };
    return widget;
}

QWidget* SettingsDialog::buildEmulatorPage(Page& page) {
    page.keywords = {
        QStringLiteral("emulator"),     QStringLiteral("эмулятор"), QStringLiteral("fixture"),
        QStringLiteral("фикстура"),     QStringLiteral("world"),    QStringLiteral("мир"),
        QStringLiteral("lua"),          QStringLiteral("scripts"),  QStringLiteral("скрипты"),
        QStringLiteral("samplecommon"), QStringLiteral("run"),      QStringLiteral("запуск"),
        QStringLiteral("corpus"),       QStringLiteral("корпус"),   QStringLiteral("ticks"),
        QStringLiteral("тики")};

    auto* widget = new QWidget(this);
    auto* form = new QFormLayout(widget);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const QSettings settings;

    auto* row = new QHBoxLayout;
    auto* dir = new QLineEdit(widget);
    dir->setPlaceholderText(tr("from the game resources folder, or auto-detected"));
    dir->setText(settings.value(QStringLiteral("emu/commonScriptsDir")).toString());
    row->addWidget(dir, 1);
    auto* browse = new QPushButton(tr("Browse…"), widget);
    connect(browse, &QPushButton::clicked, this, [this, dir] {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, tr("Client common scripts (SampleCommon)"), dir->text());
        if (!chosen.isEmpty())
            dir->setText(chosen);
    });
    row->addWidget(browse);
    form->addRow(tr("Common scripts folder:"), row);
    form->addRow(
        explanation(tr("The folder holding CoreScripts/ and Scripts/ from the client's own UI "
                       "(shipped as SampleCommon with the official addon samples). Left empty, "
                       "a run looks for one next to the addon; without it only the native API "
                       "layer is available."),
                    widget));

    auto* fixtureRow = new QHBoxLayout;
    auto* fixture = new QLineEdit(widget);
    fixture->setPlaceholderText(tr("the world shipped with the editor"));
    fixture->setText(settings.value(QStringLiteral("emu/worldFixture")).toString());
    fixtureRow->addWidget(fixture, 1);
    auto* browseFixture = new QPushButton(tr("Browse…"), widget);
    connect(browseFixture, &QPushButton::clicked, this, [this, fixture] {
        const QString chosen = QFileDialog::getOpenFileName(
            this, tr("World fixture"), fixture->text(), tr("JSON files (*.json)"));
        if (!chosen.isEmpty())
            fixture->setText(chosen);
    });
    fixtureRow->addWidget(browseFixture);
    form->addRow(tr("World fixture:"), fixtureRow);
    form->addRow(explanation(
        tr("A JSON file describing the situation a run happens in: the avatar, its target, "
           "the zone and the group. Copy the built-in one to start from "
           "(resources/emu/world_default.json in the sources)."),
        widget));

    // Where the Corpus dock looks for addons to run. Its own setting rather
    // than a guess off the open addon's parent: the corpus is a checkout kept
    // somewhere on purpose, and pointing the panel at whatever folder today's
    // addon happens to live in would run the neighbours by accident.
    auto* corpusRow = new QHBoxLayout;
    auto* corpus = new QLineEdit(widget);
    corpus->setPlaceholderText(tr("a folder of addon folders; empty leaves the dock idle"));
    corpus->setText(settings.value(QStringLiteral("corpus/dir")).toString());
    corpusRow->addWidget(corpus, 1);
    auto* browseCorpus = new QPushButton(tr("Browse…"), widget);
    connect(browseCorpus, &QPushButton::clicked, this, [this, corpus] {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, tr("Folder of addons for the Corpus dock"), corpus->text());
        if (!chosen.isEmpty())
            corpus->setText(chosen);
    });
    corpusRow->addWidget(browseCorpus);
    form->addRow(tr("Corpus folder:"), corpusRow);

    constexpr int kCorpusTicksDefault = 120;
    constexpr int kCorpusTicksMax = 100000;
    auto* ticks = new QSpinBox(widget);
    ticks->setRange(1, kCorpusTicksMax);
    ticks->setValue(settings.value(QStringLiteral("corpus/ticks"), kCorpusTicksDefault).toInt());
    ticks->setToolTip(tr("How long each corpus run is given. 120 is what the project's own "
                         "gate uses; a raid run needs 2400."));
    form->addRow(tr("Corpus run length (ticks):"), ticks);

    page.apply = [dir, fixture, corpus, ticks] {
        QSettings s;
        s.setValue(QStringLiteral("corpus/dir"), corpus->text().trimmed());
        s.setValue(QStringLiteral("corpus/ticks"), ticks->value());
        s.setValue(QStringLiteral("emu/commonScriptsDir"), dir->text().trimmed());
        s.setValue(QStringLiteral("emu/worldFixture"), fixture->text().trimmed());
    };
    return widget;
}

// The MCP server: whether an agent may drive this editor, on which port, with
// which secret, and how far it may reach.
//
// The connection line is on the page for a reason. Everything else here is a
// switch a person can guess at; the URL with the token in it is the one thing
// they cannot, and a feature nobody can connect to is a feature nobody has.
QWidget* SettingsDialog::buildMcpPage(Page& page) {
    page.keywords = {QStringLiteral("mcp"),    QStringLiteral("agent"), QStringLiteral("агент"),
                     QStringLiteral("claude"), QStringLiteral("token"), QStringLiteral("токен"),
                     QStringLiteral("port"),   QStringLiteral("порт"),  QStringLiteral("server"),
                     QStringLiteral("сервер")};

    auto* widget = new QWidget(this);
    auto* box = new QVBoxLayout(widget);
    const QSettings settings;

    auto* enabled = new QCheckBox(tr("Let an agent drive this editor"), widget);
    enabled->setChecked(settings.value(McpService::kEnabledKey, false).toBool());
    box->addWidget(enabled);
    box->addWidget(
        explanation(tr("The editor answers MCP on 127.0.0.1 only, and only with the token below. "
                       "Off by default: an editor every local process can steer is a decision, not "
                       "a default."),
                    widget));

    auto* form = new QFormLayout;
    auto* port = new QSpinBox(widget);
    port->setRange(1, 65535);
    port->setValue(McpService::configuredPort());
    form->addRow(tr("Port:"), port);

    auto* tokenRow = new QHBoxLayout;
    auto* token = new QLineEdit(McpService::token(), widget);
    token->setReadOnly(true);
    tokenRow->addWidget(token, 1);
    auto* copy = new QPushButton(tr("Copy"), widget);
    tokenRow->addWidget(copy);
    auto* renew = new QPushButton(tr("New token"), widget);
    tokenRow->addWidget(renew);
    form->addRow(tr("Token:"), tokenRow);
    box->addLayout(form);

    auto* connectLine = new QLineEdit(widget);
    connectLine->setReadOnly(true);
    const auto describe = [](int chosen, const QString& secret) {
        return QStringLiteral("claude mcp add --transport http aoui "
                              "http://127.0.0.1:%1/mcp --header \"Authorization: Bearer %2\"")
            .arg(chosen)
            .arg(secret);
    };
    connectLine->setText(describe(port->value(), token->text()));
    connect(port, &QSpinBox::valueChanged, connectLine, [connectLine, describe, token](int now) {
        connectLine->setText(describe(now, token->text()));
    });
    auto* connectRow = new QHBoxLayout;
    connectRow->addWidget(connectLine, 1);
    auto* copyLine = new QPushButton(tr("Copy"), widget);
    connectRow->addWidget(copyLine);
    box->addWidget(new QLabel(tr("How an agent connects:"), widget));
    box->addLayout(connectRow);

    connect(copy, &QPushButton::clicked, this,
            [token] { QGuiApplication::clipboard()->setText(token->text()); });
    connect(copyLine, &QPushButton::clicked, this,
            [connectLine] { QGuiApplication::clipboard()->setText(connectLine->text()); });
    connect(renew, &QPushButton::clicked, this, [token, connectLine, port, describe] {
        McpService::mintToken();
        token->setText(McpService::token());
        connectLine->setText(describe(port->value(), token->text()));
    });

    auto* writes = new QCheckBox(tr("Let it change the addon (add, delete, rename, save)"), widget);
    writes->setChecked(settings.value(McpService::kAllowWritesKey, false).toBool());
    box->addWidget(writes);
    box->addWidget(
        explanation(tr("Off, the tools that edit are not offered at all rather than refused — an "
                       "agent never sees a door it may not open. Every edit goes on the same undo "
                       "stack as your own."),
                    widget));

    // One row per tool, so a person can switch off exactly the one they do not
    // want offered. The idea is Qt Creator's tool table; the descriptions are
    // the catalog's own, which is what the agent reads too.
    auto* tools = new QTreeWidget(widget);
    tools->setColumnCount(2);
    tools->setHeaderLabels({tr("Tool"), tr("What it does")});
    tools->setRootIsDecorated(false);
    for (const mcp::ToolSpec& spec : mcp::toolCatalog()) {
        auto* row = new QTreeWidgetItem(tools);
        row->setText(0, QString(spec.name));
        row->setText(1, QString(spec.summary));
        row->setCheckState(
            0, settings.value(QString(McpService::kToolPrefix) + QString(spec.name), true).toBool()
                   ? Qt::Checked
                   : Qt::Unchecked);
    }
    tools->resizeColumnToContents(0);
    box->addWidget(new QLabel(tr("Tools offered:"), widget));
    box->addWidget(tools, 1);

    page.apply = [enabled, port, writes, tools] {
        QSettings s;
        s.setValue(McpService::kEnabledKey, enabled->isChecked());
        s.setValue(McpService::kPortKey, port->value());
        s.setValue(McpService::kAllowWritesKey, writes->isChecked());
        for (int at = 0; at < tools->topLevelItemCount(); ++at) {
            const QTreeWidgetItem* row = tools->topLevelItem(at);
            s.setValue(QString(McpService::kToolPrefix) + row->text(0),
                       row->checkState(0) == Qt::Checked);
        }
    };
    return widget;
}

QWidget* SettingsDialog::buildShortcutsPage(Page& page) {
    page.keywords = {tr("shortcut").toLower(), QStringLiteral("шорткат"),
                     QStringLiteral("hotkey"), QStringLiteral("клавиш"),
                     QStringLiteral("бинд")};

    auto* widget = new QWidget(this);
    auto* box = new QVBoxLayout(widget);
    auto* tree = new QTreeWidget(widget);
    tree->setColumnCount(2);
    tree->setHeaderLabels({tr("Command"), tr("Shortcut")});
    tree->setRootIsDecorated(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    m_shortcuts = tree;
    if (m_menuBar)
        reloadShortcuts(*m_shortcuts, *m_menuBar);

    auto* editRow = new QHBoxLayout;
    auto* edit = new QKeySequenceEdit(widget);
    edit->setClearButtonEnabled(true);
    auto* clear = new QPushButton(tr("Clear"), widget);
    editRow->addWidget(new QLabel(tr("Shortcut:"), widget));
    editRow->addWidget(edit, 1);
    editRow->addWidget(clear);

    connect(tree, &QTreeWidget::currentItemChanged, widget,
            [edit](QTreeWidgetItem* current, QTreeWidgetItem*) {
                const QSignalBlocker block(edit);
                edit->setKeySequence(current == nullptr
                                         ? QKeySequence()
                                         : QKeySequence(current->text(1),
                                                        QKeySequence::NativeText));
            });
    const auto setCurrent = [tree](const QKeySequence& seq) {
        QTreeWidgetItem* item = tree->currentItem();
        if (item == nullptr)
            return;
        item->setText(1, seq.toString(QKeySequence::NativeText));
        markConflicts(*tree);
    };
    connect(edit, &QKeySequenceEdit::keySequenceChanged, widget, setCurrent);
    connect(clear, &QPushButton::clicked, edit, &QKeySequenceEdit::clear);

    box->addWidget(tree, 1);
    box->addLayout(editRow);
    box->addWidget(explanation(tr("Overrides follow the UI language; switching languages keeps the "
                                  "defaults until re-bound."),
                               widget));

    page.apply = [tree] {
        QSettings settings;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            const QTreeWidgetItem* item = tree->topLevelItem(i);
            if (item->text(1) == item->data(1, Qt::UserRole).toString())
                continue; // unchanged: don't turn a default into an override
            const QKeySequence seq(item->text(1), QKeySequence::NativeText);
            settings.setValue(item->data(0, Qt::UserRole).toString(),
                              seq.toString(QKeySequence::PortableText));
        }
    };
    return widget;
}

QWidget* SettingsDialog::buildPluginsPage(Page& page) {
    page.keywords = {QStringLiteral("plugin"),    QStringLiteral("плагин"),
                     QStringLiteral("extension"), QStringLiteral("расширение"),
                     QStringLiteral("lua"),       QStringLiteral("макрос"),
                     QStringLiteral("macro")};

    auto* widget = new QWidget(this);
    auto* box = new QVBoxLayout(widget);
    const QSettings settings;

    auto* enabled = new QCheckBox(tr("Load plugins"), widget);
    enabled->setChecked(settings.value(PluginService::kEnabledKey, true).toBool());
    box->addWidget(enabled);
    box->addWidget(explanation(
        tr("A plugin is a folder with a name.lua inside it. It gets the same five Lua "
           "libraries an addon gets — there is no io, no os, no package and no debug — and it "
           "reads and writes files only inside its own folder and the open addon. Everything "
           "else below is switched off until you switch it on."),
        widget));

    const QString root = PluginService::defaultRoot();
    auto* folderRow = new QHBoxLayout;
    auto* folder = new QLineEdit(settings.value(PluginService::kRootKey, root).toString(), widget);
    folderRow->addWidget(folder, 1);
    auto* browse = new QPushButton(tr("Browse…"), widget);
    folderRow->addWidget(browse);
    auto* open = new QPushButton(tr("Open folder"), widget);
    folderRow->addWidget(open);
    auto* form = new QFormLayout;
    form->addRow(tr("Plugins folder:"), folderRow);
    box->addLayout(form);

    connect(browse, &QPushButton::clicked, this, [this, folder] {
        const QString chosen =
            QFileDialog::getExistingDirectory(this, tr("Plugins folder"), folder->text());
        if (!chosen.isEmpty())
            folder->setText(chosen);
    });
    connect(open, &QPushButton::clicked, this, [folder] {
        QDir().mkpath(folder->text()); // a folder nobody has made yet is the usual case
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder->text()));
    });

    // What is on disk right now, read the same way the editor reads it. The
    // table is a picture of the folder, not of the loaded set: a plugin that
    // failed to load still has a row, and its row is where you switch it off.
    auto* table = new QTreeWidget(widget);
    table->setRootIsDecorated(false);
    table->setColumnCount(5);
    table->setHeaderLabels({tr("Plugin"), tr("Version"), tr("On"), tr("May change the addon"),
                            tr("May reach other files")});
    const plugin::ScanResult found = plugin::scanPlugins(folder->text());
    const auto grantBox = [widget](plugin::Grant now) {
        auto* combo = new QComboBox(widget);
        combo->addItem(SettingsDialog::tr("Ask"), QString(plugin::grantKey(plugin::Grant::Ask)));
        combo->addItem(SettingsDialog::tr("Allow"),
                       QString(plugin::grantKey(plugin::Grant::Allow)));
        combo->addItem(SettingsDialog::tr("Deny"), QString(plugin::grantKey(plugin::Grant::Deny)));
        combo->setCurrentIndex(combo->findData(QString(plugin::grantKey(now))));
        return combo;
    };
    struct Row {
        QString id;
        QTreeWidgetItem* item = nullptr;
        QComboBox* write = nullptr;
        QComboBox* files = nullptr;
    };
    const auto rows = std::make_shared<std::vector<Row>>();
    for (const plugin::PluginSpec& spec : found.ordered) {
        auto* item = new QTreeWidgetItem(table);
        item->setText(0, spec.name.isEmpty() ? spec.id : spec.name);
        item->setToolTip(0, spec.description.isEmpty() ? spec.dir : spec.description);
        item->setText(1, spec.version);
        const QString key =
            QString(PluginService::kPluginPrefix) + spec.id + QStringLiteral("/enabled");
        const bool on = settings.value(key, !spec.disabledByDefault).toBool();
        item->setCheckState(2, on ? Qt::Checked : Qt::Unchecked);
        auto* write = grantBox(plugin::grantFromKey(
            settings
                .value(QString(PluginService::kPluginPrefix) + spec.id + QStringLiteral("/cap/") +
                       QString(plugin::capabilityKey(plugin::Capability::DocumentWrite)))
                .toString()));
        auto* files = grantBox(plugin::grantFromKey(
            settings
                .value(QString(PluginService::kPluginPrefix) + spec.id + QStringLiteral("/cap/") +
                       QString(plugin::capabilityKey(plugin::Capability::FilesOutsideOwn)))
                .toString()));
        table->setItemWidget(item, 3, write);
        table->setItemWidget(item, 4, files);
        rows->push_back({.id = spec.id, .item = item, .write = write, .files = files});
    }
    for (const plugin::ScanProblem& problem : found.problems) {
        auto* item = new QTreeWidgetItem(table);
        item->setText(0, problem.message);
        item->setToolTip(0, problem.where);
        item->setForeground(0, QBrush(QColor(0xc6, 0x28, 0x28)));
        item->setFirstColumnSpanned(true);
    }
    for (int column = 0; column < table->columnCount(); ++column)
        table->resizeColumnToContents(column);
    box->addWidget(table, 1);
    box->addWidget(explanation(
        tr("The folder is re-read when you press OK or Apply. A plugin that keeps failing is "
           "switched off after three aborted calls and says so in the Output dock; "
           "aas --no-plugins starts without any of them."),
        widget));

    page.apply = [enabled, folder, rows] {
        QSettings write;
        setValueWithDefault(write, QString(PluginService::kEnabledKey), enabled->isChecked(), true);
        setValueWithDefault(write, QString(PluginService::kRootKey), folder->text(),
                            PluginService::defaultRoot());
        for (const Row& row : *rows) {
            write.setValue(QString(PluginService::kPluginPrefix) + row.id +
                               QStringLiteral("/enabled"),
                           row.item->checkState(2) == Qt::Checked);
            write.setValue(QString(PluginService::kPluginPrefix) + row.id +
                               QStringLiteral("/cap/") +
                               QString(plugin::capabilityKey(plugin::Capability::DocumentWrite)),
                           row.write->currentData().toString());
            write.setValue(QString(PluginService::kPluginPrefix) + row.id +
                               QStringLiteral("/cap/") +
                               QString(plugin::capabilityKey(plugin::Capability::FilesOutsideOwn)),
                           row.files->currentData().toString());
        }
    };
    return widget;
}

QWidget* SettingsDialog::buildToolsPage(Page& page) {
    page.keywords = {tr("tool").toLower(),     QStringLiteral("инструмент"),
                     QStringLiteral("команда"), QStringLiteral("запуск"),
                     QStringLiteral("process")};

    auto* widget = new QWidget(this);
    auto* box = new QVBoxLayout(widget);
    auto* list = new QListWidget(widget);
    auto* name = new QLineEdit(widget);
    auto* program = new QLineEdit(widget);
    auto* args = new QLineEdit(widget);
    args->setPlaceholderText(QStringLiteral("%{addonDir} %{addonDesc} %{selectedFile}"));
    auto* workDir = new QLineEdit(widget);

    // The %{} chooser: a menu of the window's variables with descriptions,
    // inserting into the arguments field at the cursor.
    auto* varsBtn = new QToolButton(widget);
    varsBtn->setText(QStringLiteral("%{}"));
    varsBtn->setToolTip(tr("Insert a variable"));
    varsBtn->setPopupMode(QToolButton::InstantPopup);
    auto* varsMenu = new QMenu(varsBtn);
    varsBtn->setMenu(varsMenu);
    for (const auto& [varName, varHint] : m_variables) {
        const QAction* a = varsMenu->addAction(QStringLiteral("%{%1} — %2").arg(varName, varHint));
        connect(a, &QAction::triggered, widget,
                [args, varName] { args->insert(QStringLiteral("%{") + varName + u'}'); });
    }

    const auto tools = std::make_shared<std::vector<ExternalTool>>(loadExternalTools());
    const auto refill = [list, tools] {
        list->clear();
        for (const ExternalTool& tool : *tools)
            list->addItem(tool.name.isEmpty() ? tr("(unnamed)") : tool.name);
    };
    refill();

    connect(list, &QListWidget::currentRowChanged, widget,
            [tools, name, program, args, workDir](int row) {
                if (row < 0 || std::cmp_greater_equal(row, tools->size()))
                    return;
                // The line above is the bound.
                const ExternalTool& tool =
                    std::span{*tools}.subspan(static_cast<std::size_t>(row)).front();
                name->setText(tool.name);
                program->setText(tool.program);
                args->setText(tool.arguments);
                workDir->setText(tool.workingDir);
            });
    const auto storeCurrent = [list, tools, name, program, args, workDir] {
        const int row = list->currentRow();
        if (row < 0 || std::cmp_greater_equal(row, tools->size()))
            return;
        // The line above is the bound.
        std::span{*tools}.subspan(static_cast<std::size_t>(row)).front() = {
            .name = name->text(),
            .program = program->text(),
            .arguments = args->text(),
            .workingDir = workDir->text()};
        list->item(row)->setText(name->text().isEmpty() ? tr("(unnamed)") : name->text());
    };
    for (const QLineEdit* field : {name, program, args, workDir})
        connect(field, &QLineEdit::editingFinished, widget, storeCurrent);

    auto* addBtn = new QPushButton(tr("Add"), widget);
    auto* removeBtn = new QPushButton(tr("Remove"), widget);
    connect(addBtn, &QPushButton::clicked, widget, [tools, list, refill] {
        tools->push_back({.name = tr("New tool")});
        refill();
        list->setCurrentRow(static_cast<int>(tools->size()) - 1);
    });
    connect(removeBtn, &QPushButton::clicked, widget, [tools, list, refill] {
        const int row = list->currentRow();
        if (row >= 0 && std::cmp_less(row, tools->size())) {
            tools->erase(tools->begin() + row);
            refill();
        }
    });

    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), name);
    form->addRow(tr("Program:"), program);
    auto* argsRow = new QHBoxLayout;
    argsRow->addWidget(args, 1);
    argsRow->addWidget(varsBtn);
    form->addRow(tr("Arguments:"), argsRow);
    form->addRow(tr("Working dir:"), workDir);
    auto* btnRow = new QHBoxLayout;
    btnRow->addWidget(addBtn);
    btnRow->addWidget(removeBtn);
    btnRow->addStretch(1);

    box->addWidget(list, 1);
    box->addLayout(form);
    box->addLayout(btnRow);
    box->addWidget(explanation(
        tr("Variables expand when the tool runs; output lands in the Output log."), widget));

    page.apply = [tools, storeCurrent] {
        storeCurrent();
        saveExternalTools(*tools);
    };
    return widget;
}

QWidget* SettingsDialog::buildSnippetsPage(Page& page) {
    page.keywords = {tr("snippet").toLower(), QStringLiteral("сниппет"),
                     QStringLiteral("шаблон"), QStringLiteral("tab"),
                     QStringLiteral("placeholder")};

    auto* widget = new QWidget(this);
    auto* box = new QVBoxLayout(widget);
    auto* list = new QListWidget(widget);
    auto* keyword = new QLineEdit(widget);
    auto* body = new QPlainTextEdit(widget);
    body->setTabChangesFocus(false);
    QFont mono(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::TypeWriter);
    body->setFont(mono);

    const auto defs =
        std::make_shared<std::vector<snippets::SnippetDef>>(snippets::loadUserSnippets());
    const auto refill = [list, defs] {
        list->clear();
        for (const snippets::SnippetDef& def : *defs)
            list->addItem(def.keyword.isEmpty() ? tr("(no keyword)") : def.keyword);
    };
    refill();

    connect(list, &QListWidget::currentRowChanged, widget,
            [defs, keyword, body](int row) {
                if (row < 0 || std::cmp_greater_equal(row, defs->size()))
                    return;
                // The line above is the bound.
                const snippets::SnippetDef& def =
                    std::span{*defs}.subspan(static_cast<std::size_t>(row)).front();
                keyword->setText(def.keyword);
                body->setPlainText(def.body);
            });
    const auto storeCurrent = [list, defs, keyword, body] {
        const int row = list->currentRow();
        if (row < 0 || std::cmp_greater_equal(row, defs->size()))
            return;
        // The line above is the bound.
        std::span{*defs}.subspan(static_cast<std::size_t>(row)).front() = {
            .keyword = keyword->text().trimmed(), .body = body->toPlainText()};
        list->item(row)->setText(keyword->text().trimmed().isEmpty()
                                     ? tr("(no keyword)")
                                     : keyword->text().trimmed());
    };
    connect(keyword, &QLineEdit::editingFinished, widget, storeCurrent);
    connect(body, &QPlainTextEdit::textChanged, widget, storeCurrent);

    auto* addBtn = new QPushButton(tr("Add"), widget);
    auto* removeBtn = new QPushButton(tr("Remove"), widget);
    connect(addBtn, &QPushButton::clicked, widget, [defs, list, refill] {
        defs->push_back({.keyword = tr("keyword"),
                         .body = QStringLiteral("$1$0")});
        refill();
        list->setCurrentRow(static_cast<int>(defs->size()) - 1);
    });
    connect(removeBtn, &QPushButton::clicked, widget, [defs, list, refill] {
        const int row = list->currentRow();
        if (row >= 0 && std::cmp_less(row, defs->size())) {
            defs->erase(defs->begin() + row);
            refill();
        }
    });

    QStringList builtinNames;
    for (const snippets::SnippetDef& def : snippets::builtinSnippets())
        builtinNames << def.keyword;

    auto* form = new QFormLayout;
    form->addRow(tr("Keyword:"), keyword);
    form->addRow(tr("Body:"), body);
    auto* btnRow = new QHBoxLayout;
    btnRow->addWidget(addBtn);
    btnRow->addWidget(removeBtn);
    btnRow->addStretch(1);

    box->addWidget(list, 1);
    box->addLayout(form);
    box->addLayout(btnRow);
    auto* hint = new QLabel(
        tr("Tab after the keyword expands the body. $1…$9 are Tab stops (equal "
           "numbers type together), ${1:default} pre-fills, $0 is the exit. "
           "Built-ins (%1) are overridden by an entry with the same keyword.")
            .arg(builtinNames.join(QStringLiteral(", "))),
        widget);
    hint->setWordWrap(true);
    box->addWidget(hint);

    page.apply = [defs, storeCurrent] {
        storeCurrent();
        std::vector<snippets::SnippetDef> keep;
        for (const snippets::SnippetDef& def : *defs)
            if (!def.keyword.isEmpty())
                keep.push_back(def);
        snippets::saveUserSnippets(keep);
    };
    return widget;
}

} // namespace aoui::app
