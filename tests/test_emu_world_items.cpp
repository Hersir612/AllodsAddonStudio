// The world an addon sees: the API wall that answers for everything the
// emulator does not model, and the fixture that answers for the little it does.
// This file: items, containers, craft and the economy.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <QtTest/QtTest>

#include "emu/addon_runtime.h"
#include "emu/api_stubs.h"
#include "emu/combat_script.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h" // the containers a fixture's bag is made of
#include "emu/world_npc.h"
#include "model/ui_addon.h"
#include "model/widget_types.h"
#include "support/addon_rig.h"

using namespace aoui;
using emu::AddonRuntime;
using emu::WorldFixture;

namespace {

class TestEmuWorldItems : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theCataloguesKeepTheirLevelsAndTheirIdKindsApart();
    void theWorkbenchMovesTheGemRatherThanPretendingTo();
    void slotsAndSerializableResourcesFollowTheClientShape();
    void aFullBagRefusesWhatWouldLeaveForNowhere();
    void theCountsOfAResourceSaturateInsteadOfWrapping();
    void stackCountsUseOnlyTheRequestedContainer();
    void couponsDescribeWhatTheirResourceBuys();
    void auctionLotsKeepTheInventoryResourceIdentity();
    void theReforgeRefusesEveryStepOutOfOrder();
    void reforgeRejectsAStackSplitAfterTheRoll();
    void reforgeKeepsOnlyTheSelectedIdentity();
    void forgeRejectsAmbiguousCurrencyBalances();
    void thePoweredWeaponContainerIsACatalogueAndNotAPile();
    void vendorTransactionsAreAtomic();
    void workshopDebitsAndDeliveryAreAtomic();
    void lootTransfersAreAtomic();
    void lootRefusalsPreserveTheBag();
    void theNpcScreenIsOneRecordAConversationAShelfAndATeleportList();
    void whatAPlayerDoesToAnItemIsRefusedWhenTheClientWouldRefuseIt();
    void whatAnItemIsFiledUnderAndWhatItGives();
    void inspectedEquipmentUsesWearerBuffs();
    void theRuneTheMetaItemAndTheCraftTool();
    void usingAnItemWhatItCostsAndWhatComesOutOfIt();
    void itemUseWaitsForTheTransactionAndConfirmsRemoval();
    void theAuctionHallSearchesBidsAndTakesALotBack();
    void auctionSessionAndPropertiesRetryFollowWorldTime();
    void movingSomethingFromOneContainerToAnother();
    void dividingWhatDroppedTheRollsAndTheIslandsVariants();

private:
    std::unique_ptr<model::UIAddon> m_addon;
    std::unique_ptr<model::WidgetForm> m_form;
    QString m_error;

    // A run over the default fixture, with `source` executed on top.
    [[nodiscard]] std::unique_ptr<AddonRuntime> start(const QString& source,
                                                      WorldFixture fixture = WorldFixture::builtin()) {
        return testsupport::startAddon(*m_addon, {.world = std::move(fixture)}, source, m_error);
    }
};

void TestEmuWorldItems::init() {
    m_form = std::make_unique<model::WidgetForm>();
    m_form->Name = "MainForm";
    m_addon = std::make_unique<model::UIAddon>();
    m_addon->Name = "WorldAddon";
    m_addon->Form.target = m_form.get();
}

void TestEmuWorldItems::itemUseWaitsForTheTransactionAndConfirmsRemoval() {
    const auto fixture = WorldFixture::fromJson(R"({"containers":[
       {"slotType":"ITEM_CONT_INVENTORY","size":2,"filled":[{"slot":1,"item":{
           "sysName":"Chest","kinds":{"usable":true,"useItemTakesActions":true},
           "enabled":false,"usages":[{},{"givenCurrency":"Coral"}],
           "useDelayMs":20,"count":2,"stackLimit":2}}]}]})");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        local item = avatar.GetInventoryItemId(1)
        assert(item and not containerLib.IsItemEnabled(item))
        avatar.UseItemAndTakeActions(item, 2)
        Global("chest", {changed=0, removed=0, item=item})
        common.RegisterEventHandler(function(p)
            assert(p.itemId == item and p.slot == 1 and p.ownerId == avatar.GetId())
            assert(p.slotType == ITEM_CONT_INVENTORY and containerLib.IsItemEnabled(item))
            assert(itemLib.GetStackInfo(item).count == 1)
            chest.changed = chest.changed + 1
            avatar.UseItemAndTakeActions(item, 1)
        end, "EVENT_CONTAINER_ITEM_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.itemId == item and p.sysName == "Chest" and p.isRemovedItem)
            assert(not avatar.GetInventoryItemId(1))
            chest.removed = chest.removed + 1
        end, "EVENT_CONTAINER_ITEM_REMOVED")
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto scenario = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":10,"do":"item-enabled","sysName":"Chest","state":true},
        {"atMs":15,"do":"item-enabled","sysName":"Chest","state":true}
    ]})");
    QVERIFY(scenario && run->playScenario(*scenario));
    run->step(10);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(containerLib.IsItemEnabled(chest.item))
        avatar.UseItemAndTakeActions(chest.item, 2, 2)
        avatar.UseItemAndTakeActions(chest.item, 2, 0/0)
        assert(containerLib.IsItemEnabled(chest.item))
        avatar.UseItemAndTakeActions(chest.item, 1, 1)
        avatar.UseItemAndTakeActions(chest.item, 2)
        assert(not containerLib.IsItemEnabled(chest.item))
        avatar.ArrangeContainerItems({[0]=1, [1]=0}, false, ITEM_CONT_INVENTORY)
        avatar.ArrangeContainerItems({}, true, ITEM_CONT_INVENTORY)
        assert(avatar.GetInventoryItemId(1) == chest.item and not avatar.GetInventoryItemId(0))
        assert(not containerLib.IsItemSlotEnabled(ITEM_CONT_INVENTORY, 1))
    )lua")));
    run->step(19);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(not containerLib.IsItemEnabled(chest.item) and itemLib.GetStackInfo(chest.item).count == 2)
    )lua")));
    run->step(1);
    QVERIFY(!run->evaluate(QStringLiteral("assert(chest.changed == 1 and chest.removed == 0)")));
    run->step(20);
    QVERIFY(run->handlerErrors().empty());
    QVERIFY(!run->evaluate(QStringLiteral("assert(chest.changed == 1 and chest.removed == 1)")));
}

void TestEmuWorldItems::slotsAndSerializableResourcesFollowTheClientShape() {
    const auto fixture = WorldFixture::fromJson(R"({"containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1,"filled":[
        {"slot":0,"item":{"sysName":"Item_Test","name":"Test","resourceIntId":123,"forceShowLevel":true,
         "level":40,"count":3,"stackLimit":20,"chargesCount":5,"stateCooldownMs":220,
         "cooldownMs":500,"durationMs":1000,"shortDescription":"Short"}}
    ]}], "npc":{"interactors":[{"name":"Vendor","stock":[
        {"item":{"sysName":"Vendor_Only","name":"Vendor item","resourceIntId":125}}
    ]}]}})");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local empty = itemLib.GetSlotFullInfo(nil)
        assert(empty.isEmpty == true and empty.enabled == true and empty.id == nil)
        local vendorResource = common.GetResourceFromIntId(125)
        assert(vendorResource and vendorResource:GetIntId() == 125)
        local _, id = next(avatar.GetInventoryItemIds())
        local slot = itemLib.GetSlotFullInfo(id)
        assert(slot.id == id and slot.enabled == true and slot.isEmpty == nil)
        assert(slot.level == 40 and slot.stackCount == 3 and slot.chargesCount == 5)
        assert(slot.cooldown == 220 and slot.duration == nil)
        assert(slot.resourceId == common.GetResourceFromIntId(123))
        assert(slot.resourceId:GetIntId() == 123 and common.GetIntIdFromResource(slot.resourceId) == 123)
        assert(common.GetResourceFromIntId(124) == nil)
        assert(itemLib.GetDescription(id).shortDescription ~= nil)
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

// enchant.EnchantInsert and EnchantExtract return NOTHING, so the only way an
// addon learns what happened is to read the item back -- which makes actually
// moving the gem the obligation here, not a nicety. The gem leaves the bag when
// it goes in and comes back when it comes out; one that stayed in both places
// would be an item this run counted twice.
void TestEmuWorldItems::theWorkbenchMovesTheGemRatherThanPretendingTo() {
    const auto runtime = start(QStringLiteral(
        "local bag = avatar.GetInventoryItemIds()\n"
        "local gem, dragonGem\n"
        "for _, id in pairs(bag) do\n"
        "  local sys = itemLib.GetItemInfo(id).sysName\n"
        "  if sys == 'Item_GemOfWrath' then gem = id end\n"
        "  if sys == 'Item_GemOfDragons' then dragonGem = id end\n"
        "end\n"
        "local armour = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR,\n"
        "                                        ITEM_CONT_EQUIPMENT)\n"
        "assert(gem ~= nil and dragonGem ~= nil and armour ~= nil, 'the fixture')\n"
        // Being an enchant and CARRYING enchants are two questions, and one flag
        // could not have said so: the gem is one and is not the other.
        "assert(enchant.IsEnchant(gem) == true, 'the gem is an enchant')\n"
        "assert(enchant.CanInsertEnchants(gem) == false, 'a gem carries no gems')\n"
        "assert(enchant.IsEnchant(armour) == false, 'the armour is not an enchant')\n"
        "assert(enchant.CanInsertEnchants(armour) == true, 'the armour carries them')\n"
        "assert(enchant.GetEnchantSlot(gem) == ENUM_EnchantSlot_Offence, 'slot')\n"
        // Every slot kind is a key, so an addon reading one the item lacks gets
        // false rather than nil.
        "local slots = enchant.GetItemSlots(armour)\n"
        "assert(slots[ENUM_EnchantSlot_Offence] == true, 'offence')\n"
        "assert(slots[ENUM_EnchantSlot_Special] == false, 'special is false, not nil')\n"
        // Stats per slot: an absent key, not an empty list, for a slot with none.
        "local stats = enchant.GetItemSlotsInfo(armour)\n"
        "assert(stats[ENUM_EnchantSlot_Offence][0] == 1, 'stats are indexed from 0')\n"
        "assert(stats[ENUM_EnchantSlot_Special] == nil, 'a slot with no stats is absent')\n"
        // The refusal names the documented reason, and the dragon gem is refused
        // for a DIFFERENT one than a gem that simply does not fit.
        "local ok = enchant.CanInsertEnchant(gem, armour)\n"
        "assert(ok.success == true and ok.cause == 'ENUM_EnchantInsertionResult_SUCCESS', 'ok')\n"
        "local no = enchant.CanInsertEnchant(dragonGem, armour)\n"
        "assert(no.success == false, 'the dragon gem fits rare armour')\n"
        "assert(no.cause == 'ENUM_EnchantInsertionResult_UNFITTED_DRESS_SLOT_UNLOCKS', no.cause)\n"
        // A carrier with nothing in it has information -- it has none -- so it
        // answers an empty table, and a thing that is not a carrier answers nil.
        "assert(#enchant.GetEnchants(armour) == 0, 'the armour starts empty')\n"
        "assert(enchant.GetEnchants(gem) == nil, 'a gem carries nothing to list')\n"
        // Now the move itself.
        "enchant.EnchantInsert(gem, armour)\n"
        "assert(enchant.GetEnchants(armour)[0] == gem, 'the gem did not go in')\n"
        "local left = avatar.GetInventoryItemIds()\n"
        "for _, id in pairs(left) do assert(id ~= gem, 'the gem is in two places') end\n"
        "enchant.EnchantExtract(armour, ENUM_EnchantSlot_Offence)\n"
        "assert(#enchant.GetEnchants(armour) == 0, 'the gem did not come out')\n"
        "local back = false\n"
        "for _, id in pairs(avatar.GetInventoryItemIds()) do if id == gem then back = true end end\n"
        "assert(back, 'the gem was lost on the way out')\n"
        // Runes: only the six rune slots answer, and the three of a kind open at
        // different levels -- one level for all of them would grey out none.
        "assert(runeLib.GetSlotInfo(DRESS_SLOT_ARMOR) == nil, 'armour is not a rune slot')\n"
        "local first = runeLib.GetSlotInfo(DRESS_SLOT_OFFENSIVERUNE1)\n"
        "local third = runeLib.GetSlotInfo(DRESS_SLOT_OFFENSIVERUNE3)\n"
        "assert(first.isOffensive == true and first.requiredLevel == 1, 'the first slot')\n"
        "assert(third.requiredLevel > first.requiredLevel, 'all three open at once')\n"
        "assert(runeLib.GetSlotInfo(DRESS_SLOT_DEFENSIVERUNE1).isOffensive == false, 'defence')\n"
        // The bonus shifts the SPLIT between the two currencies, not the total.
        "local plain = runeLib.GetCombinePrice(nil, 0, 1)\n"
        "local bonus = runeLib.GetCombinePrice(nil, 5, 1)\n"
        "assert(bonus.goldDust < plain.goldDust, 'the bonus bought no dust')\n"
        "assert(bonus.crystalCrumb > plain.crystalCrumb, 'the bonus cost no crumb')\n"
        "assert(runeLib.GetCombinePrice(nil, 0, 3).goldDust == plain.goldDust * 3, 'count')\n"
        "local samples = runeLib.GetCommonInfo()\n"
        "assert(userMods.FromWString(itemLib.GetItemInfo(samples.goldDust).name) ==\n"
        "       'Золотая пыль', 'the sample is the item itself')\n"
        // The customization session: the fixture put the run at a bench.
        "assert(customizationLib.IsActive() == true, 'nobody is at the bench')\n"
        "local active = customizationLib.GetActiveSlotInfo()\n"
        "assert(active.slot == DRESS_SLOT_ARTIFACT1, 'the wrong slot')\n"
        "assert(active.sysSlot == 'DRESS_SLOT_ARTIFACT1', 'the string form')\n"
        "assert(active.itemId == nil, 'the slot starts empty')\n"
        "customizationLib.InstallItem(gem)\n"
        "assert(customizationLib.GetActiveSlotInfo().itemId == gem, 'install did nothing')\n"
        "customizationLib.UninstallItem()\n"
        "assert(customizationLib.GetActiveSlotInfo().itemId == nil, 'uninstall did nothing')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// "How many of these do I have" adds the stacks up across every container. The
// counts come from the fixture, so two stacks of the widest count must answer
// the widest count -- not a negative number, which is what a signed sum that
// overflows lands on (and what it is undefined to do at all).
void TestEmuWorldItems::theCountsOfAResourceSaturateInsteadOfWrapping() {
    WorldFixture fixture = WorldFixture::builtin();
    const auto bag = std::ranges::find(fixture.containers, emu::ItemContainer::Inventory,
                                       &emu::FixtureContainer::slotType);
    QCOMPARE_NE(bag, fixture.containers.end());
    QVERIFY(!bag->filled.empty());
    emu::FixtureItem heap = bag->filled.front().second;
    heap.sysName = QStringLiteral("Item_Heap");
    heap.resourceId = QStringLiteral("Resource_Heap");
    heap.count = std::numeric_limits<int>::max();
    heap.stackLimit = heap.count;
    int placed = 0;
    constexpr int kStacks = 2;
    for (int slot = 0; slot < bag->size && placed < kStacks; ++slot)
        if (std::ranges::find(bag->filled, slot, &std::pair<int, emu::FixtureItem>::first) ==
            bag->filled.end()) {
            emu::FixtureItem stack = heap;
            stack.sysName += QString::number(slot);
            bag->filled.emplace_back(slot, std::move(stack));
            ++placed;
        }
    QCOMPARE(placed, kStacks);
    const auto runtime =
        start(QStringLiteral("local heap\n"
                             "for _, id in pairs(avatar.GetInventoryItemIds()) do\n"
                             "  if string.sub(itemLib.GetItemInfo(id).sysName, 1, 9) == "
                             "'Item_Heap' then heap = id end\n"
                             "end\n"
                             "assert(heap ~= nil, 'the fixture')\n"
                             "assert(itemLib.GetOverallStackCount(heap) == 2, 'two stacks')\n"
                             "local all = itemLib.GetOverallCount(heap)\n"
                             "assert(all == 2147483647, 'overall: ' .. tostring(all))\n"
                             "local resource = itemLib.GetResourceId(heap)\n"
                             "local stacked = containerLib.GetResourceItemStackCount(resource, "
                             "ITEM_CONT_INVENTORY)\n"
                             "assert(stacked == 2147483647, 'by resource: ' .. tostring(stacked))\n"
                             "assert(containerLib.GetSimilarItemStackCount(heap, "
                             "ITEM_CONT_INVENTORY) == 2147483647)\n"),
              std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    static_cast<void>(runtime);
}

void TestEmuWorldItems::stackCountsUseOnlyTheRequestedContainer() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers": [
          {"slotType":"ITEM_CONT_INVENTORY","size":12,"filled":[
            {"slot":0,"item":{"sysName":"FirstRing","resourceId":"Ring","count":2}},
            {"slot":3,"item":{"sysName":"SecondRing","resourceId":"Ring","count":3}},
            {"slot":4,"item":{"sysName":"Ring","level":2}},
            {"slot":5,"item":{"sysName":"Ring","quality":"ITEM_QUALITY_RARE"}},
            {"slot":6,"item":{"sysName":"Ring","cursed":true}},
            {"slot":7,"item":{"sysName":"Ring","bound":true}},
            {"slot":11,"item":{"sysName":"FirstRing","resourceId":"OtherRing"}}]},
          {"slotType":"ITEM_CONT_DEPOSITE","size":1,"filled":[
            {"slot":0,"item":{"sysName":"BankRing","resourceId":"Ring","count":7}}]}],
        "equipment": [{"slotType":"ITEM_CONT_EQUIPMENT","worn":[
          {"slot":"DRESS_SLOT_RING1","item":{"sysName":"Ring"}},
          {"slot":"DRESS_SLOT_RING2","item":{"sysName":"Ring","bound":true}}]}]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local bag, bank, worn = ITEM_CONT_INVENTORY, ITEM_CONT_DEPOSITE, ITEM_CONT_EQUIPMENT
        local sample = containerLib.GetItem(bag, 0)
        local resource = itemLib.GetResourceId(sample)
        assert(apitype(resource) == 'ItemId')
        local byResource = containerLib.GetResourceItemStackCount
        local similar = containerLib.GetSimilarItemStackCount
        for _, id in ipairs({sample, resource}) do
          assert(byResource(id, bag) == 9, 'all stacks of the resource, including those after a hole')
          assert(byResource(id, bank) == 0, 'bank data are not open')
          local matches = containerLib.GetAllResourceItemIds(bag, id)
          assert(#matches == 6 and matches[1] == sample)
          assert(containerLib.GetAllResourceItemIds(bank, id) == nil)
          assert(#containerLib.GetAllResourceItemIds(worn, id) == 2)
          assert(byResource(id, worn) == 2, 'both worn rings')
          assert(byResource(id, ITEM_CONT_CHECKROOM) == 0, 'empty container')
        end
        assert(similar(sample, bag) == 5, 'only the two matching stacks')
        assert(similar(sample, bank) == 0, 'bank data are not open')
        local matches = containerLib.GetAllSimilarItemIds(bag, sample)
        assert(#matches == 2 and matches[1] == sample and matches[2] == containerLib.GetItem(bag, 3))
        assert(containerLib.GetFirstSimilarItemId(bag, matches[2]) == sample)
        assert(#containerLib.GetAllSimilarItemIds(worn, sample) == 1)
        assert(similar(sample, worn) == 1, 'only the unbound worn ring')
        assert(similar(containerLib.GetItem(bag, 7), bag) == 1, 'only the bound stack')
        assert(similar(resource, bag) == 0, 'a resource has no instance to compare')
    )"),
                               std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

void TestEmuWorldItems::couponsDescribeWhatTheirResourceBuys() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":4,"filled":[
          {"slot":0,"item":{"sysName":"Badge","resourceId":"Ordinary"}},
          {"slot":1,"item":{"sysName":"Badge","resourceId":"Coupon","couponItems":["Potion","Unowned"]}},
          {"slot":2,"item":{"sysName":"Potion","resourceId":"Healing"}},
          {"slot":3,"item":{"sysName":"EmptyCoupon","coupon":true}}
        ]}]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local function resource(slot)
          return itemLib.GetResourceId(containerLib.GetItem(ITEM_CONT_INVENTORY, slot))
        end
        local info = itemLib.GetCouponInfo
        local ordinary = info(resource(0))
        assert(ordinary.isCoupon == false and ordinary.items == nil)
        local coupon = info(resource(1))
        assert(coupon.isCoupon == true and #coupon.items == 2 and coupon.items[0] == nil)
        assert(apitype(coupon.items[1]) == 'ItemId' and coupon.items[1] == resource(2))
        assert(not coupon.items[1]:IsEqual(containerLib.GetItem(ITEM_CONT_INVENTORY, 2)))
        assert(apitype(coupon.items[2]) == 'ItemId' and coupon.items[1] ~= coupon.items[2])
        local unowned = info(coupon.items[2])
        assert(unowned.isCoupon == false and unowned.items == nil)
        local empty = info(resource(3))
        assert(empty.isCoupon == true and next(empty.items) == nil)
        assert(info(nil) == nil and info(containerLib.GetItem(ITEM_CONT_INVENTORY, 1)) == nil)
    )"),
                               std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

void TestEmuWorldItems::auctionLotsKeepTheInventoryResourceIdentity() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":3,"filled":[
          {"slot":0,"item":{"sysName":"HealPotionBig","resourceId":"Healing","count":4,"coupon":true}},
          {"slot":1,"item":{"sysName":"Badge","resourceId":"Silver","count":2}},
          {"slot":2,"item":{"sysName":"Badge","resourceId":"Gold","count":3,"coupon":true}}
        ]}],
        "auctionLots":[
          {"itemSysName":"HealPotionBig","startPrice":10},
          {"itemSysName":"Badge","itemResourceId":"Silver","startPrice":20},
          {"itemSysName":"Badge","startPrice":40}
        ]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"(
        local bag = ITEM_CONT_INVENTORY
        auction.CreateForItem(containerLib.GetItem(bag, 2), 30, -1, AUCTION_CREATETIME_HOURS24)
        auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
        common.RegisterEventHandler(function()
        local listed = {}
        for _, lot in pairs(auction.GetAuctions()) do
          local offer = auction.GetAuctionInfo(lot)
          listed[offer.startPrice] = offer.itemId
        end
        local function check(slot, price, count, coupon)
          local id = listed[price]
          assert(apitype(id) == 'ItemId')
          assert(containerLib.GetResourceItemStackCount(id, bag) == count)
          assert(itemLib.GetCouponInfo(id).isCoupon == coupon)
          local byId = {[id] = true}
          assert(byId[itemLib.GetResourceId(containerLib.GetItem(bag, slot))], 'same Lua key')
        end
        check(0, 10, 4, true)
        check(1, 20, 2, false)
        check(2, 30, 3, true)
        assert(listed[20] ~= listed[30], 'same sysName, distinct resources')
        assert(containerLib.GetResourceItemStackCount(listed[40], bag) == 0, 'ambiguous name is not a stack')
        end, "EVENT_AUCTION_SEARCH_RESULT")
    )"),
                               std::move(*fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(16);
    const auto& errors = runtime->bus().errors();
    QVERIFY2(errors.empty(), qPrintable(errors.empty() ? QString() : errors.front().message));
    QVERIFY(runtime != nullptr);
}

// Taking something off and taking an enchant out both end in the bag, and a
// full bag is a state the fixture can be in. Either move asks for the slot
// BEFORE the item leaves where it is: one that asked afterwards took the item
// off into nowhere -- no longer worn, not in the bag, and no event to say so.
void TestEmuWorldItems::aFullBagRefusesWhatWouldLeaveForNowhere() {
    WorldFixture fixture = WorldFixture::builtin();
    const auto bag = std::ranges::find(fixture.containers, emu::ItemContainer::Inventory,
                                       &emu::FixtureContainer::slotType);
    QCOMPARE_NE(bag, fixture.containers.end());
    QVERIFY(!bag->filled.empty());
    for (int slot = 0; slot < bag->size; ++slot)
        if (std::ranges::find(bag->filled, slot, &std::pair<int, emu::FixtureItem>::first) ==
            bag->filled.end()) {
            emu::FixtureItem filler = bag->filled.front().second;
            filler.sysName = QStringLiteral("Item_Filler%1").arg(slot);
            filler.resourceId.clear();
            bag->filled.emplace_back(slot, std::move(filler));
        }
    const auto runtime = start(QStringLiteral(
        "local gem\n"
        "for _, id in pairs(avatar.GetInventoryItemIds()) do\n"
        "  if itemLib.GetItemInfo(id).sysName == 'Item_GemOfWrath' then gem = id end\n"
        "end\n"
        "local armour = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR,\n"
        "                                        ITEM_CONT_EQUIPMENT)\n"
        "local other\n"
        "for _, id in pairs(unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)) do\n"
        "  if id ~= armour then other = id break end\n"
        "end\n"
        "assert(gem ~= nil and armour ~= nil and other ~= nil, 'the fixture')\n"
        "local function worn(id)\n"
        "  for _, w in pairs(unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)) do\n"
        "    if w == id then return true end\n"
        "  end\n"
        "  return false\n"
        "end\n"
        "Global('dressChanged', 0)\n"
        "common.RegisterEventHandler(function() dressChanged = dressChanged + 1 end,"
        " 'EVENT_UNIT_EQUIPMENT_CHANGED')\n"
        // The bag is full, so taking anything off is refused -- and refused
        // with the item still on.
        "avatar.UnequipItem(other)\n"
        "assert(dressChanged == 0, 'a full bag took one more')\n"
        "assert(worn(other), 'taken off into nowhere')\n"
        // The gem going in frees its slot, and taking `other` off fills it.
        "enchant.EnchantInsert(gem, armour)\n"
        "assert(enchant.GetEnchants(armour)[0] == gem, 'the gem did not go in')\n"
        "avatar.UnequipItem(other)\n"
        "assert(dressChanged == 1 and not worn(other), 'the freed slot refused it')\n"
        // Full again: the gem stays in the armour rather than leaving it.
        "enchant.EnchantExtract(armour, ENUM_EnchantSlot_Offence)\n"
        "assert(enchant.GetEnchants(armour)[0] == gem, 'extracted into nowhere')\n"
        "for _, id in pairs(avatar.GetInventoryItemIds()) do\n"
        "  assert(id ~= gem, 'the gem is in two places')\n"
        "end\n"),
        std::move(fixture));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
}

// The reforge is a SEQUENCE, and every one of its four calls answers a success
// flag. That is what makes the order testable rather than a convention: an
// addon that calls MakeReforge without a recipe has to be told false, because
// answering true would have it wait for variants that never come.
void TestEmuWorldItems::reforgeRejectsAStackSplitAfterTheRoll() {
    const auto runtime = start(QStringLiteral(R"lua(
        local bag = avatar.GetInventoryItemId
        local source = bag(0)
        assert(itemLib.GetStackInfo(source).count == 12)
        assert(craft.SetReforgeRecipe(craft.GetReforgeInfo(source, true).recipe, source))
        assert(craft.PutReforgeComponent(0, bag(1)) and craft.MakeReforge())
        local variants = craft.GetReforgeVariants()
        containerLib.MoveItem(source, ITEM_CONT_INVENTORY, 2, 11)
        local split = bag(2)
        local failed, ready = 0, 0
        common.RegisterEventHandler(function() failed = failed + 1 end, "EVENT_REFORGE_RESULT_FAIL")
        common.RegisterEventHandler(function() ready = ready + 1 end, "EVENT_REFORGE_RESULT_READY")
        assert(not craft.FinishReforge(1) and failed == 1 and ready == 0)
        assert(bag(0) == source and bag(2) == split)
        assert(itemLib.GetStackInfo(source).count == 1 and itemLib.GetStackInfo(split).count == 11)
        assert(not craft.GetReforgeVariants() and not craft.GetReforgeRecipe())
        for _,id in ipairs(variants) do assert(not itemLib.IsItem(id)) end
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime != nullptr);
}

void TestEmuWorldItems::reforgeKeepsOnlyTheSelectedIdentity() {
    emu::ItemWorld items;
    const auto name = QStringLiteral("Reforged");
    emu::FixtureItem item{};
    item.sysName = name;
    const auto stale = items.previewReforge(item);
    QVERIFY(stale.has_value());
    QVERIFY(items.findBySysName(name) == nullptr);
    items.endReforge(std::nullopt);
    for (int n = 0; n < 128; ++n) {
        const auto preview = items.previewReforge(item);
        QVERIFY(preview.has_value());
        QVERIFY(items.find(*stale) == nullptr);
        items.endReforge(std::nullopt);
        QVERIFY(items.entries().empty());
        QVERIFY(items.find(*preview) == nullptr);
    }
    const auto selected = items.previewReforge(item);
    QVERIFY(selected.has_value());
    items.endReforge(selected);
    QCOMPARE(items.entries().size(), 1U);
    QCOMPARE(items.idBySysName(name), selected);
    QCOMPARE(items.findBySysName(name), items.find(*selected));
    QVERIFY(items.find(emu::ItemId{}) == nullptr);
    QVERIFY(items.find(*stale) == nullptr);
}

void TestEmuWorldItems::forgeRejectsAmbiguousCurrencyBalances() {
    const auto fixture = WorldFixture::fromJson(R"({
        "money":500,
        "currencies":[{"sysName":"Token","value":10},{"sysName":"Token","value":0}],
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2,
            "filled":[{"slot":0,"item":{"sysName":"Ore"}}]}],
        "craft":{"forgeTierOrder":["Bronze"],"forgeRecipes":[
            {"sysName":"Anchor","tier":"Bronze","result":"AnchorItem","resources":["Ore"],
             "price":120,"altCurrencies":[{"currency":"Token","count":5}]}],
            "samples":[{"sysName":"AnchorItem"}]}
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local recipe = craft.GetForgeRecipes()[1]
        local info = craft.GetForgeRecipeInfo(recipe)
        local ore = avatar.GetInventoryItemId(0)
        assert(info.available and info.altCurrencies[1].count == 5 and ore)
        assert(not craft.MakeForge(info.tierResource, recipe, {[0]={ore}}))
        assert(avatar.GetMoney() == 500 and avatar.GetInventoryItemId(0) == ore)
        assert(not avatar.GetInventoryItemId(1))
    )lua"),
                               *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(runtime && runtime->world());
    const auto& currencies = runtime->world()->settings().currencies;
    QCOMPARE(currencies.size(), 2U);
    QCOMPARE(currencies.front().value, 10);
    QCOMPARE(currencies.back().value, 0);
}

void TestEmuWorldItems::theReforgeRefusesEveryStepOutOfOrder() {
    const auto runtime = start(QStringLiteral(
        "local bag = avatar.GetInventoryItemIds()\n"
        "assert(#bag > 0, 'the bag is empty')\n"
        // Nothing is set, so everything downstream refuses.
        "assert(craft.GetReforgeRecipe() == nil, 'a recipe out of nowhere')\n"
        "assert(craft.PutReforgeComponent(0, bag[1]) == false, 'a slot without a recipe')\n"
        "assert(craft.MakeReforge() == false, 'a roll without a recipe')\n"
        "assert(craft.GetReforgeVariants() == nil, 'variants without a roll')\n"
        "assert(craft.FinishReforge(1) == false, 'a choice without variants')\n"
        // The info comes first, and its two modes are priced differently.
        "local offence = craft.GetReforgeInfo(bag[1], true)\n"
        "local defence = craft.GetReforgeInfo(bag[1], false)\n"
        "assert(offence.price ~= defence.price, 'both modes cost the same')\n"
        "assert(common.GetApiType(offence.recipe) == 'ReforgeResourceId', 'recipe kind')\n"
        "assert(#offence.resources == 1, 'the catalyst')\n"
        // Now in order.
        "assert(craft.SetReforgeRecipe(offence.recipe, bag[1]) == true, 'set')\n"
        "assert(craft.GetReforgeRecipe().recipe == offence.recipe, 'read back')\n"
        "assert(craft.MakeReforge() == false, 'a roll with no components')\n"
        "assert(craft.PutReforgeComponent(0, bag[1]) == true, 'put')\n"
        "assert(craft.GetReforgeComponent(0) ~= nil, 'the slot is filled')\n"
        "assert(craft.GetReforgeComponent(1) == nil, 'an empty slot')\n"
        // "от 0 до 7" -- the range is the card's, so 8 is not a slot.
        "assert(craft.PutReforgeComponent(8, bag[1]) == false, 'slot 8 does not exist')\n"
        "assert(craft.MakeReforge() == true, 'roll')\n"
        "local variants = craft.GetReforgeVariants()\n"
        "assert(#variants == 3, 'variants: ' .. tostring(#variants))\n"
        // A choice past the end names a variant nobody made.
        "assert(craft.FinishReforge(4) == false, 'a fourth variant')\n"
        "assert(craft.FinishReforge(0) == true, 'refusing the results is a choice')\n"
        // The sitting is over, so the whole sequence refuses again.
        "assert(craft.GetReforgeRecipe() == nil, 'the sitting outlived its end')\n"
        "assert(craft.GetReforgeVariants() == nil, 'variants outlived the sitting')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldItems::theCataloguesKeepTheirLevelsAndTheirIdKindsApart() {
    const auto runtime = start(QStringLiteral(
        // The auction: a lot's item is a LISTING, not something in the bag, so
        // its itemId is a resource rather than a bag id.
        //
        // Nothing is listed until somebody searches -- "если запрос не был
        // произведён, вернёт пустую таблицу" -- and that is the whole
        // difference between the hall's catalogue and what an addon draws.
        "assert(auction.GetAuctionsCount() == 0, 'nobody has searched yet')\n"
        "auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)\n"
        "common.RegisterEventHandler(function()\n"
        "local lots = auction.GetAuctions()\n"
        "assert(auction.GetAuctionsCount() == 2, 'lots')\n"
        "assert(lots[0] ~= nil, 'the lot list is indexed from 0')\n"
        "local lot = auction.GetAuctionInfo(lots[0])\n"
        "assert(common.GetApiType(lot.itemId) == 'ItemId', 'a lot names an item resource')\n"
        "assert(lot.currentBid >= lot.startPrice, 'a bid below the asking price')\n"
        "assert(userMods.FromWString(lot.sellerName) == 'Милана', 'seller')\n"
        "end, 'EVENT_AUCTION_SEARCH_RESULT')\n"
        // The wardrobe: three levels, three id kinds. Found by NAME rather than
        // by position, so that adding a category to the fixture cannot silently
        // repoint an assertion at a different part of the tree.
        "local cats = checkroomLib.GetCategories()\n"
        "assert(#cats == 3, 'categories: ' .. tostring(#cats))\n"
        "local byName = {}\n"
        "for _, c in ipairs(cats) do byName[userMods.FromWString(c:GetInfo().name)] = c end\n"
        "assert(common.GetApiType(cats[1]) == 'CheckRoomCategoryId', 'category kind')\n"
        "local colls = checkroomLib.GetCollections(byName['Плащи'])\n"
        "assert(common.GetApiType(colls[1]) == 'CheckRoomCollectionId', 'collection kind')\n"
        // Handing the wrong level in answers empty, not half a tree.
        "assert(#checkroomLib.GetCollections(colls[1]) == 0, 'a collection read as a category')\n"
        "assert(#checkroomLib.GetItems(byName['Плащи']) == 0, 'a category read as a collection')\n"
        "local pieces = checkroomLib.GetItems(colls[1])\n"
        "assert(#pieces == 2, 'pieces: ' .. tostring(#pieces))\n"
        "assert(checkroomLib.IsItemEquipped(pieces[1]) == true, 'the steel cloak is worn')\n"
        "assert(checkroomLib.IsItemEquipped(pieces[2]) == false, 'the crimson one is not')\n"
        // A category with no collections is a real state, not an error.
        "assert(#checkroomLib.GetCollections(byName['Головные уборы']) == 0, 'hats are empty')\n"
        // The row a wardrobe panel draws, without asking itemLib about a piece.
        "local rows = checkroomLib.GetSortedItemsInfo(colls[1])\n"
        "assert(#rows == 2 and rows[1].dressSlot == DRESS_SLOT_CLOAK, 'the cloak slot')\n"
        "assert(rows[2].quality == ITEM_QUALITY_EPIC, 'the crimson one is epic')\n"
        "assert(rows[2].hideNotLearned == true and rows[1].hideNotLearned == false, 'hiding')\n"
        "assert(common.GetApiType(rows[1].icon) == 'TextureId', 'icon')\n"
        // Both levels of the answer or neither -- and a piece the wardrobe does
        // not hold gets neither.
        "local where = checkroomLib.GetItemCategories(pieces[1])\n"
        "assert(where.categoryId ~= nil and where.collectionId ~= nil, 'both levels')\n"
        "assert(userMods.FromWString(where.categoryId:GetInfo().name) == 'Плащи', 'category')\n"
        "assert(checkroomLib.IsCheckroomItem(pieces[1]) == true, 'a wardrobe piece')\n"
        "assert(checkroomLib.IsCheckroomItem(colls[1]) == false, 'a collection is not a piece')\n"
        // The plural forms key their answer BY ID, not by position.
        // A numeric ObjectId may coincide with a list index. Reordering
        // the input must leave both answers keyed by the same ids.
        "assert(type(pieces[1]) == 'number' and type(pieces[2]) == 'number')\n"
        "for _, pair in ipairs({pieces, {pieces[2], pieces[1]}}) do\n"
        "  local worn = checkroomLib.IsItemsEquipped(pair)\n"
        "  assert(worn[pieces[1]] == true and worn[pieces[2]] == false, 'keyed by id')\n"
        "end\n"
        // Putting one on takes the other off: they share a dress slot.
        "checkroomLib.EquipItem(pieces[2])\n"
        "assert(checkroomLib.IsItemEquipped(pieces[2]) == true, 'the crimson one went on')\n"
        "assert(checkroomLib.IsItemEquipped(pieces[1]) == false, 'the steel one came off')\n"
        // The window: a state Open/Close own, which is what makes them writers.
        "assert(checkroomLib.IsOpened() == false, 'a run does not stand at a wardrobe')\n"
        "checkroomLib.Open()\n"
        "assert(checkroomLib.IsOpened() == true, 'Open did nothing')\n"
        "checkroomLib.Close()\n"
        "assert(checkroomLib.IsOpened() == false, 'Close did nothing')\n"
        // Spells live in the same tree, and one of them is deliberately not in
        // the spellbook -- spellLib still has to describe it, because a SpellId
        // is a resource and a resource exists whether or not you have bought it.
        "local auras = checkroomLib.GetSpells(checkroomLib.GetCollections(byName['Дары'])[1])\n"
        "assert(#auras == 3, 'auras: ' .. tostring(#auras))\n"
        "assert(#checkroomLib.GetItems(checkroomLib.GetCollections(byName['Дары'])[1]) == 0,\n"
        "       'the aura collection holds no outfit pieces')\n"
        "assert(avatar.HasSpell(auras[3]) == false, 'the third aura is unlearned')\n"
        "assert(checkroomLib.IsHideSpellWhileNotLearned(auras[3]) == true, 'hidden until bought')\n"
        "assert(checkroomLib.IsHideSpellWhileNotLearned(auras[1]) == false, 'the others show')\n"
        "assert(spellLib.GetState(auras[3]).enabled == false, 'an unlearned spell is off')\n"
        "assert(userMods.FromWString(spellLib.GetDescription(auras[3]).name) ==\n"
        "       'Аура Неостановимого Прогресса', 'an unlearned spell still has a name')\n"
        "assert(spellLib.GetState(auras[2]).isActive == true, 'the Forest aura is on')\n"
        // Medals: a list that answers NIL when empty, and a finish date of zero
        // for one still in progress.
        "local medals = medalsLib.GetMedals()\n"
        "assert(medals ~= nil and medals[0] ~= nil, 'medals are indexed from 0')\n"
        "assert(medalsLib.GetMedalInfo(medals[0]).finishDate > 0, 'the earned one')\n"
        "assert(medalsLib.GetMedalInfo(medals[1]).finishDate == 0, 'the unearned one')\n"
        "assert(medalsLib.GetMedalInfo(medals[1]).canLink == false, 'cannot boast yet')\n"
        // Tutorials: categories are derived from what the tutorials name, so a
        // category with nothing in it cannot exist.
        "local tutCats = tutorialLib.GetCategories()\n"
        "assert(#tutCats == 2, 'tutorial categories: ' .. tostring(#tutCats))\n"
        "assert(#tutorialLib.GetCategoryContent(tutCats[1]) == 2, 'two basics')\n"
        // SEVEN returns, not a table -- the card lists them one per line.
        "local sys, view, run, forced, unlearnable, minLevel = tutorialLib.GetTutorialInfo("
        "tutorialLib.GetTutorialBySysName('Tut_Movement'))\n"
        "assert(sys == 'Tut_Movement', 'sysName: ' .. tostring(sys))\n"
        "assert(forced == true and minLevel == 1, 'the forced one')\n"
        // The board: sections carry their own length limit, and a poster with
        // no guild has no guild field at all.
        "local sections = bulletinBoard.GetSectionInfos()\n"
        "assert(sections[0].sysName == 'Board_Group', 'sections are indexed from 0')\n"
        "assert(sections[0].lengthLimit == 180, 'per-section limit')\n"
        "assert(bulletinBoard.GetPost(0).guild ~= nil, 'the first poster is in a guild')\n"
        "assert(bulletinBoard.GetPost(1).guild == nil, 'the second is not')\n"
        "assert(bulletinBoard.GetPost(9) == nil, 'a post that is not there')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    runtime->step(16);
    const auto& errors = runtime->bus().errors();
    QVERIFY2(errors.empty(), qPrintable(errors.empty() ? QString() : errors.front().message));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The powered-weapon container is a CATALOGUE: nothing in it is owned, and the
// whole library goes quiet outside a mission -- which is what an event nobody
// named means.
void TestEmuWorldItems::thePoweredWeaponContainerIsACatalogueAndNotAPile() {
    const auto runtime = start(QStringLiteral(
        "local event = poweredLSWeaponsLib.GetEvent()\n"
        "assert(apitype(event) == 'RuleId', 'the event is not a rule')\n"
        "local items = poweredLSWeaponsLib.GetItems()\n"
        "assert(#items == 2, 'two catalogue entries')\n"
        "assert(userMods.FromWString(itemLib.GetName(items[1].item)) =="
        " 'Заряженный клинок', 'the first entry')\n"
        "assert(items[1].inactiveItem ~= nil, 'the greyed-out version')\n"
        "assert(items[2].inactiveItem == nil, 'the shield has no greyed version')\n"
        "assert(#poweredLSWeaponsLib.GetEventItemsList() == 2, 'the event list')\n"
        // Worn BY KIND: "этот или такой-же предмет надет".
        "assert(poweredLSWeaponsLib.IsItemEquipped(items[1].item) == true, 'the blade is off')\n"
        "assert(poweredLSWeaponsLib.IsItemEquipped(items[2].item) == false, 'the shield is on')\n"
        "assert(poweredLSWeaponsLib.IsItemInPoweredContainer(items[2].item) == true, 'held')\n"
        "Global('changed', 0)\n"
        "common.RegisterEventHandler(function() changed = changed + 1 end,"
        " 'EVENT_POWEREDLSWEAPONS_CHANGED')\n"
        "poweredLSWeaponsLib.EquipItem(items[2].item)\n"
        "assert(poweredLSWeaponsLib.IsItemEquipped(items[2].item) == true, 'putting it on')\n"
        // Putting on what is already worn changes nothing and says nothing.
        "poweredLSWeaponsLib.EquipItem(items[2].item)\n"
        "assert(changed == 1, 'a no-op announced a change')\n"
        "poweredLSWeaponsLib.UnequipItem(items[1].item)\n"
        "assert(poweredLSWeaponsLib.IsItemEquipped(items[1].item) == false, 'taking it off')\n"
        "assert(changed == 2, 'taking it off was silent')\n"
        // The replacement is asked BY PAIR: a power item and an item class.
        "local weapon = itemLib.GetClass(items[1].item)\n"
        "local stand = poweredLSWeaponsLib.GetItemToReplace(items[1].item, weapon)\n"
        "assert(userMods.FromWString(itemLib.GetName(stand)) == 'Обычный клинок', 'the stand-in')\n"
        "assert(poweredLSWeaponsLib.GetItemToReplace(items[2].item, weapon) == nil,"
        " 'a pair nothing answers')\n"
        // An item that is not in the catalogue is refused by both the writers
        // and the question about the container.
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "local outsider = nil\n"
        "for _, id in pairs(bag) do outsider = id break end\n"
        "assert(outsider ~= nil, 'the bag is empty')\n"
        "assert(poweredLSWeaponsLib.IsItemInPoweredContainer(outsider) == false, 'an outsider')\n"
        "poweredLSWeaponsLib.EquipItem(outsider)\n"
        "assert(changed == 2, 'an outsider was worn')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The NPC screen. An interactive object is described by ONE record that says at
// once what every service button should do, and everything else -- the
// conversation, the shelf, the teleport list -- hangs off whoever is being
// talked to.
void TestEmuWorldItems::theNpcScreenIsOneRecordAConversationAShelfAndATeleportList() {
    const auto runtime = start(QStringLiteral(
        // Several of these lists are indexed from ZERO, where # counts nothing:
        // it stops at the first nil looking from 1. Counted by hand, as the
        // cards' own examples do with GetTableSize.
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // The record, asked ABOUT a thing over there.
        "local list = avatar.GetUnitList()\n"
        "local vendor, master = nil, nil\n"
        "for _, id in pairs(list) do\n"
        "  local name = userMods.FromWString(object.GetName(id))\n"
        "  if name == 'Торговец Ждан' then vendor = id end\n"
        "  if name == 'Мастер телепорта Ирма' then master = id end\n"
        "end\n"
        "assert(vendor ~= nil and master ~= nil, 'the two NPCs are not in the world')\n"
        "local info = object.GetInteractorInfo(vendor)\n"
        "assert(info.interactorId == vendor, 'the record lost its object')\n"
        "assert(info.isVendor == true and info.isRawVendor == true, 'a trader')\n"
        "assert(info.vendorType == VENDOR_USABLE_ITEMS, 'what kind of trader')\n"
        "assert(info.isTeleportMaster == false, 'a trader is not a teleport master')\n"
        "assert(info.hasCues == true and info.hasInteraction == true, 'it has something')\n"
        // extended is keyed BY THE CONSTANT, not by its name.
        "assert(info.extended[INTERACTION_BADGE] == true, 'the extra service')\n"
        "assert(info.extended[INTERACTION_HERALD] == false, 'a service it does not offer')\n"
        "assert(object.IsVendor(vendor) == true, 'the short question')\n"
        "assert(object.IsVendor(master) == false, 'the master is a vendor')\n"
        // The dummy offers nothing, and its record says so with one flag.
        "local dummy = avatar.GetTarget()\n"
        "local merchant, corpse = nil, nil\n"
        "for _, id in pairs(avatar.GetUnitList()) do\n"
        "  local name = userMods.FromWString(object.GetName(id))\n"
        "  if name == 'Торговец Ждан' then merchant = id end\n"
        "  if name == 'Волк чащи' then corpse = id end\n"
        "end\n"
        "assert(merchant ~= nil and corpse ~= nil, 'the merchant or the corpse is missing')\n"
        "assert(object.GetInteractorInfo(dummy).hasInteraction == false, 'the dummy offers')\n"
        "assert(object.GetInteractorInfo(avatar.GetId()) == nil, 'the avatar is an NPC')\n"
        // The quest marks: four lists, and the book's own id when it holds one.
        "local quests = object.GetInteractorQuests(vendor)\n"
        "assert(quests.readyToGive[0] ~= nil, 'the quest lists are indexed from 1')\n"
        "assert(avatar.GetQuestInfo(quests.readyToAccept[0]) ~= nil, 'a quest the book holds')\n"
        "assert(quests.soonToAccept[0] == nil, 'a list with nothing in it')\n"
        // Nobody is being talked to yet, and every reader says so.
        "assert(avatar.IsTalking() == false, 'a conversation nobody started')\n"
        "assert(avatar.GetInterlocutor() == nil, 'an interlocutor out of nowhere')\n"
        "assert(avatar.GetInteractorCue() == nil, 'a line with nobody speaking')\n"
        "assert(avatar.IsInteractorVendor() == false, 'nobody is a vendor')\n"
        // Starting a conversation, and then asking what it offers.
        "Global('talks', 0)\n"
        "common.RegisterEventHandler(function() talks = talks + 1 end, 'EVENT_TALK_STARTED')\n"
        "avatar.StartInteract(vendor)\n"
        "assert(talks == 1 and avatar.IsTalking() == true, 'the talk did not start')\n"
        "assert(avatar.GetInterlocutor() == vendor, 'talking to somebody else')\n"
        // "необходимо вызывать после EVENT_INTERACTION_STARTED": until the
        // request, there is no record and no line.
        "assert(avatar.GetInteractorInfo() == nil, 'the record came unasked')\n"
        "assert(avatar.HasInteractorCue() == false, 'a line came unasked')\n"
        "Global('asked', 0)\n"
        "common.RegisterEventHandler(function() asked = asked + 1 end,"
        " 'EVENT_INTERACTION_STARTED')\n"
        "avatar.RequestInteractions()\n"
        "assert(asked == 1, 'the request was silent')\n"
        "avatar.RequestInteractions()\n"
        "assert(asked == 1, 'asking twice asked twice')\n"
        "assert(avatar.GetInteractorInfo().isVendor == true, 'the record after asking')\n"
        "assert(avatar.IsInteractorVendor() == true and avatar.IsInteractorTrainer() == false,"
        " 'what the interlocutor is')\n"
        "assert(avatar.HasInteractorQuest() == true, 'it has quests')\n"
        // The conversation is a GRAPH: an answer is the next line, whole.
        "local cue = avatar.GetInteractorCue()\n"
        "assert(userMods.FromWString(cue.text) == 'Чего надо?', 'the root line')\n"
        "assert(cue.isSpecial == false, 'the root is special')\n"
        "assert(avatar.IsInteractorRootCue() == true, 'not at the root')\n"
        "assert(cue.data[0].alias == 'товар', 'the data is indexed from 1')\n"
        "assert(cue.data[0].itemId ~= nil, 'the line wants an item')\n"
        "assert(itemLib.GetName(cue.data[0].itemId) ~= nil, 'and it is a real item')\n"
        "assert(cue.data[0].money == nil, 'a line wanting two things at once')\n"
        "local answers = avatar.GetInteractorNextCues()\n"
        "assert(answers[0] ~= nil and answers[1] ~= nil, 'two answers, indexed from 1')\n"
        "assert(answers[0].isSpecial == true, 'the first answer opens the shop')\n"
        "assert(answers[0].data[0].money == 45000, 'what it costs')\n"
        "assert(answers[1].data[1].string ~= nil, 'the second answer wants a word')\n"
        "avatar.SelectInteractorCue(0)\n"
        "assert(avatar.IsInteractorRootCue() == false, 'the answer went nowhere')\n"
        "assert(userMods.FromWString(avatar.GetInteractorCue().text) == 'Вот что есть.',"
        " 'the wrong line came next')\n"
        "avatar.SelectInteractorCue(9)\n"
        "assert(userMods.FromWString(avatar.GetInteractorCue().text) == 'Вот что есть.',"
        " 'an answer nobody offered was taken')\n"
        "avatar.ReturnToStartCue()\n"
        "assert(avatar.IsInteractorRootCue() == true, 'the way back')\n"
        // The shelf comes only after its own request.
        "assert(countFromZero(avatar.GetVendorList()) == 0, 'the stock came unasked')\n"
        "avatar.RequestVendor()\n"
        "local stock = avatar.GetVendorList()\n"
        "assert(stock[0] ~= nil and stock[1] ~= nil, 'the shelf is indexed from 1')\n"
        "assert(userMods.FromWString(itemLib.GetName(stock[0].id)) == 'Факел', 'the ware')\n"
        "assert(stock[0].quantity == 5 and stock[0].price == 300, 'how many, how much')\n"
        "assert(stock[0].isSecondhand == false, 'new goods')\n"
        "assert(#stock[0].requiredUnlocks == 1, 'what it takes to buy')\n"
        "assert(stock[0].requiredAchievements[1].achievement == 50, 'and how much of it')\n"
        "assert(stock[0].alternativePrices[0].value == 3, 'the alternative price')\n"
        "assert(stock[1].requiredUnlocks == nil, 'an empty list instead of nil')\n"
        "assert(stock[1].quantity == -1, 'an endless shelf')\n"
        "local used = avatar.GetSecondhandList()\n"
        "assert(used[0].isSecondhand == true, 'second-hand goods')\n"
        "assert(used[0].isBound == true and used[0].counter == 4, 'bound, with charges')\n"
        "local back = avatar.GetVendorBuyback()\n"
        "assert(back[0] ~= nil and back[0].isSecondhand == nil, 'buyback has a shorter record')\n"
        // Buying counts a shelf down, and never below zero.
        "Global('bought', 0)\n"
        "common.RegisterEventHandler(function() bought = bought + 1 end,"
        " 'EVENT_VENDOR_LIST_UPDATED')\n"
        "avatar.Buy(stock[0].id, 2)\n"
        "assert(avatar.GetVendorList()[0].quantity == 3, 'the shelf did not count down')\n"
        "avatar.Buy(stock[0].id, 9)\n"
        "assert(avatar.GetVendorList()[0].quantity == 3, 'bought more than was there')\n"
        "local blade = avatar.GetInventoryItemId(12)\n"
        "avatar.BuyToSlot(stock[1].id, 4, 12)\n"
        "assert(blade and avatar.GetInventoryItemId(12) == blade and bought == 1)\n"
        "avatar.BuyToSlot(stock[1].id, 4, 23)\n"
        "assert(itemLib.GetStackInfo(avatar.GetInventoryItemId(23)).count == 4)\n"
        "assert(avatar.GetVendorList()[1].quantity == -1, 'an endless shelf ran out')\n"
        // Two announcements and not three: the refused purchase changed
        // nothing, so the client says nothing about it.
        "assert(bought == 2, 'buying was silent, or the refusal was not')\n"
        // The teleport master. Two lists: what the avatar knows, and what this
        // master can do about it.
        "avatar.StopInteract()\n"
        "assert(avatar.IsTalking() == false, 'the talk did not stop')\n"
        "local known = avatar.GetTeleportLocations()\n"
        "assert(known[0] == nil and #known == 2, 'two points known')\n"
        "assert(avatar.IsTeleportLocationValid(known[1]) == true, 'a point that is there')\n"
        "assert(avatar.IsTeleportLocationValid(vendor) == false, 'a vendor is a place')\n"
        "local where = avatar.GetTeleportLocationInfo(known[1])\n"
        "assert(userMods.FromWString(where.name) == 'Новоград', 'which point')\n"
        "assert(where.isHighPriority == true and where.maxLevel == 20, 'the point record')\n"
        "assert(next(avatar.GetInteractorTeleportLocations()) == nil,"
        " 'a master out of nowhere')\n"
        "avatar.StartInteract(master)\n"
        "avatar.RequestInteractions()\n"
        "local offered = avatar.GetInteractorTeleportLocations()\n"
        "assert(offered[0] == nil and #offered == 2, 'what this master offers')\n"
        "assert(avatar.GetInteractorCurrentLocation() == known[1], 'where the master stands')\n"
        // The master offers Tenebra, which the avatar does not know -- and the
        // two lists are different lists.
        "assert(offered[2] ~= known[2], 'the two lists are the same list')\n"
        "avatar.TeleportToLocation(known[2])\n"
        "avatar.TeleportToLocation(offered[2])\n"
        "avatar.TeleportOfferReply(true)\n"
        // The offers the store pushes.
        "local sales = avatar.GetTargetSales()\n"
        "assert(#sales == 2, 'two offers, indexed from 0')\n"
        "assert(userMods.FromWString(sales[1].text) == 'Летний набор со скидкой!', 'the text')\n"
        "assert(apitype(sales[1].item) == 'ItemId', 'the offered item is a resource')\n"
        "assert(sales[1].tag == 'ENUM_SaleTag_Discount', 'the tag')\n"
        "assert(sales[1].endTime.y > 2000, 'when it ends')\n"
        "assert(sales[1].amount.max == 5, 'how many may be taken')\n"
        "assert(sales[2].amount == nil, 'the player chooses that one')\n"
        "avatar.RejectTargetSale(sales[1].id)\n"
        "assert(#avatar.GetTargetSales() == 1, 'the rejected offer stayed')\n"
        "avatar.RejectTargetSale(sales[2].id)\n"
        "assert(avatar.GetTargetSales() == nil, 'an empty list instead of nil')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
    QVERIFY(runtime->world() != nullptr);
    // The teleport went to the point the MASTER offers and not to the one the
    // avatar merely knows: a master cannot send anybody where it does not go.
    QCOMPARE(runtime->world()->npc().teleportedTo(), QStringLiteral("Location_Tenebra"));
    QCOMPARE(runtime->world()->npc().teleportOfferAnswer(), std::optional<bool>(true));
}

void TestEmuWorldItems::lootTransfersAreAtomic() {
    const auto fixture = WorldFixture::fromJson(R"({
        "money":7,
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1}],
        "loot":{"money":5,"slotCount":10,
                "filled":[{"slot":8,"item":{"sysName":"Fang","count":3}}]}
    })");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        Global('seen', {changes = 0, states = 0})
        local item = avatar.GetLootBagSlots().items[8]
        assert(item and avatar.GetLootBagSlotCount() == 10)
        common.RegisterEventHandler(function(p)
            seen.added = p.slotType == ITEM_CONT_INVENTORY and p.slot == 0 and
                         p.itemId == item and p.isNewItem and p.sysName == "Fang"
        end, 'EVENT_CONTAINER_ITEM_ADDED')
        common.RegisterEventHandler(function(p)
            seen.item = common.IsValuedObject(p.itemObject) and p.itemObject:GetId() == item and
                        p.actionType == "ENUM_TakeItemActionType_Loot" and
                        not avatar.GetLootBagSlots().items[8] and
                        containerLib.GetItem(ITEM_CONT_INVENTORY, 0) == item
            avatar.CloseLootBag()
        end, 'EVENT_AVATAR_ITEM_TAKEN')
        common.RegisterEventHandler(function(p)
            seen.index = p.index
        end, 'EVENT_LOOT_BAG_ITEM_DISAPPEARED')
        common.RegisterEventHandler(function(p)
            seen.money = p.money == 5 and avatar.GetMoney() == 12 and
                         avatar.GetLootBagSlots().money == 0 and not avatar.IsLootBagOpen()
        end, 'EVENT_AVATAR_MONEY_TAKEN')
        common.RegisterEventHandler(function(p)
            if p.customFilter == 0 then seen.states = seen.states + 1 end
            if not avatar.IsLootBagOpen() then avatar.CloseLootBag() end
        end, 'EVENT_LOOT_BAG_OPEN_STATE_CHANGED')
        common.RegisterEventHandler(function()
            seen.changes = seen.changes + 1
        end, 'EVENT_LOOT_BAG_CHANGED')
        common.RegisterEventHandler(function(p)
            seen.id = p.lootBagId
        end, 'EVENT_LOOT_BAG_APPEARED')
        common.RegisterEventHandler(function(p)
            seen.gone = seen.id and p.lootBagId == seen.id
        end, 'EVENT_LOOT_BAG_DISAPPEARED')
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    run->step(1);
    auto& world = *run->world();
    const auto& items = world.items();
    const auto id = items.lootContents().at(8);
    QVERIFY(!world.takeLootItem(-1));
    QVERIFY(!world.takeLootItem(0));
    QVERIFY(world.takeLootItem(8));
    QVERIFY(!items.lootBagOpen()); // The receipt handler closed it.
    QCOMPARE(items.at(emu::ItemContainer::Inventory, 0), std::optional{id});
    QCOMPARE(items.find(id)->count, 3);
    QVERIFY(!world.takeLootMoney());
    QVERIFY(world.openLootBag());
    QVERIFY(!world.takeLootItem(8));
    QVERIFY(world.takeLootMoney());
    QVERIFY(!world.takeLootMoney());
    QVERIFY(!world.openLootBag());
    QVERIFY(!items.hasLoot());
    const QByteArray checks = R"lua(
        assert(seen.item and seen.added and seen.index == 8)
        assert(seen.gone and seen.money and seen.states == 3 and seen.changes == 2)
    )lua";
    const auto result = run->vm().run(std::span<const char>(checks), "loot receipts");
    QVERIFY2(result.has_value(), result ? "" : qPrintable(result.error().message));
}

void TestEmuWorldItems::lootRefusalsPreserveTheBag() {
    auto fixture = WorldFixture::fromJson(R"({
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2,
                       "filled":[{"slot":0,"item":{"sysName":"Ring"}}]}],
        "loot":{"money":2,"filled":[
            {"slot":0,"item":{"sysName":"Ring","count":2,"ownershipLimit":2}},
            {"slot":1,"item":{"sysName":"Cloak"}},
            {"slot":2,"item":{"sysName":"Fang"}}]}
    })");
    QVERIFY(fixture);
    constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
    fixture->money = maximum - 1;
    const auto run = start({}, std::move(*fixture));
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    const auto& items = world.items();
    const auto before = items.lootContents();
    QVERIFY(!world.takeLootMoney());
    QCOMPARE(world.settings().money, maximum - 1);
    QCOMPARE(items.lootMoney(), 2);
    QVERIFY(!world.takeLootItem(0)); // One matching ring is already owned.
    QVERIFY(world.takeLootItem(1));
    QVERIFY(!world.takeLootItem(2)); // No free inventory slot.
    QCOMPARE(items.lootContents().at(0), before.at(0));
    QCOMPARE(items.lootContents().at(2), before.at(2));
    QVERIFY(items.lootBagOpen());
    QVERIFY(world.changeMoney(-1));
    QVERIFY(world.takeLootMoney());
    QCOMPARE(world.settings().money, maximum);
    QVERIFY(items.lootBagOpen());

    const auto empty = WorldFixture::fromJson(R"({"loot":{"money":-1,"slotCount":9,
        "filled":[{"slot":-1,"item":{}},{"slot":2147483647,"item":{}}]}})");
    QVERIFY(empty);
    const auto noLoot = start({}, *empty);
    QVERIFY2(noLoot && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!noLoot->world()->items().lootBagOpen());
    QVERIFY(!noLoot->world()->openLootBag());
}

void TestEmuWorldItems::workshopDebitsAndDeliveryAreAtomic() {
    QVERIFY(!WorldFixture::fromJson(R"({
        "craft":{"samples":[{"sysName":"Potion"}],"diceRecipes":[
            {"sysName":"Duplicate","components":["A"],"defaultItem":"Potion"},
            {"sysName":"Duplicate","components":["B"],"defaultItem":"Other"}]}
    })"));
    const auto fixture = WorldFixture::fromJson(R"({
        "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":2,"filled":[
            {"slot":0,"item":{"sysName":"Root","count":3,"stackLimit":4}},
            {"slot":1,"item":{"sysName":"Potion","count":3,"stackLimit":4,"ownershipLimit":9}}]}],
        "craft":{"samples":[{"sysName":"Potion","stackLimit":4,"ownershipLimit":9}]}
    })");
    QVERIFY(fixture);
    const auto run = start({}, *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    auto& items = world.items();
    const auto root = world.inventoryItem(QStringLiteral("Root"));
    const auto potion = world.inventoryItem(QStringLiteral("Potion"));
    const auto result = world.craftSample(QStringLiteral("Potion"));
    QVERIFY(root && potion && result && potion != result);
    QVERIFY(!world.completeCraft({{*root, 4}}, *result, 1));
    QVERIFY(!world.completeCraft({{*root, 2}}, *result, 2));   // full bag
    QVERIFY(!world.completeCraft({{*root, 3}}, *result, 6));   // one free slot is still too few
    QVERIFY(!world.completeCraft({{*root, 1}}, *potion, 1));   // not a catalogue entry
    QVERIFY(!world.completeCraft({{*result, 1}}, *result, 1)); // not in inventory
    QCOMPARE(items.find(*root)->count, 3);
    QCOMPARE(items.find(*potion)->count, 3);

    // Emptying the ingredient stack makes room. The old partial stack keeps
    // its identity and the new one owns neither the sample nor the old ID.
    QVERIFY(world.completeCraft({{*root, 3}}, *result, 4));
    const auto created = items.at(emu::ItemContainer::Inventory, 0);
    QVERIFY(created && created != result && created != root && created != potion);
    QCOMPARE(items.find(*potion)->count, 4);
    QCOMPARE(items.find(*created)->count, 3);
    QVERIFY(!items.placementOf(*result) && !items.placementOf(*root));
    QVERIFY(!world.completeCraft({{*root, 3}}, *result, 4));
    items.detach(*created);
    items.place(emu::ItemContainer::Inventory, 2, *created);
    QVERIFY(!world.completeCraft({{*created, 1}}, *result, 1)); // outside the bag
    items.detach(*created);
    QVERIFY(!world.completeCraft({{*potion, 1}}, *result, 7)); // exceeds ownership
    QVERIFY(world.completeCraft({{*potion, 2}}, *result, 1));
    QCOMPARE(items.find(*potion)->count, 3);
}

void TestEmuWorldItems::vendorTransactionsAreAtomic() {
    const auto fixture = WorldFixture::fromJson(R"({
        "money":200, "containers":[{"slotType":"ITEM_CONT_INVENTORY","size":1}],
        "npc":{"talkingTo":"Trader","interactors":[{"name":"Trader","isVendor":true,
          "isDepositeBoxAccessor":true, "isMailBox":true,
          "stock":[{"item":{"sysName":"Potion","stackLimit":4,"sellPrice":10,"kinds":{"usable":true}},
                    "quantity":8,"price":20},
                   {"item":{"sysName":"Other"},"price":100},
                   {"item":{"sysName":"Expensive"},"price":201},
                   {"item":{"sysName":"Locked"},"requiredUnlocks":["Unknown"]},
                   {"item":{"sysName":"Negative"},"price":-1}]
        }]}})");
    QVERIFY(fixture);
    const auto run = start(QStringLiteral(R"lua(
        avatar.RequestInteractions()
        assert(not containerLib.IsInteracting(ITEM_CONT_DEPOSITE))
        avatar.RequestVendor()
        local items = avatar.GetVendorList()
        local bag = ITEM_CONT_INVENTORY
        local events = 0
        common.RegisterEventHandler(function()
            events = events + 1
            local count = itemLib.GetStackInfo(containerLib.GetItem(bag, 0)).count
            assert(avatar.GetMoney() == 200 - count * 20)
            assert(avatar.GetVendorList()[0].quantity == 8 - count)
        end, 'EVENT_INVENTORY_CHANGED')
        assert(not avatar.CheckCanUseItem(items[0].id, false))
        avatar.UseItem(items[0].id)
        avatar.Buy(items[0].id, math.huge)
        avatar.BuyToSlot(items[0].id, 1, 0/0)
        avatar.BuyToSlot(items[0].id, 1, 1)
        avatar.Buy(items[2].id, 1)
        avatar.Buy(items[3].id, 1)
        avatar.Buy(items[4].id, 1)
        assert(events == 0 and avatar.GetMoney() == 200 and not containerLib.GetItem(bag, 0))
        avatar.BuyToSlot(items[0].id, 2, 0)
        local stack = containerLib.GetItem(bag, 0)
        assert(stack ~= items[0].id and itemLib.GetStackInfo(stack).count == 2)
        avatar.Buy(items[0].id, 3)
        avatar.BuyToSlot(items[1].id, 1, 0)
        assert(events == 1 and avatar.GetMoney() == 160 and avatar.GetVendorList()[0].quantity == 6)
        avatar.Buy(items[0].id, 2)
        assert(events == 2 and itemLib.GetStackInfo(stack).count == 4)
        mailBox.Open()
        assert(mailBox.IsActive())
        avatar.Buy(items[0].id, 1)
        assert(events == 2 and avatar.GetMoney() == 120)
        local bankStates = {}
        common.RegisterEventHandler(function()
            table.insert(bankStates, containerLib.IsOpen(ITEM_CONT_DEPOSITE))
        end, 'EVENT_DEPOSITE_BOX_CHANGED')
        containerLib.Open(ITEM_CONT_DEPOSITE)
        assert(containerLib.IsOpen(ITEM_CONT_DEPOSITE) and not mailBox.IsActive())
        containerLib.Open(ITEM_CONT_DEPOSITE)
        assert(#bankStates == 1 and bankStates[1])
        avatar.RequestVendor()
        assert(not containerLib.IsInteracting(ITEM_CONT_DEPOSITE))
        assert(#bankStates == 2 and bankStates[2] == false)
        avatar.StopInteract()
        assert(not avatar.IsTalking() and not mailBox.IsInteracting())
    )lua"),
                           *fixture);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QCOMPARE(run->world()->settings().money, 120);
    QCOMPARE(run->world()->npc().interactors().front().stock.front().quantity, 4);

    auto overflow = WorldFixture::builtin();
    overflow.money = std::numeric_limits<std::int64_t>::max();
    const auto rich = start({}, std::move(overflow));
    QVERIFY2(rich && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *rich->world();
    QVERIFY(world.startTalking(QStringLiteral("Торговец Ждан")));
    QVERIFY(world.selectService(emu::NpcService::Vendor));
    const auto before = world.items().at(emu::ItemContainer::Inventory, 0);
    QVERIFY(before && !world.sellToVendor(0));
    QCOMPARE(world.items().at(emu::ItemContainer::Inventory, 0), before);
    QCOMPARE(world.settings().money, std::numeric_limits<std::int64_t>::max());
}

// What a player DOES to an item. Every writer here is refused when the client
// would refuse it: an item that cannot be used is not used, a taken slot does
// not take a second thing, and a container the client will not let the player
// arrange is not arranged.
void TestEmuWorldItems::whatAPlayerDoesToAnItemIsRefusedWhenTheClientWouldRefuseIt() {
    auto ready = WorldFixture::builtin();
    ready.containers.front().filled.front().second.stateCooldownMs = 0;
    const auto script = QStringLiteral(
        "local bag = containerLib.GetItems(ITEM_CONT_INVENTORY)\n"
        "local potion, armour = nil, nil\n"
        "for _, id in pairs(bag) do\n"
        "  local name = userMods.FromWString(itemLib.GetName(id))\n"
        "  if name == 'Большое зелье лечения' then potion = id end\n"
        "end\n"
        "assert(potion ~= nil, 'the potion is not in the bag')\n"
        // avatar.GetItemInfo is the pre-itemLib spelling of the same record.
        "assert(avatar.GetItemInfo(potion).id == itemLib.GetItemInfo(potion).id, 'one record')\n"
        "assert(avatar.GetInventoryItemId(0) == potion, 'the legacy slot reader')\n"
        "assert(avatar.GetInventoryItemId(2) == nil, 'a slot with a hole in it')\n"
        // Using a stack counts it down; using it up takes it out of the bag.
        "assert(itemLib.GetStackInfo(potion).count == 12, 'twelve to start with')\n"
        "assert(avatar.CheckCanUseItem(potion, false) == true, 'a potion can be drunk')\n"
        "Global('bagChanged', 0)\n"
        "common.RegisterEventHandler(function() bagChanged = bagChanged + 1 end,"
        " 'EVENT_INVENTORY_CHANGED')\n"
        "avatar.UseItem(potion)\n"
        "assert(itemLib.GetStackInfo(potion).count == 11, 'one was drunk')\n"
        "avatar.UseItemAndTakeActions(potion, 4)\n"
        "assert(itemLib.GetStackInfo(potion).count == 7, 'four more')\n"
        "assert(bagChanged == 2, 'drinking was silent')\n"
        // A thing that is not usable is not used, and says nothing.
        "local ring = nil\n"
        "for _, id in pairs(bag) do\n"
        "  if itemLib.GetClass(id) ~= nil and not avatar.CheckCanUseItem(id, false) then\n"
        "    ring = id break\n"
        "  end\n"
        "end\n"
        "if ring ~= nil then\n"
        "  avatar.UseItem(ring)\n"
        "  assert(bagChanged == 2, 'an unusable thing was used')\n"
        "end\n"
        // Using ON something checks the target first.
        "avatar.UseItemOnPoint(potion, nil)\n"
        "assert(bagChanged == 2, 'used on a point that is not a point')\n"
        "avatar.UseItemOnPoint(potion, { posX = 1, posY = 2, posZ = 3 })\n"
        "assert(bagChanged == 3, 'used on a real point')\n"
        // Activation is one-way, and needs an activator that IS one -- and an
        // item that is waiting to be activated in the first place.
        "local inactive = avatar.GetInventoryItemId(7)\n"
        "local badge = avatar.GetInventoryItemId(29)\n"
        "assert(itemLib.GetActivationInfo(inactive).isInactive == true, 'it arrived inactive')\n"
        "assert(itemLib.GetActivationInfo(badge).isItemActivator == true, 'the token is one')\n"
        "assert(avatar.CanActivateItem(potion, badge) == false, 'a potion needs no activating')\n"
        "assert(avatar.CanActivateItem(inactive, potion) == false, 'a potion is not a tool')\n"
        "assert(avatar.CanActivateItem(inactive, badge) == true, 'the token activates it')\n"
        "avatar.ActivateItem(inactive, nil)\n"
        "assert(bagChanged == 3, 'activated with nothing')\n"
        "avatar.ActivateItem(inactive, badge)\n"
        "assert(bagChanged == 4, 'activation was silent')\n"
        "assert(avatar.CanActivateItem(inactive, badge) == false, 'activated twice')\n"
        "assert(itemLib.GetActivationInfo(inactive).isInactive == false, 'and it stayed on')\n"
        // Wearing and taking off.
        "local worn = unit.GetEquipmentItemIds(avatar.GetId(), ITEM_CONT_EQUIPMENT)\n"
        "local helm = nil\n"
        "for _, id in pairs(worn) do helm = id break end\n"
        "assert(helm ~= nil, 'the avatar wears nothing')\n"
        "Global('dressChanged', 0)\n"
        "common.RegisterEventHandler(function() dressChanged = dressChanged + 1 end,"
        " 'EVENT_UNIT_EQUIPMENT_CHANGED')\n"
        "avatar.UnequipItem(helm)\n"
        "assert(dressChanged == 1, 'taking it off was silent')\n"
        "assert(containerLib.GetItemSlot(helm) ~= nil, 'it landed nowhere')\n"
        // Taking off something already in the bag is refused.
        "avatar.UnequipItem(helm)\n"
        "assert(dressChanged == 1, 'a bagged item was taken off')\n"
        "avatar.EquipItemById(helm)\n"
        "assert(dressChanged == 2, 'putting it back was silent')\n"
        // A slot already taken does not take a second thing.
        "local _, taken = containerLib.GetItemSlot(potion)\n"
        "avatar.UnequipItemToSlot(helm, taken)\n"
        "assert(dressChanged == 2, 'two things landed in one slot')\n"
        "avatar.UnequipItemToSlot(helm, 2)\n"
        "assert(dressChanged == 3, 'the empty slot refused it')\n"
        "assert(select(2, containerLib.GetItemSlot(helm)) == 2, 'it landed elsewhere')\n"
        // Arranging: a swap, and a container the client will not arrange.
        "local first = avatar.GetInventoryItemId(0)\n"
        "local second = avatar.GetInventoryItemId(1)\n"
        "avatar.ArrangeContainerItems({ [0] = 1, [1] = 0 }, false, ITEM_CONT_INVENTORY)\n"
        "assert(avatar.GetInventoryItemId(0) == second, 'the swap did not happen')\n"
        "assert(avatar.GetInventoryItemId(1) == first, 'and the other half did not either')\n"
        "local before = bagChanged\n"
        "avatar.ArrangeContainerItems({ [0] = 1 }, false, ITEM_CONT_EQUIPMENT)\n"
        "assert(bagChanged == before, 'the equipment was arranged')\n"
        // A number that names no container. 256 + ITEM_CONT_INVENTORY used to
        // be cast into the byte-wide enum and arrange the bag all the same.
        "avatar.ArrangeContainerItems({ [0] = 1, [1] = 0 }, false, 256 + ITEM_CONT_INVENTORY)\n"
        "assert(bagChanged == before, 'a number past the enum arranged the bag')\n"
        "assert(avatar.GetInventoryItemId(0) == second, 'and moved what was in it')\n"
        // The pockets. A pocket item goes only in its pocket, an ordinary one
        // only in the base bag -- and the two numberings disagree, as the
        // client's do.
        "assert(avatar.InventoryGetItemPocket(potion) == 0, 'the potion pocket')\n"
        "assert(avatar.InventoryCanPlaceItemToSlot(potion, 0) == false, 'not the base bag')\n"
        "assert(avatar.InventoryCanPlaceItemToSlot(potion, 16) == true, 'its own pocket')\n"
        "assert(avatar.InventoryCanPlaceItemToSlot(potion, 99) == false, 'past the bag')\n"
        // The loot bag: money is NOT a slot, and the slots have holes.
        "assert(avatar.IsLootBagOpen() == true, 'the bag is shut')\n"
        "assert(avatar.GetLootBagSlotCount() == 5, 'five slots')\n"
        "local loot = avatar.GetLootBagSlots()\n"
        "assert(loot.money == 34500, 'the money')\n"
        "assert(loot.items[0] ~= nil and loot.items[1] ~= nil, 'the first two')\n"
        "assert(loot.items[2] == nil and loot.items[3] == nil, 'the holes')\n"
        "assert(loot.items[4] ~= nil, 'the last one')\n"
        "assert(userMods.FromWString(itemLib.GetName(loot.items[0])) == 'Клык волка', 'what')\n"
        "Global('lootChanged', 0)\n"
        "common.RegisterEventHandler(function() lootChanged = lootChanged + 1 end,"
        " 'EVENT_LOOT_BAG_OPEN_STATE_CHANGED')\n"
        "avatar.CloseLootBag()\n"
        "assert(avatar.IsLootBagOpen() == false, 'the bag stayed open')\n"
        "avatar.CloseLootBag()\n"
        "assert(lootChanged == 1, 'a shut bag was shut again')\n"
        // Opening a box answers through an event and never on the stack.
        "Global('boxResult', nil)\n"
        "common.RegisterEventHandler(function(params) boxResult = params.sysResult end,"
        " 'EVENT_BOX_OPERATION_RESULT')\n"
        "assert(avatar.OpenBox(potion, 2) == nil, 'OpenBox answered on the stack')\n"
        "assert(boxResult == 'ENUM_BoxOperationResult_ItemIsNotBox', 'a potion is not a box')\n"
        // A dress slot knows what level it opens at.
        "assert(avatar.GetDressSlotInfo(DRESS_SLOT_HELM).minLevel == 1, 'the helm is open')\n"
        "assert(avatar.GetDressSlotInfo(DRESS_SLOT_TABARD).minLevel == 40, 'the tabard is not')\n"
        "assert(avatar.GetDressSlotInfo(-1) == nil, 'a slot that is not one')\n");
    const auto runtime = start(script, std::move(ready));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldItems::inspectedEquipmentUsesWearerBuffs() {
    auto parsed = WorldFixture::fromJson(R"({
        "equipment":[{"slotType":"ITEM_CONT_EQUIPMENT","owner":"Healer","worn":[
          {"slot":"DRESS_SLOT_ARMOR","item":{
            "sysName":"HealerArmor","dressSlot":"DRESS_SLOT_ARMOR",
            "bonus":{"miscStats":{"power":{"base":25}}},
            "buffBonuses":{"Fortified":{"miscStats":{"power":{"base":10}}}}
          }}
        ]}]
    })");
    QVERIFY(parsed);
    auto world = WorldFixture::builtin();
    auto& healer = world.group.front();
    healer.name = QStringLiteral("Healer");
    healer.buffs.push_back(emu::FixtureBuff{.sysName = QStringLiteral("Fortified")});
    world.equipment = std::move(parsed->equipment);
    const auto run = start(QStringLiteral(R"lua(
        local target = group.GetMembers()[2].id
        local slot, bag = DRESS_SLOT_ARMOR, ITEM_CONT_EQUIPMENT
        avatar.SelectTarget(target)
        assert(unit.GetEquipmentItemId(target, slot, bag) == nil)
        assert(not unit.HasEquipment(target) and unit.GetEquipmentSize(target) == 0)
        avatar.StartInspect(target)
        assert(unit.HasEquipment(target) and unit.GetEquipmentSize(target) > 0)
        local id = unit.GetEquipmentItemIds(target, bag)[slot]
        assert(id ~= nil and id == unit.GetEquipmentItemId(target, slot, bag))
        assert(unit.GetEquipmentItemId(avatar.GetId(), slot, bag) == nil)
        assert(itemLib.GetBonus(id).miscStats.power.effective == 25)
        assert(unit.GetEquipmentSlotBonus(target, slot, bag).miscStats.power.effective == 35)
        assert(itemLib.GetBonus(id).miscStats.power.effective == 25)
        avatar.UnselectTarget()
        assert(unit.GetEquipmentSlotBonus(target, slot, bag) == nil)
        assert(next(unit.GetEquipmentItemIds(target, bag)) == nil)
        assert(not unit.HasEquipment(target) and unit.GetEquipmentSize(target) == 0)
    )lua"),
                           std::move(world));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->handlerErrors().empty());
}

// The catalogue an item is filed under, and what wearing it is worth.
//
// Both halves are game-wide rather than the avatar's: the category tree and the
// list of every set bonus outlive an empty bag. The stat record is the sheet's,
// which is what "поля аналогичны таковым из avatar.GetInnateStats()" asks for --
// so `effective` here comes out as base plus enchants and nothing else, because
// those are the only two sources an item has.
void TestEmuWorldItems::whatAnItemIsFiledUnderAndWhatItGives() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // The tree: roots at the top, terminal categories under one of them.
        "local roots = itemLib.GetRootCategories()\n"
        "assert(countFromZero(roots) == 4, 'four roots, got ' .. countFromZero(roots))\n"
        "local unlockers = nil\n"
        "for i = 0, countFromZero(roots) - 1 do\n"
        "  local info = itemLib.GetCategoryInfo(roots[i])\n"
        "  if info.sysName == 'Unlockers' then unlockers = roots[i] end\n"
        "end\n"
        "assert(unlockers ~= nil, 'the root the stock script strips a suffix off')\n"
        "assert(apitype(unlockers) == 'ItemCategoryId', 'a category is a resource')\n"
        "local kids = itemLib.GetChildCategories(unlockers)\n"
        "assert(countFromZero(kids) == 3, 'one per enchant slot')\n"
        "assert(itemLib.GetCategoryInfo(unlockers).root == true, 'it has children')\n"
        "assert(itemLib.GetCategoryInfo(unlockers).rootId == nil, 'and no parent')\n"
        "assert(itemLib.GetCategoryInfo(kids[0]).rootId == unlockers, 'the parent again')\n"
        "assert(itemLib.GetCategoryInfo(kids[0]).root == false, 'a terminal category')\n"
        // An item names its category, and most items name none.
        "local sword = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_MAINHAND,"
        " ITEM_CONT_EQUIPMENT)\n"
        "local armour = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARMOR,"
        " ITEM_CONT_EQUIPMENT)\n"
        "assert(itemLib.GetCategoryInfo(itemLib.GetCategory(sword)).sysName == 'Fortified',"
        " 'the stock slot draws a different icon for this one')\n"
        "assert(itemLib.GetCategoryInfo(itemLib.GetCategory(armour)).sysName == 'Reforgable',"
        " 'and a different one for this')\n"
        "assert(itemLib.GetCategory(avatar.GetInventoryItemId(0)) == nil, 'filed nowhere')\n"
        // The bonus: four tables, and never nil for an item that exists.
        "local bonus = itemLib.GetBonus(sword)\n"
        "assert(bonus ~= nil and bonus.miscStats ~= nil, 'the client wrapper indexes this')\n"
        "assert(bonus.miscStats.power ~= nil, 'and this, without checking')\n"
        "local plain = bonus.innateStats[ENUM_InnateStats_Plain]\n"
        "assert(plain.base == 48 and plain.enchants == 6, 'the two sources an item has')\n"
        "assert(plain.effective == 54, 'and effective is exactly their sum')\n"
        "assert(bonus.miscStats.minDamage.base == 812, 'the weapon damage')\n"
        "assert(bonus.miscStats.weaponSpeed == 2.4, 'the speed is a number, not a record')\n"
        "assert(bonus.miscStats.summondDps == false, 'the misspelling is the contract')\n"
        "assert(bonus.miscStats.hideDPS == false, 'and so is this one')\n"
        "local worn = itemLib.GetBonus(armour)\n"
        "assert(worn.resistances[RESISTANCE_ELEMENTAL].effective == 55, 'a resistance too')\n"
        "assert(worn.resistances[RESISTANCE_ELEMENTAL].sysName == 'ENUM_EELEMENTAL')\n"
        "assert(#bonus.specStats == 0 and next(bonus.specStats) == nil)\n"
        "assert(#worn.specStats == 1 and worn.specStats[0] == nil, 'one-based special stats')\n"
        "local stat = worn.specStats[1]\n"
        "assert(apitype(stat.id) == 'SpecialStatId' and stat.value == 45)\n"
        "assert(stat.type == ENUM_SpecialStatType_Defence and type(stat.type) == 'number')\n"
        "assert(userMods.FromWString(stat.name) == 'Решимость')\n"
        "assert(userMods.FromWString(stat.tooltipName) == 'Решимость')\n"
        "assert(apitype(stat.shortDescription) == 'WString')\n"
        "local viaSlot = unit.GetEquipmentSlotBonus(avatar.GetId(), DRESS_SLOT_ARMOR,"
        " ITEM_CONT_EQUIPMENT).specStats[1]\n"
        "assert(viaSlot.id == stat.id and viaSlot.value == stat.value)\n"
        "assert(select('#', itemLib.GetBonus(avatar.GetId())) == 1)\n"
        "assert(itemLib.GetBonus(avatar.GetId()) == nil)\n"
        // The action groups, and the ONE entry that names no group.
        "local groups = itemLib.GetActionGroupsInfo(sword)\n"
        "assert(countFromZero(groups) == 2, 'two entries')\n"
        "local relic = nil\n"
        "for i = 0, 1 do if groups[i].actionGroupId == nil then relic = groups[i] end end\n"
        "assert(relic ~= nil, 'the stock GetRelicItemBonus looks for exactly this one')\n"
        "assert(relic.statBonuses[ENUM_InnateStats_Lethality] == 30, 'and reads its bonuses')\n"
        "assert(itemLib.GetActionGroupsInfo(armour) == nil, 'an item with no groups')\n"
        // The budgets, keyed by their own constant.
        "assert(itemLib.GetBudgets(sword)[ENUM_FloatingBudgetType_MainBudget] == 1180,"
        " 'the main budget')\n"
        "assert(itemLib.GetBudgets(avatar.GetInventoryItemId(0)) == nil, 'nothing to reforge')\n"
        // Where it can be worn. An artifact fits all three artifact slots.
        "local artifact = unit.GetEquipmentItemId(avatar.GetId(), DRESS_SLOT_ARTIFACT1,"
        " ITEM_CONT_EQUIPMENT)\n"
        "assert(countFromZero(itemLib.GetCompatibleSlots(artifact)) == 3, 'three slots')\n"
        "assert(itemLib.GetCompatibleSlots(artifact)[0] == DRESS_SLOT_ARTIFACT1, 'the first')\n"
        "assert(countFromZero(itemLib.GetCompatibleSlots(avatar.GetInventoryItemId(0))) == 0,"
        " 'a potion is worn nowhere')\n"
        // The set bonuses: the game's whole list, and the one this item is in.
        "local root = itemLib.GetSetBonusRoot()\n"
        "assert(root[0] == nil and root[1] ~= nil, 'this one list is indexed from ONE')\n"
        "assert(#root == 2, 'both sets')\n"
        "assert(userMods.FromWString(root[1].name) == 'Ярость Тенсеса', 'the first')\n"
        "assert(apitype(root[1].description) == 'ValuedText', 'the description is one')\n"
        "assert(apitype(root[1].sourceDescription) == 'GlossaryId', 'and the source a resource')\n"
        "local set = itemLib.GetSetBonusInfo(artifact)\n"
        "assert(set.hasSetBonus == true, 'the artifact is in a set')\n"
        "assert(userMods.FromWString(set.name) == 'Ярость Тенсеса', 'that one')\n"
        "assert(itemLib.GetQuality(artifact).hasSetBonus == true, 'naming a set makes it one')\n"
        "local plainSet = itemLib.GetSetBonusInfo(avatar.GetInventoryItemId(0))\n"
        "assert(plainSet.hasSetBonus == false, 'a potion is in none')\n"
        "assert(plainSet.name == nil, 'and carries no name for one')\n"
        // The extra description lines, and the ratings that go with them.
        "local descs = itemLib.GetExtraDescs(sword)\n"
        "assert(countFromZero(descs) == 2, 'two lines')\n"
        "assert(apitype(descs[0]) == 'ValuedText', 'each is a ValuedText')\n"
        "local ratings = itemLib.GetExtraDescsRatings(sword)\n"
        "assert(countFromZero(ratings) == 2, 'one entry per LINE, empty or not')\n"
        "assert(ratings[0][0].numberValue == 12.5, 'the number')\n"
        "assert(apitype(ratings[0][0].textValue) == 'ValuedText', 'the shown half')\n"
        "assert(ratings[1][0] == nil, 'the line that quotes nothing')\n"
        "assert(itemLib.GetExtraDescsRatings(armour) == nil, 'an item with no extra lines')\n"
        // And the item as a ValuedObject.
        // "ValuedObjectLua" -- the spelling the docs give for this type; see
        // the note in test_emu_world_character.cpp.
        "local boxed = itemLib.GetValuedObject(sword)\n"
        "assert(apitype(boxed) == 'ValuedObjectLua', 'the wrapper type')\n"
        "assert(boxed:GetType() == VAL_OBJ_TYPE_ITEM, 'wrapping an item')\n"
        "assert(boxed:GetId() == sword, 'and carrying the id it was made from')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// The three machines an item can be a part of: the rune board, the meta-upgrade
// bench and the workshop.
//
// Every one of them answers "если предмет таковым является" -- so the record
// being THERE is the answer, and a rune of level zero would be a rune.
void TestEmuWorldItems::theRuneTheMetaItemAndTheCraftTool() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        // The runes, read the way a gear-score library reads them: by SLOT.
        "local me = avatar.GetId()\n"
        "local off = unit.GetEquipmentItemId(me, DRESS_SLOT_OFFENSIVERUNE1,"
        " ITEM_CONT_EQUIPMENT)\n"
        "local def = unit.GetEquipmentItemId(me, DRESS_SLOT_DEFENSIVERUNE1,"
        " ITEM_CONT_EQUIPMENT)\n"
        "assert(off ~= nil and def ~= nil, 'the avatar wears no runes')\n"
        "local rune = itemLib.GetRuneInfo(off)\n"
        "assert(rune.level == 5 and rune.offensiveBonus == 12.5, 'the offensive rune')\n"
        "assert(rune.defensiveBonus == 0, 'both bonuses are always there')\n"
        "assert(itemLib.GetRuneInfo(def).defensiveBonus == 7, 'the defensive one')\n"
        // "идентификатор предмета руны следующего уровня, ЕСЛИ такая есть" --
        // and the world holds no level six, so there is no id to hand over.
        "assert(rune.upgradedRuneItem == nil, 'a rune line the run stops short of')\n"
        "assert(apitype(rune.zodiacSignId) == 'ZodiacSignId', 'the sign is a resource')\n"
        "local sign = itemLib.GetZodiacSignInfo(rune.zodiacSignId)\n"
        "assert(sign.sysName == 'Zodiac_Lion', 'which sign')\n"
        "assert(userMods.FromWString(sign.name) == 'Лев', 'and what it is called')\n"
        "assert(sign.image ~= nil, 'the sign has a picture')\n"
        "assert(itemLib.GetRuneInfo(avatar.GetInventoryItemId(0)) == nil, 'a potion is no rune')\n"
        // The rune instrument is ONE flag, so having the record is the answer.
        "local crumb = avatar.GetInventoryItemId(9)\n"
        "assert(itemLib.GetRuneInstrumentInfo(crumb).isCombiner == true, 'the combiner')\n"
        "assert(itemLib.GetRuneInstrumentInfo(off) == nil, 'a rune is not an instrument')\n"
        // The meta-upgrade bench and itemLib agree, because they are one list.
        "local source = containerLib.GetItem(ITEM_CONT_POWEREDLSWEAPON, 0)\n"
        "local enhancer = containerLib.GetItem(ITEM_CONT_POWEREDLSWEAPON, 2)\n"
        "local agent = avatar.GetInventoryItemId(0)\n"
        "assert(itemLib.GetMetaInfo(source).hasMetaState == true, 'the bench places it')\n"
        "assert(avatar.CanPlaceMetaUpgradeSource(source) == true, 'and says so itself')\n"
        "assert(itemLib.GetMetaInfo(enhancer).isMetaEnchancer == true, 'the enhancer')\n"
        "assert(itemLib.GetMetaInfo(agent).isUpgradeAgent == true, 'the agent')\n"
        "assert(itemLib.GetMetaInfo(agent).isSingleUpgradeAgent == true, 'one at a time')\n"
        "assert(itemLib.GetMetaInfo(source).isUpgradeAgent == false, 'a source is no agent')\n"
        // The universal enhancer, and what the stock highlight helper does with
        // it: take the first item it names and ask whether that is an enchant.
        "local universal = avatar.GetInventoryItemId(3)\n"
        "assert(itemLib.GetMetaInfo(universal).isUniversalMetaEnchancer == true, 'universal')\n"
        "assert(itemLib.GetMetaInfo(universal).improvement == 12, 'how far along it is')\n"
        "local targets = itemLib.GetUniversalMetaEnchancerItems(universal)\n"
        "assert(countFromZero(targets) == 2, 'two gems')\n"
        "assert(enchant.IsEnchant(targets[0]) == true, 'the stock helper asks exactly this')\n"
        "assert(itemLib.GetUniversalMetaEnchancerItems(agent) == nil, 'an agent improves none')\n"
        // The workshop: what a component is for, and what a tool can become.
        "local dust = avatar.GetInventoryItemId(6)\n"
        "local craft = itemLib.GetCraftInfo(dust)\n"
        "assert(apitype(craft.craftingSkillIds[0]) == 'SkillId', 'the deprecated list')\n"
        "assert(craft.craftingSkillsInfo[0].isLearned == true, 'and the one that replaced it')\n"
        "assert(craft.craftingSkillsInfo[0].minLevel == 1, 'the recipe range')\n"
        "assert(craft.craftingSkillsInfo[0].maxLevel == 40, 'both ends of it')\n"
        "assert(craft.foragingInfo.isInstrument == false, 'foraged, not a tool')\n"
        "assert(#craft.foragingInfo.skills == 1, 'the skill that finds it')\n"
        "assert(craft.isAlchemyJoker == nil, 'absent rather than false')\n"
        "assert(itemLib.GetCraftInfo(crumb).isAlchemyJoker == true, 'and true when it is one')\n"
        "assert(itemLib.GetCraftInfo(crumb).craftingSkillsInfo[0].maxLevel == nil,"
        " 'a component with no upper end')\n"
        // The disassembler names slots as numbers and classes as WStrings.
        "local blade = avatar.GetInventoryItemId(12)\n"
        "local taker = itemLib.GetCraftInfo(blade).disassemblerInfo\n"
        "assert(taker.slots[0] == DRESS_SLOT_MAINHAND, 'what it can break')\n"
        "assert(userMods.FromWString(taker.classes[0]) == 'Оружие', 'and which classes')\n"
        "assert(itemLib.GetCraftInfo(dust).disassemblerInfo == nil, 'dust breaks nothing')\n"
        // And the tool itself.
        "local tool = itemLib.GetCraftToolInfo(blade)\n"
        "assert(tool.properties[0] == 'ENUM_ToolProperty_Quality', 'what it already has')\n"
        "assert(tool.toolImprovers[0].item == dust, 'what improves it')\n"
        "assert(countFromZero(tool.toolImprovers[0].properties) == 2, 'and by how much')\n"
        "assert(itemLib.GetCraftToolInfo(dust) == nil, 'dust is not a tool')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Using an item: what it costs, what it hands back, and what falls out of it.
//
// The singular calls and the plural ones read ONE list, which is why they
// cannot disagree: GetUsageItemInfo is the first entry of GetUsagesItemInfo,
// and `sysIndex` is the position rather than a second number to keep in step.
void TestEmuWorldItems::usingAnItemWhatItCostsAndWhatComesOutOfIt() {
    const auto runtime = start(QStringLiteral(
        "local function countFromZero(list)\n"
        "  local n = 0\n"
        "  while list[n] ~= nil do n = n + 1 end\n"
        "  return n\n"
        "end\n"
        "local potion = avatar.GetInventoryItemId(0)\n"
        "local dust = avatar.GetInventoryItemId(6)\n"
        "local badge = avatar.GetInventoryItemId(29)\n"
        "local chest = avatar.GetInventoryItemId(11)\n"
        "local scroll = avatar.GetInventoryItemId(8)\n"
        // The card, and the three flags it shares with the predicates.
        "local usage = itemLib.GetUsageInfo(dust)\n"
        "assert(usage.isUseOnItemAndTakeAction == itemLib.IsUseOnItemAndTakeActions(dust),"
        " 'the card and the predicate are one fact')\n"
        "assert(itemLib.GetUsageInfo(potion).useStack == true, 'drunk by the stack')\n"
        "assert(itemLib.GetUsageInfo(potion).useAmount == 5, 'and this many at a time')\n"
        "assert(itemLib.GetUsageInfo(dust).useAmount == -1, 'the documented default is all')\n"
        "assert(itemLib.GetUsageInfo(potion).warningUseText ~= nil, 'the warning')\n"
        // Singular is the first of plural.
        "local one = itemLib.GetUsageItemInfo(potion)\n"
        "local all = itemLib.GetUsagesItemInfo(potion)\n"
        "assert(one.consumeItems == all[0].consumeItems, 'the singular IS the first')\n"
        "assert(all[0].sysIndex == 0 and all[1].sysIndex == 1, 'the index is the position')\n"
        "assert(countFromZero(all) == 2, 'two usages')\n"
        "assert(all[1].consumeItems == 3, 'the second costs more')\n"
        "assert(all[1].givenItem ~= nil and all[1].givenCount == 1, 'and hands something back')\n"
        "assert(all[0].maxStack == 10, 'a stack ceiling')\n"
        "assert(all[1].maxStack == nil, 'and an entry without one')\n"
        "assert(one.usageDesc == nil, 'only the plural form carries the prose')\n"
        "assert(all[0].usageDesc ~= nil, 'which it does')\n"
        // Used ON something: the pair is the question, so no target is no answer.
        "assert(itemLib.GetUsageOnItemInfo(dust, nil) == nil, 'a target that is not one')\n"
        "local onItem = itemLib.GetUsagesOnItemInfo(dust, potion)\n"
        "assert(countFromZero(onItem) == 2, 'two ways to spend dust on a thing')\n"
        "assert(onItem[0].consumeUsedItem == 2, 'what it spends')\n"
        "assert(onItem[0].consumeTargetItem == 0, 'and what the target loses')\n"
        "assert(onItem[0].givenUnlock ~= nil, 'one hands over an unlock')\n"
        "assert(onItem[1].givenAltCurrency ~= nil, 'and one hands over currency')\n"
        "assert(itemLib.GetUseOnItemCursor(dust) == 'UseGoldDust', 'the cursor it arms')\n"
        "assert(itemLib.GetUseOnItemCursor(potion) == nil, 'a potion arms none')\n"
        // ...and on a mount, which is the only kind that names a service.
        "local mount = mount.GetMounts()[0]\n"
        "local onMount = itemLib.GetUsagesOnMountInfo(badge, mount)\n"
        "assert(onMount[0].sysName == 'MountRecolor', 'only a mount usage is named')\n"
        "assert(onMount[0].warningUseText ~= nil, 'and only it warns')\n"
        "assert(itemLib.GetUsageOnMountInfo(badge, mount).consumeUsedItem == 1, 'the cost')\n"
        "assert(itemLib.GetUseOnMountCursor(badge) == 'UseOnMount', 'the mount cursor')\n"
        // What an item DOES, beside being used.
        "assert(apitype(itemLib.GetSpell(potion)) == 'SpellId', 'the spell on it')\n"
        "assert(itemLib.GetSpell(dust) == nil, 'dust casts nothing')\n"
        "assert(itemLib.GetStateCooldownMs(potion) == 3600000, 'the daily cooldown')\n"
        "assert(itemLib.GetStateCooldownMs(dust) == nil, 'and no cooldown is no number')\n"
        "local cause = itemLib.GetBlockingPredicateCause(scroll)\n"
        "assert(cause.sysCause == 'ENUM_ActionFailCause_CreatureLevelTooSmall', 'the reason')\n"
        "assert(cause.isInNotPredicate == false, 'and which way round it was')\n"
        "assert(itemLib.GetBlockingPredicateCause(potion) == nil, 'nothing blocks a potion')\n"
        // What it is worth, and where it came from.
        "local price = itemLib.GetAlternativePriceInfo(avatar.GetInventoryItemId(1))\n"
        "assert(apitype(price[1].currencyId) == 'CurrencyId' and price[1].value == 4, 'in "
        "crystal')\n"
        "assert(itemLib.GetAlternativePriceInfo(potion) == nil, 'money only')\n"
        "assert(itemLib.GetSource(potion) == 'ENUM_ItemSource_Vendor', 'bought')\n"
        "assert(itemLib.GetSource(scroll) == 'ENUM_ItemSource_QuestItem', 'and handed over')\n"
        "assert(itemLib.GetOwnershipLimit(potion) == 20, 'the ceiling')\n"
        "assert(itemLib.GetOwnershipLimit(dust) == 0, 'zero means none, and is a number')\n"
        "assert(userMods.FromWString(itemLib.GetDropInfo(scroll)) ~= '', 'the drop question')\n"
        "assert(itemLib.GetDropInfo(potion) == nil, 'and nothing to ask about a potion')\n"
        "local artefact = avatar.GetInventoryItemId(3)\n"
        "assert(itemLib.GetExchangeInfo(artefact).isRewardsExchange == true, 'on the exchange')\n"
        "assert(itemLib.GetExchangeInfo(scroll).canExchange == false, 'a bound one is not')\n"
        // What falls out of the chest.
        "assert(#itemLib.GetBundle(chest) == 3, 'three things inside')\n"
        "assert(itemLib.GetBundle(potion) == nil, 'a potion is no bundle')\n"
        "assert(itemLib.GetBoxInfo(chest).canUseStack == true, 'opened by the stack')\n"
        "assert(itemLib.GetBoxInfo(potion) == nil, 'and a potion is no box')\n"
        "local mob = itemLib.GetIncludedMob(chest)\n"
        "assert(mob.sysType == 'ENUM_BeastType_Boss' and mob.type == ENUM_BeastType_Boss,"
        " 'both spellings of the same beast')\n"
        "assert(userMods.FromWString(mob.mob.title) == 'Забытый страж', 'its title')\n"
        "assert(mob.mob.kind.sysRrace ~= nil, 'the misspelling is the contract')\n"
        "assert(itemLib.GetIncludedMountSkin(chest) ~= nil, 'and the skin it holds')\n"
        "assert(itemLib.GetIncludedMob(potion) == nil, 'nothing lives in a potion')\n"
        // And what a quest wants it for -- asked twice, answered from one walk.
        "assert(itemLib.HasRelatedQuestObjectives(scroll) == true, 'a quest needs it')\n"
        "local wanted = itemLib.GetRelatedQuestObjectives(scroll)\n"
        "assert(wanted[0] == nil and wanted[1] ~= nil, 'this list is indexed from ONE')\n"
        "assert(avatar.GetQuestObjectiveInfo(wanted[1]) ~= nil, 'and the id is readable')\n"
        "assert(itemLib.HasRelatedQuestObjectives(potion) == false, 'no quest wants a potion')\n"
        "assert(itemLib.GetRelatedQuestObjectives(potion) == nil, 'so there is no list')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

void TestEmuWorldItems::theAuctionHallSearchesBidsAndTakesALotBack() {
    const auto runtime = start(QStringLiteral(R"lua(
        local notice = {}
        local function listen(name)
          common.RegisterEventHandler(function(params)
            notice[name] = params
            if name == 'EVENT_AUCTION_PROPERTIES' then
              assert(type(params.id) == 'number' and auction.GetProperties().searchPageSize > 0)
            elseif name == 'EVENT_AUCTION_SEARCH_RESULT' then
              assert(not auction.IsSearchInProgress())
              assert(params.totalPagesCount == auction.GetAuctionsPageCount())
            end
          end, name)
        end
        listen('EVENT_AUCTION_PROPERTIES')
        listen('EVENT_AUCTION_SEARCH_RESULT')
        listen('EVENT_AUCTION_BID_RESULT')
        listen('EVENT_AUCTION_CREATION_RESULT')
        listen('EVENT_AUCTION_DISCARD_RESULT')

        local order = AUCTION_ORDERFIELD_NONE
        local function search(filter, field, asc)
          auction.Search(filter, field or order, asc ~= false, 1)
          assert(auction.IsSearchInProgress())
          auction.Search({name = userMods.ToWString('Never matches')}, order, true, 2)
          coroutine.yield()
          assert(not auction.IsSearchInProgress())
          assert(auction.GetAuctionsPage() == 1)
          assert(notice.EVENT_AUCTION_SEARCH_RESULT.sysResult ==
                 'ENUM_AuctionSearchResultMsgResult_SUCCESS')
        end
        local function scenario()
          assert(next(auction.GetAuctions()) == nil and auction.GetAuctionsPage() == 0)
          assert(auction.GetProperties() == nil)
          assert(auction.GetProperties() == nil and notice.EVENT_AUCTION_PROPERTIES == nil)
          coroutine.yield()
          assert(notice.EVENT_AUCTION_PROPERTIES.sysResult ==
                 'ENUM_AuctionGetParamsResultMsgStatus_SUCCESS')
          assert(auction.GetProperties().bidStepInPercent > 0)
          assert(auction.IsSearchNameValid(nil) and not auction.IsSearchNameValid(userMods.ToWString('з')))

          search({name = userMods.ToWString('зелье')})
          assert(auction.GetAuctionsCount() == 1)
          search({onlyAuctionsWithMyBids = true})
          assert(auction.GetAuctionsCount() == 0)
          search({}, AUCTION_ORDERFIELD_NAME)
          assert(userMods.FromWString(auction.GetAuctionInfo(auction.GetAuctions()[0]).sellerName)
                 == 'Бранимир')
          search({}, AUCTION_ORDERFIELD_BID)
          local low = auction.GetAuctionInfo(auction.GetAuctions()[0]).currentBid
          search({}, AUCTION_ORDERFIELD_BID, false)
          assert(auction.GetAuctionInfo(auction.GetAuctions()[0]).currentBid > low)
          search({})
          local lots = auction.GetAuctions()
          local rich, cheap = lots[0], lots[1]
          assert(auction.GetAuctionsCount() == 2 and auction.GetAuctionsPageCount() == 1)
          local standing = auction.GetAuctionInfo(rich).currentBid
          auction.Bid(rich, standing * 100)
          assert(auction.GetAuctionState(rich).bidInProgress)
          assert(auction.GetAuctionInfo(rich).currentBid == standing)
          coroutine.yield()
          assert(not auction.GetAuctionState(rich).bidInProgress)
          assert(notice.EVENT_AUCTION_BID_RESULT.id == rich)
          assert(notice.EVENT_AUCTION_BID_RESULT.sysResult == 'ENUM_AuctionBidResultMsgResult_NOMONEY')

          for _, price in ipairs({1e300, math.huge, 0/0, standing}) do
            auction.Bid(rich, price)
            coroutine.yield()
            assert(auction.GetAuctionInfo(rich).currentBid == standing)
            assert(notice.EVENT_AUCTION_BID_RESULT.sysResult == 'ENUM_AuctionBidResultMsgResult_ERROR')
          end
          auction.Bid(rich, standing + standing)
          coroutine.yield()
          assert(auction.GetAuctionInfo(rich).currentBid == standing + standing)
          assert(auction.GetAuctionInfo(rich).participationStatus ==
                 'ENUM_AuctionDescriptorParticipationStatus_WINNER')
          assert(notice.EVENT_AUCTION_BID_RESULT.sysResult == 'ENUM_AuctionBidResultMsgResult_SUCCESS')
          auction.Buyout(cheap)
          assert(auction.GetAuctionState(cheap).bidInProgress)
          assert(not auction.GetAuctionState(cheap).discarded)
          coroutine.yield()
          assert(auction.GetAuctionState(cheap).discarded)

          local potion = avatar.GetInventoryItemId(0)
          assert(auction.CanCreateForItem(potion))
          assert(not auction.CanCreateForItem(avatar.GetInventoryItemId(8)))
          assert(auction.GetItemForegroundLevel(potion) == 40)
          auction.CreateForItem(potion, 0, 100, AUCTION_CREATETIME_HOURS24)
          auction.CreateForItem(potion, 1e300, -1, AUCTION_CREATETIME_HOURS24)
          auction.CreateForItem(potion, 500, math.huge, AUCTION_CREATETIME_HOURS24)
          assert(not auction.IsCreationInProgress())
          auction.CreateForItem(potion, 500, -1, AUCTION_CREATETIME_HOURS24)
          auction.CreateForItem(potion, 600, -1, AUCTION_CREATETIME_HOURS24)
          assert(auction.IsCreationInProgress() and notice.EVENT_AUCTION_CREATION_RESULT == nil)
          coroutine.yield()
          assert(not auction.IsCreationInProgress())
          assert(notice.EVENT_AUCTION_CREATION_RESULT.sysResult == 'ENUM_AuctionCreateResultMsgResult_SUCCESS')

          search({onlyMyAuctions = true})
          assert(auction.GetAuctionsCount() == 1)
          local mine = auction.GetAuctions()[0]
          local sale = auction.GetAuctionInfo(mine)
          assert(sale.buyoutPrice == 0 and sale.startPrice == 500)
          assert(sale.timeLeftSeconds > 0 and sale.timeLeft.h == 23)
          auction.Discard(rich)
          auction.Discard(mine)
          assert(not auction.GetAuctionState(mine).discarded)
          assert(auction.GetAuctionState(mine).discardInProgress)
          coroutine.yield()
          assert(not auction.GetAuctionState(rich).discarded and auction.GetAuctionState(mine).discarded)
          assert(notice.EVENT_AUCTION_DISCARD_RESULT.id == mine)
          assert(notice.EVENT_AUCTION_DISCARD_RESULT.sysResult == 'ENUM_AuctionDiscardResultMsgResult_SUCCESS')
        end

        local task = coroutine.create(scenario)
        function runAuctionTestStep()
          if coroutine.status(task) ~= 'dead' then
            assert(coroutine.resume(task))
          end
        end
        function auctionTestFinished()
          return coroutine.status(task) == 'dead'
        end
        runAuctionTestStep()
    )lua"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    constexpr int kFrames = 20;
    constexpr std::string_view step = "runAuctionTestStep()";
    constexpr std::string_view done = "assert(auctionTestFinished())";
    for (int i = 0; i < kFrames; ++i) {
        runtime->step(16);
        const auto ran = runtime->vm().run(std::span<const char>(step), "auction step");
        QVERIFY2(ran.has_value(), qPrintable(ran.has_value() ? QString() : ran.error().message));
    }
    const auto finished = runtime->vm().run(std::span<const char>(done), "auction finished");
    QVERIFY(finished.has_value());
    const auto& errors = runtime->bus().errors();
    QVERIFY2(errors.empty(), qPrintable(errors.empty() ? QString() : errors.front().message));
}

void TestEmuWorldItems::auctionSessionAndPropertiesRetryFollowWorldTime() {
    const auto fixture = WorldFixture::fromJson(R"({
        "auctionPropertiesFailures": 1,
        "mobs": [{"name": "Auctioneer"}],
        "npc": {"interactors": [{"name": "Auctioneer", "auctions": ["North", "South"]}]},
        "auctionLots": [
            {"auction": "North", "itemName": "North lot", "timeLeftSeconds": 60},
            {"auction": "South", "itemName": "South lot", "timeLeftSeconds": 60}
        ]
    })");
    QVERIFY(fixture.has_value());
    const auto runtime = start(QStringLiteral(R"lua(
        local replies = {}
        common.RegisterEventHandler(function(p)
          replies[#replies + 1] = p
        end, 'EVENT_AUCTION_PROPERTIES')
        assert(auction.GetProperties() == nil)
        function unavailable()
          assert(#replies == 1 and replies[1].sysResult == 'ENUM_AuctionGetParamsResultMsgStatus_ERROR')
          assert(auction.GetProperties() == nil)
        end
        function openNorth()
          local npc = avatar.GetUnitList()[1]
          for _, id in pairs(avatar.GetUnitList()) do
            if userMods.FromWString(object.GetName(id)) == 'Auctioneer' then npc = id end
          end
          local info = object.GetInteractorInfo(npc)
          auction.Open(info.auctions[1])
          auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
        end
        function openSouth()
          assert(auction.GetAuctionsCount() == 0)
          local npc
          for _, id in pairs(avatar.GetUnitList()) do
            if userMods.FromWString(object.GetName(id)) == 'Auctioneer' then npc = id end
          end
          avatar.StartInteract(npc)
          avatar.RequestInteractions()
          auction.Open(avatar.GetInteractorInfo().auctions[2])
          auction.Search({}, AUCTION_ORDERFIELD_NONE, true, 1)
        end
        function checkSouth()
          assert(#replies == 2 and replies[2].sysResult == 'ENUM_AuctionGetParamsResultMsgStatus_SUCCESS')
          assert(auction.GetProperties().searchPageSize > 0)
          assert(auction.GetAuctionsCount() == 1)
          local lot = auction.GetAuctionInfo(auction.GetAuctions()[0])
          assert(lot.timeLeftSeconds > 0 and lot.timeLeftSeconds < 60)
          avatar.StopInteract()
          assert(auction.GetAuctionsCount() == 0 and auction.GetAuctionInfo(lot.id) == nil)
        end
    )lua"), *fixture);
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    const auto run = [&](std::string_view code) {
        return runtime->vm().run(std::span<const char>(code), "auction session");
    };
    runtime->step(16);
    auto result = run("unavailable(); openNorth()");
    QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error().message));
    runtime->step(9'999);
    result = run("unavailable()");
    QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error().message));
    runtime->step(1);
    result = run("unavailable(); openSouth()");
    QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error().message));
    runtime->step(16);
    result = run("checkSouth()");
    QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error().message));
}

// Moving something from one container to another.
//
// The check and the move refuse the same things, and that is the point: a
// caller greys a slot out on the check and then makes the move, and the two
// disagreeing would be a slot that looks free and is not.
void TestEmuWorldItems::movingSomethingFromOneContainerToAnother() {
    const auto runtime = start(QStringLiteral(
        "local potion = avatar.GetInventoryItemId(0)\n"
        "assert(potion ~= nil, 'the bag lost its potion')\n"
        // Slot 2 is the hole the shipped bag leaves; slot 0 is where the potion
        // is standing.
        "local can, clock = containerLib.CheckMoveItem(potion, ITEM_CONT_INVENTORY, 2)\n"
        "assert(can == true and clock == false, 'an empty slot in the same bag')\n"
        "assert(containerLib.CheckMoveItem(potion, ITEM_CONT_INVENTORY, 1) == false,"
        " 'somebody is already standing there')\n"
        "assert(not pcall(containerLib.CheckMoveItem, potion, ITEM_CONT_INVENTORY, 999),"
        " 'outside the container')\n"
        "assert(containerLib.CheckMoveItem(potion, ITEM_CONT_DEPOSITE, 0) == false,"
        " 'a bank nobody has opened has no room in it')\n"
        // ...and moving really moves it.
        "containerLib.MoveItem(potion, ITEM_CONT_INVENTORY, 2)\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 2) == potion, 'it did not go')\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 0) == nil, 'and left where it was')\n"
        // A nil slot asks the client to find room rather than being a missing
        // argument.
        "containerLib.MoveItem(potion, ITEM_CONT_INVENTORY, nil)\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 0) == potion, 'the first free one')\n"
        // The other spelling: by (container, slot) instead of by id.
        "local by, _ = containerLib.CheckMoveSlotItem(ITEM_CONT_INVENTORY, 0,"
        " ITEM_CONT_INVENTORY, 2)\n"
        "assert(by == true, 'the same move, named the other way')\n"
        "containerLib.MoveSlotItem(ITEM_CONT_INVENTORY, 0, ITEM_CONT_INVENTORY, 2)\n"
        "assert(containerLib.GetItem(ITEM_CONT_INVENTORY, 2) == potion, 'and it went')\n"
        "assert(containerLib.CheckMoveSlotItem(ITEM_CONT_INVENTORY, 0,"
        " ITEM_CONT_INVENTORY, 5) == false, 'an empty source slot moves nothing')\n"
        "assert(not pcall(containerLib.MoveItem, potion, ITEM_CONT_INVENTORY, 0, 0))\n"
        "local count = itemLib.GetStackInfo(potion).count\n"
        "assert(count > 1 and containerLib.CheckMoveItem(potion, ITEM_CONT_INVENTORY, 0, 1))\n"
        "containerLib.MoveItem(potion, ITEM_CONT_INVENTORY, 0, 1)\n"
        "local part = containerLib.GetItem(ITEM_CONT_INVENTORY, 0)\n"
        "assert(part ~= potion and itemLib.GetStackInfo(part).count == 1)\n"
        "assert(itemLib.GetResourceId(part) == itemLib.GetResourceId(potion))\n"
        "assert(itemLib.GetStackInfo(potion).count == count - 1)\n"
        "assert(containerLib.IsItemEnabled(potion) == true, 'nothing is in flight')\n"
        "assert(containerLib.IsItemSlotEnabled(ITEM_CONT_INVENTORY, 0) == true, 'nor here')\n"
        "assert(not pcall(containerLib.IsItemSlotEnabled, ITEM_CONT_INVENTORY, 999),"
        " 'an invalid slot raises an error')\n"
        // And who has to be standing there for a container to open at all.
        "assert(containerLib.IsInteracting(ITEM_CONT_INVENTORY) == true,"
        " 'a bag is on the avatar back and needs nobody')\n"
        "assert(containerLib.IsInteracting(ITEM_CONT_DEPOSITE) == false,"
        " 'and nobody is being talked to yet')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    QStringList gaps;
    for (const emu::LogLine& line : runtime->transcript())
        if (line.kind == emu::LogLine::Kind::Unimplemented)
            gaps << line.subject;
    QCOMPARE(gaps.join(QLatin1Char(',')), QString());
}

// Dividing what dropped: the rolls in flight and the astral islands' variants.
//
// The id of a roll has no reader anywhere in the library -- it only ever
// arrives in the event that starts one -- so the first half of this case is
// about the run sending those events at all.
void TestEmuWorldItems::dividingWhatDroppedTheRollsAndTheIslandsVariants() {
    const auto runtime = start(QStringLiteral(
        "Global('masters', {})\n"
        "Global('greeds', {})\n"
        "Global('looters', nil)\n"
        "Global('counts', {})\n"
        "common.RegisterEventHandler(function(p)\n"
        "  table.insert(masters, p.rollId); if #masters == 1 then looters = p.looters end end,"
        " 'EVENT_LOOT_TO_DISTRIBUTE')\n"
        "common.RegisterEventHandler(function(p)\n"
        "  table.insert(greeds, p.rollId); table.insert(counts, p.count) end,"
        " 'EVENT_LOOT_FOR_GREED_NEED')\n"
        "Global('chose', {})\n"
        "common.RegisterEventHandler(function(p) chose.rollId = p.rollId;\n"
        "  chose.name = userMods.FromWString(p.looterName); chose.choice = p.choice;\n"
        "  chose.id = p.looterId end, 'EVENT_GREED_NEED_SELECTED')\n"
        "Global('variant', 0)\n"
        "common.RegisterEventHandler(function() variant = variant + 1 end,"
        " 'EVENT_LOOTSELECTOR_CHANGED')\n"));
    QVERIFY2(m_error.isEmpty(), qPrintable(m_error));
    // The server's message arrives on the first frame, once the addon's
    // handlers are up. Nothing before this tick has a roll id to name.
    runtime->step(16);

    const QString checks = QStringLiteral(
        "assert(#masters == 2 and #greeds == 1, 'the fixture rolls did not announce themselves')\n"
        "assert(apitype(masters[1]) == 'number', 'a roll id')\n"
        "assert(masters[1] ~= greeds[1] and masters[1] ~= masters[2], 'three distinct rolls')\n"
        "assert(counts[1] == 1, 'the stack size')\n"
        // "таблица UniqueId ... (индексируется [0...])" -- from zero, and
        // UniqueIds rather than the ObjectIds the other lists carry.
        "assert(apitype(looters[0]) == 'UniqueId', 'the looters are not unique ids')\n"
        "assert(looters[2] ~= nil and looters[3] == nil, 'three looters, from zero')\n"
        "assert(loot.GetGreedNeedForLootTimeMs() == 45000, 'the auto-roll window')\n"
        // One 16ms frame has passed, and the window ticks with the world's
        // clock now -- which this line proves as much as it reads the value.
        "assert(loot.GetGreedNeedTimeRemainingMs(greeds[1]) == 11984, 'what is left')\n"
        "assert(loot.GetGreedNeedTimeRemainingMs(nil) == 0, 'a roll that is not one')\n"
        // The islands' variants: a catalogue and a choice.
        "local all = loot.GetCommonInfo().allLoot\n"
        "assert(apitype(all[0]) == 'LootGroupId', 'a variant id')\n"
        "assert(all[2] ~= nil and all[3] == nil, 'three variants, from zero')\n"
        "assert(loot.GetLootGroupPartInfo().lootGroup == all[0], 'the one in use')\n"
        "loot.SelectLootGroup(all[1])\n"
        "assert(variant == 1 and loot.GetLootGroupPartInfo().lootGroup == all[1], 'switching')\n"
        // A variant the catalogue does not list is refused, silently and
        // without moving the one in use.
        "loot.SelectLootGroup(avatar.GetId())\n"
        "assert(variant == 1, 'a variant that is not one was accepted')\n"
        // Choosing. A master roll is not one anybody chooses in.
        "loot.SelectGreedNeedForLoot(masters[1], CHOICE_GREED_NEED_NEED)\n"
        "assert(chose.rollId == nil, 'a master roll took a greed/need choice')\n"
        "loot.SelectGreedNeedForLoot(greeds[1], CHOICE_GREED_NEED_NEED)\n"
        "assert(chose.rollId == greeds[1], 'the choice did not announce itself')\n"
        // The client sends what THIS player pressed; everybody else's arrives
        // from the server.
        "assert(chose.name == 'Тестировщик', 'somebody else was made to choose')\n"
        "assert(chose.choice == CHOICE_GREED_NEED_NEED, 'the choice came back wrong')\n"
        "assert(chose.id ~= nil, 'a looter the roster holds has an id')\n"
        // The master's pick ends the roll, and the winner has to be one of the
        // people the server offered.
        "loot.SelectWinnerForLoot(masters[1], group.GetMembers()[2].id)\n"
        "assert(loot.GetGreedNeedTimeRemainingMs(masters[1]) == 0, 'ObjectId winner did not end roll')\n"
        // Switching is one way, and it BEGINS a greed/need distribution -- so
        // the same event that announced the fixture's own greed/need roll
        // arrives again, for this one.
        "loot.SwitchToGreedNeed(masters[2])\n"
        "assert(#greeds == 2 and greeds[2] == masters[2], 'switching did not announce')\n"
        "loot.SwitchToGreedNeed(masters[2])\n"
        "assert(#greeds == 2, 'switching an already-switched roll announced again')\n"
        "loot.SelectWinnerForLoot(masters[2], group.GetMembers()[2].uniqueId)\n"
        "assert(loot.GetGreedNeedTimeRemainingMs(masters[2]) == 19984,"
        " 'a master pick decided a greed/need roll')\n");
    const QByteArray utf8 = checks.toUtf8();
    const auto ran = runtime->vm().run(
        std::span<const char>(utf8), "loot checks");
    QVERIFY2(ran.has_value(), qPrintable(ran.has_value() ? QString() : ran.error().message));
}

} // namespace

QTEST_MAIN(TestEmuWorldItems)
#include "test_emu_world_items.moc"
