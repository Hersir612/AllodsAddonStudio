#include "app/Dialogs.h"
#include "app/doc_stats.h"
#include "app/widget_catalog.h"
#include "base/fs_util.h"
#include "io/ascii_names.h"
#include "io/prototypes.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <filesystem>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSplitter>
#include <QTextCursor>
#include <QTextEdit>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace aoui::app {

namespace {

namespace fs = std::filesystem;

// A name + a Browse-for-folder row, returned as a ready widget plus its edits.
QWidget* browseRow(QLineEdit*& edit, QWidget* parent) {
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    edit = new QLineEdit(row);
    auto* browse = new QPushButton(QObject::tr("Browse…"), row);
    layout->addWidget(edit, 1);
    layout->addWidget(browse, 0);
    QObject::connect(browse, &QPushButton::clicked, row, [edit, parent] {
        const QString dir = QFileDialog::getExistingDirectory(parent, QObject::tr("Choose folder"),
                                                              edit->text());
        if (!dir.isEmpty())
            edit->setText(dir);
    });
    return row;
}

// The Allods Online addons folder, read from the Windows install registry key
// (mirrors the C# NewAddonDialog: HKCU\...\Uninstall\{Аллоды Онлайн,gcgame_0.359}
// InstallLocation + data\Mods\Addons). Empty on other platforms / when absent.
QString detectAddonsFolder() {
#ifdef Q_OS_WIN
    for (const QString& app : {QStringLiteral("Аллоды Онлайн"), QStringLiteral("gcgame_0.359")}) {
        const QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\"
                                           "CurrentVersion\\Uninstall\\") +
                                app,
                            QSettings::NativeFormat);
        const QString base = reg.value(QStringLiteral("InstallLocation")).toString();
        if (base.isEmpty())
            continue;
        const QString path = QDir(base).filePath(QStringLiteral("data/Mods/Addons"));
        if (QFileInfo::exists(path))
            return QDir::toNativeSeparators(path);
    }
#endif
    return {};
}

} // namespace

// ---- NewAddonDialog --------------------------------------------------------

NewAddonDialog::NewAddonDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Create addon"));
    auto* root = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    m_name = new QLineEdit(QStringLiteral("MyAddon"), this);
    form->addRow(tr("Addon name:"), m_name);
    QLineEdit* locEdit = nullptr;
    QWidget* loc = browseRow(locEdit, this);
    m_location = locEdit;
    m_location->setText(detectAddonsFolder()); // prefilled on Windows if the game is installed
    form->addRow(tr("Location:"), loc);
    m_emptyForm = new QCheckBox(tr("Add an empty form (WidgetForm)"), this);
    m_emptyForm->setChecked(true);
    form->addRow(QString(), m_emptyForm);
    root->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

QString NewAddonDialog::addonName() const { return m_name->text().trimmed(); }
QString NewAddonDialog::location() const { return m_location->text().trimmed(); }
bool NewAddonDialog::addEmptyForm() const { return m_emptyForm->isChecked(); }

void NewAddonDialog::accept() {
    if (addonName().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Enter an addon name."));
        return;
    }
    std::error_code ec;
    if (location().isEmpty() || !fs::is_directory(io::toPath(location()), ec)) {
        QMessageBox::warning(this, windowTitle(), tr("Choose an existing parent folder."));
        return;
    }
    QDialog::accept();
}

// ---- NewWidgetDialog -------------------------------------------------------

QString NewWidgetDialog::s_lastLocation;

void NewWidgetDialog::forgetLastLocation() { s_lastLocation.clear(); }

NewWidgetDialog::NewWidgetDialog(const QString& defaultDir, QWidget* parent)
    : QDialog(parent), m_types(new QTreeWidget(this)), m_variants(new QListWidget(this)),
      m_desc(new QTextEdit(this)), m_name(new QLineEdit(this)) {
    setWindowTitle(tr("Create widget file"));
    resize(520, 640);
    auto* root = new QVBoxLayout(this);

    m_types->setHeaderHidden(true);
    const auto group = [&](const QString& title, std::span<const std::string_view> types) {
        auto* head = new QTreeWidgetItem(m_types, {title});
        head->setFlags(Qt::ItemIsEnabled); // a non-selectable category header
        for (const std::string_view t : types)
            new QTreeWidgetItem(head, {QString::fromLatin1(t.data(), static_cast<qsizetype>(t.size()))});
        head->setExpanded(true);
    };
    // The quick-add catalog plus the dialog-only WidgetForm (see widget_catalog.h).
    static constexpr auto kDialogWidgetTypes = [] {
        std::array<std::string_view, kQuickAddWidgetTypes.size() + 1> all{"WidgetForm"};
        // std::next and not `begin() + 1`: std::array's iterator IS a pointer.
        std::ranges::copy(kQuickAddWidgetTypes, std::next(all.begin()));
        return all;
    }();
    static constexpr std::array<std::string_view, 6> kResourceTypes = {
        "UIRelatedTexts",  "UIRelatedTextures", "UIRelatedSounds",
        "UIRelatedWidgets", "FMODProject",      "WidgetCss"};
    group(tr("Widgets"), kDialogWidgetTypes);
    group(tr("Resources"), kResourceTypes);

    // Variant picker (catalog templates) + description, side by side under the tree.
    m_variants->setIconSize(QSize(24, 24));
    m_desc->setReadOnly(true);
    auto* pick = new QSplitter(Qt::Horizontal, this);
    pick->addWidget(m_variants);
    pick->addWidget(m_desc);
    pick->setStretchFactor(0, 1);
    pick->setStretchFactor(1, 2);

    auto* split = new QSplitter(Qt::Vertical, this);
    split->addWidget(m_types);
    split->addWidget(pick);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 1);
    root->addWidget(split, 1);

    connect(m_types, &QTreeWidget::currentItemChanged, this, &NewWidgetDialog::reloadVariants);
    connect(m_variants, &QListWidget::currentRowChanged, this,
            [this] { showVariantDescription(); });

    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), m_name);
    QLineEdit* locEdit = nullptr;
    QWidget* loc = browseRow(locEdit, this);
    m_location = locEdit;
    std::error_code lec;
    m_location->setText(!s_lastLocation.isEmpty() &&
                                fs::is_directory(io::toPath(s_lastLocation), lec)
                            ? s_lastLocation
                            : defaultDir);
    form->addRow(tr("Location:"), loc);
    m_prototype = new QCheckBox(tr("Make this widget a prototype (<isPrototype>true</isPrototype>)"),
                                this);
    form->addRow(QString(), m_prototype);
    root->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);

    // Start on the first concrete type so the variant list is populated.
    if (QTreeWidgetItem* first = m_types->topLevelItem(0)->child(0))
        m_types->setCurrentItem(first);
}

QString NewWidgetDialog::widgetType() const {
    const QTreeWidgetItem* item = m_types->currentItem();
    return (item != nullptr && item->parent() != nullptr) ? item->text(0) : QString();
}
QString NewWidgetDialog::widgetName() const { return m_name->text().trimmed(); }
QString NewWidgetDialog::location() const { return m_location->text().trimmed(); }
bool NewWidgetDialog::makePrototype() const { return m_prototype->isChecked(); }

// Rebuild the variant list for the currently-selected type: catalog templates if
// any, else just the blank default ("Empty").
void NewWidgetDialog::reloadVariants() {
    m_variants->clear();
    const QString type = widgetType();
    if (const auto* vars = io::PrototypeCatalog::instance().variantsFor(type)) {
        for (const io::PrototypeVariant& v : *vars) {
            auto* item = new QListWidgetItem(v.name, m_variants);
            const QString icon = io::templateResource(v.icon);
            if (!v.icon.isEmpty() && QFile::exists(icon))
                item->setIcon(QIcon(icon));
        }
    } else if (!type.isEmpty()) {
        new QListWidgetItem(tr("Empty"), m_variants); // no catalog templates for this type
    }
    if (m_variants->count() > 0)
        m_variants->setCurrentRow(0);
    else
        showVariantDescription();
}

void NewWidgetDialog::showVariantDescription() {
    const io::PrototypeVariant v = selectedVariant();
    QString text = v.description;
    if (v.isTemplate())
        text += (text.isEmpty() ? QString() : QStringLiteral("\n\n")) +
                tr("Template files copied into the addon's Widgets/ folder; the new widget "
                   "references %1 as its prototype.")
                    .arg(QFileInfo(QString(v.mainFile).replace(u'\\', u'/')).fileName());
    m_desc->setPlainText(text);
}

io::PrototypeVariant NewWidgetDialog::selectedVariant() const {
    const QString type = widgetType();
    const auto* vars = io::PrototypeCatalog::instance().variantsFor(type);
    if (const int row = m_variants->currentRow(); vars != nullptr && row >= 0 && row < vars->size())
        return vars->at(row);
    io::PrototypeVariant blank; // resource types (or nothing selected): blank default
    blank.name = QStringLiteral("Empty");
    return blank;
}

void NewWidgetDialog::accept() {
    if (widgetType().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Pick a widget type."));
        return;
    }
    if (widgetName().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Enter a name."));
        return;
    }
    if (io::names::hasNonEnglish(widgetName())) {
        // GetChild matches bytes: a non-ASCII name spelled in cp1251 by Lua
        // never equals its UTF-8 XDB spelling, so such names break in-game.
        QMessageBox::warning(this, windowTitle(),
                             tr("“%1” contains non-English characters — the game's Lua "
                                "(ANSI) cannot match them against the XDB (UTF-8). Use an "
                                "ASCII name, e.g. “%2”.")
                                 .arg(widgetName(), io::names::toAsciiName(widgetName())));
        return;
    }
    std::error_code ec;
    if (location().isEmpty() || !fs::is_directory(io::toPath(location()), ec)) {
        QMessageBox::warning(this, windowTitle(), tr("Choose an existing folder."));
        return;
    }
    const fs::path file = io::toPath(location()) /
                          io::toPath(widgetName() + ".(" + widgetType() + ").xdb");
    if (fs::exists(file, ec)) {
        QMessageBox::warning(this, windowTitle(),
                             tr("A file named %1 already exists.")
                                 .arg(io::toQString(file.filename())));
        return;
    }
    s_lastLocation = location();
    QDialog::accept();
}

// ---- GenerateAddonDescDialog -----------------------------------------------

GenerateAddonDescDialog::GenerateAddonDescDialog(const QString& initialFolder, QWidget* parent)
    : QDialog(parent), m_name(new QLineEdit(this)), m_author(new QLineEdit(this)),
      m_version(new QLineEdit(this)), m_apiVersion(new QLineEdit(this)) {
    setWindowTitle(tr("Generate AddonDesc"));
    auto* root = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    // Folder + Browse; choosing a folder fills the name from its basename.
    auto* folderRow = new QWidget(this);
    auto* fl = new QHBoxLayout(folderRow);
    fl->setContentsMargins(0, 0, 0, 0);
    m_folder = new QLineEdit(initialFolder, folderRow);
    auto* browse = new QPushButton(tr("Browse…"), folderRow);
    fl->addWidget(m_folder, 1);
    fl->addWidget(browse, 0);
    form->addRow(tr("Addon folder:"), folderRow);

    form->addRow(tr("Addon name:"), m_name);
    form->addRow(tr("Author:"), m_author);
    form->addRow(tr("Version:"), m_version);
    m_apiVersion->setPlaceholderText(QStringLiteral("-1"));
    form->addRow(tr("API version:"), m_apiVersion);
    root->addLayout(form);

    // Fill the name from the folder basename (initial + on Browse).
    const auto fillName = [this] {
        const QString f = m_folder->text().trimmed();
        if (!f.isEmpty() && m_name->text().trimmed().isEmpty())
            m_name->setText(io::toQString(io::toPath(f).filename()));
    };
    fillName();
    connect(browse, &QPushButton::clicked, this, [this, fillName] {
        const QString dir =
            QFileDialog::getExistingDirectory(this, tr("Choose addon folder"), m_folder->text());
        if (!dir.isEmpty()) {
            m_folder->setText(dir);
            fillName();
        }
    });

    auto* orderBox = new QGroupBox(tr("Script load order (ScriptFileRefs)"), this);
    auto* ol = new QVBoxLayout(orderBox);
    m_sync = new QRadioButton(tr("Keep the existing order — append new .lua, drop missing"), orderBox);
    auto* scratch = new QRadioButton(tr("Rebuild from scratch — sort by path"), orderBox);
    m_sync->setChecked(true);
    ol->addWidget(m_sync);
    ol->addWidget(scratch);
    auto* group = new QButtonGroup(this);
    group->addButton(m_sync);
    group->addButton(scratch);
    root->addWidget(orderBox);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

QString GenerateAddonDescDialog::folder() const { return m_folder->text().trimmed(); }
QString GenerateAddonDescDialog::addonName() const { return m_name->text().trimmed(); }
QString GenerateAddonDescDialog::author() const { return m_author->text().trimmed(); }
QString GenerateAddonDescDialog::version() const { return m_version->text().trimmed(); }
QString GenerateAddonDescDialog::apiVersion() const { return m_apiVersion->text().trimmed(); }
bool GenerateAddonDescDialog::preserveExistingOrder() const { return m_sync->isChecked(); }

void GenerateAddonDescDialog::accept() {
    std::error_code ec;
    if (folder().isEmpty() || !fs::is_directory(io::toPath(folder()), ec)) {
        QMessageBox::warning(this, windowTitle(), tr("Choose an existing addon folder."));
        return;
    }
    if (addonName().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Enter an addon name."));
        return;
    }
    QDialog::accept();
}

// --- unsaved changes, itemized ----------------------------------------------

DiffTextDialog::DiffTextDialog(const QString& title, const QString& unified, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(title);
    constexpr int kWidth = 760;
    constexpr int kHeight = 520;
    resize(kWidth, kHeight);

    auto* view = new QPlainTextEdit(this);
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    // Colour by the first character, the way every diff is read. Written as
    // HTML into the document rather than through a highlighter: the text never
    // changes after this, so a highlighter would be a class to maintain for
    // one paint.
    QString html = QStringLiteral("<pre style='margin:0'>");
    const auto escape = [](const QString& text) { return text.toHtmlEscaped(); };
    for (const QString& line : unified.split(QChar(u'\n'))) {
        QLatin1StringView colour{""};
        if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QLatin1String("+++")))
            colour = QLatin1StringView("#2e7d32");
        else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QLatin1String("---")))
            colour = QLatin1StringView("#c62828");
        else if (line.startsWith(QLatin1String("@@")))
            colour = QLatin1StringView("#0277bd");
        if (colour.isEmpty())
            html += escape(line) + QStringLiteral("\n");
        else
            html += QStringLiteral("<span style='color:%1'>%2</span>\n")
                        .arg(QString(colour), escape(line));
    }
    html += QStringLiteral("</pre>");
    view->appendHtml(html);
    view->moveCursor(QTextCursor::Start);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* box = new QVBoxLayout(this);
    box->addWidget(view, 1);
    box->addWidget(buttons);
}

UnsavedDialog::UnsavedDialog(const std::vector<Item>& items, QWidget* parent,
                             Destination destination)
    : QDialog(parent), m_tree(new QTreeWidget(this)), m_items(items) {
    setWindowTitle(tr("Unsaved changes"));
    constexpr int kWidth = 560;
    constexpr int kHeight = 300;
    resize(kWidth, kHeight);

    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("What"), tr("Changes"), QString()});
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    for (const Item& item : m_items) {
        auto* row = new QTreeWidgetItem(m_tree);
        row->setText(0, item.title);
        row->setText(1, item.detail);
        row->setToolTip(0, item.title);
        row->setToolTip(1, item.detail);
        row->setCheckState(0, Qt::Checked);
        if (destination == Destination::PermanentCopy)
            row->setFlags(row->flags() & ~Qt::ItemIsUserCheckable);
        row->setData(0, Qt::UserRole, item.id);
        if (item.diff.isEmpty())
            continue;
        auto* diff = new QPushButton(tr("Diff"), m_tree);
        const QString title = item.title;
        const QString text = item.diff;
        connect(diff, &QPushButton::clicked, this,
                [this, title, text] { DiffTextDialog(title, text, this).exec(); });
        m_tree->setItemWidget(row, 2, diff);
    }
    auto* const header = m_tree->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->resizeColumnToContents(0);
    m_tree->setColumnWidth(0, std::min(kWidth / 2, m_tree->columnWidth(0)));

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Discard | QDialogButtonBox::Cancel, this);
    auto* const save = buttons->button(QDialogButtonBox::Save);
    save->setText(destination == Destination::PermanentCopy ? tr("Save As…") : tr("Save Checked"));
    connect(m_tree, &QTreeWidget::itemChanged, this,
            [this, save] { save->setEnabled(!checkedIds().isEmpty()); });
    buttons->button(QDialogButtonBox::Discard)->setText(tr("Discard All"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        m_answer = Answer::Save;
        accept();
    });
    connect(buttons->button(QDialogButtonBox::Discard), &QPushButton::clicked, this, [this] {
        m_answer = Answer::Discard;
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, [this] {
        m_answer = Answer::Cancel;
        reject();
    });

    auto* box = new QVBoxLayout(this);
    auto* const prompt = new QLabel(destination == Destination::PermanentCopy
                                        ? tr("This archive is open in a temporary folder. Save a "
                                             "permanent copy to keep all changes.")
                                        : tr("These changes are not written yet:"),
                                    this);
    prompt->setWordWrap(true);
    box->addWidget(prompt);
    box->addWidget(m_tree, 1);
    box->addWidget(buttons);
}

DocumentStatsDialog::DocumentStatsDialog(const stats::DocumentStats& counted, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Document Statistics"));
    resize(560, 480);

    auto* tree = new QTreeWidget(this);
    tree->setColumnCount(2);
    tree->setHeaderLabels({tr("What"), tr("Count")});
    tree->setRootIsDecorated(true);
    tree->setUniformRowHeights(true);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    const auto row = [](QTreeWidgetItem* parentItem, const QString& what, int count) {
        auto* item = new QTreeWidgetItem(parentItem, {what, QString::number(count)});
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        return item;
    };
    const auto topRow = [&](const QString& what, int count) {
        auto* item = new QTreeWidgetItem(tree, {what, QString::number(count)});
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        return item;
    };

    // "On the form" and "in all" are two different counts on purpose (see
    // doc_stats.h): a widget file that exists but is placed nowhere is in the
    // second and not the first, and the labels have to say so or the numbers
    // read as a contradiction.
    topRow(tr("Widgets on the form"), counted.widgets);
    topRow(tr("Objects in the document"), counted.objects);
    topRow(tr("Deepest nesting"), counted.maxDepth);
    topRow(tr("Widgets without a name"), counted.unnamed);
    topRow(tr("Widgets from a prototype"), counted.fromPrototype);

    QTreeWidgetItem* classes =
        topRow(tr("Objects by class"), static_cast<int>(counted.byClass.size()));
    for (const stats::ClassCount& c : counted.byClass)
        row(classes, c.type, c.count);
    classes->setExpanded(true);

    QTreeWidgetItem* dupes =
        topRow(tr("Names used more than once"), static_cast<int>(counted.duplicateNames.size()));
    for (const stats::DuplicateName& d : counted.duplicateNames) {
        QTreeWidgetItem* item = row(dupes, d.name, d.count);
        item->setForeground(0, QColor(200, 80, 60));
    }
    dupes->setExpanded(!counted.duplicateNames.empty());

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* box = new QVBoxLayout(this);
    box->addWidget(tree, 1);
    box->addWidget(buttons);
}

QStringList UnsavedDialog::checkedIds() const {
    QStringList ids;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        if (const QTreeWidgetItem* row = m_tree->topLevelItem(i); row->checkState(0) == Qt::Checked)
            ids << row->data(0, Qt::UserRole).toString();
    return ids;
}

} // namespace aoui::app
