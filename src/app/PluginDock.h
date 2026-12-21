#pragma once

#include <expected>

#include <QHash>
#include <QString>
#include <QVariant>
#include <QWidget>

struct lua_State;

namespace aoui::plugin {
class PluginHost;
}

namespace aoui::app {

// A panel a plugin describes as a table.
//
// The vocabulary is small and fixed on purpose. Qt Creator's Lua plugins get
// its whole Layouting DSL, which is a language of its own; what a plugin for
// THIS editor wants is a list, a couple of buttons and a place to put numbers,
// and a small vocabulary is one a person can hold in their head and one whose
// refusals can name the exact node that is wrong.
//
//     aoui.ui.dock("stats", {
//       title = "Widget counts",
//       layout = { "Column",
//         { "Label", id = "total", text = "…" },
//         { "Row", { "Button", text = "Refresh", onClick = refresh }, { "Stretch" } },
//         { "Table", id = "rows", headers = { "Class", "Count" } },
//       },
//     })
//
// A node is a table whose first array element is the type; the rest of its
// array part is its children, and its named keys are its properties. An
// unknown type is refused with the path to it -- an empty panel where a typo
// was is the failure this is written to avoid.
class PluginDock : public QWidget {
    Q_OBJECT

public:
    explicit PluginDock(plugin::PluginHost& host, QWidget* parent = nullptr);

    // Builds the panel from the layout table at `index`. Nothing is built on a
    // refusal: half a panel is harder to fix than none.
    [[nodiscard]] std::expected<void, QString> build(lua_State* state, int index);

    // Changes one element's properties, from `aoui.ui.set`.
    [[nodiscard]] std::expected<void, QString> apply(const QString& elementId, lua_State* state,
                                                     int props);

    // What an element currently holds -- a checkbox's state, a line's text, a
    // combo's index. Invalid when there is no such element.
    [[nodiscard]] QVariant valueOf(const QString& elementId) const;

private:
    [[nodiscard]] std::expected<QWidget*, QString> node(lua_State* state, int index,
                                                        const QString& path, int depth);
    [[nodiscard]] std::expected<void, QString> setProperties(QWidget* widget, lua_State* state,
                                                             int table, const QString& path);

    plugin::PluginHost* m_host = nullptr;
    QHash<QString, QWidget*> m_byId{};
};

} // namespace aoui::app
