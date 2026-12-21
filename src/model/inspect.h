#pragma once

#include <algorithm>
#include <any>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "base/fs_util.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "reflect/meta.h"
#include "reflect/scalar_text.h"
#include "reflect/traits.h"

// Reflection-driven inspection: turn any annotated aggregate into a property
// tree for the inspector, and enumerate an XdbObject's child references for the
// object tree. Both reuse for_each_member, so adding a model field automatically
// surfaces in the UI -- no per-type code.
namespace aoui::reflect {

#if defined(__cpp_impl_reflection)
namespace meta = std::meta;
#endif
// (without reflection, `meta::info` below resolves to the parse-only stand-in
// aoui::reflect::meta from reflect/meta.h)

// --- property tree (inspector) ---------------------------------------------

// Lifetime contract: the closures below capture raw pointers into the
// inspected object graph, so a node tree is only valid for the current graph
// shape and must be rebuilt whenever the graph changes.
struct PropertyNode {
    QString name;
    QString value;
    QString typeName;       // the member's C++ type, shown as a tooltip
    QString ownerType;      // XDB type the member is declared in (API docs key)
    bool editable = false;
    bool empty = false;     // the node's own value is unset/default (for the hide-empty filter)
    bool fileRef = false;   // a TextRef / [[=FileRef]] leaf -- the inspector offers a file browser
    bool color = false;     // a packed "0xaarrggbb" leaf -- the inspector offers a colour picker
    QStringList enumValues; // choices for a combo editor (enums, bool); empty otherwise
    QString refTypeName;    // for a Ref leaf: the target type T's identifier; else empty
    std::function<bool(const QString&)> setter; // null unless an editable leaf
    // For an editable Ref leaf: read/write the (target, href) pair directly, so
    // the model can re-point it at a picked object (target stays type-erased).
    std::function<std::pair<model::XdbObject*, std::string>()> refGet;
    std::function<void(model::XdbObject*, std::string)> refSet;
    // For an editable vector node: mutate the underlying std::vector. The model
    // rebuilds the subtree afterwards (indices/links change); sibling element
    // setters dangle after a reallocation until that rebuild.
    std::function<void()> vectorAdd;         // append a default-constructed element
    std::function<void(int)> vectorRemove;   // erase element i
    std::function<void(int, int)> vectorSwap; // swap elements i and j (reorder)
    // Whole-vector copy in/out, so collection edits can be undone by restoring
    // a snapshot (the closures point at graph data and outlive model rebuilds).
    std::function<std::any()> vectorSnapshot;
    std::function<void(const std::any&)> vectorRestore;

    bool optionalLike = false;  // backed by std::optional: setter("") resets it
    QString inheritedValue;     // resolved from the prototype chain when unset here
    // Multi-selection annotation, filled by the inspector the way
    // inheritedValue is: the selected objects hold different values here, so
    // the row shows a placeholder instead of one of them.
    bool differsAcrossSelection = false;
    // For a Ref<T> / TextRef vector: append an element pointing at a file
    // (collection "Add from file…"); null for other vectors.
    std::function<void(model::XdbObject*)> vectorAddRef;
    std::function<void(std::filesystem::path)> vectorAddTextRef;
    std::vector<std::unique_ptr<PropertyNode>> children;
    PropertyNode* parent = nullptr;
    int row = 0;
};

// The fixed set of choices for a leaf of type V, if it has one (enum
// identifiers, or true/false for bool); empty for free-form scalars.
template <typename V>
[[nodiscard]] QStringList enumChoices() {
    QStringList out;
    if constexpr (std::is_enum_v<V>) {
        for (const std::string_view sv : reflect::enum_names<V>())
            out << qstr(sv);
    } else if constexpr (std::is_same_v<V, bool>) {
        out << QStringLiteral("false") << QStringLiteral("true");
    }
    return out;
}

// Member label: DisplayName annotation if present, else the identifier.
template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_label();

// ---- reflective machinery (body) -------------------------------------------
// (see the parseability contract in reflect/meta.h)
#if defined(__cpp_impl_reflection)

template <meta::info Mem>
AOUI_META_CONSTEVAL std::string_view member_label() {
    std::string_view label = meta::identifier_of(Mem);
    template for (constexpr auto a : std::define_static_array(meta::annotations_of(Mem))) {
        if constexpr (meta::has_template_arguments(meta::type_of(a)) &&
                      meta::template_of(meta::remove_const(meta::type_of(a))) == ^^DisplayName) {
            using A = [: meta::type_of(a) :];
            constexpr A dn = meta::extract<A>(a);
            label = std::define_static_string(dn.value.view());
        }
    }
    return label;
}

#endif // __cpp_impl_reflection

template <typename T>
void appendMembers(T& obj, std::vector<std::unique_ptr<PropertyNode>>& out);

// The phantom target type T of a Ref<T> (kept for its identifier; T may be
// incomplete here, so we only read its name, never dereference it).
template <typename>
struct ref_inner;
template <typename U>
struct ref_inner<model::Ref<U>> {
    using type = U;
};

template <typename V>
void fillLeaf(PropertyNode& node, V& value, bool editable) {
    node.editable = editable;
    if constexpr (ScalarLike<V>) {
        node.value = scalarText(value);
        node.empty = node.value.isEmpty();
        node.enumValues = enumChoices<V>();
        if (editable)
            node.setter = [p = &value](const QString& s) { return parseScalar(*p, s); };
    } else if constexpr (is_specialization_v<V, model::Ref>) {
        node.value = QString::fromStdString(value.href);
        node.empty = value.href.empty() && value.target == nullptr;
        constexpr std::string_view tname = type_identifier<typename ref_inner<V>::type>();
        node.refTypeName = qstr(tname);
        if (editable) {
            node.setter = [p = &value](const QString& s) {
                p->href = s.toStdString();
                p->target = nullptr;
                return true;
            };
            node.refGet = [p = &value] {
                return std::pair<model::XdbObject*, std::string>{p->target, p->href};
            };
            node.refSet = [p = &value](model::XdbObject* o, std::string href) {
                p->target = o;
                p->href = std::move(href);
            };
        }
    } else if constexpr (std::is_same_v<V, model::TextRef>) {
        node.value = QString::fromStdString(value.href);
        node.empty = value.empty();
        node.fileRef = true; // a text/script href -- offer a file browser in the editor
        if (editable)
            node.setter = [p = &value](const QString& s) { p->href = s.toStdString(); return true; };
    }
}

template <typename U>
void fillVectorElement(PropertyNode& child, U& elem, bool editable) {
    if constexpr (ScalarLike<U> || is_specialization_v<U, model::Ref> ||
                  std::is_same_v<U, model::TextRef>) {
        fillLeaf(child, elem, editable);
    } else if constexpr (std::is_class_v<U>) {
        appendMembers(elem, child.children);
    }
}

// Unpack a packed "0xaarrggbb" string into {a,r,g,b} (0..255); malformed input
// resets to opaque white (the C# WidgetLayer.ResetColor default).
[[nodiscard]] inline std::array<int, 4> parseArgb(std::string_view s) {
    constexpr std::array<int, 4> kOpaqueWhite{255, 255, 255, 255};
    constexpr std::size_t kPackedLength = 10; // "0x" plus eight hex digits
    if (s.size() != kPackedLength || !(s.starts_with("0x") || s.starts_with("0X")))
        return kOpaqueWhite;
    std::array<int, 4> out = kOpaqueWhite;
    const std::string_view digits = s.substr(2);
    for (auto&& [i, channel] : std::views::enumerate(out)) {
        // Two hex digits per channel. from_chars wants (first, last), and the
        // pair's own end IS that last -- no `first + 2` to keep in step.
        const std::string_view pair = digits.substr(static_cast<std::size_t>(i) * 2, 2);
        const char* const last = std::to_address(pair.end());
        unsigned byte = 0;
        const auto [ptr, ec] = std::from_chars(std::to_address(pair.begin()), last, byte, 16);
        if (ec != std::errc{} || ptr != last)
            return kOpaqueWhite;
        channel = static_cast<int>(byte);
    }
    return out;
}

[[nodiscard]] inline std::string formatArgb(const std::array<int, 4>& c) {
    const auto& [a, r, g, b] = c;
    const auto low8 = [](int channel) { return static_cast<unsigned>(channel) & 0xffu; };
    return std::format("0x{:02x}{:02x}{:02x}{:02x}", low8(a), low8(r), low8(g), low8(b));
}

// Give a packed-color string four editable A/R/G/B child leaves; each setter
// re-packs the shared string (serialization keeps writing the single value).
inline void appendColorComponents(PropertyNode& parent, std::string& color, bool editable) {
    static constexpr std::array<const char*, 4> kNames{"Color A", "Color R", "Color G", "Color B"};
    const std::array<int, 4> unpacked = parseArgb(color);
    // Name and value walk together; the position that comes with them is the
    // channel the setter re-packs, and it is a position in a four-long array.
    for (const auto [i, channel] : std::views::enumerate(std::views::zip(kNames, unpacked))) {
        const auto& [name, value] = channel;
        auto child = std::make_unique<PropertyNode>();
        child->name = QString::fromLatin1(name);
        child->value = QString::number(value);
        child->editable = editable;
        if (editable)
            child->setter = [p = &color, i](const QString& s) {
                std::array<int, 4> c = parseArgb(*p);
                std::span{c}.subspan(static_cast<std::size_t>(i)).front() =
                    std::clamp(s.toInt(), 0, 255);
                *p = formatArgb(c);
                return true;
            };
        parent.children.push_back(std::move(child));
    }
}

template <typename T>
void appendMembers(T& obj, std::vector<std::unique_ptr<PropertyNode>>& out) {
    for_each_member(obj, [&]<meta::info Mem>(auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>() && !has_annotation<Browsable, Mem>()) {
            constexpr bool editable = !has_annotation<ReadOnly, Mem>();
            auto node = std::make_unique<PropertyNode>();
            node->name = qstr(member_label<Mem>());
            node->typeName = qstr(member_type_name<Mem>());
            node->ownerType = qstr(member_owner_name<Mem>());

            if constexpr (ScalarLike<V> || is_specialization_v<V, model::Ref> ||
                          std::is_same_v<V, model::TextRef>) {
                if constexpr (std::is_same_v<V, std::string> && has_annotation<ColorRGBA, Mem>()) {
                    // A packed color: the row itself is a colour-picker leaf (swatch
                    // + hex + dialog); it also keeps four editable A/R/G/B children.
                    node->value = scalarText(value);
                    node->empty = node->value.isEmpty();
                    node->color = true;
                    node->editable = editable;
                    if (editable)
                        node->setter = [p = &value](const QString& s) {
                            *p = formatArgb(parseArgb(s.toStdString())); // normalise any 0xaarrggbb
                            return true;
                        };
                    appendColorComponents(*node, value, editable);
                } else {
                    fillLeaf(*node, value, editable);
                    // A plain string member tagged [[=FileRef]] (e.g. UITexture.binaryFile)
                    // is an href to a file too, even though it is not a TextRef.
                    if constexpr (has_annotation<FileRef, Mem>())
                        node->fileRef = true;
                }
                out.push_back(std::move(node));
            } else if constexpr (is_specialization_v<V, std::optional>) {
                using U = typename V::value_type;
                node->empty = !value.has_value();
                if constexpr (ScalarLike<U>) {
                    node->optionalLike = true;
                    node->editable = editable;
                    node->value = value.has_value() ? scalarText(*value) : QString();
                    node->enumValues = enumChoices<U>();
                    if (editable)
                        node->setter = [p = &value](const QString& s) {
                            if (s.isEmpty()) {
                                p->reset();
                                return true;
                            }
                            U tmp{};
                            if (!parseScalar(tmp, s))
                                return false;
                            *p = tmp;
                            return true;
                        };
                } else if constexpr (std::is_class_v<U>) {
                    if (value.has_value())
                        appendMembers(*value, node->children);
                }
                out.push_back(std::move(node));
            } else if constexpr (is_specialization_v<V, std::vector>) {
                using U = typename V::value_type;
                int i = 0;
                for (auto& elem : value) {
                    auto child = std::make_unique<PropertyNode>();
                    child->name = QStringLiteral("[%1]").arg(i++);
                    fillVectorElement(*child, elem, editable);
                    node->children.push_back(std::move(child));
                }
                node->value = QStringLiteral("%1 item(s)").arg(value.size());
                node->empty = value.empty();
                if (editable) {
                    if constexpr (std::is_copy_constructible_v<U>) {
                        node->vectorSnapshot = [p = &value]() -> std::any { return *p; };
                        // Pointer any_cast: a type mismatch is a no-op instead of an
                        // exception escaping the std::function. Snapshots of vector<Ref<T>>
                        // keep raw target pointers -- valid under registry-lifetime ownership.
                        node->vectorRestore = [p = &value](const std::any& s) {
                            if (const auto* v = std::any_cast<std::vector<U>>(&s))
                                *p = *v;
                        };
                    }
                    if constexpr (std::is_default_constructible_v<U>)
                        node->vectorAdd = [p = &value] { p->emplace_back(); };
                    node->vectorRemove = [p = &value](int idx) {
                        if (idx >= 0 && idx < static_cast<int>(p->size()))
                            p->erase(p->begin() + idx);
                    };
                    node->vectorSwap = [p = &value](int a, int b) {
                        const int n = static_cast<int>(p->size());
                        if (a >= 0 && b >= 0 && a < n && b < n)
                            std::swap((*p)[static_cast<std::size_t>(a)],
                                      (*p)[static_cast<std::size_t>(b)]);
                    };
                    if constexpr (is_specialization_v<U, model::Ref>) {
                        node->vectorAddRef = [p = &value](model::XdbObject* o) {
                            U ref;
                            ref.target = o;
                            p->push_back(ref);
                        };
                    } else if constexpr (std::is_same_v<U, model::TextRef>) {
                        node->vectorAddTextRef = [p = &value](const std::filesystem::path& full) {
                            model::TextRef t;
                            t.directory = full.parent_path();
                            t.file = io::pathToUtf8(full.filename());
                            t.href = t.file;
                            p->push_back(t);
                        };
                    }
                }
                out.push_back(std::move(node));
            } else if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string>) {
                appendMembers(value, node->children);
                node->empty = true; // a nested group survives only if a child does
                out.push_back(std::move(node));
            }
        }
    });
}

// Drop every node that is empty (unset / default) and has no surviving
// descendant -- the "hide empty properties" filter. Returns whether anything
// was kept, so a group with all-empty children is pruned too. Re-link rows
// afterwards (the caller does, via linkTree).
[[nodiscard]] inline bool pruneEmpty(std::vector<std::unique_ptr<PropertyNode>>& nodes) {
    std::erase_if(nodes, [](std::unique_ptr<PropertyNode>& n) {
        const bool keptChild = pruneEmpty(n->children);
        return n->empty && !keptChild;
    });
    return !nodes.empty();
}

// Set parent/row links so the tree can back a QAbstractItemModel.
inline void linkTree(std::vector<std::unique_ptr<PropertyNode>>& nodes, PropertyNode* parent) {
    int row = 0;
    for (auto& n : nodes) {
        n->parent = parent;
        n->row = row++;
        linkTree(n->children, n.get());
    }
}

template <typename T>
[[nodiscard]] std::vector<std::unique_ptr<PropertyNode>> buildProperties(T& obj) {
    std::vector<std::unique_ptr<PropertyNode>> out;
    appendMembers(obj, out);
    linkTree(out, nullptr);
    return out;
}

// --- child references (object tree) ----------------------------------------
// (model::XdbObject is forward-declared via model/ref.h.)

using ChildVisitor = std::function<void(const QString&, model::XdbObject*)>;

template <typename T>
void collectChildRefs(const T& obj, const ChildVisitor& visit, const QString& prefix = {}) {
    for_each_member(obj, [&]<meta::info Mem>(const auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>()) {
            const QString label = prefix + qstr(member_name<Mem>());
            if constexpr (is_specialization_v<V, model::Ref>) {
                if (value.target != nullptr)
                    visit(label, value.target);
            } else if constexpr (is_specialization_v<V, std::vector>) {
                using U = typename V::value_type;
                if constexpr (is_specialization_v<U, model::Ref>) {
                    int i = 0;
                    for (const auto& r : value) {
                        if (r.target != nullptr)
                            visit(label + QStringLiteral("[%1]").arg(i), r.target);
                        ++i;
                    }
                } else if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string> &&
                                     !std::is_same_v<U, model::TextRef>) {
                    int i = 0;
                    for (const auto& e : value)
                        collectChildRefs(e, visit, label + QStringLiteral("[%1].").arg(i++));
                }
            } else if constexpr (is_specialization_v<V, std::optional>) {
                using U = typename V::value_type;
                if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string> &&
                              !std::is_same_v<U, model::TextRef>)
                    if (value.has_value())
                        collectChildRefs(*value, visit, label + QLatin1Char('.'));
            } else if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string> &&
                                 !std::is_same_v<V, model::TextRef>) {
                collectChildRefs(value, visit, label + QLatin1Char('.'));
            }
        }
    });
}

// --- inline TextRefs (file payloads) ----------------------------------------
// The file edges collectChildRefs does not cover: format .txt files, scripts,
// localized texts. A cross-addon copy walks these to carry the payloads along.

using TextRefVisitor = std::function<void(const model::TextRef&)>;

template <typename T>
void collectTextRefs(const T& obj, const TextRefVisitor& visit) {
    for_each_member(obj, [&]<meta::info Mem>(const auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<V, model::TextRef>) {
            visit(value);
        } else if constexpr (is_specialization_v<V, model::Ref>) {
            // an object edge; the target is walked as its own object
        } else if constexpr (is_specialization_v<V, std::vector>) {
            using U = typename V::value_type;
            if constexpr (std::is_same_v<U, model::TextRef>) {
                for (const auto& e : value)
                    visit(e);
            } else if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string> &&
                                 !is_specialization_v<U, model::Ref>) {
                for (const auto& e : value)
                    collectTextRefs(e, visit);
            }
        } else if constexpr (is_specialization_v<V, std::optional>) {
            using U = typename V::value_type;
            if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string>)
                if (value.has_value())
                    collectTextRefs(*value, visit);
        } else if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string>) {
            collectTextRefs(value, visit);
        }
    });
}

} // namespace aoui::reflect
