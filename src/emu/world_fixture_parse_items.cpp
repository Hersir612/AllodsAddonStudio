// The item-domain parsers of WorldFixture::fromJson: items with their stats,
// activation and craft use, plus the bags and the worn equipment.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>

#include "emu/world_fixture_parse.h"
#include "emu/world_items.h"
#include "emu/world_sheet.h"

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {

namespace {

[[nodiscard]] FixtureItemKinds kindsFrom(const QJsonObject& object) {
    FixtureItemKinds kinds;
    for (const auto& [key, field] :
         std::initializer_list<std::pair<QLatin1StringView, bool FixtureItemKinds::*>>{
             {"weapon"_L1, &FixtureItemKinds::weapon},
             {"gem"_L1, &FixtureItemKinds::gem},
             {"beast"_L1, &FixtureItemKinds::beast},
             {"probe"_L1, &FixtureItemKinds::probe},
             {"copied"_L1, &FixtureItemKinds::copied},
             {"convertible"_L1, &FixtureItemKinds::convertible},
             {"pointed"_L1, &FixtureItemKinds::pointed},
             {"userChoice"_L1, &FixtureItemKinds::userChoice},
             {"multipleUse"_L1, &FixtureItemKinds::multipleUse},
             {"unpackOnPickup"_L1, &FixtureItemKinds::unpackOnPickup},
             {"questRelated"_L1, &FixtureItemKinds::questRelated},
             {"questOperator"_L1, &FixtureItemKinds::questOperator},
             {"guildItem"_L1, &FixtureItemKinds::guildItem},
             {"ritual"_L1, &FixtureItemKinds::ritual},
             {"needCheckPredicates"_L1, &FixtureItemKinds::needCheckPredicates},
             {"iconOnlyInLink"_L1, &FixtureItemKinds::iconOnlyInLink},
             {"guildCreator"_L1, &FixtureItemKinds::guildCreator},
             {"guildComponent"_L1, &FixtureItemKinds::guildComponent},
             {"sosMessageSender"_L1, &FixtureItemKinds::sosMessageSender},
             {"metaEnhancerConvertor"_L1, &FixtureItemKinds::metaEnhancerConvertor},
             {"hideLifestyleWhileNotEquipped"_L1,
              &FixtureItemKinds::hideLifestyleWhileNotEquipped},
             {"usable"_L1, &FixtureItemKinds::usable},
             {"useOnItem"_L1, &FixtureItemKinds::useOnItem},
             {"useOnMount"_L1, &FixtureItemKinds::useOnMount},
             {"useItemTakesActions"_L1, &FixtureItemKinds::useItemTakesActions},
             {"useOnItemTakesActions"_L1, &FixtureItemKinds::useOnItemTakesActions},
             {"useOnMountTakesActions"_L1, &FixtureItemKinds::useOnMountTakesActions},
             {"canActivateForUse"_L1, &FixtureItemKinds::canActivateForUse},
             {"canActivateForUseOnItem"_L1, &FixtureItemKinds::canActivateForUseOnItem},
             {"canActivateForUseOnMount"_L1, &FixtureItemKinds::canActivateForUseOnMount},
             {"canDrop"_L1, &FixtureItemKinds::canDrop},
             {"canSendByMail"_L1, &FixtureItemKinds::canSendByMail},
             {"canCreateAuction"_L1, &FixtureItemKinds::canCreateAuction}})
        kinds.*field = boolOr(object, key, kinds.*field);
    return kinds;
}

// One stat record as an ITEM carries it.
//
// Two sources and not six: an item's bonus has a base and whatever is socketed
// into it, and nothing else -- which is what makes FixtureStat::effective()
// come out as the card's "сумма только base и enchants" with no second rule for
// it. A fixture that wrote `talents` here would be describing a stat the item
// does not have.
[[nodiscard]] FixtureStat itemStatFrom(const QJsonObject& object) {
    FixtureStat stat;
    stat.sysName = stringOr(object, "sysName"_L1, stat.sysName);
    stat.name = stringOr(object, "name"_L1, stat.name);
    stat.tooltipName = stringOr(object, "tooltipName"_L1, stat.tooltipName);
    stat.description = stringOr(object, "shortDescription"_L1, stat.description);
    stat.type = stringOr(object, "type"_L1, stat.type);
    stat.base = doubleOr(object, "base"_L1, doubleOr(object, "value"_L1, stat.base));
    stat.enchants = doubleOr(object, "enchants"_L1, stat.enchants);
    stat.cursed = boolOr(object, "cursed"_L1, stat.cursed);
    return stat;
}

// A table of them, keyed by the stat's enum name. The key IS the sysName when
// the record does not spell one out, because that is what the client reports
// for every stat it names by enum.
[[nodiscard]] std::vector<std::pair<QString, FixtureStat>> itemStatsFrom(
    const QJsonObject& object) {
    std::vector<std::pair<QString, FixtureStat>> stats;
    for (auto at = object.constBegin(); at != object.constEnd(); ++at) {
        FixtureStat stat = itemStatFrom(at.value().toObject());
        if (stat.sysName.isEmpty())
            stat.sysName = at.key();
        stats.emplace_back(at.key(), std::move(stat));
    }
    return stats;
}

[[nodiscard]] FixtureItemBonus itemBonusFrom(const QJsonObject& object) {
    FixtureItemBonus bonus;
    bonus.innate = itemStatsFrom(object.value("innateStats"_L1).toObject());
    bonus.resistances = itemStatsFrom(object.value("resistances"_L1).toObject());
    bonus.special = itemStatsFrom(object.value("specStats"_L1).toObject());
    const QJsonObject misc = object.value("miscStats"_L1).toObject();
    for (const auto& [key, field] :
         std::initializer_list<std::pair<QLatin1StringView, FixtureStat FixtureItemBonus::*>>{
             {"power"_L1, &FixtureItemBonus::power},
             {"stamina"_L1, &FixtureItemBonus::stamina},
             {"wisdom"_L1, &FixtureItemBonus::wisdom},
             {"minDamage"_L1, &FixtureItemBonus::minDamage},
             {"maxDamage"_L1, &FixtureItemBonus::maxDamage},
             {"spellPower"_L1, &FixtureItemBonus::spellPower},
             {"minSpellPower"_L1, &FixtureItemBonus::minSpellPower},
             {"maxSpellPower"_L1, &FixtureItemBonus::maxSpellPower}})
        bonus.*field = itemStatFrom(misc.value(key).toObject());
    bonus.weaponSpeed = doubleOr(misc, "weaponSpeed"_L1, bonus.weaponSpeed);
    bonus.summonedDps = boolOr(misc, "summondDps"_L1, bonus.summonedDps);
    bonus.hideDps = boolOr(misc, "hideDPS"_L1, bonus.hideDps);
    return bonus;
}

// The names of a string enum, kept only where they are one of the family's.
// A typo answers "this tool has no such property" instead of reaching Lua with
// a string nothing declared.
template <FamilyMember Member, std::size_t Count>
[[nodiscard]] QStringList checkedNames(const QJsonArray& array,
                                       const std::array<const char*, Count>& family) {
    QStringList kept;
    for (const QJsonValue value : array)
        if (const QString named = value.toString();
            memberFromName<Member>(family, named).has_value())
            kept.append(named);
    return kept;
}

[[nodiscard]] FixtureItemActivation activationFrom(const QJsonObject& object) {
    FixtureItemActivation activation;
    activation.required = boolOr(object, "required"_L1, activation.required);
    activation.cost = std::max(0, intOr(object, "cost"_L1, activation.cost));
    activation.isActivator = boolOr(object, "isActivator"_L1, activation.isActivator);
    for (const QJsonValue value : object.value("activators"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureItemActivator one;
        one.name = stringOr(fields, "name"_L1, one.name);
        if (one.name.isEmpty())
            continue;
        one.description = stringOr(fields, "description"_L1, one.description);
        one.imageSysName = stringOr(fields, "image"_L1, one.imageSysName);
        activation.activators.push_back(std::move(one));
    }
    activation.alternativeCurrencies = namesFrom(object.value("alternativeCurrencies"_L1).toArray());
    return activation;
}

[[nodiscard]] FixtureItemCraft craftUseFrom(const QJsonObject& object) {
    FixtureItemCraft craft;
    for (const QJsonValue value : object.value("skills"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureCraftSkillUse use;
        use.skill = stringOr(fields, "skill"_L1, use.skill);
        if (use.skill.isEmpty())
            continue;
        use.learned = boolOr(fields, "learned"_L1, use.learned);
        if (fields.contains("minLevel"_L1))
            use.minLevel = intOr(fields, "minLevel"_L1, 0);
        if (fields.contains("maxLevel"_L1))
            use.maxLevel = intOr(fields, "maxLevel"_L1, 0);
        craft.skills.push_back(std::move(use));
    }
    craft.components = namesFrom(object.value("components"_L1).toArray());
    const QJsonObject foraging = object.value("foraging"_L1).toObject();
    craft.foraging = !foraging.isEmpty();
    craft.foragingInstrument = boolOr(foraging, "isInstrument"_L1, craft.foragingInstrument);
    craft.foragingSkills = namesFrom(foraging.value("skills"_L1).toArray());
    const QJsonObject disassembler = object.value("disassembler"_L1).toObject();
    craft.disassembler = !disassembler.isEmpty();
    craft.disassembleSlots =
        checkedNames<DressSlot>(disassembler.value("slots"_L1).toArray(), kDressSlotNames);
    craft.disassembleClasses = namesFrom(disassembler.value("classes"_L1).toArray());
    craft.alchemyJoker = boolOr(object, "alchemyJoker"_L1, craft.alchemyJoker);
    return craft;
}

} // namespace

[[nodiscard]] FixtureItem itemFrom(const QJsonObject& object) {
    FixtureItem item;
    item.fixtureFingerprint = QCryptographicHash::hash(
        QJsonDocument(object).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    item.kinds = kindsFrom(object.value("kinds"_L1).toObject());
    item.sysName = stringOr(object, "sysName"_L1, item.sysName);
    item.name = stringOr(object, "name"_L1, item.name);
    item.description = stringOr(object, "description"_L1, item.description);
    item.imageRef = stringOr(object, "imageRef"_L1, item.imageRef);
    item.resourceId = stringOr(object, "resourceId"_L1, item.resourceId);
    item.itemClassSysName = stringOr(object, "itemClassSysName"_L1, item.itemClassSysName);
    item.itemClassName = stringOr(object, "itemClassName"_L1, item.itemClassName);
    if (const auto quality = memberFromName<ItemQuality>(
            kItemQualityNames, stringOr(object, "quality"_L1, QString())))
        item.quality = *quality;
    if (const auto binding = memberFromName<ItemBinding>(
            kItemBindingNames, stringOr(object, "binding"_L1, QString())))
        item.binding = *binding;
    // No dress slot means "не надевается", which is a real answer rather than a
    // missing one -- most of what a bag holds is not worn anywhere.
    if (const auto dress = memberFromName<DressSlot>(
            kDressSlotNames, stringOr(object, "dressSlot"_L1, QString())))
        item.dressSlot = dress;
    item.level = intOr(object, "level"_L1, item.level);
    item.requiredLevel = intOr(object, "requiredLevel"_L1, item.requiredLevel);
    item.resourceIntId = intOr(object, "resourceIntId"_L1, item.resourceIntId);
    item.shortDescription = stringOr(object, "shortDescription"_L1, item.shortDescription);
    item.enabled = boolOr(object, "enabled"_L1, item.enabled);
    item.useDelayMs = std::max<std::int64_t>(0, int64Or(object, "useDelayMs"_L1, 0));
    item.locked = boolOr(object, "locked"_L1, item.locked);
    item.chargesCount = intOr(object, "chargesCount"_L1, item.chargesCount);
    item.cooldownMs = int64Or(object, "cooldownMs"_L1, item.cooldownMs);
    item.durationMs = int64Or(object, "durationMs"_L1, item.durationMs);
    item.prepared = boolOr(object, "prepared"_L1, item.prepared);
    item.autocast = boolOr(object, "autocast"_L1, item.autocast);
    item.autocastEffect = boolOr(object, "autocastEffect"_L1, item.autocastEffect);
    item.sysTLIcon = stringOr(object, "sysTLIcon"_L1, item.sysTLIcon);
    item.sysBRIcon = stringOr(object, "sysBRIcon"_L1, item.sysBRIcon);
    item.forceShowLevel = boolOr(object, "forceShowLevel"_L1, item.forceShowLevel);
    item.count = std::max(1, intOr(object, "count"_L1, item.count));
    item.stackLimit = std::max(item.count, intOr(object, "stackLimit"_L1, item.stackLimit));
    item.sellPrice = std::max(0, intOr(object, "sellPrice"_L1, item.sellPrice));
    item.gearScore = std::max(0, intOr(object, "gearScore"_L1, item.gearScore));
    item.foregroundLevel =
        std::max(0, intOr(object, "foregroundLevel"_L1, item.foregroundLevel));
    item.bound = boolOr(object, "bound"_L1, item.bound);
    item.cursed = boolOr(object, "cursed"_L1, item.cursed);
    item.tradable = boolOr(object, "tradable"_L1, item.tradable);
    item.needVisualizeQuality =
        boolOr(object, "needVisualizeQuality"_L1, item.needVisualizeQuality);
    item.hasSetBonus = boolOr(object, "hasSetBonus"_L1, item.hasSetBonus);
    item.temporaryDurationMs =
        std::max<std::int64_t>(0, int64Or(object, "temporaryDurationMs"_L1,
                                          item.temporaryDurationMs));
    item.temporaryRemainingMs = std::clamp<std::int64_t>(
        int64Or(object, "temporaryRemainingMs"_L1, item.temporaryDurationMs), 0,
        item.temporaryDurationMs);
    // The workbench's view. Names, checked against their families, so that a
    // typo answers with "not an enchant" rather than reaching lua_getglobal
    // with a name nothing declared.
    if (const QString slot = stringOr(object, "enchantSlot"_L1, QString());
        memberFromName<EnchantSlot>(kEnchantSlotNames, slot).has_value())
        item.enchantSlot = slot;
    for (const QJsonValue quality : object.value("enchantQualities"_L1).toArray())
        if (const QString named = quality.toString();
            memberFromName<ItemQuality>(kItemQualityNames, named).has_value())
            item.enchantQualities.append(named);
    for (const QJsonValue slot : object.value("enchantSlots"_L1).toArray())
        if (const QString named = slot.toString();
            memberFromName<EnchantSlot>(kEnchantSlotNames, named).has_value())
            item.enchantSlots.append(named);
    const QJsonObject slotStats = object.value("slotStats"_L1).toObject();
    for (auto stat = slotStats.begin(); stat != slotStats.end(); ++stat) {
        if (!memberFromName<EnchantSlot>(kEnchantSlotNames, stat.key()).has_value())
            continue;
        std::vector<int> which;
        for (const QJsonValue one : stat.value().toArray())
            which.push_back(one.toInt());
        if (!which.empty())
            item.slotStats.emplace(stat.key(), std::move(which));
    }
    item.category = stringOr(object, "category"_L1, item.category);
    for (const QJsonValue slot : object.value("compatibleSlots"_L1).toArray())
        if (const QString named = slot.toString();
            memberFromName<DressSlot>(kDressSlotNames, named).has_value())
            item.compatibleSlots.append(named);
    // Naming a set is what MAKES an item a set item: the flag and the name
    // cannot be allowed to disagree, and the name is the one that carries more.
    item.setBonus = stringOr(object, "setBonus"_L1, item.setBonus);
    if (!item.setBonus.isEmpty())
        item.hasSetBonus = true;
    item.bonus = itemBonusFrom(object.value("bonus"_L1).toObject());
    const auto buffs = object.value("buffBonuses"_L1).toObject();
    for (auto it = buffs.constBegin(); it != buffs.constEnd(); ++it)
        item.buffBonuses.emplace(it.key(), itemBonusFrom(it.value().toObject()));
    for (const QJsonValue value : object.value("actionGroups"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureItemActionGroup group;
        group.actionGroup = stringOr(fields, "actionGroup"_L1, group.actionGroup);
        const QJsonObject bonuses = fields.value("statBonuses"_L1).toObject();
        for (auto at = bonuses.constBegin(); at != bonuses.constEnd(); ++at)
            group.statBonuses.emplace_back(at.key(), at.value().toDouble(0.0));
        item.actionGroups.push_back(std::move(group));
    }
    const QJsonObject budgets = object.value("budgets"_L1).toObject();
    for (auto at = budgets.constBegin(); at != budgets.constEnd(); ++at)
        item.budgets.emplace_back(at.key(), at.value().toDouble(0.0));
    for (const QJsonValue value : object.value("extraDescs"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureItemExtraDesc desc;
        desc.text = stringOr(fields, "text"_L1, desc.text);
        if (desc.text.isEmpty())
            continue;
        for (const QJsonValue one : fields.value("ratings"_L1).toArray()) {
            const QJsonObject rating = one.toObject();
            FixtureItemRating entry;
            entry.name = stringOr(rating, "name"_L1, entry.name);
            entry.value = doubleOr(rating, "value"_L1, entry.value);
            entry.textValue = stringOr(rating, "textValue"_L1, entry.textValue);
            if (!entry.name.isEmpty())
                desc.ratings.push_back(std::move(entry));
        }
        item.extraDescs.push_back(std::move(desc));
    }
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView,
                                         std::vector<FixtureItemUsage> FixtureItem::*>>{
             {"usages"_L1, &FixtureItem::usages},
             {"usagesOnItem"_L1, &FixtureItem::usagesOnItem},
             {"usagesOnMount"_L1, &FixtureItem::usagesOnMount}})
        for (const QJsonValue value : object.value(key).toArray()) {
            const QJsonObject fields = value.toObject();
            FixtureItemUsage usage;
            usage.consumeItems = std::max(0, intOr(fields, "consumeItems"_L1, usage.consumeItems));
            usage.consumeTargetItem =
                std::max(0, intOr(fields, "consumeTargetItem"_L1, usage.consumeTargetItem));
            usage.description = stringOr(fields, "description"_L1, usage.description);
            usage.imageSysName = stringOr(fields, "image"_L1, usage.imageSysName);
            usage.givenCurrency = stringOr(fields, "givenCurrency"_L1, usage.givenCurrency);
            usage.givenItem = stringOr(fields, "givenItem"_L1, usage.givenItem);
            usage.givenUnlock = stringOr(fields, "givenUnlock"_L1, usage.givenUnlock);
            usage.givenCount = intOr(fields, "givenCount"_L1, usage.givenCount);
            if (fields.contains("maxStack"_L1))
                usage.maxStack = std::max(0, intOr(fields, "maxStack"_L1, 0));
            usage.sysName = stringOr(fields, "sysName"_L1, usage.sysName);
            usage.warning = stringOr(fields, "warning"_L1, usage.warning);
            (item.*into).push_back(std::move(usage));
        }
    item.warningUseText = stringOr(object, "warningUseText"_L1, item.warningUseText);
    item.useStack = boolOr(object, "useStack"_L1, item.useStack);
    item.useAmount = intOr(object, "useAmount"_L1, item.useAmount);
    item.useOnItemCursor = stringOr(object, "useOnItemCursor"_L1, item.useOnItemCursor);
    item.useOnMountCursor = stringOr(object, "useOnMountCursor"_L1, item.useOnMountCursor);
    for (const QJsonValue value : object.value("alternativePrices"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureAlternativePrice price;
        price.currency = stringOr(fields, "currency"_L1, price.currency);
        if (price.currency.isEmpty())
            continue;
        price.value = intOr(fields, "value"_L1, price.value);
        item.alternativePrices.push_back(std::move(price));
    }
    item.onRewardsExchange = boolOr(object, "onRewardsExchange"_L1, item.onRewardsExchange);
    item.canExchange = boolOr(object, "canExchange"_L1, item.canExchange);
    item.source = stringOr(object, "source"_L1, item.source);
    item.dropWarning = stringOr(object, "dropWarning"_L1, item.dropWarning);
    item.ownershipLimit = std::max(0, intOr(object, "ownershipLimit"_L1, item.ownershipLimit));
    item.couponItems = namesFrom(object.value("couponItems"_L1).toArray());
    item.coupon = boolOr(object, "coupon"_L1, !item.couponItems.isEmpty());
    item.bundle = namesFrom(object.value("bundle"_L1).toArray());
    if (object.contains("boxUsesStack"_L1))
        item.boxUsesStack = boolOr(object, "boxUsesStack"_L1, false);
    if (const QJsonObject mob = object.value("includedMob"_L1).toObject(); !mob.isEmpty()) {
        FixtureIncludedMob one;
        one.beastType = stringOr(mob, "beastType"_L1, one.beastType);
        one.name = stringOr(mob, "name"_L1, one.name);
        one.title = stringOr(mob, "title"_L1, one.title);
        one.description = stringOr(mob, "description"_L1, one.description);
        one.race = stringOr(mob, "race"_L1, one.race);
        item.includedMob = std::move(one);
    }
    item.includedMountSkin = stringOr(object, "includedMountSkin"_L1, item.includedMountSkin);
    item.spell = stringOr(object, "spell"_L1, item.spell);
    item.stateCooldownMs =
        std::max<std::int64_t>(0, int64Or(object, "stateCooldownMs"_L1, item.stateCooldownMs));
    item.blockingCause = stringOr(object, "blockingCause"_L1, item.blockingCause);
    item.blockingInNotPredicate =
        boolOr(object, "blockingInNotPredicate"_L1, item.blockingInNotPredicate);
    item.activation = activationFrom(object.value("activation"_L1).toObject());
    // "От 0.0 до 99.9" -- a fixture outside the range describes a state the
    // client cannot send, so it is clamped rather than believed.
    item.metaImprovement =
        std::clamp(doubleOr(object, "metaImprovement"_L1, item.metaImprovement), 0.0, 99.9);
    if (const QJsonObject rune = object.value("rune"_L1).toObject(); !rune.isEmpty()) {
        FixtureItemRune one;
        one.level = std::max(0, intOr(rune, "level"_L1, one.level));
        one.zodiacSign = stringOr(rune, "zodiacSign"_L1, one.zodiacSign);
        one.offensiveBonus = doubleOr(rune, "offensiveBonus"_L1, one.offensiveBonus);
        one.defensiveBonus = doubleOr(rune, "defensiveBonus"_L1, one.defensiveBonus);
        one.upgradedItem = stringOr(rune, "upgradedItem"_L1, one.upgradedItem);
        item.rune = std::move(one);
    }
    if (object.contains("runeCombiner"_L1))
        item.runeCombiner = boolOr(object, "runeCombiner"_L1, false);
    item.craft = craftUseFrom(object.value("craft"_L1).toObject());
    if (const QJsonObject tool = object.value("craftTool"_L1).toObject(); !tool.isEmpty()) {
        FixtureItemCraftTool one;
        one.properties =
            checkedNames<int>(tool.value("properties"_L1).toArray(), kToolPropertyNames);
        for (const QJsonValue value : tool.value("improvers"_L1).toArray()) {
            const QJsonObject fields = value.toObject();
            FixtureToolImprover improver;
            improver.item = stringOr(fields, "item"_L1, improver.item);
            if (improver.item.isEmpty())
                continue;
            improver.properties =
                checkedNames<int>(fields.value("properties"_L1).toArray(), kToolPropertyNames);
            one.improvers.push_back(std::move(improver));
        }
        item.craftTool = std::move(one);
    }
    return item;
}

[[nodiscard]] std::vector<FixtureContainer> containersFrom(const QJsonArray& array) {
    std::vector<FixtureContainer> out;
    for (const auto& value : array) {
        const QJsonObject object = value.toObject();
        const auto slotType = memberFromName<ItemContainer>(
            kItemContainerNames, stringOr(object, "slotType"_L1, QString()));
        if (!slotType.has_value())
            continue; // a container nobody can name is not a container
        FixtureContainer container{.slotType = *slotType,
                                   .size = std::max(0, intOr(object, "size"_L1, 0))};
        // "Ключи - номера слотов (от 0 до GetSize - 1)... таблица может
        // содержать дыры": the gaps are written down as gaps, by naming the
        // slot each item is in rather than listing them in order.
        for (const auto& entry : object.value("filled"_L1).toArray()) {
            const QJsonObject filled = entry.toObject();
            container.filled.emplace_back(intOr(filled, "slot"_L1, 0),
                                          itemFrom(filled.value("item"_L1).toObject()));
        }
        out.push_back(std::move(container));
    }
    return out;
}

[[nodiscard]] std::vector<FixtureEquipment> equipmentFrom(const QJsonArray& array) {
    std::vector<FixtureEquipment> out;
    for (const auto& value : array) {
        const QJsonObject object = value.toObject();
        const auto slotType = memberFromName<ItemContainer>(
            kItemContainerNames, stringOr(object, "slotType"_L1, QString()));
        if (!slotType.has_value())
            continue;
        FixtureEquipment equipment{.slotType = *slotType};
        equipment.owner = stringOr(object, "owner"_L1, QString());
        for (const auto& entry : object.value("worn"_L1).toArray()) {
            const QJsonObject object2 = entry.toObject();
            const auto slot = memberFromName<DressSlot>(
                kDressSlotNames, stringOr(object2, "slot"_L1, QString()));
            if (!slot.has_value())
                continue;
            equipment.worn.emplace_back(*slot, itemFrom(object2.value("item"_L1).toObject()));
        }
        out.push_back(std::move(equipment));
    }
    return out;
}

} // namespace aoui::emu
