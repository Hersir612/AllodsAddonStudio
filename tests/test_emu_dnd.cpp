// Drag and drop: the permission handshake between the engine and the addon.
//
// Everything here is about the ENGINE's half. It never moves a widget -- the
// docs put that squarely on the script ("Скрипт должен выполнить все
// необходимые визуальные операции"), and LibDnD does it with SetPlacementPlain.
// What the engine owns is the sequence and the two confirmations, so that is
// what these cases assert: which event arrives when, what it carries, and what
// happens when the addon declines to confirm.
//
// The last case is the acceptance rung and the reason for the rest: a real
// addon, its own vendored LibDnD, a real press-drag-release on the canvas, and
// a window that ends up somewhere else.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <QtTest/QtTest>

#include <lua.hpp>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/load_report.h"
#include "emu/dnd.h"
#include "emu/global_constants.h"
#include "emu/host_common.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget_align.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "support/addon_rig.h"
#include "support/widget_build.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::DndState;
using testsupport::axis;

namespace {

constexpr float kScreenW = 800.0F;
constexpr float kScreenH = 600.0F;

// Logs the name of every DnD event it receives, with the fields that identify
// it. One handler for all five, so the assertions read as a transcript of the
// gesture rather than as five independent counters.
constexpr const char* kWatchAll = R"(
local function watch( name )
  common.RegisterEventHandler( function( params )
    local line = name
    if params.srcId then line = line .. ' src=' .. tostring( params.srcId ) end
    if params.targetId then line = line .. ' tgt=' .. tostring( params.targetId ) end
    if params.enter ~= nil then line = line .. ' enter=' .. tostring( params.enter ) end
    if params.posX then line = line .. ' at=' .. params.posX .. ',' .. params.posY end
    if params.outside ~= nil then line = line .. ' outside=' .. tostring( params.outside ) end
    LogInfo( line )
  end, name )
end
watch( 'EVENT_DND_PICK_ATTEMPT' )
watch( 'EVENT_DND_DRAG_TO' )
watch( 'EVENT_DND_DRAG_OVER' )
watch( 'EVENT_DND_DROP_ATTEMPT' )
watch( 'EVENT_DND_DRAG_CANCELLED' )
)";

} // namespace

namespace {

class TestEmuDnd : public QObject {
    Q_OBJECT

public:
    template <typename T>
    T* keep(std::unique_ptr<T> object) {
        T* const raw = object.get();
        m_keep.push_back(std::move(object));
        return raw;
    }

private slots:
    void init();

    void aFullGestureWalksTheDocumentedStates();
    void anUnconfirmedPickNeverBecomesADrag();
    void anUnconfirmedDropIsAnnouncedAsCancelled();
    void dragOverReportsLeavingBeforeEntering();
    void dragOverRepicksAfterTheLeaveHandler();
    void outsideMotionAndDropHaveNoTargetAndReplay();
    void aNewPressCancelsAnUnreleasedDrag();
    void everythingElseIsNotReadyWhileOneWidgetDrags();
    void cancellingTheGestureInLua();
    void hidingTheSourceEndsTheDrag();
    void unregisteringRaisesAndInterruptsTheDrag();
    void unregisteringKeepsTheRegistrationMadeByItsCancellationHandler();
    void aClickOnlyAttemptsWhenTheWidgetAllowsIt();
    void aJournalReplaysTheWholeGesture();
    void aRealAddonMovesItsOwnWindow();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetForm* m_form = nullptr;
    model::WidgetPanel* m_window = nullptr;
    model::WidgetPanel* m_slot = nullptr;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(*m_addon,
                                       {.screenWidth = kScreenW, .screenHeight = kScreenH},
                                       source, m_error, "setup");
    }

    [[nodiscard]] static QStringList logOf(const AddonRuntime& runtime) {
        QStringList out;
        for (const emu::LogLine& line : runtime.transcript())
            if (line.kind == emu::LogLine::Kind::Message)
                out << line.text;
        return out;
    }

    // The state of a named widget in the running graph, asked the way a script
    // would: through DNDGetState, so the test exercises the binding too.
    [[nodiscard]] static int stateOf(AddonRuntime& runtime, const char* name) {
        const QByteArray probe =
            QStringLiteral(
                "Global( '__state', mainForm:GetChildChecked('%1', true):DNDGetState() )")
                .arg(QString::fromUtf8(name))
                .toUtf8();
        const auto ran = runtime.vm().run(std::span<const char>(probe),
                                          "state");
        if (!ran)
            return -1;
        lua_State* const L = runtime.vm().state();
        lua_getglobal(L, "__state");
        const int state = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        return state;
    }
};

void TestEmuDnd::init() {
    m_keep.clear();
    // MainForm -> Window at 100,100 (200x100), with a Slot at 400,100 (60x60)
    // beside it to drag onto. Both are pickable panels.
    m_window = keep(std::make_unique<model::WidgetPanel>());
    m_window->Name = "Window";
    m_window->Placement.X = axis(100.0F, 200.0F);
    m_window->Placement.Y = axis(100.0F, 100.0F);

    m_slot = keep(std::make_unique<model::WidgetPanel>());
    m_slot->Name = "Slot";
    m_slot->Placement.X = axis(400.0F, 60.0F);
    m_slot->Placement.Y = axis(100.0F, 60.0F);

    m_form = keep(std::make_unique<model::WidgetForm>());
    m_form->Name = "MainForm";
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_window, .href = {}});
    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_slot, .href = {}});

    m_addon = keep(std::make_unique<model::UIAddon>());
    m_addon->Name = "DndAddon";
    m_addon->Form.target = m_form;
}

// The whole documented sequence, in one case, because the states are only
// meaningful in order: NOT_REGISTERED -> READY -> PREPARE -> WAIT_PICK ->
// DRAGGING -> WAIT_DROP -> READY.
void TestEmuDnd::aFullGestureWalksTheDocumentedStates() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
LogInfo( 'before ' .. tostring( wtWindow:DNDGetState() == DND_STATE_NOT_REGISTERED ) )
wtWindow:DNDRegister( 4242, true )
LogInfo( 'registered ' .. tostring( wtWindow:DNDGetState() == DND_STATE_READY ) )
common.RegisterEventHandler( function()
  LogInfo( 'in-pick ' .. tostring( wtWindow:DNDGetState() == DND_STATE_WAIT_PICK_CONFIRMATION ) )
  wtWindow:DNDConfirmPickAttempt()
end, 'EVENT_DND_PICK_ATTEMPT' )
common.RegisterEventHandler( function()
  LogInfo( 'in-drop ' .. tostring( wtWindow:DNDGetState() == DND_STATE_WAIT_DROP_CONFIRMATION ) )
  wtWindow:Show(false)
  wtWindow:DNDConfirmDropAttempt()
end, 'EVENT_DND_DROP_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // Press inside the window; drag-only, so nothing happens until it moves.
    static_cast<void>(runtime->press(150.0F, 150.0F));
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Prepare));

    runtime->moveCursor(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Dragging));

    runtime->moveCursor(420.0F, 130.0F); // over the Slot now
    runtime->release(420.0F, 130.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));

    const QStringList log = logOf(*runtime);
    QCOMPARE(log.value(0), QStringLiteral("before true"));
    QCOMPARE(log.value(1), QStringLiteral("registered true"));
    // The attempt is reported from where the button went down, not from where
    // the cursor had got to when the motion was noticed -- LibDnD anchors the
    // whole drag on this number.
    QVERIFY2(log.contains(QStringLiteral("EVENT_DND_PICK_ATTEMPT src=4242 at=150,150")),
             qPrintable(log.join(u'\n')));
    QVERIFY(log.contains(QStringLiteral("in-pick true")));
    QVERIFY(log.contains(QStringLiteral("EVENT_DND_DRAG_TO src=4242 at=420,130 outside=false")));
    QVERIFY(log.contains(QStringLiteral("in-drop true")));
    // Dropped on the Slot, which nobody registered: DND_INVALID_ID.
    QVERIFY2(log.contains(QStringLiteral("EVENT_DND_DROP_ATTEMPT src=4242 tgt=-1")),
             qPrintable(log.join(u'\n')));
    // A confirmed drop is not a cancellation.
    QVERIFY(!log.contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
}

// Not confirming is how a script declines, and it is the failure this whole
// subsystem exists to make visible: in the game the window simply does not
// move, with no error anywhere.
void TestEmuDnd::anUnconfirmedPickNeverBecomesADrag() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
wtWindow:DNDRegister( 7, true )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    // The attempt was made and refused: back to READY, and no drag followed.
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));

    runtime->moveCursor(400.0F, 150.0F);
    runtime->release(400.0F, 150.0F);
    const QStringList log = logOf(*runtime);
    QVERIFY(log.contains(QStringLiteral("EVENT_DND_PICK_ATTEMPT src=7 at=150,150")));
    QVERIFY2(!log.contains(QStringLiteral("EVENT_DND_DRAG_TO src=7 at=400,150 outside=false")),
             "a refused pick still dragged");
    QVERIFY2(!log.contains(QStringLiteral("EVENT_DND_DROP_ATTEMPT src=7 tgt=-1")),
             "a refused pick still dropped");
    // Nothing was picked up, so there is nothing to announce as cancelled.
    QVERIFY(!log.contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
}

void TestEmuDnd::anUnconfirmedDropIsAnnouncedAsCancelled() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
wtWindow:DNDRegister( 9, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    runtime->release(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));
    // The drag did start, so the script has visuals to undo and is told so.
    QVERIFY(logOf(*runtime).contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
}

// "Событие приходит как вход в контрол, так и на выход из него" -- so a script
// that highlights a slot clears the old one before it lights the new.
void TestEmuDnd::dragOverReportsLeavingBeforeEntering() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
Global( 'wtSlot', mainForm:GetChildChecked( 'Slot', true ) )
wtWindow:DNDRegister( 11, true )
wtSlot:DNDRegister( 22, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(150.0F, 160.0F); // still over the window: it starts the drag
    runtime->moveCursor(420.0F, 130.0F); // now over the slot
    runtime->moveCursor(700.0F, 500.0F); // and over nothing at all

    const QStringList overs = [&] {
        QStringList out;
        for (const QString& line : logOf(*runtime))
            if (line.startsWith(QStringLiteral("EVENT_DND_DRAG_OVER")))
                out << line;
        return out;
    }();
    QCOMPARE(overs,
             QStringList({
                 // entering the source itself, which the PICK algorithm does not
                 // exclude -- it is a pickable widget under the cursor
                 QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=11 enter=true"),
                 QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=11 enter=false"),
                 QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=true"),
                 QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=false"),
                 // the form is under everything and is itself unregistered
                 QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=-1 enter=true"),
             }));
}

void TestEmuDnd::dragOverRepicksAfterTheLeaveHandler() {
    const auto run = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"lua(
        local window = mainForm:GetChildChecked('Window', true)
        local slot = mainForm:GetChildChecked('Slot', true)
        window:DNDRegister(11, true)
        slot:DNDRegister(22, true)
        common.RegisterEventHandler(function() window:DNDConfirmPickAttempt() end,
                                    'EVENT_DND_PICK_ATTEMPT')
        common.RegisterEventHandler(function(p)
            if not p.enter and p.targetId == 11 then slot:Show(false) end
        end, 'EVENT_DND_DRAG_OVER')
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(run->press(150.0F, 150.0F));
    run->moveCursor(150.0F, 160.0F);
    run->moveCursor(420.0F, 130.0F);
    const auto log = logOf(*run);
    QVERIFY(log.contains(QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=11 enter=false")));
    QVERIFY(log.contains(QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=-1 enter=true")));
    QVERIFY(!log.contains(QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=true")));
}

void TestEmuDnd::outsideMotionAndDropHaveNoTargetAndReplay() {
    const QString script = QString::fromUtf8(kWatchAll) + QStringLiteral(R"lua(
        local window = mainForm:GetChildChecked('Window', true)
        local slot = mainForm:GetChildChecked('Slot', true)
        window:DNDRegister(11, true)
        slot:DNDRegister(22, true)
        local chord = bit.bor(KBF_SHIFT, KBF_CTRL)
        assert(KBF_NONE == 0 and bit.band(KBF_SHIFT, KBF_CTRL) == 0)
        assert(bit.band(chord, KBF_ALT) == 0)
        common.RegisterEventHandler(function(params)
            assert(params.kbFlags == chord)
            window:DNDConfirmPickAttempt()
        end, 'EVENT_DND_PICK_ATTEMPT')
        common.RegisterEventHandler(function(params)
            assert(params.kbFlags == (params.outside and chord or KBF_NONE))
        end, 'EVENT_DND_DRAG_TO')
        common.RegisterEventHandler(function(params)
            LogInfo('no target ' .. tostring(params.targetWidget == nil))
        end, 'EVENT_DND_DROP_ATTEMPT')
    )lua");
    const auto recorded = start(script);
    QVERIFY2(recorded, qPrintable(m_error));
    using emu::CursorOutside;
    constexpr float slotX = 420.0F;
    constexpr float slotY = 130.0F;

    static_cast<void>(recorded->press(150.0F, 150.0F));
    // The slot's virtual coordinates can also be reported outside a panned canvas.
    constexpr int heldModifiers = static_cast<int>(emu::keyboardMask(emu::KeyboardFlag::Shift) |
                                                   emu::keyboardMask(emu::KeyboardFlag::Ctrl));
    recorded->moveCursor(slotX, slotY, CursorOutside::Yes, heldModifiers);
    recorded->moveCursor(slotX, slotY);
    recorded->clearCursor(AddonRuntime::CursorExit::HoverOnly);
    recorded->moveCursor(slotX, slotY, CursorOutside::Yes, heldModifiers);
    recorded->moveCursor(slotX, slotY);
    recorded->release(slotX, slotY, AddonRuntime::MouseButton::Left, 0, CursorOutside::Yes);

    const QStringList expected{
        QStringLiteral("EVENT_DND_PICK_ATTEMPT src=11 at=150,150"),
        QStringLiteral("EVENT_DND_DRAG_TO src=11 at=420,130 outside=false"),
        QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=true"),
        QStringLiteral("EVENT_DND_DRAG_TO src=11 at=420,130 outside=true"),
        QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=false"),
        QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=-1 enter=true"),
        QStringLiteral("EVENT_DND_DRAG_TO src=11 at=420,130 outside=false"),
        QStringLiteral("EVENT_DND_DRAG_OVER src=11 tgt=22 enter=true"),
        QStringLiteral("EVENT_DND_DROP_ATTEMPT src=11 tgt=-1"),
        QStringLiteral("no target true"),
        QStringLiteral("EVENT_DND_DRAG_CANCELLED"),
    };
    QCOMPARE(logOf(*recorded), expected);

    const QByteArray text = recorded->journal().toText();
    QVERIFY(text.startsWith("# aoui-emu-journal 3\n"));
    QVERIFY(text.contains(" cursor 420 130 1 " + QByteArray::number(heldModifiers) + '\n'));
    QVERIFY(text.contains(" cursor-off 1\n"));
    QVERIFY(text.contains(" cursor 420 130\n"));
    const auto journal = emu::InputJournal::fromText(text);
    QVERIFY(journal);
    const auto playback = start(script);
    QVERIFY2(playback, qPrintable(m_error));
    playback->replay(*journal);
    QVERIFY(recorded->handlerErrors().empty());
    QVERIFY(playback->handlerErrors().empty());
    QCOMPARE(logOf(*playback), expected);
    QCOMPARE(playback->journal().toText(), text);
}

void TestEmuDnd::aNewPressCancelsAnUnreleasedDrag() {
    const auto run = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"lua(
        local window = mainForm:GetChildChecked('Window', true)
        window:DNDRegister(11, true)
        common.RegisterEventHandler(function() window:DNDConfirmPickAttempt() end,
                                    'EVENT_DND_PICK_ATTEMPT')
    )lua"));
    QVERIFY2(run, qPrintable(m_error));
    static_cast<void>(run->press(150.0F, 150.0F));
    run->moveCursor(420.0F, 130.0F);
    QCOMPARE(stateOf(*run, "Window"), static_cast<int>(DndState::Dragging));
    // The next press arrived because the window never saw the previous release.
    static_cast<void>(run->press(420.0F, 130.0F));
    run->release(420.0F, 130.0F);
    QCOMPARE(stateOf(*run, "Window"), static_cast<int>(DndState::Ready));
    const auto log = logOf(*run);
    QVERIFY(log.contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
    QVERIFY(std::ranges::none_of(log, [](const QString& line) {
        return line.startsWith(QStringLiteral("EVENT_DND_DROP_ATTEMPT"));
    }));
}

// "система занята, перемещается другой виджет и тп".
void TestEmuDnd::everythingElseIsNotReadyWhileOneWidgetDrags() {
    auto runtime = start(QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
Global( 'wtSlot', mainForm:GetChildChecked( 'Slot', true ) )
wtWindow:DNDRegister( 1, true )
wtSlot:DNDRegister( 2, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QCOMPARE(stateOf(*runtime, "Slot"), static_cast<int>(DndState::Ready));
    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Dragging));
    QCOMPARE(stateOf(*runtime, "Slot"), static_cast<int>(DndState::NotReady));
    runtime->release(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Slot"), static_cast<int>(DndState::Ready));
}

// "Процесс drag&drop автоматически прерывается при переходе в невидимое
// состояние виджета (в том числе транзитивно)" -- transitively, so hiding the
// PARENT has to end it too.
void TestEmuDnd::cancellingTheGestureInLua() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
        local window = mainForm:GetChildChecked('Window', true)
        window:DNDRegister(5, true)
        common.RegisterEventHandler(function() window:DNDConfirmPickAttempt() end,
                                    'EVENT_DND_PICK_ATTEMPT')
    )"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Dragging));
    QVERIFY(!runtime->evaluate(
        QStringLiteral("mainForm:GetChildChecked('Window',true):DNDCancelDrag()")));
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));
    QCOMPARE(logOf(*runtime).count(QStringLiteral("EVENT_DND_DRAG_CANCELLED")), 1);
}

void TestEmuDnd::hidingTheSourceEndsTheDrag() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
wtWindow:DNDRegister( 5, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Dragging));

    const QByteArray hide = "mainForm:Show( false )";
    QVERIFY(runtime->vm().run(std::span<const char>(hide), "hide"));
    runtime->step(33);
    QVERIFY(logOf(*runtime).contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));

    QVERIFY(!runtime->evaluate(QStringLiteral("mainForm:Show(true)")));
    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Dragging));
    // The release can also be the first input after the widget was hidden.
    QVERIFY(!runtime->evaluate(QStringLiteral("mainForm:Show(false); mainForm:Show(true)")));
    runtime->release(300.0F, 150.0F);
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::Ready));
    const auto log = logOf(*runtime);
    QCOMPARE(log.count(QStringLiteral("EVENT_DND_DRAG_CANCELLED")), 2);
    QVERIFY(std::ranges::none_of(log, [](const QString& line) {
        return line.startsWith(QStringLiteral("EVENT_DND_DROP_ATTEMPT"));
    }));
}

void TestEmuDnd::unregisteringRaisesAndInterruptsTheDrag() {
    auto runtime = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
Global( 'wtSlot', mainForm:GetChildChecked( 'Slot', true ) )
local ok, err = pcall( function() wtSlot:DNDUnregister() end )
LogInfo( 'raised ' .. tostring( ok == false ) )
wtWindow:DNDRegister( 3, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(logOf(*runtime).contains(QStringLiteral("raised true")));

    static_cast<void>(runtime->press(150.0F, 150.0F));
    runtime->moveCursor(300.0F, 150.0F);
    const QByteArray drop = "wtWindow:DNDUnregister()";
    QVERIFY(runtime->vm().run(std::span<const char>(drop), "unregister"));
    QVERIFY(logOf(*runtime).contains(QStringLiteral("EVENT_DND_DRAG_CANCELLED")));
    QCOMPARE(stateOf(*runtime, "Window"), static_cast<int>(DndState::NotRegistered));
}

void TestEmuDnd::unregisteringKeepsTheRegistrationMadeByItsCancellationHandler() {
    const auto runtime = start(QStringLiteral(R"lua(
        local window = mainForm:GetChildChecked('Window', true)
        window:DNDRegister(11, false)
        common.RegisterEventHandler(function() window:DNDConfirmPickAttempt() end,
                                    'EVENT_DND_PICK_ATTEMPT')
        common.RegisterEventHandler(function() window:DNDRegister(22, false) end,
                                    'EVENT_DND_DRAG_CANCELLED')
        Global('source', window)
    )lua"));
    QVERIFY2(runtime, qPrintable(m_error));
    static_cast<void>(runtime->press(150.0F, 150.0F));
    QVERIFY(runtime->dnd().dragging());

    QVERIFY(!runtime->evaluate(QStringLiteral("source:DNDUnregister()")));
    QVERIFY(!runtime->dnd().dragging());
    const auto registrations = runtime->dnd().registrations();
    QCOMPARE(registrations.size(), std::size_t{1});
    QCOMPARE(registrations.front().id, std::int64_t{22});
    QCOMPARE(registrations.front().state, DndState::Ready);
    QVERIFY(runtime->handlerErrors().empty());
}

// "Можно указать в каком режиме ... может начинаться перетаскивание - либо
// только на перетаскивание, либо как на перетаскивание, так и на клик."
void TestEmuDnd::aClickOnlyAttemptsWhenTheWidgetAllowsIt() {
    // DragOnly: a press that never moves is not an attempt.
    auto dragOnly = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
mainForm:GetChildChecked( 'Window', true ):DNDRegister( 1, true )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(dragOnly->click(150.0F, 150.0F));
    QVERIFY2(logOf(*dragOnly).isEmpty(), qPrintable(logOf(*dragOnly).join(u'\n')));

    // DragAndClick: the same click is one.
    auto both = start(QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
mainForm:GetChildChecked( 'Window', true ):DNDRegister( 1, false )
)"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(both->click(150.0F, 150.0F));
    QVERIFY(logOf(*both).contains(QStringLiteral("EVENT_DND_PICK_ATTEMPT src=1 at=150,150")));
}

// A gesture is three inputs, and a journal that could not replay all three
// would replay a click where a drag was.
void TestEmuDnd::aJournalReplaysTheWholeGesture() {
    const QString source = QString::fromUtf8(kWatchAll) + QStringLiteral(R"(
Global( 'wtWindow', mainForm:GetChildChecked( 'Window', true ) )
wtWindow:DNDRegister( 8, true )
common.RegisterEventHandler( function() wtWindow:DNDConfirmPickAttempt() end,
                             'EVENT_DND_PICK_ATTEMPT' )
common.RegisterEventHandler( function() wtWindow:DNDConfirmDropAttempt() end,
                             'EVENT_DND_DROP_ATTEMPT' )
)");
    auto recorded = start(source);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(recorded->press(150.0F, 150.0F));
    recorded->moveCursor(300.0F, 150.0F);
    recorded->release(300.0F, 150.0F);
    const QStringList first = logOf(*recorded);
    // Released still inside the window, so the drop's target is the dragged
    // widget itself -- the PICK algorithm does not exclude it.
    QVERIFY2(first.contains(QStringLiteral("EVENT_DND_DROP_ATTEMPT src=8 tgt=8")),
             qPrintable(first.join(u'\n')));

    const QByteArray text = recorded->journal().toText();
    QVERIFY2(text.contains("press"), text.constData());
    QVERIFY2(text.contains("release"), text.constData());
    const auto reread = emu::InputJournal::fromText(text);
    QVERIFY2(reread.has_value(), reread ? "" : qPrintable(reread.error()));

    auto replayed = start(source);
    replayed->replay(*reread);
    QCOMPARE(logOf(*replayed), first);
}

// The acceptance rung, and the reason for everything above it. A real addon,
// its own vendored LibDnD, a real press-drag-release, and a window that ends up
// somewhere else. Nothing in the emulator moves it: every unit of that
// displacement was computed by the addon's Lua out of the events this milestone
// added, and the assertion is on the number the ADDON's own API reports back.
void TestEmuDnd::aRealAddonMovesItsOwnWindow() {
    const QByteArray path = qgetenv("AOUI_EMU_MDM");
    const QByteArray common = qgetenv("AOUI_EMU_COMMON");
    if (path.isEmpty() || common.isEmpty())
        QSKIP("set AOUI_EMU_MDM to the ModernDamageMeter folder and AOUI_EMU_COMMON");

    io::Project project{io::toPath(QString::fromLocal8Bit(path))};
    auto* const addon = dynamic_cast<model::UIAddon*>(
        project.load(io::toPath(QString::fromLocal8Bit(path)) / "AddonDesc.(UIAddon).xdb"));
    QVERIFY(addon != nullptr);

    auto runtime = AddonRuntime::create({});
    QVERIFY(runtime.has_value());
    const emu::LoadReport load = (*runtime)->loadAddon(
        *addon, {.commonScriptsDir = io::toPath(QString::fromLocal8Bit(common))});
    // NB the message is evaluated whether or not the condition holds, so it
    // must not reach into an empty vector.
    QVERIFY2(load.errors.empty(),
             load.errors.empty() ? "" : qPrintable(load.errors.front().message));
    // Three virtual seconds: the addon builds its window on the second timer.
    for (int frame = 0; frame < 90; ++frame)
        (*runtime)->step(33);
    QVERIFY((*runtime)->handlerErrors().empty());

    // It registered something for dragging at all -- without this the rest of
    // the case would be measuring nothing. LibDnD builds its ids as
    // `GetId() * DND_CONTAINER_STEP + DND_GENERIC_WIDGET_USER`, so every one of
    // them comes out at 256 modulo the stride; that is the arithmetic of the
    // real constants, and with the invented ones it was not.
    const auto registrations = (*runtime)->dnd().registrations();
    QVERIFY2(!registrations.empty(), "the addon never registered a widget for drag-and-drop");
    for (const auto& registration : registrations)
        QCOMPARE(registration.id % 1000, 256);

    // Which button drags which window is the addon's own bookkeeping -- three
    // of its rows are called DFButton -- so ask LibDnD rather than guessing.
    const QByteArray locate = R"(
Global( '__grabX', -1 ) Global( '__grabY', -1 ) Global( '__x0', 0 ) Global( '__y0', 0 )
local moved = mainForm:GetChildChecked( 'MDMWindow', true )
local place = moved:GetPlacementPlain()
__x0, __y0 = place.posX, place.posY
-- The size grip moves the same widget. Choose the first enabled move handle by id.
local handle
for id, info in pairs( DnD.Widgets ) do
  if info.Enabled and not info.resize and info.wtMovable == moved and
     info.wtReacting:IsVisibleEx() and (not handle or id < handle) then
    handle = id
    local r = info.wtReacting:GetRealRect()
    __grabX, __grabY = r.x1 + r.x / 2, r.y1 + r.y / 2
  end
end
)";
    const auto located = (*runtime)->vm().run(
        std::span<const char>(locate), "locate");
    QVERIFY2(located.has_value(), located ? "" : qPrintable(located.error().message));

    lua_State* const L = (*runtime)->vm().state();
    const auto number = [L](const char* name) {
        lua_getglobal(L, name);
        const auto value = static_cast<float>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return value;
    };
    const float grabX = number("__grabX");
    const float grabY = number("__grabY");
    QVERIFY2(grabX >= 0.0F && grabY >= 0.0F, "the addon's own window has no drag handle on screen");

    // Small and towards the middle of the screen: LibDnD clamps a window to its
    // parent's area, and a clamped drag would be measuring the clamp.
    constexpr float kDx = 60.0F;
    constexpr float kDy = 40.0F;
    static_cast<void>((*runtime)->press(grabX, grabY));
    // Two moves: the first is the drag attempt, the second the drag itself.
    (*runtime)->moveCursor(grabX + kDx / 2.0F, grabY + kDy / 2.0F);
    (*runtime)->moveCursor(grabX + kDx, grabY + kDy);
    (*runtime)->release(grabX + kDx, grabY + kDy);
    QVERIFY((*runtime)->handlerErrors().empty());

    const QByteArray measure = R"(
local place = mainForm:GetChildChecked( 'MDMWindow', true ):GetPlacementPlain()
LogInfo( 'moved ' .. ( place.posX - __x0 ) .. ' ' .. ( place.posY - __y0 ) )
)";
    const auto measured = (*runtime)->vm().run(
        std::span<const char>(measure), "measure");
    QVERIFY2(measured.has_value(), measured ? "" : qPrintable(measured.error().message));
    // The exact offset, not a threshold: LibDnD sets posX = reset + dx, and the
    // run reports the cursor in the units the placement is written in.
    QCOMPARE(logOf(**runtime).back(), QStringLiteral("moved 60 40"));
}

} // namespace

QTEST_MAIN(TestEmuDnd)
#include "test_emu_dnd.moc"
