#pragma once

#include <unordered_map>
#include <utility>

#include "emu/graph_snapshot.h"
#include "model/ui_addon.h"

namespace aoui::emu {

// One launch owns one arena. Build descriptors and live widget trees together,
// so moving the arena into the runtime also preserves descriptorOf() links.
// Registration, Lua and client HUD callbacks run later on the runtime thread.
struct PreparedSandbox {
    GraphSnapshot graph;
    GraphSnapshot::InstanceTree primary;
    std::unordered_map<const model::Widget*, model::Widget*> stock;
    const model::UIAddon* source = nullptr;
    GraphSnapshot* installed = nullptr;

    static PreparedSandbox*& current() {
        static thread_local PreparedSandbox* prepared = nullptr;
        return prepared;
    }

    static GraphSnapshot::InstanceTree buildAddon(GraphSnapshot& sandbox,
                                                  const model::UIAddon& addon) {
        sandbox = GraphSnapshot::clone(addon);
        sandbox.discardInvalidTiledLayers();
        auto* copy = dynamic_cast<model::UIAddon*>(sandbox.root());
        auto* form = copy ? dynamic_cast<const model::Widget*>(copy->Form.target) : nullptr;
        if (!form)
            return {};
        const auto instances = sandbox.instantiate(*form);
        copy->Form.target = instances.root;
        return instances;
    }

    static model::Widget* buildForm(GraphSnapshot& sandbox, const model::Widget& descriptor) {
        const auto* resource = dynamic_cast<model::Widget*>(sandbox.ownClone(descriptor));
        return resource ? sandbox.instantiate(*resource).root : nullptr;
    }

    // Only the intended runtime can consume each tree, and only once. A reload
    // or a peer created during a debugger stop must get a fresh instance.
    static model::Widget* takeForm(GraphSnapshot& sandbox, const model::Widget& descriptor) {
        if (auto* prepared = current(); prepared && prepared->installed == &sandbox) {
            const auto tree = prepared->stock.extract(&descriptor);
            if (!tree.empty())
                return tree.mapped();
        }
        return buildForm(sandbox, descriptor);
    }
};

} // namespace aoui::emu
