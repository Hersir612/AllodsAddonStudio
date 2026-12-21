#include "app/PluginDock.h"

#include <expected>
#include <memory>
#include <optional>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStringList>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <lua.hpp>

#include "emu/host_common.h" // intFromStack: a plugin's table field is untrusted
#include "plugin/command_api.h"
#include "plugin/lua_push.h"
#include "plugin/plugin_host.h"

namespace aoui::app {

namespace {

using plugin::absIndex;
using plugin::fieldBool;
using plugin::fieldString;
using plugin::pushQString;
using plugin::StackKeeper;
using plugin::toQString;

// Rows and columns may nest, but a panel nested deeper than this is a layout
// engine, not a panel -- and the limit is also what stops a table that holds
// itself from building forever.
constexpr int kMaxNodeDepth = 8;

// The property named `name`, as a callback the host will keep. Answers
// LUA_NOREF when the key is absent, and refuses when it is there but is not a
// function.
[[nodiscard]] std::expected<int, QString> callbackAt(lua_State* state, int table, const char* name,
                                                     plugin::PluginHost& host) {
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, at);
    if (lua_type(state, -1) == LUA_TNIL)
        return LUA_NOREF;
    if (lua_type(state, -1) != LUA_TFUNCTION)
        return std::unexpected(
            QStringLiteral("%1 must be a function").arg(QLatin1StringView(name)));
    return host.keepFunction(-1);
}

// One call into the plugin, with the value the widget is reporting. Failures
// are already reported through the host's error sink, so the answer is dropped
// here on purpose.
void fire(plugin::PluginHost* host, int ref, const plugin::PayloadWriter& payload) {
    if (host == nullptr || ref == LUA_NOREF)
        return;
    static_cast<void>(host->call(ref, payload));
}

[[nodiscard]] QStringList stringsAt(lua_State* state, int table, const char* name) {
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, at);
    if (lua_type(state, -1) != LUA_TTABLE)
        return {};
    return plugin::toVariant(state, -1, 0).toStringList();
}

} // namespace

PluginDock::PluginDock(plugin::PluginHost& host, QWidget* parent)
    : QWidget(parent), m_host(&host) {}

std::expected<void, QString> PluginDock::build(lua_State* state, int index) {
    const StackKeeper keeper{state};
    const std::expected<QWidget*, QString> root = node(state, index, QStringLiteral("layout"), 0);
    if (!root)
        return std::unexpected(root.error());
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(6, 6, 6, 6);
    box->addWidget(*root);
    return {};
}

std::expected<QWidget*, QString> PluginDock::node(lua_State* state, int index, const QString& path,
                                                  int depth) {
    const StackKeeper keeper{state};
    const int table = absIndex(state, index);
    if (lua_type(state, table) != LUA_TTABLE)
        return std::unexpected(QStringLiteral("%1 must be a table").arg(path));
    if (depth >= kMaxNodeDepth)
        return std::unexpected(QStringLiteral("%1 is nested too deep").arg(path));

    lua_rawgeti(state, table, 1);
    const QString kind = lua_type(state, -1) == LUA_TSTRING ? toQString(state, -1) : QString{};
    lua_pop(state, 1);
    if (kind.isEmpty())
        return std::unexpected(
            QStringLiteral("%1 needs a widget name as its first entry").arg(path));

    // Owned here until the node is known good: every refusal below frees what
    // was built so far, children included, and success hands it to the dock.
    std::unique_ptr<QWidget> built;
    if (kind == u"Column" || kind == u"Row") {
        built = std::make_unique<QWidget>(this);
        QBoxLayout* box = kind == u"Column"
                              ? static_cast<QBoxLayout*>(new QVBoxLayout(built.get()))
                              : static_cast<QBoxLayout*>(new QHBoxLayout(built.get()));
        box->setContentsMargins(0, 0, 0, 0);
        const auto count = static_cast<int>(lua_objlen(state, table));
        for (int at = 2; at <= count; ++at) {
            lua_rawgeti(state, table, at);
            const std::expected<QWidget*, QString> child =
                node(state, lua_gettop(state),
                     QStringLiteral("%1[%2]").arg(path, QString::number(at)), depth + 1);
            lua_pop(state, 1);
            if (!child)
                return std::unexpected(child.error());
            if (*child == nullptr)
                box->addStretch(1); // a Stretch builds no widget, only a gap
            else
                box->addWidget(*child);
        }
    } else if (kind == u"Stretch") {
        return nullptr; // handled by the parent's layout
    } else if (kind == u"Label") {
        auto label = std::make_unique<QLabel>(this);
        label->setWordWrap(true);
        built = std::move(label);
    } else if (kind == u"Button") {
        built = std::make_unique<QPushButton>(this);
    } else if (kind == u"CheckBox") {
        built = std::make_unique<QCheckBox>(this);
    } else if (kind == u"LineEdit") {
        built = std::make_unique<QLineEdit>(this);
    } else if (kind == u"ComboBox") {
        built = std::make_unique<QComboBox>(this);
    } else if (kind == u"Table") {
        auto rows = std::make_unique<QTreeWidget>(this);
        rows->setRootIsDecorated(false);
        rows->setUniformRowHeights(true);
        built = std::move(rows);
    } else {
        return std::unexpected(
            QStringLiteral("%1: there is no widget called \"%2\"").arg(path, kind));
    }

    if (const std::expected<void, QString> set = setProperties(built.get(), state, table, path);
        !set)
        return std::unexpected(set.error());
    if (const std::optional<QString> id = fieldString(state, table, "id"); id.has_value()) {
        if (m_byId.contains(*id))
            return std::unexpected(
                QStringLiteral("%1: two elements are called \"%2\"").arg(path, *id));
        m_byId.insert(*id, built.get());
    }
    return built.release(); // Qt-owned from here: its parent is this dock
}

std::expected<void, QString> PluginDock::setProperties(QWidget* widget, lua_State* state, int table,
                                                       const QString& path) {
    if (widget == nullptr)
        return {};
    const StackKeeper keeper{state};
    const int at = absIndex(state, table);

    if (const std::optional<bool> on = fieldBool(state, at, "enabled"); on.has_value())
        widget->setEnabled(*on);
    if (const std::optional<bool> shown = fieldBool(state, at, "visible"); shown.has_value())
        widget->setVisible(*shown);
    const std::optional<QString> text = fieldString(state, at, "text");

    if (auto* label = qobject_cast<QLabel*>(widget); label != nullptr) {
        if (text.has_value())
            label->setText(*text);
        return {};
    }
    if (auto* button = qobject_cast<QPushButton*>(widget); button != nullptr) {
        if (text.has_value())
            button->setText(*text);
        const std::expected<int, QString> ref = callbackAt(state, at, "onClick", *m_host);
        if (!ref)
            return std::unexpected(QStringLiteral("%1: %2").arg(path, ref.error()));
        if (*ref != LUA_NOREF) {
            plugin::PluginHost* const host = m_host;
            const int kept = *ref;
            connect(button, &QPushButton::clicked, this,
                    [host, kept] { fire(host, kept, nullptr); });
        }
        return {};
    }
    if (auto* box = qobject_cast<QCheckBox*>(widget); box != nullptr) {
        if (text.has_value())
            box->setText(*text);
        if (const std::optional<bool> on = fieldBool(state, at, "checked"); on.has_value())
            box->setChecked(*on);
        const std::expected<int, QString> ref = callbackAt(state, at, "onToggle", *m_host);
        if (!ref)
            return std::unexpected(QStringLiteral("%1: %2").arg(path, ref.error()));
        if (*ref != LUA_NOREF) {
            plugin::PluginHost* const host = m_host;
            const int kept = *ref;
            connect(box, &QCheckBox::toggled, this, [host, kept](bool now) {
                fire(host, kept, [now](lua_State* lua) {
                    lua_pushboolean(lua, now ? 1 : 0);
                    return 1;
                });
            });
        }
        return {};
    }
    if (auto* line = qobject_cast<QLineEdit*>(widget); line != nullptr) {
        if (text.has_value())
            line->setText(*text);
        if (const std::optional<QString> hint = fieldString(state, at, "placeholder");
            hint.has_value())
            line->setPlaceholderText(*hint);
        const std::expected<int, QString> ref = callbackAt(state, at, "onEdit", *m_host);
        if (!ref)
            return std::unexpected(QStringLiteral("%1: %2").arg(path, ref.error()));
        if (*ref != LUA_NOREF) {
            plugin::PluginHost* const host = m_host;
            const int kept = *ref;
            connect(line, &QLineEdit::textEdited, this, [host, kept](const QString& now) {
                fire(host, kept, [now](lua_State* lua) {
                    pushQString(lua, now);
                    return 1;
                });
            });
        }
        return {};
    }
    if (auto* combo = qobject_cast<QComboBox*>(widget); combo != nullptr) {
        if (const QStringList items = stringsAt(state, at, "items"); !items.isEmpty()) {
            combo->clear();
            combo->addItems(items);
        }
        lua_pushstring(state, "current");
        lua_rawget(state, at);
        if (lua_type(state, -1) == LUA_TNUMBER)
            combo->setCurrentIndex(emu::intFromStack(state, -1) - 1);
        lua_pop(state, 1);
        const std::expected<int, QString> ref = callbackAt(state, at, "onPick", *m_host);
        if (!ref)
            return std::unexpected(QStringLiteral("%1: %2").arg(path, ref.error()));
        if (*ref != LUA_NOREF) {
            plugin::PluginHost* const host = m_host;
            const int kept = *ref;
            connect(combo, &QComboBox::currentIndexChanged, this, [host, kept](int now) {
                fire(host, kept, [now](lua_State* lua) {
                    // 1-based, because everything a plugin counts in Lua is.
                    lua_pushinteger(lua, now + 1);
                    return 1;
                });
            });
        }
        return {};
    }
    if (auto* rows = qobject_cast<QTreeWidget*>(widget); rows != nullptr) {
        if (const QStringList headers = stringsAt(state, at, "headers"); !headers.isEmpty()) {
            rows->setColumnCount(static_cast<int>(headers.size()));
            rows->setHeaderLabels(headers);
        }
        lua_pushstring(state, "rows");
        lua_rawget(state, at);
        if (lua_type(state, -1) == LUA_TTABLE) {
            rows->clear();
            const QVariantList all = plugin::toVariant(state, -1, 0).toList();
            for (const QVariant& one : all) {
                auto* item = new QTreeWidgetItem(rows);
                const QStringList cells = one.toStringList();
                for (int column = 0; column < cells.size(); ++column)
                    item->setText(column, cells.at(column));
            }
        }
        lua_pop(state, 1);
        const std::expected<int, QString> ref = callbackAt(state, at, "onActivate", *m_host);
        if (!ref)
            return std::unexpected(QStringLiteral("%1: %2").arg(path, ref.error()));
        if (*ref != LUA_NOREF) {
            plugin::PluginHost* const host = m_host;
            const int kept = *ref;
            connect(rows, &QTreeWidget::itemActivated, this,
                    [host, kept, rows](QTreeWidgetItem* item) {
                        const int at1 = rows->indexOfTopLevelItem(item) + 1;
                        fire(host, kept, [at1](lua_State* lua) {
                            lua_pushinteger(lua, at1);
                            return 1;
                        });
                    });
        }
        return {};
    }
    return {}; // a Column or a Row carries only its children
}

std::expected<void, QString> PluginDock::apply(const QString& elementId, lua_State* state,
                                               int props) {
    const auto found = m_byId.constFind(elementId);
    if (found == m_byId.constEnd())
        return std::unexpected(QStringLiteral("this panel has no \"%1\"").arg(elementId));
    return setProperties(*found, state, props, elementId);
}

QVariant PluginDock::valueOf(const QString& elementId) const {
    const auto found = m_byId.constFind(elementId);
    if (found == m_byId.constEnd())
        return {};
    if (const auto* box = qobject_cast<const QCheckBox*>(*found); box != nullptr)
        return box->isChecked();
    if (const auto* line = qobject_cast<const QLineEdit*>(*found); line != nullptr)
        return line->text();
    if (const auto* combo = qobject_cast<const QComboBox*>(*found); combo != nullptr)
        return combo->currentIndex() + 1; // 1-based, as Lua counts
    if (const auto* label = qobject_cast<const QLabel*>(*found); label != nullptr)
        return label->text();
    return {};
}

} // namespace aoui::app
