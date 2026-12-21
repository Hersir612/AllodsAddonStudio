#pragma once

#include <QString>

#include "app/AddonDocument.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"

// Finding things in the open document by the names a person uses.
//
// Shared rather than repeated: the MCP tools and the Lua plugin API both take a
// widget by NAME, and a second copy of "depth first, first match wins" is a
// second chance for the two to disagree about which widget "Root" means -- in a
// tree where duplicate names are legal (the document statistics found eight of
// them in ModernUI) that disagreement would be silent.
namespace aoui::app {

// The addon's form, which is where a widget tree starts. Null when nothing is
// open, or when what is open is not an addon.
[[nodiscard]] inline model::Widget* formOf(const AddonDocument& document) {
    const auto* const addon = dynamic_cast<model::UIAddon*>(document.root());
    return addon == nullptr ? nullptr : dynamic_cast<model::Widget*>(addon->Form.target);
}

// Depth-first by name. Widget names are what a person types and what the tree
// shows, so they are what a tool takes; the first match wins, as the editor's
// own reveal does.
[[nodiscard]] inline model::Widget* widgetNamed(model::Widget* root, const QString& name) {
    if (root == nullptr)
        return nullptr;
    if (QString::fromStdString(root->Name) == name)
        return root;
    for (const model::Ref<model::Widget>& child : root->Children) {
        auto* const target = dynamic_cast<model::Widget*>(child.target);
        if (model::Widget* found = widgetNamed(target, name); found != nullptr)
            return found;
    }
    return nullptr;
}

} // namespace aoui::app
