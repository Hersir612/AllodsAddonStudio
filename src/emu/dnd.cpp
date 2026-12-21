#include "emu/dnd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/host_common.h" // int64Argument: a drag id is a number an addon writes
#include "emu/lua_vm.h"
#include "emu/sandbox_layout.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "model/widget.h"

namespace aoui::emu {
namespace {

constexpr const char* kDndKey = "aoui.dnd";

[[nodiscard]] DndHost& hostOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kDndKey);
    auto* const host = static_cast<DndHost*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return *host;
}

// The docs' `isDragOnly`, read the way every other optional boolean in this
// binding is: absent counts as false, which is the mode that also drags on a
// plain click.
[[nodiscard]] DragMode modeAt(lua_State* L, int index) {
    return lua_toboolean(L, index) != 0 ? DragMode::DragOnly : DragMode::DragAndClick;
}

int wDndRegister(lua_State* L) {
    model::Widget& widget = WidgetBinding::check(L, 1);
    hostOf(L).registerWidget(widget, int64Argument(L, 2), modeAt(L, 3));
    return 0;
}

int wDndRegisterGeneric(lua_State* L) {
    model::Widget& widget = WidgetBinding::check(L, 1);
    lua_pushnumber(L, static_cast<lua_Number>(hostOf(L).registerGeneric(widget, modeAt(L, 2))));
    return 1;
}

int wDndUnregister(lua_State* L) {
    model::Widget& widget = WidgetBinding::check(L, 1);
    if (!hostOf(L).unregisterWidget(widget))
        luaL_error(L, "Widget not registered for DnD");
    return 0;
}

int wDndEnable(lua_State* L) {
    model::Widget& widget = WidgetBinding::check(L, 1);
    // The client raises here too: LibDnD guards the call with a DNDGetState
    // check and its comment says why ("DNDEnable C-errors ... if the reacting
    // widget is not registered"), which is a note from somebody who met it.
    if (hostOf(L).stateOf(widget) == DndState::NotRegistered)
        luaL_error(L, "Widget not registered for DnD");
    hostOf(L).setEnabled(widget, lua_toboolean(L, 2) != 0 ? DndEnabled::Yes : DndEnabled::No);
    return 0;
}

int wDndGetState(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(hostOf(L).stateOf(WidgetBinding::check(L, 1))));
    return 1;
}

int wDndConfirmPickAttempt(lua_State* L) {
    static_cast<void>(WidgetBinding::check(L, 1)); // a destroyed widget raises here
    hostOf(L).confirmPick();
    return 0;
}

int wDndConfirmDropAttempt(lua_State* L) {
    static_cast<void>(WidgetBinding::check(L, 1)); // the raise is the point
    hostOf(L).confirmDrop();
    return 0;
}

int wDndCancelDrag(lua_State* L) {
    static_cast<void>(WidgetBinding::check(L, 1)); // the raise is the point
    hostOf(L).cancelDrag();
    return 0;
}

constexpr std::array<luaL_Reg, 8> kDndMethods{{
    {.name = "DNDRegister", .func = wDndRegister},
    {.name = "DNDRegisterGeneric", .func = wDndRegisterGeneric},
    {.name = "DNDUnregister", .func = wDndUnregister},
    {.name = "DNDEnable", .func = wDndEnable},
    {.name = "DNDGetState", .func = wDndGetState},
    {.name = "DNDConfirmPickAttempt", .func = wDndConfirmPickAttempt},
    {.name = "DNDConfirmDropAttempt", .func = wDndConfirmDropAttempt},
    {.name = "DNDCancelDrag", .func = wDndCancelDrag},
}};

// The cursor coordinates the events carry are "реальные" -- screen pixels:
// virtual units times the window's scale (screen_geometry.h, one-to-one until
// the window is resized), saturated rather than cast for the reason the
// reaction params give.
[[nodiscard]] std::int64_t toPixels(float virtualUnits, const SandboxLayout& layout) {
    return base::saturateToInteger<std::int64_t>(std::round(
        static_cast<double>(virtualUnits) * static_cast<double>(layout.geometry().pixelsPerUnit())));
}

} // namespace

DndHost::DndHost(LuaVm& vm, EventBus& bus, WidgetRegistry& registry, SandboxLayout& layout)
    : vm_(&vm), bus_(&bus), registry_(&registry), layout_(&layout) {}

std::span<const luaL_Reg> DndHost::widgetMethods() { return kDndMethods; }

void DndHost::install() {
    lua_State* const L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kDndKey);

    // The seven states, in the enum's order, and the invalid id beside them.
    // Declared here rather than left to the API wall because DNDGetState hands
    // the enum's own numbers back: a wall constant would be a second, different
    // set of values for the same seven states.
    for (const auto& [name, state] :
         std::initializer_list<std::pair<const char*, DndState>>{
             {"DND_STATE_NOT_REGISTERED", DndState::NotRegistered},
             {"DND_STATE_NOT_READY", DndState::NotReady},
             {"DND_STATE_READY", DndState::Ready},
             {"DND_STATE_PREPARE", DndState::Prepare},
             {"DND_STATE_WAIT_PICK_CONFIRMATION", DndState::WaitPickConfirmation},
             {"DND_STATE_DRAGGING", DndState::Dragging},
             {"DND_STATE_WAIT_DROP_CONFIRMATION", DndState::WaitDropConfirmation},
         })
        vm_->declareGlobal(name, [state = state](lua_State* state_L) {
            lua_pushinteger(state_L, static_cast<lua_Integer>(state));
        });
    vm_->declareGlobal("DND_INVALID_ID", [](lua_State* state_L) {
        lua_pushinteger(state_L, static_cast<lua_Integer>(kDndInvalidId));
    });

    // The container kinds, and the stride ids are built on. The API database
    // carries none of them, and an earlier version of this invented
    // DND_CONTAINER_STEP = 100 and DND_GENERIC_WIDGET_USER = 1 on the grounds
    // that nothing states the real values. Both are in fact written down: the
    // client's own GlobalScript.lua declares the stride and the whole table,
    // and LuaApi/CategoryDragAndDrop.html repeats it and adds the three
    // reserved generic kinds. So these are the game's numbers, not ours -- and
    // the stride is not decoration: at 100 every container from DND_CHAT_TAB up
    // decomposed into a different container and a different entity than it was
    // built from.
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, lua_Integer>>{
             {"DND_CONTAINER_STEP", kDndContainerStep},
             {"DND_EQUIPMENT", 0},
             {"DND_INVENTORY", 1},
             {"DND_ACTIONBAR", 2},
             {"DND_SPELLBOOK", 3},
             {"DND_VENDOR", 4},
             {"DND_DEPOSITE", 5},
             {"DND_WORLD", 6},
             {"DND_ALCHEMY", 7},
             {"DND_ARMOR_CRAFT", 8},
             {"DND_CHARACTER_CONTROL3D", 9},
             {"DND_MAIL", 10},
             {"DND_AUCTION", 11},
             {"DND_LOOTBAG", 12},
             {"DND_PLAYER_TRADE", 13},
             {"DND_WIDGET_MOVE", 14},
             {"DND_WIDGET_RESIZE", 15},
             {"DND_MOUNT", 16},
             {"DND_LOOT", 17},
             {"DND_EMOTEBOOK", 18},
             {"DND_METAUPDATE", 19},
             {"DND_EQUIPMENT_RITUAL", 20},
             {"DND_MOUNT_SKIN", 21},
             {"DND_INVENTORY_OVERFLOW", 22},
             {"DND_DICE_CRAFT", 23},
             {"DND_ENCHANT", 24},
             {"DND_BESTIARY", 25},
             {"DND_MOUNT_METAMORPH", 26},
             {"DND_LIFESTYLE_WEAPON", 27},
             {"DND_TALENT", 28},
             {"DND_CHECKROOM", 30},
             {"DND_CHAT_TAB", 100},
             {"DND_CHAT_PANEL", 101},
             {"DND_CHAT_AREA", 102},
             {"DND_RAID_PLATE", 110},
             {"DND_GENERIC_WIDGET", 254},                      // the stock interface's
             {"DND_GENERIC_WIDGET_CLIENT", kDndGenericWidgetClient}, // the client's own
             {"DND_GENERIC_WIDGET_USER", 256},                 // the one a user addon may use
         })
        vm_->declareGlobal(name, [value = value](lua_State* state_L) {
            lua_pushinteger(state_L, value);
        });
}

const DndHost::Entry* DndHost::entryFor(const model::Widget& widget) const {
    const auto it = byWidget_.find(&widget);
    return it == byWidget_.end() ? nullptr : &it->second;
}

std::int64_t DndHost::idOf(const model::Widget* widget) const {
    if (widget == nullptr)
        return kDndInvalidId;
    const Entry* const entry = entryFor(*widget);
    return entry == nullptr ? kDndInvalidId : entry->id;
}

void DndHost::registerWidget(model::Widget& widget, std::int64_t id, DragMode mode) {
    byWidget_.insert_or_assign(&widget, Entry{.id = id, .mode = mode, .enabled = DndEnabled::Yes});
}

std::int64_t DndHost::registerGeneric(model::Widget& widget, DragMode mode) {
    // The documented formula, with a counter as the entity and the client's own
    // reserved container kind. The counter rather than the widget's number,
    // because the docs promise a DIFFERENT id after unregistering and
    // registering again ("будет назначен новый идентификатор") -- which is why
    // they also tell an addon that cares to keep the old one and re-register
    // with DNDRegister. The container kind is what keeps a generated id from
    // ever colliding with one an addon built for itself, which ends in 256.
    const std::int64_t id = ++nextGenericEntity_ * kDndContainerStep + kDndGenericWidgetClient;
    registerWidget(widget, id, mode);
    return id;
}

bool DndHost::unregisterWidget(model::Widget& widget) {
    if (byWidget_.erase(&widget) == 0)
        return false;
    // The cancellation handler can register the widget again.
    if (gesture_.has_value() && gesture_->source == &widget)
        endGesture(Announce::WithEvent);
    return true;
}

void DndHost::setEnabled(model::Widget& widget, DndEnabled enabled) {
    const auto it = byWidget_.find(&widget);
    if (it == byWidget_.end())
        return; // the caller raised already
    it->second.enabled = enabled;
    // Turning it off mid-drag is the same "external reason" DNDCancelDrag is
    // for: the widget stops answering the system, so the gesture cannot go on.
    if (enabled == DndEnabled::No && gesture_.has_value() && gesture_->source == &widget)
        endGesture(Announce::WithEvent);
}

DndState DndHost::stateOf(const model::Widget& widget) const {
    const Entry* const entry = entryFor(widget);
    if (entry == nullptr)
        return DndState::NotRegistered;
    if (!gesture_.has_value())
        return DndState::Ready;
    // "система занята, перемещается другой виджет и тп".
    return gesture_->source == &widget ? gesture_->state : DndState::NotReady;
}

std::vector<DndHost::Registration> DndHost::registrations() const {
    std::vector<Registration> out;
    out.reserve(byWidget_.size());
    for (const auto& [widget, entry] : byWidget_)
        out.push_back(Registration{.widget = widget,
                                   .id = entry.id,
                                   .state = stateOf(*widget),
                                   .mode = entry.mode,
                                   .enabled = entry.enabled});
    // By id, because the map is unordered and the order of a hash map is not a
    // property anyone should be reading: a dock list that reshuffled on every
    // refresh, or a test that grabbed a different one of three same-named
    // buttons per run, would both be believing one.
    std::ranges::sort(out, {}, &Registration::id);
    return out;
}

model::Widget* DndHost::pickedAt(float vx, float vy, CursorOutside outside) {
    if (outside == CursorOutside::Yes)
        return nullptr;
    const model::Widget* const picked = layout_->pickAt(vx, vy);
    if (picked == nullptr)
        return nullptr;
    const WidgetRegistry::Record* const record = registry_->find(*picked);
    return record == nullptr ? nullptr : record->widget;
}

model::Widget* DndHost::registeredAt(float vx, float vy) {
    for (const model::Widget* step = layout_->pickAt(vx, vy); step != nullptr;) {
        const WidgetRegistry::Record* const record = registry_->find(*step);
        if (record == nullptr)
            return nullptr;
        if (const Entry* const entry = entryFor(*step);
            entry != nullptr && entry->enabled == DndEnabled::Yes)
            return record->widget;
        step = record->parent;
    }
    return nullptr;
}

bool DndHost::onScreen(model::Widget& widget) {
    // Having a rectangle is not the question: the editor's layout lays hidden
    // widgets out on purpose, so a hidden window still has one. What the docs
    // promise is about visibility, transitively, which is what isShown answers.
    return registry_->alive(widget) && layout_->isShown(widget);
}

void DndHost::pressed(float vx, float vy, int kbFlags) {
    if (gesture_.has_value())
        return;
    model::Widget* const widget = registeredAt(vx, vy);
    if (widget == nullptr)
        return;
    const Entry* const entry = entryFor(*widget);
    if (entry == nullptr || entry->enabled == DndEnabled::No)
        return;
    gesture_ = Gesture{.source = widget,
                       .id = entry->id,
                       .state = DndState::Prepare,
                       .pressX = vx,
                       .pressY = vy};
    // DragAndClick means the attempt may begin "как на перетаскивание, так и на
    // клик" -- there is nothing left to wait for, so it begins now. DragOnly
    // (what LibDnD registers with) stays in PREPARE until the cursor moves.
    if (entry->mode == DragMode::DragAndClick)
        attemptPick(vx, vy, kbFlags, CursorOutside::No);
}

void DndHost::attemptPick(float vx, float vy, int kbFlags, CursorOutside outside) {
    Gesture& gesture = *gesture_;
    gesture.state = DndState::WaitPickConfirmation;
    gesture.confirmed = false;
    bus_->fire("EVENT_DND_PICK_ATTEMPT",
               EventPayload()
                   .set("srcWidget", WidgetRef{gesture.source})
                   .set("srcId", gesture.id)
                   .set("posX", toPixels(gesture.pressX, *layout_))
                   .set("posY", toPixels(gesture.pressY, *layout_))
                   .set("kbFlags", static_cast<std::int64_t>(kbFlags)));
    // The gesture can be gone already: a handler is free to unregister the
    // widget or cancel outright from inside the attempt.
    if (!gesture_.has_value())
        return;
    if (!gesture_->confirmed) {
        // Nobody said yes. Not confirming is how a script declines, so this is
        // the ordinary path rather than a failure -- and no drag ever started,
        // so there is nothing to announce as cancelled.
        endGesture(Announce::Silently);
        return;
    }
    gesture_->state = DndState::Dragging;
    // The first EVENT_DND_DRAG_OVER: whatever the cursor is over now, entered.
    gesture_->over = nullptr;
    step();
    if (gesture_)
        reportDragOver(vx, vy, outside);
}

void DndHost::reportDragOver(float vx, float vy, CursorOutside outside) {
    auto* target = pickedAt(vx, vy, outside);
    if (target == gesture_->over)
        return;
    model::Widget* const left = std::exchange(gesture_->over, nullptr);
    // Copied out, not held by reference: firing runs the addon's handlers, and
    // one of them may cancel the drag, which destroys the gesture underneath us.
    model::Widget* const source = gesture_->source;
    const std::int64_t sourceId = gesture_->id;
    // "Событие приходит как вход в контрол, так и на выход из него" -- leaving
    // first, so a script that highlights a slot clears the old one before
    // lighting the new.
    enum class Crossing : std::uint8_t { Leave, Enter };
    const auto tell = [this, source, sourceId](model::Widget* widget, Crossing crossing) {
        bus_->fire("EVENT_DND_DRAG_OVER",
                   EventPayload()
                       .set("srcWidget", WidgetRef{source})
                       .set("srcId", sourceId)
                       .set("targetWidget", WidgetRef{widget})
                       .set("targetId", idOf(widget))
                       .set("enter", crossing == Crossing::Enter));
    };
    if (left != nullptr && registry_->alive(*left)) {
        tell(left, Crossing::Leave);
        step();
        if (!gesture_ || gesture_->state != DndState::Dragging)
            return;
        // The leave handler can replace the widgets under the pointer.
        target = pickedAt(vx, vy, outside);
    }
    gesture_->over = target;
    tell(target, Crossing::Enter);
}

void DndHost::moved(float vx, float vy, int kbFlags, CursorOutside outside) {
    step();
    if (!gesture_.has_value())
        return;
    if (gesture_->state == DndState::Prepare) {
        // The cursor moved with the button down: this is the drag attempt a
        // DragOnly widget was waiting for.
        attemptPick(vx, vy, kbFlags, outside);
        return;
    }
    if (gesture_->state != DndState::Dragging)
        return; // waiting on a confirmation; the script has the floor
    bus_->fire("EVENT_DND_DRAG_TO",
               EventPayload()
                   .set("srcWidget", WidgetRef{gesture_->source})
                   .set("srcId", gesture_->id)
                   .set("posX", toPixels(vx, *layout_))
                   .set("posY", toPixels(vy, *layout_))
                   .set("outside", outside == CursorOutside::Yes)
                   .set("kbFlags", static_cast<std::int64_t>(kbFlags)));
    step();
    if (!gesture_.has_value() || gesture_->state != DndState::Dragging)
        return;
    reportDragOver(vx, vy, outside);
}

void DndHost::released(float vx, float vy, int kbFlags, CursorOutside outside) {
    step();
    if (!gesture_.has_value())
        return;
    if (gesture_->state != DndState::Dragging) {
        // A press that never became a drag -- or one still waiting on a pick
        // confirmation that never came. Either way nothing was picked up, so
        // nothing is dropped and nothing is announced.
        endGesture(Announce::Silently);
        return;
    }
    Gesture& gesture = *gesture_;
    gesture.state = DndState::WaitDropConfirmation;
    gesture.confirmed = false;
    model::Widget* const target = pickedAt(vx, vy, outside);
    bus_->fire("EVENT_DND_DROP_ATTEMPT",
               EventPayload()
                   .set("srcWidget", WidgetRef{gesture.source})
                   .set("srcId", gesture.id)
                   .set("targetWidget", WidgetRef{target})
                   .set("targetId", idOf(target))
                   .set("kbFlags", static_cast<std::int64_t>(kbFlags)));
    if (!gesture_.has_value())
        return;
    // Confirmed means the drop stands; unconfirmed means the drag is off, and
    // the script is told so it can put back whatever it moved.
    endGesture(gesture_->confirmed ? Announce::Silently : Announce::WithEvent);
}

void DndHost::confirmPick() {
    if (!gesture_ || gesture_->state != DndState::WaitPickConfirmation || gesture_->confirmed)
        return;
    gesture_->confirmed = true;
    if (pickConfirmedNotifier_)
        pickConfirmedNotifier_();
}

void DndHost::confirmDrop() {
    if (gesture_.has_value() && gesture_->state == DndState::WaitDropConfirmation)
        gesture_->confirmed = true;
}

void DndHost::cancelDrag() {
    if (!gesture_.has_value())
        return;
    // Only a drag that actually started is announced as cancelled. LibDnD calls
    // this defensively whenever a widget is merely registered, and a run that
    // answered with EVENT_DND_DRAG_CANCELLED there would have its handler undo
    // a drag nobody made.
    const bool started = gesture_->state == DndState::Dragging ||
                         gesture_->state == DndState::WaitDropConfirmation;
    endGesture(started ? Announce::WithEvent : Announce::Silently);
}

void DndHost::widgetHidden(const model::Widget& widget) {
    if (!gesture_ || gesture_->state == DndState::WaitDropConfirmation)
        return;
    for (const model::Widget* ancestor = gesture_->source; ancestor != nullptr;) {
        if (ancestor == &widget) {
            gesture_->sourceWasHidden = true;
            return;
        }
        const auto* record = registry_->find(*ancestor);
        ancestor = record == nullptr ? nullptr : record->parent;
    }
}

void DndHost::step() {
    // The drop handler owns its final visual changes, including hiding the source.
    if (!gesture_ || gesture_->state == DndState::WaitDropConfirmation)
        return;
    if (!gesture_->sourceWasHidden && gesture_->source != nullptr && onScreen(*gesture_->source))
        return;
    // "Процесс drag&drop автоматически прерывается при переходе в невидимое
    // состояние виджета (в том числе транзитивно)".
    cancelDrag();
}

void DndHost::endGesture(Announce announce) {
    gesture_.reset();
    if (announce == Announce::WithEvent)
        bus_->fire("EVENT_DND_DRAG_CANCELLED", EventPayload());
}

} // namespace aoui::emu
