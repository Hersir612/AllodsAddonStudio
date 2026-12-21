#include "app/addon_tools.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QIODevice>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QUndoStack>
#include <QVBoxLayout>

#include "app/AddonDocument.h"
#include "app/graph_commands.h"
#include "app/path_util.h"
#include "base/fs_util.h"
#include "io/project.h"
#include "io/prototypes.h"
#include "model/registry.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::app {
namespace {

[[nodiscard]] bool validName(const QString& name) {
    static const QRegularExpression safe(QStringLiteral("^[a-zA-Z_][a-zA-Z_0-9]*$"));
    return safe.match(name).hasMatch();
}

struct Part {
    QString suffix;
    QString type;
    QString style;
    float x, y, width, height;
};

[[nodiscard]] QString repeatedParts(QWidget* window, const QString& base, qsizetype choice,
                                    std::vector<Part>& parts) {
    constexpr int table = 3, list = 4, menu = 5, tabs = 6, grid = 7;
    const auto title = QObject::tr("Generate %1").arg(base);
    bool ok = false;
    const int rows = choice == tabs
                         ? 1
                         : QInputDialog::getInt(window, title,
                                                choice == list ? QObject::tr("Visible rows")
                                                               : QObject::tr("Rows"),
                                                5, 1, 50, 1, &ok);
    if (!ok && choice != tabs)
        return {};
    const int columns =
        choice == table || choice == tabs || choice == grid
            ? QInputDialog::getInt(window, title, QObject::tr("Columns"), 3, 1, 12, 1, &ok)
            : 1;
    if (!ok)
        return {};
    const int cellWidth = choice == grid ? 54 : columns == 1 ? 220 : 124;
    const int cellHeight = choice == grid ? 54 : 40;
    const bool header = choice == table || choice == menu;
    parts.front().width = static_cast<float>(24 + cellWidth * columns);
    parts.front().height = static_cast<float>(24 + cellHeight * (rows + (header ? 1 : 0)));
    QString lua = QStringLiteral("local root = mainForm:GetChildChecked('%1', true)\n"
                                 "local items = {}\n"
                                 "local function label(w, s) w:SetVal('button_label', "
                                 "userMods.ToWString(tostring(s))) end\n")
                      .arg(base);
    const auto add = [&](const QString& id, int row, int column) {
        parts.push_back({.suffix = id,
                         .type = "WidgetButton",
                         .style = "ButtonRegular2",
                         .x = static_cast<float>(12 + column * cellWidth),
                         .y = static_cast<float>(12 + row * cellHeight),
                         .width = static_cast<float>(cellWidth - 2),
                         .height = static_cast<float>(cellHeight - 2)});
        lua += QStringLiteral("items.%1 = root:GetChildChecked('%2%1', false)\n"
                              "label(items.%1, '%1')\n")
                   .arg(id, base);
    };
    if (header)
        for (int c = 0; c < columns; ++c)
            add(choice == menu ? QStringLiteral("Toggle") : QStringLiteral("Header%1").arg(c + 1),
                0, c);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c) {
            const int index = r * columns + c + 1;
            const auto id = choice == table  ? QStringLiteral("Row%1Col%2").arg(r + 1).arg(c + 1)
                            : choice == list ? QStringLiteral("Row%1").arg(index)
                            : choice == grid ? QStringLiteral("Slot%1").arg(index)
                            : choice == tabs ? QStringLiteral("Tab%1").arg(index)
                                             : QStringLiteral("Option%1").arg(index);
            add(id, r + (header ? 1 : 0), c);
        }
    if (choice == list)
        lua += QStringLiteral(R"(
local data, first = {}, 1
local function scroll(delta)
    first = math.max(1, math.min(first + delta, #data - %1 + 1))
    for i = 1, %1 do
        local row, value = items["Row" .. i], data[first + i - 1]
        row:Show(value ~= nil)
        if value ~= nil then label(row, value) end
    end
end
local function setRows(values) data = values first = 1 scroll(0) end
common.RegisterReactionHandler(function() scroll(-1) end, "%2Up")
common.RegisterReactionHandler(function() scroll(1) end, "%2Down")
-- Call setRows(values) whenever the data changes.
)")
                   .arg(rows)
                   .arg(base);
    if (choice == menu)
        lua += QStringLiteral(R"(
local open = false
local function expand(value)
    open = value
    for i = 1, %1 do items["Option" .. i]:Show(open) end
end
expand(false)
common.RegisterReactionHandler(function() expand(not open) end, "%2Toggle")
for i = 1, %1 do
    common.RegisterReactionHandler(function()
        label(items.Toggle, i)
        expand(false)
    end, "%2Option" .. i)
end
)")
                   .arg(rows)
                   .arg(base);
    if (choice == tabs)
        lua += QStringLiteral(R"(
local function selectTab(index)
    for i = 1, %1 do items["Tab" .. i]:Enable(i ~= index) end
    -- Show the page for index here.
end
for i = 1, %1 do
    common.RegisterReactionHandler(function() selectTab(i) end, "%2Tab" .. i)
end
selectTab(1)
)")
                   .arg(columns)
                   .arg(base);
    return lua;
}

// Widgets share many template files. Check each destination exactly once,
// including existing styles the author may have customized. Only missing files
// belong to this operation and may be removed on a failed install.
[[nodiscard]] std::expected<void, QString>
installStyles(AddonDocument& doc, const std::filesystem::path& dir, const QSet<QString>& files,
              const std::vector<std::unique_ptr<model::XdbObject>>& objects) {
    struct PendingFile {
        QString path;
        QByteArray bytes;
        bool created = false;
    };
    std::vector<PendingFile> pending;
    for (const auto& file : files) {
        QFile resource(io::templateResource(file));
        if (!resource.open(QIODevice::ReadOnly))
            return std::unexpected(resource.errorString());
        auto bytes = resource.readAll();
        if (resource.error() != QFile::NoError)
            return std::unexpected(resource.errorString());
        const auto path =
            io::resolveCaseInsensitive(dir / io::toPath(QString(file).replace(u'\\', u'/')));
        QFile existing(io::toQString(path));
        if (existing.exists()) {
            if (!existing.open(QIODevice::ReadOnly) || existing.size() != bytes.size() ||
                existing.readAll() != bytes || existing.error() != QFile::NoError)
                return std::unexpected(QObject::tr("Already exists: %1").arg(existing.fileName()));
            continue;
        }
        if (doc.fileTaken(path))
            return std::unexpected(QObject::tr("Already exists: %1").arg(existing.fileName()));
        pending.push_back({.path = existing.fileName(), .bytes = std::move(bytes)});
    }

    auto rollback = qScopeGuard([&pending] {
        for (const auto& file : pending)
            if (file.created)
                static_cast<void>(QFile::remove(file.path)); // best effort on error
    });
    for (auto& file : pending) {
        QFile out(file.path);
        if (!QDir().mkpath(QFileInfo(out).absolutePath()))
            return std::unexpected(QObject::tr("Cannot load style %1").arg(file.path));
        // NewOnly also protects a file created since the preflight check.
        if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return std::unexpected(out.errorString());
        file.created = true;
        if (out.write(file.bytes) != file.bytes.size() || !out.flush())
            return std::unexpected(out.errorString());
    }
    for (const auto& object : objects) {
        auto& prototype = object->Header.Prototype;
        prototype.target = doc.loadInto(io::Project::resolveFull(dir, prototype.href));
        if (!prototype.target)
            return std::unexpected(
                QObject::tr("Cannot load style %1").arg(QString::fromStdString(prototype.href)));
    }
    rollback.dismiss();
    return {};
}

void showScaffold(QWidget* window, const QString& lua) {
    QDialog dialog(window);
    dialog.setWindowTitle(QObject::tr("Lua component scaffold"));
    QVBoxLayout layout(&dialog);
    QPlainTextEdit editor(lua);
    editor.setReadOnly(true);
    layout.addWidget(&editor);
    QPushButton copy(QObject::tr("Copy Lua"));
    QObject::connect(&copy, &QPushButton::clicked, &dialog, [&] {
        editor.selectAll();
        editor.copy();
    });
    layout.addWidget(&copy);
    dialog.resize(720, 460);
    dialog.exec();
}

using Icons = std::vector<model::UITextureResource>;
using Groups = std::vector<model::UIRelatedTexturesGroup>;

class EditIcons final : public QUndoCommand {
public:
    EditIcons(model::UIAddon& addon, model::UIRelatedTextures& table, Groups groups, Icons icons,
              std::function<void(model::Widget*)> refresh)
        : QUndoCommand(QObject::tr("edit texture group")), addon_(addon), table_(table),
          groups_(std::move(groups)), icons_(std::move(icons)), refresh_(std::move(refresh)) {}

    void redo() override {
        addon_.texturesGroups.swap(groups_);
        table_.Items.swap(icons_);
        refresh_(dynamic_cast<model::Widget*>(addon_.Form.target));
    }
    void undo() override { redo(); }

private:
    model::UIAddon& addon_;
    model::UIRelatedTextures& table_;
    Groups groups_;
    Icons icons_;
    std::function<void(model::Widget*)> refresh_;
};

} // namespace

void generateComponent(QWidget* window, AddonDocument& doc, model::Widget& parent, QUndoStack& undo,
                       std::function<void(model::Widget*)> refresh) {
    const auto title = QObject::tr("Generate styled component");
    const QStringList choices{QObject::tr("Confirmation dialog"),
                              QObject::tr("Settings row"),
                              QObject::tr("Search panel"),
                              QObject::tr("Table with headers"),
                              QObject::tr("Scrollable list"),
                              QObject::tr("Dropdown menu"),
                              QObject::tr("Tab bar"),
                              QObject::tr("Slot grid")};
    const auto choice = choices.indexOf(
        QInputDialog::getItem(window, title, QObject::tr("Component"), choices, 0, false));
    if (choice < 0)
        return;
    const auto base = QInputDialog::getText(window, title, QObject::tr("Component name"));
    if (base.isEmpty())
        return;
    const auto dir = widgetsDirOf(doc.root()->directory);
    const auto fail = [&](const QString& why) { QMessageBox::warning(window, title, why); };
    if (!validName(base)) {
        fail(QObject::tr("Use an ASCII identifier."));
        return;
    }

    QString scaffold;
    std::vector<Part> parts{
        {.suffix = {},
         .type = QStringLiteral("WidgetPanel"),
         .style = choice == 0 ? QStringLiteral("MsgBoxShaded") : QStringLiteral("ContentFrame"),
         .x = 20,
         .y = 20,
         .width = 360,
         .height = choice == 0 ? 160.F : 76.F}};
    if (choice >= 3) {
        scaffold = repeatedParts(window, base, choice, parts);
        if (scaffold.isEmpty())
            return;
    } else if (choice == 0) {
        parts.push_back({.suffix = QStringLiteral("Accept"),
                         .type = QStringLiteral("WidgetButton"),
                         .style = QStringLiteral("ButtonRegular2"),
                         .x = 24,
                         .y = 94,
                         .width = 146,
                         .height = 44});
        parts.push_back({.suffix = QStringLiteral("Cancel"),
                         .type = QStringLiteral("WidgetButton"),
                         .style = QStringLiteral("ButtonRegular2"),
                         .x = 190,
                         .y = 94,
                         .width = 146,
                         .height = 44});
    } else {
        parts.push_back({.suffix = QStringLiteral("Input"),
                         .type = QStringLiteral("WidgetEditLine"),
                         .style = QStringLiteral("EditLine"),
                         .x = 18,
                         .y = 18,
                         .width = 220,
                         .height = 40});
        parts.push_back({.suffix = QStringLiteral("Action"),
                         .type = QStringLiteral("WidgetButton"),
                         .style = choice == 1 ? QStringLiteral("CheckBoxStone")
                                              : QStringLiteral("ButtonRegular2"),
                         .x = 250,
                         .y = 18,
                         .width = choice == 1 ? 40.F : 92.F,
                         .height = 40});
    }
    std::vector<std::unique_ptr<model::XdbObject>> objects;
    QSet<QString> files;
    model::Widget* root = nullptr;
    for (const auto& part : parts) {
        auto object = model::createByTag(part.type.toStdString());
        auto* widget = dynamic_cast<model::Widget*>(object.get());
        const auto* variants = io::PrototypeCatalog::instance().variantsFor(part.type);
        if (!widget || !variants) {
            fail(QObject::tr("Unknown widget type %1").arg(part.type));
            return;
        }
        const auto style = std::ranges::find(*variants, part.style, &io::PrototypeVariant::name);
        if (style == variants->end() || !style->isTemplate()) {
            fail(QObject::tr("Missing style %1").arg(part.style));
            return;
        }
        widget->Name = (base + part.suffix).toStdString();
        if (choice == 4) {
            widget->reactionWheelUp = (base + "Up").toStdString();
            widget->reactionWheelDown = (base + "Down").toStdString();
        }
        if (choice == 5 || choice == 6) {
            if (auto* button = dynamic_cast<model::WidgetButton*>(widget))
                button->Variants.emplace_back().Reaction = widget->Name;
        }
        widget->directory = dir;
        widget->file = widget->Name + ".(" + part.type.toStdString() + ").xdb";
        if (doc.fileTaken(widget->fullPath())) {
            fail(QObject::tr("Already exists: %1").arg(io::toQString(widget->fullPath())));
            return;
        }
        if (!files.contains(style->mainFile)) {
            files.insert(style->mainFile);
            for (const auto& file : style->files)
                files.insert(file);
        }
        widget->Header.Prototype.href = QString(style->mainFile).replace(u'\\', u'/').toStdString();
        auto& place = widget->Placement;
        place.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        place.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        place.X.Pos = part.x;
        place.Y.Pos = part.y;
        place.X.Size = part.width;
        place.Y.Size = part.height;
        if (root)
            root->Children.push_back({.target = widget, .href = {}});
        else
            root = widget;
        objects.push_back(std::move(object));
    }
    if (const auto result = installStyles(doc, dir, files, objects); !result) {
        fail(result.error());
        return;
    }
    for (auto& obj : objects) {
        doc.claimFile(obj->fullPath());
        doc.own(std::move(obj));
    }
    undo.push(new AttachWidgetCommand(root, &parent, std::move(refresh)));
    if (!scaffold.isEmpty())
        showScaffold(window, scaffold);
}

void manageIcons(QWidget* window, AddonDocument& doc, QUndoStack& undo,
                 std::function<void(model::Widget*)> refresh) {
    const auto title = QObject::tr("Texture groups and icons");
    auto* addon = dynamic_cast<model::UIAddon*>(doc.root());
    if (!addon) {
        QMessageBox::warning(window, title, QObject::tr("Open AddonDesc first."));
        return;
    }
    auto groups = addon->texturesGroups;
    QStringList names;
    for (const auto& group : groups)
        names.append(QString::fromStdString(group.groupName));
    if (names.isEmpty())
        names.append(QStringLiteral("Icons"));
    const auto name = QInputDialog::getItem(
        window, title, QObject::tr("Select or type a new group"), names, 0, true);
    if (name.isEmpty())
        return;
    const auto group =
        std::ranges::find(groups, name.toStdString(), &model::UIRelatedTexturesGroup::groupName);
    std::unique_ptr<model::UIRelatedTextures> created;
    model::UIRelatedTextures* table = nullptr;
    if (group == groups.end()) {
        if (!validName(name)) {
            QMessageBox::warning(window, title, QObject::tr("Use an ASCII identifier."));
            return;
        }
        created = std::make_unique<model::UIRelatedTextures>();
        table = created.get();
        table->directory = texturesDirOf(addon->directory);
        table->file = name.toStdString() + ".(UIRelatedTextures).xdb";
        if (doc.fileTaken(table->fullPath())) {
            QMessageBox::warning(window, title,
                                 QObject::tr("Texture table already exists on disk."));
            return;
        }
        groups.push_back({.groupName = name.toStdString(),
                          .textures = {.target = table,
                                       .href = io::Project::gameReadyRelative(addon->directory,
                                                                              table->fullPath())}});
    } else {
        table = dynamic_cast<model::UIRelatedTextures*>(group->textures.target);
        if (!table || table->isIngame) {
            QMessageBox::warning(window, title,
                                 QObject::tr("This texture group is missing or read-only."));
            return;
        }
    }

    QDialog dialog(window);
    dialog.setWindowTitle(title + QStringLiteral(" — ") + name);
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QListWidget(&dialog);
    layout->addWidget(list);
    Icons icons = table->Items;
    const auto render = [&] {
        list->clear();
        for (const auto& icon : icons)
            list->addItem(QString::fromStdString(icon.name + "   " + icon.textureItem.href));
    };
    render();
    const auto edit = [&](int row) {
        const auto index = static_cast<std::size_t>(row);
        const auto file = QFileDialog::getOpenFileName(
            &dialog, title, io::toQString(addon->directory),
            QObject::tr("Texture items (*.(UISingleTexture).xdb *.(UITextureItem).xdb "
                        "*.(UITextureElement).xdb)"));
        if (file.isEmpty())
            return;
        const auto path = io::toPath(file);
        const auto rel = path.lexically_relative(addon->directory);
        if (rel.empty() || *rel.begin() == ".." ||
            !dynamic_cast<model::UITextureItem*>(doc.loadInto(path))) {
            QMessageBox::warning(&dialog, title,
                                 QObject::tr("Select a texture item inside the addon."));
            return;
        }
        const auto key = QInputDialog::getText(
            &dialog, title, QObject::tr("Icon name"), QLineEdit::Normal,
            index < icons.size() ? QString::fromStdString(icons.at(index).name)
                                 : QFileInfo(file).baseName());
        if (key.isEmpty())
            return;
        const auto duplicate =
            std::ranges::find(icons, key.toStdString(), &model::UITextureResource::name);
        if (!validName(key) ||
            (duplicate != icons.end() && std::distance(icons.begin(), duplicate) != row)) {
            QMessageBox::warning(&dialog, title, QObject::tr("Use a unique ASCII identifier."));
            return;
        }
        const model::UITextureResource item{
            .name = key.toStdString(),
            .textureItem = {.target = doc.loadInto(path),
                            .href = io::Project::gameReadyRelative(table->directory, path)}};
        if (index < icons.size())
            icons.at(index) = item;
        else
            icons.push_back(item);
        render();
    };
    const auto button = [&](const QString& label) {
        auto* b = new QPushButton(label, &dialog);
        layout->addWidget(b);
        return b;
    };
    QObject::connect(button(QObject::tr("Add icon…")), &QPushButton::clicked, &dialog,
                     [&] { edit(-1); });
    QObject::connect(button(QObject::tr("Replace selected…")), &QPushButton::clicked, &dialog, [&] {
        if (list->currentRow() >= 0)
            edit(list->currentRow());
    });
    QObject::connect(button(QObject::tr("Remove selected")), &QPushButton::clicked, &dialog, [&] {
        if (list->currentRow() >= 0) {
            icons.erase(icons.begin() + list->currentRow());
            render();
        }
    });
    auto* controls = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(controls);
    QObject::connect(controls, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(controls, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(540, 420);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (created) {
        doc.claimFile(created->fullPath());
        doc.own(std::move(created));
    }
    undo.push(
        new EditIcons(*addon, *table, std::move(groups), std::move(icons), std::move(refresh)));
}

} // namespace aoui::app
