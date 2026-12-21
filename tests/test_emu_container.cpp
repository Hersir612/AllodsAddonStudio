// A scrollable container as the client's scripts use it: a list of widgets it
// takes over the position of. The cases mirror the shapes the corpus actually
// runs -- the client's own WidgetDynamicList (PushBack / Remove / RemoveItems),
// Universe's ReactionHelper (collect At(i), RemoveItems, rebuild) and the
// pooled re-push ModernDamageMeter does on every count change.

#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/host_common.h"
#include "emu/widget_registry.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/layout.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;

namespace {

class TestEmuContainer : public QObject {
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

    void pushBackMakesAnElementAndAChild();
    void theListOrderIsNotThePriorityOrder();
    void atCountsFromOneAndAnswersNilPastTheEnd();
    void insertPutsAnElementInTheMiddle();
    void popsTakeFromBothEnds();
    void removeGivesTheWidgetBackToItsOwner();
    void removingAWidgetThatIsNotAnElementRaises();
    void removeItemsEmptiesAndKeepsThemAlive();
    void destroyingAContainerEmptiesItFirst();
    void destroyingAnOwnerReleasesNestedListsAndRetiresItsMovedChildren();
    void reparentingCannotBlockAnImplicitReturnToOwner();
    void prototypeChildrenAndSizingBelongToEachInstance();
    void inheritedVisibilityAndClippingUseRealPixelRectangles();
    void aContainerElementMustBeReleasedBeforeReparenting();
    void pushingIneligibleWidgetsRaises();
    void elementLimitIsUnlimited();
    void elementLimitAndFixedExtent();
    void elementsStackAlongTheArrangement();
    void offsetClampsToTheContent();
    void ensureVisibleScrollsTheMinimum();
    void aShortListIsBothMinAndMax();
    void scrollOffsetMovesTheRealRect();
    void repositionIsNeverStale();
    void repositionCanIncludeOnlyAncestorContainers();
    void createWidgetByDescIsAnAliasForCreateChild();
    void theFactoryCacheIsOnePerRunAndOffTheCanvas();
    void theCanvasHookShowsTheSameListTheRunDoes();
    void aClippedRowTakesNoInput();
    void theWheelScrollsTheListUnderTheCursor();
    void theEngineNamesAContainersScrollbar();

private:
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetScrollableContainer* m_list = nullptr;

    static void place(model::Widget& widget, float x, float y, float w, float h) {
        widget.Placement.X.Pos = x;
        widget.Placement.X.Size = w;
        widget.Placement.Y.Pos = y;
        widget.Placement.Y.Size = h;
    }

    // The prelude every case starts from: a cached descriptor for the Row
    // template and a helper that builds a row OWNED BY HOST -- the shape the
    // corpus uses, since a container reparents whatever it is handed.
    [[nodiscard]] static QString prelude() {
        return QStringLiteral(
            "local host = mainForm:GetChildChecked('Host')\n"
            "local list = mainForm:GetChildChecked('List')\n"
            "local list2 = mainForm:GetChildChecked('List2')\n"
            "local rowDesc = host:GetChildChecked('Row'):GetWidgetDesc()\n"
            "local function newRow() return host:CreateChildByDesc(rowDesc) end\n");
    }

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(*m_addon, {}, prelude() + source, m_lastError);
    }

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

    QString m_lastError;
};

// A wheel notch over a list scrolls it even though nothing declared a wheel
// reaction: that is the engine's own behaviour, and an addon whose rows outrun
// its window depends on it instead of writing a handler.
// A list clips its rows, and what is cut away is not there for the cursor
// either: an addon that shows a tooltip per row must not be handed a row the
// player cannot see. The run's own hit-testing has to ask the same clip
// question the canvas asks, or the two disagree about what is on screen.
void TestEmuContainer::aClippedRowTakesNoInput() {
    // Rows are 20 tall in a 100-tall window, spaced 2, so the sixth row starts
    // below the container's bottom edge -- on the canvas, out of the list.
    const auto* const form = dynamic_cast<model::Widget*>(m_addon->Form.target);
    QVERIFY(form != nullptr);
    model::Widget* list = nullptr;
    for (const model::Ref<model::Widget>& child : form->Children)
        if (auto* const widget = dynamic_cast<model::Widget*>(child.target);
            widget != nullptr && widget->Name == "List")
            list = widget;
    QVERIFY(list != nullptr);
    list->clipContent = true;

    const auto runtime = start(QStringLiteral("for i = 1, 10 do list:PushBack(newRow()) end\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // What an empty patch of canvas answers: the form underneath everything.
    const model::Widget* const backdrop = runtime->layout().pickAt(1500.0F, 900.0F);
    QVERIFY(backdrop != nullptr);

    // Inside the window the row answers; past the window's bottom edge the cut
    // row is not there, so the question falls through to the form behind it.
    const model::Widget* const inside = runtime->layout().pickAt(600.0F, 50.0F);
    QVERIFY(inside != nullptr);
    QCOMPARE_NE(inside, backdrop);
    QCOMPARE(runtime->layout().pickAt(600.0F, 110.0F), backdrop);

    // The negative control is the policy itself: with clipping off, the same
    // point finds the row again -- which is what it used to do always.
    runtime->layout().setClipPolicy(render::LayoutOptions::ClipPolicy::Ignore);
    QCOMPARE_NE(runtime->layout().pickAt(600.0F, 110.0F), backdrop);
}

void TestEmuContainer::theWheelScrollsTheListUnderTheCursor() {
    auto runtime = start(QStringLiteral(
        "for i = 1, 10 do list:PushBack(newRow()) end\n" // 10 x 20 in a 100-tall window
        "Global('firstRow', list:At(1))\n"
        "Global('startY', firstRow:GetRealRect().y1)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // The list sits at 500,0 200x100, so its middle is (600, 50).
    QVERIFY2(runtime->wheel(600.0F, 50.0F, AddonRuntime::WheelDirection::Down),
             "the wheel found nothing to scroll");
    const auto after = QStringLiteral(
        "LogInfo(tostring(startY - firstRow:GetRealRect().y1 > 0))\n");
    const QByteArray utf8 = after.toUtf8();
    QVERIFY(runtime->vm().run(std::span<const char>(utf8), "after"));
    const std::vector<emu::LogLine>& log = runtime->transcript();
    QVERIFY(!log.empty());
    QCOMPARE(log.back().text, QStringLiteral("true"));

    // The negative control is the empty list next door: nothing to scroll, so
    // the notch is not swallowed and the caller can pass it on.
    QVERIFY2(!runtime->wheel(900.0F, 50.0F, AddonRuntime::WheelDirection::Down),
             "an empty list claimed a wheel notch it could not use");
}

// The engine renames a container's scrollbar to __ScrollBar at runtime,
// whatever the XDB calls it, and addons look it up under that name --
// ModernDamageMeter's backend says so in a comment and then does it.
void TestEmuContainer::theEngineNamesAContainersScrollbar() {
    const auto runtime = start(QStringLiteral(
        "local bar = list2:GetChildChecked('__ScrollBar')\n"
        "LogInfo(bar:GetName())\n"
        // ...and the XDB's own name is gone, exactly as in the client.
        "LogInfo(tostring(list2:GetChildUnchecked('ListBar') == nil))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QStringList said;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.level == emu::LogLine::Level::Info)
            said << line.text;
    QCOMPARE(said, QStringList({QStringLiteral("__ScrollBar"), QStringLiteral("true")}));
}

void TestEmuContainer::init() {
    m_keep.clear();
    // MainForm -> Host -> Row (a template, and the owner of every row a case
    // makes) + Inner (a container UNDER Host, so an ancestor push can be
    // refused) ; MainForm -> List, List2.
    auto* row = keep(std::make_unique<model::WidgetPanel>());
    row->Name = "Row";
    place(*row, 0.0F, 0.0F, 200.0F, 20.0F);

    auto* inner = keep(std::make_unique<model::WidgetScrollableContainer>());
    inner->Name = "Inner";
    place(*inner, 0.0F, 200.0F, 200.0F, 100.0F);

    auto* host = keep(std::make_unique<model::WidgetPanel>());
    host->Name = "Host";
    place(*host, 0.0F, 0.0F, 400.0F, 400.0F);
    host->Children.push_back(model::Ref<model::Widget>{.target = row, .href = {}});
    host->Children.push_back(model::Ref<model::Widget>{.target = inner, .href = {}});

    // The bar the XDB names one thing and the engine renames __ScrollBar.
    auto* bar = keep(std::make_unique<model::WidgetGlideScrollBar>());
    bar->Name = "ListBar";
    place(*bar, 190.0F, 0.0F, 10.0F, 100.0F);

    auto* list = keep(std::make_unique<model::WidgetScrollableContainer>());
    list->Name = "List";
    place(*list, 500.0F, 0.0F, 200.0F, 100.0F);
    list->widgetsArrangement = model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B;
    list->elementsInterval = 2;
    m_list = list;

    auto* list2 = keep(std::make_unique<model::WidgetScrollableContainer>());
    list2->Name = "List2";
    list2->scrollBar.target = bar; // renamed __ScrollBar at runtime
    place(*list2, 800.0F, 0.0F, 200.0F, 100.0F);

    auto* form = keep(std::make_unique<model::WidgetForm>());
    form->Name = "MainForm";
    place(*form, 0.0F, 0.0F, 1920.0F, 1080.0F);
    form->Children.push_back(model::Ref<model::Widget>{.target = host, .href = {}});
    form->Children.push_back(model::Ref<model::Widget>{.target = list, .href = {}});
    form->Children.push_back(model::Ref<model::Widget>{.target = list2, .href = {}});

    auto* addon = keep(std::make_unique<model::UIAddon>());
    addon->Name = "TestAddon";
    addon->Form.target = form;
    m_addon = addon;
}

// PushBack does two things at once, and both matter: the widget becomes an
// element of the list AND a child of the container (only a child is laid out,
// drawn and picked). The corpus relies on the reparenting half -- ModernUI
// builds its rows on mainForm precisely because PushBack moves them.
void TestEmuContainer::pushBackMakesAnElementAndAChild() {
    const auto runtime = start(QStringLiteral(
        "local row = newRow()\n"
        "assert(row:GetParent():GetName() == 'Host', 'a fresh row hangs on its creator')\n"
        "list:PushBack(row)\n"
        "assert(list:GetElementCount() == 1, 'not counted')\n"
        "assert(list:At(1):IsEqual(row), 'At(0) is not the row')\n"
        "assert(list:IsContain(row), 'IsContain says no')\n"
        // The parent CHAIN is the client's: slot, area, container -- Healer
        // climbs GetParent exactly that far from a row and works in the game.
        // This line used to assert the flat answer; inverted deliberately.
        "local slot = row:GetParent()\n"
        "assert(slot:GetName() ~= 'List', 'an element parented straight to its container')\n"
        "assert(slot:GetParent():GetParent():GetName() == 'List',"
        " 'the chain does not reach the container')\n"
        "assert(list:GetChildChecked('Row') ~= nil, 'not reachable as a child')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The trap this milestone is built around: a container's list order is the
// order things were pushed in, while the canvas draws its children in Priority
// order. Reading At() out of the child list would pass every other case and
// fail exactly here.
void TestEmuContainer::theListOrderIsNotThePriorityOrder() {
    auto runtime =
        start(QStringLiteral("local a, b, c = newRow(), newRow(), newRow()\n"
                             "a:SetName('RowA') b:SetName('RowB') c:SetName('RowC')\n"
                             "a:SetPriority(30) b:SetPriority(10) c:SetPriority(20)\n"
                             "list:PushBack(a) list:PushBack(b) list:PushBack(c)\n"
                             "assert(list:At(1):GetName() == 'RowA', 'push order lost at 0')\n"
                             "assert(list:At(2):GetName() == 'RowB', 'push order lost at 1')\n"
                             "assert(list:At(3):GetName() == 'RowC', 'push order lost at 2')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    // ... while the children the canvas walks are sorted by Priority.
    const model::Widget* const list = sandboxWidget(*runtime, "List");
    QVERIFY(list != nullptr);
    QStringList drawn;
    for (const model::Widget* child : emu::WidgetRegistry::childrenOf(*list))
        drawn << QString::fromStdString(child->Name);
    QCOMPARE(drawn, QStringList({QStringLiteral("RowB"), QStringLiteral("RowC"),
                                 QStringLiteral("RowA")}));
}

void TestEmuContainer::atCountsFromOneAndAnswersNilPastTheEnd() {
    const auto runtime =
        start(QStringLiteral("local row = newRow()\n"
                             "list:PushBack(row)\n"
                             "assert(list:At(1) ~= nil, 'the only element is not at one')\n"
                             "assert(list:At(2) == nil, 'something past the end')\n"
                             "assert(list:At(0) == nil, 'something before the start')\n"
                             "assert(list:At(1000000) == nil, 'something far past the end')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::insertPutsAnElementInTheMiddle() {
    const auto runtime = start(QStringLiteral(
        "local a, b, c = newRow(), newRow(), newRow()\n"
        "a:SetName('A') b:SetName('B') c:SetName('C')\n"
        "list:PushBack(a) list:PushBack(b)\n"
        "list:Insert(2, c)\n"
        "assert(list:At(1):GetName() == 'A', 'head moved')\n"
        "assert(list:At(2):GetName() == 'C', 'not inserted in the middle')\n"
        "assert(list:At(3):GetName() == 'B', 'tail lost')\n"
        "list:MoveElement(1, 3) list:SwapElements(1, 2)\n"
        "assert(list:RemoveAt(2):IsEqual(c) and list:At(1):IsEqual(b) and list:At(2):IsEqual(a))\n"
        "local late = newRow()\n"
        "assert(pcall(function() list:Insert(99, late) end) == false, 'past the end')\n"
        "assert(pcall(function() list:Insert(-1, late) end) == false, 'before the start')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::popsTakeFromBothEnds() {
    const auto runtime = start(
        QStringLiteral("local a, b, c = newRow(), newRow(), newRow()\n"
                       "a:SetName('A') b:SetName('B') c:SetName('C')\n"
                       "list:PushBack(a) list:PushBack(b) list:PushBack(c)\n"
                       "assert(list:PopFront():IsEqual(a))\n"
                       "assert(list:PopBack():IsEqual(c))\n"
                       "assert(list:GetElementCount() == 1, 'wrong number left')\n"
                       "assert(list:At(1):GetName() == 'B', 'the wrong element survived')\n"
                       // A popped element is handed back, not destroyed -- that is what makes
                       // a row pool possible.
                       "assert(a:IsValid() and c:IsValid(), 'a pop destroyed the widget')\n"
                       "assert(a:GetParent():GetName() == 'Host', 'not returned to its owner')\n"
                       // Emptying past the end is a no-op, not an error.
                       "list:PopBack() list:PopBack()\n"
                       "assert(list:GetElementCount() == 0, 'not empty')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The owner is who CREATED the widget, not who happened to be its parent when
// it was pushed -- the two are deliberately different here, so a implementation
// that remembers "the previous parent" fails.
void TestEmuContainer::removeGivesTheWidgetBackToItsOwner() {
    const auto runtime = start(QStringLiteral(
        "local row = newRow()\n"           // owner: Host
        "list2:PushBack(row)\n"            // parent becomes List2
        "list2:Remove(row)\n"
        "assert(row:GetParent():GetName() == 'Host', 'not handed to the owner')\n"
        "mainForm:AddChild(row)\n"         // parent becomes MainForm, owner still Host
        "list:PushBack(row)\n"
        "list:Remove(row)\n"
        "assert(row:IsValid(), 'Remove destroyed the widget')\n"
        "assert(row:GetParent():GetName() == 'Host', 'the owner is not the last parent')\n"
        "assert(list:GetElementCount() == 0, 'still counted')\n"
        "assert(list:IsContain(row) == false, 'still contained')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::removingAWidgetThatIsNotAnElementRaises() {
    const auto runtime = start(QStringLiteral(
        "local row = newRow()\n"
        "assert(pcall(function() list:Remove(row) end) == false, 'removed a stranger')\n"
        "list2:PushBack(row)\n"
        "assert(pcall(function() list:Remove(row) end) == false, \"removed another list's\")\n"
        "assert(pcall(function() list:RemoveAt(0) end) == false, 'removed from empty')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// Universe's ReactionHelper cycle, and the reason RemoveItems must not destroy:
// the caller collects the elements first and decides their fate itself.
void TestEmuContainer::removeItemsEmptiesAndKeepsThemAlive() {
    const auto runtime = start(
        QStringLiteral("local kept = {}\n"
                       "for i = 1, 3 do list:PushBack(newRow()) end\n"
                       "for i = 1, list:GetElementCount() do kept[#kept + 1] = list:At(i) end\n"
                       "assert(#kept == 3, 'collected the wrong number')\n"
                       "list:RemoveItems()\n"
                       "assert(list:GetElementCount() == 0, 'not emptied')\n"
                       "for _, w in ipairs(kept) do\n"
                       "  assert(w:IsValid(), 'RemoveItems destroyed an element')\n"
                       "  assert(w:GetParent():GetName() == 'Host', 'not handed back')\n"
                       "end\n"
                       // ... and the caller may then destroy them itself, as Universe does.
                       "for _, w in ipairs(kept) do w:DestroyWidget() end\n"
                       "assert(kept[1]:IsValid() == false, 'still alive after DestroyWidget')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// DestroyWidget on a container is documented to do an implicit RemoveItems, so
// an element it did not create outlives it -- while one it created itself dies
// with it, like any other child.
void TestEmuContainer::destroyingAContainerEmptiesItFirst() {
    const auto runtime = start(QStringLiteral(
        "local borrowed = newRow()\n"                       // owner: Host
        "local own = list:CreateChildByDesc(rowDesc)\n"     // owner: List
        "list:PushBack(borrowed)\n"
        "list:PushBack(own)\n"
        "list:DestroyWidget()\n"
        "assert(borrowed:IsValid(), 'a borrowed element died with the container')\n"
        "assert(borrowed:GetParent():GetName() == 'Host', 'not handed back')\n"
        "assert(own:IsValid() == false, 'an owned element outlived its container')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::destroyingAnOwnerReleasesNestedListsAndRetiresItsMovedChildren() {
    const auto runtime = start(QStringLiteral(
        "local inner = host:GetChildChecked('Inner')\n"
        "local borrowed = list2:CreateChildByDesc(rowDesc)\n"
        "inner:PushBack(borrowed)\n"
        "local oldSlot = borrowed:GetParent()\n"
        "local moved, ordinary = newRow(), newRow()\n"
        "list:PushBack(moved); list2:AddChild(ordinary)\n"
        "host:DestroyWidget()\n"
        "assert(borrowed:IsValid() and borrowed:GetParent():IsEqual(list2))\n"
        "assert(not inner:IsValid() and not oldSlot:IsValid())\n"
        "assert(not moved:IsValid() and list:GetElementCount()==0 and not ordinary:IsValid())\n"
        "list:PushBack(borrowed); assert(borrowed:GetParent():IsValid())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::reparentingCannotBlockAnImplicitReturnToOwner() {
    model::WidgetControl3D scene;
    scene.Name = "Scene";
    auto* form = dynamic_cast<model::WidgetForm*>(m_addon->Form.target);
    QVERIFY(form != nullptr);
    form->Children.push_back({.target = &scene, .href = {}});
    const auto runtime = start(QStringLiteral(
        "local scene = mainForm:GetChildChecked('Scene')\n"
        "local row = newRow(); mainForm:AddChild(row); scene:AddWidget3D(row)\n"
        "assert(not pcall(row.AddChild, row, host))\n"
        "scene:RemoveWidget3D(row); assert(row:GetParent():IsEqual(host))\n"
        "local inner = row:CreateChildByDesc(list:GetWidgetDesc())\n"
        "list:PushBack(row); assert(not pcall(inner.PushBack, inner, host))\n"
        "assert(list:PopFront():GetParent():IsEqual(host))\n"
        "local bar = list2:GetChildChecked('__ScrollBar')\n"
        "assert(not pcall(bar.DestroyWidget, bar) and not pcall(scene.AddWidget3D, scene, bar))\n"
        "assert(not pcall(list.PushBack, list, bar) and not pcall(row.AddChild, row, bar))\n"
        "assert(not pcall(bar.AddChild, bar, row) and not pcall(bar.CreateChildByDesc, bar, "
        "rowDesc))\n"
        "assert(bar:IsValid() and bar:GetParent():IsEqual(list2))\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::prototypeChildrenAndSizingBelongToEachInstance() {
    model::WidgetButton proto, left, right;
    model::WidgetPanel row, loose;
    proto.Variants.resize(2);
    proto.Variants.front().Reaction = "first";
    proto.Variants.back().Reaction = "second";
    row.Name = "Sizer";
    row.Placement.X.Size = 11.0F;
    loose.Name = "Loose";
    proto.Children = {{.target = &row, .href = {}}, {.target = &loose, .href = {}}};
    proto.Placement.sizingWidgets = {proto.Children.front()};
    proto.Placement.X.Sizing = model::WidgetSizing::WIDGET_SIZING_CHILDREN;
    left.Name = "Left";
    right.Name = "Right";
    auto* form = dynamic_cast<model::WidgetForm*>(m_addon->Form.target);
    QVERIFY(form != nullptr);
    for (auto* parent : {&left, &right}) {
        parent->Header.Prototype.target = &proto;
        form->Children.push_back({.target = parent, .href = {}});
    }
    const auto runtime = start(QStringLiteral(
        "local a, b = mainForm:GetChildChecked('Left'), mainForm:GetChildChecked('Right')\n"
        "assert(a:GetVariantCount()==2); a:SetVariant(1); assert(b:GetVariant()==0)\n"
        "local x, y = a:GetChildChecked('Sizer'), b:GetChildChecked('Sizer')\n"
        "assert(not x:IsEqual(y) and x:GetParent():IsEqual(a) and y:GetParent():IsEqual(b))\n"
        "x:SetPlacementPlain{sizeX=27}; assert(a:GetRealRect().x==27 and b:GetRealRect().x==11)\n"
        "assert(not pcall(x.DestroyWidget,x) and not pcall(host.AddChild,host,y))\n"
        "host:AddChild(a:GetChildChecked('Loose')); assert(not a:GetChildUnchecked('Loose'))\n"
        "local desc = a:GetWidgetDesc(); a:DestroyWidget()\n"
        "assert(not x:IsValid() and y:IsValid() and b:GetChildChecked('Loose'):IsValid())\n"
        "local fresh = host:CreateChildByDesc(desc)\n"
        "assert(fresh:GetRealRect().x==11 and fresh:GetChildChecked('Loose'):IsValid())\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::inheritedVisibilityAndClippingUseRealPixelRectangles() {
    model::WidgetPanel root, middle, grand, hidden, openProto, hiddenProto;
    model::WidgetLayerSimpleTexture missing;
    missing.textureItem.href = "missing.(UITextureItem).xdb";
    hiddenProto.Visible = false;
    hidden.Header.Prototype.target = &hiddenProto;
    hidden.BackLayer.target = &missing;
    openProto.clipContent = false;
    middle.Header.Prototype.target = &openProto;
    root.Name = "Root";
    middle.Name = "Middle";
    grand.Name = "Grand";
    hidden.Name = "Hidden";
    place(grand, 10.0F, 4.0F, 64.0F, 20.0F);
    middle.Children.push_back({.target = &grand, .href = {}});
    root.Children = {{.target = &middle, .href = {}}, {.target = &hidden, .href = {}}};
    auto* form = dynamic_cast<model::WidgetForm*>(m_addon->Form.target);
    QVERIFY(form != nullptr);
    form->Children.push_back({.target = &root, .href = {}});
    const auto runtime = start({});
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    runtime->resizeScreen(960.0F, 540.0F);
    const auto error = runtime->evaluate(QStringLiteral(
        "local root = mainForm:GetChildChecked('Root'); local h = root:GetChildChecked('Hidden')\n"
        "assert(not h:IsVisible() and not h:IsVisibleEx() and h:IsContentLoaded() and "
        "root:IsContentLoaded())\n"
        "local m = root:GetChildChecked('Middle'); local g = m:GetChildChecked('Grand')\n"
        "local rects = root:GetActiveChildrenRects(); assert(not m:IsClipContent() and #rects==2)\n"
        "local r = g:GetRealRect(); assert(r.x==32 and rects[2].x==r.x and rects[2].x1==r.x1)\n"
        "h:Show(true); assert(h:IsVisible() and not h:IsContentLoaded() and not "
        "root:IsContentLoaded())\n"
        "root:Show(false); assert(h:IsVisible() and not h:IsVisibleEx() and h:IsContentLoaded())\n"
        "assert(#root:GetActiveChildrenRects()==3)\n"));
    QVERIFY2(!error, qPrintable(error ? error->message : QString{}));
}

void TestEmuContainer::aContainerElementMustBeReleasedBeforeReparenting() {
    const auto runtime = start(
        QStringLiteral("local row = newRow()\n"
                       "list:PushBack(row)\n"
                       "assert(not pcall(mainForm.AddChild, mainForm, row))\n"
                       "for _, pos in ipairs({0/0, 1/0, 4294967297}) do\n"
                       "  assert(not list:At(pos))\n"
                       "  assert(not pcall(list.MoveElement, list, 1, pos))\n"
                       "  assert(not pcall(list.SwapElements, list, pos, 1))\n"
                       "  assert(not pcall(list.Insert, list, pos, newRow()))\n"
                       "  assert(not pcall(list.RemoveAt, list, pos))\n"
                       "end\n"
                       "assert(list:GetElementCount() == 1 and list:PopFront():IsEqual(row))\n"
                       "mainForm:AddChild(row)\n"
                       "assert(list:GetElementCount() == 0, 'still an element after AddChild')\n"
                       "assert(list:IsContain(row) == false, 'still contained after AddChild')\n"
                       "assert(row:GetParent():GetName() == 'MainForm', 'not rehomed')\n"
                       // Free again, so it can be pushed somewhere else.
                       "list2:PushBack(row)\n"
                       "assert(list2:IsContain(row), 'could not be pushed after leaving')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::pushingIneligibleWidgetsRaises() {
    const auto runtime = start(QStringLiteral(
        "assert(pcall(function() list:PushBack(mainForm) end) == false, 'a form')\n"
        "assert(pcall(function() list:PushBack(list) end) == false, 'itself')\n"
        "local inner = host:GetChildChecked('Inner')\n"
        "assert(pcall(function() inner:PushBack(host) end) == false, 'its own ancestor')\n"
        "local row = newRow()\n"
        "list:PushBack(row)\n"
        "assert(pcall(function() list2:PushBack(row) end) == false, 'already contained')\n"
        "assert(list:GetElementCount() == 1, 'the refused push still moved it')\n"
        "assert(list2:GetElementCount() == 0, 'the refused push landed anyway')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::elementLimitAndFixedExtent() {
    m_list->elementFixedSize = 30.0F;
    m_list->elementsLimit = 2;
    const auto runtime = start(QStringLiteral(R"lua(
        assert(list:GetElementLimit() == 2)
        local a, b, c = newRow(), newRow(), newRow()
        list:PushBack(a)
        list:PushBack(b)
        assert(b:GetRealRect().y1 == 32)
        assert(not pcall(list.PushBack, list, c))
        assert(not pcall(list.PushFront, list, c))
        assert(not pcall(list.Insert, list, 1, c))
        assert(not list:IsContain(c) and list:GetElementCount() == 2)
        list:PopFront()
        list:Insert(1, c)
        assert(list:At(1) == c)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::elementLimitIsUnlimited() {
    const auto runtime = start(QStringLiteral(
        "assert(list:GetElementLimit() == 0, 'a limit appeared')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The list the canvas draws. List is 200x100 at (500,0) with a 2 gap, and a
// row is 200x20, so pushed rows land 22 apart -- and a row that was NOT pushed
// stays wherever its own placement puts it.
void TestEmuContainer::elementsStackAlongTheArrangement() {
    const auto runtime = start(QStringLiteral(
        "local a, b = newRow(), newRow()\n"
        "local loose = newRow()\n"
        "list:PushBack(a) list:PushBack(b)\n"
        "assert(a:GetRealRect().y1 == 0, 'the first element is not at the top')\n"
        "assert(b:GetRealRect().y1 == 22, 'the second is not one row plus a gap down')\n"
        "assert(a:GetRealRect().x1 == 500, 'not inside the container')\n"
        "assert(a:GetRealRect().y == 20, 'the row lost its own height')\n"
        "assert(loose:GetRealRect().x1 == 0, 'an unpushed row was arranged too')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::repositionCanIncludeOnlyAncestorContainers() {
    const auto runtime = start(QStringLiteral(R"lua(
        local row = newRow()
        list:PushBack(row)
        local otherX = list2:GetRealRect().x1
        list:SetPlacementPlain({posX = 510}, true)
        list2:SetPlacementPlain({posX = otherX + 10}, true)
        assert(row:GetRealRect().x1 == 500)
        row:Reposition()
        assert(row:GetRealRect().x1 == 500)
        row:Reposition(true)
        assert(row:GetRealRect().x1 == 510)
        assert(list2:GetRealRect().x1 == otherX)
    )lua"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
    QVERIFY(runtime != nullptr);
}

// Ten rows of 20 with a 2 gap = 218 of content in a 100 window.
void TestEmuContainer::offsetClampsToTheContent() {
    const auto runtime = start(QStringLiteral(
        "for i = 1, 10 do list:PushBack(newRow()) end\n"
        "assert(list:GetMaxContainerOffset() == 118, 'wrong scroll extent')\n"
        "list:SetContainerOffset(1e9)\n"
        "assert(list:GetContainerOffset() == 118, 'past the end')\n"
        "list:SetContainerOffset(-5)\n"
        "assert(list:GetContainerOffset() == 0, 'before the start')\n"
        // Nonsense from a script must not become nonsense in the layout.
        "list:SetContainerOffset(0/0)\n"
        "assert(list:GetContainerOffset() == 0, 'NaN got through')\n"
        "list:SetContainerOffset(1/0)\n"
        "assert(list:GetContainerOffset() == 118, 'infinity got through')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::ensureVisibleScrollsTheMinimum() {
    const auto runtime = start(
        QStringLiteral("for i = 1, 10 do list:PushBack(newRow()) end\n"
                       "list:EnsureVisible(list:At(10))\n"
                       "local scrolled = list:GetContainerOffset()\n"
                       "assert(scrolled == 118, 'did not reveal the last row exactly')\n"
                       "assert(list:IsSliderMax(), 'not reported at the end')\n"
                       // Already visible: asking again changes nothing.
                       "list:EnsureVisible(list:At(10))\n"
                       "assert(list:GetContainerOffset() == scrolled, 'moved a visible element')\n"
                       "list:EnsureVisible(list:At(1))\n"
                       "assert(list:GetContainerOffset() == 0, 'did not scroll back')\n"
                       "assert(list:IsSliderMin(), 'not reported at the start')\n"
                       // A widget that is not an element is ignored, not refused -- the corpus
                       // calls this on a row it may not have pushed yet.
                       "list:SetContainerOffset(50)\n"
                       "list:EnsureVisible(newRow())\n"
                       "assert(list:GetContainerOffset() == 50, 'a stranger moved the list')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// "Если контейнер не скроллируется, то всегда true" -- both ends at once.
void TestEmuContainer::aShortListIsBothMinAndMax() {
    const auto runtime = start(QStringLiteral(
        "list:PushBack(newRow())\n"
        "assert(list:GetMaxContainerOffset() == 0, 'a short list can scroll')\n"
        "assert(list:IsSliderMin(), 'not at the start')\n"
        "assert(list:IsSliderMax(), 'not at the end')\n"
        "assert(list:GetElementCount() == 1, 'lost the element')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

void TestEmuContainer::scrollOffsetMovesTheRealRect() {
    const auto runtime = start(QStringLiteral(
        "for i = 1, 10 do list:PushBack(newRow()) end\n"
        "local first = list:At(1)\n"
        "local before = first:GetRealRect().y1\n"
        "list:SetContainerOffset(30)\n"
        "assert(before - first:GetRealRect().y1 == 30, 'the content did not move')\n"
        "assert(list:At(2):GetRealRect().y1 == -8, 'the flow did not move as one')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// In the client a reposition is deferred to the end of the frame unless forced;
// here the layout is rebuilt off the registry's revision, so it is never stale
// and ForceReposition has nothing left to do. Both halves are worth pinning:
// a push must be visible immediately, and forcing must not change the answer.
void TestEmuContainer::repositionIsNeverStale() {
    const auto runtime = start(QStringLiteral(
        "local a, b = newRow(), newRow()\n"
        "list:PushBack(a)\n"
        "local firstY = a:GetRealRect().y1\n"      // reads the layout in between
        "list:PushBack(b)\n"
        "local secondY = b:GetRealRect().y1\n"
        "assert(secondY - firstY == 22, 'the second push was not seen')\n"
        "list:ForceReposition()\n"
        "assert(b:GetRealRect().y1 == secondY, 'forcing moved something')\n"
        "list:ForceReposition(true)\n"
        "assert(b:GetRealRect().y1 == secondY, 'the force flag moved something')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The deprecated alias the pooled-row backends still call -- and they call it
// on a panel, not on a form, which is where the stub wall had it.
void TestEmuContainer::createWidgetByDescIsAnAliasForCreateChild() {
    const auto runtime = start(QStringLiteral(
        "assert(type(host.CreateWidgetByDesc) == 'function', 'not a method of a panel')\n"
        "local row = host:CreateWidgetByDesc(rowDesc)\n"
        "assert(row and row:IsValid(), 'nothing was created')\n"
        "assert(row:GetParent():GetName() == 'Host', 'not a child of the caller')\n"
        // ... and it is then eligible for a container, which is what it is for.
        "list:PushBack(row)\n"
        "assert(list:At(1):IsEqual(row), 'could not be pushed')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The client's own WidgetFactory opens with mainForm:GetFactoryCache() and
// parks widgets in it with AddChild, so an addon that vendored it dies at load
// without one. What is parked stops being drawn without being destroyed.
void TestEmuContainer::theFactoryCacheIsOnePerRunAndOffTheCanvas() {
    const auto runtime = start(QStringLiteral(
        "local cache = mainForm:GetFactoryCache()\n"
        "local again = mainForm:GetFactoryCache()\n"
        "assert(cache:GetId() == again:GetId() and cache:GetInstanceId() == "
        "again:GetInstanceId())\n"
        "assert(not cache:IsEqual(cache) and not cache:IsEqual(again) and cache ~= again)\n"
        "assert(not common.IsWidget(cache) and apitype(cache) == 'FactoryCacheSafe')\n"
        "assert(cache.Show == nil and cache.DestroyWidget == nil and cache:IsValid())\n"
        "assert(cache:GetName() == '__WidgetCache', 'wrong name')\n"
        "assert(cache:GetParent() == nil, 'the cache hangs on something')\n"
        "local row = newRow()\n"
        "assert(row:GetRealRect().y ~= 0, 'the row was not on the canvas to begin with')\n"
        "cache:AddChild(row)\n"
        "local parked = row:GetRealRect()\n"
        "assert(parked.x1 == 0 and parked.y1 == 0 and parked.x == 0 and parked.y == 0,\n"
        "       'a parked widget is still laid out')\n"
        "assert(row:IsValid(), 'parking destroyed it')\n"
        // The cache is not part of the tree a script walks.
        "assert(mainForm:GetChildUnchecked('__WidgetCache', true) == nil, 'in the tree')\n"
        // And a widget built straight into the cache is off-canvas too.
        "local fresh = cache:CreateChildByDesc(rowDesc)\n"
        "assert(fresh:IsValid() and fresh:GetRealRect().y == 0, 'drawn from the cache')\n"
        "local detached = cache:CreateChildByDesc(rowDesc, true, true)\n"
        "assert(detached:GetParent() == nil and fresh:GetParent():GetId() == cache:GetId())\n"
        "host:AddChild(detached)\n"
        "list:PushBack(detached)\n"
        "assert(list:PopFront():GetParent():GetId() == cache:GetId(), 'the cache remains the "
        "owner')\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));
}

// The editor's canvas does not use the run's own layout: it lays the sandbox
// graph out itself and asks the run what its containers hold, through
// AddonRuntime::containerHook. Nothing else in this suite goes down that path,
// and a hook that never arrives looks exactly like a container that is empty --
// the elements pile up wherever their own placement puts them, which is what a
// list template makes look almost right.
void TestEmuContainer::theCanvasHookShowsTheSameListTheRunDoes() {
    auto runtime = start(QStringLiteral(
        "local a, b, c = newRow(), newRow(), newRow()\n"
        "a:SetName('RowA') b:SetName('RowB') c:SetName('RowC')\n"
        "list:PushBack(a) list:PushBack(b) list:PushBack(c)\n"));
    QVERIFY2(m_lastError.isEmpty(), qPrintable(m_lastError));

    const model::Widget* const form = runtime->sandboxForm();
    QVERIFY(form != nullptr);
    const render::LayoutOptions options{.run = {.containerState = runtime->containerHook()}};
    const render::Layout laid = render::layoutWidget(*form, 1920.0F, 1080.0F, options);

    const auto rectOf = [&laid](const model::Widget* widget) {
        for (const render::Pick& pick : laid.picks)
            if (pick.widget == widget)
                return pick.rect;
        return render::Rect{.x = -1, .y = -1, .w = -1, .h = -1};
    };
    // Same numbers the run reports through GetRealRect: 20-tall rows, a 2 gap,
    // inside a container at (500, 0).
    for (const auto& [name, y] : std::initializer_list<std::pair<const char*, float>>{
             {"RowA", 0.0F}, {"RowB", 22.0F}, {"RowC", 44.0F}}) {
        const model::Widget* const row = sandboxWidget(*runtime, name);
        QVERIFY2(row != nullptr, name);
        QCOMPARE(rectOf(row).y, y);
        QCOMPARE(rectOf(row).x, 500.0F);
    }

    // Without the hook the canvas is the editor's: every element falls back to
    // its own placement and they land on top of each other. This is the failure
    // the case exists to tell apart from success.
    const render::Layout bare = render::layoutWidget(*form, 1920.0F, 1080.0F, {});
    const auto bareRect = [&bare](const model::Widget* widget) {
        for (const render::Pick& pick : bare.picks)
            if (pick.widget == widget)
                return pick.rect;
        return render::Rect{.x = -1, .y = -1, .w = -1, .h = -1};
    };
    QCOMPARE(bareRect(sandboxWidget(*runtime, "RowA")).y,
             bareRect(sandboxWidget(*runtime, "RowC")).y);
}

} // namespace

QTEST_MAIN(TestEmuContainer)
#include "test_emu_container.moc"
