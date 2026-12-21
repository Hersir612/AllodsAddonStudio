#include "app/PropertyDelegate.h"

#include <filesystem>
#include <system_error>
#include <utility>

#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QSettings>
#include <QToolButton>

#include "app/PropertyModel.h"
#include "base/fs_util.h"

namespace aoui::app {

namespace {

const PropertyModel* propertyModel(const QModelIndex& index) {
    return qobject_cast<const PropertyModel*>(index.model());
}

// "0xaarrggbb" <-> QColor (opaque white on malformed input, matching the model).
QColor parseColorHex(const QString& s) {
    if (s.size() == 10 && s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        bool ok = false;
        const uint v = s.mid(2).toUInt(&ok, 16);
        if (ok)
            return QColor::fromRgba(v); // QRgb is the same 0xaarrggbb layout
    }
    return {255, 255, 255, 255};
}

QString formatColorHex(const QColor& c) {
    return QStringLiteral("0x%1%2%3%4")
        .arg(c.alpha(), 2, 16, QLatin1Char('0'))
        .arg(c.red(), 2, 16, QLatin1Char('0'))
        .arg(c.green(), 2, 16, QLatin1Char('0'))
        .arg(c.blue(), 2, 16, QLatin1Char('0'));
}

// The colour picks the user made recently, most recent first (shared by all
// colour editors via QSettings; also seeded into the dialog's custom slots).
constexpr auto kRecentColorsKey = "ui/recentColors";
constexpr int kRecentColorsMax = 12;

[[nodiscard]] QStringList recentColors() {
    return QSettings().value(QLatin1String(kRecentColorsKey)).toStringList();
}

void pushRecentColor(const QString& hex) {
    QSettings settings;
    QStringList recents = settings.value(QLatin1String(kRecentColorsKey)).toStringList();
    recents.removeAll(hex);
    recents.prepend(hex);
    while (recents.size() > kRecentColorsMax)
        recents.removeLast();
    settings.setValue(QLatin1String(kRecentColorsKey), recents);
}

// Inline colour editor: a hex line edit, a "▾" menu of recent colours and a
// "…" button that opens the system colour dialog (with alpha, its custom
// slots pre-seeded with the recents) and shows the current colour as its
// icon. No Q_OBJECT -- the delegate finds it back with dynamic_cast.
class ColorEditor : public QWidget {
public:
    explicit ColorEditor(QWidget* parent)
        : QWidget(parent), m_edit(new QLineEdit(this)), m_recent(new QToolButton(this)),
          m_pick(new QToolButton(this)) {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_edit->setFrame(false);
        m_recent->setText(QStringLiteral("▾"));
        m_recent->setToolTip(tr("Recent colours"));
        m_recent->setPopupMode(QToolButton::InstantPopup);
        auto* menu = new QMenu(m_recent);
        m_recent->setMenu(menu);
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            menu->clear();
            for (const QString& hex : recentColors()) {
                QPixmap pm(16, 16);
                pm.fill(parseColorHex(hex));
                const QAction* a = menu->addAction(QIcon(pm), hex);
                connect(a, &QAction::triggered, this, [this, hex] {
                    m_edit->setText(hex);
                    updateSwatch();
                });
            }
            if (menu->isEmpty())
                menu->addAction(tr("(no recent colours)"))->setEnabled(false);
        });
        m_pick->setText(QStringLiteral("…"));
        layout->addWidget(m_edit, 1);
        layout->addWidget(m_recent, 0);
        layout->addWidget(m_pick, 0);
        setFocusProxy(m_edit);
        setAutoFillBackground(true);
        connect(m_pick, &QToolButton::clicked, this, [this] { pick(); });
    }

    [[nodiscard]] QString text() const { return m_edit->text(); }
    void setText(const QString& value) {
        m_edit->setText(value);
        updateSwatch();
    }

private:
    void pick() {
        const QStringList recents = recentColors();
        for (int i = 0; i < recents.size() && i < QColorDialog::customCount(); ++i)
            QColorDialog::setCustomColor(i, parseColorHex(recents.at(i)));
        const QColor chosen = QColorDialog::getColor(parseColorHex(m_edit->text()), this,
                                                     tr("Pick colour"),
                                                     QColorDialog::ShowAlphaChannel);
        if (chosen.isValid()) {
            const QString hex = formatColorHex(chosen);
            m_edit->setText(hex);
            pushRecentColor(hex);
            updateSwatch();
        }
    }
    void updateSwatch() {
        QPixmap pm(16, 16);
        pm.fill(parseColorHex(m_edit->text()));
        m_pick->setIcon(QIcon(pm));
    }

    QLineEdit* m_edit = nullptr;
    QToolButton* m_recent = nullptr;
    QToolButton* m_pick = nullptr;
};

// Inline editor for an href leaf (TextRef / FileRef): a line edit plus a "…"
// button that opens a file dialog and stores the pick as a path relative to the
// object's directory (game-ready forward slashes), falling back to the absolute
// path. No Q_OBJECT -- the delegate finds it back with dynamic_cast.
class FileRefEditor : public QWidget {
public:
    FileRefEditor(QString baseDir, QWidget* parent)
        : QWidget(parent), m_edit(new QLineEdit(this)), m_baseDir(std::move(baseDir)) {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_edit->setFrame(false);
        auto* browse = new QToolButton(this);
        browse->setText(QStringLiteral("…"));
        layout->addWidget(m_edit, 1);
        layout->addWidget(browse, 0);
        setFocusProxy(m_edit);
        setAutoFillBackground(true);
        connect(browse, &QToolButton::clicked, this, [this] { pick(); });
    }

    [[nodiscard]] QString text() const { return m_edit->text(); }
    void setText(const QString& value) { m_edit->setText(value); }

private:
    void pick() {
        const QString start = m_baseDir.isEmpty() ? m_edit->text() : m_baseDir;
        QString chosen = QFileDialog::getOpenFileName(this, tr("Choose file"), start);
        if (chosen.isEmpty())
            return;
        if (!m_baseDir.isEmpty()) {
            std::error_code ec;
            const std::filesystem::path rel = std::filesystem::relative(
                io::toPath(chosen), io::toPath(m_baseDir), ec);
            if (!ec && !rel.empty())
                chosen = QString::fromStdString(io::pathToUtf8Generic(rel)); // forward slashes
        }
        m_edit->setText(chosen);
    }

    QLineEdit* m_edit = nullptr;
    QString m_baseDir;
};

// Ref editor: a combo of reachable candidates plus a "…" button that loads a new
// xdb into the project and points the ref at it.
class RefEditor : public QWidget {
public:
    RefEditor(const PropertyModel* model, const QList<PropertyModel::RefCandidate>& candidates,
              QString baseDir, QWidget* parent)
        : QWidget(parent), m_combo(new QComboBox(this)), m_model(model),
          m_baseDir(std::move(baseDir)) {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        for (const PropertyModel::RefCandidate& c : candidates)
            m_combo->addItem(c.label, QVariant::fromValue(c.object));
        auto* browse = new QToolButton(this);
        browse->setText(QStringLiteral("…"));
        layout->addWidget(m_combo, 1);
        layout->addWidget(browse, 0);
        setFocusProxy(m_combo);
        setAutoFillBackground(true);
        connect(browse, &QToolButton::clicked, this, [this] { pick(); });
    }

    [[nodiscard]] model::XdbObject* currentObject() const {
        return m_combo->currentData().value<model::XdbObject*>();
    }
    void setCurrentObject(model::XdbObject* o) {
        const int i = m_combo->findData(QVariant::fromValue(o));
        m_combo->setCurrentIndex(i < 0 ? 0 : i);
    }

private:
    void pick() {
        const QString file = QFileDialog::getOpenFileName(this, tr("Load referenced file"),
                                                          m_baseDir, tr("XDB files (*.xdb)"));
        if (file.isEmpty())
            return;
        // The combo carries the object as a QVariant of the registered pointer
        // metatype (guideline-exceptions.md#6), so build that variant once and
        // read the load result back out of it.
        const QVariant loaded = QVariant::fromValue(m_model->loadFile(file));
        if (loaded.value<model::XdbObject*>() == nullptr)
            return;
        int i = m_combo->findData(loaded);
        if (i < 0) {
            m_combo->addItem(QFileInfo(file).fileName(), loaded);
            i = m_combo->count() - 1;
        }
        m_combo->setCurrentIndex(i);
    }

    QComboBox* m_combo = nullptr;
    const PropertyModel* m_model = nullptr;
    QString m_baseDir;
};

} // namespace

QWidget* PropertyDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                                        const QModelIndex& index) const {
    // Ref leaf: a combo of candidate objects (each item carries its pointer)
    // plus a "…" button to load and point at a new xdb.
    if (const PropertyModel* pm = propertyModel(index); pm != nullptr && pm->isRefLeaf(index))
        return new RefEditor(pm, pm->refCandidates(index), pm->objectDir(), parent);
    // File-href leaf (TextRef / FileRef): a line edit with a browse button.
    if (const PropertyModel* pm = propertyModel(index); pm != nullptr && pm->isFileRefLeaf(index))
        return new FileRefEditor(pm->objectDir(), parent);
    // Colour leaf (packed "0xaarrggbb"): a hex field + colour-dialog button.
    if (const PropertyModel* pm = propertyModel(index); pm != nullptr && pm->isColorLeaf(index))
        return new ColorEditor(parent);
    // Enum/bool leaf: a combo of the fixed choices.
    const QStringList values =
        index.data(std::to_underlying(PropertyModel::Roles::EnumValues)).toStringList();
    if (values.isEmpty())
        return QStyledItemDelegate::createEditor(parent, option, index);
    auto* combo = new QComboBox(parent);
    combo->addItems(values);
    return combo;
}

void PropertyDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const {
    if (auto* colorEditor = dynamic_cast<ColorEditor*>(editor)) {
        colorEditor->setText(index.data(Qt::EditRole).toString());
        return;
    }
    if (auto* fileEditor = dynamic_cast<FileRefEditor*>(editor)) {
        fileEditor->setText(index.data(Qt::EditRole).toString());
        return;
    }
    if (auto* refEditor = dynamic_cast<RefEditor*>(editor)) {
        const PropertyModel* pm = propertyModel(index);
        refEditor->setCurrentObject(pm != nullptr ? pm->refTargetOf(index) : nullptr);
        return;
    }
    auto* combo = qobject_cast<QComboBox*>(editor);
    if (combo == nullptr) {
        QStyledItemDelegate::setEditorData(editor, index);
        return;
    }
    const int i = combo->findText(index.data(Qt::EditRole).toString());
    combo->setCurrentIndex(i < 0 ? 0 : i);
}

void PropertyDelegate::setModelData(QWidget* editor, QAbstractItemModel* model,
                                    const QModelIndex& index) const {
    if (const auto* colorEditor = dynamic_cast<ColorEditor*>(editor)) {
        model->setData(index, colorEditor->text(), Qt::EditRole);
        return;
    }
    if (const auto* fileEditor = dynamic_cast<FileRefEditor*>(editor)) {
        model->setData(index, fileEditor->text(), Qt::EditRole);
        return;
    }
    if (const auto* refEditor = dynamic_cast<RefEditor*>(editor)) {
        model->setData(index, QVariant::fromValue(refEditor->currentObject()), Qt::EditRole);
        return;
    }
    const auto* combo = qobject_cast<QComboBox*>(editor);
    if (combo == nullptr) {
        QStyledItemDelegate::setModelData(editor, model, index);
        return;
    }
    model->setData(index, combo->currentText(), Qt::EditRole); // the chosen enum string
}

} // namespace aoui::app
