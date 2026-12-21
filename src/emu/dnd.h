#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

struct lua_State;
struct luaL_Reg;

namespace aoui::model {
class Widget;
}

// Drag-and-drop: the engine half of it.
//
// Moving a window with the mouse is the one gesture every addon in the corpus
// offers and none of them implements twice -- all four vendor the same
// LibDnD.lua. The engine's part is small and entirely about permission: it
// notices that a registered widget is being dragged, ASKS the script whether
// that may start, reports where the cursor goes and what is under it, and asks
// again before letting the drag finish. Nothing here moves a widget: the docs
// are explicit that the script does its own visuals ("Скрипт должен выполнить
// все необходимые визуальные операции"), and LibDnD does them with
// SetPlacementPlain.
//
// So the value of modelling it is not the arithmetic -- it is that the
// permission handshake either happens or it does not. An addon that forgets
// DNDConfirmPickAttempt has a window that simply will not move, in the game,
// with no error anywhere; that is exactly the class of bug a run should be able
// to show.
//
// Reference: ModdingDocuments/LuaApi/CategoryDragAndDrop.html and the
// EnumWidgetDNDState / FunctionWidgetDND* / EventWidgetDND* pages beside it.
namespace aoui::emu {

class EventBus;
class LuaVm;
class SandboxLayout;
class WidgetRegistry;

// The seven states of EnumWidgetDNDState, in the order that page lists them.
// The numbers reach Lua as the DND_STATE_* globals, so this enum and those
// globals are one declaration -- which is why they are not left to the API
// wall, whose invented constants nothing on the C++ side could agree with.
enum class DndState : std::int8_t {
    NotRegistered = 0,        // DND_STATE_NOT_REGISTERED
    NotReady,                 // DND_STATE_NOT_READY: somebody else is dragging
    Ready,                    // DND_STATE_READY
    Prepare,                  // DND_STATE_PREPARE: button down, no motion yet
    WaitPickConfirmation,     // DND_STATE_WAIT_PICK_CONFIRMATION
    Dragging,                 // DND_STATE_DRAGGING
    WaitDropConfirmation,     // DND_STATE_WAIT_DROP_CONFIRMATION
};

// "в каком режиме для данного контрола может начинаться перетаскивание": on a
// drag only, or on a plain click as well. Named rather than the docs' bare
// `isDragOnly` boolean, which reads backwards at half its call sites.
enum class DragMode : std::uint8_t { DragAndClick, DragOnly };

// DNDEnable's argument. Not a state: a disabled widget keeps its id and its
// registration, it just stops answering drag attempts ("полезно если ...
// виджет не предполагается перемещать, но ему необходим DNDId").
enum class DndEnabled : std::uint8_t { No, Yes };

// Whether the cursor is outside the application window -- EVENT_DND_DRAG_TO
// reports it. For a run that is "the cursor left the canvas".
enum class CursorOutside : std::uint8_t { No, Yes };

// The identifier belonging to no registered window. The docs name the constant
// without ever giving its value; a negative one cannot collide, because every
// real DNDId is `entity * DND_CONTAINER_STEP + container` with both parts
// non-negative.
inline constexpr std::int64_t kDndInvalidId = -1;

// The stride a DNDId is built on. Not ours: the client's own GlobalScript.lua
// declares `Global( "DND_CONTAINER_STEP", 1000 )`, and AddonBase.lua takes an
// id apart again with `math.fmod( id, STEP )` and `math.floor( id / STEP )`.
// Both halves have to agree or the arithmetic stops being reversible.
inline constexpr std::int64_t kDndContainerStep = 1000;
// The container kind the CLIENT reserves for ids it hands out itself
// ("Использование в скриптах запрещено, зарезервировано в клиенте"), which is
// exactly what DNDRegisterGeneric is. Distinct from the interface's 254 and the
// user addon's 256, so a generated id can never collide with a hand-made one.
inline constexpr std::int64_t kDndGenericWidgetClient = 255;

class DndHost {
public:
    DndHost(LuaVm& vm, EventBus& bus, WidgetRegistry& registry, SandboxLayout& layout);

    // One system per run: the Lua registry points at this object, and a copy
    // would answer for registrations nobody made -- a move would dangle that
    // same pointer, so the host stays where it was built.
    DndHost(const DndHost&) = delete("one drag-and-drop system per run");
    DndHost& operator=(const DndHost&) = delete("one drag-and-drop system per run");
    DndHost(DndHost&&) = delete("the Lua registry points at this host");
    DndHost& operator=(DndHost&&) = delete("the Lua registry points at this host");
    ~DndHost() = default;

    // Declares the DND_STATE_* globals and DND_INVALID_ID, and puts this host
    // where the widget methods can find it. Called before the API wall, so the
    // wall leaves those constants alone.
    void install();

    // The eight widget methods, for the metatable builder to install alongside
    // its own. Every type gets them: "метод доступен для всех типов виджетов".
    [[nodiscard]] static std::span<const luaL_Reg> widgetMethods();

    // ---- what a script asks for -------------------------------------------
    void registerWidget(model::Widget& widget, std::int64_t id, DragMode mode);
    // The same with an id of the system's choosing -- built the way the docs
    // tell everyone else to build one, out of the widget's own number and the
    // container kind the client reserves for itself. Ids are never reused, so a
    // widget that unregisters and registers again gets a new one, as documented.
    [[nodiscard]] std::int64_t registerGeneric(model::Widget& widget, DragMode mode);
    // False when the widget was not registered -- the caller raises then, as
    // the client does ("Если виджет не зарегистрирован ... вызывает ошибку").
    [[nodiscard]] bool unregisterWidget(model::Widget& widget);
    void setEnabled(model::Widget& widget, DndEnabled enabled);
    [[nodiscard]] DndState stateOf(const model::Widget& widget) const;
    // The two halves of the handshake. Both are documented as callable from any
    // widget with the same effect, so neither takes one.
    void confirmPick();
    void confirmDrop();
    // Let the runtime hand over the input as soon as Lua confirms the pick.
    void setPickConfirmedNotifier(std::function<void()> notifier) {
        pickConfirmedNotifier_ = std::move(notifier);
    }
    // "безусловное прекращение drag&drop по каким-либо внешним причинам".
    void cancelDrag();

    // ---- what the canvas does ---------------------------------------------
    // The player pressed at a point. The gesture attaches to the topmost
    // registered widget there, ancestors included; a DragAndClick widget's
    // attempt starts right here, a DragOnly one waits for motion.
    void pressed(float vx, float vy, int kbFlags);
    void moved(float vx, float vy, int kbFlags, CursorOutside outside);
    void released(float vx, float vy, int kbFlags, CursorOutside outside = CursorOutside::No);

    // Remember even a brief hide, then notify on a frame or input boundary.
    void widgetHidden(const model::Widget& widget);
    void step();

    // ---- what a report and the dock read ----------------------------------
    struct Registration {
        const model::Widget* widget = nullptr;
        std::int64_t id = kDndInvalidId;
        DndState state = DndState::NotRegistered;
        DragMode mode = DragMode::DragAndClick;
        DndEnabled enabled = DndEnabled::Yes;
    };
    [[nodiscard]] std::vector<Registration> registrations() const;
    [[nodiscard]] int registrationCount() const { return static_cast<int>(byWidget_.size()); }
    // Whether anything is being dragged right now, for the dock's button.
    [[nodiscard]] bool dragging() const { return gesture_.has_value(); }

private:
    struct Entry {
        std::int64_t id = kDndInvalidId;
        DragMode mode = DragMode::DragAndClick;
        DndEnabled enabled = DndEnabled::Yes;
    };

    // The gesture in flight. There is at most one -- everything else registered
    // answers NOT_READY while it lasts.
    struct Gesture {
        model::Widget* source = nullptr;
        std::int64_t id = kDndInvalidId;
        DndState state = DndState::Prepare;
        // Where the button went down. The pick attempt is reported from HERE
        // rather than from wherever the cursor had got to when the motion was
        // noticed: the engine's threshold is sub-pixel, so the two coincide
        // there, while an editor's first mouse-move event can jump twenty
        // units -- and LibDnD anchors the whole drag on this coordinate
        // (dx = dragTo.posX - pickAttempt.posX), so reporting the later one
        // would offset every drag by that jump for its entire length.
        float pressX = 0.0F;
        float pressY = 0.0F;
        // What the last EVENT_DND_DRAG_OVER said was under the cursor, so the
        // next move only reports a change.
        model::Widget* over = nullptr;
        bool confirmed = false; // set by confirmPick/confirmDrop during a fire
        bool sourceWasHidden = false;
    };

    // The topmost registered, enabled widget at a point, climbing ancestors --
    // a registered panel keeps taking the drag when the press lands on the text
    // child that draws its title.
    [[nodiscard]] model::Widget* registeredAt(float vx, float vy);
    // What the PICK algorithm finds at a point, as something an event can carry.
    // The layout answers with a const pointer; the registry holds the same
    // widget non-const, which is where the rest of the run takes it from too.
    [[nodiscard]] model::Widget* pickedAt(float vx, float vy, CursorOutside outside);
    [[nodiscard]] const Entry* entryFor(const model::Widget& widget) const;
    // Asks the script whether the drag may start, and acts on the answer.
    void attemptPick(float vx, float vy, int kbFlags, CursorOutside outside);
    void reportDragOver(float vx, float vy, CursorOutside outside);
    // Ends the gesture. `announce` says whether the script is told -- it is not
    // told about a gesture that never became a drag, because there was nothing
    // for it to undo.
    enum class Announce : std::uint8_t { Silently, WithEvent };
    void endGesture(Announce announce);
    // The id registered for a widget, or DND_INVALID_ID for one that is not
    // registered or is not there at all.
    [[nodiscard]] std::int64_t idOf(const model::Widget* widget) const;
    // Whether the widget is still on screen: alive, and shown all the way up.
    [[nodiscard]] bool onScreen(model::Widget& widget);

    LuaVm* vm_;
    EventBus* bus_;
    WidgetRegistry* registry_;
    SandboxLayout* layout_;
    std::unordered_map<const model::Widget*, Entry> byWidget_;
    std::optional<Gesture> gesture_;
    std::function<void()> pickConfirmedNotifier_;
    // The entity half of the next DNDRegisterGeneric id. Only ever grows: the
    // docs promise a new id on every generic registration.
    std::int64_t nextGenericEntity_ = 0;
};

} // namespace aoui::emu
