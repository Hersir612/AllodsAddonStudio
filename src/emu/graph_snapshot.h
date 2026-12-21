#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QDomDocument>
#include <QString>

#include "emu/layer_textures.h"
#include "model/ref.h"
#include "model/textures.h"
#include "model/widget_layer_tiled.h"
#include "model/registry.h"
#include "model/serialize_context.h"
#include "model/widget.h"
#include "model/xdb_object.h"
#include "model/xml.h"
#include "render/inherit.h"

// A private copy of an addon's object graph for the emulator to run against.
//
// Scripts create, move, rename and destroy widgets. None of that may touch the
// document the user is editing: it would dirty the modified marker, invalidate
// the undo commands (which snapshot a parent's whole Children vector and would
// happily restore a pre-run state over script-made widgets) and could reach the
// disk on the next save. So the run gets its own graph, and dropping the
// snapshot ends the run with no trace.
//
// The clone rides the serializer's existing href callbacks rather than a
// hand-written per-type copy: refs are emitted as synthetic keys instead of
// paths and resolved back to clones on the way in, so every future model field
// is copied the day it is added. `file`, `directory` and `isIngame` do not
// serialize (they are SkipProperty) and are carried over explicitly, which is
// what keeps TextRefs -- scripts, format files, localized texts -- pointing at
// the same absolute files as the original.
//
// LIFETIME CONTRACT: objects live until the snapshot is destroyed, and nothing
// is freed in between. The canvas caches raw model::Widget* between frames
// (picks, drag state, selection), so a widget a script "destroyed" must remain
// valid memory; DestroyWidget unlinks it, it does not free it. Do not add
// reclamation here.
namespace aoui::emu {

class GraphSnapshot {
public:
    // Deep-copies `source` and everything reachable from it. The source graph
    // is only read.
    [[nodiscard]] static GraphSnapshot clone(const model::XdbObject& source);

    [[nodiscard]] model::XdbObject* root() const { return root_; }
    [[nodiscard]] std::size_t size() const { return arena_.size(); }

    void discardInvalidTiledLayers() {
        for (const auto& object : arena_) {
            auto* widget = dynamic_cast<model::Widget*>(object.get());
            if (widget == nullptr)
                continue;
            for (auto* ref : {&widget->BackLayer, &widget->FrontLayer}) {
                const auto* layer = dynamic_cast<const model::WidgetLayerTiledTexture*>(ref->target);
                if (layer == nullptr)
                    continue;
                const auto* item = dynamic_cast<const model::UITextureItem*>(layer->textureItem.target);
                const auto* texture = item == nullptr ? nullptr
                    : dynamic_cast<const model::UITexture*>(item->singleTexture.target);
                if (!acceptsLayerTexture(layer, texture))
                    *ref = {};
            }
        }
    }

    // The copy of `source`, or null if it was not part of the cloned graph.
    [[nodiscard]] model::XdbObject* cloneOf(const model::XdbObject* source) const {
        const auto it = bySource_.find(source);
        return it == bySource_.end() ? nullptr : it->second;
    }

    struct InstanceTree {
        model::Widget* root = nullptr;
        std::size_t unshared = 0;
    };
    // At load and at CreateChildByDesc the same structural edge creates one
    // widget per occurrence. Descriptors, layers and textures remain resources.
    [[nodiscard]] InstanceTree instantiate(const model::Widget& widget);

    // A peer importing a template must see the resource, even if its owner
    // has already moved or renamed the instance.
    [[nodiscard]] const model::Widget& descriptorOf(const model::Widget& widget) const {
        const auto it = descriptors_.find(&widget);
        return it == descriptors_.end() ? widget : *it->second;
    }

    // Import another document's descriptors into this run. Instantiate uses
    // these copies so mutations such as SetBackgroundBlendEffect stay within
    // one stock form generation instead of modifying the client's cache.
    [[nodiscard]] model::XdbObject* ownClone(const model::XdbObject& source) {
        auto imported = clone(source);
        auto* const root = imported.root();
        arena_.reserve(arena_.size() + imported.arena_.size());
        for (auto& object : imported.arena_)
            arena_.push_back(std::move(object));
        return root;
    }

    // Adopts an object created during the run (a script's CreateChildByDesc),
    // so it shares the snapshot's lifetime. Returns the raw pointer.
    model::XdbObject* adopt(std::unique_ptr<model::XdbObject> object) {
        model::XdbObject* const raw = object.get();
        arena_.push_back(std::move(object));
        return raw;
    }

private:
    using Instances = std::unordered_map<const model::XdbObject*, model::Widget*>;
    struct Walk {
        std::unordered_set<const model::Widget*> path{};
        std::unordered_set<const model::Widget*> seen{};
        std::vector<std::pair<const model::Widget*, model::Widget*>> created{};
        std::size_t unshared = 0;
    };
    static void remapSizing(model::Widget& layer, const Instances& instances) {
        const auto remap = [&](model::Ref<model::Widget>& ref) {
            if (const auto it = instances.find(ref.target); it != instances.end())
                ref.target = it->second;
        };
        remap(layer.Placement.sizingWidget);
        std::ranges::for_each(layer.Placement.sizingWidgets, remap);
    }
    [[nodiscard]] model::Widget* copyLayer(const model::Widget& source);
    [[nodiscard]] model::Widget* makeInstance(const model::Widget& source, Walk& walk);
    std::vector<std::unique_ptr<model::XdbObject>> arena_;
    std::unordered_map<const model::XdbObject*, model::XdbObject*> bySource_;
    std::unordered_map<const model::Widget*, const model::Widget*> descriptors_;
    model::XdbObject* root_ = nullptr;
};

inline model::Widget* GraphSnapshot::copyLayer(const model::Widget& source) {
    auto copy = model::createByTag(source.xdbType());
    auto* widget = dynamic_cast<model::Widget*>(copy.get());
    if (widget == nullptr)
        return nullptr;
    // Preserve the resource links, including inline TextRefs' directories.
    std::unordered_map<std::string, model::XdbObject*> targets;
    reflect::xml::SaveCtx save;
    save.referrerDir = source.directory;
    save.emitRef = [&](const std::filesystem::path&, model::XdbObject& target, std::string_view) {
        auto key = "@" + std::to_string(targets.size());
        targets.emplace(key, &target);
        return key;
    };
    QDomDocument xml;
    if (!xml.setContent(reflect::xml::writeDocument(source, &save)))
        return nullptr;
    reflect::xml::LoadCtx load;
    load.referrerDir = source.directory;
    load.resolveRef = [&](const std::filesystem::path&, const std::string& key) {
        const auto it = targets.find(key);
        return it != targets.end() ? it->second : nullptr;
    };
    widget->file = source.file;
    widget->directory = source.directory;
    widget->isIngame = source.isIngame;
    widget->readBody(xml.documentElement(), &load);
    arena_.push_back(std::move(copy));
    return widget;
}

inline model::Widget* GraphSnapshot::makeInstance(const model::Widget& source, Walk& walk) {
    if (!walk.path.insert(&source).second)
        return nullptr; // a structural edge back to an ancestor is not a child
    std::vector<const model::Widget*> chain;
    for (const auto* prototype : render::prototypeChain(source)) {
        if (std::ranges::contains(chain, prototype))
            break;
        chain.push_back(prototype);
    }
    // Share a prototype tail containing only scalar/layer/text resources. A
    // prototype that supplies children or sizing references must instead carry
    // the references of this particular instance. Break malformed proto cycles.
    const bool truncated = render::prototypeOf(*chain.back()) != nullptr;
    if (!truncated)
        while (chain.size() > 1 && chain.back()->Children.empty() &&
               render::detail::subObjects(*chain.back()).empty() &&
               chain.back()->Placement.sizingWidgets.empty() &&
               chain.back()->Placement.sizingWidget.empty())
            chain.pop_back();

    std::vector<model::Widget*> layers;
    Instances children;
    const auto firstDescendant = walk.created.size();
    for (const auto* prototype : chain) {
        auto* layer = copyLayer(*prototype);
        if (layer == nullptr) {
            walk.path.erase(&source);
            return nullptr;
        }
        if (!layers.empty())
            layers.back()->Header.Prototype.target = layer;
        layers.push_back(layer);
        // The two edge kinds are structural. A sizing reference is an alias,
        // not a third child; rebind it to the occurrence from its own layer
        // first, then to an occurrence on the rest of the chain.
        Instances local;
        const auto materialise = [&](model::XdbObject*& edge) {
            if (const auto* child = dynamic_cast<const model::Widget*>(edge)) {
                auto* instance = makeInstance(*child, walk);
                local.try_emplace(child, instance);
                children.try_emplace(child, instance);
                edge = instance;
            }
        };
        for (auto& ref : layer->Children)
            materialise(ref.target);
        render::visitSubObjectSlots(*layer, materialise);
        remapSizing(*layer, local);
    }
    if (truncated)
        layers.back()->Header.Prototype = {};
    if (std::ranges::any_of(layers, [](const auto* layer) {
            return !layer->Placement.sizingWidgets.empty() ||
                   !layer->Placement.sizingWidget.empty();
        })) {
        for (const auto& [descriptor, instance] : std::span{walk.created}.subspan(firstDescendant))
            children.try_emplace(descriptor, instance);
        for (auto* layer : layers)
            remapSizing(*layer, children);
    }
    walk.created.emplace_back(&source, layers.front());
    walk.path.erase(&source);
    if (!walk.seen.insert(&source).second)
        ++walk.unshared;
    descriptors_.emplace(layers.front(), &source);
    return layers.front();
}

inline GraphSnapshot::InstanceTree GraphSnapshot::instantiate(const model::Widget& widget) {
    Walk walk;
    auto* root = makeInstance(descriptorOf(widget), walk);
    return {.root = root, .unshared = walk.unshared};
}

inline GraphSnapshot GraphSnapshot::clone(const model::XdbObject& source) {
    GraphSnapshot snapshot;

    // Synthetic ref keys. '@' cannot begin a real href (those are relative
    // paths, or absolute in-game ones starting with '/'), so an unknown href
    // reaching resolveRef is a genuine dangling reference and is left as text.
    std::unordered_map<const model::XdbObject*, std::string> keyOf;
    std::unordered_map<std::string, const model::XdbObject*> sourceOf;
    std::vector<const model::XdbObject*> pending;

    const auto keyFor = [&](const model::XdbObject& object) -> std::string {
        if (const auto it = keyOf.find(&object); it != keyOf.end())
            return it->second;
        std::string key = "@" + std::to_string(keyOf.size());
        keyOf.emplace(&object, key);
        sourceOf.emplace(key, &object);
        pending.push_back(&object);
        return key;
    };

    const auto cloneFor = [&](const model::XdbObject& original) -> model::XdbObject* {
        if (model::XdbObject* const existing = snapshot.cloneOf(&original))
            return existing;
        auto fresh = model::createByTag(original.xdbType());
        if (!fresh)
            return nullptr; // unknown tag: leave the reference dangling, as on load
        // Carried over rather than serialized: these are SkipProperty.
        fresh->file = original.file;
        fresh->directory = original.directory;
        fresh->isIngame = original.isIngame;
        model::XdbObject* const raw = fresh.get();
        snapshot.arena_.push_back(std::move(fresh));
        snapshot.bySource_.emplace(&original, raw);
        return raw;
    };

    static_cast<void>(keyFor(source));
    snapshot.root_ = cloneFor(source);

    // An index walk and not a range-for: emitRef discovers references while the
    // body runs, and keyFor appends them to `pending` -- the vector reallocates
    // under the loop and any iterator into it would be stale by the next pass.
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const model::XdbObject& original = *std::span{pending}.subspan(i).front();
        model::XdbObject* const copy = cloneFor(original);
        if (copy == nullptr)
            continue;

        // Both directions use the original's own directory, so every relative
        // href -- including the TextRefs the emulator needs -- resolves to the
        // same absolute file it did before.
        reflect::xml::SaveCtx save;
        save.referrerDir = original.directory;
        save.emitRef = [&keyFor](const std::filesystem::path&, model::XdbObject& target,
                                 std::string_view) {
            return keyFor(target);
        };
        const QString xml = reflect::xml::writeDocument(original, &save);

        QDomDocument document;
        if (!document.setContent(xml))
            continue;

        reflect::xml::LoadCtx load;
        load.referrerDir = original.directory;
        load.resolveRef = [&](const std::filesystem::path&,
                              const std::string& href) -> model::XdbObject* {
            const auto it = sourceOf.find(href);
            return it == sourceOf.end() ? nullptr : cloneFor(*it->second);
        };
        copy->readBody(document.documentElement(), &load);
    }
    return snapshot;
}

} // namespace aoui::emu
