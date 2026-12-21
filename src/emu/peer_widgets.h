#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QString>

struct lua_State;

namespace aoui::model {
class Widget;
}

namespace aoui::emu {
class LuaVm;
class WidgetBinding;

// Only an index crosses VM boundaries. The set owns every binding and record
// until teardown. Detaching the registry invalidates all outstanding indices.
struct PeerWidgets {
    struct Entry {
        WidgetBinding* owner;
        model::Widget* widget;
        std::unordered_map<WidgetBinding*, model::Widget*> templates;
        std::unordered_map<const WidgetBinding*, std::size_t> watchers;
    };
    struct VisibilityChange {
        std::size_t id;
        const WidgetBinding* recipient;
        bool shown;
    };
    [[nodiscard]] std::size_t share(WidgetBinding& owner, model::Widget& widget);
    // Known addons with no accessible main form answer false. Unknown names
    // continue through the normal stock form lookup.
    std::map<QString, std::optional<std::size_t>> forms;
    std::unordered_map<const model::Widget*, std::size_t> ids;
    std::vector<Entry> entries;
    std::vector<VisibilityChange> changes;
};

void bindPeerWidgets(lua_State* state, PeerWidgets* peers);
[[nodiscard]] bool pushPeerForm(lua_State* state, const QString& name);
[[nodiscard]] bool pushPeerChange(lua_State* state, const PeerWidgets::VisibilityChange& change);
[[nodiscard]] bool copyPeerWidget(lua_State* from, int index, lua_State* to);
void publishAddonInfo(LuaVm& source, LuaVm& recipient);

} // namespace aoui::emu
