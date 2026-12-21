#pragma once

#include <functional>

#include "model/widget_types.h"

namespace aoui::emu {

// The descriptor and these panels share the sandbox snapshot's lifetime.
// Only the content uses the full height. The container can cap its viewport.
class TextContainerContent final : public model::WidgetPanel {
public:
    explicit TextContainerContent(const model::WidgetTextContainer& source) : container(source) {}
    std::reference_wrapper<const model::WidgetTextContainer> container;
};

} // namespace aoui::emu
