#pragma once

#include <optional>
#include <unordered_set>
#include <vector>

#include "app/issue.h"
#include "io/project.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/inherit.h"

// The addon validator ("Проверить аддон"): a static, offline pre-flight that
// catches the mistakes that otherwise only surface after the slow in-game reload
// (Allods has no /reloadui). It reuses the loader's own diagnostics and adds
// semantic checks over the object graph -- missing texture binaries, required
// layers/variants left unset (accounting for prototype inheritance), and
// duplicate child names. The checks themselves live in validator.cpp.
namespace aoui::app::validate {

namespace detail {

// The three helpers below stay header-inline: the header-only form-fix engine
// (app/form_fix.h, diagnoseForm) reuses them from targets that never link
// validator.cpp (test_form_fix), and anyInChain is a template.

// Whether any widget up the prototype chain satisfies `pred` (own value wins,
// missing fields inherit -- same rule the renderer uses).
template <std::predicate<const model::Widget&> Pred>
[[nodiscard]] bool anyInChain(const model::Widget& w, Pred pred) {
    for (const model::Widget* p = &w; p != nullptr; p = render::prototypeOf(*p))
        if (pred(*p))
            return true;
    return false;
}

// Any button / edit widget in the subtree — the form's input flags only matter
// when something down there is meant to receive clicks. Cycle-guarded.
[[nodiscard]] inline bool hasInteractiveDescendant(const model::Widget& form) {
    std::unordered_set<const model::Widget*> seen;
    const auto rec = [&](this auto&& self, const model::Widget& w) -> bool {
        for (const auto& ref : w.Children) {
            const auto* c = dynamic_cast<const model::Widget*>(ref.target);
            if (c == nullptr || !seen.insert(c).second)
                continue;
            if (dynamic_cast<const model::WidgetButton*>(c) != nullptr ||
                dynamic_cast<const model::WidgetEditBase*>(c) != nullptr)
                return true;
            if (self(*c))
                return true;
        }
        return false;
    };
    return rec(form);
}

} // namespace detail

// Validate `root` (a loaded addon graph) against `project` (whose load
// diagnostics are folded in). Returns every issue found, errors and warnings.
[[nodiscard]] std::vector<Issue> validateAddon(model::XdbObject* root, const io::Project& project,
                                               const std::filesystem::path& editedFile = {},
                                               QStringView buffer = {});

} // namespace aoui::app::validate
