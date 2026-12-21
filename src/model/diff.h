#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include <QString>

#include "model/ref.h"
#include "model/text_ref.h"
#include "reflect/meta.h"
#include "reflect/scalar_text.h"
#include "reflect/traits.h"

// Reflective field-level diff -- the compare-two-objects counterpart of the XDB
// (de)serializer. `diffAggregate<T>` walks two objects of the same static type in
// lockstep with for_each_member and records every scalar / optional / vector /
// nested-value member whose content differs; there is no per-type code. Ref and
// vector<Ref> members are skipped here (they are graph edges -- the graph-level
// walk in graph_diff.h pairs the referenced objects and diffs each of them).
namespace aoui::reflect {

#if defined(__cpp_impl_reflection)
namespace meta = std::meta;
#endif
// (without reflection, `meta::info` below resolves to the parse-only stand-in
// aoui::reflect::meta from reflect/meta.h)

struct FieldDelta {
    enum class Kind : std::uint8_t { Changed, Added, Removed };
    Kind kind = Kind::Changed;
    QString path;   // dotted member path within the object (e.g. "Placement.X.Pos")
    QString before; // value on the A side ("" for Added)
    QString after;  // value on the B side ("" for Removed)
};

template <typename T>
void diffAggregate(const T& a, const T& b, const QString& path, std::vector<FieldDelta>& out);

namespace detail {

// A short human-readable spelling of an element value for an Added/Removed row;
// empty for aggregates (their own field rows carry the detail on recursion).
template <typename U>
[[nodiscard]] inline QString elementText(const U& v) {
    if constexpr (ScalarLike<U>)
        return scalarText(v);
    else if constexpr (std::is_same_v<U, model::TextRef>)
        return qstr(v.file);
    else
        return {};
}

template <typename U>
void diffElement(const U& a, const U& b, const QString& path, std::vector<FieldDelta>& out) {
    if constexpr (ScalarLike<U>) {
        const QString sa = scalarText(a), sb = scalarText(b);
        if (sa != sb)
            out.push_back(
                {.kind = FieldDelta::Kind::Changed, .path = path, .before = sa, .after = sb});
    } else if constexpr (std::is_same_v<U, model::TextRef>) {
        const QString fa = qstr(a.file), fb = qstr(b.file);
        if (fa != fb)
            out.push_back(
                {.kind = FieldDelta::Kind::Changed, .path = path, .before = fa, .after = fb});
    } else if constexpr (std::is_class_v<U>) {
        diffAggregate(a, b, path, out); // nested aggregate element
    }
}

} // namespace detail

// ---- reflective machinery (body) -------------------------------------------
// diffAggregate splices member reflections (`a.[:Mem:]`); see the parseability
// contract in reflect/meta.h.
#if defined(__cpp_impl_reflection)

template <typename T>
void diffAggregate(const T& a, const T& b, const QString& path, std::vector<FieldDelta>& out) {
    reflect::for_each_member(a, [&]<meta::info Mem>(const auto& /*aMem*/) {
        // for_each_member yields lvalues of `a`; reach the matching `b` member by
        // splicing the same reflection into b (both are the same static type T).
        const auto& av = a.[:Mem:];
        const auto& bv = b.[:Mem:];
        using V = std::remove_cvref_t<decltype(av)>;
        if constexpr (has_annotation<SkipProperty, Mem>()) {
            // not serialized / not compared (file/directory/isIngame)
        } else {
            const QString name = qstr(member_name<Mem>());
            const QString childPath = path.isEmpty() ? name : path + QLatin1Char('.') + name;
            if constexpr (ScalarLike<V> || std::is_same_v<V, model::TextRef>) {
                detail::diffElement(av, bv, childPath, out);
            } else if constexpr (is_specialization_v<V, model::Ref>) {
                // graph edge -- compared by the graph walk, not here
            } else if constexpr (is_specialization_v<V, std::optional>) {
                if (av.has_value() && !bv.has_value())
                    out.push_back({FieldDelta::Kind::Removed, childPath,
                                   detail::elementText(*av), {}});
                else if (!av.has_value() && bv.has_value())
                    out.push_back({FieldDelta::Kind::Added, childPath, {},
                                   detail::elementText(*bv)});
                else if (av.has_value() && bv.has_value())
                    detail::diffElement(*av, *bv, childPath, out);
            } else if constexpr (is_specialization_v<V, std::vector>) {
                using U = typename V::value_type;
                if constexpr (!is_specialization_v<U, model::Ref>) {
                    const std::size_t n = std::min(av.size(), bv.size());
                    for (std::size_t i = 0; i < n; ++i)
                        detail::diffElement(av[i], bv[i],
                                            childPath + QStringLiteral("[%1]").arg(i), out);
                    for (std::size_t i = n; i < av.size(); ++i)
                        out.push_back({FieldDelta::Kind::Removed,
                                       childPath + QStringLiteral("[%1]").arg(i),
                                       detail::elementText(av[i]), {}});
                    for (std::size_t i = n; i < bv.size(); ++i)
                        out.push_back({FieldDelta::Kind::Added,
                                       childPath + QStringLiteral("[%1]").arg(i), {},
                                       detail::elementText(bv[i])});
                }
            } else if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string>) {
                diffAggregate(av, bv, childPath, out); // nested value aggregate
            }
        }
    });
}

#endif // __cpp_impl_reflection

} // namespace aoui::reflect
