#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "emu/world_ids.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/inherit.h"

// Per-widget bookkeeping the model itself does not carry: who the parent is
// (Children is a one-way vector of refs), who owns the widget, whether a
// script has destroyed it, and -- for a scrollable container -- which of its
// children are its elements and in what order.
namespace aoui::emu {

// Which end of a container's list a push goes to. The client has PushBack and
// PushFront, and a bool at the call site would read as neither.
enum class ElementEnd : std::uint8_t { Front, Back };

class WidgetRegistry {
public:
    WidgetRegistry() = default;
    explicit WidgetRegistry(std::function<bool(const CombatTarget&)> exists)
        : subjectExists_(std::move(exists)) {}
    // Records are handed out to Lua as light userdata (GetInstanceId), so their
    // addresses must never move and must never be reused for another widget --
    // hence a deque that only ever grows.
    struct Record {
        model::Widget* widget = nullptr;
        model::Widget* parent = nullptr;
        // Who created it. Set once, when the record first learns a parent, and
        // never changed afterwards: the client forbids changing an owner
        // ("Владельцем становится текущий виджет ... Менять владельца
        // нельзя"). This is who a container hands an element back to.
        model::Widget* owner = nullptr;
        bool internal = false;
        bool alive = true;
        // A script may hide a stock frame even while its subject is absent.
        bool hiddenByScript = false;
        // The number GetId reports: "номер созданного виджета", handed out in
        // creation order and never reused, exactly as the docs promise
        // ("освободившиеся значения повторно не назначаются"). Distinct from
        // GetInstanceId, which is an opaque table key rather than a number --
        // LibDnD does arithmetic on this one to build its own ids.
        std::uint32_t id = 0;
    };

    [[nodiscard]] Record& recordFor(model::Widget& widget) {
        if (const auto it = byWidget_.find(&widget); it != byWidget_.end())
            return *it->second;
        Record& record = records_.emplace_back(Record{.widget = &widget, .id = ++lastId_});
        byWidget_.emplace(&widget, &record);
        return record;
    }

    [[nodiscard]] const Record* find(const model::Widget& widget) const {
        const auto it = byWidget_.find(&widget);
        return it == byWidget_.end() ? nullptr : it->second;
    }

    // Registers `root` and its whole subtree, recording parents. Re-running it
    // after the tree changed refreshes the links; existing records are reused,
    // so Lua handles stay valid.
    void index(model::Widget& root, model::Widget* parent = nullptr) {
        indexSubtree(root, parent);
        touch();
    }

    // The graph's version. Bumped by everything a script does that can move a
    // widget or change who is under the cursor, so a cached layout knows to
    // rebuild without anyone having to remember to invalidate it by hand.
    [[nodiscard]] std::uint64_t revision() const { return revision_; }
    void touch() { ++revision_; }
    [[nodiscard]] bool isInternal(const model::Widget& w) const {
        const auto* record = find(w);
        return record != nullptr && record->internal;
    }

    // Releasing an element or marker substitutes its immutable owner for its
    // current parent. No combination of those edges may lead back to the child.
    [[nodiscard]] bool wouldCycle(const model::Widget& child, const model::Widget& parent) const {
        std::vector<const model::Widget*> pending{&parent};
        std::unordered_set<const model::Widget*> seen;
        while (!pending.empty()) {
            const auto* step = pending.back();
            pending.pop_back();
            if (step == &child)
                return true;
            if (const auto* record = find(*step); record != nullptr && seen.insert(step).second) {
                if (record->parent != nullptr)
                    pending.push_back(record->parent);
                if (record->owner != nullptr && record->owner != record->parent)
                    pending.push_back(record->owner);
            }
        }
        return false;
    }

    struct WorldWidget {
        const model::WidgetControl3D* control = nullptr;
        std::optional<CombatTarget> subject{};
        bool visibleUnattached = false;
        struct Position {
            double x{};
            double y{};
            double z{};
        };
        struct Size {
            double x{};
            double y{};
        };
        std::optional<Position> position{};
        std::optional<Size> size{};
    };
    [[nodiscard]] const WorldWidget* worldWidget(const model::Widget& widget) const {
        const auto it = worldWidgets_.find(&widget);
        return it == worldWidgets_.end() ? nullptr : &it->second;
    }
    void setWorldPosition(const model::Widget& widget, WorldWidget::Position position) {
        worldWidgets_.at(&widget).position = position;
        touch();
    }
    void setWorldSize(const model::Widget& widget, WorldWidget::Size size) {
        worldWidgets_.at(&widget).size = size;
        touch();
    }
    [[nodiscard]] bool worldWidgetVisible(const model::Widget& w) const {
        const auto it = worldWidgets_.find(&w);
        if (it == worldWidgets_.end())
            return true;
        const WorldWidget& entry = it->second;
        // Slots are never reused. Once the subject is gone the marker is
        // unattached, even if its addon did not handle EVENT_UNITS_CHANGED.
        return entry.visibleUnattached ||
               (entry.subject && subjectExists_ && subjectExists_(*entry.subject));
    }
    [[nodiscard]] bool inWorldScene(const model::Widget& w) const {
        return worldWidgets_.contains(&w);
    }
    [[nodiscard]] bool belongsTo3D(const model::Widget& w, const model::Widget& control) const {
        const auto it = worldWidgets_.find(&w);
        return it != worldWidgets_.end() && it->second.control == &control;
    }
    [[nodiscard]] bool addWorldWidget(const model::Widget& w,
                                      const model::WidgetControl3D& control) {
        if (inWorldScene(w))
            return belongsTo3D(w, control);
        if (isInternal(w) || containerOf(w) != nullptr ||
            dynamic_cast<const model::WidgetForm*>(&w) != nullptr || containsScene(w))
            return false;
        worldWidgets_.emplace(&w, WorldWidget{.control = &control});
        touch();
        return true;
    }
    void removeWorldWidget(const model::Widget& w) {
        if (worldWidgets_.erase(&w) == 0)
            return;
        returnToOwner(w);
        touch();
    }
    void removeWorldWidgetsOf(const model::Widget& control) {
        for (auto it = worldWidgets_.begin(); it != worldWidgets_.end();) {
            const auto& [widget, state] = *it++;
            if (state.control == &control)
                removeWorldWidget(*widget);
        }
    }
    void bindWorldWidget(const model::Widget& w, const model::WidgetControl3D& control,
                         const CombatTarget& subject) {
        if (const auto it = worldWidgets_.find(&w); it != worldWidgets_.end() &&
                                                    it->second.control == &control &&
                                                    subjectExists_ && subjectExists_(subject)) {
            it->second.subject = subject;
            touch();
        }
    }
    void detachWorldWidget(const model::Widget& w, const CombatTarget& subject) {
        if (const auto it = worldWidgets_.find(&w);
            it != worldWidgets_.end() && it->second.subject == subject) {
            it->second.subject.reset();
            touch();
        }
    }
    void detachWorldWidgetsOf(const CombatTarget& subject) {
        for (auto& entry : worldWidgets_)
            if (entry.second.subject == subject) {
                entry.second.subject.reset();
                touch();
            }
    }
    void showUnattached(const model::Widget& w, bool visible) {
        if (const auto it = worldWidgets_.find(&w); it != worldWidgets_.end()) {
            it->second.visibleUnattached = visible;
            touch();
        }
    }

    [[nodiscard]] const model::WidgetTextStyle* styleOverride(const model::Widget& w) const {
        const auto it = styles_.find(&w);
        return it == styles_.end() ? nullptr : &it->second;
    }
    void setStyleOverride(const model::Widget& w, const model::WidgetTextStyle& style) {
        styles_.insert_or_assign(&w, style);
        touch();
    }

    // FactoryCache:CreateChildByDesc(..., noParent=true) still owns the
    // instance, but GetParent must return nil until the caller places it.
    void indexUnparented(model::Widget& w, model::Widget& owner) {
        learnOwner(recordFor(w), owner);
        index(w);
    }

    // The button variant a script selected with SetVariant. Runtime state, like
    // the parent link: the XDB carries the variants, not which one is showing.
    void setVariant(const model::Widget& button, int variant) {
        variants_[&button] = variant;
        touch();
    }
    [[nodiscard]] int variantOf(const model::Widget& button) const {
        const auto it = variants_.find(&button);
        return it == variants_.end() ? 0 : it->second;
    }

    // The name the engine gives a widget at runtime, which is not the one its
    // XDB carries. Empty for everything an author named themselves.
    [[nodiscard]] std::string_view runtimeNameOf(const model::Widget& widget) const {
        const auto it = runtimeNames_.find(&widget);
        return it == runtimeNames_.end() ? std::string_view{} : std::string_view{it->second};
    }

    // Where a script has put a slider's knob (SetPos / GetPos). Runtime state
    // for the same reason the variant is: the XDB says how many steps there
    // are, the run says which one is current.
    void setSliderPos(const model::Widget& slider, float pos) {
        sliderPos_[&slider] = pos;
        touch();
    }
    [[nodiscard]] float sliderPos(const model::Widget& slider) const {
        const auto it = sliderPos_.find(&slider);
        return it == sliderPos_.end() ? 0.0F : it->second;
    }

    // Where the caret sits in an edit field, and which CSS class its selection
    // is drawn with. Runtime state for the same reason the slider's knob is:
    // the XDB says how the field looks, the run says where the cursor got to.
    //
    // The position is stored RAW and clamped where it is read, because the
    // text it is a position INTO can change under it -- a script that sets the
    // caret to the end and then shortens the text has not moved the caret.
    void setCursorPos(const model::Widget& field, int pos) {
        cursorPos_[&field] = pos;
        touch();
    }
    [[nodiscard]] int cursorPos(const model::Widget& field) const {
        const auto it = cursorPos_.find(&field);
        return it == cursorPos_.end() ? 0 : it->second;
    }

    void setSelectionClass(const model::Widget& field, std::string name) {
        selectionClasses_[&field] = std::move(name);
        touch();
    }
    [[nodiscard]] std::string_view selectionClass(const model::Widget& field) const {
        const auto it = selectionClasses_.find(&field);
        return it == selectionClasses_.end() ? std::string_view{} : std::string_view{it->second};
    }

    // Who created `widget`, or null for a graph root. Not the parent: a widget
    // re-homed by AddChild keeps its owner.
    [[nodiscard]] model::Widget* ownerOf(const model::Widget& widget) const {
        const Record* const record = find(widget);
        return record == nullptr ? nullptr : record->owner;
    }

    // ---- container elements -------------------------------------------------
    // The list a container keeps: WHICH of its children are its elements, and
    // in what order. Runtime state, like the button variant -- the XDB declares
    // an empty container and a script fills it (PushBack).
    //
    // The elements are real Children as well, because only a child is laid out,
    // drawn and picked; this vector is what says which of them the container
    // owns the POSITION of, and in which order At() counts them. Draw order
    // still follows Priority, so the two orders are deliberately independent.

    [[nodiscard]] bool pushElement(model::Widget& container, model::Widget& element,
                                   ElementEnd end) {
        if (!reparent(element, container))
            return false;
        std::vector<model::Widget*>& list = elements_[&container];
        list.insert(end == ElementEnd::Front ? list.begin() : list.end(), &element);
        containerOfElement_[&element] = &container;
        touch();
        return true;
    }

    // False when `position` is past the end -- the caller raises, as the client
    // does for an out-of-range index.
    [[nodiscard]] bool insertElement(model::Widget& container, model::Widget& element,
                                     std::size_t position) {
        if (position > elementCount(container) || !reparent(element, container))
            return false;
        std::vector<model::Widget*>& list = elements_[&container];
        // attach() may have removed the element from this very list, so the
        // position is re-checked against the list as it is now.
        const std::size_t at = std::min(position, list.size());
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), &element);
        containerOfElement_[&element] = &container;
        touch();
        return true;
    }

    enum class Reorder : std::uint8_t { Move, Swap };
    [[nodiscard]] bool reorderElements(model::Widget& container, int first, int second,
                                       Reorder op) {
        const auto it = elements_.find(&container);
        if (it == elements_.end() || first < 1 || second < 1 ||
            std::cmp_greater(first, it->second.size()) ||
            std::cmp_greater(second, it->second.size()))
            return false;
        const auto a = it->second.begin() + (first - 1);
        const auto b = it->second.begin() + (second - 1);
        if (op == Reorder::Swap)
            std::iter_swap(a, b);
        else if (a < b)
            std::rotate(a, a + 1, b + 1);
        else if (b < a)
            std::rotate(b, a, a + 1);
        touch();
        return true;
    }

    [[nodiscard]] std::span<model::Widget* const> elementsOf(
        const model::Widget& container) const {
        const auto it = elements_.find(&container);
        return it == elements_.end() ? std::span<model::Widget* const>{}
                                     : std::span<model::Widget* const>(it->second);
    }

    [[nodiscard]] std::size_t elementCount(const model::Widget& container) const {
        return elementsOf(container).size();
    }

    [[nodiscard]] model::Widget* elementAt(const model::Widget& container,
                                           std::size_t index) const {
        const std::span<model::Widget* const> list = elementsOf(container);
        return index < list.size() ? list.subspan(index).front() : nullptr;
    }

    // The container `element` currently belongs to, or null -- IsContain, and
    // the "already in a container" refusal PushBack owes the docs.
    // Points `widget`'s RECORD at a parent without touching anybody's Children.
    // For the element wrapper chain (widget_binding.h, elementParentChain):
    // the wrappers exist only for GetParent to climb, so linking them through
    // Children would put them into layout, drawing and child search -- three
    // places the client's own internals never appear either.
    void linkInternal(model::Widget& widget, model::Widget& parent) {
        auto& record = recordFor(widget);
        record.parent = &parent;
        record.internal = true;
        learnOwner(record, parent);
    }

    [[nodiscard]] model::Widget* containerOf(const model::Widget& element) const {
        const auto it = containerOfElement_.find(&element);
        return it == containerOfElement_.end() ? nullptr : it->second;
    }

    // Takes the element out of whatever container holds it and hands it back to
    // its owner ("будет неявно вызван Owner:AddChild"); one in no container is
    // left alone.
    void releaseElement(model::Widget& element) {
        const model::Widget* const container = containerOf(element);
        if (container == nullptr)
            return;
        forgetElement(element);
        returnToOwner(element);
        touch();
    }

    void releaseAllElements(model::Widget& container) {
        const auto it = elements_.find(&container);
        if (it == elements_.end())
            return;
        // Handing an element back re-enters the maps, so the list is copied
        // before it is walked.
        const std::vector<model::Widget*> taken = it->second;
        for (model::Widget* element : taken)
            if (element != nullptr)
                releaseElement(*element);
        elements_.erase(&container);
        touch();
    }

    // The scroll a script asked for, stored UNCLAMPED: the clamp needs the
    // laid-out content, which needs the layout, which needs this registry --
    // so the raw number lives here and is clamped where it is read.
    void setRequestedOffset(const model::Widget& container, float offset) {
        offsets_[&container] = offset;
        touch();
    }

    [[nodiscard]] float requestedOffset(const model::Widget& container) const {
        const auto it = offsets_.find(&container);
        return it == offsets_.end() ? 0.0F : it->second;
    }

    // Makes `parent` the parent of `widget`, unlinking it from whatever it
    // hung under before -- AddChild, and the attachment CreateChildByDesc does
    // for the widget it just built.
    [[nodiscard]] bool reparent(model::Widget& widget, model::Widget& parent) {
        if (wouldCycle(widget, parent))
            return false;
        attach(widget, parent);
        return true;
    }

    // Marks `widget` and everything below it destroyed and unlinks it from its
    // parent. Memory is never freed here -- the snapshot owns it and the canvas
    // may still hold the pointer until the frame ends. Answers everything it
    // killed, so the binding can retire the Lua handles that named them (the
    // handles' methods vanish, which is what lets a published guard like
    // `if widget.IsVisible then ...` fire the way it does in the client).
    [[nodiscard]] std::vector<const model::Widget*> destroy(model::Widget& widget) {
        // Decide membership before any implicit RemoveItems / RemoveAllWidget3D
        // changes the tree. Thus a scene and its markers can occur in either
        // sibling order. Ordinary borrowed children die; borrowed elements and
        // markers survive unless reached through their owner's lifetime.
        const auto dying = destructionSet(widget);
        for (auto* node : dying) {
            releaseAllElements(*node);
            if (const auto* scene = dynamic_cast<const model::WidgetControl3D*>(node))
                removeWorldWidgetsOf(*scene);
            for (const auto* child : childrenOf(*node))
                if (inWorldScene(*child))
                    returnToOwner(*child); // its staging parent dies, its scene need not
        }
        for (auto* node : dying)
            recordFor(*node).alive = false;
        for (auto* node : dying)
            retire(*node);
        touch();
        return {dying.begin(), dying.end()};
    }

    [[nodiscard]] bool alive(const model::Widget& widget) const {
        const Record* const record = find(widget);
        return record != nullptr && record->alive;
    }

    // Children as the canvas sees them: prototype-inherited ones included and
    // ordered by Priority, so the tree a script walks matches the preview.
    [[nodiscard]] static std::vector<model::Widget*> childrenOf(const model::Widget& widget) {
        std::vector<model::Widget*> out;
        for (const render::EffectiveChild& child : render::effectiveChildren(widget))
            out.push_back(&instanceOf(child));
        return out;
    }

private:
    [[nodiscard]] static model::Widget& instanceOf(const render::EffectiveChild& child) {
        // Layout exposes a const view of an instance owned by the mutable run
        // snapshot (see docs/guideline-exceptions.md#5).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        return *const_cast<model::Widget*>(child.widget);
    }

    void learnOwner(Record& record, model::Widget& owner) {
        if (record.owner == nullptr) {
            record.owner = &owner;
            owned_[&owner].push_back(record.widget);
        }
    }

    void returnToOwner(const model::Widget& widget) {
        const auto* record = find(widget);
        if (record != nullptr && record->owner != nullptr && record->parent != record->owner)
            attach(*record->widget, *record->owner);
    }

    void attach(model::Widget& widget, model::Widget& parent) {
        auto& record = recordFor(widget);
        forgetElement(widget);
        unlinkFromParent(record);
        parent.Children.push_back({.target = &widget, .href = {}});
        if (record.owner == nullptr)
            index(widget, &parent); // first attachment indexes a fresh instance's subtree
        else {
            record.parent = &parent;
            touch();
        }
    }

    static void unlinkFromParent(Record& record) {
        if (auto* parent = record.parent; parent != nullptr) {
            const auto remove = [&](model::Widget& source) {
                return std::erase_if(source.Children,
                                     [&](const auto& ref) { return ref.target == record.widget; });
            };
            // Inherited child lists live on this instance's private prototype
            // layers; the live parent is still the instance, not the layer.
            if (remove(*parent) == 0)
                for (const auto* layer : render::prototypeChain(*parent)) {
                    auto* next = dynamic_cast<model::Widget*>(layer->Header.Prototype.target);
                    if (next != nullptr && remove(*next) != 0)
                        break;
                }
            record.parent = nullptr;
        }
    }
    [[nodiscard]] static bool containsScene(const model::Widget& w) {
        std::vector<const model::Widget*> pending{&w};
        std::unordered_set<const model::Widget*> visited;
        while (!pending.empty()) {
            const auto* widget = pending.back();
            pending.pop_back();
            if (dynamic_cast<const model::WidgetControl3D*>(widget) != nullptr)
                return true;
            if (visited.insert(widget).second)
                for (const auto& child : render::effectiveChildren(*widget))
                    pending.push_back(child.widget);
        }
        return false;
    }
    void indexSubtree(model::Widget& root, model::Widget* parent) {
        Record& record = recordFor(root);
        record.parent = parent;
        // The first parent a record ever learns is its creator, and an owner
        // is set once and never changed.
        if (parent != nullptr)
            learnOwner(record, *parent);
        nameEngineChildren(root);
        for (const auto& child : render::effectiveChildren(root)) {
            auto& instance = instanceOf(child);
            if (!child.direct)
                recordFor(instance).internal = true;
            indexSubtree(instance, &root);
        }
        // Mark existing instances after indexing: a sizing alias must neither
        // create a phantom widget nor change the creation order of GetId().
        if (const auto* sizing = render::sizingChildrenSource(root))
            for (const auto& ref : sizing->sizingWidgets)
                if (const auto it = byWidget_.find(dynamic_cast<const model::Widget*>(ref.target));
                    it != byWidget_.end())
                    it->second->internal = true;
    }

    // The engine gives a container's scrollbar a fixed runtime name -- MDN's
    // own backend says so out loud: "the scrollbar is an engine-internal child
    // named by the HARDCODED __ScrollBar (not the slot's XDB <Name>)". The XDB
    // calls it whatever the author called it, so a script looking for
    // __ScrollBar finds nothing unless the name is aliased here.
    //
    // An alias rather than a synthesized widget: the scrollbar is already a
    // real child (render::detail::subObjects lifts it into effectiveChildren),
    // and adding a second one would shift every sibling's draw order, pick
    // order and rectangle for a name.
    void nameEngineChildren(model::Widget& widget) {
        for (const auto* layer : render::prototypeChain(widget))
            if (const auto* container =
                    dynamic_cast<const model::WidgetScrollableContainer*>(layer))
                if (const auto* bar = dynamic_cast<model::Widget*>(container->scrollBar.target))
                    runtimeNames_.try_emplace(bar, kScrollBarName);
    }

    // Drops `widget` from the list of whatever container held it, without
    // handing it anywhere. The bookkeeping half of releaseElement.
    void forgetElement(const model::Widget& widget) {
        const auto it = containerOfElement_.find(&widget);
        if (it == containerOfElement_.end())
            return;
        if (const auto list = elements_.find(it->second); list != elements_.end())
            std::erase(list->second, &widget);
        containerOfElement_.erase(it);
    }

    [[nodiscard]] std::vector<model::Widget*> destructionSet(model::Widget& root) const {
        std::vector<model::Widget*> nodes{&root};
        std::unordered_set<const model::Widget*> seen{&root};
        const auto include = [&](model::Widget* child) {
            if (seen.insert(child).second)
                nodes.push_back(child);
        };
        // Discovering another child can reallocate nodes; don't retain an iterator.
        std::size_t next = 0;
        while (next < nodes.size()) {
            const auto* node = nodes.at(next++);
            if (const auto it = owned_.find(node); it != owned_.end())
                for (auto* child : it->second)
                    include(child);
            for (auto* child : childrenOf(*node))
                if (containerOf(*child) == nullptr && !inWorldScene(*child))
                    include(child);
        }
        return nodes;
    }

    void retire(model::Widget& widget) {
        auto& record = recordFor(widget);
        if (record.parent != nullptr && alive(*record.parent))
            unlinkFromParent(record);
        record.parent = nullptr;
        if (record.owner != nullptr && alive(*record.owner))
            if (const auto it = owned_.find(record.owner); it != owned_.end())
                std::erase(it->second, &widget);
        owned_.erase(&widget);
        worldWidgets_.erase(&widget);
        styles_.erase(&widget);
        // The record itself stays -- its address is a Lua handle -- but the
        // side maps must not outlive the widget they describe.
        forgetElement(widget);
        elements_.erase(&widget);
        offsets_.erase(&widget);
    }

    std::deque<Record> records_;
    std::unordered_map<const model::Widget*, Record*> byWidget_;
    std::unordered_map<const model::Widget*, std::vector<model::Widget*>> owned_;
    std::unordered_map<const model::Widget*, int> variants_;
    std::unordered_map<const model::Widget*, float> sliderPos_;
    std::unordered_map<const model::Widget*, int> cursorPos_;
    std::unordered_map<const model::Widget*, std::string> selectionClasses_;
    std::unordered_map<const model::Widget*, std::string> runtimeNames_;
    static constexpr const char* kScrollBarName = "__ScrollBar";
    // Container -> its elements, in list order; and the reverse index, so an
    // element can be found without walking every container.
    std::unordered_map<const model::Widget*, std::vector<model::Widget*>> elements_;
    std::unordered_map<const model::Widget*, model::Widget*> containerOfElement_;
    std::unordered_map<const model::Widget*, WorldWidget> worldWidgets_;
    std::function<bool(const CombatTarget&)> subjectExists_{};
    std::unordered_map<const model::Widget*, model::WidgetTextStyle> styles_{};
    std::unordered_map<const model::Widget*, float> offsets_;
    std::uint64_t revision_ = 0;
    std::uint32_t lastId_ = 0;
};

// The client's own name for a widget's runtime type, as apitype() reports it:
// the model tag without its "Widget" prefix, plus "Safe" (WidgetPanel ->
// PanelSafe, WidgetForm -> FormSafe), with the base type staying WidgetSafe.
[[nodiscard]] inline std::string safeTypeName(std::string_view xdbType) {
    constexpr std::string_view kPrefix = "Widget";
    if (xdbType == kPrefix || !xdbType.starts_with(kPrefix))
        return "WidgetSafe";
    return std::string(xdbType.substr(kPrefix.size())) + "Safe";
}

} // namespace aoui::emu
