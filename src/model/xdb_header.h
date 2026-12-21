#pragma once

#include <optional>

#include "model/ref.h"

namespace aoui::model {

class XdbObject; // Prototype points back into the object graph (Ref needs only a forward decl)

// The "(Header)" sub-object every XDB resource carries. `isPrototype` only ever
// persists when true (the C# setter collapses false -> unset), modelled here as
// an optional that callers leave empty for "not a prototype".
struct XdbHeader {
    std::optional<bool> isPrototype;
    Ref<XdbObject> Prototype;
};

} // namespace aoui::model
