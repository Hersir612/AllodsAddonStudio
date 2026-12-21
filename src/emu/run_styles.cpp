#include "emu/run_styles.h"

#include <algorithm>
#include <map>

#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "render/game_stylesheet.h"
#include "render/stylesheet.h"

namespace aoui::emu {
namespace {

[[nodiscard]] QStringList classNames(const render::StyleSheet& sheet) {
    QStringList names = sheet.classes.keys();
    // The card specifies a 1-based list, not its order. Keep the result
    // reproducible regardless of Qt's per-process QHash seed.
    std::ranges::sort(names);
    return names;
}

} // namespace

void RunStyles::configure(const model::UIAddon& addon) {
    cascade_ = render::StyleCascade(render::gameStyleSheet());
    std::map<QString, Sheets> sheets;
    for (const auto& ref : addon.styleSheets) {
        if (const auto* sheet = dynamic_cast<const model::WidgetCss*>(ref.target)) {
            sheets[QString::fromStdString(sheet->Id)].push_back(sheet);
            cascade_.append(*sheet);
        }
    }
    loadedClasses_.clear();
    for (const auto& [id, layers] : sheets)
        loadedClasses_.emplace(id, classNames(render::buildStyleSheet(layers)));
    classes_.reset();
    if (changed_)
        changed_();
}

QStringList RunStyles::classes() const {
    if (!classes_)
        classes_ = classNames(effective());
    return *classes_;
}

QStringList RunStyles::classes(const QString& id) const {
    const auto found = loadedClasses_.find(id);
    return found != loadedClasses_.end() ? found->second : QStringList{};
}

} // namespace aoui::emu
