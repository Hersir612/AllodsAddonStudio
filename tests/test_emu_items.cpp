// What the avatar carries and wears, as an addon reads it: containers with
// holes in them, item ids that key a table, and the ResourceId family behind
// itemLib.GetResourceId.

#include <memory>
#include <span>
#include <utility>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;
using testsupport::saidByTheAddon;

namespace {

class TestEmuItems : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aContainerReportsItsDeclaredSizeAndNotItsContents();
    void itemKindsAnswerFromTheFixtureAndNotFromAConstant();
    void theContentsTableKeepsItsHoles();
    void anEmptySlotIsNilAndAnImpossibleOneRaises();
    void oneItemIsOneObjectIdForTheWholeRun();
    void twoStacksOfOneThingShareTheirResource();
    void movingIntoAnOccupiedSlotIsAllOrNothing();
    void runeCombinationsReserveSpaceBeforeTakingIngredients();
    void runeCombinationsCanUseAPartlyFilledStack();
    void theReportedQualityIsTheDeclaredGlobal();
    void everyItemCardAnswersWhatTheDocsName();
    void aTemporaryItemIsTheOnlyOneWithATimer();
    void theWardrobeAnswersOnlyForTheAvatar();
    void itemClassesStartAtZeroAndResolveThroughItemLib();
    void dressConditionsDescribeTheEquipmentChange();
    void ignoredConditionsAffectOnlyTheQuery();
    void projectedControlMustBeALiveScene();
    void equippingMovesTheItemAndAnnouncesIt();
    void equippingSomethingUnwearableIsRefusedOutLoud();
    void aContainerNobodyOpenedHoldsNothing();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    [[nodiscard]] std::unique_ptr<AddonRuntime> start(
        const QString& source, WorldFixture fixture = WorldFixture::builtin()) {
        return testsupport::startAddon(*m_addon, {.world = std::move(fixture)}, source, m_error);
    }
};

void TestEmuItems::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "ItemsAddon";
    m_addon->Form.target = m_form.get();
}

// "Категорически запрещается вычислять размер контейнера как размер таблицы
// возвращаемой данным API." The shipped fixture puts twelve items in a bag of
// thirty, and the two numbers must not be able to be confused for one another.
void TestEmuItems::aContainerReportsItsDeclaredSizeAndNotItsContents() {
    const auto runtime = start(QStringLiteral(
        "local size = containerLib.GetSize(ITEM_CONT_INVENTORY)\n"
        "local held = 0\n"
        "for _ in pairs(containerLib.GetItems(ITEM_CONT_INVENTORY)) do held = held + 1 end\n"
        "LogInfo(tostring(size) .. '/' .. tostring(held))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("30/22")}));
}

// The holes are the contract, not an accident: "таблица может содержать 'дыры'
// и ее обход через ipairs/zpairs гарантированно приведет к ошибкам". The
// shipped bag leaves slot 2 empty, so a walk that trusts ipairs stops early --
// and a case that did not create a hole would be testing nothing.
void TestEmuItems::theContentsTableKeepsItsHoles() {
    const auto runtime = start(QStringLiteral(
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "assert(bag[0] ~= nil, 'slot 0 should hold something')\n"
        "assert(bag[2] == nil, 'slot 2 is the hole this case is about')\n"
        "local walked = 0\n"
        "for _ in ipairs(bag) do walked = walked + 1 end\n"
        // ipairs stops at the first gap, and it is allowed to: the docs say so.
        "local counted = 0\n"
        "for _ in pairs(bag) do counted = counted + 1 end\n"
        "LogInfo(tostring(walked) .. '<' .. tostring(counted))\n"
        "assert(walked < counted, 'the bag has no hole in it')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// "Если в указанном слоте контейнера нет предмета, то вернёт nil. Слот должен
// быть валидным. Если такого слота в контейнере не существует - будет выдана
// ошибка." Two different answers to two different questions.
void TestEmuItems::anEmptySlotIsNilAndAnImpossibleOneRaises() {
    const auto runtime = start(QStringLiteral(
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 2) == nil, 'an empty slot is nil')\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 0) ~= nil, 'slot 0 holds something')\n"
        "local ok = pcall(containerLib.GetItem, ITEM_CONT_INVENTORY, 999)\n"
        "assert(not ok, 'a slot outside the container should raise')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The interning contract, now for items. Lua compares userdata table keys by
// ADDRESS, so an id handed out fresh on every call would make `bag[id]` answer
// nil for the very item it was just asked about -- which is how a damage meter
// once counted every fighter twice.
void TestEmuItems::oneItemIsOneObjectIdForTheWholeRun() {
    const auto runtime = start(QStringLiteral(
        "local first = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)\n"
        "local again = containerLib.GetItems(ITEM_CONT_INVENTORY)[0]\n"
        "assert(first == again, 'two questions, two different ids')\n"
        "local seen = {}\n"
        "seen[first] = 'kept'\n"
        "assert(seen[again] == 'kept', 'an item id cannot key a table')\n"
        "assert(apitype(first) == 'number', 'an item id is an ObjectId')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::movingIntoAnOccupiedSlotIsAllOrNothing() {
    auto fixture = WorldFixture::fromJson(R"({"containers":[{
        "slotType":"ITEM_CONT_INVENTORY","size":2,"filled":[
          {"slot":0,"item":{"sysName":"Potion","count":4,"stackLimit":20}},
          {"slot":1,"item":{"sysName":"Potion","count":19,"stackLimit":20}}
        ]}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(
        QStringLiteral(
            "local c, bag = containerLib, ITEM_CONT_INVENTORY\n"
            "local a,b = c.GetItem(bag,0),c.GetItem(bag,1)\n"
            "local changes = 0\n"
            "common.RegisterEventHandler(function() changes=changes+1 "
            "end,'EVENT_CONTAINER_CHANGED')\n"
            "assert(not c.CheckMoveItem(a,bag,1,4) and not c.CheckMoveSlotItem(bag,0,bag,1,4))\n"
            "assert(not pcall(c.MoveItem,a,bag,1) and not pcall(c.MoveSlotItem,bag,0,bag,1,4))\n"
            "local function count(id) return itemLib.GetStackInfo(id).count end\n"
            "assert(changes==0 and count(a)==4 and count(b)==19)\n"
            "assert(c.CheckMoveItem(a,bag,1,1)) c.MoveItem(a,bag,1,1)\n"
            "assert(changes==1 and count(a)==3 and count(b)==20)\n"),
        std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::runeCombinationsReserveSpaceBeforeTakingIngredients() {
    auto fixture = WorldFixture::fromJson(R"({"containers":[{
        "slotType":"ITEM_CONT_INVENTORY","size":5000,"filled":[
          {"slot":0,"item":{"sysName":"I","count":8194,"stackLimit":9000,"rune":{"level":1,"upgradedItem":"II"}}},
          {"slot":1,"item":{"sysName":"Tool","runeCombiner":true}},
          {"slot":2,"item":{"sysName":"Item_GoldDust","count":1024250,"stackLimit":1100000}},
          {"slot":3,"item":{"sysName":"Item_CrystalCrumb","count":40970,"stackLimit":50000}},
          {"slot":4,"item":{"sysName":"II","stackLimit":1,"rune":{"level":2}}}
        ]}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(
        QStringLiteral(
            "local b = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
            "local result, changed = nil, false\n"
            "common.RegisterEventHandler(function(e) result=e.sysResult "
            "end,'EVENT_RUNE_OPERATION_RESULT')\n"
            "common.RegisterEventHandler(function() changed=true end,'EVENT_INVENTORY_CHANGED')\n"
            "runeLib.Combine(b[0],b[1],0,4097)\n"
            "assert(result=='ENUM_RuneOperationResult_NoFreeSpace' and not changed)\n"
            "local function count(i) return itemLib.GetStackInfo(b[i]).count end\n"
            "assert(count(0)==8194 and count(2)==1024250 and count(3)==40970)\n"
            "assert(not avatar.GetInventoryItemId(5))\n"),
        std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::runeCombinationsCanUseAPartlyFilledStack() {
    auto fixture = WorldFixture::fromJson(R"({"containers":[{
        "slotType":"ITEM_CONT_INVENTORY","size":5,"filled":[
          {"slot":0,"item":{"sysName":"I","count":3,"stackLimit":10,"rune":{"level":1,"upgradedItem":"II"}}},
          {"slot":1,"item":{"sysName":"Tool","runeCombiner":true}},
          {"slot":2,"item":{"sysName":"Item_GoldDust","count":300,"stackLimit":500}},
          {"slot":3,"item":{"sysName":"Item_CrystalCrumb","count":50,"stackLimit":100}},
          {"slot":4,"item":{"sysName":"II","stackLimit":2,"rune":{"level":2}}}
        ]}]})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(
        QStringLiteral("local b = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
                       "runeLib.Combine(b[0],b[1],-5,1)\n"
                       "local function count(i) return itemLib.GetStackInfo(b[i]).count end\n"
                       "assert(count(0)==1 and count(2)==45 and count(3)==45 and count(4)==2)\n"),
        std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// "можно сравнивать с другими ItemId": two instances of one thing are two
// objects and one resource, which is how an addon decides "the same item" as
// opposed to "the same object".
void TestEmuItems::twoStacksOfOneThingShareTheirResource() {
    WorldFixture fixture = WorldFixture::builtin();
    emu::FixtureItem potion;
    potion.sysName = QStringLiteral("HealPotionBig");
    potion.name = QStringLiteral("Большое зелье лечения");
    fixture.containers.front().filled.emplace_back(11, potion);
    const auto runtime = start(QStringLiteral(
        "local a = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)\n"
        "local b = containerLib.GetItem(ITEM_CONT_INVENTORY, 11)\n"
        "assert(a ~= b, 'two stacks are two objects')\n"
        "local ra, rb = itemLib.GetResourceId(a), itemLib.GetResourceId(b)\n"
        "assert(apitype(ra) == 'ItemId', 'a resource id names its type')\n"
        "assert(ra == rb, 'two stacks of one thing are one resource')\n"
        "assert(ra:IsEqual(rb), 'IsEqual disagrees with ==')\n"
        "LogInfo(userMods.FromWString(ra:GetInfo().name))\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QString::fromUtf8("Большое зелье лечения")}));
}

// The value this world reports has to BE the global an addon compares it with.
// The wall would otherwise mint its own number for the same name -- the
// mistake the drag-and-drop constants paid for once.
void TestEmuItems::theReportedQualityIsTheDeclaredGlobal() {
    const auto runtime = start(QStringLiteral(
        "local artefact = containerLib.GetItem(ITEM_CONT_INVENTORY, 3)\n"
        "local quality = itemLib.GetQuality(artefact)\n"
        "assert(quality.quality == ITEM_QUALITY_EPIC, 'the reported quality is not the constant')\n"
        "assert(quality.hasSetBonus, 'the artefact is part of a set')\n"
        "assert(not quality.isCursed, 'and it is not cursed')\n"
        "local blade = containerLib.GetItem(ITEM_CONT_INVENTORY, 12)\n"
        "assert(itemLib.IsCursed(blade), 'the cursed blade is cursed')\n"
        "assert(not itemLib.CanTrade(blade), 'and cannot be handed over')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::everyItemCardAnswersWhatTheDocsName() {
    const auto runtime = start(QStringLiteral(
        "local id = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)\n"
        "assert(itemLib.IsItem(id), 'the item exists')\n"
        "local info = itemLib.GetItemInfo(id)\n"
        "assert(info.id == id, 'the card names the item it is about')\n"
        "assert(info.sysName == 'HealPotionBig', 'sysName is a plain string')\n"
        "local level, forceShow = itemLib.GetLevel(id)\n"
        "assert(level == 40 and forceShow == false, 'GetLevel returns two values')\n"
        "local stack = itemLib.GetStackInfo(id)\n"
        "assert(stack.count == 12 and stack.limit == 20, 'the stack is 12 of 20')\n"
        "local binding = itemLib.GetBindingInfo(id)\n"
        "assert(binding.isBound == false, 'a potion is not bound')\n"
        "assert(binding.binding == ITEM_BINDING_BIND_NONE, 'and binds to nobody')\n"
        "local class = itemLib.GetClass(id)\n"
        "assert(apitype(class) == 'ItemClassId', 'the class names its type')\n"
        "assert(itemLib.GetClassInfo(class).sysName == 'Consumable', 'its class')\n"
        "LogInfo(userMods.FromWString(itemLib.GetName(id)))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QString::fromUtf8("Большое зелье лечения")}));
}

// "если предмет временный ... то таблица" -- and nothing at all when it is not,
// which is the branch every caller in the corpus actually takes.
void TestEmuItems::aTemporaryItemIsTheOnlyOneWithATimer() {
    const auto runtime = start(QStringLiteral(
        "assert(itemLib.GetTemporaryInfo(containerLib.GetItem(ITEM_CONT_INVENTORY, 0)) == nil,\n"
        "       'a potion does not expire')\n"
        "local badge = itemLib.GetTemporaryInfo(containerLib.GetItem(ITEM_CONT_INVENTORY, 29))\n"
        "assert(badge ~= nil, 'the event badge does expire')\n"
        "assert(badge.remainingMs <= badge.durationMs, 'more left than it ever had')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// "Юнит может быть или главным игроком или игроком, инспектируемым в данный
// момент" -- and this world inspects nobody, so anybody else wears nothing.
void TestEmuItems::theWardrobeAnswersOnlyForTheAvatar() {
    const auto runtime = start(QStringLiteral(
        "local me = avatar.GetId()\n"
        "local worn = unit.GetEquipmentItemId(me, DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)\n"
        "assert(worn ~= nil, 'the avatar is holding something')\n"
        "LogInfo(userMods.FromWString(itemLib.GetName(worn)))\n"
        "local all = unit.GetEquipmentItemIds(me, ITEM_CONT_EQUIPMENT)\n"
        "local count = 0\n"
        "for _ in pairs(all) do count = count + 1 end\n"
        "LogInfo(tostring(count))\n"
        "local other = avatar.GetTarget()\n"
        "local theirs = unit.GetEquipmentItemIds(other, ITEM_CONT_EQUIPMENT)\n"
        "assert(next(theirs) == nil, 'a dummy is wearing something')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // Five: a weapon, a breastplate, an artefact and the two runes the avatar
    // wears -- the runes are what a gear-score library walks the rune slots for.
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QString::fromUtf8("Двуручный меч Тенсеса"), QStringLiteral("5")}));
}

// A WRITER, so it cannot be silent: the addon that asked for the swap is
// waiting for the event that says it happened.
void TestEmuItems::equippingMovesTheItemAndAnnouncesIt() {
    const auto runtime = start(QStringLiteral(
        "local told = {}\n"
        "common.RegisterEventHandler(function(t) told[#told + 1] = t end,\n"
        "                            'EVENT_UNIT_EQUIPMENT_CHANGED')\n"
        "local spare = containerLib.GetItem(ITEM_CONT_INVENTORY, 3)\n"
        "avatar.EquipItemByIdToSlot(spare, DRESS_SLOT_ARTIFACT2)\n"
        "local now = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARTIFACT2,\n"
        "                                    ITEM_CONT_EQUIPMENT)\n"
        "assert(now == spare, 'the artefact did not go on')\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 3) == nil, 'it is still in the bag')\n"
        "assert(#told == 1 and told[1].unitId == avatar.GetId())\n"
        "local failure\n"
        "common.RegisterEventHandler(function(t) failure = t end, 'EVENT_UNEQUIP_FAILED')\n"
        "avatar.UnequipItemToSlot(spare, 0)\n"
        "assert(failure.slot == 0 and failure.sysCode == 'ENUM_DressResult_NoSpace')\n"
        "avatar.UnequipItemToSlot(spare, 3)\n"
        "assert(told[2].unitId == avatar.GetId() and told[2].slotType == ITEM_CONT_EQUIPMENT)\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 3) == spare)\n"
        "LogInfo(tostring(#told))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime), QStringList({QStringLiteral("2")}));
}

void TestEmuItems::itemClassesStartAtZeroAndResolveThroughItemLib() {
    const auto runtime =
        start(QStringLiteral("local classes = avatar.GetItemClassList()\n"
                             "assert(apitype(classes[0]) == \"ItemClassId\")\n"
                             "local weapon = unit.GetEquipmentItemId(avatar.GetId(), "
                             "DRESS_SLOT_MAINHAND, ITEM_CONT_EQUIPMENT)\n"
                             "assert(classes[0]:IsEqual(itemLib.GetClass(weapon)))\n"
                             "assert(itemLib.GetClassInfo(classes[1]).sysName == \"Armor\")\n"
                             "assert(classes[4] and not classes[5])\n"
                             "classes[0] = nil\n"
                             "assert(avatar.GetItemClassList()[0])\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::dressConditionsDescribeTheEquipmentChange() {
    const auto runtime = start(QStringLiteral(
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "local any = itemLib.GetDressConditions\n"
        "local slot = itemLib.GetDressToSlotConditions\n"
        "local success = \"ENUM_DressResult_Success\"\n"
        "assert(any(bag[0]).failedConditions.ENUM_DressResult_Undressable == true)\n"
        "local good = any(bag[3])\n"
        "assert(good.sysFirstCondition == success and next(good.failedConditions) == nil)\n"
        "assert(slot(bag[3], DRESS_SLOT_MAINHAND).sysFirstCondition == "
        "\"ENUM_DressResult_WrongSlot\")\n"
        "assert(slot(bag[3], DRESS_SLOT_ARTIFACT3).sysFirstCondition == success)\n"
        "local blocked = slot(bag[7], DRESS_SLOT_ARTIFACT3)\n"
        "assert(blocked.sysFirstCondition == \"ENUM_DressResult_SlotLocked\")\n"
        "assert(blocked.failedConditions[blocked.sysFirstCondition] == true)\n"
        "local failure\n"
        "common.RegisterEventHandler(function(t) failure = t end, \"EVENT_EQUIP_FAILED\")\n"
        "avatar.EquipItemByIdToSlot(bag[7], DRESS_SLOT_ARTIFACT3)\n"
        "assert(failure.sysCode == blocked.sysFirstCondition and failure.itemId == bag[7])\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 7) == bag[7])\n"
        "avatar.EquipItemByIdToSlot(bag[3], DRESS_SLOT_ARTIFACT3)\n"
        "local function worn(slot)\n"
        "    return unit.GetEquipmentItemId(avatar.GetId(), slot, ITEM_CONT_EQUIPMENT)\n"
        "end\n"
        "local first = worn(DRESS_SLOT_ARTIFACT1)\n"
        "assert(first and worn(DRESS_SLOT_ARTIFACT3) == bag[3])\n"
        "avatar.EquipItemByIdToSlot(bag[3], DRESS_SLOT_ARTIFACT1)\n"
        "assert(worn(DRESS_SLOT_ARTIFACT1) == bag[3] and worn(DRESS_SLOT_ARTIFACT3) == first)\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::ignoredConditionsAffectOnlyTheQuery() {
    auto fixture = WorldFixture::builtin();
    fixture.avatar.inCombat = true;
    fixture.avatar.itemClasses = {QStringLiteral("Weapon")};
    const auto runtime =
        start(QStringLiteral("local id = containerLib.GetItem(ITEM_CONT_INVENTORY, 3)\n"
                             "local combat = \"ENUM_DressResult_InCombat\"\n"
                             "local class = \"ENUM_DressResult_WrongCharacterClass\"\n"
                             "local check = itemLib.GetDressConditions\n"
                             "local errors = check(id).failedConditions\n"
                             "assert(errors[class] == true and errors[combat] == true)\n"
                             "assert(check(id, {class}).sysFirstCondition == combat)\n"
                             "local result = itemLib.GetDressToSlotConditions(id, "
                             "DRESS_SLOT_ARTIFACT2, {combat, class})\n"
                             "assert(next(result.failedConditions) == nil and "
                             "result.sysFirstCondition == \"ENUM_DressResult_Success\")\n"
                             "assert(check(id, {combat}).sysFirstCondition == class)\n"
                             "assert(check(id).failedConditions[combat])\n"
                             "avatar.EquipItemById(id)\n"
                             "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 3) == id)\n"),
              std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

void TestEmuItems::projectedControlMustBeALiveScene() {
    model::WidgetControl3D scene;
    scene.Name = "Scene";
    m_form->Children.push_back({.target = &scene, .href = {}});
    const auto runtime =
        start(QStringLiteral("local choose = object.SetControl3DForProjected\n"
                             "local scene = mainForm:GetChildChecked(\"Scene\", false)\n"
                             "assert(select(\"#\", choose(scene)) == 0)\n"
                             "assert(not pcall(choose, mainForm))\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto* selected = runtime->binding().projectionControl();
    QVERIFY(selected != nullptr);
    QCOMPARE(selected->Name, scene.Name);
    const QByteArray destroy = "mainForm:GetChildChecked('Scene'):DestroyWidget()";
    QVERIFY(runtime->vm().run(std::span<const char>(destroy), "destroy"));
    QVERIFY(runtime->binding().projectionControl() == nullptr);
}

// The other half of the same promise: a refusal is announced too, with the
// client's own "ENUM_DressResult_..." code, because an addon waiting for one of
// the two events would otherwise wait forever.
void TestEmuItems::equippingSomethingUnwearableIsRefusedOutLoud() {
    const auto runtime = start(QStringLiteral(
        "local code\n"
        "common.RegisterEventHandler(function(t) code = t.sysCode end, 'EVENT_EQUIP_FAILED')\n"
        "local potion = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)\n"
        "avatar.EquipItemByIdToSlot(potion, DRESS_SLOT_MAINHAND)\n"
        "assert(code ~= nil, 'the refusal was silent')\n"
        "LogInfo(code)\n"
        "assert(unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_MAINHAND,\n"
        "                               ITEM_CONT_EQUIPMENT) ~= potion, 'it went on anyway')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(saidByTheAddon(*runtime),
             QStringList({QStringLiteral("ENUM_DressResult_WrongSlot")}));
}

// The bank, the wardrobe and the bestiary are closed, not missing: the server
// sends their contents when the player walks up to one, and a run walked up to
// nothing. The pair of answers stays consistent, which is the whole point.
void TestEmuItems::aContainerNobodyOpenedHoldsNothing() {
    const auto runtime = start(QStringLiteral(
        "for _, kind in ipairs({ITEM_CONT_DEPOSITE, ITEM_CONT_CHECKROOM, ITEM_CONT_BESTIARY}) do\n"
        "  assert(containerLib.GetSize(kind) == 0, 'a closed container has no size')\n"
        "  assert(next(containerLib.GetItems(kind)) == nil, 'and nothing in it')\n"
        "end\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The thirty yes/no questions are bound by one template, which makes them cheap
// to add and easy to get uniformly wrong -- thirty functions all answering false
// would pass any test that only asked one of them. So this asks for BOTH answers
// on both sides, from items the fixture describes differently.
void TestEmuItems::itemKindsAnswerFromTheFixtureAndNotFromAConstant() {
    const auto runtime = start(QStringLiteral(
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "local potion, blade\n"
        "for _, id in pairs(bag) do\n"
        "  local name = itemLib.GetItemInfo(id).sysName\n"
        "  if name == 'HealPotionBig' then potion = id end\n"
        "  if name == 'CursedBlade' then blade = id end\n"
        "end\n"
        "assert(potion and blade, 'the fixture lost its sample items')\n"
        // The potion is usable and stacks; the blade is a weapon and neither.
        "assert(itemLib.IsUsable(potion) == true, 'the potion is not usable')\n"
        "assert(itemLib.IsUsable(blade) == false, 'the blade is usable')\n"
        "assert(itemLib.IsWeapon(blade) == true, 'the blade is not a weapon')\n"
        "assert(itemLib.IsWeapon(potion) == false, 'the potion is a weapon')\n"
        // The three that default TRUE, so a uniform false would be caught.
        "assert(itemLib.CanDrop(potion) == true, 'the potion cannot be dropped')\n"
        "assert(itemLib.CanDrop(blade) == false, 'the cursed blade can be dropped')\n"
        "assert(itemLib.CanSendByMail(potion) == true, 'the potion cannot be mailed')\n"
        // And a flag nothing in this fixture sets, so a uniform true is caught too.
        "assert(itemLib.IsGem(potion) == false, 'the potion is a gem')\n"
        // "no such item" is a no, not a nil: the caller asked a yes/no question.
        "assert(itemLib.IsWeapon(avatar.GetId()) == false, 'a creature is a weapon')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

} // namespace

QTEST_MAIN(TestEmuItems)
#include "test_emu_items.moc"
