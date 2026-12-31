// Widgets as the client's scripts see them: name lookup, the TWidget tree the
// game's WidgetCore builds in one engine call, identity, destruction and the
// flat placement table.

#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QColor>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/host_common.h"
#include "emu/input_journal.h"
#include "emu/layer_colors.h"
#include "emu/lua_vm.h"
#include "emu/reaction_map.h"
#include "emu/run_report.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/wstring.h"
#include "io/lua_text.h"
#include "io/text_file.h"
#include "model/blend_effect.h"
#include "model/ref.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget_align.h"
#include "model/widget_layer.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/layout.h"
#include "render/text.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;

namespace {

class TestEmuWidget : public QObject {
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
    void showNotificationsAreRefcountedAndOnlyOnRealChanges();

    void findsNamedChildren();
    void checkedRaisesWhereUncheckedReturnsNil();
    void hidesUnnamedWidgetsAndTheirSubtrees();
    void buildsTheWidgetCoreTree();
    void keepsIdentityAndInstanceIds();
    void roundTripsThePlacementTable();
    void aPreposterousPriorityStaysPreposterous();
    void aPlacementNumberNoFieldCanHoldIsRefusedOrSaturated();
    void destroyedWidgetsRaiseAndTakeTheirChildren();
    void reportsTheClientTypeName();
    void createsWidgetsFromADescriptor();
    void aDescriptorOutlivesItsTemplate();
    void addChildRehomesAWidget();
    void textValuesReachTheRenderer();
    void buttonVariantsSwitch();
    void backgroundColoursReachTheRenderer();
    void backgroundRequiresALayer();
    void backgroundMayBeInheritedOrExternal();
    void frontAndAnimatedLayersKeepIndependentState();
    void scrollbarSliderReferencesSurviveCloning();
    void anotherAddonsFormIsAStandIn();
    void containerLinesStackUp();
    void fadeEffectsSurviveNonsenseFromScript();
    void anEditBoxShowsTheTextAScriptWroteIntoIt();
    void aSliderRemembersItsStepsAndItsKnob();
    void clearingABackgroundTextureReachesTheRenderer();
    void theGamesOwnIconsReachTheRenderer();
    void dndRegistrationSurvivesEnableAndDisable();
    void dndIdArithmeticRoundTrips();
    void everyWidgetHasItsOwnNumericId();
    void anEditLineHandsBackItsTextAsAPlainString();
    void editLinePlainTextUsesTheVmEncoding();
    void aPasswordFieldHandsBackAsterisks();
    void aTextViewReadsBackWhatIsDrawn();
    void valuedTextKeepsInheritedDefaultsAndIndependentTags();
    void valuedTextResolvesLikeATextView();
    void nestedTextValuesSupplyFormatClassesAndContent();
    void aValuedObjectAnswersThatItIsOne();
    void tagAttributesAreRewrittenInTheMarkupItself();
    void setFormatReplacesTheWidgetsFormatFile();
    void anUnturnedWidgetReadsZero();
    void theWidgetMethodsThatAskAboutTheGraphAndPaintIt();
    void theCaretAndWhatItEditsInAnEditLine();
    void somebodyTypingReachesTheFocusedField();
    void textLimitsAndRotation();
    void textContainerMeasuresContent();
    void textContainerWrapsToWidth();
    void textContainerKeepsRowFormats();
    void textContainerRotatesStyledRows();
    void textContainerClampsNegativeRowHeight();
    void theLastEighteenMethodsComeOffTheWall();
    void textStylesOverrideOneInstance();
    void sharedSizingChildrenAreInternalInEveryInstance();
    void sceneMembershipAndVisibilityFollowTheWidget();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetForm* m_form = nullptr;

    // Like run(), but hands back the runtime so a case can look at the graph
    // and the layout the script left behind.
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(*m_addon, {}, source, m_lastError);
    }

    // Only the lines a script itself logged, in order.
    //
    // By KIND, not by level: the emulator's own remarks about the client's
    // interface are informational too, and filtering by loudness quietly put
    // them in a list that says it holds what the addon said.
    [[nodiscard]] static QStringList logOf(const AddonRuntime& runtime) {
        QStringList out;
        for (const emu::LogLine& line : runtime.transcript())
            if (line.kind == emu::LogLine::Kind::Message)
                out << line.text;
        return out;
    }

    // The copy of a document widget inside a run's sandbox, by name.
    [[nodiscard]] static model::Widget* sandboxWidget(AddonRuntime& runtime,
                                                      std::string_view name) {
        const auto find = [&name](this const auto& self, model::Widget& node) -> model::Widget* {
            if (node.Name == name)
                return &node;
            for (model::Widget* child : emu::WidgetRegistry::childrenOf(node))
                if (model::Widget* const hit = self(*child); hit != nullptr)
                    return hit;
            return nullptr;
        };
        model::Widget* const form = runtime.sandboxForm();
        return form == nullptr ? nullptr : find(*form);
    }

    // Runs `source` against a freshly started runtime; returns its transcript.
    [[nodiscard]] QStringList run(const QString& source, bool expectSuccess = true) {
        const auto runtime = AddonRuntime::create({});
        Q_ASSERT(runtime.has_value());
        static_cast<void>((*runtime)->loadAddon(*m_addon));
        const QByteArray utf8 = source.toUtf8();
        const auto ran = (*runtime)->vm().run(std::span<const char>(utf8),
                                              "test");
        if (expectSuccess && !ran)
            m_lastError = ran.error().message;
        else if (!ran)
            m_lastError = ran.error().message;
        else
            m_lastError.clear();
        QStringList out;
        for (const emu::LogLine& line : (*runtime)->transcript())
            out << line.text;
        return out;
    }

    // Text widgets, added only by the cases that need them: several older cases
    // count what the form holds, and a shared graph that grows breaks them.
    void addTextWidgets() {
        auto* label = keep(std::make_unique<model::WidgetTextView>());
        label->Name = "Label";
        auto* field = keep(std::make_unique<model::WidgetEditLine>());
        field->Name = "Field";
        auto* secret = keep(std::make_unique<model::WidgetEditLine>());
        secret->Name = "Secret";
        secret->isPassword = true;
        m_form->Children.push_back(model::Ref<model::Widget>{.target = label, .href = {}});
        m_form->Children.push_back(model::Ref<model::Widget>{.target = field, .href = {}});
        m_form->Children.push_back(model::Ref<model::Widget>{.target = secret, .href = {}});
    }

    QString m_lastError;
};

void TestEmuWidget::init() {
    m_keep.clear();
    // MainForm -> Panel -> Button, plus an unnamed spacer holding a Hidden one.
    auto* button = keep(std::make_unique<model::WidgetButton>());
    button->Name = "Button";

    auto* panel = keep(std::make_unique<model::WidgetPanel>());
    panel->Name = "Panel";
    panel->Children.push_back(model::Ref<model::Widget>{.target = button, .href = {}});

    auto* hidden = keep(std::make_unique<model::WidgetPanel>());
    hidden->Name = "Hidden";

    auto* spacer = keep(std::make_unique<model::WidgetPanel>()); // deliberately unnamed
    spacer->Children.push_back(model::Ref<model::Widget>{.target = hidden, .href = {}});

    auto* form = keep(std::make_unique<model::WidgetForm>());
    form->Name = "MainForm";
    form->Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});
    form->Children.push_back(model::Ref<model::Widget>{.target = spacer, .href = {}});

    auto* addon = keep(std::make_unique<model::UIAddon>());
    addon->Name = "TestAddon";
    addon->Form.target = form;
    m_addon = addon;
    m_form = form;
}

void TestEmuWidget::findsNamedChildren() {
    const QStringList log = run(QStringLiteral(
        "LogInfo(mainForm:GetName())\n"
        "LogInfo(mainForm:GetChildChecked('Panel'):GetName())\n"
        "LogInfo(mainForm:GetChildChecked('Button', true):GetName())\n"
        "LogInfo(mainForm:GetChildChecked('Panel'):GetParent():GetName())\n"
        "LogInfo(mainForm:GetAddonName())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("MainForm"), QStringLiteral("Panel"),
                               QStringLiteral("Button"), QStringLiteral("MainForm"),
                               QStringLiteral("UserAddon/TestAddon")}));
}

void TestEmuWidget::checkedRaisesWhereUncheckedReturnsNil() {
    // Unchecked is the "may be absent" lookup...
    static_cast<void>(run(QStringLiteral("assert(mainForm:GetChildUnchecked('Nope') == nil)\n"
                       "assert(mainForm:GetChildChecked('Panel') ~= nil)\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // ...while Checked promises the child exists, so a miss must be loud.
    static_cast<void>(run(QStringLiteral("mainForm:GetChildChecked('Nope')\n"), false));
    QVERIFY(m_lastError.contains(QStringLiteral("no child named 'Nope'")));

    // Non-recursive by default: Button is a grandchild.
    static_cast<void>(run(QStringLiteral("assert(mainForm:GetChildUnchecked('Button') == nil)\n"
                       "assert(mainForm:GetChildUnchecked('Button', true) ~= nil)\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuWidget::hidesUnnamedWidgetsAndTheirSubtrees() {
    // Two different rules, and only one of them is about lookup.
    // GetNamedChildren omits unnamed widgets outright ("Контролы, не имеющие
    // имени, считаются служебными и в список не попадают"), and the TWidget
    // tree drops their subtrees with them (asserted in buildsTheWidgetCoreTree).
    // The recursive GetChild* lookup is documented only as "искать у
    // вложенных", so it still reaches a named widget under an unnamed parent.
    const QStringList log = run(QStringLiteral(
        "local names = {}\n"
        "for _, w in ipairs(mainForm:GetNamedChildren()) do names[#names+1] = w:GetName() end\n"
        "LogInfo(table.concat(names, ','))\n"
        "assert(mainForm:GetChildUnchecked('Hidden') == nil, 'found a grandchild non-recursively')\n"
        "assert(mainForm:GetChildUnchecked('Hidden', true) ~= nil, 'recursive lookup stopped at an unnamed parent')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("Panel")}));
}

void TestEmuWidget::buildsTheWidgetCoreTree() {
    const QStringList log = run(QStringLiteral(
        "local byId = {}\n"
        "local index = function() return nil end\n"
        "local tree = mainForm:GetWidgetCoreTree(index, byId)\n"
        "assert(tree.wtPanel ~= nil, 'named child missing')\n"
        "assert(tree.wtPanel.wtButton ~= nil, 'grandchild missing')\n"
        "assert(rawget(tree, 'wtHidden') == nil, 'unnamed subtree leaked')\n"
        "local meta = getmetatable(tree.wtPanel)\n"
        "assert(meta.__index == index, 'index function not installed')\n"
        "assert(meta.widget:GetName() == 'Panel', 'raw widget missing')\n"
        "assert(meta.id ~= nil, 'instance id missing')\n"
        "assert(byId[meta.id] == tree.wtPanel, 'map not filled')\n"
        "local n = 0\n"
        "for _ in pairs(byId) do n = n + 1 end\n"
        "LogInfo(tostring(n))\n"
        "local again = mainForm:GetWidgetCoreTree(index, byId)\n"
        "assert(again == tree, 'rebuilt instead of memoized')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("3")})); // form, panel, button
}

void TestEmuWidget::keepsIdentityAndInstanceIds() {
    static_cast<void>(run(QStringLiteral(
        "local a = mainForm:GetChildChecked('Panel')\n"
        "local b = mainForm:GetChildChecked('Panel')\n"
        "assert(a == b, 'two lookups gave different objects')\n"
        "assert(a:IsEqual(b))\n"
        "assert(a:GetInstanceId() == b:GetInstanceId())\n"
        "assert(a:GetInstanceId() ~= mainForm:GetInstanceId())\n"
        "local t = {}\n"
        "t[a:GetInstanceId()] = 'stored'\n"
        "assert(t[b:GetInstanceId()] == 'stored', 'id is not a usable key')\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuWidget::roundTripsThePlacementTable() {
    const QStringList log = run(QStringLiteral(
        "local p = mainForm:GetChildChecked('Panel')\n"
        "p:SetPlacementPlain{ posX = 10, posY = 20, sizeX = 100, sizeY = 50,\n"
        "                     alignX = WIDGET_ALIGN_CENTER }\n"
        "local got = p:GetPlacementPlain()\n"
        "LogInfo(string.format('%d,%d,%d,%d,%d', got.posX, got.posY, got.sizeX, got.sizeY,\n"
        "                      got.alignX))\n"
        "p:SetPlacementPlain{ posY = 93 }\n" // partial update, the documented idiom
        "local after = p:GetPlacementPlain()\n"
        "LogInfo(string.format('%d,%d', after.posX, after.posY))\n"
        "assert(stateMainForm:GetChildChecked('Panel', true) == p)\n"
        "assert(mainForm:GetParent() == nil)\n"
        "local stateChild = stateMainForm:CreateChildByDesc(p:GetWidgetDesc())\n"
        "stateChild:SetName('StateChild')\n"
        "assert(stateChild:GetParent() == stateMainForm)\n"
        "assert(stateMainForm:GetChildUnchecked('StateChild') == stateChild)\n"
        "local sawChild = false\n"
        "for _, w in ipairs(stateMainForm:GetNamedChildren()) do\n"
        "  sawChild = sawChild or w == stateChild\n"
        "end\n"
        "assert(sawChild)\n"
        "local before = p:GetRealRect().y1\n"
        "p:SetPlacementPlain({posY = 123}, true)\n"
        "assert(p:GetPlacementPlain().posY == 123 and p:GetRealRect().y1 == before)\n"
        "assert(not pcall(function() p:AddChild(p) end))\n"
        "assert(not pcall(function() p:CreateChildByDesc(nil) end))\n"
        "mainForm:Reposition()\n"
        "assert(p:GetRealRect().y1 == before)\n"
        "assert(p:Reposition() == p and p:GetRealRect().y1 ~= before)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("10,20,100,50,2"), QStringLiteral("10,93")}));
}

void TestEmuWidget::aPreposterousPriorityStaysPreposterous() {
    // LUA_INTEGER is 64-bit here, and a plain static_cast<int> would fold 2^32
    // onto 0 -- a valid priority. The narrowing saturates instead (intArgument),
    // so a preposterous magnitude stays preposterous, and a legitimate negative
    // priority (drawn under its siblings) survives untouched.
    static_cast<void>(run(QStringLiteral(
        "local p = mainForm:GetChildChecked('Panel')\n"
        "p:SetPriority(4294967296)\n"
        "assert(p:GetPriority() == 2147483647, 'folded onto an innocent value')\n"
        "p:SetPriority(-3)\n"
        "assert(p:GetPriority() == -3, 'a negative priority is legitimate')\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// A placement table is numbers, and Lua has one kind of number. An alignment
// that names no alignment used to be cast into the field all the same (`7`
// stayed a seven no layout branch knows, and `1e300` -- which has no integer to
// become -- landed on WIDGET_ALIGN_LOW); a position past what a float holds
// became an infinity. Both are now what an absent field is, or the largest
// float of their sign.
void TestEmuWidget::aPlacementNumberNoFieldCanHoldIsRefusedOrSaturated() {
    static_cast<void>(run(QStringLiteral(
        "local p = mainForm:GetChildChecked('Panel')\n"
        "p:SetPlacementPlain{ alignX = WIDGET_ALIGN_CENTER }\n"
        "assert(not pcall(function() p:SetPlacementPlain{posX = 10, sizingY = -3} end))\n"
        "p:SetPlacementPlain{alignX = 1e300, alignY = 0/0}\n"
        "local got = p:GetPlacementPlain()\n"
        "assert(got.alignX == WIDGET_ALIGN_CENTER, 'alignX: ' .. tostring(got.alignX))\n"
        "assert(got.sizingX == WIDGET_SIZING_DEFAULT, 'sizingX: ' .. tostring(got.sizingX))\n"
        "assert(got.alignY == WIDGET_ALIGN_LOW, 'alignY: ' .. tostring(got.alignY))\n"
        "assert(got.sizingY == WIDGET_SIZING_DEFAULT, 'sizingY: ' .. tostring(got.sizingY))\n"
        // The control: a number that does name an enumerator is still taken,
        // and a fraction still truncates the way the cast always did.
        "p:SetPlacementPlain{ alignX = WIDGET_ALIGN_BOTH, alignY = WIDGET_ALIGN_HIGH + 0.5 }\n"
        "got = p:GetPlacementPlain()\n"
        "assert(got.alignX == WIDGET_ALIGN_BOTH and got.alignY == WIDGET_ALIGN_HIGH, 'control')\n"
        "p:SetPlacementPlain{ posX = 1e300, sizeX = -1e300 }\n"
        "got = p:GetPlacementPlain()\n"
        "assert(got.posX > 1e38 and got.posX < math.huge, 'posX: ' .. tostring(got.posX))\n"
        "assert(got.sizeX < -1e38 and got.sizeX > -math.huge, 'sizeX: ' .. tostring(got.sizeX))\n"
        // And the readers of a layout that such a placement produced.
        "p:SetFade(1e300)\n"
        "assert(p:GetFade() == 1, 'fade: ' .. tostring(p:GetFade()))\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// This case used to assert the OLD semantics -- that a dead handle's method
// CALL raises -- and it is inverted deliberately. The published guards
// (Healer's `if not widget.IsVisible ...`, WidgetCore's `type(w[k]) ==
// 'function'`) can only work if the methods READ as nothing, and those addons
// work in the game; the raise survives where the callee needs a widget it
// cannot have -- a dead handle passed as an argument.
void TestEmuWidget::destroyedWidgetsRaiseAndTakeTheirChildren() {
    static_cast<void>(run(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel')\n"
        "local button = panel:GetChildChecked('Button')\n"
        "panel:DestroyWidget()\n"
        "assert(panel:IsValid() == false, 'still valid')\n"
        "assert(button:IsValid() == false, 'child survived its parent')\n"
        "assert(mainForm:GetChildUnchecked('Panel') == nil, 'still attached')\n"
        // Methods vanish from a retired handle -- the guard's no-branch.
        "assert(panel.GetName == nil, 'a dead handle still had methods')\n"
        "assert(button.Show == nil, 'a dead child handle still had methods')\n"
        "assert(type(panel.IsValid) == 'function', 'IsValid must survive')\n"
        "assert(tostring(panel) == 'widget(destroyed)', tostring(panel))\n"
        "assert(panel == panel, 'a dead handle stopped equalling itself')\n"
        // A live widget is untouched by somebody else's retirement.
        "assert(type(mainForm.GetName) == 'function', 'the shared table was damaged')\n"
        // As an ARGUMENT it still raises: the callee cannot answer about it.
        "local me = avatar.GetId()\n"
        "assert(me ~= nil, 'no avatar to hang the control on')\n"
        "local ok, err = pcall(object.AttachWidget2D, me, panel)\n"
        "assert(ok == false, 'a destroyed widget was attachable')\n"
        "assert(string.find(tostring(err), 'destroyed') ~= nil, tostring(err))\n")));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuWidget::reportsTheClientTypeName() {
    const QStringList log = run(QStringLiteral(
        "LogInfo(apitype(mainForm))\n"
        "LogInfo(apitype(mainForm:GetChildChecked('Panel')))\n"
        "LogInfo(apitype(mainForm:GetChildChecked('Button', true)))\n"
        "LogInfo(apitype('plain string'))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("FormSafe"), QStringLiteral("PanelSafe"),
                               QStringLiteral("ButtonSafe"), QStringLiteral("string")}));
}

// The idiom every list-building addon uses: take a template's descriptor, then
// stamp copies of it under a host widget and rename them.
void TestEmuWidget::createsWidgetsFromADescriptor() {
    // Geometry, so the clone can be checked where it matters: on the canvas.
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    auto* const panel = dynamic_cast<model::Widget*>(m_form->Children.front().target);
    panel->Placement.X = model::WidgetPlacement{.Align = model::WidgetAlign::WIDGET_ALIGN_LOW,
                                                .Pos = 40.0F,
                                                .Size = 120.0F};
    panel->Placement.Y = model::WidgetPlacement{.Align = model::WidgetAlign::WIDGET_ALIGN_LOW,
                                                .Pos = 60.0F,
                                                .Size = 30.0F};

    const auto runtime = start(QStringLiteral(
        "local template = mainForm:GetChildChecked('Panel')\n"
        "local desc = template:GetWidgetDesc()\n"
        "assert(apitype(desc) == 'WidgetDesc', apitype(desc))\n"
        "for i = 1, 3 do\n"
        "  local clone = mainForm:CreateChildByDesc(desc)\n"
        "  clone:SetName('Row' .. i)\n"
        "end\n"
        // Each call is a new widget, and the copy brought the template's own
        // children along.
        "local first = mainForm:GetChildChecked('Row1')\n"
        "local second = mainForm:GetChildChecked('Row2')\n"
        "assert(first ~= second, 'the same widget came back twice')\n"
        "assert(first:GetInstanceId() ~= second:GetInstanceId(), 'shared instance id')\n"
        "assert(first:GetChildChecked('Button') ~= nil, 'the subtree was not copied')\n"
        "assert(first:GetChildChecked('Button') ~= template:GetChildChecked('Button'),\n"
        "  'the copy shares the original child')\n"
        "assert(mainForm:GetChildChecked('Panel'):GetName() == 'Panel', 'the template moved')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // The clones are in the graph the canvas draws -- laid out on the next
    // pass, carrying the template's geometry -- and the document's own widgets
    // are untouched (the run works on a copy).
    const model::Widget* const row = sandboxWidget(*runtime, "Row3");
    const model::Widget* const template_ = sandboxWidget(*runtime, "Panel");
    QVERIFY(row != nullptr);
    const std::optional<render::Rect> rowRect = runtime->layout().rectOf(*row);
    const std::optional<render::Rect> templateRect = runtime->layout().rectOf(*template_);
    QVERIFY(rowRect.has_value());
    QVERIFY(templateRect.has_value());
    QCOMPARE(rowRect->x, templateRect->x);
    QCOMPARE(rowRect->y, templateRect->y);
    QCOMPARE(rowRect->w, 120.0F);
    QCOMPARE(rowRect->h, 30.0F);
    QCOMPARE(m_form->Children.size(), std::size_t(2));
}

// WidgetFactory takes a descriptor and immediately destroys the widget it came
// from; the descriptor has to keep working, which is exactly why a destroyed
// widget's memory outlives the run.
void TestEmuWidget::aDescriptorOutlivesItsTemplate() {
    const auto runtime = start(QStringLiteral(
        "local template = mainForm:GetChildChecked('Panel')\n"
        "local desc = template:GetWidgetDesc()\n"
        "template:DestroyWidget()\n"
        "local clone = mainForm:CreateChildByDesc(desc)\n"
        "clone:SetName('FromDeadTemplate')\n"
        "assert(clone:IsValid(), 'the clone is dead on arrival')\n"
        "assert(clone:GetChildChecked('Button') ~= nil, 'the subtree did not come along')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(sandboxWidget(*runtime, "FromDeadTemplate") != nullptr);
}

void TestEmuWidget::addChildRehomesAWidget() {
    const auto runtime = start(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel')\n"
        "local button = panel:GetChildChecked('Button')\n"
        "mainForm:AddChild(button)\n"
        "assert(button:GetParent():GetName() == 'MainForm', 'parent not updated')\n"
        "assert(panel:GetChildUnchecked('Button') == nil, 'still under the old parent')\n"
        "assert(mainForm:GetChildChecked('Button') ~= nil, 'not under the new one')\n"
        // The client refuses the two cases that would corrupt the tree.
        "assert(pcall(function() mainForm:AddChild(mainForm) end) == false, 'self-parenting')\n"
        "assert(pcall(function() panel:AddChild(mainForm) end) == false, 'a form was adopted')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// SetVal has nowhere to go in the model -- a tagged value there is a file
// reference -- so it lands in the run's value store, which the renderer reads
// through the TextContext hook.
void TestEmuWidget::textValuesReachTheRenderer() {
    auto* const label = keep(std::make_unique<model::WidgetTextView>());
    label->Name = "Label";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = label, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local label = mainForm:GetChildChecked('Label')\n"
        "label:SetVal('name', userMods.ToWString('Hello'))\n"
        "label:SetTextValues{ level = 42 }\n"
        // A panel is not a text widget, and the client does not give it these.
        "assert(mainForm:GetChildChecked('Panel').SetVal == nil, 'panels answer SetVal')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Label");
    QVERIFY(inSandbox != nullptr);
    const auto hook = runtime->textHook();
    QCOMPARE(hook(*inSandbox, QStringLiteral("name")), QStringLiteral("Hello"));
    QCOMPARE(hook(*inSandbox, QStringLiteral("level")), QStringLiteral("42"));
    QCOMPARE(hook(*inSandbox, QStringLiteral("absent")), std::nullopt);

    // ClearValues drops the lot, as documented.
    const QByteArray clear = "mainForm:GetChildChecked('Label'):ClearValues()\n";
    QVERIFY(runtime->vm().run(std::span<const char>(clear), "clear"));
    QCOMPARE(hook(*inSandbox, QStringLiteral("name")), std::nullopt);
}

// SetBackgroundColor is how the corpus paints itself -- every bar, panel and
// AceGUI element of ModernUI goes through it -- and none of it is in the XDB, so
// the colour is run state the canvas asks the runtime for, like SetVal's text.
// The docs are explicit that a partial colour changes only the components it
// names, which is what makes a base value necessary rather than a fresh table.
void TestEmuWidget::backgroundColoursReachTheRenderer() {
    auto* const layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
    layer->Color = "0xff204060"; // what the XDB says the panel looks like
    auto* const panel = keep(std::make_unique<model::WidgetPanel>());
    panel->Name = "Painted";
    panel->BackLayer.target = layer;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Painted')\n"
        "local before = panel:GetBackgroundColor()\n"
        "assert(math.abs(before.b - 0x60 / 255) < 0.01, 'the layer colour is the starting point')\n"
        "panel:SetBackgroundColor{ r = 1.0, g = 0.5, b = 0.0, a = 1.0 }\n"
        "panel:SetBackgroundColor{ a = 0.5 }\n")); // partial: only alpha moves
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Painted");
    QVERIFY(inSandbox != nullptr);
    const auto hook = runtime->colourHook();
    const std::optional<QColor> painted = hook(*inSandbox);
    QVERIFY(painted.has_value());
    QCOMPARE(painted->red(), 255);
    QCOMPARE(painted->green(), 128);
    QCOMPARE(painted->blue(), 0);
    QCOMPARE(painted->alpha(), 128);

    // The document's own widget is untouched: a run paints its copy.
    QCOMPARE(QString::fromStdString(layer->Color), QStringLiteral("0xff204060"));
    QVERIFY(!hook(*m_form).has_value()); // nobody painted the form

    // And the layout takes it from there.
    const render::Layout laid = render::layoutWidget(
        *runtime->sandboxForm(), 1024, 768, {.run = {.backgroundColor = hook}});
    QVERIFY(std::ranges::any_of(laid.draws.fills(), [](const render::ColoredRect& fill) {
        return fill.color == QColor(255, 128, 0, 128);
    }));
}

void TestEmuWidget::backgroundRequiresALayer() {
    auto* const button = keep(std::make_unique<model::WidgetButton>());
    button->Name = "States";
    auto& variant = button->Variants.emplace_back();
    variant.StateNormal.LayerMain.target =
        keep(std::make_unique<model::WidgetLayerSimpleTexture>());
    variant.StatePushed.LayerMain = variant.StateNormal.LayerMain;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = button, .href = {}});

    const auto runtime =
        start(QStringLiteral("local b = mainForm:GetChildChecked('States')\n"
                             "local desc = b:GetWidgetDesc()\n"
                             "local expected = \"Can't get current color (Back layer not exist)\"\n"
                             "local function check(clone)\n"
                             "    local ok, err = pcall(clone.SetBackgroundColor, clone, {a = 0})\n"
                             "    assert(not ok and err:find(expected, 1, true))\n"
                             "end\n"
                             "check(mainForm:CreateChildByDesc(desc))\n"
                             "check(mainForm:CreateWidgetByDesc(desc))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const auto revision = runtime->binding().registry().revision();
    const QByteArray paint = "mainForm:GetChildChecked('States'):SetBackgroundColor{a = 0}";
    const auto result = runtime->vm().run(std::span<const char>(paint), "paint");
    QVERIFY(!result);
    QVERIFY(result.error().message.contains(QStringLiteral("Back layer not exist")));
    QCOMPARE(runtime->binding().registry().revision(), revision);
    const auto* const original = sandboxWidget(*runtime, "States");
    QVERIFY(original != nullptr);
    QVERIFY(!runtime->colourHook()(*original).has_value());
}

void TestEmuWidget::backgroundMayBeInheritedOrExternal() {
    auto* const layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
    layer->Color = "0x00204060";
    auto* const base = keep(std::make_unique<model::WidgetPanel>());
    base->BackLayer.target = layer;
    auto* const panel = keep(std::make_unique<model::WidgetPanel>());
    panel->Name = "Inherited";
    panel->Header.Prototype.target = base;
    auto* const external = keep(std::make_unique<model::WidgetPanel>());
    external->Name = "External";
    external->BackLayer.href = "/Interface/EmptyScalingLayer.(WidgetLayerSimpleTexture).xdb";
    for (auto* const child : {panel, external})
        m_form->Children.push_back(model::Ref<model::Widget>{.target = child, .href = {}});

    const auto runtime = start(QStringLiteral(R"(
        local p = mainForm:GetChildChecked("Inherited")
        p:SetBackgroundColor{r = 1}
        local c = p:GetBackgroundColor()
        assert(c.r == 1 and c.a == 0 and math.abs(c.b - 0x60 / 255) < 0.01)
        mainForm:GetChildChecked("External"):SetBackgroundColor{a = 0}
    )"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuWidget::frontAndAnimatedLayersKeepIndependentState() {
    auto* const front = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
    front->Color = "0xff204060";
    auto* const back = keep(std::make_unique<model::WidgetLayerAnimatedTexture>());
    auto* const panel = keep(std::make_unique<model::WidgetPanel>());
    panel->Name = "Painted";
    panel->FrontLayer.target = front;
    panel->BackLayer.target = back;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});

    const auto runtime = start(QStringLiteral(R"(
        local w = mainForm:GetChildChecked('Painted')
        assert(w:HasForeground() and w:HasBackground())
        local old = w:GetForegroundColor()
        assert(math.abs(old.g - 0x40 / 255) < 0.01)
        w:SetForegroundColor({r=1, b=0})
        local color = w:GetForegroundColor()
        assert(color.r == 1 and color.g == old.g and color.b == 0 and color.a == 1)
        w:SetForegroundBlendEffect(BLEND_EFFECT_ADD)
        w:SetForegroundClearMaskEffect({r=0,g=1,b=0,a=1}, {r=0,g=0,b=1,a=1})
        w:SetForegroundTexture(nil)
        w:PlayBackground(true)
    )"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* painted = sandboxWidget(*runtime, "Painted");
    QVERIFY(painted != nullptr);
    const auto* const layer = dynamic_cast<const model::WidgetLayer*>(painted->FrontLayer.target);
    QVERIFY(layer != nullptr);
    QCOMPARE(layer->BlendEffect, std::optional{model::BlendEffectType::BLEND_EFFECT_ADD});
    const auto mask = runtime->colours().clearMask(*painted, emu::LayerColors::Layer::Foreground);
    QVERIFY(mask.has_value());
    QCOMPARE(mask->primary, QColor(0, 255, 0));
    QCOMPARE(mask->secondary, QColor(0, 0, 255));
    QCOMPARE(runtime->foregroundColourHook()(*painted), std::optional{QColor(255, 64, 0)});
    QCOMPARE(runtime->foregroundTextureHook()(*painted),
             std::optional<const model::UITexture*>(nullptr));
    QVERIFY(!runtime->textureHook()(*painted).has_value());
    const auto* const anim =
        dynamic_cast<const model::WidgetLayerAnimatedTexture*>(painted->BackLayer.target);
    QVERIFY(anim != nullptr);
    QVERIFY(anim->playImmidiatly.value_or(false) && anim->repeatForever.value_or(false));
    QVERIFY(
        !runtime->evaluate(QStringLiteral("mainForm:GetChildChecked('Painted'):PlayBackground()")));
    QVERIFY(!anim->repeatForever.value_or(true));
    QVERIFY(!back->playImmidiatly.has_value() && !front->BlendEffect.has_value());
}

void TestEmuWidget::scrollbarSliderReferencesSurviveCloning() {
    auto* const discrete = keep(std::make_unique<model::WidgetDiscreteScrollBar>());
    auto* const smooth = keep(std::make_unique<model::WidgetGlideScrollBar>());
    auto* const steps = keep(std::make_unique<model::WidgetDiscreteSlider>());
    auto* const glide = keep(std::make_unique<model::WidgetGlideSlider>());
    discrete->Name = "StepBar";
    smooth->Name = "GlideBar";
    steps->stepsCount = 7;
    glide->discreteStep = 12;
    discrete->slider.target = steps;
    smooth->slider.target = glide;
    m_form->Children.push_back(model::Ref<model::Widget>{.target = discrete, .href = {}});
    m_form->Children.push_back(model::Ref<model::Widget>{.target = smooth, .href = {}});
    const auto runtime = start(QStringLiteral(R"(
        local first = mainForm:GetChildChecked('StepBar')
        local second = mainForm:GetChildChecked('GlideBar')
        assert(first:GetId() ~= second:GetId() and first:GetParent() == second:GetParent())
    )"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* first =
        dynamic_cast<const model::WidgetDiscreteScrollBar*>(sandboxWidget(*runtime, "StepBar"));
    const auto* second =
        dynamic_cast<const model::WidgetGlideScrollBar*>(sandboxWidget(*runtime, "GlideBar"));
    QVERIFY(first && second);
    const auto* stepCopy = dynamic_cast<const model::WidgetDiscreteSlider*>(first->slider.target);
    const auto* glideCopy = dynamic_cast<const model::WidgetGlideSlider*>(second->slider.target);
    QVERIFY(stepCopy && glideCopy && stepCopy != steps && glideCopy != glide);
    QCOMPARE(stepCopy->stepsCount.value_or(0), 7);
    QCOMPARE(glideCopy->discreteStep.value_or(0), 12);
}

void TestEmuWidget::anEditBoxShowsTheTextAScriptWroteIntoIt() {
    auto edit = std::make_unique<model::WidgetEditLine>();
    edit->Name = "Field";
    edit->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    edit->Placement.X.Size = 200;
    edit->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    edit->Placement.Y.Size = 24;
    auto* const raw = edit.get();
    m_form->Children.push_back(model::Ref<model::Widget>{.target = raw, .href = {}});
    m_keep.push_back(std::move(edit));

    const auto runtime = start(QStringLiteral(
        "local field = mainForm:GetChildChecked('Field', true)\n"
        "field:SetMaxSize(64)\n"
        "field:SetText(userMods.ToWString('Тестировщик'))\n"
        "LogInfo(userMods.FromWString(field:GetText()))\n"
        "LogInfo(tostring(field:GetMaxSize()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(logOf(*runtime),
             QStringList({QString::fromUtf8("Тестировщик"), QStringLiteral("64")}));

    // The point is not the store but the canvas: an edit box has to reach the
    // renderer as a text item, or a filled-in field draws nothing.
    render::TextContext context;
    context.runtimeValue = runtime->textHook();
    const render::Layout laid = render::layoutWidget(*runtime->sandboxForm(), 1024, 768, {});
    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Field");
    QVERIFY(inSandbox != nullptr);
    const auto item =
        std::ranges::find_if(laid.draws.texts(), [inSandbox](const render::TextItem& text) {
            return text.widget == inSandbox;
        });
    QVERIFY2(item != laid.draws.texts().end(),
             "an edit box is not a text item -- it will draw nothing");
    const render::ResolvedText resolved = render::resolveEditText(
        dynamic_cast<const model::WidgetEditBase&>(*inSandbox), context);
    QVERIFY(resolved.valid);
    QCOMPARE(resolved.text, QString::fromUtf8("Тестировщик"));

    // And the length cap went back into the model the editor reads.
    QCOMPARE(dynamic_cast<const model::WidgetEditBase&>(*inSandbox).maxSymbolsCount.value_or(0),
             64);
}

void TestEmuWidget::aSliderRemembersItsStepsAndItsKnob() {
    auto slider = std::make_unique<model::WidgetDiscreteSlider>();
    slider->Name = "Steps";
    auto* const raw = slider.get();
    m_form->Children.push_back(model::Ref<model::Widget>{.target = raw, .href = {}});
    m_keep.push_back(std::move(slider));

    const auto runtime = start(QStringLiteral(
        "local slider = mainForm:GetChildChecked('Steps', true)\n"
        "slider:SetStepsCount(5)\n"
        "slider:SetPos(3)\n"
        "LogInfo(tostring(slider:GetStepsCount()) .. '/' .. tostring(slider:GetPos()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("5/3")}));

    // The step count is a real XDB field, so it lands in the model; the knob is
    // runtime state and must NOT (the document is not what a run is editing).
    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Steps");
    QVERIFY(inSandbox != nullptr);
    QCOMPARE(dynamic_cast<const model::WidgetDiscreteSlider&>(*inSandbox).stepsCount.value_or(0),
             5);
    QVERIFY(!raw->stepsCount.has_value()); // the document's own copy is untouched
}

void TestEmuWidget::clearingABackgroundTextureReachesTheRenderer() {
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0xff204060";
    auto icon = std::make_unique<model::WidgetPanel>();
    icon->Name = "Icon";
    icon->BackLayer.target = layer.get();
    auto* const raw = icon.get();
    m_form->Children.push_back(model::Ref<model::Widget>{.target = raw, .href = {}});
    m_keep.push_back(std::move(icon));
    m_keep.push_back(std::move(layer));

    const auto runtime = start(QStringLiteral(
        "mainForm:GetChildChecked('Icon', true):SetBackgroundTexture(nil)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Icon");
    QVERIFY(inSandbox != nullptr);
    const auto hook = runtime->textureHook();
    const std::optional<const model::UITexture*> cleared = hook(*inSandbox);
    QVERIFY2(cleared.has_value(), "the run's decision has to reach the renderer at all");
    QCOMPARE(*cleared, nullptr); // present-but-null: cleared, not "never touched"
    QVERIFY(!hook(*m_form).has_value()); // and nobody touched the form

    const render::Layout laid = render::layoutWidget(*runtime->sandboxForm(), 1024, 768,
                                                     {.run = {.backgroundTexture = hook}});
    QVERIFY(std::ranges::any_of(laid.draws.fills(), [](const render::ColoredRect& fill) {
        return fill.textureOverride.has_value() && *fill.textureOverride == nullptr;
    }));
}

// The client's own icons -- a spell's, a buff's, an item's -- are game
// resources, and the fixture names each by href. With a resolver that knows
// the href, the TextureId carries the picture all the way to the renderer; the
// same id without one is the old white slot, and says so.
void TestEmuWidget::theGamesOwnIconsReachTheRenderer() {
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    auto icon = std::make_unique<model::WidgetPanel>();
    icon->Name = "Icon";
    icon->BackLayer.target = layer.get();
    auto* const raw = icon.get();
    m_form->Children.push_back(model::Ref<model::Widget>{.target = raw, .href = {}});
    m_keep.push_back(std::move(icon));
    m_keep.push_back(std::move(layer));

    // Stands in for the game's resources: three hrefs the default fixture
    // names, each with a picture of its own size so the script can tell which
    // one it got.
    model::UITexture cleave;
    cleave.type = "DXT5";
    cleave.binaryFile = "Cleave.bin";
    cleave.realWidth = 32;
    cleave.realHeight = 32;
    model::UITexture buff;
    buff.realWidth = 24;
    buff.realHeight = 24;
    model::UITexture potion;
    potion.realWidth = 40;
    potion.realHeight = 40;
    std::vector<std::string> asked;
    emu::RunOptions options;
    options.gameTexture = [&](std::string_view href) -> const model::UITexture* {
        asked.emplace_back(href);
        if (href == "/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb")
            return &cleave;
        if (href == "/Interface/Icons/Spells/Warrior/WarriorDefender.(UITexture).xdb")
            return &buff;
        if (href == "/Interface/Icons/Misc/Potions/BigBottleRed.(UITexture).xdb")
            return &potion;
        return nullptr;
    };
    const auto runtime = testsupport::startAddon(
        *m_addon, options,
        QStringLiteral(
            "local cleave\n"
            "for _, id in pairs(avatar.GetSpellBook()) do\n"
            "  if userMods.FromWString(spellLib.GetDescription(id).name) == 'Рассечение' then\n"
            "    cleave = id\n"
            "  end\n"
            "end\n"
            "local spellIcon = spellLib.GetIcon(cleave)\n"
            "local file = common.GetTextureInfo(spellIcon)\n"
            "assert(file.realWidth == 32 and file.realHeight == 32 and file.type == 2)\n"
            "assert(file.xdbFile == '(serialized)' and file.binaryFile == 'Cleave.bin')\n"
            "assert(common.GetTextureSize(spellIcon).sizeX == 32, 'the spell icon')\n"
            "assert(tostring(spellIcon) == 'TextureId(SpellCleaveIcon)', 'named as before')\n"
            // A buff's texture is a TextureId, as the docs say -- not its sysName.
            "local stance\n"
            "for _, id in pairs(object.GetBuffs(avatar.GetId(), true)) do\n"
            "  local info = object.GetBuffInfo(id)\n"
            "  if info.sysName == 'WarriorBattleStance' then stance = info end\n"
            "end\n"
            "assert(stance ~= nil, 'the stance is on the avatar')\n"
            "assert(apitype(stance.texture) == 'TextureId', 'a buff texture is a TextureId')\n"
            "assert(common.GetTextureSize(stance.texture).sizeX == 24, 'the buff icon')\n"
            // An item's icon is there when the fixture names one.
            "local potion\n"
            "for _, id in pairs(avatar.GetInventoryItemIds()) do\n"
            "  if itemLib.GetItemInfo(id).sysName == 'HealPotionBig' then potion = id end\n"
            "end\n"
            "assert(common.GetTextureSize(itemLib.GetItemInfo(potion).icon).sizeX == 40,\n"
            "       'the item icon')\n"
            "mainForm:GetChildChecked('Icon', true):SetBackgroundTexture(spellIcon)\n"),
        m_lastError);
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(std::ranges::contains(
        asked, std::string("/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb")));

    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Icon");
    QVERIFY(inSandbox != nullptr);
    const std::optional<const model::UITexture*> painted = runtime->textureHook()(*inSandbox);
    QVERIFY2(painted.has_value(), "the run's decision has to reach the renderer at all");
    QCOMPARE(*painted, &cleave);
    // No stand-in: this id HAD a picture.
    QVERIFY(std::ranges::none_of(runtime->transcript(), [](const emu::LogLine& line) {
        return line.subject == QStringLiteral("SetBackgroundTexture");
    }));

    // The same script with no game resources: the id has no picture, the slot
    // is cleared, and the run says why once.
    const auto bare = start(
        QStringLiteral("local book = avatar.GetSpellBook()\n"
                       "local icon = spellLib.GetIcon(book[0] or book[1])\n"
                       "assert(common.GetTextureSize(icon) == nil, 'no picture without the game')\n"
                       "mainForm:GetChildChecked('Icon', true):SetBackgroundTexture(icon)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const model::Widget* const bareIcon = sandboxWidget(*bare, "Icon");
    QVERIFY(bareIcon != nullptr);
    QCOMPARE(bare->textureHook()(*bareIcon), std::optional<const model::UITexture*>(nullptr));
    QVERIFY(std::ranges::any_of(bare->transcript(), [](const emu::LogLine& line) {
        return line.subject == QStringLiteral("SetBackgroundTexture");
    }));
}

// DNDEnable is not registration and never was: it "позволяет отключать
// drag&drop для виджета БЕЗ ОТМЕНЫ РЕГИСТРАЦИИ в системе", precisely because
// unregistering and registering again is expensive and hands out a new id. A
// disabled widget therefore still answers DND_STATE_READY -- it is registered,
// nobody is dragging it -- and only DNDUnregister takes it out of the system.
void TestEmuWidget::dndRegistrationSurvivesEnableAndDisable() {
    const QStringList log = run(QStringLiteral(
        "LogInfo(tostring(mainForm:DNDGetState() == DND_STATE_NOT_REGISTERED))\n"
        "local id = mainForm:DNDRegisterGeneric(true)\n"
        "LogInfo(tostring(mainForm:DNDGetState() == DND_STATE_READY))\n"
        "mainForm:DNDEnable(false)\n"
        "LogInfo(tostring(mainForm:DNDGetState() == DND_STATE_READY))\n"
        "mainForm:DNDEnable(true)\n"
        "mainForm:DNDUnregister()\n"
        "LogInfo(tostring(mainForm:DNDGetState() == DND_STATE_NOT_REGISTERED))\n"
        // ... and the id is not reused, as DNDRegisterGeneric promises.
        "LogInfo(tostring(mainForm:DNDRegisterGeneric(true) ~= id))\n"));
    QCOMPARE(log, QStringList({QStringLiteral("true"), QStringLiteral("true"),
                               QStringLiteral("true"), QStringLiteral("true"),
                               QStringLiteral("true")}));
}

// The two globals LibDnD builds its ids out of are the game's own numbers, not
// invented ones: the client's GlobalScript.lua declares DND_CONTAINER_STEP as
// 1000 and CategoryDragAndDrop.html lists DND_GENERIC_WIDGET_USER as 256. The
// stride is what makes the arithmetic reversible -- AddonBase.lua takes a DNDId
// apart with math.fmod / math.floor against the same constant -- and a narrower
// one silently decomposes every container from DND_CHAT_TAB up into the wrong
// pair.
void TestEmuWidget::dndIdArithmeticRoundTrips() {
    const QStringList log = run(QStringLiteral(
        "LogInfo(tostring(DND_CONTAINER_STEP))\n"
        "LogInfo(tostring(DND_GENERIC_WIDGET_USER))\n"
        // LibDnD.lua:136 builds one; AddonBase.lua:156-159 takes it apart.
        "local id = mainForm:GetId() * DND_CONTAINER_STEP + DND_GENERIC_WIDGET_USER\n"
        "LogInfo(tostring(math.fmod(id, DND_CONTAINER_STEP) == DND_GENERIC_WIDGET_USER))\n"
        "LogInfo(tostring(math.floor(id / DND_CONTAINER_STEP) == mainForm:GetId()))\n"
        // and the widest documented container survives the same round trip
        "local raid = 7 * DND_CONTAINER_STEP + DND_RAID_PLATE\n"
        "LogInfo(tostring(math.fmod(raid, DND_CONTAINER_STEP) == DND_RAID_PLATE))\n"));
    QCOMPARE(log, QStringList({QStringLiteral("1000"), QStringLiteral("256"),
                               QStringLiteral("true"), QStringLiteral("true"),
                               QStringLiteral("true")}));
}

// GetId is "номер созданного виджета", a NUMBER -- distinct from GetInstanceId,
// which is an opaque table key. Addons do arithmetic on it: LibDnD (vendored
// into three of the four corpus addons) builds its drag ids as
// `wt:GetId() * DND_CONTAINER_STEP + DND_GENERIC_WIDGET_USER`, which without
// this is an "arithmetic on a nil value" that kills the addon's whole
// initialisation.
void TestEmuWidget::everyWidgetHasItsOwnNumericId() {
    const QStringList log = run(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel')\n"
        "local button = mainForm:GetChildChecked('Button', true)\n"
        "assert(type(mainForm:GetId()) == 'number', 'an id must be a number')\n"
        "assert(mainForm:GetId() ~= panel:GetId(), 'two widgets share an id')\n"
        "assert(panel:GetId() ~= button:GetId(), 'two widgets share an id')\n"
        "assert(mainForm:GetId() == mainForm:GetId(), 'an id changed between calls')\n"
        // The arithmetic LibDnD does, with the constants the engine provides.
        "local dndId = button:GetId() * DND_CONTAINER_STEP + DND_GENERIC_WIDGET_USER\n"
        "LogInfo(tostring(dndId ~= nil and dndId > button:GetId()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("true")}));
}

// An addon that reaches into the client's stock interface -- ModernUI asks
// "Plates" for the nameplate frames it replaces -- gets a form that behaves like
// a widget and holds the children the client's own form holds (emu/
// stock_interface.h). The alternative, nil, sends the addon down its "not
// there" branch or, with the debug-build core scripts the emulator runs, into
// an assert inside GetChildChecked.
//
// This case used to assert the opposite of half of it: no children, and
// GetChildUnchecked answering nil for Avatar. Both were true of the emulator
// and false of the client, and an addon that feature-detects a stock widget
// believed the emulator. The map is what changed, and this is what it bought.
void TestEmuWidget::anotherAddonsFormIsAStandIn() {
    const auto runtime = start(QStringLiteral(
        "local plates = common.GetAddonMainForm('Plates')\n"
        "assert(plates ~= nil, 'no stand-in form')\n"
        "LogInfo(plates:GetName())\n"
        // The client's Plates holds six named frames, and it holds them before
        // anybody asks -- which is what GetNamedChildren is for.
        "LogInfo(tostring(#plates:GetNamedChildren()))\n"
        "LogInfo(tostring(plates:GetChildUnchecked('Avatar', false) ~= nil))\n"
        // ...and it does NOT hold a name the client has no widget for.
        "LogInfo(tostring(plates:GetChildUnchecked('AvatarX', false) == nil))\n"
        // Depth: Party's five member plates are two levels down, and a
        // recursive lookup has to reach them.
        "LogInfo(plates:GetChildChecked('Party'):GetChildChecked('Member01'):GetName())\n"
        "LogInfo(tostring(plates:GetChildUnchecked('Member05', true) ~= nil))\n"
        // Asked twice, the same form: addons keep it and compare it.
        "LogInfo(tostring(plates:IsEqual(common.GetAddonMainForm('Plates'))))\n"
        // And it is not this addon's own form.
        "LogInfo(tostring(plates:IsEqual(mainForm)))\n"
        // The card's other two answers, which used to be unreachable: nil for
        // an addon the client does not have at all...
        "LogInfo(tostring(common.GetAddonMainForm('Plaets') == nil))\n"
        // ...and false for one that is unloaded.
        "common.StateUnloadManagedAddon('Plates')\n"
        "LogInfo(tostring(common.GetAddonMainForm('Plates')))\n"
        "common.StateLoadManagedAddon('Plates')\n"
        "LogInfo(tostring(common.GetAddonMainForm('Plates') ~= false))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("Plates"), QStringLiteral("6"), QStringLiteral("true"),
                          QStringLiteral("true"), QStringLiteral("Member01"),
                          QStringLiteral("true"), QStringLiteral("true"),
                          QStringLiteral("false"), QStringLiteral("true"),
                          QStringLiteral("false"), QStringLiteral("true")}));
    // Said once, and as a fact about the client rather than as a warning about
    // the emulator: the map knew this one.
    const auto lines = runtime->transcript();
    QCOMPARE(std::ranges::count_if(lines,
                                   [](const emu::LogLine& line) {
                                       return line.kind == emu::LogLine::Kind::StockInterface
                                              && line.subject == QStringLiteral("Plates");
                                   }),
             1);
    QCOMPARE(std::ranges::count_if(lines, [](const emu::LogLine& line) {
                 return line.kind == emu::LogLine::Kind::StandIn;
             }),
             0);
}

void TestEmuWidget::buttonVariantsSwitch() {
    const QTemporaryDir files;
    QVERIFY(files.isValid());
    auto* const button = keep(std::make_unique<model::WidgetButton>());
    button->Name = "Multi";
    button->directory = io::toPath(files.path());
    button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "first_click"});
    button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "second_click"});
    button->Variants.front().StateNormal.FormatFileRef.href = "one.txt";
    button->Variants.back().StateNormal.FormatFileRef.href = "two.txt";
    QVERIFY(io::writeTextFile(button->directory / "one.txt", QStringLiteral("<body>One</body>"),
                              io::TextEncoding::Utf16LE));
    QVERIFY(io::writeTextFile(button->directory / "two.txt", QStringLiteral("<body>Two</body>"),
                              io::TextEncoding::Utf16LE));
    m_form->Children.push_back(model::Ref<model::Widget>{.target = button, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local button = mainForm:GetChildChecked('Multi')\n"
        "assert(button:GetVariantCount() == 2, button:GetVariantCount())\n"
        "assert(button:GetVariant() == 0, 'variant 0 is the default')\n"
        "local function caption() return userMods.FromWString(button:GetValuedText():ToWString()) "
        "end\n"
        "assert(caption() == 'One')\n"
        "button:SetVariant(1)\n"
        "assert(caption() == 'Two')\n"
        "assert(button:GetVariant() == 1, 'SetVariant did not stick')\n"
        "assert(pcall(function() button:SetVariant(7) end) == false, 'out of range accepted')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // What the run reports is what the canvas and the reaction dispatch use.
    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Multi");
    QVERIFY(inSandbox != nullptr);
    QCOMPARE(runtime->variantHook()(*inSandbox), 1);
    QCOMPARE(emu::reactionFor(*inSandbox, emu::ReactionTrigger::Click, 1),
             std::string_view("second_click"));
}

void TestEmuWidget::containerLinesStackUp() {
    auto* const chat = keep(std::make_unique<model::WidgetTextContainer>());
    chat->Name = "Chat";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = chat, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local chat = mainForm:GetChildChecked('Chat')\n"
        "chat:PushBackText(userMods.ToWString('first'))\n"
        "chat:PushBackText(userMods.ToWString('second'))\n"
        "chat:PushBackText(userMods.ToWString('third'))\n"
        "assert(chat:GetElementCount() == 3, chat:GetElementCount())\n"
        "chat:PopFront()\n" // the chat idiom: drop the oldest line
        "assert(chat:GetElementCount() == 2, chat:GetElementCount())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // The container's content is its lines, whatever placeholder is asked for.
    const model::Widget* const inSandbox = sandboxWidget(*runtime, "Chat");
    QVERIFY(inSandbox != nullptr);
    QCOMPARE(runtime->textHook()(*inSandbox, QStringLiteral("text")),
             QStringLiteral("second\nthird"));
}

// Effect parameters come straight from a script, so they can be anything Lua
// can hold: a negative duration, an infinity, a NaN. Converting those to an
// integer is undefined behaviour, and a run must survive them regardless.
void TestEmuWidget::fadeEffectsSurviveNonsenseFromScript() {
    const auto runtime = start(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel')\n"
        "panel:PlayFadeEffect(0, 1, -500)\n"                       // negative
        "panel:PlayFadeEffect(0, 1, 1/0)\n"                        // +inf
        "panel:PlayFadeEffect(0, 1, 0/0)\n"                        // NaN
        "panel:PlayFadeEffectSequence{ { 0, 1, 1/0 }, { 1, 0, -1 } }\n"
        "panel:PlayFadeEffectSequence{}\n"                         // empty
        "LogInfo(tostring(panel:GetActiveEffectRemainingMs() >= 0))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QStringList log;
    for (const emu::LogLine& line : runtime->transcript())
        log << line.text;
    QCOMPARE(log, QStringList({QStringLiteral("true")}));

    // And stepping past any of it terminates and leaves a sane opacity.
    for (int frame = 0; frame < 10; ++frame)
        runtime->step(33);
    const model::Widget* const panel = sandboxWidget(*runtime, "Panel");
    QVERIFY(panel != nullptr);
    const float fade = panel->fade.value_or(1.0F);
    QVERIFY(fade >= 0.0F && fade <= 1.0F);
}

// EditLineSafe:GetString -- "в виде обычной строки (не WString)". SetText takes
// a WString, so the round trip is also the proof that the two types stay apart.
void TestEmuWidget::anEditLineHandsBackItsTextAsAPlainString() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local field = mainForm:GetChildChecked('Field', true)\n"
        "field:SetText(userMods.ToWString('Тестировщик'))\n"
        "local plain = field:GetString()\n"
        "LogInfo(type(plain))\n"
        "LogInfo(plain)\n"
        // GetText still answers the WString it was given.
        "LogInfo(userMods.FromWString(field:GetText()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("string"),
                               QString::fromUtf8("Тестировщик"),
                               QString::fromUtf8("Тестировщик")}));
}

void TestEmuWidget::editLinePlainTextUsesTheVmEncoding() {
    addTextWidgets();
    for (const auto encoding : {io::LuaEncoding::Cp1251, io::LuaEncoding::Utf8}) {
        emu::RunOptions options;
        options.luaMode.requested = encoding;
        auto runtime = testsupport::startAddon(*m_addon, options, {}, m_lastError);
        QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
        runtime->vm().declareGlobal(
            "VALUE", [](lua_State* state) { emu::pushWString(state, QStringLiteral("Ри✓")); });
        const QByteArray script =
            "local field = mainForm:GetChildChecked('Field', true)\n"
            "field:SetText(VALUE)\n"
            "assert(field:GetText() == VALUE)\n"
            "local plain = field:GetString()\n"
            "assert(type(plain) == 'string' and plain == userMods.FromWString(VALUE))\n"
            "LogInfo(plain)\n"
            "LogInfo(#plain)\n"
            "local secret = mainForm:GetChildChecked('Secret', true)\n"
            "secret:SetText(VALUE)\n"
            "assert(secret:GetString() == '***')\n";
        const auto ran = runtime->vm().run(std::span<const char>(script), "edit");
        QVERIFY2(ran.has_value(), qPrintable(ran ? QString() : ran.error().message));
        const QStringList expected = encoding == io::LuaEncoding::Cp1251
                                         ? QStringList{QStringLiteral("Ри?"), QStringLiteral("3")}
                                         : QStringList{QStringLiteral("Ри✓"), QStringLiteral("7")};
        QCOMPARE(logOf(*runtime), expected);
    }
}

// "Если строка ввода содержит пароль, то возвращается визуальный текст
// (звездочки)" -- an addon that echoes what it read must not echo the password.
void TestEmuWidget::aPasswordFieldHandsBackAsterisks() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local secret = mainForm:GetChildChecked('Secret', true)\n"
        "secret:SetText(userMods.ToWString('hunter2'))\n"
        "LogInfo(secret:GetString())\n"
        // The stored text itself is untouched: only the reading is masked.
        "LogInfo(userMods.FromWString(secret:GetText()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("*******"), QStringLiteral("hunter2")}));
}

// TextViewSafe:GetWString -- the finished line, not one substitution out of it.
void TestEmuWidget::aTextViewReadsBackWhatIsDrawn() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local label = mainForm:GetChildChecked('Label', true)\n"
        "label:SetFormat('<h1><r name=\"who\"/> ready</h1>')\n"
        "label:SetVal('who', 'Тестировщик')\n"
        "LogInfo(userMods.FromWString(label:GetWString()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QString::fromUtf8("Тестировщик ready")}));
}

void TestEmuWidget::valuedTextKeepsInheritedDefaultsAndIndependentTags() {
    const QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto dir = io::toPath(files.path());
    QVERIFY(io::writeTextFile(dir / "template.txt",
                              QStringLiteral("<body><r name=\"who\"/>:<r name=\"where\"/></body>"),
                              io::TextEncoding::Utf16LE));
    QVERIFY(io::writeTextFile(dir / "who.txt", QStringLiteral("World"), io::TextEncoding::Utf16LE));
    auto* const prototype = keep(std::make_unique<model::WidgetTextView>());
    prototype->directory = dir;
    prototype->FormatFileRef.href = "template.txt";
    prototype->TextValues.push_back(
        {.Tag = "who",
         .TagValueFileRef = {.directory = dir, .file = "who.txt", .href = "who.txt"}});
    auto* const label = keep(std::make_unique<model::WidgetTextView>());
    label->Header.Prototype.target = prototype;
    label->Name = "Label";
    m_form->Children.push_back({.target = label, .href = {}});
    auto* const button = keep(std::make_unique<model::WidgetButton>());
    button->directory = dir;
    button->Name = "Button";
    button->TextTag = "who";
    button->Variants.emplace_back().StateNormal.FormatFileRef.href = "template.txt";
    m_form->Children.push_back({.target = button, .href = {}});
    const auto runtime = start(QStringLiteral(R"(
        local label, button = mainForm:GetChildChecked('Label'), mainForm:GetChildChecked('Button')
        local function check(w, expected)
          assert(userMods.FromWString(w:GetWString()) == expected)
          assert(userMods.FromWString(w:GetValuedText():ToWString()) == expected)
        end
        check(label, 'World:')
        local saved = label:GetValuedText()
        label:SetVal('who', 'New')
        check(label, 'New:')
        assert(userMods.FromWString(saved:ToWString()) == 'World:')
        button:SetVal('who', 'One')
        check(button, 'One:')
        button:SetVal('where', 'Two')
        check(button, 'One:Two')
        assert(not pcall(label.GetValuedText, mainForm) and not pcall(label.GetWString, mainForm))
    )"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime != nullptr);
}

// ValuedText is the same pair of things -- a format and the values put into it
// -- with no widget under it, and it MUST resolve identically: two paths to one
// answer is the whole reason it shares the renderer's resolver.
void TestEmuWidget::valuedTextResolvesLikeATextView() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local label = mainForm:GetChildChecked('Label', true)\n"
        "label:SetFormat('<h1><r name=\"who\"/> ready</h1>')\n"
        "label:SetVal('who', 'Тестировщик')\n"
        "local vt = common.CreateValuedText()\n"
        "vt:SetFormat('<h1><r name=\"who\"/> ready</h1>')\n"
        "vt:SetVal('who', 'Тестировщик')\n"
        "LogInfo(tostring(apitype(vt)))\n"
        "LogInfo(tostring(userMods.FromWString(label:GetWString()) ==\n"
        "                 userMods.FromWString(vt:ToWString())))\n"
        // The argument form fills it in one go -- and used to raise, because the
        // fill read the ValuedText off the stack slot the table was sitting in.
        "local made = common.CreateValuedText({ who = userMods.ToWString('Из таблицы') })\n"
        "made:SetFormat('<h1><r name=\"who\"/></h1>')\n"
        "LogInfo(userMods.FromWString(made:ToWString()))\n"
        // A copy is independent, and plain text comes out verbatim rather than
        // empty: an unrooted document resolves to nothing at all.
        "local copy = made:CreateCopy()\n"
        "copy:SetVal('who', 'Копия')\n"
        "LogInfo(userMods.FromWString(made:ToWString()) .. '/' ..\n"
        "        userMods.FromWString(copy:ToWString()))\n"
        "local plain = common.CreateValuedText()\n"
        "plain:SetPlainText('как <есть> & точка')\n"
        "LogInfo(userMods.FromWString(plain:ToWString()))\n"
        "plain:ClearValues()\n"
        "LogInfo(tostring(common.IsValuedText(plain)) .. '/' ..\n"
        "        tostring(common.IsValuedText('нет')))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("ValuedText"), QStringLiteral("true"),
                               QString::fromUtf8("Из таблицы"),
                               QString::fromUtf8("Из таблицы/Копия"),
                               QString::fromUtf8("как <есть> & точка"),
                               QStringLiteral("true/false")}));
}

void TestEmuWidget::nestedTextValuesSupplyFormatClassesAndContent() {
    addTextWidgets();
    const auto runtime = start(QStringLiteral(
        "local w = userMods.ToWString\n"
        "local label = mainForm:GetChildChecked(\"Label\")\n"
        "local button = mainForm:GetChildChecked(\"Panel\"):GetChildChecked(\"Button\")\n"
        "local values = {\n"
        "    format = '<html><rs name=\"color\"><r name=\"name\"/>:<r "
        "name=\"level\"/></rs></html>',\n"
        "    name = {format='<html><r name=\"first\"/></html>', first=w(\"Alice\")},\n"
        "    color = \"Gold\",\n"
        "    level = 42\n"
        "}\n"
        "local text = common.CreateValuedText(values)\n"
        "assert(text:ToWString() == w(\"Alice:42\") and common.IsValidText(text))\n"
        "assert(not common.IsValidText(w(\"\")) and not common.IsValidText(\"raw\"))\n"
        "local object = common.CreateValuedObject(text, {index=42})\n"
        "assert(common.IsValidText(object) and object:GetText() == w(\"Alice:42\"))\n"
        "assert(object:GetId().index == 42)\n"
        "for _, widget in ipairs({label, button}) do\n"
        "    widget:SetTextValues(values)\n"
        "    assert(userMods.FromValuedText(widget:GetValuedText()) == "
        "userMods.FromValuedText(text))\n"
        "    assert(widget:GetValuedText():ToWString() == text:ToWString())\n"
        "    widget:SetVal(\"name\", object)\n"
        "    assert(not userMods.FromValuedText(widget:GetValuedText()):find('<r "
        "name=\"name\"><html>',1,true))\n"
        "    assert(widget:GetValuedText():ToWString() == w(\"Alice:42:42\"))\n"
        "end\n"
        "local markup = userMods.FromValuedText(text)\n"
        "assert(markup:find('class=\"Gold\"', 1, true))\n"
        "assert(markup:find('<r name=\"name\"><html>', 1, true))\n"
        "assert(userMods.FromValuedText(text, false):find(\"\\n\"))\n"
        "local cyclic = {format='<html><r name=\"x\"/></html>'}\n"
        "cyclic.x = cyclic\n"
        "assert(common.CreateValuedText(cyclic):IsEmpty())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// Three answers that used to be flat constants, each on the ground that
// ValuedObject "is not modelled" -- a reason that expired when the type landed.
//
// Both sides are asked of every one of them: a predicate that answers false to
// everything passes any test that only asks the false side, which is exactly
// how these three survived. The apitype string is the one the docs name in the
// replacement they recommend for IsValuedObject, and the two must agree.
void TestEmuWidget::aValuedObjectAnswersThatItIsOne() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local made = common.CreateValuedObject(common.CreateValuedText())\n"
        "LogInfo(tostring(apitype(made)))\n"
        "LogInfo(tostring(common.IsValuedObject(made)) .. '/' ..\n"
        "        tostring(common.IsValuedObject('нет')) .. '/' ..\n"
        "        tostring(common.IsValuedObject(common.CreateValuedText())))\n"
        // HasObjects reads the FORMAT: the resolved line has no tags left in it
        // at all, so it could never answer. `<option>` opens another tag and
        // must not count -- the check is on the tag name, not on two letters.
        "local withObject = common.CreateValuedText()\n"
        "withObject:SetFormat('<html>вот <o id=\"1\"/> он</html>')\n"
        "local without = common.CreateValuedText()\n"
        "without:SetFormat('<html><option>нет</option></html>')\n"
        "LogInfo(tostring(withObject:HasObjects()) .. '/' ..\n"
        "        tostring(without:HasObjects()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QStringLiteral("ValuedObjectLua"),
                               QStringLiteral("true/false/false"),
                               QStringLiteral("true/false")}));
}

// SetTagAttributes edits the markup's own tags -- a string transformation and
// nothing more.
//
// The observable one is `name` on an <r>: it decides WHICH substitution the tag
// pulls in, so rewriting it changes the resolved line. Rewriting `fontsize` or
// `class` would be just as real and completely invisible here, because the
// resolver strips markup down to text -- so the case is built on the attribute
// whose effect survives that.
void TestEmuWidget::tagAttributesAreRewrittenInTheMarkupItself() {
    const QStringList log =
        run(QStringLiteral("local vt = common.CreateValuedText()\n"
                           "vt:SetFormat('<html><r name=\"who\"/>|<r name=\"who\"/></html>')\n"
                           "vt:SetVal('who', 'КТО')\n"
                           "vt:SetVal('what', 'ЧТО')\n"
                           "LogInfo(userMods.FromWString(vt:ToWString()))\n"
                           // By tag name: BOTH <r> are touched, and the line changes because the
                           // attribute they were found by is the attribute that was rewritten.
                           "vt:SetTagAttributes(false, userMods.ToWString('r'), { "
                           "[userMods.ToWString('name')] = 'what' })\n"
                           "LogInfo(userMods.FromWString(vt:ToWString()))\n"
                           // "Если tagName является пустой строкой, то будут затронуты все теги."
                           "vt:SetTagAttributes(false, userMods.ToWString(''), { "
                           "[userMods.ToWString('name')] = 'who' })\n"
                           "LogInfo(userMods.FromWString(vt:ToWString()))\n"
                           // `false` takes the attribute away, and a tag with no name substitutes
                           // nothing at all.
                           "vt:SetTagAttributes(false, userMods.ToWString('r'), { "
                           "[userMods.ToWString('name')] = false })\n"
                           "LogInfo('[' .. userMods.FromWString(vt:ToWString()) .. ']')\n"
                           // By SUBSTITUTION name: only the <r> whose own `name` matches.
                           "local sub = common.CreateValuedText()\n"
                           "sub:SetFormat('<html><r name=\"who\"/>|<r name=\"other\"/></html>')\n"
                           "sub:SetVal('who', 'КТО')\n"
                           "sub:SetVal('other', 'ДРУГОЙ')\n"
                           "sub:SetVal('what', 'ЧТО')\n"
                           "sub:SetTagAttributes(true, userMods.ToWString('who'), { "
                           "[userMods.ToWString('name')] = 'what' })\n"
                           "LogInfo(userMods.FromWString(sub:ToWString()))\n"
                           // "Тег не проверяется на существование... функция не возымеет эффекта
                           // (без вывода ошибок)."
                           "local before = userMods.FromWString(sub:ToWString())\n"
                           "sub:SetTagAttributes(false, userMods.ToWString('nosuchtag'), { "
                           "[userMods.ToWString('class')] = 'x' })\n"
                           "sub:SetTagAttributes(true, userMods.ToWString('nosuchname'), { "
                           "[userMods.ToWString('class')] = 'x' })\n"
                           "LogInfo(tostring(userMods.FromWString(sub:ToWString()) == before))\n"
                           // A pair that is neither a string nor `false` is an error, and the text
                           // is left alone: the table is read whole before anything is written.
                           "local ok = pcall(function() sub:SetTagAttributes(false, "
                           "userMods.ToWString(''), { [userMods.ToWString('x')] = 5 }) end)\n"
                           "local ok2 = pcall(function() sub:SetTagAttributes(false, "
                           "userMods.ToWString(''), { [userMods.ToWString('x')] = true }) end)\n"
                           "LogInfo(tostring(ok) .. '/' .. tostring(ok2) .. '/' ..\n"
                           "        tostring(userMods.FromWString(sub:ToWString()) == before))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QString::fromUtf8("КТО|КТО"), QString::fromUtf8("ЧТО|ЧТО"),
                               QString::fromUtf8("КТО|КТО"), QStringLiteral("[|]"),
                               QString::fromUtf8("ЧТО|ДРУГОЙ"), QStringLiteral("true"),
                               QStringLiteral("false/false/true")}));
}

// And the canvas draws it: the format hook has to reach the renderer, or the
// method would be answering about something nobody can see.
void TestEmuWidget::setFormatReplacesTheWidgetsFormatFile() {
    addTextWidgets();
    const auto runtime = start(QStringLiteral(
        "mainForm:GetChildChecked('Label', true):SetFormat('<h1>с холста</h1>')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* label =
        dynamic_cast<const model::WidgetTextView*>(sandboxWidget(*runtime, "Label"));
    QVERIFY(label != nullptr);

    render::TextContext context;
    context.runtimeValue = runtime->textHook();
    context.runtimeFormat = runtime->formatHook();
    QCOMPARE(render::resolveText(*label, context).text, QString::fromUtf8("с холста"));

    // Without the hook the widget is back to its own (empty) format file: the
    // override lives beside the run, not in the graph.
    QCOMPARE(render::resolveText(*label, render::TextContext{}).text, QString());
}

// Zero until something turns it. The angle is real state (see transforms.h)
// and the canvas draws it, so GetRotation is a plain answer: it used to add a
// stand-in line saying the canvas draws every widget unturned, and that line
// is gone with the cut it described.
void TestEmuWidget::anUnturnedWidgetReadsZero() {
    const auto runtime = start(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel', true)\n"
        "LogInfo(tostring(panel:GetRotation()))\n"
        "LogInfo(tostring(mainForm:GetRotation()))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("0"), QStringLiteral("0")}));

    int standIns = 0;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::StandIn &&
            line.subject == QStringLiteral("GetRotation"))
            ++standIns;
    QCOMPARE(standIns, 0);
}

// SetOnShowNotification is a REFCOUNT, not a flag: "счётчик запросов у виджета
// увеличивается на 1 ... уменьшается на 1". Two parts of one addon can both ask
// about the same widget, and the first to stop must not silence the second.
// The event also fires only on a real change -- Show(true) on something already
// shown changed nothing, and the client says nothing about it.
void TestEmuWidget::showNotificationsAreRefcountedAndOnlyOnRealChanges() {
    const QStringList log = run(QStringLiteral(
        "Global('shown', 0)\n"
        "common.RegisterEventHandler(function() shown = shown + 1 end,"
        " 'EVENT_WIDGET_SHOW_CHANGED')\n"
        "local panel = mainForm:GetChildChecked('Panel')\n"
        // Nobody asked yet: hiding it is silent.
        "panel:Show(false)\n"
        "assert(shown == 0, 'unasked-for notification')\n"
        "panel:SetOnShowNotification(true)\n"
        "panel:Show(true)\n"
        "assert(shown == 1, 'no notification after asking: ' .. tostring(shown))\n"
        // Showing what is already shown is not a change.
        "panel:Show(true)\n"
        "assert(shown == 1, 'notified without a change: ' .. tostring(shown))\n"
        // A second asker, then one of them leaves: still counted.
        "panel:SetOnShowNotification(true)\n"
        "panel:SetOnShowNotification(false)\n"
        "panel:Show(false)\n"
        "assert(shown == 2, 'the second asker was silenced: ' .. tostring(shown))\n"
        // Both gone: silent again.
        "panel:SetOnShowNotification(false)\n"
        "panel:Show(true)\n"
        "assert(shown == 2, 'notified after everyone unregistered: ' .. tostring(shown))\n"));
    QVERIFY2(log.isEmpty(), qPrintable(log.join(QLatin1Char('\n'))));
}

// The eleven WidgetSafe methods that used to stand on the wall.
//
// Four of them write into the layer the canvas already reads, so they are
// checked on the SANDBOX graph the run holds rather than through a getter the
// API does not have; the rest answer questions about that graph and are checked
// from Lua.
void TestEmuWidget::theWidgetMethodsThatAskAboutTheGraphAndPaintIt() {
    // A panel with a background layer, because "сам фоновый слой должен быть в
    // наличии" is the precondition of all four appearance calls.
    auto* layer = keep(std::make_unique<model::WidgetLayerSimpleTexture>());
    auto* painted = keep(std::make_unique<model::WidgetPanel>());
    painted->Name = "Painted";
    painted->BackLayer = model::Ref<model::WidgetLayer>{.target = layer, .href = {}};
    // And one with none, to see the same calls refused.
    auto* bare = keep(std::make_unique<model::WidgetPanel>());
    bare->Name = "Bare";
    m_form->Children.push_back(model::Ref<model::Widget>{.target = painted, .href = {}});
    m_form->Children.push_back(model::Ref<model::Widget>{.target = bare, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local panel = mainForm:GetChildChecked('Panel', true)\n"
        "local button = panel:GetChildChecked('Button', true)\n"
        // Every widget in a run belongs to the one addon it loaded, and the two
        // families of constants have to agree about which type that is.
        "assert(mainForm:GetAddonType() == ENUM_ADDON_TYPE_USER, 'the addon type')\n"
        "assert(ENUM_ADDON_TYPE_USER == ADDON_TYPE_USER, 'two spellings, one number')\n"
        // "[ID][Тип]: (Имя_аддона)->Полный_путь, Resource: Путь", and an
        // unnamed link in the chain is spelled out rather than skipped.
        "LogInfo(button:GetDebugInfo())\n"
        "LogInfo(mainForm:GetChildChecked('Hidden', true):GetDebugInfo())\n"
        // Nothing here names a picture, so nothing is waiting to load.
        "assert(mainForm:IsContentLoaded() == true, 'a graph with no textures')\n"
        // "Родительский виджет не попадает в список... дети детей обходятся
        // только если clipContent == false."
        "local rects = mainForm:GetActiveChildrenRects()\n"
        "local n = 0\n"
        "for _ in pairs(rects) do n = n + 1 end\n"
        "assert(rects[1] ~= nil, 'the list is indexed from 1')\n"
        "assert(rects[1].x1 ~= nil and rects[1].x ~= nil, 'a Rect, as GetRealRect gives one')\n"
        "LogInfo('rects:' .. tostring(n))\n"
        "panel:SetClipContent(false)\n"
        "local deeper = 0\n"
        "for _ in pairs(mainForm:GetActiveChildrenRects()) do deeper = deeper + 1 end\n"
        "LogInfo('deeper:' .. tostring(deeper))\n"
        // Everything in a run is a user widget, so excluding that type excludes
        // the lot -- said out loud rather than quietly ignored.
        "local none = 0\n"
        "for _ in pairs(mainForm:GetActiveChildrenRects(ADDON_TYPE_USER)) do none = none + 1 end\n"
        "LogInfo('excluded:' .. tostring(none))\n"
        // Rotate writes the same number GetRotation reads and the rotation
        // effect animates.
        "button:Rotate(1.5)\n"
        "assert(math.abs(button:GetRotation() - 1.5) < 0.001, 'the angle did not take')\n"
        // The pack is the individual sequence calls, keyed by effect type.
        "button:PlayEffectSequencePack{\n"
        "  [ ET_FADE ] = { { 0.25, 1, 800 } },\n"
        "  [ ET_TEXTURE_ROTATION ] = { { 0, 3, 200 } },\n"
        "}\n"
        "assert(button:HasActiveEffects() == true, 'the pack started nothing')\n"
        "assert(button:GetActiveEffectRemainingMs(ET_FADE) == 800)\n"
        "assert(button:GetActiveEffectRemainingMs() == 0)\n"
        // The appearance calls. A widget with no background layer refuses them
        // rather than growing one.
        "local painted = mainForm:GetChildChecked('Painted', true)\n"
        "painted:SetBackgroundBlendEffect(BLEND_EFFECT_ADD)\n"
        "painted:SetBackgroundClearMaskEffect({ r = 1, g = 0, b = 0, a = 1 },\n"
        "                                     { r = 0, g = 0, b = 1, a = 0.5 })\n"
        "mainForm:GetChildChecked('Bare', true):SetBackgroundBlendEffect(BLEND_EFFECT_MUL)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const QStringList log = logOf(*runtime);
    QCOMPARE(log.size(), 5);
    // "(Имя_аддона)" -- the same name the widget's GetAddonName gives.
    QCOMPARE(log.at(0), QStringLiteral("[3][RD]: (UserAddon/TestAddon)->MainForm.Panel.Button, "
                                       "Resource: [Runtime]"));
    QCOMPARE(log.at(1), QStringLiteral("[5][RD]: (UserAddon/TestAddon)->MainForm.[Unnamed].Hidden, "
                                       "Resource: [Runtime]"));
    // Four children of the form, and the Button under the Panel only once the
    // Panel stops clipping.
    QCOMPARE(log.at(2), QStringLiteral("rects:4"));
    QCOMPARE(log.at(3), QStringLiteral("deeper:5"));
    QCOMPARE(log.at(4), QStringLiteral("excluded:0"));

    // The blend went into the layer the canvas reads -- and into the SANDBOX's
    // copy of it, never the document's.
    const model::Widget* const sandboxPainted = sandboxWidget(*runtime, "Painted");
    QVERIFY(sandboxPainted != nullptr);
    const auto* const back =
        dynamic_cast<const model::WidgetLayer*>(sandboxPainted->BackLayer.target);
    QVERIFY(back != nullptr);
    QVERIFY(back->BlendEffect.has_value());
    QCOMPARE(*back->BlendEffect, model::BlendEffectType::BLEND_EFFECT_ADD);
    QVERIFY(!layer->BlendEffect.has_value()); // the document is untouched

    const std::optional<emu::LayerColors::ClearMask> mask =
        runtime->colours().clearMask(*sandboxPainted,
                                               emu::LayerColors::Layer::Background);
    QVERIFY(mask.has_value());
    QCOMPARE(mask->primary, QColor(255, 0, 0, 255));
    QCOMPARE(mask->secondary, QColor(0, 0, 255, 128));
    // The one with no layer was refused, so it kept no mask at all.
    const model::Widget* const sandboxBare = sandboxWidget(*runtime, "Bare");
    QVERIFY(sandboxBare != nullptr);
    QVERIFY(!runtime->colours().clearMask(*sandboxBare,
                                                    emu::LayerColors::Layer::Background)
                 .has_value());
}

// The caret, and the three calls that edit around it.
//
// All of it goes through the SAME text store SetText writes, so a script that
// types and a script that assigns are talking about one text -- which is the
// property worth checking, more than any single call.
// A run models everything typing needs -- the focus, the caret, a field's three
// edits -- and had no way to be told that somebody pressed a key: the canvas
// threw every key away in Play mode, so an EditLine could be filled by a script
// and never by a person. These are the missing half.
void TestEmuWidget::somebodyTypingReachesTheFocusedField() {
    addTextWidgets();
    const auto runtime = start(QStringLiteral(
        "local field = mainForm:GetChildChecked('Field', true)\n"
        "field:SetText(userMods.ToWString(''))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // Nothing focused: a keystroke means nothing, exactly as in the client, and
    // it must not raise on the way to meaning nothing.
    QVERIFY(runtime->focusedWidget() == nullptr);
    runtime->typeText(QStringLiteral("нет"));
    runtime->pressEditKey(emu::InputEntry::EditingKey::Backspace);

    const auto say = [&runtime](const QString& source) {
        const QByteArray utf8 = source.toUtf8();
        return runtime->vm().run(std::span<const char>(utf8), "probe").has_value();
    };
    // Through evaluate(), which is JOURNALLED -- the focus has to travel with
    // the keystrokes or the replay below would be typing at a different field.
    QVERIFY(!runtime
                 ->evaluate(QStringLiteral(
                     "mainForm:GetChildChecked('Field', true):SetFocus(true)"))
                 .has_value());
    QVERIFY(runtime->focusedWidget() != nullptr);

    runtime->typeText(QStringLiteral("абв"));
    runtime->pressEditKey(emu::InputEntry::EditingKey::Backspace);
    runtime->typeText(QStringLiteral("г"));
    runtime->pressEditKey(emu::InputEntry::EditingKey::Home);
    runtime->typeText(QStringLiteral("!"));
    runtime->pressEditKey(emu::InputEntry::EditingKey::End);
    runtime->typeText(QStringLiteral("?"));
    QVERIFY(say(QStringLiteral(
        "LogInfo(userMods.FromWString(mainForm:GetChildChecked('Field', true):GetText()))\n")));
    QCOMPARE(logOf(*runtime).back(), QString::fromUtf8("!абг?"));

    // And it is an INPUT: a run replayed from the journal types the same thing,
    // with nothing set up beforehand -- the focus travelled in the journal too.
    const auto replayed = start(QStringLiteral(
        "mainForm:GetChildChecked('Field', true):SetText(userMods.ToWString(''))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto journal = emu::InputJournal::fromText(runtime->journal().toText());
    QVERIFY(journal.has_value());
    replayed->replay(*journal);
    const QByteArray ask =
        QStringLiteral(
            "LogInfo(userMods.FromWString(mainForm:GetChildChecked('Field', true):GetText()))\n")
            .toUtf8();
    QVERIFY(replayed->vm().run(std::span<const char>(ask), "probe").has_value());
    QCOMPARE(logOf(*replayed).back(), QString::fromUtf8("!абг?"));
}

void TestEmuWidget::theCaretAndWhatItEditsInAnEditLine() {
    addTextWidgets();
    const QStringList log = run(QStringLiteral(
        "local field = mainForm:GetChildChecked('Field', true)\n"
        "field:SetText(userMods.ToWString('абвг'))\n"
        // "количество объектов (оно же последний допустимый индекс для курсора)"
        "assert(field:GetPosObjectCount() == 4, 'four characters')\n"
        "assert(field:GetCursorPos() == 0, 'a fresh field has the caret at the front')\n"
        "field:SetCursorPos(4)\n"
        "assert(field:GetCursorPos() == 4, 'the caret may sit one past the last character')\n"
        // Out of range is refused rather than clamped: it names a place that is
        // not in the field.
        "field:SetCursorPos(9)\n"
        "field:SetCursorPos(-1)\n"
        "assert(field:GetCursorPos() == 4, 'an impossible caret position was taken')\n"
        // Typing goes in at the caret and the caret follows it.
        "field:SetCursorPos(2)\n"
        "field:InsertTextAtCursorPos(userMods.ToWString('XY'))\n"
        "LogInfo(field:GetString() .. '/' .. tostring(field:GetCursorPos()))\n"
        // Backspace takes what is before and pulls the caret back; Delete takes
        // what is after and leaves it.
        "field:BackspaceCharAtCursorPos()\n"
        "LogInfo(field:GetString() .. '/' .. tostring(field:GetCursorPos()))\n"
        "field:DeleteCharAtCursorPos()\n"
        "LogInfo(field:GetString() .. '/' .. tostring(field:GetCursorPos()))\n"
        // At the ends, each is nothing to do.
        "field:SetCursorPos(0)\n"
        "field:BackspaceCharAtCursorPos()\n"
        "field:SetCursorPos(field:GetPosObjectCount())\n"
        "field:DeleteCharAtCursorPos()\n"
        "LogInfo(field:GetString())\n"
        // The caret is a position INTO the text, and shortening the text under
        // it has not moved it -- it has shortened the text.
        "field:SetCursorPos(field:GetPosObjectCount())\n"
        "field:SetText(userMods.ToWString('аб'))\n"
        "LogInfo(tostring(field:GetCursorPos()))\n"
        // "из ресурсной системы" -- the classes the RESOURCE gives it, which is
        // a different question from whatever a script has set since.
        "LogInfo('[' .. userMods.FromWString(field:GetInitialGlobalClass()) .. ']')\n"
        "field:SetSelectionClass('tip_red')\n"
        "LogInfo('[' .. userMods.FromWString(field:GetInitialSelectionClass()) .. ']')\n"
        // SetTextAttributes is SetTagAttributes over the field's own text.
        "field:SetText(userMods.ToWString('<r name=\"who\"/>'))\n"
        "field:SetTextAttributes(false, userMods.ToWString('r'), { [userMods.ToWString('name')] = "
        "'what' })\n"
        "LogInfo(field:GetString())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QCOMPARE(log, QStringList({QString::fromUtf8("абXYвг/4"), QString::fromUtf8("абXвг/3"),
                               QString::fromUtf8("абXг/3"), QString::fromUtf8("абXг"),
                               QStringLiteral("2"), QStringLiteral("[]"), QStringLiteral("[]"),
                               QStringLiteral("<r name=\"what\"/>")}));
}

void TestEmuWidget::textContainerMeasuresContent() {
    auto* lines = keep(std::make_unique<model::WidgetTextContainer>());
    lines->Name = "Lines";
    lines->Placement.X.Size = 240.0F;
    lines->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    lines->Placement.Y.MaxSize = 25.0F;
    lines->elementFixedSize = 18.0F;
    lines->elementsInterval = 2;
    m_form->Children.push_back({.target = lines, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked("Lines")
        local nested = assert(mainForm:GetChildUnchecked("__Content", true))
        local border = assert(lines:GetChildUnchecked("__Border"))
        local content = border:GetChildChecked("__Content")
        assert(nested == content)
        assert(not pcall(border.SetName, border, "renamed"))
        assert(not pcall(content.SetName, content, "renamed"))
        assert(content:GetParent() == border and border:GetParent() == lines)
        assert(lines:GetChildChecked("__Border") == border)
        assert(lines:GetChildUnchecked("__Content", true) == content)
        assert(#lines:GetNamedChildren() == 1)
        assert(content:GetPlacementPlain().sizeY == 0)
        lines:PushBackText(userMods.ToWString("first"))
        lines:ForceReposition()
        assert(content:GetPlacementPlain().sizeY == 18)
        lines:PushFrontText(userMods.ToWString("second"))
        lines:ForceReposition(true)
        assert(content:GetPlacementPlain().sizeY == 38)
        assert(border:GetPlacementPlain().sizeY == 25)
        assert(content:GetPlacementPlain().sizeX == 240)
        lines:RemoveItems()
        assert(content:GetPlacementPlain().sizeY == 0)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime);
    QVERIFY(lines->Children.empty());
}

void TestEmuWidget::textContainerWrapsToWidth() {
    auto* lines = keep(std::make_unique<model::WidgetTextContainer>());
    lines->Name = "Wrapping";
    lines->Placement.X.Size = 600.0F;
    lines->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    m_form->Children.push_back({.target = lines, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked("Wrapping")
        local content = lines:GetChildChecked("__Border"):GetChildChecked("__Content")
        lines:PushBackText(userMods.ToWString("one two three four five six seven eight"))
        lines:ForceReposition()
        local before = content:GetPlacementPlain().sizeY
        assert(before > 0)
        local placement = lines:GetPlacementPlain()
        placement.sizeX = 64
        lines:SetPlacementPlain(placement)
        lines:ForceReposition()
        assert(content:GetPlacementPlain().sizeY > before)
        lines:RemoveItems()
        lines:ForceReposition()
        assert(content:GetPlacementPlain().sizeY == 0)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime);
}

void TestEmuWidget::textContainerKeepsRowFormats() {
    const QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto dir = io::toPath(files.path());
    QVERIFY(io::writeTextFile(
        dir / "format.txt",
        QStringLiteral(
            R"(<html><log fontsize="14" color="0xFFFF0000">[<r name="text"/>]</log></html>)"),
        io::TextEncoding::Utf16LE));
    auto* const lines = keep(std::make_unique<model::WidgetTextContainer>());
    lines->Name = "Mixed";
    lines->Placement.X.Size = 480.0F;
    lines->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    lines->elementsInterval = 5;
    auto* const prototype = keep(std::make_unique<model::WidgetTextContainer>());
    prototype->directory = dir;
    prototype->defaultTag = "text";
    prototype->formatFileRef.href = "format.txt";
    lines->Header.Prototype.target = prototype;
    m_form->Children.push_back({.target = lines, .href = {}});
    auto* const css = keep(std::make_unique<model::WidgetCss>());
    css->Id = "Test";
    model::WidgetCssSelector highlight;
    highlight.Name = "yellow";
    highlight.Items.push_back({.Key = "color", .Value = "0xFFFFFF00"});
    highlight.Items.push_back({.Key = "fontsize", .Value = "31"});
    css->Selectors.push_back(highlight);
    m_addon->styleSheets.push_back({.target = css, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked("Mixed")
        local w = userMods.ToWString
        local inner = common.CreateValuedText{
            format = w('<html fontsize="19"><r name="msg"/></html>'),
            msg = w("A  <B> & C")
        }
        local outer = common.CreateValuedText{
            format = w('<html><span color="0xFF00FF00"><r name="body"/></span></html>'),
            body = inner
        }
        local css = common.CreateValuedText{
            format = w('<html><log><rs class="class"><r name="msg"/></rs></log></html>'),
            class = "yellow", msg = w("Gold")
        }
        lines:PushBackText(w("one"))
        lines:PushBackText(css)
        lines:InsertText(1, outer)
        lines:PushBackText(w("last"))
        local literal = common.CreateValuedText()
        literal:SetPlainText(w("A  B\nC"))
        local wrapped = common.CreateValuedText{
            format = w('<html color="0xFF0000FF"><r name="data"/></html>'),
            data = literal
        }
        lines:PushBackText(wrapped)
        css:SetClassVal("class", "other")
        css:SetVal("msg", w("changed"))
        outer:SetPlainText(w("changed"))
        assert(lines:GetElementCount() == 5)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime);
    const auto* live =
        dynamic_cast<const model::WidgetTextContainer*>(sandboxWidget(*runtime, "Mixed"));
    QVERIFY(live);
    render::TextContext context;
    context.runtimeLines = runtime->linesHook();
    context.styles = runtime->styles().effective();
    const auto block = render::resolveContainerText(*live, context);
    QCOMPARE(block.rows.size(), std::size_t{5});
    QCOMPARE(block.text, QStringLiteral("[one]\nA  <B> & C\nGold\n[last]\nA  B\nC"));
    QCOMPARE(block.rows.at(0).style.pixelSize, 14);
    QCOMPARE(block.rows.at(1).style.pixelSize, 19);
    QCOMPARE(block.rows.at(2).style.pixelSize, 31);
    QCOMPARE(block.rows.at(3).style.pixelSize, 14);
    const auto scale = runtime->layout().geometry().pixelsPerUnit();
    const auto measure = [scale](const render::ResolvedText& text) {
        return render::measureText(text, {480, 400}, scale).fullHeight;
    };
    qreal height = 20.0 * double{scale};
    for (const auto& row : block.rows)
        height += measure(row);
    QCOMPARE(measure(block), height);
    const auto rect = runtime->layout().rectOf(*live);
    QVERIFY(rect);
    QCOMPARE(rect->h, static_cast<float>(height / double{scale}));

    // Inspect the output, including the two unpainted gaps around the CSS row.
    const auto image = render::rasterizeTextImage(block, 480, 300, 1.0F);
    const std::array colours{QColor(Qt::red), QColor(Qt::green), QColor(Qt::yellow),
                             QColor(Qt::red), QColor(Qt::blue)};
    int top = 0;
    for (const auto& [row, colour] : std::views::zip(block.rows, colours)) {
        const int bottom = top + qRound(render::measureText(row, {480, 300}, 1.0F).fullHeight);
        QVERIFY(bottom + 5 <= image.height());
        bool hasInk = false;
        for (int y = top; y < bottom + 5; ++y)
            for (int x = 0; x < image.width(); ++x) {
                const auto pixel = image.pixelColor(x, y);
                if (pixel.alpha() < 128)
                    continue;
                QVERIFY(y < bottom);
                QCOMPARE(pixel.rgb(), colour.rgb());
                hasInk = true;
            }
        QVERIFY(hasInk);
        top = bottom + 5;
    }
}

void TestEmuWidget::textContainerRotatesStyledRows() {
    auto* const lines = keep(std::make_unique<model::WidgetTextContainer>());
    lines->Name = "Log";
    lines->elementsLimit = 3;
    lines->rotateOnLimit = true;
    lines->elementFixedSize = 24.0F;
    lines->elementsInterval = 3;
    m_form->Children.push_back({.target = lines, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked("Log")
        local w = userMods.ToWString
        local function row(label, color)
            return common.CreateValuedText{
                format = w('<html><span color="' .. color .. '"><r name="label"/></span></html>'),
                label = w(label)
            }
        end
        lines:PushBackText(w("evict"))
        lines:PushBackValuedText(row("middle", "0xFF0000FF"))
        lines:PushBackText(w("remove"))
        lines:PushBackText(row("last", "0xFFFF0000"))
        lines:RemoveAt(1)
        lines:PushFrontValuedText(row("evict", "0xFF000000"))
        lines:PopFront()
        lines:PushFrontText(row("first", "0xFF00FF00"))
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime);
    const auto* live =
        dynamic_cast<const model::WidgetTextContainer*>(sandboxWidget(*runtime, "Log"));
    QVERIFY(live);
    render::TextContext context;
    context.runtimeLines = runtime->linesHook();
    const auto block = render::resolveContainerText(*live, context);
    QCOMPARE(block.text, QStringLiteral("first\nmiddle\nlast"));
    QCOMPARE(block.rows.size(), std::size_t{3});
    QCOMPARE(block.rows.at(0).style.color, QColor(Qt::green));
    QCOMPARE(block.rows.at(1).style.color, QColor(Qt::blue));
    QCOMPARE(block.rows.at(2).style.color, QColor(Qt::red));
    QCOMPARE(render::measureText(block, {200, 30}, 1.0F).fullHeight, 78.0);
    QCOMPARE(runtime->textValues().value(*live, {}), block.text);
}

void TestEmuWidget::textContainerClampsNegativeRowHeight() {
    auto* const lines = keep(std::make_unique<model::WidgetTextContainer>());
    lines->Name = "NegativeHeight";
    lines->Placement.X.Size = 240.0F;
    lines->Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_INTERNAL;
    lines->elementsInterval = 7;
    lines->elementFixedSize = -4.0F;
    m_form->Children.push_back({.target = lines, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked("NegativeHeight")
        lines:PushBackText(userMods.ToWString("A"))
        lines:PushBackText(userMods.ToWString("B"))
        local content = lines:GetChildChecked("__Border"):GetChildChecked("__Content")
        assert(content:GetPlacementPlain().sizeY == 7)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime);
    const auto* live =
        dynamic_cast<const model::WidgetTextContainer*>(sandboxWidget(*runtime, "NegativeHeight"));
    QVERIFY(live);
    const auto rect = runtime->layout().rectOf(*live);
    QVERIFY(rect);
    QCOMPARE(rect->h, 7.0F);
    render::TextContext context;
    context.runtimeLines = runtime->linesHook();
    const auto block = render::resolveContainerText(*live, context);
    QCOMPARE(render::measureText(block, {240, 40}, 1.0F).fullHeight, 7.0);
}

void TestEmuWidget::textLimitsAndRotation() {
    auto* rotating = keep(std::make_unique<model::WidgetTextContainer>());
    rotating->Name = "Rotating";
    rotating->elementsLimit = 15;
    rotating->rotateOnLimit = true;
    auto* fixed = keep(std::make_unique<model::WidgetTextContainer>());
    fixed->Name = "Limited";
    fixed->elementsLimit = 1;
    for (auto* widget : {rotating, fixed})
        m_form->Children.push_back(model::Ref<model::Widget>{.target = widget, .href = {}});
    const auto runtime = start(QStringLiteral(R"lua(
        local lines = mainForm:GetChildChecked('Rotating')
        local text = userMods.ToWString
        assert(lines:GetElementLimit() == 15)
        assert(not pcall(lines.InsertText, lines, 0, text('x')))
        for i = 1, 16 do lines:PushFrontText(text(tostring(i))) end
        assert(lines:GetElementCount() == 15)
        lines:PushBackText(text('end'))
        assert(lines:GetElementCount() == 15)
        local fixed = mainForm:GetChildChecked('Limited')
        fixed:PushFrontText(text('one'))
        assert(not pcall(fixed.PushBackText, fixed, text('two')))
        assert(not pcall(fixed.InsertText, fixed, 0, text('two')))
        assert(fixed:GetElementCount() == 1)
        fixed:RemoveItems()
        fixed:InsertText(0, common.CreateValuedText{format=text('<html>three</html>')})
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* limited = sandboxWidget(*runtime, "Limited");
    QVERIFY(limited != nullptr);
    QCOMPARE(runtime->textValues().value(*limited, QStringView{}), QStringLiteral("three"));
    const auto* lines = sandboxWidget(*runtime, "Rotating");
    QVERIFY(lines != nullptr);
    QCOMPARE(runtime->textValues().value(*lines, QStringView{}),
             QStringLiteral("15\n14\n13\n12\n11\n10\n9\n8\n7\n6\n5\n4\n3\n2\nend"));
}

// The last eighteen: the 3D view's attachments, the text view's three drawing
// flags and its measured rectangle, the text container's scroll ends and its
// insert, and the edit box's scrollbar.
void TestEmuWidget::theLastEighteenMethodsComeOffTheWall() {
    auto* view = keep(std::make_unique<model::WidgetTextView>());
    view->Name = "View";
    auto* container = keep(std::make_unique<model::WidgetTextContainer>());
    container->Name = "Lines";
    auto* control = keep(std::make_unique<model::WidgetControl3D>());
    control->Name = "Scene";
    auto* bar = keep(std::make_unique<model::WidgetGlideScrollBar>());
    bar->Name = "Bar";
    auto* box = keep(std::make_unique<model::WidgetEditBox>());
    box->Name = "Box";
    box->maxSymbolsCount = 4;
    box->scrollBar = model::Ref<model::WidgetGlideScrollBar>{.target = bar, .href = {}};
    for (model::Widget* const one : std::initializer_list<model::Widget*>{
             view, container, control, box})
        m_form->Children.push_back(model::Ref<model::Widget>{.target = one, .href = {}});

    const auto runtime = start(QStringLiteral(
        "local view = mainForm:GetChildChecked('View', true)\n"
        "local lines = mainForm:GetChildChecked('Lines', true)\n"
        "local scene = mainForm:GetChildChecked('Scene', true)\n"
        "local box = mainForm:GetChildChecked('Box', true)\n"
        // The 3D view. Its methods used to be installed for STAND-INS only, so
        // an addon whose own XDB declared a Control3D got none of them.
        "assert(scene.AddWidget3D ~= nil, 'a real Control3D has no 3D methods')\n"
        "assert(scene:IsAddedAsWidget3D(view) == false, 'nothing is attached yet')\n"
        "scene:AddWidget3D(view)\n"
        "assert(scene:IsAddedAsWidget3D(view) == true, 'the attachment was forgotten')\n"
        "scene:SetWidget3DPos(view, 1, 2, 3)\n"
        "scene:SetWidget3DSize(view, 4, 5)\n"
        "scene:RemoveWidget3D(view)\n"
        "assert(scene:IsAddedAsWidget3D(view) == false, 'it stayed attached')\n"
        "scene:RemoveAllWidget3D()\n"
        // Four numbers, not a table -- and zeroes for a widget the layout has
        // not placed, which is the card's "не отрисован в предыдущем кадре".
        "local x, y, w, h = view:GetTextRect()\n"
        "assert(x ~= nil and y ~= nil and w ~= nil and h ~= nil, 'four numbers')\n"
        "view:SetTextStyle{lineSpacing = 30.5, showClippedSymbol = true}\n"
        "view:SetTextStyle{showClippedLine = true}\n"
        "assert(view:GetTextStyle().lineSpacing == 30.5 and "
        "view:GetTextStyle().showClippedSymbol)\n"
        "view:SetTextStyle{lineSpacing = 0}\n"
        // The container: lines, the insert, and the two ends of a scroller that
        // has nowhere to go.
        "lines:PushBackText(userMods.ToWString('первая'))\n"
        "lines:PushBackText(userMods.ToWString('третья'))\n"
        "lines:InsertText(1, userMods.ToWString('вторая'))\n"
        "assert(lines:GetElementCount() == 3, 'the insert did not land')\n"
        // A position past the end appends rather than losing the text.
        "lines:InsertText(99, userMods.ToWString('последняя'))\n"
        "assert(lines:GetElementCount() == 4, 'a far position lost the line')\n"
        "assert(lines:GetElementLimit() == 0, 'unexpected text limit')\n"
        // "Если контейнер не скроллируется, то всегда true" -- both at once.
        "assert(lines:GetMaxContainerOffset() == 0, 'it scrolls somewhere')\n"
        "assert(lines:IsSliderMin() == true and lines:IsSliderMax() == true, 'both ends')\n"
        "lines:ForceReposition()\n"
        "lines:ForceReposition(true)\n"
        // The edit box: its own ceiling, and the scrollbar its resource carries.
        "assert(box:IsOverflow() == false, 'an empty box overflows')\n"
        "box:SetText(userMods.ToWString('абвг'))\n"
        "assert(box:IsOverflow() == true, 'a full box does not overflow')\n"
        "box:ShowScrollbar(false)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // A text container has no reader for its lines in the whole API -- the
    // client's own surface is push, pop, remove and count -- so WHERE the
    // inserted line landed is checked on the store the run keeps.
    const model::Widget* const sandboxLines = sandboxWidget(*runtime, "Lines");
    QVERIFY(sandboxLines != nullptr);
    QCOMPARE(runtime->textValues().value(*sandboxLines, QStringView{}),
             QString::fromUtf8("первая\nвторая\nтретья\nпоследняя"));

    // Only the runtime override changes, not either resource descriptor.
    const auto* const sandboxView =
        dynamic_cast<const model::WidgetTextView*>(sandboxWidget(*runtime, "View"));
    QVERIFY(sandboxView != nullptr);
    const auto* style = runtime->canvasHooks().styleOverride(*sandboxView);
    QVERIFY(style != nullptr);
    QVERIFY(style->showClippedLine.value_or(false));
    QVERIFY(style->showClippedSymbol.value_or(false));
    QCOMPARE(style->lineSpacing.value_or(-1.0F), 0.0F);
    QVERIFY(!sandboxView->TextStyle.showClippedLine.has_value());
    QVERIFY(!view->TextStyle.showClippedLine.has_value());

    // And the scrollbar was hidden rather than the box growing one.
    const auto* const sandboxBox =
        dynamic_cast<const model::WidgetEditBox*>(sandboxWidget(*runtime, "Box"));
    QVERIFY(sandboxBox != nullptr);
    const auto* const sandboxBar =
        dynamic_cast<const model::Widget*>(sandboxBox->scrollBar.target);
    QVERIFY(sandboxBar != nullptr);
    QCOMPARE(sandboxBar->Visible.value_or(true), false);
}

void TestEmuWidget::textStylesOverrideOneInstance() {
    model::WidgetTextView proto;
    proto.TextStyle.showClippedLine = false;
    model::WidgetTextView view;
    view.Name = "View";
    view.Header.Prototype.target = &proto;
    m_form->Children.push_back({.target = &view, .href = {}});
    const auto runtime = start(QStringLiteral(
        "local v = mainForm:GetChildChecked('View')\n"
        "assert(v:GetTextStyle().showClippedLine == false and v:GetTextStyle().wrapText)\n"
        "assert(not pcall(v.GetTextStyle, mainForm) and not pcall(v.SetTextStyle, mainForm, {}))\n"
        "v:SetTextStyle{multiline=true, lineSpacing=26}\n"
        "assert(not pcall(v.SetTextStyle, v, {multiline=false, lineSpacing=0/0}))\n"
        "assert(v:GetTextStyle().multiline)\n"
        "local copy = mainForm:CreateChildByDesc(v:GetWidgetDesc())\n"
        "assert(not copy:GetTextStyle().multiline and not copy:GetTextStyle().showClippedLine)\n"
        "v:SetFormat('<body>one two three four</body>')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* live = dynamic_cast<const model::WidgetTextView*>(sandboxWidget(*runtime, "View"));
    QVERIFY(live != nullptr);
    render::TextContext ctx;
    ctx.runtimeFormat = runtime->formatHook();
    const auto resolved =
        render::resolveText(*live, ctx, runtime->canvasHooks().styleOverride(*live));
    QVERIFY(resolved.valid && resolved.style.wrap);
    QCOMPARE(resolved.style.lineSpacing, 26.0F);
    QVERIFY(!live->TextStyle.multiline.has_value());
}

void TestEmuWidget::sharedSizingChildrenAreInternalInEveryInstance() {
    model::WidgetPanel left, right, row;
    left.Name = "Left";
    right.Name = "Right";
    row.Name = "Row";
    for (auto* parent : {&left, &right}) {
        parent->Children.push_back({.target = &row, .href = {}});
        parent->Placement.sizingWidgets = parent->Children;
        m_form->Children.push_back({.target = parent, .href = {}});
    }
    const auto runtime = start(QStringLiteral(
        "local a = mainForm:GetChildChecked('Left'):GetChildChecked('Row')\n"
        "local b = mainForm:GetChildChecked('Right'):GetChildChecked('Row')\n"
        "assert(not a:IsEqual(b))\n"
        "for _,w in ipairs({a,b}) do\n"
        "  assert(not pcall(w.DestroyWidget, w) and not pcall(mainForm.AddChild, mainForm, w))\n"
        "end\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuWidget::sceneMembershipAndVisibilityFollowTheWidget() {
    model::WidgetControl3D scene, other;
    scene.Name = "Scene";
    other.Name = "Other";
    model::WidgetScrollableContainer list;
    list.Name = "List";
    for (model::Widget* w : std::initializer_list<model::Widget*>{&scene, &other, &list})
        m_form->Children.push_back({.target = w, .href = {}});
    const auto runtime = start(QStringLiteral(
        "local host = mainForm:GetChildChecked('Panel')\n"
        "local w = host:GetChildChecked('Button')\n"
        "local s = mainForm:GetChildChecked('Scene')\n"
        "local other = mainForm:GetChildChecked('Other')\n"
        "local list = mainForm:GetChildChecked('List')\n"
        "mainForm:AddChild(w)\n"
        "s:AddWidget3D(w)\n"
        "assert(not pcall(other.AddWidget3D, other, w) and not pcall(list.PushBack,list,w))\n"
        "assert(not pcall(host.AddChild,host,w) and not pcall(s.AddWidget3D,s,mainForm))\n"
        "assert(not pcall(s.SetWidget3DVisibleUnattached,s,w,'false') and not w:IsVisibleEx())\n"
        "s:SetWidget3DVisibleUnattached(w,true) assert(w:IsVisibleEx())\n"
        "s:SetWidget3DVisibleUnattached(w,false) assert(not w:IsVisibleEx())\n"
        "s:RemoveWidget3D(w)\n"
        "assert(w:GetParent():IsEqual(host))\n"
        "mainForm:AddChild(w) s:AddWidget3D(w)\n"
        "local ok,why=pcall(s.SetWidget3DPos,s,w,setmetatable({posX=1,posY=2},{__index=function()\n"
        "  s:RemoveWidget3D(w) return 3\n"
        "end}))\n"
        "assert(not ok and tostring(why):find('does not belong',1,true) and not "
        "s:IsAddedAsWidget3D(w))\n"
        "mainForm:AddChild(w) s:AddWidget3D(w)\n"
        "ok,why=pcall(s.SetWidget3DSize,s,w,setmetatable({sizeX=3},{__index=function()\n"
        "  s:RemoveWidget3D(w) mainForm:AddChild(w) other:AddWidget3D(w) return 2\n"
        "end}))\n"
        "assert(not ok and tostring(why):find('does not belong',1,true) and "
        "other:IsAddedAsWidget3D(w))\n"
        "other:RemoveWidget3D(w)\n"
        "mainForm:AddChild(w) s:AddWidget3D(w) s:RemoveAllWidget3D()\n"
        "assert(w:GetParent():IsEqual(host))\n"
        "mainForm:AddChild(w) other:AddWidget3D(w) other:DestroyWidget()\n"
        "assert(w:IsValid() and w:GetParent():IsEqual(host))\n"
        "list:PushBack(w) assert(not pcall(s.AddWidget3D,s,w)) list:PopBack()\n"
        "w:SetPlacementPlain{posX=55,posY=55,sizeX=30,sizeY=30}\n"
        "w:SetPlacementPlain{minSizeX=10,maxSizeY=30}\n"
        "w:SetPlacementPlain{minSizeX=1/0,maxSizeY=0/0}\n"
        "assert(w:GetPlacementPlain().minSizeX==10 and w:GetPlacementPlain().maxSizeY==30)\n"
        "s:AddWidget3D(w) assert(#host:GetActiveChildrenRects()==0)\n"
        "s:SetWidget3DPos(w,{posX=1.5,posY=-3,posZ=7})\n"
        "s:SetWidget3DSize(w,{sizeX=0.25,sizeY=2})\n"
        "assert(not pcall(other.SetWidget3DSize,other,w,{sizeX=9,sizeY=9}))\n"
        "assert(not pcall(s.SetWidget3DPos,s,w,{posX=0,posY=1}))\n"
        "Global('oldSubject',avatar.GetTarget())\n"
        "object.AttachWidget3D(oldSubject,s,w,0)\n"
        "assert(w:IsVisibleEx() and #host:GetActiveChildrenRects()==1)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    const auto* marker = sandboxWidget(*runtime, "Button");
    QVERIFY(marker != nullptr);
    const auto* attached = runtime->binding().registry().worldWidget(*marker);
    QVERIFY(attached != nullptr && attached->position && attached->size);
    QCOMPARE(attached->position->x, 1.5);
    QCOMPARE(attached->position->y, -3.0);
    QCOMPARE(attached->position->z, 7.0);
    QCOMPARE(attached->size->x, 0.25);
    QCOMPARE(attached->size->y, 2.0);
    const auto target = runtime->world()->targetSlot();
    QVERIFY(target.has_value());
    const auto count = emu::collectReport(*runtime, {}).widgetsShown;
    QCOMPARE(runtime->layout().pickAt(60.0F, 60.0F), marker);
    runtime->world()->despawn(*target);
    QVERIFY(!runtime->layout().isShown(*marker));
    QVERIFY(runtime->layout().pickAt(60.0F, 60.0F) != marker);
    QCOMPARE(emu::collectReport(*runtime, {}).widgetsShown, count - 1);
    const auto canvas =
        render::layoutWidget(*runtime->sandboxForm(), 200, 200,
                             {.run = runtime->canvasHooks(),
                              .visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour});
    QVERIFY(!std::ranges::contains(canvas.picks, marker, &render::Pick::widget));
    QVERIFY(runtime->layout().rectOf(*marker).has_value());
    const auto stale = runtime->evaluate(QStringLiteral(
        "local s=mainForm:GetChildChecked('Scene'); local "
        "w=mainForm:GetChildChecked('Button',true); "
        "object.AttachWidget3D(avatar.GetId(),s,w,0); object.AttachWidget3D(oldSubject,s,w,0); "
        "assert(w:IsVisibleEx())"));
    QVERIFY2(!stale, qPrintable(stale ? stale->message : QString{}));
}

} // namespace

QTEST_MAIN(TestEmuWidget)
#include "test_emu_widget.moc"
