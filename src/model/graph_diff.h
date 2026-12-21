#pragma once

#include <set>
#include <utility>
#include <vector>

#include <QHash>
#include <QSet>
#include <QString>

#include "model/xdb_object.h"
#include "model/diff.h"
#include "reflect/scalar_text.h"

// Graph-level diff: pair the objects of two addon graphs by their child-reference
// edges (the same edges the object tree shows) and, for each matched pair, diff
// their fields with the reflective diffAggregate. Objects that exist on only one
// side are reported added/removed; a matched pair whose concrete type changed is
// reported as a type change. Intended for comparing two addons -- or two versions
// of the same addon across game patches.
namespace aoui::reflect {

struct GraphDelta {
    enum class Kind { FieldChanged, FieldAdded, FieldRemoved, ObjectAdded, ObjectRemoved,
                      TypeChanged };
    Kind kind = Kind::FieldChanged;
    QString path;   // the object's edge path from the root (e.g. "/Form/Children[0]")
    QString field;  // the changed field within the object; empty for object-level rows
    QString before; // value / type on the A side
    QString after;  // value / type on the B side
};

namespace detail {

[[nodiscard]] inline GraphDelta::Kind fieldKind(FieldDelta::Kind k) {
    switch (k) {
        case FieldDelta::Kind::Added: return GraphDelta::Kind::FieldAdded;
        case FieldDelta::Kind::Removed: return GraphDelta::Kind::FieldRemoved;
        case FieldDelta::Kind::Changed: break;
    }
    return GraphDelta::Kind::FieldChanged;
}

using VisitKey = std::pair<const model::XdbObject*, const model::XdbObject*>;

inline void diffGraphImpl(const model::XdbObject* a, const model::XdbObject* b, const QString& path,
                          std::vector<GraphDelta>& out, std::set<VisitKey>& visited) {
    if (a == nullptr && b == nullptr)
        return;
    if (!visited.insert({a, b}).second)
        return; // cycle / shared-object guard (covers the null-sided walks too)

    // A whole object present on only one side: report it, then walk its subtree
    // against the empty side so its descendants are listed as well.
    if (a == nullptr) {
        out.push_back({GraphDelta::Kind::ObjectAdded, path, {}, {}, qstr(b->xdbType())});
        b->collectChildren([&](const QString& label, model::XdbObject* c) {
            diffGraphImpl(nullptr, c, path + QLatin1Char('/') + label, out, visited);
        });
        return;
    }
    if (b == nullptr) {
        out.push_back({GraphDelta::Kind::ObjectRemoved, path, {}, qstr(a->xdbType()), {}});
        a->collectChildren([&](const QString& label, model::XdbObject* c) {
            diffGraphImpl(c, nullptr, path + QLatin1Char('/') + label, out, visited);
        });
        return;
    }

    // Both present but of different concrete type: not field-comparable.
    if (a->xdbType() != b->xdbType()) {
        out.push_back({GraphDelta::Kind::TypeChanged, path, {}, qstr(a->xdbType()),
                       qstr(b->xdbType())});
        return;
    }

    // Field-level diff of this object.
    std::vector<FieldDelta> fields;
    a->diffFields(*b, {}, fields);
    for (const FieldDelta& f : fields)
        out.push_back({fieldKind(f.kind), path, f.path, f.before, f.after});

    // Pair child edges by label (member name + index) and recurse.
    std::vector<std::pair<QString, model::XdbObject*>> ac, bc;
    a->collectChildren([&](const QString& label, model::XdbObject* c) { ac.emplace_back(label, c); });
    b->collectChildren([&](const QString& label, model::XdbObject* c) { bc.emplace_back(label, c); });

    QHash<QString, model::XdbObject*> bByLabel;
    for (const auto& [label, obj] : bc)
        bByLabel.insert(label, obj);
    QSet<QString> aLabels;
    for (const auto& [label, obj] : ac) {
        aLabels.insert(label);
        model::XdbObject* other = bByLabel.value(label, nullptr);
        diffGraphImpl(obj, other, path + QLatin1Char('/') + label, out, visited);
    }
    for (const auto& [label, obj] : bc)
        if (!aLabels.contains(label))
            diffGraphImpl(nullptr, obj, path + QLatin1Char('/') + label, out, visited);
}

} // namespace detail

// Diff two object graphs rooted at `a` (baseline) and `b` (compared), returning
// every field- and object-level difference. Either root may be null.
[[nodiscard]] inline std::vector<GraphDelta> diffGraph(const model::XdbObject* a,
                                                       const model::XdbObject* b) {
    std::vector<GraphDelta> out;
    std::set<detail::VisitKey> visited;
    detail::diffGraphImpl(a, b, QStringLiteral("/"), out, visited);
    return out;
}

} // namespace aoui::reflect
