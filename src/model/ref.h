#pragma once

#include <string>

#include "reflect/meta.h" // ReflectableClass: a leaf, no model/ include cycle

namespace aoui::model {

class XdbObject;

// A non-owning, href-serialized reference into the object graph.
//
// The target is type-erased to XdbObject* so the serializer never needs the
// referenced type to be complete -- a forward declaration of `T` is enough to
// declare a Ref<T> member. This keeps the widget headers free of include cycles
// (a Widget references WidgetLayer references ... references Widget). The phantom
// `T` documents the expected concrete type; recover it with
// `dynamic_cast<T*>(ref.target)` where T is complete. The concept holds for an
// incomplete class too (is_class needs no definition), which is the point.
template <reflect::ReflectableClass T>
struct Ref {
    XdbObject* target = nullptr; // owned by the object registry, not by this Ref
    std::string href;            // game-ready relative path as written to XDB

    [[nodiscard]] bool empty() const { return target == nullptr && href.empty(); }
};

} // namespace aoui::model
