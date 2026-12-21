#include <functional>
#include <memory>
#include <utility>

#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QString>
#include <QStringList>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "app/dependencies.h"
#include "app/tasks.h"
#include "base/job.h"

namespace aoui::app::deps {
namespace {
class Panel final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(Dependencies)
public:
    Panel(QWidget* parent, std::function<QString()> folder, std::function<bool()> clean,
          std::function<void()> reload)
        : QWidget(parent), folder_(std::move(folder)), clean_(std::move(clean)),
          reload_(std::move(reload)) {
        auto* layout = new QVBoxLayout(this);
        auto* row = new QHBoxLayout;
        layout->addLayout(row);
        auto* action = new QComboBox(this);
        action->addItem(tr("Check"), "check");
        action->addItem(tr("Create forge.json"), "init");
        action->addItem(tr("Install"), "install");
        action->addItem(tr("Add"), "add");
        action->addItem(tr("Update"), "update");
        action->addItem(tr("Remove"), "remove");
        action->addItem(tr("Restore offline"), "restore");
        action->addItem(tr("Undo last operation"), "rollback");
        row->addWidget(action);
        auto* project = new QLineEdit(this);
        project->setPlaceholderText(tr("owner/repo or project URL"));
        row->addWidget(project, 1);
        auto* tag = new QLineEdit(this);
        tag->setPlaceholderText(tr("Tag (optional)"));
        row->addWidget(tag);
        auto* preview = new QPushButton(tr("Preview"), this);
        row->addWidget(preview);
        auto* applyButton = new QPushButton(tr("Apply"), this);
        row->addWidget(applyButton);
        applyButton->setEnabled(false);
        auto* split = new QSplitter(this);
        layout->addWidget(split);
        auto* tree = new QTreeWidget(split);
        tree->setHeaderLabels({tr("Library"), tr("Version"), tr("Source"), tr("Revision")});
        tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        auto* output = new QPlainTextEdit(split);
        output->setReadOnly(true);
        output->setPlaceholderText(
            tr("Preview changes before applying. Double-click a library to open its repository."));
        const auto reset = [=] {
            const auto op = action->currentData().toString();
            applyButton->setEnabled(false);
            project->setEnabled(op == "add" || op == "remove" || op == "update");
            tag->setEnabled(op == "add" || op == "update");
        };
        reset();
        connect(action, &QComboBox::currentIndexChanged, this, reset);
        connect(project, &QLineEdit::textChanged, this, reset);
        connect(tag, &QLineEdit::textChanged, this, reset);
        connect(tree, &QTreeWidget::itemClicked, this,
                [project](QTreeWidgetItem* item) { project->setText(item->text(0)); });
        connect(tree, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* item) {
            QDesktopServices::openUrl(QUrl("https://" + item->text(2) + "/" + item->text(0)));
        });
        connect(preview, &QPushButton::clicked, this,
                [this, output, action, project, tag, reset, tree, applyButton] {
                    const QString root = folder_();
                    if (root.isEmpty()) {
                        output->setPlainText(tr("Open an addon first."));
                        return;
                    }
                    const auto op = action->currentData().toString();
                    QStringList args{op, root};
                    if (project->isEnabled() && !project->text().isEmpty())
                        args << project->text().trimmed();
                    if (tag->isEnabled() && !tag->text().isEmpty())
                        args << "--tag" << tag->text().trimmed();
                    if (op == "restore")
                        args << "--offline";
                    const auto result = std::make_shared<Plan>();
                    reset();
                    setEnabled(false);
                    output->setPlainText(tr("Reading dependencies…"));
                    schedule(
                        this,
                        {.title = tr("Dependencies"),
                         .work = [result, args](base::Job& job) { *result = prepare(args, job); },
                         .ready =
                             [this, result, tree, output, applyButton] {
                                 setEnabled(true);
                                 plan_ = result;
                                 showPackages(*tree, result->report.value("packages").toArray());
                                 output->setPlainText(result->preview +
                                                      (result->errors.empty()
                                                           ? tr("Ready")
                                                           : result->errors.join('\n')));
                                 applyButton->setEnabled(result->errors.empty() &&
                                                         !result->files.empty());
                             },
                         .aborted =
                             [this, output] {
                                 setEnabled(true);
                                 output->setPlainText(tr("Preview cancelled"));
                             }});
                });
        connect(applyButton, &QPushButton::clicked, this, [this, applyButton, output, tree] {
            if (!plan_ || plan_->root != QFileInfo(folder_()).canonicalFilePath() || !clean_()) {
                QMessageBox::warning(
                    this, tr("Dependencies"),
                    tr("Save edits, stop the emulator and preview the current addon."));
                return;
            }
            if (plan_->report.value("movedTag").toBool() &&
                QMessageBox::question(
                    this, tr("Tag changed"),
                    tr("The same tag points to a different commit. Accept the new revision?")) !=
                    QMessageBox::Yes)
                return;
            applyButton->setEnabled(false);
            setEnabled(false);
            schedule(this, {.title = tr("Apply dependencies"),
                            .work = [result = plan_](base::Job& job) { apply(*result, job); },
                            .ready =
                                [this, output, tree] {
                                    setEnabled(true);
                                    tree->clear();
                                    output->setPlainText(tr(
                                        "Changes applied. Check the addon to refresh the list."));
                                    reload_();
                                },
                            .access = Access::Document,
                            .aborted = [this] { setEnabled(true); }});
        });
    }

private:
    static void showPackages(QTreeWidget& tree, const QJsonArray& rows) {
        tree.clear();
        QMap<QString, QJsonObject> packages;
        QSet<QString> nested;
        for (const auto& row : rows) {
            const auto pkg = row.toObject();
            packages.insert(pkg.value("tag").toString(), pkg);
            for (const auto& key : pkg.value("require").toObject().keys())
                nested.insert(key);
        }
        QSet<QString> seen;
        const auto add = [&](this const auto& self, QTreeWidgetItem* parent,
                             const QString& id) -> void {
            if (!packages.contains(id))
                return;
            const auto pkg = packages.value(id);
            auto* item = new QTreeWidgetItem(parent, {id, pkg.value("version").toString(),
                                                      pkg.value("source").toString(),
                                                      pkg.value("sha").toString()});
            if (seen.contains(id))
                return;
            seen.insert(id);
            for (const auto& key : pkg.value("require").toObject().keys())
                self(item, key);
        };
        for (const auto& id : packages.keys())
            if (!nested.contains(id))
                add(tree.invisibleRootItem(), id);
        tree.expandAll();
    }
    std::function<QString()> folder_;
    std::function<bool()> clean_;
    std::function<void()> reload_;
    std::shared_ptr<Plan> plan_;
};
} // namespace
QWidget* panel(QWidget* parent, std::function<QString()> folder, std::function<bool()> clean,
               std::function<void()> reload) {
    return new Panel(parent, std::move(folder), std::move(clean), std::move(reload));
}
} // namespace aoui::app::deps
