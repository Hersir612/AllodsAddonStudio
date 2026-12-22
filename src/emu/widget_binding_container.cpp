// The container sections of the widget surface, split out of
// widget_binding.cpp along its own seams: the scrollable container's element
// list, scrolling, the host lookups and the WidgetCore tree walk that share
// its section, and the background/layer surface. The registration tables stay
// in widget_binding.cpp and reach these through widget_binding_parts.h, so
// everything a table names is defined outside the anonymous namespace, and
// the specializations the tables take the address of are explicitly
// instantiated at the bottom of this file.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QString>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/dnd.h"
#include "emu/effects.h"
#include "emu/graph_snapshot.h"
#include "emu/host_common.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/layer_textures.h"
#include "emu/legacy_class.h"
#include "emu/lua_string.h"
#include "emu/peer_widgets.h"
#include "emu/sandbox_layout.h"
#include "emu/screen_geometry.h"
#include "emu/stock_interface.h"
#include "emu/text_formats.h"
#include "emu/texture_ids.h"
#include "emu/widget_binding.h"
#include "emu/widget_binding_parts.h"
#include "emu/widget_registry.h"
#include "io/client_interface.h"
#include "model/blend_effect.h"
#include "model/ref.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_layer.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "render/container_arrange.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/turn.h"

namespace aoui::emu::widgetbinding_detail {

// ---- scrollable container --------------------------------------------------
// A container is a list. A script hands it widgets (PushBack) and the container
// takes over where they sit; taking one back out hands it to its owner rather
// than destroying it, which is what lets an addon pool its rows.
//
// The list lives in the registry next to the parent link, because every way a
// widget can leave the tree must take it out of the list too.

namespace {

[[nodiscard]] model::WidgetScrollableContainer& checkScrollable(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    auto* const container = dynamic_cast<model::WidgetScrollableContainer*>(&widget);
    if (container == nullptr) {
        luaL_error(L, "scrollable container expected");
        std::unreachable();
    }
    return *container;
}

// Why `candidate` may not become an element of `container`, or null when it
// may. The docs refuse a form, an internal widget, a Widget3D and one that is
// already in a container; the container itself and its ancestors are refused
// on top of that, because either would close a cycle in Children and the
// layout walk has no depth guard to survive one.
[[nodiscard]] const char* elementRefusal(const WidgetRegistry& registry,
                                         const model::Widget& container,
                                         const model::Widget& candidate) {
    const int limit = render::elementLimit(container);
    if (limit > 0 && std::cmp_greater_equal(registry.elementCount(container), limit))
        return "container is full";
    if (&container == &candidate)
        return "a container cannot contain itself";
    if (registry.isInternal(candidate))
        return "an internal widget cannot be a container element";
    if (registry.inWorldScene(candidate))
        return "a widget in a 3D scene cannot be a container element";
    if (dynamic_cast<const model::WidgetForm*>(&candidate) != nullptr)
        return "a form cannot be a container element";
    if (registry.containerOf(candidate) != nullptr)
        return "the widget is already in a container";
    return nullptr;
}

int pushElementAt(lua_State* L, ElementEnd end) {
    model::Widget& container = checkScrollable(L);
    model::Widget& element = checkWidget(L, 2);
    WidgetRegistry& registry = bindingOf(L).registry();
    if (const char* const refusal = elementRefusal(registry, container, element);
        refusal != nullptr)
        return luaL_error(L, "%s", refusal);
    if (!registry.pushElement(container, element, end))
        return luaL_error(L, "a container cannot contain its own ancestor");
    return 0;
}

} // namespace

int wScPushBack(lua_State* L) { return pushElementAt(L, ElementEnd::Back); }

int wScPushFront(lua_State* L) { return pushElementAt(L, ElementEnd::Front); }

int wScMove(lua_State* L) {
    return bindingOf(L).registry().reorderElements(checkScrollable(L), indexArgument(L, 2),
                                                   indexArgument(L, 3),
                                                   WidgetRegistry::Reorder::Move)
               ? 0
               : luaL_error(L, "invalid element position");
}

int wScSwap(lua_State* L) {
    return bindingOf(L).registry().reorderElements(checkScrollable(L), indexArgument(L, 2),
                                                   indexArgument(L, 3),
                                                   WidgetRegistry::Reorder::Swap)
               ? 0
               : luaL_error(L, "invalid element position");
}

// Positions passed by Lua start at one; the registry counts from zero.
int wScInsert(lua_State* L) {
    model::Widget& container = checkScrollable(L);
    const int position = indexArgument(L, 2);
    model::Widget& element = checkWidget(L, 3);
    WidgetRegistry& registry = bindingOf(L).registry();
    if (const char* const refusal = elementRefusal(registry, container, element);
        refusal != nullptr)
        return luaL_error(L, "%s", refusal);
    if (position < 1 || static_cast<std::size_t>(position - 1) > registry.elementCount(container))
        return luaL_error(L, "insert position is out of range");
    if (!registry.insertElement(container, element, static_cast<std::size_t>(position - 1)))
        return luaL_error(L, "a container cannot contain its own ancestor");
    return 0;
}

// At( self, pos ) -- nil past the end, rather than an error, which
// is what lets a script walk a list it does not know the length of.
int wScAt(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const int position = indexArgument(L, 2);
    model::Widget* const element =
        position < 1
            ? nullptr
            : bindingOf(L).registry().elementAt(container, static_cast<std::size_t>(position - 1));
    if (element == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    pushWidget(L, *element);
    return 1;
}

int wScElementCount(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(
                           bindingOf(L).registry().elementCount(checkScrollable(L))));
    return 1;
}

int wScElementLimit(lua_State* L) {
    lua_pushinteger(L, render::elementLimit(checkScrollable(L)));
    return 1;
}

int wScIsContain(lua_State* L) {
    model::Widget& container = checkScrollable(L);
    const model::Widget& element = checkWidget(L, 2);
    lua_pushboolean(L, bindingOf(L).registry().containerOf(element) == &container ? 1 : 0);
    return 1;
}

// Remove( self, widget ) -- the widget survives and goes back to its owner.
// A widget that is not in this container is an error, as documented: a script
// that removes the wrong thing should hear about it.
int wScRemove(lua_State* L) {
    model::Widget& container = checkScrollable(L);
    model::Widget& element = checkWidget(L, 2);
    WidgetRegistry& registry = bindingOf(L).registry();
    if (registry.containerOf(element) != &container)
        return luaL_error(L, "the widget is not an element of this container");
    registry.releaseElement(element);
    return 0;
}

int wScRemoveAt(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const int position = indexArgument(L, 2);
    WidgetRegistry& registry = bindingOf(L).registry();
    model::Widget* const element =
        position < 1 ? nullptr
                     : registry.elementAt(container, static_cast<std::size_t>(position - 1));
    if (element == nullptr)
        return luaL_error(L, "no element at this position");
    registry.releaseElement(*element);
    pushWidget(L, *element);
    return 1;
}

namespace {

// PopBack / PopFront on an empty list: the docs do not say what happens, and
// the corpus never asks. A no-op is the safer of the two guesses -- raising
// would stop an addon over a case nobody documented.
int popElementAt(lua_State* L, ElementEnd end) {
    const model::Widget& container = checkScrollable(L);
    WidgetRegistry& registry = bindingOf(L).registry();
    const std::size_t count = registry.elementCount(container);
    if (count == 0)
        return 0;
    model::Widget* const element =
        registry.elementAt(container, end == ElementEnd::Front ? 0 : count - 1);
    if (element == nullptr)
        return 0;
    registry.releaseElement(*element);
    pushWidget(L, *element);
    return 1;
}

} // namespace

int wScPopBack(lua_State* L) { return popElementAt(L, ElementEnd::Back); }

int wScPopFront(lua_State* L) { return popElementAt(L, ElementEnd::Front); }

// RemoveItems( self ) -- empties the list WITHOUT destroying anything, which is
// exactly why an addon can re-push a pooled subset instead of rebuilding rows.
int wScRemoveItems(lua_State* L) {
    bindingOf(L).registry().releaseAllElements(checkScrollable(L));
    return 0;
}

// ForceReposition( self, force ) -- in the client the reposition is deferred to
// the end of the frame unless forced; here the layout is rebuilt lazily off the
// registry's revision and is therefore never stale, so this just materialises
// it. The `force` argument is accepted and ignored for the same reason.
int wScForceReposition(lua_State* L) {
    static_cast<void>(checkScrollable(L));
    static_cast<void>(bindingOf(L).layout().layout());
    return 0;
}

// ---- scrolling -------------------------------------------------------------
// All six answer from SandboxLayout::containerGeometry, the one place that
// turns an element list into lengths -- so what a script reads back and what
// the canvas draws can never drift apart.
//
// A container that is not laid out at all (hidden, or under something hidden)
// has no geometry to answer from. It reports the offset a script asked for, no
// room to scroll, and both slider ends -- the same answers an empty container
// gives, which is what an addon polling a window it has not shown yet expects.

namespace {

// A scroll offset from a script, which may be anything a Lua number can hold.
[[nodiscard]] float offsetFrom(double value) {
    constexpr double kMaxOffset = 1.0e7; // past any content a UI could hold
    if (!(value > 0.0))                  // false for NaN too
        return 0.0F;
    return static_cast<float>(std::min(value, kMaxOffset));
}

} // namespace

int wScGetContainerOffset(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const WidgetBinding& binding = bindingOf(L);
    const auto geometry = binding.layout().containerGeometry(container);
    lua_pushnumber(L, static_cast<lua_Number>(
                          geometry ? geometry->offset
                                   : binding.registry().requestedOffset(container)));
    return 1;
}

// The raw number is stored and the clamp applied on the way out: a script that
// sets an offset before its window has been laid out (so before there is any
// content to clamp against) still gets what it asked for once there is.
int wScSetContainerOffset(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    bindingOf(L).registry().setRequestedOffset(container,
                                               offsetFrom(luaL_checknumber(L, 2)));
    return 0;
}

int wScGetMaxContainerOffset(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const auto geometry = bindingOf(L).layout().containerGeometry(container);
    lua_pushnumber(L, static_cast<lua_Number>(geometry ? geometry->flow.maxOffset() : 0.0F));
    return 1;
}

// EnsureVisible( self, widget ) -- scrolls the minimum that brings the element
// fully into view, and does nothing when it already is. A widget that is not
// an element of this container is ignored rather than refused: the corpus calls
// this through pcall on a row it may not have pushed yet.
int wScEnsureVisible(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const model::Widget& element = checkWidget(L, 2);
    const WidgetBinding& binding = bindingOf(L);
    // The index is taken before anything else is asked of the run: a span into
    // the registry's list must not be held across a call that could touch it.
    const std::span<model::Widget* const> elements =
        binding.registry().elementsOf(container);
    const auto at = std::ranges::find(elements, &element);
    if (at == elements.end())
        return 0;
    const auto index = static_cast<std::size_t>(std::ranges::distance(elements.begin(), at));

    const auto geometry = binding.layout().containerGeometry(container);
    if (!geometry.has_value())
        return 0;
    const auto* const span = atOrNull(geometry->flow.spans, index);
    if (span == nullptr)
        return 0;
    binding.registry().setRequestedOffset(
        container, render::offsetToReveal(geometry->flow, *span, geometry->offset));
    return 0;
}

// "Если контейнер не скроллируется, то всегда true" -- for both ends, so a
// short list reports itself at the top and at the bottom at once.
int wScIsSliderMin(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const auto geometry = bindingOf(L).layout().containerGeometry(container);
    const bool atStart = !geometry.has_value() || !geometry->flow.scrollable() ||
                         geometry->offset <= 0.0F;
    lua_pushboolean(L, atStart ? 1 : 0);
    return 1;
}

int wScIsSliderMax(lua_State* L) {
    const model::Widget& container = checkScrollable(L);
    const auto geometry = bindingOf(L).layout().containerGeometry(container);
    const bool atEnd = !geometry.has_value() || !geometry->flow.scrollable() ||
                       geometry->offset >= geometry->flow.maxOffset();
    lua_pushboolean(L, atEnd ? 1 : 0);
    return 1;
}

// common.GetPosConverterParams() -- the window the addon believes it is in:
// the three sizes of screen_geometry.h, one-to-one until the window is
// resized. The same geometry scales GetRealRect, so an addon that converts
// between the two systems here and reads a real rect there gets one answer.
int hostPosConverterParams(lua_State* L) {
    const ScreenGeometry& screen = bindingOf(L).layout().geometry();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, float>>{
             {"fullVirtualSizeX", screen.fullVirtualWidth()},
             {"fullVirtualSizeY", screen.fullVirtualHeight()},
             {"realSizeX", screen.realWidth},
             {"realSizeY", screen.realHeight},
             {"referenceVirtualSizeX", screen.referenceWidth},
             {"referenceVirtualSizeY", screen.referenceHeight}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

// common.GetAddonMainForm( name ) -- the main form of ANOTHER addon, which is
// how an addon reaches into the client's stock interface (ModernUI asks "Plates"
// for the nameplate frames it replaces).
//
// The card gives it three answers, and the emulator used to give one:
//
//   FormSafe -- the addon's main form
//   false    -- the form is protected, THE ADDON IS UNLOADED, or it has no form
//   nil      -- нет аддона с указанным именем
//
// A form was minted for any name at all, so a typo produced a working window and
// an addon could never find out that the thing it was reaching for was not
// there. Now the registry (stock_interface.h, read out of the client's own
// prelude) answers the first question and StateUnloadManagedAddon the second.
//
// In a joint run, look up user addon forms in the owner registry. Mapped
// client forms and stand-ins continue to belong to the local sandbox.
int hostGetAddonMainForm(lua_State* L) {
    const QString wanted = checkLuaText(L, 1);
    WidgetBinding& binding = bindingOf(L);
    // WidgetCore may replace the Lua global with a wrapper. The API returns
    // the original form instance from the run's graph in either case.
    if (wanted == binding.addonName() && binding.snapshot() != nullptr) {
        const auto* addon = dynamic_cast<const model::UIAddon*>(binding.snapshot()->root());
        auto* form = addon ? dynamic_cast<model::WidgetForm*>(addon->Form.target) : nullptr;
        if (form)
            binding.push(L, *form);
        else
            lua_pushboolean(L, 0);
        return 1;
    }
    const auto name = wanted.toStdString();
    // Unloaded: the client keeps the addon, and answers false for its form.
    // Checked before the cache, because a form handed out earlier must stop
    // being handed out the moment the addon is unloaded.
    if (!binding.stockLoaded(wanted)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (pushPeerForm(L, wanted))
        return 1;
    if (model::Widget* const known = binding.stockForm(name)) {
        binding.push(L, *known);
        return 1;
    }
    model::Widget* const form = binding.makeStockForm(name);
    if (form == nullptr) {
        // Pushed, not omitted. Returning nothing reads as nil at an assignment
        // and raises at `tostring( common.GetAddonMainForm( x ) )` -- "value
        // expected" -- so a function documented to RETURN nil has to push one.
        lua_pushnil(L);
        return 1;
    }
    const stock::Addon* const listed = StockInterface::builtin().addon(wanted);
    if (!binding.clientOwner(*form).isEmpty()) {
        binding.push(L, *form);
        return 1;
    }
    if (listed != nullptr)
        logLine(L, LogLine{.level = LogLine::Level::Info,
                           .kind = LogLine::Kind::StockInterface,
                           .subject = wanted,
                           .text = listed->hasTree
                                       ? QStringLiteral("the client's own '%1', as the map of its "
                                                        "interface records it")
                                             .arg(wanted)
                                       : QStringLiteral("the client has '%1', but no map of its "
                                                        "widgets was captured")
                                             .arg(wanted)});
    else
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = wanted,
                           .text = QStringLiteral("the client's stock interface is not modelled: "
                                                  "%1")
                                       .arg(wanted)});
    binding.push(L, *form);
    return 1;
}

// common.GetStateManagedAddons() -- "информация по аддонам, которыми можно
// управлять": a list of {name, state} for the client's own stock addons.
//
// It used to answer an empty table, on the ground that a run holds one addon.
// That was true about the RUN and false about the client, and it is the client
// the question is about: ModernUI walks this list to unload the stock frames it
// replaces, and an empty list means it silently replaces nothing.
//
// The names are the prelude's state-managed list. NB the prelude lists 179 and
// one in-game capture of this very call came back with 152 -- the client
// evidently filters some out ("нельзя управлять... аддонами, имеющими поддержку
// в коде"), and nothing in the prelude says which. The emulator answers the
// list it can prove and this comment records the difference, rather than
// inventing a filter to make the number match.
int hostStateManagedAddons(lua_State* L) {
    const WidgetBinding& binding = bindingFor(L);
    lua_newtable(L);
    int index = 0;
    const auto append = [&](const QString& name) {
        lua_newtable(L);
        pushLuaText(L, name);
        lua_setfield(L, -2, "name");
        // ADDON_STATE_LOADED = 3, ADDON_STATE_NOT_LOADED = 1: declared where
        // the values are, and answered here in the same order.
        lua_pushinteger(L, binding.stockLoaded(name) ? 3 : 1);
        lua_setfield(L, -2, "state");
        lua_rawseti(L, -2, ++index);
    };
    for (const auto& addon : StockInterface::builtin().addons()) {
        if (addon.kind != stock::Kind::State)
            continue;
        if (binding.clientInterfaceActive() &&
            (legacyClass(addon.name) || addon.name == u"StalkerCartridgeBelt2" ||
             addon.name == u"ProcsVisualization"))
            continue;
        append(addon.name);
    }
    if (binding.clientInterfaceActive()) {
        append(QStringLiteral("ProcsVisualization"));
        for (const auto name : io::ClientInterface::classAddons())
            append(QString::fromUtf8(name));
    }
    return 1;
}

template <ManagedVerb Verb>
int hostStateManagedAddon(lua_State* L) {
    const QString name = checkLuaText(L, 1);
    WidgetBinding& binding = bindingFor(L);
    const stock::Addon* const addon = StockInterface::builtin().addon(name);
    // "Нельзя выгружать главный аддон или аддоны, имеющие поддержку в коде" --
    // and a name the client has no addon for is not one of its addons at all.
    // Both are simply not in the registry, which is the same answer the game
    // gives: nothing happens.
    if (binding.clientInterfaceActive() && legacyClass(name))
        return 0;
    if ((addon == nullptr || addon->kind != stock::Kind::State) &&
        !(binding.clientInterfaceActive() &&
          std::ranges::contains(io::ClientInterface::classAddons(), name.toStdString())))
        return 0;
    const bool loaded = binding.stockLoaded(name);
    // "Можно загружать только не загруженные аддоны", "перезагружать только
    // ... в состоянии LOADED", and the card for Load says outright not to use
    // Unload+Load in place of Reload. So each verb has one legal starting
    // state, and a call from the wrong one does nothing -- as the client does.
    using AddonState = WidgetBinding::AddonState;
    if constexpr (Verb == ManagedVerb::Load) {
        if (!loaded)
            binding.setStockAddonState(name, AddonState::Loaded);
    } else if constexpr (Verb == ManagedVerb::Unload) {
        if (loaded)
            binding.setStockAddonState(name, AddonState::Unloaded);
    } else {
        // Reload: it ends loaded, and the form it hands out afterwards is the
        // same one -- there is nothing under a stand-in form to rebuild.
        if (loaded)
            binding.reloadStockAddon(name);
    }
    return 0; // "возвращаемые значения: нет", for all three
}

template int hostStateManagedAddon<ManagedVerb::Load>(lua_State*);
template int hostStateManagedAddon<ManagedVerb::Unload>(lua_State*);
template int hostStateManagedAddon<ManagedVerb::Reload>(lua_State*);

namespace {

// GetWidgetCoreTree( self, indexFunction, tWidgetByInstanceId ) -- the one
// engine call WidgetCore uses to build its whole TWidget tree in one go.
// Documented shape: a table per widget whose keys are "wt"..Name for NAMED
// children only, with a metatable carrying __index, the raw widget and the id.
// Unnamed widgets take their whole subtree out of the tree with them.
int buildCoreTree(lua_State* L, model::Widget& widget, int indexFunction, int byInstanceId) {
    WidgetBinding& binding = bindingOf(L);
    WidgetRegistry::Record& record = binding.registry().recordFor(widget);

    lua_pushlightuserdata(L, &record);
    lua_rawget(L, byInstanceId);
    if (!lua_isnil(L, -1))
        return 1; // already built: the map memoizes across calls, as documented
    lua_pop(L, 1);

    lua_newtable(L); // the TWidget

    lua_newtable(L); // its metatable
    lua_pushvalue(L, indexFunction);
    lua_setfield(L, -2, "__index");
    binding.push(L, widget);
    lua_setfield(L, -2, "widget");
    lua_pushlightuserdata(L, &record);
    lua_setfield(L, -2, "id");
    lua_setmetatable(L, -2);

    // Register before recursing so a cycle cannot loop.
    lua_pushlightuserdata(L, &record);
    lua_pushvalue(L, -2);
    lua_rawset(L, byInstanceId);

    for (model::Widget* child : WidgetRegistry::childrenOf(widget)) {
        // Under the name a script sees, which for a container's scrollbar is
        // the engine's __ScrollBar and not whatever the XDB called it. This is
        // the only chance to get it right: WidgetCore memoizes the tree it
        // builds here, and every later GetChildChecked reads that memo.
        const std::string_view name = visibleName(bindingOf(L).registry(), *child);
        if (name.empty())
            continue;
        buildCoreTree(L, *child, indexFunction, byInstanceId);
        lua_setfield(L, -2, ("wt" + std::string(name)).c_str());
    }
    return 1;
}

} // namespace

int wGetWidgetCoreTree(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    luaL_checktype(L, 3, LUA_TTABLE);
    return buildCoreTree(L, widget, 2, 3);
}

int wToString(lua_State* L) {
    const Handle* const handle = handleAt(L, 1);
    if (handle == nullptr || handle->record == nullptr || !handle->record->alive) {
        lua_pushstring(L, "widget(destroyed)");
        return 1;
    }
    const model::Widget& widget = *handle->record->widget;
    lua_pushfstring(L, "%s('%s')", safeTypeName(widget.xdbType()).c_str(),
                    widget.Name.empty() ? "" : widget.Name.c_str());
    return 1;
}

int wEquals(lua_State* L) {
    const Handle* const self = handleAt(L, 1);
    const Handle* const other = handleAt(L, 2);
    lua_pushboolean(
        L, (self != nullptr && other != nullptr && self->record == other->record) ? 1 : 0);
    return 1;
}

// ---- background ------------------------------------------------------------

namespace {

// A declared game resource may be unresolved offline. Button state layers
// do not count, even when they supply all the visible artwork.
[[nodiscard]] bool hasBackground(const model::Widget& widget) {
    for (const model::Widget* step : render::prototypeChain(widget))
        if (!step->BackLayer.empty())
            return true;
    return false;
}

// The colour the widget's background shows right now: what a script has painted
// it with, or failing that the layer's own Color from the XDB.
[[nodiscard]] QColor layerColourOf(const WidgetBinding& binding, const model::Widget& widget,
                                   LayerColors::Layer which) {
    if (const std::optional<QColor> painted = binding.colours().value(widget, which))
        return *painted;
    const model::WidgetLayer* const layer = which == LayerColors::Layer::Background
                                                ? render::effectiveBackLayer(widget)
                                                : render::effectiveFrontLayer(widget);
    return layer == nullptr ? QColor(255, 255, 255, 255) : render::parseLayerColor(layer->Color);
}

// The four components a Color table may carry, any subset of which may be given
// ("{ r = 1.0 } changes only the red component").
[[nodiscard]] LayerColors::Components colourArgument(lua_State* L, int at) {
    const auto component = [L, at](const char* name) -> std::optional<float> {
        lua_getfield(L, at, name);
        const std::optional<float> value =
            lua_isnumber(L, -1) ? std::optional{base::saturateToFloat(lua_tonumber(L, -1))}
                                : std::nullopt;
        lua_pop(L, 1);
        return value;
    };
    return {.r = component("r"),
            .g = component("g"),
            .b = component("b"),
            .a = component("a")};
}

} // namespace

// Set{Background,Foreground}Color( self, color ) -- a Color table of r/g/b/a in
// 0..1. One implementation with the lane as a template parameter rather than a
// flag: the docs give the two the same shape and the same partial-update rule,
// but only SetBackgroundColor requires a declared background here.
template <LayerColors::Layer Which>
int wSetLayerColor(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    const WidgetBinding& binding = bindingOf(L);
    if constexpr (Which == LayerColors::Layer::Background) {
        if (!binding.isStandIn(widget) && !hasBackground(widget))
            return luaL_error(L, "Can't get current color (Back layer not exist)");
    }
    const LayerColors::Components parts = colourArgument(L, 2);
    binding.colours().set(widget, Which, layerColourOf(binding, widget, Which), parts);
    binding.registry().touch(); // the canvas repaints the layer next frame
    return 0;
}

template <LayerColors::Layer Which>
int wGetLayerColor(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const QColor colour = layerColourOf(bindingOf(L), widget, Which);
    lua_newtable(L);
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, int>>{
             {"r", colour.red()}, {"g", colour.green()}, {"b", colour.blue()},
             {"a", colour.alpha()}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value) / 255.0);
        lua_setfield(L, -2, name);
    }
    return 1;
}

namespace {

// The layer a Set*Effect call names, or null when the widget has none. "Сам
// фоновый слой должен быть в наличии" is a precondition in every one of those
// cards, and a run that wrote through a missing layer would be accepting a call
// the client refuses.
// The parameter stays non-const although nothing here writes through it: the
// const_cast below is honest only for a widget the caller may change
// (см. docs/guideline-exceptions.md#5, #22).
// NOLINTNEXTLINE(misc-const-correctness)
[[nodiscard]] model::WidgetLayer* effectiveLayer(model::Widget& widget,
                                                 LayerColors::Layer which) {
    // const_cast: the render helpers answer a const pointer because drawing
    // never writes, and this is the one caller that legitimately does -- the
    // widget itself is the non-const sandbox copy the run owns
    // (см. docs/guideline-exceptions.md#5).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    return const_cast<model::WidgetLayer*>(which == LayerColors::Layer::Background
                                               ? render::effectiveBackLayer(widget)
                                               : render::effectiveFrontLayer(widget));
}

} // namespace

namespace {

struct EffectLane {
    const char* type = nullptr;
    EffectKind kind = EffectKind::Fade;
    lua_CFunction play = nullptr;
};

constexpr std::array<EffectLane, 5> kEffectLanes{{
    {.type = "ET_FADE", .kind = EffectKind::Fade, .play = wPlayFadeEffectSequence},
    {.type = "ET_MOVE",
     .kind = EffectKind::Move,
     .play = wPlayGeometryEffectSequence<EffectKind::Move>},
    {.type = "ET_RESIZE",
     .kind = EffectKind::Resize,
     .play = wPlayGeometryEffectSequence<EffectKind::Resize>},
    {.type = "ET_TEXTURE_ROTATION",
     .kind = EffectKind::Rotation,
     .play = wPlayRotationSequence<render::TurnReach::Widget>},
    {.type = "ET_TEXT_SCALE",
     .kind = EffectKind::TextScale,
     .play = wPlayScalarEffectSequence<EffectKind::TextScale, EffectChannel::TextScale>},
}};

[[nodiscard]] std::optional<EffectKind> effectArgument(lua_State* L) {
    if (lua_isnoneornil(L, 2))
        return std::nullopt;
    for (const auto& lane : kEffectLanes) {
        lua_getglobal(L, lane.type);
        const bool matches = lua_rawequal(L, 2, -1) != 0;
        lua_pop(L, 1);
        if (matches)
            return lane.kind;
    }
    return std::nullopt;
}

} // namespace

int wHasActiveEffects(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    const auto& effects = bindingOf(L).effects();
    if (lua_isnoneornil(L, 2)) {
        lua_pushboolean(L, effects.isPlaying(widget) ? 1 : 0);
        return 1;
    }
    const auto kind = effectArgument(L);
    lua_pushboolean(L, kind && effects.isPlaying(widget, *kind) ? 1 : 0);
    return 1;
}

int wGetActiveEffectRemainingMs(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    const auto kind = effectArgument(L);
    const auto left = kind ? bindingOf(L).effects().remainingMs(widget, *kind) : 0;
    lua_pushnumber(L, static_cast<lua_Number>(left));
    return 1;
}

// PlayEffectSequencePack( self, effectPack ) -- "таблица вида ET_* ->
// sequenceParams".
//
// Dispatched to the very functions the individual Play*EffectSequence calls
// are, with the pack's own entry pushed as their argument. Not a copy of their
// readers: a pack leg and a sequence leg are the SAME thing, and two readers of
// one shape are two chances to disagree about it.
//
// The keys are read from the globals rather than assumed: the ET_* numbers
// belong to whoever declared them, and an addon writes the same names.
int wPlayEffectSequencePack(lua_State* L) {
    static_cast<void>(checkWidget(L, 1)); // a destroyed widget raises here
    luaL_checktype(L, 2, LUA_TTABLE);
    for (const auto& lane : kEffectLanes) {
        lua_getglobal(L, lane.type);
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_rawget(L, 2); // pack[ ET_* ]
        if (lua_istable(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        const int params = lua_gettop(L);
        lua_pushcfunction(L, lane.play);
        lua_pushvalue(L, 1);      // self
        lua_pushvalue(L, params); // sequenceParams
        lua_call(L, 2, 0);
        lua_pop(L, 1); // the params table
    }
    return 0;
}

// The highest BLEND_EFFECT_* the resource enum defines; a number past it names
// a mode neither the engine nor the canvas has.
constexpr int kLastBlendEffect =
    std::to_underlying(model::BlendEffectType::BLEND_EFFECT_REPLACE);

// Set{Background,Foreground}BlendEffect( self, blendEffect ).
//
// Written straight into the layer, because the layer HAS the field
// (WidgetLayer::BlendEffect) and the canvas already reads it -- so this is one
// of the few appearance calls a run can make genuinely visible rather than only
// remembered. The document is safe: the widget is the sandbox's deep copy.
template <LayerColors::Layer Which>
int wSetLayerBlendEffect(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const int blend = indexArgument(L, 2);
    model::WidgetLayer* const layer = effectiveLayer(widget, Which);
    if (layer == nullptr || blend < 0 || blend > kLastBlendEffect)
        return 0;
    layer->BlendEffect = static_cast<model::BlendEffectType>(blend);
    bindingOf(L).registry().touch();
    return 0;
}

// Set{Background,Foreground}ClearMaskEffect( self, primaryColor, secondaryColor ).
template <LayerColors::Layer Which>
int wSetLayerClearMask(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    luaL_checktype(L, 3, LUA_TTABLE);
    if (effectiveLayer(widget, Which) == nullptr)
        return 0;
    // Whole colours rather than the partial update Set*Color takes: these two
    // are the effect's own pair, not a tint over what is already there.
    const auto whole = [L](int at) {
        const LayerColors::Components parts = colourArgument(L, at);
        const auto channel = [](std::optional<float> given) {
            return static_cast<int>(std::lround(std::clamp(given.value_or(0.0F), 0.0F, 1.0F) *
                                                255.0F));
        };
        return QColor(channel(parts.r), channel(parts.g), channel(parts.b), channel(parts.a));
    };
    bindingOf(L).colours().setClearMask(
        widget, Which, LayerColors::ClearMask{.primary = whole(2), .secondary = whole(3)});
    return 0;
}

// PlayBackground( self, repeatForever ) -- "слой должен быть
// WidgetLayerAnimatedTexture".
//
// Both fields it sets are the layer's own, and both are what makes the engine
// play it: `playImmidiatly` starts it and `repeatForever` decides whether it
// loops. A background that is not animated is refused rather than silently
// treated as one.
int wPlayBackground(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    auto* const animated = dynamic_cast<model::WidgetLayerAnimatedTexture*>(
        effectiveLayer(widget, LayerColors::Layer::Background));
    if (animated == nullptr)
        return 0;
    animated->playImmidiatly = true;
    // "по-умолчанию false" -- an omitted argument plays it once.
    animated->repeatForever = lua_toboolean(L, 2) != 0;
    bindingOf(L).registry().touch();
    return 0;
}

// Rotate( self, radians ) -- "поворот текстур на всех слоях (против часовой
// стрелки)". The same number GetRotation reads back and the same one the
// rotation effect animates, so a script that sets it and a script that animates
// it are talking about one thing.
int wRotate(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    // The effect channel's guard: NaN or an infinity is no angle -- it would
    // poison every GetRotation an addon does arithmetic on, and turn nothing.
    const float radians = base::saturateToFloat(luaL_checknumber(L, 2));
    if (std::isfinite(radians)) {
        bindingOf(L).transforms().setRotation(widget, radians);
        // Its own textures only, whatever reached further before: the last
        // call says how far the turn goes, as it says the angle.
        bindingOf(L).transforms().setReach(widget, render::TurnReach::Widget, std::nullopt);
        bindingOf(L).registry().touch(); // the canvas redraws it turned
    }
    return 0;
}

// RotateWithChildren( self, angle ) -- «Поворачивает геометрию виджета на
// определённый угол вокруг его центра со всеми его дочерними виджетами». About
// a point remembered at the call: «они вращаются вокруг "запомненной" точки на
// экране (центра основного виджета). Или же после перемещения надо заново
// вызвать данную функцию для перерасчёта запомненной точки». Only the layers'
// geometry turns -- «тесты на попадания курсора в область используют
// оригинальный rect» -- so nothing about picking changes. A widget that is not
// laid out has no centre to remember, and turns about its live one.
int wRotateWithChildren(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    const float radians = base::saturateToFloat(luaL_checknumber(L, 2));
    if (!std::isfinite(radians))
        return 0;
    const WidgetBinding& binding = bindingOf(L);
    // A point ON THE SCREEN, so in real pixels: the centre is laid out in
    // virtual units, and a later change of window size must not carry it along.
    std::optional<render::Point> pivot;
    if (const std::optional<render::Rect> box = binding.layout().rectOf(widget)) {
        const render::Point centre = render::centreOf(*box);
        const float ppu = binding.layout().pixelScale().pixelsPerUnit;
        pivot = render::Point{.x = centre.x * ppu, .y = centre.y * ppu};
    }
    binding.transforms().setRotation(widget, radians);
    binding.transforms().setReach(widget, render::TurnReach::Subtree, pivot);
    binding.registry().touch();
    return 0;
}

// GetAddonType() -- "тип аддона, который создал виджет".
//
int wGetAddonType(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    if (bindingOf(L).clientOwner(widget).isEmpty())
        lua_getglobal(L, "ENUM_ADDON_TYPE_USER");
    else
        lua_getglobal(L, "ENUM_ADDON_TYPE_PROTECTED");
    return 1;
}

// GetDebugInfo() -- the format is spelled out in the card, down to the
// punctuation: "[ID_виджета][Тип_виджета]: (Имя_аддона)->Полный_путь, Resource:
// Путь_к_ресурсу".
int wGetDebugInfo(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    const WidgetBinding& binding = bindingOf(L);
    // "Полный_путь - строка вида mainForm.wtMainPanel.[Unnamed].wtText", so an
    // unnamed link in the chain is spelled out rather than skipped. The path
    // is relative to the addon's entry under the state's root.
    QStringList path;
    for (const model::Widget* at = &widget; at != nullptr;) {
        path.prepend(at->Name.empty() ? QStringLiteral("[Unnamed]")
                                      : QString::fromStdString(at->Name));
        const WidgetRegistry::Record* const record = binding.registry().find(*at);
        at = record == nullptr ? nullptr : record->parent;
        if (at != nullptr && binding.isStateForm(*at))
            break;
    }
    // "если виджет создан без ресурса - RD (Runtime Defined)" for the type, and
    // "[Runtime]" for the path; a widget the document carries names its file.
    const QString file = QString::fromStdString(widget.file);
    const bool fromResource = !file.isEmpty();
    const QString type =
        fromResource ? QString::fromLatin1(widget.xdbType()) : QStringLiteral("RD");
    // One string in the addon's encoding, the addon's name inside it the very
    // bytes GetAddonName hands out -- a script searching the line for its name
    // finds it.
    pushLuaText(L, QStringLiteral("[%1][%2]: (%3)->%4, Resource: %5")
                       .arg(QString::number(binding.registry().recordFor(widget).id), type,
                            binding.addonName(), path.join(QLatin1Char('.')),
                            fromResource ? file : QStringLiteral("[Runtime]")));
    return 1;
}

namespace {

// IsContentLoaded() -- "Если виджет невидим, то считается что он загружен.
// Проверяются текстуры всех layer виджета и его видимых детей (рекурсивно)."
//
// A run loads its textures from the document when the graph is read, so what
// this can honestly answer is whether every picture a visible layer NAMES
// actually resolved. A layer pointing at a texture the editor could not open is
// exactly the case the client reports as not loaded.
// Whether one layer's picture actually resolved.
//
// Spelled out here rather than reused from render/draw_common.h's layerTexture:
// that header needs Qt's private RHI and the emulator library deliberately does
// not link it -- the same reason text_groups.cpp repeats the chain.
[[nodiscard]] bool layerTextureResolved(const model::WidgetLayer& layer) {
    const auto resolved = [](const model::Ref<model::UITextureItem>& ref) {
        // An EMPTY reference names no picture at all -- a layer nobody assigned
        // a texture to -- and has nothing to wait for. A reference that names
        // one and did not resolve is the case the client reports as not loaded,
        // and telling the two apart is the whole point of the check.
        if (ref.empty())
            return true;
        const auto* const item = dynamic_cast<const model::UITextureItem*>(ref.target);
        return item != nullptr &&
               dynamic_cast<const model::UITexture*>(item->singleTexture.target) != nullptr;
    };
    if (const auto* const simple = dynamic_cast<const model::WidgetLayerSimpleTexture*>(&layer))
        return resolved(simple->textureItem);
    if (const auto* const tiled = dynamic_cast<const model::WidgetLayerTiledTexture*>(&layer))
        return resolved(tiled->textureItem);
    if (const auto* const animated =
            dynamic_cast<const model::WidgetLayerAnimatedTexture*>(&layer))
        return std::ranges::all_of(animated->frames, [&resolved](const model::TextureFrame& frame) {
            return resolved(frame.textureItem);
        });
    // A layer that names no picture at all -- a plain colour fill -- has nothing
    // to load, and is therefore loaded.
    return true;
}

[[nodiscard]] bool visibleContentLoaded(const model::Widget& widget, const SandboxLayout& layout) {
    for (const model::WidgetLayer* const layer :
         {render::effectiveBackLayer(widget), render::effectiveFrontLayer(widget)})
        if (layer != nullptr && !layerTextureResolved(*layer))
            return false;
    for (const model::Widget* const child : WidgetRegistry::childrenOf(widget))
        if (layout.shownHere(*child) && !visibleContentLoaded(*child, layout))
            return false;
    return true;
}

} // namespace

int wIsContentLoaded(lua_State* L) {
    const auto& widget = checkWidget(L, 1);
    const auto& layout = bindingOf(L).layout();
    lua_pushboolean(L, (!layout.isShown(widget) || visibleContentLoaded(widget, layout)) ? 1 : 0);
    return 1;
}

namespace {

// GetActiveChildrenRects( self, excludeType ) -- "для всех видимых детей данного
// виджета (рекурсивно). Родительский виджет не попадает в список и его
// видимость не проверяется. Дети обходятся всегда, дети детей обходятся только
// если clipContent == false."
enum class ExcludeOwner : std::uint8_t { Neither, User, Protected };

void collectChildRects(WidgetBinding& binding, const model::Widget& widget, ExcludeOwner exclude,
                       std::vector<render::Rect>& into) {
    // childrenOf and not Children: a widget's children may come from its
    // PROTOTYPE as well as from its own list, and the walk has to see the same
    // tree GetChildChecked and the canvas do.
    for (const model::Widget* const one : WidgetRegistry::childrenOf(widget)) {
        if (one == nullptr || !binding.layout().shownHere(*one))
            continue;
        const bool stock = !binding.clientOwner(*one).isEmpty();
        if (exclude == ExcludeOwner::Neither || (exclude == ExcludeOwner::User && stock) ||
            (exclude == ExcludeOwner::Protected && !stock))
            into.push_back(binding.layout().realRectOf(*one));
        // "дети детей обходятся только если clipContent == false".
        if (!render::effectiveFlag(*one, &model::Widget::clipContent, render::WhenUnset::On))
            collectChildRects(binding, *one, exclude, into);
    }
}

} // namespace

int wGetActiveChildrenRects(lua_State* L) {
    const model::Widget& widget = checkWidget(L, 1);
    WidgetBinding& binding = bindingOf(L);
    // The argument is read BEFORE anything is pushed, as everywhere on this
    // boundary: lua_getglobal would put its own value at index 2 for a call
    // made without an argument, and the test below would then compare that
    // value with itself and exclude everything.
    const std::optional<std::int64_t> excludeType =
        lua_isnumber(L, 2) != 0 ? std::optional{int64FromStack(L, 2)} : std::nullopt;
    ExcludeOwner exclude = ExcludeOwner::Neither;
    if (excludeType) {
        lua_getglobal(L, "ADDON_TYPE_USER");
        if (lua_isnumber(L, -1) != 0 && *excludeType == int64FromStack(L, -1))
            exclude = ExcludeOwner::User;
        lua_pop(L, 1);
        lua_getglobal(L, "ADDON_TYPE_PROTECTED");
        if (lua_isnumber(L, -1) != 0 && *excludeType == int64FromStack(L, -1))
            exclude = ExcludeOwner::Protected;
        lua_pop(L, 1);
    }
    std::vector<render::Rect> rects;
    collectChildRects(binding, widget, exclude, rects);
    lua_newtable(L);
    int at = 1; // "table (from 1) of Rect"
    for (const render::Rect& box : rects) {
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, float>>{
                 {"x1", box.x}, {"y1", box.y}, {"x2", box.x + box.w},
                 {"y2", box.y + box.h}, {"x", box.w}, {"y", box.h}}) {
            lua_pushnumber(L, static_cast<lua_Number>(value));
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// SetTransparentInput( self, transparent ) -- whether the cursor falls through.
// The model has the field, so both the canvas and the run's own hit-testing
// follow from setting it; the revision bump is what makes the layout notice.
int wSetTransparentInput(lua_State* L) {
    model::Widget& widget = checkWidget(L, 1);
    widget.TransparentInput = lua_toboolean(L, 2) != 0;
    bindingOf(L).registry().touch();
    return 0;
}

// The specializations the registration tables in widget_binding.cpp take the
// address of. The template bodies live only in this TU, so each one is
// stamped out here; a table entry naming a new specialization needs a line
// beside these.
template int wSetLayerColor<LayerColors::Layer::Background>(lua_State*);
template int wSetLayerColor<LayerColors::Layer::Foreground>(lua_State*);
template int wGetLayerColor<LayerColors::Layer::Background>(lua_State*);
template int wGetLayerColor<LayerColors::Layer::Foreground>(lua_State*);
template int wSetLayerBlendEffect<LayerColors::Layer::Background>(lua_State*);
template int wSetLayerBlendEffect<LayerColors::Layer::Foreground>(lua_State*);
template int wSetLayerClearMask<LayerColors::Layer::Background>(lua_State*);
template int wSetLayerClearMask<LayerColors::Layer::Foreground>(lua_State*);

} // namespace aoui::emu::widgetbinding_detail
