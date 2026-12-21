// Widget effects on the virtual clock: fade, move and resize. The bars every
// addon draws are resize effects, so "does a bar fill" is the question here --
// and it is asked through GetRealRect, the same way a script would ask.

#include <cmath>
#include <memory>
#include <span>
#include <vector>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/host_common.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/layout.h"
#include "render/turn.h"
#include "support/addon_rig.h"
#include "support/widget_build.h"

using namespace aoui;
using emu::AddonRuntime;
using testsupport::axis;
using testsupport::logOf;

namespace {

constexpr float kScreenW = 800.0F;
constexpr float kScreenH = 600.0F;

} // namespace

namespace {

class TestEmuEffects : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aResizeEffectFillsTheBarOverTime();
    void aNilDurationLastsASecond();
    void finishLeavesTheWidgetWhereItIs();
    void finishWithTrueJumpsToTheEnd();
    void aPartialStartTakesTheRestFromTheWidget();
    void oneEffectOfEachKindRunsPerWidget();
    void aFinishedEffectAnnouncesItselfWhenAsked();
    void rotationAndTextScaleRunOnTheVirtualClock();
    void rotateSetsTheAngleAndRefusesNonsense();
    void aMissingRotationStartIsTheCurrentAngle();
    void rotateWithChildrenPinsTheRootsCentreAtTheCall();
    void theRememberedPointIsOfTheScreenNotOfTheLayout();
    void theWithChildrenEffectTurnsTheSubtreeAboutTheLiveCentre();
    void aPlainRotationAfterASubtreeOneTurnsOnlyTheWidget();
    void aSequenceThatPlaysNothingLeavesTheReachAlone();
    void absurdDurationsAreRefusedNotCast();
    void theAlgorithmShapesTheLeg();
    void aSequenceSpeaksInItsOwnEvents();
    void aCycledSequenceRunsUntilInterrupted();
    void aHandlerMayReplaceTheSequenceItHears();
    void aStartOffsetWrapsAroundTheSequence();
    void needEventInASequenceIsRemarkedNotHonoured();
    void finishAllAndDestroyReachEveryKind();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetForm* m_form = nullptr;
    model::WidgetPanel* m_bar = nullptr;
    QString m_error;

    template <typename T>
    T* keep(std::unique_ptr<T> object) {
        T* const raw = object.get();
        m_keep.push_back(std::move(object));
        return raw;
    }

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(
            *m_addon, {.screenWidth = kScreenW, .screenHeight = kScreenH}, source, m_error);
    }

    // The bar inside the RUN's graph. A run works on a private copy, so the
    // document's own widget is never the one that moves -- asking it would
    // report "nothing happened" no matter what the effect did.
    [[nodiscard]] static const model::Widget* barIn(const AddonRuntime& runtime) {
        const model::Widget* const form = runtime.sandboxForm();
        if (form == nullptr)
            return nullptr;
        for (const model::Ref<model::Widget>& child : form->Children)
            if (const auto* const widget = dynamic_cast<const model::Widget*>(child.target);
                widget != nullptr && widget->Name == "Bar")
                return widget;
        return nullptr;
    }

    // What the canvas would draw: the run's own layout, not the model field.
    [[nodiscard]] static render::Rect rectOfBar(AddonRuntime& runtime) {
        const model::Widget* const bar = barIn(runtime);
        if (bar == nullptr)
            return render::Rect{.x = -1, .y = -1, .w = -1, .h = -1};
        return runtime.layout().rectOf(*bar).value_or(
            render::Rect{.x = -1, .y = -1, .w = -1, .h = -1});
    }

    [[nodiscard]] static float widthOf(AddonRuntime& runtime) { return rectOfBar(runtime).w; }
};

void TestEmuEffects::init() {
    m_keep.clear();
    // A bar 200 wide inside a form: exactly the shape ModernUI animates.
    m_bar = keep(std::make_unique<model::WidgetPanel>());
    m_bar->Name = "Bar";
    m_bar->Placement.X = axis(0.0F, 200.0F);
    m_bar->Placement.Y = axis(0.0F, 20.0F);

    m_form = keep(std::make_unique<model::WidgetForm>());
    m_form->Name = "MainForm";
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    // A TextView beside it: text scale is a TextViewSafe method, and a panel
    // must not answer it.
    auto* const label = keep(std::make_unique<model::WidgetTextView>());
    label->Name = "Label";
    label->Placement.X = axis(0.0F, 200.0F);
    label->Placement.Y = axis(30.0F, 20.0F);

    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_bar, .href = {}});
    m_form->Children.push_back(model::Ref<model::Widget>{.target = label, .href = {}});

    m_addon = keep(std::make_unique<model::UIAddon>());
    m_addon->Name = "EffectAddon";
    m_addon->Form.target = m_form;
}

void TestEmuEffects::aResizeEffectFillsTheBarOverTime() {
    // The corpus form: a partial finish table and nothing else.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 100 }, 1000, EA_MONOTONOUS_INCREASE)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QCOMPARE(widthOf(*runtime), 200.0F); // the frame it started on
    runtime->step(500);
    QCOMPARE(widthOf(*runtime), 150.0F); // half way, half the distance
    runtime->step(500);
    QCOMPARE(widthOf(*runtime), 100.0F); // and it lands on the end
    runtime->step(500);
    QCOMPARE(widthOf(*runtime), 100.0F); // and stays there
}

void TestEmuEffects::aNilDurationLastsASecond() {
    // "в случае nil используется значение 1000". Ours read the argument with a
    // default of 0, which the runner finished on the spot -- so every effect
    // started without a duration was invisible.
    auto runtime = start(QStringLiteral(
        "mainForm:GetChildChecked('Bar', true):PlayResizeEffect(nil, { sizeX = 0 })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    QCOMPARE(widthOf(*runtime), 100.0F);
    runtime->step(500);
    QCOMPARE(widthOf(*runtime), 0.0F);
}

void TestEmuEffects::finishLeavesTheWidgetWhereItIs() {
    // FinishEffect's finalPosition defaults to FALSE: "оставить виджет в том
    // состоянии в котором он находится в момент прерывания". Ours jumped to the
    // end regardless, and MSBT calls exactly this default form.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 0 }, 1000)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(250);
    QCOMPARE(widthOf(*runtime), 150.0F);

    const auto finish = QStringLiteral(
        "mainForm:GetChildChecked('Bar', true):FinishResizeEffect()\n");
    const QByteArray utf8 = finish.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "finish"));
    QCOMPARE(widthOf(*runtime), 150.0F);
    runtime->step(1000); // and the sequence really is gone
    QCOMPARE(widthOf(*runtime), 150.0F);
}

void TestEmuEffects::finishWithTrueJumpsToTheEnd() {
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 0 }, 1000)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(250);

    const auto finish = QStringLiteral(
        "mainForm:GetChildChecked('Bar', true):FinishResizeEffect(true)\n");
    const QByteArray utf8 = finish.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "finish"));
    QCOMPARE(widthOf(*runtime), 0.0F);
}

void TestEmuEffects::aPartialStartTakesTheRestFromTheWidget() {
    // "недостающие данные будут взяты из текущего состояния виджета": a move
    // that names only posX must not drag posY to zero with it.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:SetPlacementPlain({ posX = 10, posY = 40 })\n"
        "bar:PlayMoveEffect(nil, { posX = 110 }, 1000)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    const render::Rect rect = rectOfBar(*runtime);
    QCOMPARE(rect.x, 60.0F); // half way from 10 to 110
    QCOMPARE(rect.y, 40.0F); // untouched, which is the whole point
}

void TestEmuEffects::oneEffectOfEachKindRunsPerWidget() {
    // "На виджете в один момент времени может существовать не более одного
    // эффекта каждого типа" -- so a second resize replaces the first, while a
    // move runs alongside both.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 0 }, 1000)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 400 }, 1000)\n"
        "bar:PlayMoveEffect(nil, { posX = 100 }, 1000)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    const render::Rect rect = rectOfBar(*runtime);
    QCOMPARE(rect.w, 300.0F); // the second resize won: 200 -> 400, half way
    QCOMPARE(rect.x, 50.0F);  // and the move ran at the same time
}

void TestEmuEffects::aFinishedEffectAnnouncesItselfWhenAsked() {
    // EVENT_EFFECT_FINISHED carries the widget and the ET_* type, and arrives
    // only when the play asked for it -- ModernUI hides its buff tooltip from
    // this event and from nothing else.
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo(params.wtOwner:GetName() .. '/' .. tostring(params.effectType == ET_RESIZE))\n"
        "end, 'EVENT_EFFECT_FINISHED')\n"
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 0 }, 100, nil, true)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList());
    runtime->step(100);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("Bar/true")}));

    // And an unasked-for one stays quiet: the negative control for the flag.
    auto quiet = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('fired') end, 'EVENT_EFFECT_FINISHED')\n"
        "mainForm:GetChildChecked('Bar', true):PlayResizeEffect(nil, { sizeX = 0 }, 100)\n"));
    quiet->step(100);
    QCOMPARE(logOf(*quiet), QStringList());
}

void TestEmuEffects::rotationAndTextScaleRunOnTheVirtualClock() {
    // The half addons wait on: the angle is readable while the effect runs,
    // and EVENT_EFFECT_FINISHED arrives with the right ET_* when it ends. (The
    // canvas draws the angle and the scale too -- test_layout_pick and
    // test_offscreen hold that half.)
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo(tostring(params.effectType == ET_TEXTURE_ROTATION))\n"
        "end, 'EVENT_EFFECT_FINISHED')\n"
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "LogInfo(string.format('%.2f', bar:GetRotation()))\n"
        "bar:PlayRotationEffect(0, 2, 100, nil, true)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The answer and nothing else: GetRotation used to add a stand-in line
    // saying the canvas draws every widget unturned, which is no longer so.
    QCOMPARE(logOf(*runtime), QStringList{QStringLiteral("0.00")});

    // Halfway through: turned, and readable.
    runtime->step(50);
    const QByteArray probe = "LogInfo(string.format('%.2f', "
                             "mainForm:GetChildChecked('Bar', true):GetRotation()))\n";
    QVERIFY(runtime->vm().run(std::span<const char>(probe), "probe"));
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("1.00"));

    runtime->step(50);
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("true"));

    // Nonsense from a script does not become state an addon reads back: a NaN
    // angle would poison every GetRotation it does arithmetic on, and the
    // documented scale range starts at zero. Same discipline as the durations.
    auto guarded = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayRotationEffect(0/0, 0/0, 100)\n"
        "LogInfo(string.format('%.2f', bar:GetRotation()))\n"
        "local text = mainForm:GetChildChecked('Label', true)\n"
        "text:PlayTextScaleEffect(-5, -5, 100)\n"
        "LogInfo(string.format('%.2f', text:GetTextScale()))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    guarded->step(100);
    QCOMPARE(logOf(*guarded).back(), QStringLiteral("0.00"));

    // Text scale is the same shape, and nil means "back to unscaled" rather
    // than "zero" -- the docs say so outright.
    const auto scaled = start(QStringLiteral(
        "local text = mainForm:GetChildChecked('Label', true)\n"
        "text:SetTextScale(1.5)\n"
        "LogInfo(string.format('%.2f', text:GetTextScale()))\n"
        "text:SetTextScale(nil)\n"
        "LogInfo(string.format('%.2f', text:GetTextScale()))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*scaled),
             QStringList({QStringLiteral("1.50"), QStringLiteral("1.00")}));
}

void TestEmuEffects::rotateSetsTheAngleAndRefusesNonsense() {
    // Rotate is the effect's angle set by hand -- the same number GetRotation
    // reads and the canvas turns by -- and it keeps the effect channel's guard:
    // NaN and the infinities are no angle, and leave the one there was.
    const auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:Rotate(1.5)\n"
        "LogInfo(string.format('%.2f', bar:GetRotation()))\n"
        "bar:Rotate(0/0)\n"
        "bar:Rotate(math.huge)\n"
        "LogInfo(string.format('%.2f', bar:GetRotation()))\n"
        "bar:Rotate(-1e300)\n" // finite, and past float: saturated, not UB
        "LogInfo(tostring(bar:GetRotation() < -1e38))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("1.50"), QStringLiteral("1.50"),
                                           QStringLiteral("true")}));
}

void TestEmuEffects::aMissingRotationStartIsTheCurrentAngle() {
    // The rotation and text-scale channels live beside the graph (Transforms),
    // and "недостающие значения" fill from the widget's CURRENT state -- the
    // store's answer, not zero. A scale that filled from zero would grow every
    // text from nothing; an angle that filled from zero would snap a turned
    // widget straight before turning it again.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayRotationEffect(0, 2, 100)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(100); // the first effect ends at angle 2

    const QByteArray resume = "mainForm:GetChildChecked('Bar', true)"
                              ":PlayRotationEffect(nil, 3, 100)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(resume), "resume"));
    runtime->step(50); // halfway from 2 to 3 -- from 0 it would read 1.50
    const QByteArray probe = "LogInfo(string.format('%.2f', "
                             "mainForm:GetChildChecked('Bar', true):GetRotation()))\n";
    QVERIFY(runtime->vm().run(std::span<const char>(probe), "probe"));
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("2.50"));

    // Text scale rests at 1.0, and a set value is "where the widget is".
    auto scaled = start(QStringLiteral(
        "local text = mainForm:GetChildChecked('Label', true)\n"
        "text:SetTextScale(1.5)\n"
        "text:PlayTextScaleEffect(nil, 2.5, 100)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    scaled->step(50); // halfway from 1.5 to 2.5 -- from 0 it would read 1.25
    const QByteArray scaleProbe = "LogInfo(string.format('%.2f', "
                                  "mainForm:GetChildChecked('Label', true):GetTextScale()))\n";
    QVERIFY(scaled->vm().run(std::span<const char>(scaleProbe),
                             "scaleProbe"));
    QCOMPARE(logOf(*scaled).back(), QStringLiteral("2.00"));
}

// RotateWithChildren: «вокруг "запомненной" точки на экране (центра основного
// виджета)», remembered AT THE CALL -- «после перемещения надо заново вызвать
// данную функцию для перерасчёта запомненной точки». Moved, the bar turns about
// where its centre was; called again, about where it is now.
void TestEmuEffects::rotateWithChildrenPinsTheRootsCentreAtTheCall() {
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:RotateWithChildren(math.pi / 2)\n"
        "LogInfo(string.format('%.2f', bar:GetRotation()))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("1.57"));
    const model::Widget* const bar = barIn(*runtime);
    QVERIFY(bar != nullptr);
    const render::RunHooks hooks = runtime->canvasHooks();
    render::Turn turn = hooks.turn(*bar);
    QCOMPARE(turn.reach, render::TurnReach::Subtree);
    QVERIFY(turn.screenPivot.has_value());
    QCOMPARE(turn.screenPivot->x, 100.0F); // the bar spans 0..200 x 0..20
    QCOMPARE(turn.screenPivot->y, 10.0F);

    const QByteArray move = "local bar = mainForm:GetChildChecked('Bar', true)\n"
                            "bar:SetPlacementPlain({ posX = 300 })\n";
    QVERIFY(runtime->vm().run(std::span<const char>(move), "move"));
    QCOMPARE(rectOfBar(*runtime).x, 300.0F);
    const auto kept = hooks.turn(*bar).screenPivot;
    QVERIFY(kept.has_value());
    QCOMPARE(kept->x, 100.0F); // still the remembered point

    const QByteArray again = "mainForm:GetChildChecked('Bar', true):RotateWithChildren(1)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(again), "again"));
    turn = hooks.turn(*bar);
    QVERIFY(turn.screenPivot.has_value());
    QCOMPARE(turn.screenPivot->x, 400.0F);
    QCOMPARE(turn.radians, 1.0F);
}

// «запомненной" точки на экране»: a point of the SCREEN, in its real pixels. A
// window of another size lays the virtual screen out at another scale, and the
// point RotateWithChildren remembers then is the widget's centre in THAT
// window's pixels -- which is what the layout divides back by its scale.
void TestEmuEffects::theRememberedPointIsOfTheScreenNotOfTheLayout() {
    auto runtime = start(QStringLiteral("-- nothing yet\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->resizeScreen(3840.0F, 2160.0F);
    const float ppu = runtime->layout().pixelScale().pixelsPerUnit;
    QVERIFY2(ppu != 1.0F, "the window change did not change the scale");
    const QByteArray turn = "mainForm:GetChildChecked('Bar', true):RotateWithChildren(1)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(turn), "turn"));
    const model::Widget* const bar = barIn(*runtime);
    QVERIFY(bar != nullptr);
    const render::Rect box = rectOfBar(*runtime);
    const render::Turn remembered = runtime->canvasHooks().turn(*bar);
    QVERIFY(remembered.screenPivot.has_value());
    QCOMPARE(remembered.screenPivot->x, (box.x + (box.w / 2.0F)) * ppu);
    QCOMPARE(remembered.screenPivot->y, (box.y + (box.h / 2.0F)) * ppu);
}

// PlayRotationWithChildrenEffect: «аналогично PlayRotationEffect, но применяется
// не только к целевому виджету, но и рекурсивно к его детям». The same effect on
// the same clock, finished the same way; it reaches the subtree, about the
// widget's centre as it is laid out while it plays (nothing is remembered).
void TestEmuEffects::theWithChildrenEffectTurnsTheSubtreeAboutTheLiveCentre() {
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(params)\n"
        "  LogInfo('finished ' .. tostring(params.effectType == ET_TEXTURE_ROTATION))\n"
        "end, 'EVENT_EFFECT_FINISHED')\n"
        "mainForm:GetChildChecked('Bar', true):PlayRotationWithChildrenEffect(0, 2, 100, nil,"
        " true)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const model::Widget* const bar = barIn(*runtime);
    QVERIFY(bar != nullptr);
    runtime->step(50);
    const render::Turn halfway = runtime->canvasHooks().turn(*bar);
    QCOMPARE(halfway.reach, render::TurnReach::Subtree);
    QVERIFY(!halfway.screenPivot.has_value());
    QCOMPARE_LT(std::abs(halfway.radians - 1.0F), 1e-3F);
    runtime->step(50);
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("finished true"));
}

// The last call says how far a turn reaches, as it says the angle: Rotate or
// PlayRotationEffect after a subtree turn turns the widget's own textures only.
void TestEmuEffects::aPlainRotationAfterASubtreeOneTurnsOnlyTheWidget() {
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:RotateWithChildren(1)\n"
        "bar:Rotate(0.5)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const model::Widget* const bar = barIn(*runtime);
    QVERIFY(bar != nullptr);
    const render::RunHooks hooks = runtime->canvasHooks();
    QCOMPARE(hooks.turn(*bar).reach, render::TurnReach::Widget);
    QCOMPARE(hooks.turn(*bar).radians, 0.5F);
    QVERIFY(!hooks.turn(*bar).screenPivot.has_value());

    const QByteArray effect = "local bar = mainForm:GetChildChecked('Bar', true)\n"
                              "bar:RotateWithChildren(1)\n"
                              "bar:PlayRotationEffect(1, 2, 100)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(effect), "effect"));
    QCOMPARE(hooks.turn(*bar).reach, render::TurnReach::Widget);
}

// A sequence with no legs plays nothing, so it has no say in how far the turn
// reaches: the subtree stays turned about the point RotateWithChildren
// remembered, and a plain turn stays the widget's own.
void TestEmuEffects::aSequenceThatPlaysNothingLeavesTheReachAlone() {
    auto runtime = start(QStringLiteral("local bar = mainForm:GetChildChecked('Bar', true)\n"
                                        "bar:RotateWithChildren(0.3)\n"
                                        "bar:PlayRotationEffectSequence({})\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const model::Widget* const bar = barIn(*runtime);
    QVERIFY(bar != nullptr);
    const render::RunHooks hooks = runtime->canvasHooks();
    QCOMPARE(hooks.turn(*bar).reach, render::TurnReach::Subtree);
    QVERIFY(hooks.turn(*bar).screenPivot.has_value());

    const QByteArray plain = "local bar = mainForm:GetChildChecked('Bar', true)\n"
                             "bar:Rotate(0.3)\n"
                             "bar:PlayRotationWithChildrenEffectSequence({ 'not a leg' })\n";
    QVERIFY(runtime->vm().run(std::span<const char>(plain), "plain"));
    QCOMPARE(hooks.turn(*bar).reach, render::TurnReach::Widget);
}

void TestEmuEffects::absurdDurationsAreRefusedNotCast() {
    // A duration from a script is untrusted: NaN and infinity have no integer
    // conversion, and a negative one would run backwards forever.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayResizeEffect(nil, { sizeX = 0 }, 0/0)\n"
        "bar:PlayMoveEffect(nil, { posX = 50 }, -1)\n"
        "bar:PlayFadeEffect(1, 0, 1/0)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(33);
    // Nothing hung, nothing was cast into undefined behaviour; the zero-length
    // ones simply completed on the first step.
    QCOMPARE(widthOf(*runtime), 0.0F);
}

void TestEmuEffects::theAlgorithmShapesTheLeg() {
    // EA_SYMMETRIC_FLASH, "изменение параметра с последующим восстановлением":
    // out to the finish at half time and back, so it ENDS where it started.
    // UniverseMeter pulses its selected row with exactly this; read as a plain
    // ramp, the row would fade in once and stay lit.
    auto flash = start(QStringLiteral(
        "mainForm:GetChildChecked('Bar', true)"
        ":PlayResizeEffect(nil, { sizeX = 100 }, 1000, EA_SYMMETRIC_FLASH)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    flash->step(250);
    QCOMPARE(widthOf(*flash), 150.0F); // a quarter of the time, half of the way out
    flash->step(250);
    QCOMPARE(widthOf(*flash), 100.0F); // the far end at half time
    flash->step(500);
    QCOMPARE(widthOf(*flash), 200.0F); // and home again

    // The table form of algoDesc carries the same number in `type`, and
    // EA_ACCELERATED starts from rest: a quarter of the way at half time.
    auto accelerated = start(QStringLiteral(
        "mainForm:GetChildChecked('Bar', true)"
        ":PlayResizeEffect(nil, { sizeX = 100 }, 1000, { type = EA_ACCELERATED })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    accelerated->step(500);
    QCOMPARE(widthOf(*accelerated), 175.0F);

    // A sequence leg names its algorithm fourth, and the next leg starts from
    // where a flash LEAVES the widget -- its start -- not from its finish.
    auto legs = start(QStringLiteral(
        "mainForm:GetChildChecked('Bar', true):PlayResizeEffectSequence({\n"
        "  { nil, { sizeX = 100 }, 100, EA_SYMMETRIC_FLASH },\n"
        "  { nil, { sizeX = 0 }, 100 } })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    legs->step(150);
    QCOMPARE(widthOf(*legs), 100.0F); // half way from 200 to 0, not from 100
}

void TestEmuEffects::aSequenceSpeaksInItsOwnEvents() {
    // A sequence is not a single effect: sendStepEvent announces every step
    // but the last as EVENT_EFFECT_SEQUENCE_STEP, sendFinishEvent the end as
    // EVENT_EFFECT_SEQUENCE_FINISHED -- both with the label, "приводится к
    // строке" -- and EVENT_EFFECT_FINISHED is never the sequence's word.
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function(p)\n"
        "  LogInfo('step ' .. p.step .. ' ' .. type(p.label) .. ' ' .. p.label)\n"
        "end, 'EVENT_EFFECT_SEQUENCE_STEP')\n"
        "common.RegisterEventHandler(function(p)\n"
        "  LogInfo('done ' .. p.wtOwner:GetName() .. ' ' .. tostring(p.effectType == ET_FADE)\n"
        "          .. ' ' .. p.label)\n"
        "end, 'EVENT_EFFECT_SEQUENCE_FINISHED')\n"
        "common.RegisterEventHandler(function() LogInfo('single') end, 'EVENT_EFFECT_FINISHED')\n"
        "mainForm:GetChildChecked('Bar', true):PlayFadeEffectSequence({\n"
        "  { 1, 0, 100 }, { 0, 1, 100 }, { 1, 0.5, 100 },\n"
        "  sendStepEvent = true, sendFinishEvent = true, eventLabel = 7 })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(100);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("step 1 string 7")}));
    runtime->step(200);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("step 1 string 7"),
                                           QStringLiteral("step 2 string 7"),
                                           QStringLiteral("done Bar true 7")}));

    // Neither flag, no word -- the negative control for both.
    auto quiet = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('step') end, 'EVENT_EFFECT_SEQUENCE_STEP')\n"
        "common.RegisterEventHandler(function() LogInfo('done') end,\n"
        "  'EVENT_EFFECT_SEQUENCE_FINISHED')\n"
        "mainForm:GetChildChecked('Bar', true):PlayFadeEffectSequence({ { 1, 0, 100 }, { 0, 1, 100 } })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    quiet->step(300);
    QCOMPARE(logOf(*quiet), QStringList());
}

void TestEmuEffects::aCycledSequenceRunsUntilInterrupted() {
    // UniverseMeter's whole timer, verbatim: ONE cycled leg asking for step
    // events, and a handler that checks the owner and the type. "Зацикленная
    // цепочка эффектов будет исполняться до явного прерывания", so the one leg
    // is never the last and every lap is announced.
    auto runtime = start(QStringLiteral(
        "local timer = mainForm:GetChildChecked('Bar', true)\n"
        "local ticks = 0\n"
        "common.RegisterEventHandler(function(p)\n"
        "  if p.effectType ~= ET_FADE or p.wtOwner ~= timer then return end\n"
        "  ticks = ticks + 1\n"
        "  LogInfo('tick ' .. ticks .. ' ' .. p.step)\n"
        "end, 'EVENT_EFFECT_SEQUENCE_STEP')\n"
        "common.RegisterEventHandler(function() LogInfo('done') end,\n"
        "  'EVENT_EFFECT_SEQUENCE_FINISHED')\n"
        "timer:PlayFadeEffectSequence({ { 1.0, 1.0, 1000, EA_MONOTONOUS_INCREASE },\n"
        "  cycled = true, sendStepEvent = true })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(1000);
    runtime->step(1000);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("tick 1 1"),
                                           QStringLiteral("tick 2 1")}));
    // A frame longer than a lap still announces each lap it covered.
    runtime->step(2000);
    QCOMPARE(logOf(*runtime).size(), 4);

    // Interrupted, it stops -- and FinishEffect's sendEvent is the sequence's
    // own event, the one a play with sendFinishEvent would have sent.
    const QByteArray stop = "mainForm:GetChildChecked('Bar', true):FinishFadeEffect(false, true)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(stop), "stop"));
    QCOMPARE(logOf(*runtime).back(), QStringLiteral("done"));
    runtime->step(3000);
    QCOMPARE(logOf(*runtime).size(), 5);

    // A cycled chain of legs that last nothing cannot go round: it ends at
    // once instead of spinning the frame forever.
    auto empty = start(QStringLiteral(
        "mainForm:GetChildChecked('Bar', true):PlayFadeEffectSequence({ { 1, 0, 0 },\n"
        "  cycled = true, sendStepEvent = true })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    empty->step(100);
    QCOMPARE(logOf(*empty), QStringList());
}

void TestEmuEffects::aHandlerMayReplaceTheSequenceItHears() {
    // One long frame covers both legs: the step is announced, and its handler
    // starts a fresh fade on the same widget -- which replaces the chain. The
    // chain's own ending, collected in the same frame, belongs to the chain;
    // landing it on the new fade would snap that fade to its end at once.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "common.RegisterEventHandler(function()\n"
        "  bar:PlayFadeEffect(0, 1, 1000)\n"
        "end, 'EVENT_EFFECT_SEQUENCE_STEP')\n"
        "bar:PlayFadeEffectSequence({ { 1, 0, 100 }, { 0, 1, 100 }, sendStepEvent = true })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(200);
    runtime->step(500);
    const QByteArray probe = "LogInfo(string.format('%.2f', "
                             "mainForm:GetChildChecked('Bar', true):GetFade()))\n";
    QVERIFY(runtime->vm().run(std::span<const char>(probe), "probe"));
    QCOMPARE(testsupport::saidByTheAddon(*runtime).back(), QStringLiteral("0.50"));
}

void TestEmuEffects::aStartOffsetWrapsAroundTheSequence() {
    // "может быть больше длительности цепочки, тогда start = start % duration":
    // 2500 into a 1000 ms chain is 500 in, placed there on the frame it starts.
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('step') end, 'EVENT_EFFECT_SEQUENCE_STEP')\n"
        "mainForm:GetChildChecked('Bar', true):PlayResizeEffectSequence({\n"
        "  { nil, { sizeX = 150 }, 500 }, { nil, { sizeX = 50 }, 500 },\n"
        "  startOffsetMs = 2500, sendStepEvent = true })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(widthOf(*runtime), 150.0F); // the end of the first leg
    // The leg the offset jumped over was never played, so never announced.
    QCOMPARE(logOf(*runtime), QStringList());
    runtime->step(250);
    QCOMPARE(widthOf(*runtime), 100.0F);
}

void TestEmuEffects::needEventInASequenceIsRemarkedNotHonoured() {
    // needEvent is the single effect's flag. In a sequence table it is not a
    // field at all, and the client does nothing with it -- ours used to read it
    // there and send an event the game never would. Now: no event, and one
    // remark (not a line of the addon's) saying which field was meant.
    auto runtime = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('fired') end, 'EVENT_EFFECT_FINISHED')\n"
        "common.RegisterEventHandler(function() LogInfo('fired') end,\n"
        "  'EVENT_EFFECT_SEQUENCE_FINISHED')\n"
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayFadeEffectSequence({ { 1, 0, 100 }, needEvent = true })\n"
        "bar:PlayMoveEffectSequence({ { nil, { posX = 10 }, 100 }, needEvent = true })\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(100);
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList());
    qsizetype remarks = 0;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Remark && line.subject == QStringLiteral("needEvent"))
            ++remarks;
    QCOMPARE(remarks, qsizetype{1});
}

void TestEmuEffects::finishAllAndDestroyReachEveryKind() {
    // FinishAllEffects and DestroyWidget used to walk a list of three kinds,
    // so a rotation or a text scale survived both: kept turning after "finish
    // everything", and finished -- event and all -- on a widget already gone.
    auto runtime = start(QStringLiteral(
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "local text = mainForm:GetChildChecked('Label', true)\n"
        "bar:PlayRotationEffect(0, 2, 1000)\n"
        "text:PlayTextScaleEffect(1, 3, 1000)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(500);
    const QByteArray finish = "mainForm:GetChildChecked('Bar', true):FinishAllEffects()\n"
                              "mainForm:GetChildChecked('Label', true):FinishAllEffects()\n";
    QVERIFY(runtime->vm().run(std::span<const char>(finish), "finish"));
    runtime->step(500);
    const QByteArray probe = "LogInfo(string.format('%.2f %.2f',\n"
                             "  mainForm:GetChildChecked('Bar', true):GetRotation(),\n"
                             "  mainForm:GetChildChecked('Label', true):GetTextScale()))\n";
    QVERIFY(runtime->vm().run(std::span<const char>(probe), "probe"));
    QCOMPARE(testsupport::saidByTheAddon(*runtime).back(), QStringLiteral("1.00 2.00"));

    auto destroyed = start(QStringLiteral(
        "common.RegisterEventHandler(function() LogInfo('fired') end, 'EVENT_EFFECT_FINISHED')\n"
        "local bar = mainForm:GetChildChecked('Bar', true)\n"
        "bar:PlayRotationEffect(0, 2, 100, nil, true)\n"
        "bar:DestroyWidget()\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    destroyed->step(100);
    QCOMPARE(testsupport::saidByTheAddon(*destroyed), QStringList());
}

} // namespace

QTEST_MAIN(TestEmuEffects)
#include "test_emu_effects.moc"
