#pragma once

#include <concepts>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "model/ref.h"
#include "model/registry.h"
#include "model/text_ref.h"
#include "model/xdb_object.h"
#include "reflect/meta.h"
#include "reflect/scalar_text.h"
#include "reflect/traits.h"

namespace aoui::model {

// Cloning and fixing links are separate passes. The owner registers the clone
// before following its references, preserving aliases and cycles.
struct ResourceCopier {
    using Remap = std::function_ref<XdbObject*(const XdbObject*)>;
    std::unique_ptr<XdbObject> (*clone)(const XdbObject&);
    void (*fix)(XdbObject&, Remap);
};

namespace detail {

class RelinkReferences {
public:
    explicit RelinkReferences(ResourceCopier::Remap copy) : copy_(copy) {}

    template <reflect::meta::info>
    void operator()(auto& value) const {
        if constexpr (reflect::ReflectableClass<std::remove_cvref_t<decltype(value)>>)
            visit(value);
    }

    template <reflect::ReflectableClass T>
    void visit(T& object) const {
        if constexpr (reflect::is_specialization_v<T, Ref>) {
            if (object.target)
                object.target = copy_(object.target);
        } else if constexpr (reflect::is_specialization_v<T, std::vector> ||
                             reflect::is_specialization_v<T, std::optional>) {
            if constexpr (reflect::ReflectableClass<typename T::value_type>)
                for (auto& value : object)
                    visit(value);
        } else if constexpr (!reflect::ScalarLike<T> && !std::same_as<T, std::filesystem::path> &&
                             !std::same_as<T, TextRef>) {
            reflect::for_each_member(object, *this);
        }
    }

private:
    ResourceCopier::Remap copy_;
};

} // namespace detail

[[nodiscard]] inline const ResourceCopier& resourceCopier(std::string_view tag) {
    static const auto all = []<std::derived_from<XdbObject>... Ts>(ResourceTypes<Ts...>) {
        std::unordered_map<std::string_view, ResourceCopier> out;
        out.reserve(sizeof...(Ts));
        (out.emplace(
             reflect::type_identifier<Ts>(),
             ResourceCopier{.clone = [](const XdbObject& src) -> std::unique_ptr<XdbObject> {
                                return std::make_unique<Ts>(dynamic_cast<const Ts&>(src));
                            },
                            .fix =
                                [](XdbObject& obj, ResourceCopier::Remap remap) {
                                    detail::RelinkReferences(remap).visit(dynamic_cast<Ts&>(obj));
                                }}),
         ...);
        return out;
    }(kResourceTypes);
    return all.at(tag);
}

} // namespace aoui::model
