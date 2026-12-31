// Reactions: the click, the cursor and the keyboard bind, resolved from what
// the graph declares and dispatched to the handlers a script registered. No
// client scripts and no corpus here -- the addon subscribes through
// common.RegisterReactionHandler directly, so every assertion is about our own
// layer.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QtTest/QtTest>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/dnd.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/reaction_bus.h"
#include "emu/reaction_map.h"
#include "emu/spell_input.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/layout.h"
#include "support/addon_rig.h"
#include "support/widget_build.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::ReactionTrigger;
using testsupport::axis;
using testsupport::logOf;

namespace {

// The window every case runs in. Small and square so the expected rectangles
// below are obvious rather than derived.
constexpr float kScreenW = 800.0F;
constexpr float kScreenH = 600.0F;

} // namespace

namespace {

class TestEmuReaction : public QObject {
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

    void clickOnAButtonSendsTheReactionItDeclares();
    void middleClickSurvivesReplay();
    void onlyTheMouseHandlerCanClearItsActivePanel();
    void savedPanelsRestoreTheirSlots_data();
    void savedPanelsRestoreTheirSlots();
    void aSavedPanelSurvivesARestart();
    void clickOffAnyReactionIsIgnored();
    void aClickClimbsToTheAncestorThatDeclaresTheReaction();
    void hiddenWidgetsTakeNoInput();
    void aHiddenWidgetStillHasARect();
    void aHoverEndsWhenTheWidgetGoesAway();
    void theDockHoldsAHoverAndLetsGo();
    void pointingReportsEnteringAndLeavingOnce();
    void mouseButtonsRefreshPointingOnReturnToTheCanvas();
    void forcePointingReachesWidgetsThatTakeNoClicks();
    void reactionsAreInheritedFromAPrototype();
    void bindsGoToTheWidgetThatDeclaresThem();
    void aBindReplaysOneToggle();
    void pushingBindsFollowTheActiveVariant();
    void pushingBindsNeedAnAvailableButton();
    void boundKeysFollowFocusRebindingAndReplay();
    void spellInputPolicy_data();
    void spellInputPolicy();
    void nestedCallbacksDoNotInheritSpellInput();
    void declaredReactionsListWhatTheGraphCarries();
    void theExerciserPokesEverythingTheGraphDeclares();
    void theExerciserSurvivesAHandlerThatDestroysItsWidget();
    void realRectFollowsAMove();
    void handlersAreIndependentOfEachOther();
    void tooltipRequestsAreRecorded();
    void addonTextsComeFromTheDeclaredGroups();
    void tabWalksTheRingAndTheFocusIsToldBothWays();
    void enterEscAndEditsGoToTheFieldThatHoldsTheKeyboard();

private:
    // Two edit fields and a hidden third beside the panel, each declaring the
    // reactions an edit field has. The box is first in the tab ring, the line
    // second, the hidden one would be third.
    void addEditFields() {
        auto* const line = keep(std::make_unique<model::WidgetEditLine>());
        line->Name = "Line";
        line->Placement.X = axis(300.0F, 100.0F);
        line->Placement.Y = axis(300.0F, 20.0F);
        line->ReactionEnter = "line_enter";
        line->ReactionEsc = "line_esc";
        line->ReactionChanged = "line_changed";
        line->reactionFocusChanged = "line_focus";
        line->TabOrder = 2;

        auto* const box = keep(std::make_unique<model::WidgetEditBox>());
        box->Name = "Box";
        box->Placement.X = axis(300.0F, 100.0F);
        box->Placement.Y = axis(330.0F, 40.0F);
        box->ReactionChanged = "box_changed";
        box->reactionFocusChanged = "box_focus";
        box->TabOrder = 1;

        auto* const hidden = keep(std::make_unique<model::WidgetEditLine>());
        hidden->Name = "Hidden";
        hidden->Placement.X = axis(300.0F, 100.0F);
        hidden->Placement.Y = axis(380.0F, 20.0F);
        hidden->Visible = false;
        hidden->TabOrder = 3;

        for (model::Widget* const field : {static_cast<model::Widget*>(line),
                                           static_cast<model::Widget*>(box),
                                           static_cast<model::Widget*>(hidden)})
            m_form->Children.push_back(model::Ref<model::Widget>{.target = field, .href = {}});
    }
    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    model::UIAddon* m_addon = nullptr;
    model::WidgetForm* m_form = nullptr;
    model::WidgetPanel* m_panel = nullptr;
    model::WidgetButton* m_button = nullptr;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source) {
        return testsupport::startAddon(*m_addon,
                                       {.screenWidth = kScreenW, .screenHeight = kScreenH},
                                       source, m_error, "setup");
    }

    // Subscribes to `reaction` and logs the fields of every params table it
    // receives, which is what the assertions read back.
    [[nodiscard]] static QString subscribe(const char* reaction) {
        return QStringLiteral(
                   "common.RegisterReactionHandler(function(params)\n"
                   "  LogInfo(string.format('%s|%s|%s|%d|%d|%d', params.name,\n"
                   "    params.sender, tostring(params.active), params.x, params.y,\n"
                   "    params.count))\n"
                   "end, '%1')\n")
            .arg(QString::fromUtf8(reaction));
    }

    QString m_error;
};

void TestEmuReaction::init() {
    m_keep.clear();
    // MainForm (whole screen) -> Panel at 100,100 200x100 -> Button at +10,+10
    // 50x20, so the button's absolute box is 110,110 .. 160,130.
    m_button = keep(std::make_unique<model::WidgetButton>());
    m_button->Name = "Button";
    m_button->Placement.X = axis(10.0F, 50.0F);
    m_button->Placement.Y = axis(10.0F, 20.0F);
    m_button->Variants.push_back(model::WidgetButtonVariant{.Reaction = "button_click",
                                                            .ReactionRightClick = "button_rmb"});

    m_panel = keep(std::make_unique<model::WidgetPanel>());
    m_panel->Name = "Panel";
    m_panel->Placement.X = axis(100.0F, 200.0F);
    m_panel->Placement.Y = axis(100.0F, 100.0F);
    m_panel->reactionOnPointing = "panel_over";
    m_panel->Children.push_back(model::Ref<model::Widget>{.target = m_button, .href = {}});

    m_form = keep(std::make_unique<model::WidgetForm>());
    m_form->Name = "MainForm";
    m_form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
    m_form->bindSections.push_back(
        model::WidgetBindSection{.bindSection = "mission_usermods",
                                 .bindedReactions = {"usermods_01"}});
    m_form->Children.push_back(model::Ref<model::Widget>{.target = m_panel, .href = {}});

    m_addon = keep(std::make_unique<model::UIAddon>());
    m_addon->Name = "ReactionAddon";
    m_addon->Form.target = m_form;
}

void TestEmuReaction::clickOnAButtonSendsTheReactionItDeclares() {
    const auto runtime = start(subscribe("button_click"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    QVERIFY(runtime->click(120.0F, 115.0F));
    // One notification per click, carrying the widget's name and the point.
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("button_click|Button|true|120|115|0")}));

    // The right button is a different declaration entirely.
    const auto rmb = start(subscribe("button_rmb"));
    QVERIFY(rmb->click(120.0F, 115.0F, AddonRuntime::MouseButton::Right));
    QCOMPARE(logOf(*rmb), QStringList({QStringLiteral("button_rmb|Button|true|120|115|0")}));
}

void TestEmuReaction::middleClickSurvivesReplay() {
    m_button->Variants.front().reactionWheelClick = "button_mmb";
    const auto registration = subscribe("button_mmb") + subscribe("button_click");
    const auto recorded = start(registration);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(recorded->click(120.0F, 115.0F, AddonRuntime::MouseButton::Middle));
    QCOMPARE(logOf(*recorded), QStringList{QStringLiteral("button_mmb|Button|true|120|115|0")});
    const auto journal = emu::InputJournal::fromText(recorded->journal().toText());
    QVERIFY(journal.has_value());
    const auto replayed = start(registration);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    replayed->replay(*journal);
    QCOMPARE(logOf(*recorded), logOf(*replayed));
}

void TestEmuReaction::onlyTheMouseHandlerCanClearItsActivePanel() {
    auto fixture = emu::WorldFixture::builtin();
    QVERIFY(!fixture.actions.empty());
    fixture.actions.push_back(fixture.actions.front()); // A duplicate slot from an addon fixture.
    const auto runtime = testsupport::startAddon(
        *m_addon, {.screenWidth = kScreenW, .screenHeight = kScreenH, .world = std::move(fixture)},
        QStringLiteral(R"(
            local class = avatar.GetClass()
            local spare = avatar.SaveActionPanel(class, 1)
            local spell = avatar.GetSpellBook()[1]
            assert(type(spare) == 'string' and avatar.GetActiveBuild() == 0)
            local function replace()
                avatar.ClearActionPanel()
                avatar.LoadActionPanel(class, 0, spare)
            end
            replace()
            assert(spellLib.GetObjectSpell(avatar.GetActionInfo(0).id) == spell, 'loading script replaced a panel')
            common.RegisterReactionHandler(replace, 'panel_over')
            avatar.SetActiveBuild(1)
            assert(spellLib.GetObjectSpell(avatar.GetActionInfo(0).id) ~= spell)
            avatar.BindSpellToActionPanel(spell, 9)
            local edited = avatar.SaveActionPanel(class, 1)
            assert(edited ~= spare)
            avatar.SetActiveBuild(0)
            local n, nested = 0, false
            common.RegisterEventHandler(function()
                n = n + 1
                if not nested and not object.IsInCombat(avatar.GetId()) then
                    nested = true
                    replace()
                end
            end, 'EVENT_ACTION_PANEL_CHANGED')
            common.RegisterReactionHandler(function()
                assert(spellLib.GetObjectSpell(avatar.GetActionInfo(0).id) == spell)
                local fighting = object.IsInCombat(avatar.GetId())
                avatar.BindSpellToActionPanel(spell, 7)
                if fighting then
                    avatar.BindItemToActionPanel(avatar.GetInventoryItemId(0), 8)
                    avatar.UnBindFromActionPanel(0)
                    avatar.SwapActionsInActionPanel(0, 2)
                    replace()
                    assert(n == 0 and spellLib.GetObjectSpell(avatar.GetActionInfo(0).id) == spell)
                    assert(not avatar.GetActionInfo(2) and not avatar.GetActionInfo(7) and not avatar.GetActionInfo(8))
                    local emote, horse = avatar.GetEmotes()[1], mount.GetMounts()[0]
                    local skin = mount.GetMountSkins(horse)[1]
                    avatar.BindEmoteToActionPanel(emote, 10)
                    avatar.BindMountToActionPanel(horse, 11)
                    avatar.BindMountSkinToActionPanel(skin, 12)
                    avatar.BindMountMetamorphToActionPanel(13)
                    assert(avatar.GetActionInfo(10).id == emote and avatar.GetActionInfo(11).id == horse)
                    assert(avatar.GetActionInfo(12).id == skin and avatar.GetActionInfo(13).id == mount.GetMetamorph())
                    LogInfo('combat')
                else
                    assert(spellLib.GetObjectSpell(avatar.GetActionInfo(7).id) == spell)
                    local before = n
                    avatar.ClearActionPanel()
                    avatar.ClearActionPanel()
                    assert(n == before + 1)
                    for i = 0, avatar.GetMaxActionCount() - 1 do assert(avatar.GetActionInfo(i) == nil) end
                    assert(avatar.SaveActionPanel(class, 0) == nil)
                    avatar.SetActiveBuild(1)
                    assert(spellLib.GetObjectSpell(avatar.GetActionInfo(9).id) == spell and avatar.SaveActionPanel(class, 1) == edited)
                    LogInfo('clear')
                end
            end, 'button_click')
        )"),
        m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->moveCursor(120.0F, 115.0F);
    auto& world = *runtime->world();
    world.despawn(world.roster().avatarId());
    QVERIFY(world.roster().exists(world.roster().avatarId()));
    world.setCombat(emu::WorldHost::CombatState::Fighting);
    QVERIFY(runtime->click(120.0F, 115.0F));
    world.setCombat(emu::WorldHost::CombatState::Idle);
    QVERIFY(runtime->click(120.0F, 115.0F));
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"combat", "clear"}));
}

void TestEmuReaction::savedPanelsRestoreTheirSlots_data() {
    QTest::addColumn<QString>("className");
    QTest::newRow("string") << QStringLiteral("WARRIOR");
    QTest::newRow("table") << QStringLiteral("WARLOCK");
}

void TestEmuReaction::savedPanelsRestoreTheirSlots() {
    QFETCH(const QString, className);
    auto fixture = emu::WorldFixture::builtin();
    fixture.avatar.className = className;
    const auto runtime = testsupport::startAddon(
        *m_addon, {.screenWidth = kScreenW, .screenHeight = kScreenH, .world = std::move(fixture)},
        QStringLiteral(R"(
            local class, spell = avatar.GetClass(), avatar.GetSpellBook()[2]
            local item, emote = avatar.GetInventoryItemId(0), avatar.GetEmotes()[2]
            local horse = mount.GetMounts()[1]
            local skin = mount.GetMountSkins(mount.GetMounts()[0])[1]
            local meta = mount.GetMetamorph()
            local pristine = avatar.SaveActionPanel(class, 0)
            assert(avatar.SaveActionPanel(class, 9) == nil)
            avatar.BindSpellToActionPanel(spell, 3)
            avatar.BindItemToActionPanel(item, 4)
            avatar.BindEmoteToActionPanel(emote, 6)
            avatar.BindMountToActionPanel(horse, 7)
            avatar.BindMountSkinToActionPanel(skin, 8)
            avatar.BindMountMetamorphToActionPanel(9)
            local saved = avatar.SaveActionPanel(class, 0)
            local warlock = class == 'WARLOCK'
            assert(type(saved) == (warlock and 'table' or 'string'))
            for slot = 3, 9 do avatar.UnBindFromActionPanel(slot) end
            common.RegisterReactionHandler(function()
                local function load(data) avatar.LoadActionPanel(class, 0, data) end
                local token = warlock and saved[1] or saved
                local bad = token:sub(1, -2) .. (token:sub(-1) == 'a' and 'b' or 'a')
                load(warlock and {bad} or bad)
                load(warlock and {token .. '\0x'} or token .. '\0x')
                local oversized = string.rep('x', 8192)
                load(warlock and {oversized} or oversized)
                load(warlock and token or {token})
                load(42)
                if warlock then
                    local cyclic = {token}; cyclic.extra = cyclic
                    load(cyclic)
                    load(setmetatable({}, {__index = function() error('metamethod invoked') end}))
                end
                assert(not avatar.GetActionInfo(3), 'malformed input changed slots')
                avatar.LoadActionPanel(class, 9, saved)
                assert(not avatar.GetActionInfo(3), 'inactive build changed the active slots')
                local copy = avatar.SaveActionPanel(class, 9)
                if warlock then saved[1] = 'modified after load' end
                load(copy)
                local function check(slot, kind, id)
                    local info = avatar.GetActionInfo(slot)
                    assert(type(kind) == 'number' and info and info.type == kind and info.id == id,
                           'restored slot ' .. slot)
                end
                check(3, ACTION_TYPE_SPELL, spellLib.GetDescription(spell).objectId)
                check(4, ACTION_TYPE_ITEM, item)
                check(6, ACTION_TYPE_EMOTE, emote)
                check(7, ACTION_TYPE_MOUNT, horse)
                check(8, ACTION_TYPE_MOUNTSKIN, skin)
                check(9, ACTION_TYPE_MOUNT_METAMORPH, meta)
                load(pristine)
                check(5, ACTION_TYPE_ITEM, item)
                assert(not avatar.GetActionInfo(3) and not avatar.GetActionInfo(9))
                LogInfo('restored')
            end, 'button_click')
        )"),
        m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime->click(120.0F, 115.0F));
    QCOMPARE(testsupport::saidByTheAddon(*runtime), QStringList({"restored"}));
}

void TestEmuReaction::aSavedPanelSurvivesARestart() {
    auto fixture = emu::WorldFixture::fromJson(R"({
        "avatar":{"className":"WARRIOR"}, "spells":[{"sysName":"Spark"}],
        "emotes":[{"sysName":"Wave"}],
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2,"filled":[
            {"slot":0,"item":{"sysName":"Potion","resourceId":"Healing","count":2}},
            {"slot":1,"item":{"sysName":"Potion","resourceId":"Healing","count":4,"kinds":{"usable":true}}}
        ]}]
    })");
    QVERIFY(fixture.has_value());
    const auto run = [this](const emu::WorldFixture& world, const QString& source) {
        return testsupport::startAddon(
            *m_addon, {.screenWidth = kScreenW, .screenHeight = kScreenH, .world = world}, source,
            m_error);
    };
    const auto save = QStringLiteral(R"(
        avatar.BindSpellToActionPanel(avatar.GetSpellBook()[1], 1)
        avatar.BindItemToActionPanel(avatar.GetInventoryItemId(1), 7)
        LogInfo(avatar.SaveActionPanel(avatar.GetClass(), 0))
    )");
    QString stored;
    {
        const auto writer = run(*fixture, save);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        const auto messages = testsupport::saidByTheAddon(*writer);
        QCOMPARE(messages.size(), 1);
        stored = messages.front();
        QVERIFY(stored.startsWith(QStringLiteral("aoui:panel:2:")));
    } // Neither the VM nor the original world's id table survives.
    {
        const auto replay = run(*fixture, save);
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        QCOMPARE(testsupport::saidByTheAddon(*replay), QStringList{stored});
    }
    const auto checkLoad = [&](const emu::WorldFixture& world, const QString& payload,
                               const QString& expected, const QString& setup = {}) {
        const auto reader = run(world, setup + QStringLiteral(R"(
            local emote = avatar.GetEmotes()[1]
            avatar.BindEmoteToActionPanel(emote, 0)
            local n = 0
            common.RegisterEventHandler(function() n = n + 1 end, 'EVENT_ACTION_PANEL_CHANGED')
            common.RegisterReactionHandler(function()
                avatar.LoadActionPanel(avatar.GetClass(), 0, savedFromDisk)
                if avatar.GetActionInfo(0) then
                    assert(avatar.GetActionInfo(0).id == emote and n == 0)
                    assert(not avatar.GetActionInfo(1) and not avatar.GetActionInfo(7))
                    LogInfo('refused')
                else
                    assert(n == 1 and spellLib.GetObjectSpell(avatar.GetActionInfo(1).id) == avatar.GetSpellBook()[1])
                    assert(avatar.GetActionInfo(7).id == avatar.GetInventoryItemId(1))
                    LogInfo(avatar.SaveActionPanel(avatar.GetClass(), 0))
                end
            end, 'button_click')
        )"));
        QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
        reader->vm().declareGlobal("savedFromDisk",
                                   [&payload](lua_State* L) { emu::pushLuaText(L, payload); });
        QVERIFY(reader->click(120.0F, 115.0F));
        QCOMPARE(testsupport::saidByTheAddon(*reader), QStringList{expected});
    };
    checkLoad(*fixture, stored, stored);
    auto reordered = *fixture;
    auto& stacks = reordered.containers.front().filled;
    std::ranges::reverse(stacks); // Same bag slots, opposite native ItemIds.
    checkLoad(reordered, stored, stored);
    const auto refused = QStringLiteral("refused");
    // The old object index and resource both still exist; slot 1 now describes
    // a different stack. Even the valid first record must not be installed.
    auto replaced = *fixture;
    replaced.containers.front().filled.back().second.count = 2;
    checkLoad(replaced, stored, refused);
    auto missing = *fixture;
    missing.spells.front().sysName = QStringLiteral("Other");
    checkLoad(missing, stored, refused);
    checkLoad(*fixture, stored, refused,
              QStringLiteral("local spent = avatar.GetInventoryItemId(1)\n"
                             "for i = 1, 4 do avatar.UseItem(spent) end\n"
                             "assert(avatar.GetInventoryItemId(1) == nil)\n"));

    const auto corrupt = stored.sliced(0, stored.size() - 1) +
                         (stored.endsWith(QLatin1Char('0')) ? QLatin1Char('1') : QLatin1Char('0'));
    checkLoad(*fixture, corrupt, refused);

    // A checksum can be recomputed. Correctly checksummed invalid records still
    // have to pass slot, uniqueness, and current-world typed identity checks.
    const QByteArray prefix = "aoui:panel:2:";
    const auto body =
        QByteArray::fromHex(stored.sliced(stored.lastIndexOf(QLatin1Char(':')) + 1).toLatin1());
    constexpr qsizetype kRow = 33; // slot + SHA-256 identity
    QCOMPARE(body.size(), 2 * kRow);
    const auto checkRecords = [&](const QByteArray& rows) {
        const auto hex = rows.toHex();
        const auto digest =
            QCryptographicHash::hash(prefix + "WARRIOR:" + hex, QCryptographicHash::Sha256);
        checkLoad(*fixture, QString::fromLatin1(prefix + digest.toHex() + ':' + hex), refused);
    };
    checkRecords(body.first(kRow) + body.first(kRow)); // duplicate slot
    checkRecords(body.first(kRow) + static_cast<char>(60) +
                 body.last(kRow - 1));                               // one past the panel
    checkRecords(body.first(kRow + 1) + QByteArray(kRow - 1, '\0')); // unknown identity
}

void TestEmuReaction::clickOffAnyReactionIsIgnored() {
    const auto runtime = start(subscribe("button_click"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Inside the panel but outside the button: the panel declares no click.
    QVERIFY(!runtime->click(250.0F, 180.0F));
    QVERIFY(logOf(*runtime).isEmpty());
}

void TestEmuReaction::aClickClimbsToTheAncestorThatDeclaresTheReaction() {
    // A label lying over the button, transparent to input as such children are:
    // the click belongs to the button underneath it.
    auto* const label = keep(std::make_unique<model::WidgetTextView>());
    label->Name = "Label";
    label->TransparentInput = true;
    label->Placement.X = axis(0.0F, 50.0F);
    label->Placement.Y = axis(0.0F, 20.0F);
    m_button->Children.push_back(model::Ref<model::Widget>{.target = label, .href = {}});

    const auto runtime = start(subscribe("button_click"));
    QVERIFY(runtime->click(120.0F, 115.0F));
    QCOMPARE(logOf(*runtime).size(), 1);
    QVERIFY(logOf(*runtime).front().startsWith(QStringLiteral("button_click|Button")));
}

void TestEmuReaction::hiddenWidgetsTakeNoInput() {
    // A run does not DRAW a hidden window (the canvas asks for that through
    // LayoutOptions::VisibilityPolicy) and the player could not click one, so
    // neither can a run. Two different questions, and this is the input half.
    m_panel->Visible = false;
    const auto runtime = start(subscribe("button_click"));
    QVERIFY(!runtime->click(120.0F, 115.0F));
    QVERIFY(logOf(*runtime).isEmpty());

    // Shown from script, it answers again -- and the layout notices without
    // being told to invalidate.
    const QByteArray show = "mainForm:GetChildChecked('Panel', true):Show(true)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(show), "show"));
    QVERIFY(runtime->click(120.0F, 115.0F));
    QCOMPARE(logOf(*runtime).size(), 1);
}

void TestEmuReaction::aHiddenWidgetStillHasARect() {
    // The other half, and the reason the run's own layout does NOT honour
    // visibility: placing a window while it is hidden and showing it afterwards
    // is the ordinary way to do it, and GetRealRect / EnsureVisible / a drag all
    // read that rectangle. "Not on screen" and "has no geometry" are different
    // claims, and only the first one is true here.
    m_panel->Visible = false;
    const auto runtime = start(subscribe("button_click"));
    // The run works on its own copy of the graph, so the question has to be
    // asked of the sandbox widget, not the document one.
    const model::Widget* const panel = [&runtime] {
        for (model::Widget* child :
             emu::WidgetRegistry::childrenOf(*runtime->sandboxForm()))
            if (child->Name == "Panel")
                return child;
        return static_cast<model::Widget*>(nullptr);
    }();
    QVERIFY(panel != nullptr);
    const std::optional<render::Rect> hidden = runtime->layout().rectOf(*panel);
    QVERIFY(hidden.has_value());
    QCOMPARE_GT(hidden->w, 0.0F);
    QVERIFY(!runtime->layout().isShown(*panel));
}

void TestEmuReaction::pointingReportsEnteringAndLeavingOnce() {
    const auto runtime = start(subscribe("panel_over"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->moveCursor(250.0F, 180.0F); // into the panel
    runtime->moveCursor(260.0F, 185.0F); // still inside: no second entry
    runtime->moveCursor(10.0F, 10.0F);   // out again
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("panel_over|Panel|true|250|180|1"),
                                           QStringLiteral("panel_over|Panel|false|10|10|1")}));

    // Leaving the canvas altogether ends the hover too.
    const auto second = start(subscribe("panel_over"));
    second->moveCursor(250.0F, 180.0F);
    second->clearCursor();
    QCOMPARE(logOf(*second).size(), 2);
    QVERIFY(logOf(*second).back().contains(QStringLiteral("|false|")));
}

void TestEmuReaction::mouseButtonsRefreshPointingOnReturnToTheCanvas() {
    const auto runtime = start(subscribe("panel_over"));
    QVERIFY2(runtime, qPrintable(m_error));
    constexpr float x = 250.0F;
    constexpr float y = 180.0F;

    runtime->moveCursor(x, y, emu::CursorOutside::Yes);
    runtime->release(x, y);
    runtime->moveCursor(x, y, emu::CursorOutside::Yes);
    // The panel has no click reaction, but it still receives pointing.
    QVERIFY(!runtime->press(x, y));
    runtime->release(x, y, AddonRuntime::MouseButton::Left, 0, emu::CursorOutside::Yes);

    const QString enter = QStringLiteral("panel_over|Panel|true|250|180|1");
    const QString leave = QStringLiteral("panel_over|Panel|false|250|180|1");
    const QStringList expected{enter, leave, enter, leave};
    QCOMPARE(logOf(*runtime), expected);
}

void TestEmuReaction::aHoverEndsWhenTheWidgetGoesAway() {
    // The engine re-picks what is under the cursor every frame, so a widget the
    // addon hides while the mouse is standing still is left, not held forever.
    // This is the tooltip that would not go away.
    const auto runtime = start(subscribe("panel_over"));
    runtime->moveCursor(250.0F, 180.0F);
    QCOMPARE(logOf(*runtime).size(), 1);

    const QByteArray hide = "mainForm:GetChildChecked('Panel', true):Show(false)\n";
    QVERIFY(runtime->vm().run(std::span<const char>(hide), "hide"));
    runtime->step(33);
    QCOMPARE(logOf(*runtime).size(), 2);
    QVERIFY(logOf(*runtime).back().startsWith(QStringLiteral("panel_over|Panel|false|")));

    // And it is reported once: the frame after does not repeat it.
    runtime->step(33);
    QCOMPARE(logOf(*runtime).size(), 2);

    // A widget destroyed under the cursor hears nothing -- the engine does not
    // notify what is gone -- but the run must not go on believing it is hovered
    // either, or showing it again would skip the entering half.
    const auto second = start(subscribe("panel_over"));
    second->moveCursor(250.0F, 180.0F);
    QCOMPARE(logOf(*second).size(), 1);
    const QByteArray kill = "mainForm:GetChildChecked('Panel', true):DestroyWidget()\n";
    QVERIFY(second->vm().run(std::span<const char>(kill), "kill"));
    second->step(33);
    QCOMPARE(logOf(*second).size(), 1);
    second->moveCursor(10.0F, 10.0F); // nothing left to leave
    QCOMPARE(logOf(*second).size(), 1);
}

void TestEmuReaction::theDockHoldsAHoverAndLetsGo() {
    // The reaction list exists to reach a reaction without hunting for the
    // pixel, and a hover is a pair: it is held until it is let go, rather than
    // sending the entering half and abandoning the addon mid-hover.
    const auto runtime = start(subscribe("panel_over"));
    const std::vector<emu::DeclaredReaction> declared = runtime->declaredReactions();
    const auto pointing = std::ranges::find_if(declared, [](const emu::DeclaredReaction& r) {
        return r.trigger == emu::ReactionTrigger::Pointing;
    });
    QCOMPARE_NE(pointing, declared.end());

    QCOMPARE(runtime->togglePointing(*pointing), emu::AddonRuntime::PointingHold::Entered);
    QVERIFY(runtime->isPointingHeld(*pointing->widget));
    QCOMPARE(logOf(*runtime).size(), 1);
    QVERIFY(logOf(*runtime).back().contains(QStringLiteral("|true|")));

    // A running addon changes its graph constantly; the hold survives that, or
    // it would be gone before anyone could look at what it opened.
    runtime->step(33);
    runtime->step(33);
    QCOMPARE(logOf(*runtime).size(), 1);

    QCOMPARE(runtime->togglePointing(*pointing), emu::AddonRuntime::PointingHold::Left);
    QVERIFY(!runtime->isPointingHeld(*pointing->widget));
    QCOMPARE(logOf(*runtime).size(), 2);
    QVERIFY(logOf(*runtime).back().contains(QStringLiteral("|false|")));

    // And a real cursor takes a held hover away: moving the mouse is the person
    // saying they are done looking at it.
    const auto second = start(subscribe("panel_over"));
    const std::vector<emu::DeclaredReaction> again = second->declaredReactions();
    const auto secondPointing = std::ranges::find_if(again, [](const emu::DeclaredReaction& r) {
        return r.trigger == emu::ReactionTrigger::Pointing;
    });
    QCOMPARE_NE(secondPointing, again.end());
    QCOMPARE(second->togglePointing(*secondPointing),
             emu::AddonRuntime::PointingHold::Entered);
    second->moveCursor(10.0F, 10.0F); // nowhere near the panel
    QCOMPARE(logOf(*second).size(), 2);
    QVERIFY(logOf(*second).back().contains(QStringLiteral("|false|")));
}

void TestEmuReaction::forcePointingReachesWidgetsThatTakeNoClicks() {
    // forceReactionOnPointing is the documented way to be told about the cursor
    // even where the widget passes clicks through.
    auto* const glass = keep(std::make_unique<model::WidgetPanel>());
    glass->Name = "Glass";
    glass->TransparentInput = true;
    glass->forceReactionOnPointing = "glass_over";
    glass->Placement.X = axis(0.0F, 200.0F);
    glass->Placement.Y = axis(0.0F, 100.0F);
    m_panel->Children.push_back(model::Ref<model::Widget>{.target = glass, .href = {}});

    const auto runtime = start(subscribe("glass_over"));
    runtime->moveCursor(250.0F, 180.0F);
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("glass_over|Glass|true|250|180|1")}));
}

void TestEmuReaction::reactionsAreInheritedFromAPrototype() {
    // A button that declares no variants of its own answers with its
    // prototype's, exactly as the renderer draws the prototype's layers.
    auto* const prototype = keep(std::make_unique<model::WidgetButton>());
    prototype->Name = "ButtonRegular";
    prototype->Header.isPrototype = true;
    prototype->Variants.push_back(model::WidgetButtonVariant{.Reaction = "proto_click"});

    m_button->Variants.clear();
    m_button->Header.Prototype.target = prototype;

    const auto runtime = start(subscribe("proto_click"));
    QVERIFY(runtime->click(120.0F, 115.0F));
    QCOMPARE(logOf(*runtime).size(), 1);
    QVERIFY(logOf(*runtime).front().startsWith(QStringLiteral("proto_click|Button")));
}

void TestEmuReaction::bindsGoToTheWidgetThatDeclaresThem() {
    const auto runtime = start(subscribe("usermods_01"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // A bind has no cursor position: it is sent to the widget whose bind
    // section carries it, once per press.
    QVERIFY(runtime->pressBind("usermods_01"));
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("usermods_01|MainForm|true|0|0|1")}));
    QVERIFY(!runtime->pressBind("usermods_99"));
    QCOMPARE(logOf(*runtime).size(), 1);
}

void TestEmuReaction::aBindReplaysOneToggle() {
    const auto setup = QStringLiteral(R"lua(
        local panel = mainForm:GetChildChecked('Panel', true)
        panel:Show(false)
        common.RegisterReactionHandler(function(p)
            assert(p.widget == mainForm and p.sender == 'MainForm')
            panel:Show(not panel:IsVisible())
            LogInfo(panel:IsVisible() and 'open' or 'closed')
        end, 'usermods_01')
    )lua");
    const auto run = start(setup);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("usermods_01"));
    QCOMPARE(logOf(*run), QStringList{QStringLiteral("open")});
    const auto text = run->journal().toText();
    const auto journal = emu::InputJournal::fromText(text);
    QVERIFY(journal);
    QCOMPARE(journal->entries().size(), std::size_t{1});
    QCOMPARE(journal->entries().front().verb, emu::InputEntry::Verb::Bind);
    const auto replay = start(setup);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(logOf(*replay), logOf(*run));
    QCOMPARE(replay->journal().toText(), text);
    QVERIFY(replay->handlerErrors().empty());

    // A separate explicit reaction with the same name is a second input.
    for (const auto& reaction : run->declaredReactions())
        if (reaction.trigger == ReactionTrigger::Bind)
            run->sendReaction(reaction, {});
    QCOMPARE(run->journal().entries().back().verb, emu::InputEntry::Verb::Reaction);
    const auto both = start(setup);
    both->replay(run->journal());
    QCOMPARE(logOf(*both), QStringList({QStringLiteral("open"), QStringLiteral("closed")}));
}

void TestEmuReaction::pushingBindsFollowTheActiveVariant() {
    auto* const prototype = keep(std::make_unique<model::WidgetButton>());
    prototype->Header.isPrototype = true;
    prototype->pushingBindSections.push_back(
        {.bindSection = "mission_usermods", .bindedReactions = {"usermods_02", "usermods_03"}});
    prototype->Variants.push_back(model::WidgetButtonVariant{.Reaction = "first"});
    prototype->Variants.push_back(
        model::WidgetButtonVariant{.Reaction = "next", .ReactionOnUp = true});
    // Keep an actual XDB variant through the sandbox clone, with no left click.
    prototype->Variants.push_back(model::WidgetButtonVariant{.ReactionRightClick = "rightOnly"});
    m_button->Header.Prototype.target = prototype;
    m_button->Variants.clear();
    m_button->pushingBindSections.push_back(
        {.bindSection = "mission_usermods", .bindedReactions = {"usermods_01", "usermods_02"}});
    const auto run = start(subscribe("usermods_01") + subscribe("first") + subscribe("next"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The form's direct declaration wins. The prototype and instance each
    // declare usermods_02, but there must be just one row for that button.
    QVERIFY(run->pressBind("usermods_01"));
    QVERIFY(run->pressBind("usermods_02"));
    QVERIFY(
        !run->evaluate(QStringLiteral("mainForm:GetChildChecked('Button', true):SetVariant(1);")));
    const auto rows = run->declaredReactions();
    const auto copies = std::ranges::count(rows, std::string{"usermods_02"},
                                           &emu::DeclaredReaction::bindName);
    QCOMPARE(copies, 1);
    QVERIFY(std::ranges::any_of(rows, [](const auto& row) {
        return row.delivery == emu::BindDelivery::PushButton && row.bindName == "usermods_02" &&
               row.name == "next" && row.section == "mission_usermods";
    }));
    QVERIFY(run->pressBind("usermods_03"));
    const auto selectThird =
        run->evaluate(QStringLiteral("mainForm:GetChildChecked('Button', true):SetVariant(2);"));
    QVERIFY2(!selectThird, selectThird ? qPrintable(selectThird->message) : "");
    QVERIFY(!run->pressBind("usermods_02"));
    QCOMPARE(testsupport::saidByTheAddon(*run),
             QStringList({"usermods_01|MainForm|true|0|0|1", "first|Button|true|0|0|0",
                          "next|Button|true|0|0|0"}));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuReaction::pushingBindsNeedAnAvailableButton() {
    m_button->pushingBindSections.push_back(
        {.bindSection = "mission_usermods", .bindedReactions = {"usermods_02"}});
    const auto run = start(subscribe("button_click"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    for (const auto* widget : {"Button", "Panel"}) {
        for (const auto* method : {"Show", "Enable"}) {
            const auto operation =
                QStringLiteral("mainForm:GetChildChecked('%1', true):%2")
                    .arg(QString::fromLatin1(widget), QString::fromLatin1(method));
            QVERIFY(!run->evaluate(operation + QStringLiteral("(false);")));
            QVERIFY(!run->pressBind("usermods_02"));
            QVERIFY(!run->evaluate(operation + QStringLiteral("(true);")));
            QVERIFY(run->pressBind("usermods_02"));
        }
    }
    QVERIFY(!run->evaluate(
        QStringLiteral("mainForm:GetChildChecked('Button', true):DestroyWidget();")));
    QVERIFY(!run->pressBind("usermods_02"));
    QCOMPARE(testsupport::saidByTheAddon(*run).size(), 4);
}

void TestEmuReaction::boundKeysFollowFocusRebindingAndReplay() {
    using enum emu::InputEntry::KeyRepeat;
    addEditFields();
    m_button->pushingBindSections.push_back(
        {.bindSection = "mission_usermods", .bindedReactions = {"usermods_02"}});
    const auto world = emu::WorldFixture::fromJson(R"({
        "bindings":[{"sysName":"mission_usermods","binds":[
            {"sysName":"usermods_01","keys":["F7", "Return"]},
            {"sysName":"usermods_02","keys":["Ctrl+F8"]}
        ]}]
    })");
    QVERIFY(world);
    const auto setup = QStringLiteral(R"lua(
        local function report(p)
            LogInfo(p.sender .. '/' .. p.name .. '/' .. tostring(p.kbFlags))
        end
        common.RegisterReactionHandler(report, 'usermods_01')
        common.RegisterReactionHandler(report, 'button_click')
    )lua");
    const auto makeRun = [&] {
        return testsupport::startAddon(*m_addon, {.world = *world}, setup, m_error);
    };
    const auto run = makeRun();
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto key = QStringLiteral("Ctrl+F8");
    QVERIFY(run->claimsKeyStroke(key));
    QVERIFY(!run->claimsKeyStroke(QStringLiteral("Return")));
    run->pressKeyStroke(QStringLiteral("F7"), {}, First);
    run->pressKeyStroke(key, {}, First);
    run->pressKeyStroke(key, {}, Repeat);
    QVERIFY(run->pressBind("usermods_02"));
    QCOMPARE(
        testsupport::saidByTheAddon(*run),
        QStringList({"MainForm/usermods_01/0", "Button/button_click/4", "Button/button_click/0"}));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    QCOMPARE(journal->entries().size(), 4U);
    QCOMPARE(journal->entries().front().verb, emu::InputEntry::Verb::KeyStroke);
    QCOMPARE(journal->entries().back().verb, emu::InputEntry::Verb::Bind);
    const auto replay = makeRun();
    replay->replay(*journal);
    QCOMPARE(testsupport::saidByTheAddon(*replay), testsupport::saidByTheAddon(*run));
    QCOMPARE(replay->journal().toText(), journal->toText());

    QVERIFY(
        !run->evaluate(QStringLiteral("mainForm:GetChildChecked('Line', true):SetFocus(true);")));
    run->pressKeyStroke(key, {}, First);
    QVERIFY(!run->pressBind("usermods_02"));
    QVERIFY(
        !run->evaluate(QStringLiteral("mainForm:GetChildChecked('Line', true):SetFocus(false);")));
    auto& bindings = run->world()->services();
    QVERIFY(
        bindings.startRebind(QStringLiteral("mission_usermods"), QStringLiteral("usermods_02"), 0));
    run->pressKeyStroke(QStringLiteral("Return"), {}, First);
    QVERIFY(bindings.waitingRebind());
    run->pressKeyStroke(QStringLiteral("Shift+Tab"), {}, First);
    QVERIFY(bindings.waitingRebind());
    const auto replacement = QStringLiteral("Shift+F8");
    run->pressKeyStroke(replacement, {}, First);
    QVERIFY(bindings.applyRebind());
    run->pressKeyStroke(key, {}, First);
    QCOMPARE(testsupport::saidByTheAddon(*run).size(), 3);
    QVERIFY(run->claimsKeyStroke(replacement));
    run->pressKeyStroke(replacement, {}, First);
    QCOMPARE(testsupport::saidByTheAddon(*run).back(), QStringLiteral("Button/button_click/1"));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuReaction::spellInputPolicy_data() {
    QTest::addColumn<QString>("request");
    QTest::newRow("cast") << QStringLiteral("avatar.RunSpell(id)");
    QTest::newRow("point") << QStringLiteral("avatar.RunAESpell(id, {posX=1, posY=2, posZ=3})");
    QTest::newRow("prepare") << QStringLiteral("avatar.PrepareSpell(id)");
}

void TestEmuReaction::spellInputPolicy() {
    QFETCH(const QString, request);
    using enum emu::SeamOrigin;
    using enum emu::SpellInputDecision;
    using enum emu::SpellInputPolicy;
    m_button->pushingBindSections.push_back(
        {.bindSection = "mission_usermods", .bindedReactions = {"usermods_02"}});
    auto fixture = emu::WorldFixture::fromJson(R"({
        "avatar":{"pvpFlag":true, "mana":100, "maxMana":100},
        "spells":[{"sysName":"Bolt","manaCost":1,"cooldownMs":1000,"launchWhenReady":false}],
        "globalCooldownMs":600,
        "queues":{"events":[{"sysName":"Friendly","pve":true},{"sysName":"Arena","pve":false}]}
    })");
    QVERIFY(fixture);
    const auto setup = QStringLiteral(R"lua(
        local id = avatar.GetSpellBook()[1]
        local function cast() assert(select('#', %1) == 0) end
        common.RegisterReactionHandler(cast, 'usermods_01')
        common.RegisterReactionHandler(cast, 'button_click')
    )lua")
                           .arg(request);
    const auto makeRun = [&](emu::SpellInputPolicy policy) {
        return testsupport::startAddon(*m_addon,
                                       {.screenWidth = kScreenW,
                                        .screenHeight = kScreenH,
                                        .world = *fixture,
                                        .spellInputPolicy = policy},
                                       setup, m_error);
    };
    const auto changed =
        request.contains(QStringLiteral("Prepare"))
            ? QStringLiteral("assert(spellLib.GetState(avatar.GetSpellBook()[1]).prepared)")
            : QStringLiteral("assert(spellLib.GetCooldown(avatar.GetSpellBook()[1]).remainingMs == "
                             "1000 and avatar.GetGlobalCooldown().remaining == 600)");
    const auto unchanged = QStringLiteral(R"lua(
        local id = avatar.GetSpellBook()[1]
        assert(not spellLib.GetState(id).prepared)
        assert(spellLib.GetCooldown(id).remainingMs == 0 and avatar.GetGlobalCooldown().remaining == 0)
    )lua");
    fixture->currentBattle = QStringLiteral("Friendly");
    const auto run = makeRun(Strict);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const int mana = run->world()->avatar().mana;
    QVERIFY(run->pressBind("usermods_01"));
    QCOMPARE(run->vm().lastSpellInput(), (emu::SpellInputCheck{KeyboardBind, RequiresMouse}));
    QVERIFY(run->pressBind("usermods_02"));
    QCOMPARE(run->vm().lastSpellInput(), (emu::SpellInputCheck{PushingBind, RequiresMouse}));
    QVERIFY(!run->evaluate(unchanged));
    QCOMPARE(run->world()->avatar().mana, mana);
    QVERIFY(run->click(120.0F, 115.0F));
    QCOMPARE(run->vm().lastSpellInput(), (emu::SpellInputCheck{MouseButton, Allowed}));
    QVERIFY(!run->evaluate(changed));
    QVERIFY(run->handlerErrors().empty());

    const auto recorded = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(recorded);
    QCOMPARE(recorded->header().spellInputPolicy, Strict);
    const auto replay = makeRun(recorded->header().spellInputPolicy);
    replay->replay(*recorded);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QCOMPARE(replay->vm().lastSpellInput(), run->vm().lastSpellInput());
    QCOMPARE(testsupport::saidByTheAddon(*replay), testsupport::saidByTheAddon(*run));
    QVERIFY(!replay->evaluate(changed));
    QVERIFY(replay->handlerErrors().empty());

    fixture->currentBattle = QStringLiteral("Arena");
    fixture->avatar.pvpFlag = false;
    const auto pvp = makeRun(Strict);
    QVERIFY(pvp->pressBind("usermods_01"));
    QCOMPARE(pvp->vm().lastSpellInput(), (emu::SpellInputCheck{KeyboardBind, PvPActivity}));
    QVERIFY(pvp->pressBind("usermods_02"));
    QCOMPARE(pvp->vm().lastSpellInput(), (emu::SpellInputCheck{PushingBind, PvPActivity}));
    QVERIFY(pvp->click(120.0F, 115.0F));
    QCOMPARE(pvp->vm().lastSpellInput(), (emu::SpellInputCheck{MouseButton, PvPActivity}));
    QVERIFY(!pvp->evaluate(unchanged));
    QCOMPARE(pvp->world()->avatar().mana, mana);
    QVERIFY(pvp->handlerErrors().empty());
    const auto legacy = makeRun(Compatible);
    QVERIFY(legacy->pressBind("usermods_02"));
    QCOMPARE(legacy->vm().lastSpellInput(), (emu::SpellInputCheck{PushingBind, Allowed}));
    QVERIFY(!legacy->evaluate(changed));
    QVERIFY(legacy->handlerErrors().empty());
}

void TestEmuReaction::nestedCallbacksDoNotInheritSpellInput() {
    const auto fixture = emu::WorldFixture::fromJson(R"({
        "spells":[{"sysName":"Bolt","launchWhenReady":false,"cooldownMs":1000}]
    })");
    QVERIFY(fixture);
    const auto run = testsupport::startAddon(*m_addon,
                                             {.screenWidth = kScreenW,
                                              .screenHeight = kScreenH,
                                              .world = *fixture,
                                              .spellInputPolicy = emu::SpellInputPolicy::Strict},
                                             QStringLiteral(R"lua(
            local id = avatar.GetSpellBook()[1]
            local function attempt()
                avatar.RunSpell(id)
                assert(spellLib.GetCooldown(id).remainingMs == 0)
            end
            common.RegisterEventHandler(function()
                attempt()
                error('expected nested error')
            end, 'EVENT_SPELLBOOK_ELEMENT_CHANGED')
            common.RegisterReactionHandler(function()
                avatar.PrepareSpell(id)
                assert(spellLib.GetState(id).prepared)
                avatar.RunSpell(id)
                assert(spellLib.GetCooldown(id).remainingMs == 1000)
                common.DelayedCall(1001, attempt)
            end, 'button_click')
        )lua"),
                                             m_error);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->click(120.0F, 115.0F));
    const auto errors = run->takeHandlerErrors();
    QCOMPARE(errors.size(), 1U);
    QVERIFY(errors.front().message.contains(QStringLiteral("expected nested error")));
    QCOMPARE(run->vm().lastSpellInput(), (emu::SpellInputCheck{emu::SeamOrigin::MouseButton,
                                                               emu::SpellInputDecision::Allowed}));
    run->step(1001);
    QCOMPARE(
        run->vm().lastSpellInput(),
        (emu::SpellInputCheck{emu::SeamOrigin::Other, emu::SpellInputDecision::RequiresMouse}));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuReaction::declaredReactionsListWhatTheGraphCarries() {
    const auto runtime = start(QString());
    const std::vector<emu::DeclaredReaction> declared = runtime->declaredReactions();

    QStringList summary;
    for (const emu::DeclaredReaction& reaction : declared)
        summary << QStringLiteral("%1:%2:%3")
                       .arg(QString::fromStdString(reaction.widget->Name),
                            QString::fromStdString(reaction.name),
                            QString::number(static_cast<int>(reaction.trigger)));
    QCOMPARE(summary,
             QStringList({QStringLiteral("MainForm:usermods_01:%1")
                              .arg(static_cast<int>(ReactionTrigger::Bind)),
                          QStringLiteral("Panel:panel_over:%1")
                              .arg(static_cast<int>(ReactionTrigger::Pointing)),
                          QStringLiteral("Button:button_click:%1")
                              .arg(static_cast<int>(ReactionTrigger::Click)),
                          QStringLiteral("Button:button_rmb:%1")
                              .arg(static_cast<int>(ReactionTrigger::RightClick))}));
}

void TestEmuReaction::theExerciserPokesEverythingTheGraphDeclares() {
    // A plain run touches no reaction at all, so the handlers -- most of what an
    // addon is -- go unmeasured. The pass delivers to the ones something
    // subscribed to, names the ones nobody listens to, and sends a hover as the
    // pair it is on the canvas.
    const auto runtime = start(subscribe("button_click") + subscribe("panel_over"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const AddonRuntime::ExerciseReport report = runtime->exerciseAll();
    QCOMPARE(report.declared, 4); // the bind, the hover, the click and the rmb
    QCOMPARE(report.delivered, 2);
    QCOMPARE(report.inert, 2);
    QCOMPARE(report.skipped, 0);
    QCOMPARE(report.errors, 0);
    QCOMPARE(report.inertNames,
             std::vector<std::string>({"usermods_01", "button_rmb"}));

    // The panel's box is 100,100 200x100, so its centre is 200,150 -- the pass
    // aims at the middle of each widget rather than at its corner.
    QCOMPARE(logOf(*runtime),
             QStringList({QStringLiteral("panel_over|Panel|true|200|150|1"),
                          QStringLiteral("panel_over|Panel|false|200|150|1"),
                          QStringLiteral("button_click|Button|true|135|120|0")}));

    // Only the reactions, without the keyboard binds.
    const auto reactionsOnly = start(subscribe("button_click"));
    const AddonRuntime::ExerciseReport narrow =
        reactionsOnly->exerciseAll(AddonRuntime::ExerciseScope::ReactionsOnly);
    QCOMPARE(narrow.declared, 3);
}

// "TabOrder ... по умолчанию 0 (не участвует в обходе)": the ring is the shown
// fields above zero, lowest first, and it wraps. Each move is a PAIR --
// "изменился фокус (active = true - появился, false - исчез)" -- told to the
// field that lost it and then to the one that got it.
void TestEmuReaction::tabWalksTheRingAndTheFocusIsToldBothWays() {
    addEditFields();
    const auto runtime = start(subscribe("line_focus") + subscribe("box_focus"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    using Key = emu::InputEntry::ControlKey;

    runtime->pressControlKey(Key::Tab);     // nothing -> the box (order 1)
    runtime->pressControlKey(Key::Tab);     // -> the line (order 2)
    runtime->pressControlKey(Key::Tab);     // the hidden one is skipped: wraps to the box
    runtime->pressControlKey(Key::BackTab); // and back to the line
    QCOMPARE(logOf(*runtime).join(QStringLiteral(" / ")),
             QStringLiteral("box_focus|Box|true|0|0|1 / "
                            "box_focus|Box|false|0|0|1 / line_focus|Line|true|0|0|1 / "
                            "line_focus|Line|false|0|0|1 / box_focus|Box|true|0|0|1 / "
                            "box_focus|Box|false|0|0|1 / line_focus|Line|true|0|0|1"));
    QCOMPARE(runtime->focusedWidget()->Name, std::string("Line"));
}

// The keys a field answers go to the field that holds the keyboard -- and a
// press is how a player gives it the keyboard. Enter is the line's reaction and
// the box's new line; Esc is the field's when it declares one. "В поле ввода
// изменилось значение" is what the player changed, not what a script set.
void TestEmuReaction::enterEscAndEditsGoToTheFieldThatHoldsTheKeyboard() {
    addEditFields();
    const auto runtime = start(subscribe("line_enter") + subscribe("line_esc") +
                               subscribe("line_changed") + subscribe("box_changed"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    using Key = emu::InputEntry::ControlKey;

    static_cast<void>(runtime->click(350.0F, 310.0F)); // on the line: it takes the keyboard
    QCOMPARE(runtime->focusedWidget()->Name, std::string("Line"));
    runtime->typeText(QStringLiteral("ab"));
    runtime->pressEditKey(emu::InputEntry::EditingKey::Left); // a caret move edits nothing
    runtime->pressControlKey(Key::Enter);
    runtime->pressControlKey(Key::Escape);
    // A script's own SetText is not the player's edit.
    const QByteArray setText = QByteArrayLiteral(
        "mainForm:GetChildChecked('Line', false):SetText(userMods.ToWString('x'))\n");
    QVERIFY(runtime->vm().run(std::span<const char>(setText), "script").has_value());

    static_cast<void>(runtime->click(350.0F, 350.0F)); // on the box
    runtime->pressControlKey(Key::Enter);              // a new line, and a change
    QCOMPARE(logOf(*runtime).join(QStringLiteral(" / ")),
             QStringLiteral("line_changed|Line|true|0|0|1 / line_enter|Line|true|0|0|1 / "
                            "line_esc|Line|true|0|0|1 / box_changed|Box|true|0|0|1"));
    const model::Widget* const box = runtime->focusedWidget();
    QVERIFY(box != nullptr);
    QCOMPARE(runtime->textValues().value(*box, QStringView{}).value_or(QString()),
             QStringLiteral("\n"));
}

void TestEmuReaction::theExerciserSurvivesAHandlerThatDestroysItsWidget() {
    // The list is taken once and a handler may empty the graph under it. The
    // arena frees nothing until the run ends, so the pointer stays readable --
    // which is exactly why the liveness check has to be explicit: without it
    // this passes silently and pokes a destroyed widget, and the client would
    // never deliver to one.
    const auto runtime = start(
        subscribe("panel_over") +
        QStringLiteral("common.RegisterReactionHandler(function(params)\n"
                       "  mainForm:GetChildChecked('Panel', true):DestroyWidget()\n"
                       "end, 'panel_over')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    const AddonRuntime::ExerciseReport report = runtime->exerciseAll();
    QCOMPARE(report.declared, 4);
    QCOMPARE(report.errors, 0);
    // The panel dies inside its own hover; the button under it never gets its
    // turn, and says so rather than being poked.
    QCOMPARE(report.skipped, 2);
    QCOMPARE(report.delivered, 1);
}

void TestEmuReaction::realRectFollowsAMove() {
    const auto runtime = start(QStringLiteral(
        "local button = mainForm:GetChildChecked('Button', true)\n"
        "local function report()\n"
        "  local r = button:GetRealRect()\n"
        "  LogInfo(string.format('%d,%d,%d,%d,%d,%d', r.x1, r.y1, r.x2, r.y2, r.x, r.y))\n"
        "end\n"
        "report()\n"
        "mainForm:GetChildChecked('Panel', true):SetPlacementPlain{ posX = 125, posY = 125 }\n"
        "report()\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Absolute pixels, and the second reading sees the move: the panel shifted
    // by 25 on both axes, so the button did too.
    QCOMPARE(logOf(*runtime), QStringList({QStringLiteral("110,110,160,130,50,20"),
                                           QStringLiteral("135,135,185,155,50,20")}));
}

void TestEmuReaction::handlersAreIndependentOfEachOther() {
    const auto runtime = start(QStringLiteral(
        "Global('first', function() LogInfo('first') end)\n"
        "common.RegisterReactionHandler(first, 'button_click')\n"
        "common.RegisterReactionHandler(function() error('boom') end, 'button_click')\n"
        "common.RegisterReactionHandler(function() LogInfo('third') end, 'button_click')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    // Several handlers may share a reaction, and one that throws neither stops
    // the rest nor goes unreported.
    QVERIFY(runtime->click(120.0F, 115.0F));
    QVERIFY(logOf(*runtime).contains(QStringLiteral("first")));
    QVERIFY(logOf(*runtime).contains(QStringLiteral("third")));
    QCOMPARE(runtime->handlerErrors().size(), std::size_t(1));
    QVERIFY(runtime->handlerErrors().front().message.contains(QStringLiteral("boom")));

    // Unregistering removes that handler only.
    const QByteArray drop = "common.UnRegisterReactionHandler(first, 'button_click')\n";
    QVERIFY(runtime->vm().run(std::span<const char>(drop), "drop"));
    const qsizetype before = logOf(*runtime).count(QStringLiteral("first"));
    // The assertion is the log count below, not the hit itself.
    static_cast<void>(runtime->click(120.0F, 115.0F));
    QCOMPARE(logOf(*runtime).count(QStringLiteral("first")), before);
    QCOMPARE(logOf(*runtime).count(QStringLiteral("third")), 2);
}

void TestEmuReaction::tooltipRequestsAreRecorded() {
    const auto runtime = start(QStringLiteral(
        "common.RegisterReactionHandler(function(params)\n"
        "  common.CallTooltip(params.active, params.active and {\n"
        "    name = userMods.ToWString('Execute'),\n"
        "    desc = userMods.ToWString('Runs it'),\n"
        "    rect = params.widget:GetRealRect(),\n"
        "  })\n"
        "end, 'panel_over')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));

    runtime->moveCursor(250.0F, 180.0F);
    const emu::TooltipRequest& shown = runtime->tooltip();
    QVERIFY(shown.active);
    QCOMPARE(shown.name, QStringLiteral("Execute"));
    QCOMPARE(shown.description, QStringLiteral("Runs it"));
    QVERIFY(shown.rect.has_value());
    QCOMPARE(shown.rect->x, 100.0F);
    QCOMPARE(shown.rect->y, 100.0F);
    QCOMPARE(shown.rect->w, 200.0F);
    QCOMPARE(shown.rect->h, 100.0F);

    runtime->moveCursor(10.0F, 10.0F);
    QVERIFY(!runtime->tooltip().active);
}

// Tooltips are assembled out of the addon's own localized strings, so the text
// groups belong with them: this is the path GetAddonText takes.
void TestEmuReaction::addonTextsComeFromTheDeclaredGroups() {
    const QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const std::filesystem::path root = io::toPath(tmp.path());

    // The game's .txt resources are UTF-16 with a BOM, and carry the trailing
    // newline an editor leaves behind.
    QFile file(io::toQString(root / "Name.txt"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    auto encode = QStringEncoder(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
    file.write(encode(QStringLiteral("Заголовок тултипа\n")));
    file.close();

    auto* const texts = keep(std::make_unique<model::UIRelatedTexts>());
    texts->directory = root;
    // href is what survives a round trip through the sandbox clone; file and
    // directory are re-derived from it against the owner's directory, exactly
    // as on load.
    model::UITextResource item;
    item.name = "TipName";
    item.resource.href = "Name.txt";
    item.resource.file = "Name.txt";
    item.resource.directory = root;
    texts->items.push_back(item);
    m_addon->textsGroups.push_back(
        model::UIRelatedTextsGroup{.groupName = "Tip",
                                   .texts = model::Ref<model::UIRelatedTexts>{.target = texts,
                                                                              .href = {}}});

    const auto runtime = start(QStringLiteral(
        "local group = common.GetAddonRelatedTextGroup('Tip', true)\n"
        "assert(group ~= nil, 'the declared group is missing')\n"
        "assert(apitype(group) == 'RelatedTextsLua', 'wrong api type: ' .. apitype(group))\n"
        "assert(group:HasText('TipName'))\n"
        "assert(not group:HasText('Absent'))\n"
        "assert(table.concat(group:GetList(), ',') == 'TipName')\n"
        "assert(common.IsWString(group:GetText('TipName')), 'text must arrive boxed')\n"
        "LogInfo(userMods.FromWString(GetAddonText('Tip', 'TipName')))\n"
        // An optional miss is empty and silent; a group the addon never
        // declared is nil, as the client documents.
        "assert(common.IsEmptyWString(GetAddonText('Tip', 'Absent', true)))\n"
        "assert(common.GetAddonRelatedTextGroup('Nope', true) == nil)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(logOf(*runtime), QStringList({QString::fromUtf8("Заголовок тултипа")}));
}

} // namespace

QTEST_MAIN(TestEmuReaction)
#include "test_emu_reaction.moc"
