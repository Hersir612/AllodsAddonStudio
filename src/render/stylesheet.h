#pragma once

#include <ranges>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QHash>
#include <QString>

#include "model/ui_related.h"

// Flattened view of an addon's WidgetCss stylesheets: a class name maps to its
// merged key/value properties (fontname, fontsize, color, alignx, outline, ...).
// Parents are merged first so child stylesheets and later selectors win.
namespace aoui::render {

struct StyleSheet {
    QHash<QString, QHash<QString, QString>> classes;

    [[nodiscard]] bool contains(QStringView className) const {
        return classes.contains(className.toString());
    }

    [[nodiscard]] QHash<QString, QString> properties(QStringView className) const {
        const auto it = classes.constFind(className.toString());
        return it != classes.constEnd() ? it.value() : QHash<QString, QString>{};
    }
};

class StyleCascade {
public:
    explicit StyleCascade(StyleSheet base = {}) : effective_(std::move(base)) {}

    void append(const model::WidgetCss& sheet) {
        // A Parent chain comes from an XDB. Walk it without recursing on file
        // depth, then apply parents first. Even across successive loads a
        // previously applied shared parent must not overwrite a later override.
        std::vector<const model::WidgetCss*> chain;
        for (const auto* css = &sheet; css != nullptr && seen_.insert(css).second;
             css = dynamic_cast<const model::WidgetCss*>(css->Parent.target))
            chain.push_back(css);
        for (const auto* css : chain | std::views::reverse)
            for (const auto& sel : css->Selectors) {
                auto& props = effective_.classes[QString::fromStdString(sel.Name)];
                for (const auto& item : sel.Items)
                    props[QString::fromStdString(item.Key)] = QString::fromStdString(item.Value);
            }
    }

    [[nodiscard]] const StyleSheet& effective() const { return effective_; }

private:
    StyleSheet effective_;
    std::unordered_set<const model::WidgetCss*> seen_;
};

// `base` is what the sheets are laid over: the game's own classes for an
// addon's text (render/game_stylesheet.h), nothing for a sheet on its own.
[[nodiscard]] inline StyleSheet buildStyleSheet(const std::vector<const model::WidgetCss*>& sheets,
                                                StyleSheet base = {}) {
    StyleCascade cascade(std::move(base));
    for (const auto* css : sheets)
        if (css != nullptr)
            cascade.append(*css);
    return cascade.effective();
}

} // namespace aoui::render
