#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <utility>

#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRubberBand>
#include <QSaveFile>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <lua.hpp>

#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/dnd.h"
#include "emu/lua_string.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"

namespace aoui::app {
namespace {

// Never ask a Lua object for its properties through a metamethod. Custom
// providers are intentionally opaque: calling their getters could move a
// paused run. Only the default DnDManager global store is inspected here.
void rawField(lua_State* state, int table, const char* name) {
    if (!lua_istable(state, table)) {
        lua_pushnil(state);
        return;
    }
    const int absolute = table == -1 ? lua_gettop(state) : table;
    lua_pushstring(state, name);
    lua_rawget(state, absolute);
}

[[nodiscard]] QJsonObject dimensions(lua_State* state, std::initializer_list<const char*> names) {
    QJsonObject result;
    for (const auto* key : names) {
        rawField(state, -1, key);
        if (lua_type(state, -1) == LUA_TNUMBER)
            result.insert(QString::fromLatin1(key), lua_tonumber(state, -1));
        lua_pop(state, 1);
    }
    return result;
}

[[nodiscard]] QJsonObject handleInfo(const emu::AddonRuntime& run,
                                     const emu::DndHost::Registration& drag) {
    QJsonObject data{{"id", qint64{drag.id}},
                     {"enabled", drag.enabled == emu::DndEnabled::Yes},
                     {"dragOnly", drag.mode == emu::DragMode::DragOnly},
                     {"active", drag.state == emu::DndState::Dragging}};
    auto* state = run.vm().state();
    constexpr int kStackSpace = 12;
    if (lua_checkstack(state, kStackSpace) == 0)
        return data;
    const int top = lua_gettop(state);
    const auto restore = qScopeGuard([state, top] { lua_settop(state, top); });
    rawField(state, LUA_GLOBALSINDEX, "DnDManager");
    rawField(state, -1, "_widgets");
    if (!lua_istable(state, -1))
        return data;
    lua_pushnumber(state, static_cast<lua_Number>(drag.id));
    lua_rawget(state, -2);
    if (!lua_istable(state, -1))
        return data;
    for (const auto* axis : {"limitsX", "limitsY"}) {
        rawField(state, -1, axis);
        if (lua_istable(state, -1))
            data.insert(QString::fromLatin1(axis), dimensions(state, {"min", "max"}));
        lua_pop(state, 1);
    }
    rawField(state, -1, "configName");
    if (lua_type(state, -1) != LUA_TSTRING || !run.sandboxAddon())
        return data;
    const int key = lua_gettop(state);
    data.insert("config", emu::luaTextAt(state, key).value_or(QString{}));
    rawField(state, LUA_REGISTRYINDEX, "aoui.config.global");
    emu::pushLuaText(state, QString::fromStdString(run.sandboxAddon()->Name));
    if (!lua_istable(state, -2))
        return data;
    lua_rawget(state, -2);
    if (!lua_istable(state, -1))
        return data;
    lua_pushvalue(state, key);
    lua_rawget(state, -2);
    if (lua_istable(state, -1))
        data.insert("saved",
                    dimensions(state, {"posX", "posY", "sizeX", "sizeY", "highPosX", "highPosY"}));
    return data;
}

constexpr qsizetype kNodes = 10000;
constexpr int kDepth = 128;
constexpr int kRefreshMs = 350;
constexpr int kId = Qt::UserRole;
constexpr int kPath = kId + 1;

[[nodiscard]] QJsonObject snapshot(const EmulatorSession* session) {
    auto* run = session && session->active() ? session->runtime() : nullptr;
    if (!run)
        return {};
    const auto& registry = run->binding().registry();
    std::map<const model::Widget*, QJsonObject> handles;
    for (const auto& drag : run->dnd().registrations())
        if (drag.widget && registry.alive(*drag.widget))
            handles.emplace(drag.widget, session->busy() ? QJsonObject{{"id", qint64{drag.id}}}
                                                         : handleInfo(*run, drag));

    QJsonArray rows;
    QSet<quint32> seen;
    bool truncated = false;
    const auto visit = [&](this const auto& self, const model::Widget* widget, quint32 parent,
                           const QString& prefix, int depth) -> void {
        if (!widget)
            return;
        const auto* record = registry.find(*widget);
        if (!record || !record->alive || seen.contains(record->id))
            return;
        if (rows.size() >= kNodes || depth >= kDepth) {
            truncated = true;
            return;
        }
        seen.insert(record->id);
        const auto name = widget->Name.empty() ? QStringLiteral("[Unnamed]")
                                               : QString::fromStdString(widget->Name);
        const QString path = prefix.isEmpty() ? name : prefix + u'/' + name;
        const auto* owner = record->owner ? registry.find(*record->owner) : nullptr;
        QJsonObject row{{"name", name},
                        {"path", path},
                        {"id", qint64{record->id}},
                        {"type", QString::fromLatin1(widget->xdbType())},
                        {"parent", qint64{parent}},
                        {"visible", run->layout().isShown(*widget)},
                        {"xdb", QString::fromStdString(widget->file)}};
        if (owner && owner->alive)
            row.insert("owner", qint64{owner->id});
        if (const auto bounds = run->layout().rectOf(*widget))
            row.insert("rect", QJsonArray{double{bounds->x}, double{bounds->y}, double{bounds->w},
                                          double{bounds->h}});
        if (const auto drag = handles.find(widget); drag != handles.end())
            row.insert("drag", drag->second);
        rows.append(row);
        for (const auto* child : emu::WidgetRegistry::childrenOf(*widget))
            self(child, record->id, path, depth + 1);
    };
    visit(run->binding().stateForm(), 0, {}, 0);
    visit(run->sandboxForm(), 0, {}, 0);
    return {{"addon", run->addonSysName()}, {"truncated", truncated}, {"widgets", rows}};
}

[[nodiscard]] QString compact(const QJsonValue& value) {
    return QString::fromUtf8(value.toJson(QJsonValue::JsonFormat::Compact));
}
} // namespace

// Rows and exports carry values only. Neither a destroyed instance nor a
// previous run can leave a borrowed widget pointer in a Qt item.
class EmulatorPanel::LiveTree final : public QWidget {
public:
    LiveTree(EmulatorPanel& panel, QWidget* parent)
        : QWidget(parent), panel_(panel), tree_(new QTreeWidget(this)), query_(new QLineEdit(this)),
          count_(new QLabel(this)) {
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QHBoxLayout;
        box->addLayout(bar);
        query_->setPlaceholderText(EmulatorPanel::tr("Find widget, ID, path or DnD…"));
        query_->setClearButtonEnabled(true);
        bar->addWidget(query_);
        bar->addWidget(count_);
        auto* copy = new QPushButton(EmulatorPanel::tr("Copy path"), this);
        auto* save = new QPushButton(EmulatorPanel::tr("Export JSON…"), this);
        auto* refresh = new QPushButton(EmulatorPanel::tr("Refresh"), this);
        refresh->setObjectName("emuLiveRefresh");
        bar->addWidget(refresh);
        bar->addWidget(copy);
        bar->addWidget(save);
        tree_->setObjectName("emuLiveTree");
        tree_->setHeaderLabels({EmulatorPanel::tr("Name"), EmulatorPanel::tr("ID"),
                                EmulatorPanel::tr("Type"), EmulatorPanel::tr("Visible"),
                                EmulatorPanel::tr("x, y, w, h"), EmulatorPanel::tr("Owner ID"),
                                EmulatorPanel::tr("DnD"), EmulatorPanel::tr("XDB")});
        tree_->setUniformRowHeights(true);
        tree_->header()->setSectionResizeMode(QHeaderView::Interactive);
        tree_->setColumnWidth(0, 220);
        box->addWidget(tree_);
        connect(refresh, &QPushButton::clicked, this, [this] { updateTree(); });
        connect(copy, &QPushButton::clicked, this, [this] {
            if (const auto* row = tree_->currentItem())
                QApplication::clipboard()->setText(row->data(0, kPath).toString());
        });
        connect(save, &QPushButton::clicked, this, [this] {
            const QByteArray bytes = panel_.liveTreeJson();
            const auto path = QFileDialog::getSaveFileName(
                this, EmulatorPanel::tr("Export live tree"), "widgets.json", "JSON (*.json)");
            if (!path.isEmpty()) {
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
                    !file.commit())
                    QMessageBox::warning(this, EmulatorPanel::tr("Export live tree"),
                                         file.errorString());
            }
        });
        connect(query_, &QLineEdit::textChanged, this, [this] { populate(); });
        connect(tree_, &QTreeWidget::currentItemChanged, this, [this] { highlight(); });
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] {
            if (isVisible())
                updateTree();
        });
        timer->start(kRefreshMs);
    }
    ~LiveTree() override {
        if (band_) {
            band_->hide();
            band_->deleteLater();
        }
    }
    LiveTree(const LiveTree&) = delete ("a tree belongs to one dock");
    LiveTree(LiveTree&&) = delete ("a tree belongs to one dock");
    LiveTree& operator=(const LiveTree&) = delete ("a tree belongs to one dock");
    LiveTree& operator=(LiveTree&&) = delete ("a tree belongs to one dock");

    void reset() {
        data_ = {};
        populate();
        if (isVisible())
            updateTree();
    }
    void setCanvas(QWidget* canvas, std::function<QRect(const render::Rect&)> project) {
        if (band_)
            band_->deleteLater();
        band_ = new QRubberBand(QRubberBand::Rectangle, canvas);
        band_->setAttribute(Qt::WA_TransparentForMouseEvents);
        project_ = std::move(project);
    }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        updateTree();
    }
    void hideEvent(QHideEvent* event) override {
        if (band_)
            band_->hide();
        QWidget::hideEvent(event);
    }

private:
    void updateTree() {
        auto current = snapshot(panel_.m_session);
        if (current != data_) {
            data_ = std::move(current);
            populate();
        }
        highlight();
    }
    void highlight() {
        if (!band_)
            return;
        band_->hide();
        const auto* row = tree_->currentItem();
        if (!isVisible() || !row)
            return;
        for (const auto& value : data_.value("widgets").toArray()) {
            const auto obj = value.toObject();
            if (obj.value("id").toInteger() != row->data(0, kId).toLongLong())
                continue;
            const auto rect = obj.value("rect").toArray();
            if (rect.size() == 4 && obj.value("visible").toBool()) {
                const auto at = [&rect](int i) {
                    return base::saturateToFloat(rect.at(i).toDouble());
                };
                band_->setGeometry(project_({.x = at(0), .y = at(1), .w = at(2), .h = at(3)}));
                band_->show();
            }
            break;
        }
    }
    void populate() {
        const QSignalBlocker block(tree_);
        const auto selected =
            tree_->currentItem() ? tree_->currentItem()->data(0, kId).toLongLong() : 0;
        const int offset = tree_->verticalScrollBar()->value();
        QSet<qint64> expanded;
        for (QTreeWidgetItemIterator it(tree_); *it; ++it)
            if ((*it)->isExpanded())
                expanded.insert((*it)->data(0, kId).toLongLong());
        const bool initial = tree_->topLevelItemCount() == 0;
        tree_->clear();
        std::map<qint64, QTreeWidgetItem*> parents;
        const auto nodes = data_.value("widgets").toArray();
        const QString query = query_->text();
        for (const auto& value : nodes) {
            const auto obj = value.toObject();
            const auto id = obj.value("id").toInteger();
            const auto parent = parents.find(obj.value("parent").toInteger());
            const QString drag =
                obj.contains("drag") ? "DnD " + compact(obj.value("drag")) : QString{};
            const QStringList columns{
                obj.value("name").toString(),
                QString::number(id),
                obj.value("type").toString(),
                obj.value("visible").toBool() ? EmulatorPanel::tr("Yes") : EmulatorPanel::tr("No"),
                obj.contains("rect") ? compact(obj.value("rect")) : QString{},
                obj.contains("owner") ? QString::number(obj.value("owner").toInteger()) : QString{},
                drag,
                obj.value("xdb").toString()};
            auto* row = parent == parents.end() ? new QTreeWidgetItem(tree_, columns)
                                                : new QTreeWidgetItem(parent->second, columns);
            parents.emplace(id, row);
            row->setData(0, kId, id);
            row->setData(0, kPath, obj.value("path").toString());
            row->setToolTip(0, obj.value("path").toString().toHtmlEscaped());
            row->setToolTip(6, drag.toHtmlEscaped());
            row->setExpanded(expanded.contains(id) || (initial && row->parent() == nullptr));
            if (!query.isEmpty()) {
                row->setHidden(!columns.join(u' ').contains(query, Qt::CaseInsensitive) &&
                               !obj.value("path").toString().contains(query, Qt::CaseInsensitive));
                if (!row->isHidden())
                    for (auto* p = row->parent(); p; p = p->parent()) {
                        p->setHidden(false);
                        p->setExpanded(true);
                    }
            }
            if (selected == id && !row->isHidden())
                tree_->setCurrentItem(row);
        }
        tree_->verticalScrollBar()->setValue(offset);
        count_->setText(QString::number(nodes.size()) +
                        (data_.value("truncated").toBool() ? "+" : ""));
        highlight();
    }
    EmulatorPanel& panel_;
    QTreeWidget* tree_;
    QLineEdit* query_;
    QLabel* count_;
    QJsonObject data_;
    QPointer<QRubberBand> band_;
    std::function<QRect(const render::Rect&)> project_;
};

void EmulatorPanel::buildLiveTreeTab(QTabWidget& tabs) {
    m_live = new LiveTree(*this, &tabs);
    tabs.addTab(m_live, tr("Live tree"));
}

void EmulatorPanel::resetLiveTree() {
    m_live->reset();
}

QByteArray EmulatorPanel::liveTreeJson() const {
    return QJsonDocument(snapshot(m_session)).toJson();
}

void EmulatorPanel::setCanvas(QWidget* canvas, std::function<QRect(const render::Rect&)> project) {
    m_live->setCanvas(canvas, std::move(project));
}

} // namespace aoui::app
