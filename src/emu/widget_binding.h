#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QRectF>
#include <QString>

#include "emu/stock_interface.h"
#include "emu/widget_registry.h"

struct lua_State;

namespace aoui::model {
class Widget;
class WidgetControl3D;
}

namespace aoui::io { class ClientInterface; }

namespace aoui::emu {

class EffectRunner;
class GraphSnapshot;
class LayerColors;
class LayerTextures;
class LuaVm;
struct PeerWidgets;
class SandboxLayout;
class TextFormats;
class TextValues;
class Transforms;

// Exposes the sandbox graph's widgets to Lua as the client's native widget
// objects, on top of which the game's own WidgetCore scripts build TWidget.
//
// They are full userdata rather than tables for three reasons the client's
// scripts depend on: WidgetCore probes arbitrary method names with
// `type(widget[key]) == "function"`, so __index must be a table of functions;
// a destroyed widget must raise on every method except IsValid, so the handle
// is validated on each call rather than being a bare pointer; and
// GetInstanceId must return a value usable as a table key for the lifetime of
// the widget, which is the registry record's address.
// Whether a lookup goes one level down or through the whole subtree -- the
// third argument the client's GetChildChecked/GetChildUnchecked take.
enum class Recursion : std::uint8_t { One, Deep };

class WidgetBinding {
public:
    // Everything the widget methods need beyond the widgets themselves: where
    // new ones are adopted (CreateChildByDesc), where they end up on screen
    // (GetRealRect), and every store of what a script has done to them -- the
    // text it wrote, the effects it plays, the colour and texture it painted,
    // the format it replaced. Every one of them outlives the VM: the runtime
    // owns them all and tears the Lua state down first.
    //
    // Passed as one group rather than as seven references in a row: they are
    // one thing (the run's state, beside the graph), the list only ever grows
    // as the emulator learns to model more, and a designated initializer at the
    // single call site names each one where a positional argument would not.
    // Carried as reference_wrappers and not as plain references: a reference
    // member would make the bundle unassignable (C.12), while the wrapper still
    // says "these are all present" -- which a pointer would not.
    struct Stores {
        std::reference_wrapper<WidgetRegistry> registry;
        std::reference_wrapper<SandboxLayout> layout;
        std::reference_wrapper<TextValues> textValues;
        std::reference_wrapper<EffectRunner> effects;
        std::reference_wrapper<Transforms> transforms;
        std::reference_wrapper<LayerColors> colours;
        std::reference_wrapper<LayerTextures> textures;
        std::reference_wrapper<TextFormats> formats;
    };
    WidgetBinding(LuaVm& vm, Stores stores);

    using TextBounds = std::unordered_map<const model::Widget*, QRectF>;
    void publishTextBounds(TextBounds bounds) { previousText_ = std::move(bounds); }
    [[nodiscard]] QRectF previousTextBounds(const model::Widget& widget) const {
        const auto it = previousText_.find(&widget);
        return it == previousText_.end() ? QRectF{} : it->second;
    }

    // The Lua state keeps a pointer to this binding, so a copy would be a
    // second identity for the same widgets -- and a move would leave that
    // pointer dangling, so the binding stays where it was built.
    WidgetBinding(const WidgetBinding&) = delete("the binding is installed into one Lua state");
    WidgetBinding& operator=(const WidgetBinding&) = delete("the binding is installed into one Lua state");
    WidgetBinding(WidgetBinding&&) = delete("the Lua state points at this binding");
    WidgetBinding& operator=(WidgetBinding&&) = delete("the Lua state points at this binding");
    ~WidgetBinding() = default;

    // Pushes the (cached) userdata for `widget`. One object per widget, so
    // `==` between two lookups of the same widget holds.
    void push(lua_State* L, model::Widget& widget);

    // The widget at `index`, or a raised Lua error if it was destroyed.
    [[nodiscard]] static model::Widget& check(lua_State* L, int index);
    [[nodiscard]] static model::WidgetControl3D& checkControl3D(lua_State* L, int index);

    // Pushes a WidgetDesc for `templateWidget` -- what GetWidgetDesc returns
    // and what a widget group hands out for its named templates.
    static void pushDescriptor(lua_State* L, model::Widget& templateWidget);

    // The addon's system name, which its widgets report through GetAddonName --
    // as text, spoken to Lua in the addon's own encoding like every other name.
    // Known only once an addon is loaded, and the binding is built before that.
    void setAddonName(QString name) { addonName_ = std::move(name); }

    [[nodiscard]] WidgetRegistry& registry() const { return *registry_; }
    // Where the widgets ended up: GetRealRect answers from it, and it rebuilds
    // itself whenever a script moved something.
    [[nodiscard]] SandboxLayout& layout() const { return *layout_; }
    [[nodiscard]] TextValues& textValues() const { return *values_; }
    [[nodiscard]] EffectRunner& effects() const { return *effects_; }
    // The angle and text scale a run has applied -- state the document has no
    // field for and the canvas does not draw (see transforms.h).
    [[nodiscard]] Transforms& transforms() const { return *transforms_; }
    // What the run has painted widgets with (SetBackgroundColor).
    [[nodiscard]] LayerColors& colours() const { return *colours_; }
    [[nodiscard]] LayerTextures& textures() const { return *textures_; }
    // The markup a run put on a TextView with SetFormat, in place of its file.
    [[nodiscard]] TextFormats& formats() const { return *formats_; }

    [[nodiscard]] model::Widget* makeStateForm(model::Widget* main);
    [[nodiscard]] bool isStateForm(const model::Widget& widget) const { return stateForm_ == &widget; }
    [[nodiscard]] std::vector<model::Widget*> stateForms();
    [[nodiscard]] model::Widget* stateForm() const { return stateForm_; }
    void setClientInterface(io::ClientInterface* source,
                            std::function<void(std::string_view, model::Widget&)> onForm);
    void registerClientWidgets(model::Widget& widget, const QString& addon);
    [[nodiscard]] QString clientOwner(const model::Widget& widget) const;
    [[nodiscard]] bool clientInterfaceActive() const { return clientInterface_ != nullptr; }


    // The stand-in main form the run hands out for another addon's interface
    // (common.GetAddonMainForm), one per name asked for. Null before the first
    // ask; makeStockForm builds and remembers it, and needs a snapshot to adopt
    // it into, so it answers null when no graph is loaded.
    [[nodiscard]] model::Widget* stockForm(std::string_view addonName) const;
    [[nodiscard]] model::Widget* makeStockForm(std::string_view addonName, QString* missing = nullptr);

    // The model type a mapped stock class constructs: "PanelSafe" -> a
    // WidgetPanel, apitype spelling in, model tag out. Null for an empty,
    // unknown or WidgetSafe class -- the caller keeps its guessing panel.
    [[nodiscard]] static std::unique_ptr<model::XdbObject> standInModelFor(const QString& apitype);

    // stateMainForm still walks only the local layout. GetAddonMainForm
    // addresses other members directly through the set's handle registry.
    void setPeerWidgets(PeerWidgets* peers) { peerWidgets_ = peers; }
    void setPeerAddons(std::vector<QString> names) { peers_ = std::move(names); }
    [[nodiscard]] const std::vector<QString>& peerAddons() const { return peers_; }
    [[nodiscard]] bool isPeerAddon(const QString& name) const {
        return std::ranges::find(peers_, name) != peers_.end();
    }

    // How strictly the run holds an ask about the client's interface against
    // the map of it (stock_interface.h). Set once, before the addon loads.
    void setStockPolicy(stock::Policy policy) { stockPolicy_ = policy; }
    [[nodiscard]] stock::Policy stockPolicy() const { return stockPolicy_; }

    // Which stock addons the run has unloaded (StateUnloadManagedAddon). Their
    // forms answer `false` to GetAddonMainForm, as the card says an unloaded
    // addon's does, and the widgets under them are gone.
    enum class AddonState : std::uint8_t { Loaded, Unloaded };
    void setStockAddonState(const QString& addonName, AddonState state);
    void reloadStockAddon(const QString& addonName);
    void setStockStateNotifier(std::function<void(const QString&, AddonState)> notifier) {
        stockStateNotifier_ = std::move(notifier);
    }
    [[nodiscard]] bool stockLoaded(const QString& addonName) const {
        return !unloadedStock_.contains(addonName);
    }

    // Where `widget` sits in the client's own tree ("Plates/Party/Member01"),
    // or an empty string for a widget that is not part of it. This is what
    // makes an ask checkable: a name alone cannot be looked up in a tree.
    [[nodiscard]] QString stockPathOf(const model::Widget& widget) const;

    // Builds the children the map gives `widget`, once. Called before any
    // question about children is answered, because a child that exists in the
    // client has to exist here before GetChildUnchecked can find it -- that
    // asymmetry (Checked minted, Unchecked did not) was the whole defect.
    // `deep` walks the rest of the subtree, for a recursive lookup.
    void materialiseStockChildren(model::Widget& widget, Recursion deep = Recursion::One);

    // Whether `widget` belongs to one of those stand-in forms -- itself or
    // anything under it. Only there does asking for a child that does not exist
    // mint one instead of raising: the client's own interface really does have
    // those children, and an addon that reaches into it (to hide a stock frame,
    // to hang a marker off the 3D view) has to get something back or it dies on
    // the first line. Inside the addon's OWN graph a miss stays an error -- that
    // is how a typo gets caught.
    [[nodiscard]] bool isStockInterface(const model::Widget& widget) const;

    // Builds a named child under `parent` and adopts it into the run's graph.
    [[nodiscard]] model::Widget* makeStandInChild(model::Widget& parent, std::string_view name);

    // Whether this widget is one of those minted children. Such a widget stands
    // for one of an unknown class, so it answers the whole documented widget
    // surface rather than one type's -- see ApiNames::everyWidgetMethod.
    [[nodiscard]] bool isStandIn(const model::Widget& widget) const {
        return standIns_.contains(&widget);
    }

    // The parent chain of a PUSHED ELEMENT, as the client answers it: element →
    // slot → area → container, two real widgets deep. Healer's config rows
    // climb GetParent four times from a row's button to reach the container
    // (and work in the game), so the flat "element's parent IS the container"
    // answer sent that walk past the container into a widget with no
    // GetElementCount. The wrappers are real adopted panels, but they hang off
    // RECORDS only (registry.linkInternal): not drawn, not laid out, not found
    // by child search -- the client's own internals are just as invisible.
    // Returns the slot for a live element, null for everything else; minted
    // lazily, one area per container, one slot per element in each area.
    [[nodiscard]] model::Widget* elementParentChain(model::Widget& element);

    // What a wrapper stands between: a slot wraps its one element, an area
    // wraps every element of its container. Child search looks THROUGH a
    // wrapper with these -- an addon that climbed to a slot and asks it for a
    // child by name must find the element's subtree there, as it does in the
    // client (PetsSearch2 does exactly that). Empty for ordinary widgets.
    [[nodiscard]] std::vector<model::Widget*> wrappedElements(const model::Widget& widget) const;

    // Retires the Lua handles that named destroyed widgets: each cached handle
    // gets the dead metatable, whose __index holds NOTHING. Reading a method
    // off a dead handle answers nil from then on -- which is what lets the
    // guard a published addon actually writes (`if widget.IsVisible then`)
    // take its no-branch, as it evidently does in the client. A dead handle
    // passed as an ARGUMENT still raises "widget is destroyed" (checkWidget).
    void retireHandles(lua_State* L, std::span<const model::Widget* const> gone);

    // The scene selected by object.SetControl3DForProjected for this Lua state.
    void setProjectionControl(model::WidgetControl3D& widget) { projectionControl_ = &widget; }
    [[nodiscard]] const model::WidgetControl3D* projectionControl() const {
        return projectionControl_;
    }

    // Which widget holds the keyboard focus (WidgetSafe:SetFocus / IsFocused).
    // One at a time, as a keyboard has: setting it on one takes it off whoever
    // had it, and null means nobody does. A real change is told to whoever
    // listens (setFocusNotifier) -- the runtime, which owns the reactions an
    // edit field declares for it -- with the widget that lost it and the one
    // that got it.
    void setFocused(model::Widget* widget) {
        model::Widget* const was = std::exchange(focused_, widget);
        if (was != widget && focusNotifier_)
            focusNotifier_(was, widget);
    }
    void setFocusNotifier(std::function<void(model::Widget* lost, model::Widget* got)> notifier) {
        focusNotifier_ = std::move(notifier);
    }
    [[nodiscard]] const model::Widget* focused() const { return focused_; }
    // The focused widget when it is a field a keystroke means something to.
    // Null otherwise -- typing at a panel is typing at nothing, which is what
    // the client does with it too.
    [[nodiscard]] model::Widget* focusedField() const;

    // The addon's one parking place for widgets it is not using at the moment
    // (mainForm:GetFactoryCache) -- built on first ask and kept for the run.
    // Null when no graph is loaded, since there is nothing to adopt it into.
    [[nodiscard]] model::Widget* factoryCache();
    [[nodiscard]] bool isFactoryCache(const model::Widget& widget) const {
        return factoryCache_ == &widget;
    }

    // Where widgets a script creates are adopted. Null until a graph is loaded,
    // in which case CreateChildByDesc raises rather than leaking an orphan.
    void setSnapshot(GraphSnapshot* snapshot) { snapshot_ = snapshot; }

    // WidgetSafe:SetOnShowNotification -- "счётчик запросов у виджета
    // увеличивается на 1 / уменьшается на 1". A refcount, not a flag, because
    // two independent parts of an addon can both ask about the same widget and
    // the first to stop must not silence the second.
    void setShowNotification(const model::Widget& widget, bool wanted);
    [[nodiscard]] bool notifiesShow(const model::Widget& widget) const;
    [[nodiscard]] bool hasShowObservers(const model::Widget& widget) const;
    void notifyPeers(const model::Widget& widget, bool shown) const;

    // The runtime handles visibility changes for input and for opted-in Lua events.
    void setShowNotifier(std::function<void(model::Widget&)> notifier) {
        showNotifier_ = std::move(notifier);
    }
    void noteShown(model::Widget& widget) const {
        if (showNotifier_)
            showNotifier_(widget);
    }
    [[nodiscard]] GraphSnapshot* snapshot() const { return snapshot_; }
    [[nodiscard]] const QString& addonName() const { return addonName_; }

private:
    TextBounds previousText_;
    PeerWidgets* peerWidgets_ = nullptr;
    std::unordered_map<const model::Widget*, int> showNotifications_;
    std::function<void(model::Widget&)> showNotifier_;
    std::function<void(model::Widget*, model::Widget*)> focusNotifier_;

    lua_State* vmState_;
    WidgetRegistry* registry_;
    SandboxLayout* layout_;
    TextValues* values_;
    EffectRunner* effects_;
    Transforms* transforms_;
    LayerColors* colours_;
    LayerTextures* textures_;
    TextFormats* formats_;
    model::Widget* stateForm_ = nullptr;
    GraphSnapshot* snapshot_ = nullptr;
    QString addonName_;
    io::ClientInterface* clientInterface_ = nullptr;
    std::function<void(std::string_view, model::Widget&)> onClientForm_;
    std::function<void(const QString&, AddonState)> stockStateNotifier_;
    std::unordered_map<const model::Widget*, QString> clientOwners_;
    void retireClientForm(const QString& addonName);
    std::unordered_map<std::string, model::Widget*> stockForms_;
    std::vector<QString> peers_;
    stock::Policy stockPolicy_ = stock::Policy::Lenient;
    std::unordered_map<const model::Widget*, QString> stockPaths_;
    std::unordered_set<const model::Widget*> materialised_;
    std::set<QString> unloadedStock_;
    std::unordered_set<const model::Widget*> standIns_;
    // The element wrapper chain (elementParentChain): one area per container,
    // one slot per element in that area, both minted on the first GetParent ask -- and the
    // reverse maps, which is what lets child search look through a wrapper.
    std::unordered_map<const model::Widget*, model::Widget*> elementAreas_;
    using ElementSlots = std::unordered_map<const model::Widget*, model::Widget*>;
    std::unordered_map<const model::Widget*, ElementSlots> slotsByArea_;
    std::unordered_map<const model::Widget*, model::Widget*> slotElement_;
    std::unordered_map<const model::Widget*, model::Widget*> areaContainer_;
    model::Widget* factoryCache_ = nullptr;
    model::WidgetControl3D* projectionControl_ = nullptr;
    model::Widget* focused_ = nullptr;
};

// Pushes `widget` using the binding installed in `L`. Free rather than a member
// because the things that need it -- an event payload carrying a WidgetSafe
// field, a widget method reached from another module -- hold a Lua state and a
// widget, and no way to reach the binding except through that state.
void pushWidget(lua_State* L, model::Widget& widget);

// The run's widget binding, for the few libraries that live outside this file
// and still need what only it holds -- mission.SetPortraitBackgroundTexture
// writes a widget's background layer, and the mission library is in
// host_world.cpp. Only valid once a binding has been installed into `L`.
[[nodiscard]] WidgetBinding& bindingFor(lua_State* L);

} // namespace aoui::emu
