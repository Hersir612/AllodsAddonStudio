#pragma once

#include <algorithm>
#include <cstddef>
#include <unordered_set>
#include <vector>

#include <QHash>
#include <QString>

#include "model/widget.h"
#include "model/xdb_object.h"
#include "render/inherit.h"

// What a document is made of, counted: how many widgets and of which classes,
// how deep the tree goes, and which names are used more than once.
//
// A pure function over the graph, in its own header, because the numbers are
// the part that can be quietly wrong -- a depth that stops one level short, or
// a duplicate-name check that only looks at direct children -- and a dialog
// showing wrong numbers looks exactly like a dialog showing right ones.
namespace aoui::app::stats {

struct ClassCount {
    QString type;
    int count = 0;
};

struct DuplicateName {
    QString name;
    int count = 0;
};

// Two walks, deliberately: `objects` and `byClass` count everything reachable
// through collectChildren (what the object tree shows), while `widgets`,
// `maxDepth`, `unnamed`, `fromPrototype` and the duplicate names count the
// LAYOUT tree, through effectiveChildren (what the canvas draws, prototype
// children included). The two can disagree by a widget that exists in the
// document but hangs off nothing on the form -- and that disagreement is worth
// seeing, which is why the numbers are not forced to match.
struct DocumentStats {
    int objects = 0;   // every XDB object reachable from the root
    int widgets = 0;   // widgets on the form (the layout tree)
    int maxDepth = 0;  // deepest widget nesting; a lone form is 1
    int unnamed = 0;   // widgets with an empty Name (the game addresses by name)
    int fromPrototype = 0; // widgets that derive from a prototype
    std::vector<ClassCount> byClass;             // descending by count, then by name
    std::vector<DuplicateName> duplicateNames;   // names carried by more than one widget
};

namespace detail {

[[nodiscard]] inline QString typeOf(const model::XdbObject& obj) {
    const auto sv = obj.xdbType();
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

} // namespace detail

// Count everything reachable from `root`. Cycles and shared objects are
// visited once (the graph is a DAG in practice, and a widget reached through
// two parents is one widget, not two).
[[nodiscard]] inline DocumentStats collect(const model::XdbObject* root) {
    DocumentStats out;
    if (root == nullptr)
        return out;

    QHash<QString, int> byClass;
    QHash<QString, int> names;
    std::unordered_set<const model::XdbObject*> seen;

    // Every object, for the class histogram and the total. collectChildren is
    // the same enumeration the object tree walks, so the two agree on what a
    // document contains.
    const auto visitAll = [&](this auto&& self, const model::XdbObject* obj) -> void {
        if (obj == nullptr || !seen.insert(obj).second)
            return;
        ++out.objects;
        ++byClass[detail::typeOf(*obj)];
        // collectChildren is non-const on XdbObject; the walk itself only
        // reads. const_cast on a pointer we own mutably at the call site
        // (см. docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<model::XdbObject*>(obj)->collectChildren(
            [&](const QString&, model::XdbObject* child) { self(child); });
    };
    visitAll(root);

    // Widgets separately, through effectiveChildren: that is what the canvas
    // and the tree lay out, prototype-sourced children included, and depth
    // means nothing if it is measured over a different set of children.
    std::unordered_set<const model::Widget*> widgetsSeen;
    const auto visitWidgets = [&](this auto&& self, const model::Widget* w, int depth) -> void {
        if (w == nullptr || !widgetsSeen.insert(w).second)
            return;
        ++out.widgets;
        out.maxDepth = std::max(out.maxDepth, depth);
        const QString name = QString::fromStdString(w->Name);
        if (name.isEmpty())
            ++out.unnamed;
        else
            ++names[name];
        if (w->Header.Prototype.target != nullptr || !w->Header.Prototype.href.empty())
            ++out.fromPrototype;
        for (const render::EffectiveChild& ch : render::effectiveChildren(*w))
            self(ch.widget, depth + 1);
    };
    // The root is either a widget itself or an addon whose Form is one.
    if (const auto* asWidget = dynamic_cast<const model::Widget*>(root); asWidget != nullptr) {
        visitWidgets(asWidget, 1);
    } else {
        // The same non-const collectChildren as above, on the same document's
        // own object; the walk only reads (см. docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<model::XdbObject*>(root)->collectChildren(
            [&](const QString&, model::XdbObject* child) {
                if (const auto* w = dynamic_cast<const model::Widget*>(child); w != nullptr)
                    visitWidgets(w, 1);
            });
    }

    out.byClass.reserve(static_cast<std::size_t>(byClass.size()));
    for (auto it = byClass.cbegin(); it != byClass.cend(); ++it)
        out.byClass.push_back({.type = it.key(), .count = it.value()});
    std::ranges::sort(out.byClass, [](const ClassCount& a, const ClassCount& b) {
        return a.count != b.count ? a.count > b.count : a.type < b.type;
    });

    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (it.value() > 1)
            out.duplicateNames.push_back({.name = it.key(), .count = it.value()});
    std::ranges::sort(out.duplicateNames, [](const DuplicateName& a, const DuplicateName& b) {
        return a.count != b.count ? a.count > b.count : a.name < b.name;
    });
    return out;
}

} // namespace aoui::app::stats
