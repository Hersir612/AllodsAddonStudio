#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "render/stylesheet.h"

namespace aoui::model {
class UIAddon;
}

namespace aoui::emu {

// Borrows the sandbox descriptor. Both Lua and the canvas see the same cascade;
// the descriptor supplies the stylesheet order.
class RunStyles {
public:
    void setChangeObserver(std::function<void()> observer) { changed_ = std::move(observer); }
    [[nodiscard]] const render::StyleSheet& effective() const { return cascade_.effective(); }
    [[nodiscard]] std::size_t revision() const { return loadedClasses_.size(); }
    [[nodiscard]] QStringList classes() const;
    [[nodiscard]] QStringList classes(const QString& id) const;

private:
    friend class AddonRuntime;
    // Once, immediately after the runtime clones its descriptor.
    void configure(const model::UIAddon& addon);
    using Sheets = std::vector<const model::WidgetCss*>;
    std::map<QString, QStringList> loadedClasses_;
    render::StyleCascade cascade_;
    mutable std::optional<QStringList> classes_;
    std::function<void()> changed_;
};

} // namespace aoui::emu
