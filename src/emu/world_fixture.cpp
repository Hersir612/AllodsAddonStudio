#include "emu/world_fixture.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLatin1StringView>

#include "base/narrow_number.h"
#include "emu/api_stubs.h" // ensureEmuResources: the fixture lives in the same resource
#include "emu/class_action_presets.h"
#include "emu/world_battle.h"
#include "emu/world_catalogues.h"
#include "emu/world_chargen.h"
#include "emu/world_craft.h"
#include "emu/world_fixture_parse.h" // the split-out domain parsers
#include "emu/world_ids.h"           // SceneRole, whose definition lives with the ids
#include "emu/world_items.h"         // memberFromName, the shared name-to-enumerator lookup
#include "emu/world_options.h"
#include "emu/world_mentor.h"
#include "emu/world_order.h"
#include "emu/world_quests.h"
#include "emu/world_services.h"
#include "emu/world_social.h"

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {
namespace {

constexpr const char* kDefaultFixture = ":/emu/world_default.json";

} // namespace

// Readers that leave the default in place when a key is absent -- a fixture
// only has to say what differs from the default world.
[[nodiscard]] QString stringOr(const QJsonObject& object, QLatin1StringView key,
                               const QString& fallback) {
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString() : fallback;
}

[[nodiscard]] int intOr(const QJsonObject& object, QLatin1StringView key, int fallback) {
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toInt() : fallback;
}

[[nodiscard]] bool boolOr(const QJsonObject& object, QLatin1StringView key, bool fallback) {
    const QJsonValue value = object.value(key);
    return value.isBool() ? value.toBool() : fallback;
}

// Coordinates and the frame rate are the only fractional fields a fixture
// carries; a non-finite one from a hand-written file would travel straight
// into the distance arithmetic, so it is refused here rather than there.
[[nodiscard]] double doubleOr(const QJsonObject& object, QLatin1StringView key, double fallback) {
    const QJsonValue value = object.value(key);
    if (!value.isDouble())
        return fallback;
    const double number = value.toDouble();
    return std::isfinite(number) ? number : fallback;
}

[[nodiscard]] std::int64_t int64Or(const QJsonObject& object, QLatin1StringView key,
                                   std::int64_t fallback) {
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toInteger() : fallback;
}

[[nodiscard]] QStringList namesFrom(const QJsonArray& array) {
    QStringList names;
    for (const QJsonValue value : array)
        if (const QString name = value.toString(); !name.isEmpty())
            names << name;
    return names;
}

// The sections of a fixture, in the order the file has always been read.
//
// fromJson() was one function of 1338 lines. Nothing below changed but where a
// line lives: each section still reads its own keys out of `root` into the
// fixture, in the same order. The names say what is in a
// section -- several are a list, because the order is the file's history, not
// a design.
namespace {

void readAvatarAndCompany(const QJsonObject& root, WorldFixture& fixture) {
    const QJsonObject zone = root.value("zone"_L1).toObject();
    fixture.zoneName = stringOr(zone, "name"_L1, fixture.zoneName);
    fixture.subZoneName = stringOr(zone, "subZone"_L1, fixture.subZoneName);
    fixture.sysZoneName = stringOr(zone, "sysName"_L1, fixture.sysZoneName);
    fixture.sysSubZoneName = stringOr(zone, "sysSubName"_L1, fixture.sysSubZoneName);
    fixture.allodName = stringOr(zone, "allod"_L1, fixture.allodName);
    fixture.mapSysName = stringOr(zone, "mapSysName"_L1, fixture.mapSysName);
    fixture.mapName = stringOr(zone, "mapName"_L1, fixture.mapName);
    fixture.zoneAttributes = namesFrom(zone.value("attributes"_L1).toArray());
    fixture.avatar = unitFrom(root.value("avatar"_L1).toObject());
    if (const QJsonValue target = root.value("target"_L1); target.isObject())
        fixture.target = unitFrom(target.toObject());
    for (const QJsonValue member : root.value("group"_L1).toArray())
        if (member.isObject())
            fixture.group.push_back(unitFrom(member.toObject()));
    // "raid": [ [ {...}, {...} ], [ ... ] ] -- a list of groups, as
    // raid.GetMembers reports it. A flat list of players would have to invent
    // the grouping, and the grouping is what a raid frame draws.
    for (const QJsonValue group : root.value("raid"_L1).toArray()) {
        std::vector<FixtureUnit> members;
        for (const QJsonValue member : group.toArray())
            if (member.isObject())
                members.push_back(unitFrom(member.toObject()));
        // An EMPTY subgroup is kept: the raid's shape is the number of groups
        // it has, and a group nobody stands in is still one somebody can be
        // moved into. Dropping it made raid.IsolateMember have nowhere to go.
        fixture.raid.push_back(std::move(members));
    }
    for (const QJsonValue mob : root.value("mobs"_L1).toArray())
        if (mob.isObject()) {
            FixtureUnit unit = unitFrom(mob.toObject());
            // A mob is not a player unless the fixture insists otherwise: the
            // default the other lists want is the wrong one here, and
            // unit.GetSex answers nil for anything that is not a character.
            unit.player = boolOr(mob.toObject(), "player"_L1, false);
            fixture.mobs.push_back(std::move(unit));
        }

    if (const QJsonObject exp = root.value("experience"_L1).toObject(); !exp.isEmpty()) {
        fixture.currentExp = int64Or(exp, "currentExp"_L1, fixture.currentExp);
        fixture.currentLevelExp = int64Or(exp, "currentLevelExp"_L1, fixture.currentLevelExp);
        fixture.nextLevelExp = int64Or(exp, "nextLevelExp"_L1, fixture.nextLevelExp);
        fixture.extraExp = int64Or(exp, "extraExp"_L1, fixture.extraExp);
        fixture.extraExpCap = int64Or(exp, "extraExpCap"_L1, fixture.extraExpCap);
        fixture.expBonus = doubleOr(exp, "bonus"_L1, fixture.expBonus);
        fixture.pvpExp = int64Or(exp, "pvpExp"_L1, fixture.pvpExp);
    }
    fixture.soulExperience = int64Or(root, "soulExperience"_L1, fixture.soulExperience);
    fixture.money = int64Or(root, "money"_L1, fixture.money);
    fixture.hasHearthStone = boolOr(root, "hasHearthStone"_L1, fixture.hasHearthStone);
    fixture.freeStatPoints = std::max(0, intOr(root, "freeStatPoints"_L1, fixture.freeStatPoints));
    fixture.pvpKills = std::max(0, intOr(root, "pvpKills"_L1, fixture.pvpKills));
    fixture.auctionPropertiesFailures = std::max(0, intOr(root, "auctionPropertiesFailures"_L1, 0));
    for (const QJsonValue lot : root.value("auctionLots"_L1).toArray()) {
        if (!lot.isObject())
            continue;
        const QJsonObject fields = lot.toObject();
        FixtureAuctionLot one;
        one.itemSysName = stringOr(fields, "itemSysName"_L1, one.itemSysName);
        one.itemResourceId = stringOr(fields, "itemResourceId"_L1, {});
        one.itemName = stringOr(fields, "itemName"_L1, one.itemName);
        one.sellerName = stringOr(fields, "sellerName"_L1, one.sellerName);
        one.bidderName = stringOr(fields, "bidderName"_L1, one.bidderName);
        one.auction = stringOr(fields, "auction"_L1, {});
        one.itemType = stringOr(fields, "itemType"_L1, {});
        if (fields.contains("timeLeftSeconds"_L1)) {
            constexpr std::int64_t kMillisecondsPerSecond = 1000;
            one.expiresAtMs = base::mulSaturating(
                std::max<std::int64_t>(0, int64Or(fields, "timeLeftSeconds"_L1, 0)),
                kMillisecondsPerSecond);
        }
        one.startPrice = std::max<std::int64_t>(0, int64Or(fields, "startPrice"_L1, 0));
        const auto bid = int64Or(fields, "currentBid"_L1, 0);
        one.currentBid = bid > 0 ? std::max(one.startPrice, bid) : 0;
        one.buyoutPrice = std::max<std::int64_t>(0, int64Or(fields, "buyoutPrice"_L1, 0));
        one.participationStatus =
            stringOr(fields, "participationStatus"_L1, one.participationStatus);
        if (one.participationStatus == "ENUM_AuctionDescriptorParticipationStatus_BIDDER"_L1)
            one.participationStatus = one.bidderName == fixture.avatar.name
                                          ? QStringLiteral("ENUM_AuctionDescriptorParticipationStatus_WINNER")
                                          : QStringLiteral("ENUM_AuctionDescriptorParticipationStatus_NONE");
        fixture.lots.push_back(std::move(one));
    }
    for (const QJsonValue category : root.value("wardrobe"_L1).toArray()) {
        if (!category.isObject())
            continue;
        const QJsonObject fields = category.toObject();
        FixtureCheckroomCategory one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        for (const QJsonValue collection : fields.value("collections"_L1).toArray()) {
            if (!collection.isObject())
                continue;
            const QJsonObject collectionFields = collection.toObject();
            FixtureCheckroomCollection group;
            group.sysName = stringOr(collectionFields, "sysName"_L1, group.sysName);
            group.name = stringOr(collectionFields, "name"_L1, group.name);
            for (const QJsonValue piece : collectionFields.value("items"_L1).toArray()) {
                if (!piece.isObject())
                    continue;
                const QJsonObject pieceFields = piece.toObject();
                FixtureCheckroomItem worn;
                worn.sysName = stringOr(pieceFields, "sysName"_L1, worn.sysName);
                worn.name = stringOr(pieceFields, "name"_L1, worn.name);
                worn.equipped = boolOr(pieceFields, "equipped"_L1, worn.equipped);
                worn.icon = stringOr(pieceFields, "icon"_L1, worn.icon);
                // Read by NAME and checked against the family, so that a typo in
                // a fixture answers with the documented default instead of
                // reaching lua_getglobal with a name nothing declared.
                if (const QString quality = stringOr(pieceFields, "quality"_L1, QString());
                    memberFromName<ItemQuality>(kItemQualityNames, quality).has_value())
                    worn.quality = quality;
                if (const QString slot = stringOr(pieceFields, "dressSlot"_L1, QString());
                    memberFromName<DressSlot>(kDressSlotNames, slot).has_value())
                    worn.dressSlot = slot;
                worn.hideNotLearned =
                    boolOr(pieceFields, "hideNotLearned"_L1, worn.hideNotLearned);
                group.items.push_back(std::move(worn));
            }
            for (const QJsonValue cast : collectionFields.value("spells"_L1).toArray()) {
                if (!cast.isObject())
                    continue;
                const QJsonObject castFields = cast.toObject();
                FixtureCheckroomSpell known;
                known.sysName = stringOr(castFields, "sysName"_L1, known.sysName);
                known.name = stringOr(castFields, "name"_L1, known.name);
                known.hideWhileNotLearned =
                    boolOr(castFields, "hideWhileNotLearned"_L1, known.hideWhileNotLearned);
                group.spells.push_back(std::move(known));
            }
            one.collections.push_back(std::move(group));
        }
        fixture.wardrobe.push_back(std::move(one));
    }
}

void readBoards(const QJsonObject& root, WorldFixture& fixture) {
    for (const QJsonValue medal : root.value("medals"_L1).toArray()) {
        if (!medal.isObject())
            continue;
        const QJsonObject fields = medal.toObject();
        FixtureMedal one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.rankSysName = stringOr(fields, "rankSysName"_L1, one.rankSysName);
        one.categoryIndex = std::max(0, intOr(fields, "categoryIndex"_L1, one.categoryIndex));
        one.finishDate = int64Or(fields, "finishDate"_L1, one.finishDate);
        one.canLink = boolOr(fields, "canLink"_L1, one.canLink);
        one.category = stringOr(fields, "category"_L1, one.category);
        one.subCategory = stringOr(fields, "subCategory"_L1, one.subCategory);
        for (const QJsonValue rank : fields.value("ranks"_L1).toArray()) {
            if (!rank.isObject())
                continue;
            const QJsonObject at = rank.toObject();
            one.ranks.push_back(FixtureMedalRank{
                .sysName = stringOr(at, "sysName"_L1, QString()),
                .name = stringOr(at, "name"_L1, QString()),
                .description = stringOr(at, "description"_L1, QString()),
                .rewardDescription = stringOr(at, "reward"_L1, QString()),
                .completeProgress = std::max(0, intOr(at, "completeProgress"_L1, 0)),
                .score = std::max(0, intOr(at, "score"_L1, 0))});
        }
        fixture.medals.push_back(std::move(one));
    }
    for (const QJsonValue tutorial : root.value("tutorials"_L1).toArray()) {
        if (!tutorial.isObject())
            continue;
        const QJsonObject fields = tutorial.toObject();
        FixtureTutorial one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.categorySysName = stringOr(fields, "categorySysName"_L1, one.categorySysName);
        one.minLevel = std::max(1, intOr(fields, "minLevel"_L1, one.minLevel));
        one.maxLevel = std::max(0, intOr(fields, "maxLevel"_L1, one.maxLevel));
        one.forced = boolOr(fields, "forced"_L1, one.forced);
        one.unlearnable = boolOr(fields, "unlearnable"_L1, one.unlearnable);
        one.text = stringOr(fields, "text"_L1, one.text);
        one.shortText = stringOr(fields, "shortText"_L1, one.shortText);
        one.link = stringOr(fields, "link"_L1, one.link);
        const QJsonObject bind = fields.value("bind"_L1).toObject();
        one.bindSection = stringOr(bind, "section"_L1, one.bindSection);
        one.bindName = stringOr(bind, "name"_L1, one.bindName);
        for (const QJsonValue popUp : fields.value("popUps"_L1).toArray()) {
            if (!popUp.isObject())
                continue;
            const QJsonObject at = popUp.toObject();
            one.popUps.push_back(
                FixtureTutorialPopUp{.text = stringOr(at, "text"_L1, QString()),
                                     .target = stringOr(at, "target"_L1, QString())});
        }
        fixture.tutorials.push_back(std::move(one));
    }
    for (const QJsonValue category : root.value("tutorialCategories"_L1).toArray()) {
        if (!category.isObject())
            continue;
        const QJsonObject fields = category.toObject();
        fixture.tutorialCategories.push_back(FixtureTutorialCategory{
            .sysName = stringOr(fields, "sysName"_L1, QString()),
            .name = stringOr(fields, "name"_L1, QString()),
            .hidden = boolOr(fields, "hidden"_L1, false)});
    }
    for (const QJsonValue section : root.value("boardSections"_L1).toArray()) {
        if (!section.isObject())
            continue;
        const QJsonObject fields = section.toObject();
        FixtureBulletinSection one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.lengthLimit = std::max(1, intOr(fields, "lengthLimit"_L1, one.lengthLimit));
        fixture.boardSections.push_back(std::move(one));
    }
    for (const QJsonValue post : root.value("boardPosts"_L1).toArray()) {
        if (!post.isObject())
            continue;
        const QJsonObject fields = post.toObject();
        FixtureBulletinPost one;
        one.sectionSysName = stringOr(fields, "sectionSysName"_L1, one.sectionSysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.guildName = stringOr(fields, "guildName"_L1, one.guildName);
        one.text = stringOr(fields, "text"_L1, one.text);
        one.premium = boolOr(fields, "premium"_L1, one.premium);
        one.online = boolOr(fields, "online"_L1, one.online);
        one.level = std::max(1, intOr(fields, "level"_L1, one.level));
        one.zoneName = stringOr(fields, "zoneName"_L1, one.zoneName);
        fixture.boardPosts.push_back(std::move(one));
    }
    fixture.boardPostLimit = std::max(0, intOr(root, "boardPostLimit"_L1, 0));
    fixture.boardPostCurrency = stringOr(root, "boardPostCurrency"_L1, QString());
    fixture.boardPostPrice = std::max(0, intOr(root, "boardPostPrice"_L1, 0));
    fixture.boardOperation = boolOr(root, "boardOperation"_L1, false);
}

void readChargenSoulAndCraft(const QJsonObject& root, WorldFixture& fixture) {
    const QJsonObject chargen = root.value("chargen"_L1).toObject();
    for (const QJsonValue faction : chargen.value("factions"_L1).toArray()) {
        if (!faction.isObject())
            continue;
        const QJsonObject fields = faction.toObject();
        FixtureChargenFaction one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        for (const QJsonValue race : fields.value("races"_L1).toArray()) {
            if (!race.isObject())
                continue;
            const QJsonObject raceFields = race.toObject();
            FixtureChargenRace kind;
            kind.name = stringOr(raceFields, "name"_L1, kind.name);
            kind.sysName = stringOr(raceFields, "sysName"_L1, kind.sysName);
            kind.trio = boolOr(raceFields, "trio"_L1, kind.trio);
            kind.pet = boolOr(raceFields, "pet"_L1, kind.pet);
            for (const QJsonValue klass : raceFields.value("classes"_L1).toArray()) {
                if (!klass.isObject())
                    continue;
                const QJsonObject classFields = klass.toObject();
                FixtureRaceClass pair;
                pair.name = stringOr(classFields, "name"_L1, pair.name);
                pair.description = stringOr(classFields, "description"_L1, pair.description);
                pair.sysName = stringOr(classFields, "sysName"_L1, pair.sysName);
                pair.classId = stringOr(classFields, "classId"_L1, pair.classId);
                kind.classes.push_back(std::move(pair));
            }
            one.races.push_back(std::move(kind));
        }
        fixture.chargenFactions.push_back(std::move(one));
    }
    fixture.chargenGrowthCount = intOr(chargen, "growthCount"_L1, fixture.chargenGrowthCount);
    const QJsonObject variations = chargen.value("variationCounts"_L1).toObject();
    for (auto count = variations.begin(); count != variations.end(); ++count)
        if (const int many = count.value().toInt(); many > 0)
            fixture.chargenVariationCounts.emplace(count.key(), many);
    for (const QJsonValue body : chargen.value("remorts"_L1).toArray()) {
        if (!body.isObject())
            continue;
        const QJsonObject fields = body.toObject();
        FixtureRemort one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.avatarServerId = int64Or(fields, "id"_L1, int64Or(fields, "avatarServerId"_L1, one.avatarServerId));
        one.level = intOr(fields, "level"_L1, one.level);
        one.sysClassName = stringOr(fields, "sysClassName"_L1, one.sysClassName);
        one.sysRaceName = stringOr(fields, "sysRaceName"_L1, one.sysRaceName);
        one.active = boolOr(fields, "active"_L1, one.active);
        one.primary = boolOr(fields, "primary"_L1, one.primary);
        one.anonymous = boolOr(fields, "anonymous"_L1, one.anonymous);
        fixture.remorts.push_back(std::move(one));
    }
    const QJsonObject soul = root.value("soulProgress"_L1).toObject();
    for (const QJsonValue node : soul.value("nodes"_L1).toArray()) {
        if (!node.isObject())
            continue;
        const QJsonObject fields = node.toObject();
        FixtureSoulNode one;
        one.id = intOr(fields, "id"_L1, one.id);
        one.x = intOr(fields, "x"_L1, one.x);
        one.y = intOr(fields, "y"_L1, one.y);
        one.start = boolOr(fields, "start"_L1, one.start);
        one.socketSysName = stringOr(fields, "socket"_L1, one.socketSysName);
        one.gemSlot = intOr(fields, "gemSlot"_L1, one.gemSlot);
        if (const QString quality = stringOr(fields, "quality"_L1, QString());
            memberFromName<ItemQuality>(kItemQualityNames, quality).has_value())
            one.quality = quality;
        fixture.soulNodes.push_back(std::move(one));
    }
    for (const QJsonValue edge : soul.value("edges"_L1).toArray()) {
        if (!edge.isObject())
            continue;
        const QJsonObject fields = edge.toObject();
        fixture.soulEdges.push_back({.first = intOr(fields, "first"_L1, 0),
                                     .second = intOr(fields, "second"_L1, 0)});
    }
    for (const QJsonValue picked : soul.value("selected"_L1).toArray())
        fixture.selectedSoulTalents.push_back(picked.toInt());
    fixture.soulGraphVersion = intOr(soul, "version"_L1, fixture.soulGraphVersion);
    fixture.soulMaxLevel = intOr(soul, "maxLevel"_L1, fixture.soulMaxLevel);
    fixture.soulMinLevel = intOr(soul, "minLevel"_L1, fixture.soulMinLevel);
    fixture.soulRerollPrice = int64Or(soul, "rerollPrice"_L1, fixture.soulRerollPrice);
    if (const QString slot = stringOr(root, "customizingSlot"_L1, QString());
        memberFromName<DressSlot>(kDressSlotNames, slot).has_value())
        fixture.customizingSlot = slot;
    const QJsonObject workshop = root.value("craft"_L1).toObject();
    fixture.craftSkill = workshop.value("skill"_L1).toString();
    fixture.craftTool = workshop.value("tool"_L1).toString();
    fixture.alchemyTool = root.value("alchemy"_L1).toObject().value("tool"_L1).toString();
    for (const auto sample : workshop.value("samples"_L1).toArray()) {
        auto item = itemFrom(sample.toObject());
        if (!item.sysName.isEmpty())
            fixture.craftSamples.push_back(std::move(item));
    }
    for (const QJsonValue recipe : workshop.value("forgeRecipes"_L1).toArray()) {
        if (!recipe.isObject())
            continue;
        const QJsonObject fields = recipe.toObject();
        FixtureForgeRecipe one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.tierSysName = stringOr(fields, "tier"_L1, one.tierSysName);
        one.resultSysName = stringOr(fields, "result"_L1, one.resultSysName);
        one.price = int64Or(fields, "price"_L1, one.price);
        one.available = boolOr(fields, "available"_L1, one.available);
        one.goldenSlots = boolOr(fields, "goldenSlots"_L1, one.goldenSlots);
        for (const QJsonValue what : fields.value("resources"_L1).toArray())
            if (const QString named = what.toString(); !named.isEmpty())
                one.resources.append(named);
        for (const QJsonValue why : fields.value("requirements"_L1).toArray())
            if (const QString named = why.toString(); !named.isEmpty())
                one.requirements.append(named);
        for (const QJsonValue cost : fields.value("altCurrencies"_L1).toArray()) {
            if (!cost.isObject())
                continue;
            const QJsonObject costFields = cost.toObject();
            one.altCurrencies.push_back(
                {.currencySysName = stringOr(costFields, "currency"_L1, QString()),
                 .count = intOr(costFields, "count"_L1, 0)});
        }
        fixture.forgeRecipes.push_back(std::move(one));
    }
    for (const QJsonValue recipe : workshop.value("diceRecipes"_L1).toArray()) {
        if (!recipe.isObject())
            continue;
        const QJsonObject fields = recipe.toObject();
        FixtureDiceRecipe one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.defaultItemSysName = stringOr(fields, "defaultItem"_L1, one.defaultItemSysName);
        one.score = intOr(fields, "score"_L1, one.score);
        one.resultQuantity = intOr(fields, "resultQuantity"_L1, one.resultQuantity);
        one.inspiration = intOr(fields, "inspiration"_L1, one.inspiration);
        for (const QJsonValue what : fields.value("components"_L1).toArray())
            if (const QString named = what.toString(); !named.isEmpty())
                one.components.append(named);
        for (const QJsonValue result : fields.value("results"_L1).toArray()) {
            if (!result.isObject())
                continue;
            const QJsonObject resultFields = result.toObject();
            FixtureDiceRecipe::Result what;
            what.diceValue = intOr(resultFields, "diceValue"_L1, what.diceValue);
            what.itemSysName = stringOr(resultFields, "item"_L1, what.itemSysName);
            what.resultQuantity = intOr(resultFields, "resultQuantity"_L1, what.resultQuantity);
            what.bonusQuantity = intOr(resultFields, "bonusQuantity"_L1, what.bonusQuantity);
            one.results.push_back(std::move(what));
        }
        fixture.diceRecipes.push_back(std::move(one));
    }
    for (const QJsonValue tier : workshop.value("forgeTierOrder"_L1).toArray())
        if (const QString named = tier.toString(); !named.isEmpty())
            fixture.forgeTierOrder.append(named);
    for (const QJsonValue face : workshop.value("diceValues"_L1).toArray())
        fixture.diceValues.push_back(face.toInt());
    fixture.craftQualification = intOr(workshop, "qualification"_L1, fixture.craftQualification);
    fixture.diceRerolls = intOr(workshop, "rerolls"_L1, fixture.diceRerolls);
    fixture.maxLockedDices = intOr(workshop, "maxLockedDices"_L1, fixture.maxLockedDices);
    fixture.maxRecipeLevel = intOr(workshop, "maxRecipeLevel"_L1, fixture.maxRecipeLevel);
    // The board is as wide as the longest recipe unless the fixture says
    // otherwise: a board narrower than a recipe could never be filled, and the
    // mini-game would never start.
    int widest = 0;
    for (const FixtureDiceRecipe& recipe : fixture.diceRecipes)
        widest = std::max(widest, static_cast<int>(recipe.components.size()));
    fixture.diceSlots = intOr(workshop, "itemSlots"_L1, widest);
}

[[nodiscard]] std::vector<FixtureAction> panelActionsFrom(const QJsonArray& actions) {
    std::vector<FixtureAction> result;
    for (const QJsonValue value : actions) {
        const auto fields = value.toObject();
        const int slot = intOr(fields, "slot"_L1, -1);
        const auto type =
            memberFromName<ActionType>(kActionTypeNames, stringOr(fields, "type"_L1, QString()));
        if (type && slot >= 0 && slot < ServiceWorld::kActionSlots)
            result.push_back({.slot = slot,
                              .type = *type,
                              .sysName = stringOr(fields, "sysName"_L1, QString())});
    }
    return result;
}

void readMailBindingsAndSpells(const QJsonObject& root, WorldFixture& fixture) {
    for (const QJsonValue mail : root.value("mail"_L1).toArray()) {
        if (!mail.isObject())
            continue;
        const QJsonObject fields = mail.toObject();
        FixtureMail one;
        one.subject = stringOr(fields, "subject"_L1, one.subject);
        one.body = stringOr(fields, "body"_L1, one.body);
        one.participantName = stringOr(fields, "participantName"_L1, one.participantName);
        one.money = std::max<std::int64_t>(0, int64Or(fields, "money"_L1, 0));
        one.returnAllowed = boolOr(fields, "returnAllowed"_L1, one.returnAllowed);
        for (const QJsonValue attachment : fields.value("items"_L1).toArray()) {
            if (std::cmp_greater_equal(one.items.size(), ServiceWorld::kMaxMailItems))
                break;
            if (attachment.isObject())
                one.items.push_back(itemFrom(attachment.toObject()));
        }
        one.read = boolOr(fields, "read"_L1, one.read);
        one.hasItems = boolOr(fields, "hasItems"_L1, one.hasItems);
        one.remainingMs = std::max<std::int64_t>(0, int64Or(fields, "remainingMs"_L1, 0));
        fixture.mail.push_back(std::move(one));
    }
    for (const QJsonValue section : root.value("bindings"_L1).toArray()) {
        if (!section.isObject())
            continue;
        const QJsonObject fields = section.toObject();
        FixtureBindSection one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        for (const QJsonValue bind : fields.value("binds"_L1).toArray()) {
            if (!bind.isObject())
                continue;
            const QJsonObject bindFields = bind.toObject();
            FixtureBind entry;
            entry.sysName = stringOr(bindFields, "sysName"_L1, entry.sysName);
            entry.name = stringOr(bindFields, "name"_L1, entry.name);
            for (const QJsonValue key : bindFields.value("keys"_L1).toArray())
                if (const QString named = key.toString(); !named.isEmpty())
                    entry.keys.append(named);
            one.binds.push_back(std::move(entry));
        }
        fixture.bindings.push_back(std::move(one));
    }
    for (const QJsonValue emote : root.value("emotes"_L1).toArray()) {
        if (!emote.isObject())
            continue;
        const QJsonObject fields = emote.toObject();
        FixtureEmote one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.hasMood = boolOr(fields, "hasMood"_L1, one.hasMood);
        one.imageRef = stringOr(fields, "imageRef"_L1, one.imageRef);
        one.textTarget = stringOr(fields, "textTarget"_L1, one.textTarget);
        one.textNoTarget = stringOr(fields, "textNoTarget"_L1, one.textNoTarget);
        for (const QJsonValue alias : fields.value("aliases"_L1).toArray())
            if (const QString named = alias.toString(); !named.isEmpty())
                one.aliases.append(named);
        fixture.emotes.push_back(std::move(one));
    }
    fixture.actions = panelActionsFrom(root.value("actions"_L1).toArray());
    for (const QJsonValue spell : root.value("spells"_L1).toArray()) {
        if (!spell.isObject())
            continue;
        const QJsonObject fields = spell.toObject();
        FixtureSpell one;
        one.linkedTalents = namesFrom(fields.value("linkedTalents"_L1).toArray());
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.manaCost = std::max(0, intOr(fields, "manaCost"_L1, one.manaCost));
        one.classVariable = fields.value("classVariable"_L1).toString();
        one.classDelta = fields.value("classDelta"_L1).toInt();
        one.changeForm = fields.value("changeForm"_L1).toString();
        one.needsTarget = fields.value("needsTarget"_L1).toBool();
        one.prepareDurationMs =
            std::max(0, intOr(fields, "prepareDurationMs"_L1, one.prepareDurationMs));
        one.range = doubleOr(fields, "range"_L1, one.range);
        one.minRange = doubleOr(fields, "minRange"_L1, one.minRange);
        one.radius = doubleOr(fields, "radius"_L1, one.radius);
        one.cooldownMs = std::max<std::int64_t>(0, int64Or(fields, "cooldownMs"_L1, one.cooldownMs));
        // Never more remaining than the whole cooldown: a hand-written file
        // that says otherwise is describing a ring that draws past full.
        one.cooldownRemainingMs = std::clamp<std::int64_t>(
            int64Or(fields, "cooldownRemainingMs"_L1, 0), 0, one.cooldownMs);
        one.ignoreGlobalCooldown =
            boolOr(fields, "ignoreGlobalCooldown"_L1, one.ignoreGlobalCooldown);
        one.enabled = boolOr(fields, "enabled"_L1, one.enabled);
        one.autocast = boolOr(fields, "autocast"_L1, one.autocast);
        one.active = boolOr(fields, "active"_L1, one.active);
        one.imageSysName = stringOr(fields, "image"_L1, one.imageSysName);
        one.imageRef = stringOr(fields, "imageRef"_L1, one.imageRef);
        one.launchWhenReady = boolOr(fields, "launchWhenReady"_L1, one.launchWhenReady);
        one.targetType = stringOr(fields, "targetType"_L1, one.targetType);
        one.subElement = stringOr(fields, "subElement"_L1, one.subElement);
        one.level = intOr(fields, "level"_L1, one.level);
        one.rank = intOr(fields, "rank"_L1, one.rank);
        one.helpful = boolOr(fields, "helpful"_L1, one.helpful);
        one.manaCostPercent = doubleOr(fields, "manaCostPercent"_L1, one.manaCostPercent);
        one.actionGroups = namesFrom(fields.value("actionGroups"_L1).toArray());
        one.actionGroupDescriptions =
            namesFrom(fields.value("actionGroupDescriptions"_L1).toArray());
        one.durationBuff = stringOr(fields, "durationBuff"_L1, one.durationBuff);
        one.requiredItems = namesFrom(fields.value("requiredItems"_L1).toArray());
        one.casterConditions = namesFrom(fields.value("casterConditions"_L1).toArray());
        one.casterResources = namesFrom(fields.value("casterResources"_L1).toArray());
        one.targetConditions = namesFrom(fields.value("targetConditions"_L1).toArray());
        one.sectorAngle = doubleOr(fields, "sectorAngle"_L1, one.sectorAngle);
        if (const QJsonObject family = fields.value("family"_L1).toObject(); !family.isEmpty())
            one.familyProgress = FixtureFamilySpell{
                .experience = int64Or(family, "experience"_L1, 0),
                .level = std::max(1, intOr(family, "level"_L1, 1)),
                .levelExperience = int64Or(family, "levelExperience"_L1, 0),
                .nextLevelExperience = int64Or(family, "nextLevelExperience"_L1, 0)};
        one.spellbookPage = memberFromName<SpellbookPage>(
            kSpellbookPageNames, fields.value("spellbookPage"_L1).toString());
        for (const QJsonValue value : fields.value("requiredBuffs"_L1).toArray()) {
            const QJsonObject entry = value.toObject();
            const QString buff = stringOr(entry, "buff"_L1, QString());
            if (!buff.isEmpty())
                one.requiredBuffs.emplace_back(buff, std::max(1, intOr(entry, "stackCount"_L1, 1)));
        }
        const QJsonObject params = fields.value("descriptionParams"_L1).toObject();
        for (auto at = params.constBegin(); at != params.constEnd(); ++at)
            one.descriptionParams.emplace_back(at.key(), at.value().toString());
        fixture.spells.push_back(std::move(one));
    }
}

void readCurrenciesQuestsGuildAndBuilds(const QJsonObject& root, WorldFixture& fixture) {
    for (const QJsonValue currency : root.value("currencies"_L1).toArray()) {
        if (!currency.isObject())
            continue;
        const QJsonObject fields = currency.toObject();
        FixtureCurrency one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.value = std::max(0, intOr(fields, "value"_L1, one.value));
        one.maxValue = std::max(0, intOr(fields, "maxValue"_L1, one.maxValue));
        one.category = stringOr(fields, "category"_L1, one.category);
        fixture.currencies.push_back(std::move(one));
    }
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView, std::vector<FixtureSocialEntry>*>>{
             {"friends"_L1, &fixture.friends}, {"ignored"_L1, &fixture.ignored}})
        for (const QJsonValue entry : root.value(key).toArray()) {
            if (!entry.isObject())
                continue;
            const QJsonObject fields = entry.toObject();
            FixtureSocialEntry one;
            one.name = stringOr(fields, "name"_L1, one.name);
            one.altName = stringOr(fields, "altName"_L1, one.altName);
            one.description = stringOr(fields, "description"_L1, one.description);
            one.zoneName = stringOr(fields, "zoneName"_L1, one.zoneName);
            one.onlineStatus = stringOr(fields, "onlineStatus"_L1, one.onlineStatus);
            one.level = intOr(fields, "level"_L1, one.level);
            one.lastOnlineTimeMs = int64Or(fields, "lastOnlineTimeMs"_L1, one.lastOnlineTimeMs);
            one.bestFriend = boolOr(fields, "bestFriend"_L1, one.bestFriend);
            one.logged = boolOr(fields, "logged"_L1, one.logged);
            one.alt = boolOr(fields, "alt"_L1, one.alt);
            one.spouse = boolOr(fields, "spouse"_L1, one.spouse);
            into->push_back(std::move(one));
        }
    if (root.contains("hangar"_L1))
        fixture.hangar = hangarFrom(root.value("hangar"_L1).toObject());
    for (const QJsonValue quest : root.value("quests"_L1).toArray())
        if (quest.isObject())
            fixture.quests.push_back(questFrom(quest.toObject()));
    if (root.contains("guild"_L1)) {
        fixture.guildRoster = guildFrom(root.value("guild"_L1).toObject());
        // The estate is read separately: it is the half of the guild that is not
        // its roster, and it arrived long after guildFrom did.
        guildEstateFrom(root.value("guild"_L1).toObject(), fixture.guildRoster);
    }
    else if (fixture.inGuild) {
        // The flat shorthand: a guild with a name and nothing else in it.
        fixture.guildRoster.exists = true;
        fixture.guildRoster.name = fixture.guildName;
    }
    fixture.poweredWeapons = poweredWeaponsFrom(root.value("poweredWeapons"_L1).toObject());
    const QJsonObject builds = root.value("builds"_L1).toObject();
    // Older talent-only fixtures kept this count under "talents".
    fixture.buildsCount =
        intOr(builds, "count"_L1,
              intOr(root.value("talents"_L1).toObject(), "buildsCount"_L1, fixture.buildsCount));
    fixture.buildsUnlocked = intOr(builds, "unlocked"_L1, fixture.buildsUnlocked);
    fixture.activeBuild = intOr(builds, "active"_L1, fixture.activeBuild);
    fixture.viewedBuild = intOr(builds, "viewed"_L1, fixture.viewedBuild);
    fixture.viewedFreeRubyPoints = intOr(builds, "freeRuby"_L1, fixture.viewedFreeRubyPoints);
    fixture.viewedFreeStatPoints = intOr(builds, "freeStat"_L1, fixture.viewedFreeStatPoints);
    fixture.viewedFreeTalentPoints =
        intOr(builds, "freeTalent"_L1, fixture.viewedFreeTalentPoints);
    fixture.ritualPreset = stringOr(root, "ritualPreset"_L1, fixture.ritualPreset);
    for (const QJsonValue value : root.value("talentFields"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.fieldTalentNames.emplace_back(stringOr(fields, "name"_L1, QString()),
                                              stringOr(fields, "image"_L1, QString()));
    }
    const QJsonObject changer = root.value("classChanger"_L1).toObject();
    fixture.classChangerTo = stringOr(changer, "toClass"_L1, fixture.classChangerTo);
    fixture.freeClassChangeSpell =
        stringOr(changer, "freeSpell"_L1, fixture.freeClassChangeSpell);
    for (const QJsonValue value : changer.value("substitutions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureClassChange change{.item = stringOr(fields, "item"_L1, QString())};
        for (const auto option : fields.value("options"_L1).toArray()) {
            FixtureClassOffer offer;
            if (option.isString()) {
                // Compact syntax for a single item without gem substitutions.
                offer.push_back({FixtureClassCandidate{.item = option.toString()}});
            } else {
                for (const auto part : option.toArray()) {
                    auto& choices = offer.emplace_back();
                    for (const auto entry : part.toArray()) {
                        const auto data = entry.toObject();
                        FixtureClassCandidate choice{.item = data.value("item"_L1).toString(),
                                                     .removed =
                                                         data.value("isRemoved"_L1).toBool()};
                        const auto gems = data.value("enchants"_L1).toObject();
                        for (auto it = gems.constBegin(); it != gems.constEnd(); ++it)
                            choice.enchants.emplace(it.key(), namesFrom(it.value().toArray()));
                        choices.push_back(std::move(choice));
                    }
                }
            }
            if (!offer.empty())
                change.options.push_back(std::move(offer));
        }
        fixture.classChanges.push_back(std::move(change));
    }
    const QJsonObject meta = root.value("metaUpgrade"_L1).toObject();
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView, QStringList FixtureMetaUpgrade::*>>{
             {"sources"_L1, &FixtureMetaUpgrade::sources},
             {"enhancers"_L1, &FixtureMetaUpgrade::enhancers},
             {"agents"_L1, &FixtureMetaUpgrade::agents},
             {"singleAgents"_L1, &FixtureMetaUpgrade::singleAgents},
             {"duplicators"_L1, &FixtureMetaUpgrade::duplicators},
             {"convertors"_L1, &FixtureMetaUpgrade::convertors}})
        fixture.metaUpgrade.*into = namesFrom(meta.value(key).toArray());
    for (const QJsonValue value : meta.value("universalEnhancers"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureUniversalEnhancer one;
        one.item = stringOr(fields, "item"_L1, one.item);
        if (one.item.isEmpty())
            continue;
        one.targets = namesFrom(fields.value("targets"_L1).toArray());
        fixture.metaUpgrade.universalEnhancers.push_back(std::move(one));
    }
    fixture.metaUpgrade.costPerAgent =
        intOr(meta, "costPerAgent"_L1, fixture.metaUpgrade.costPerAgent);
    fixture.metaUpgrade.upgradeChance =
        doubleOr(meta, "upgradeChance"_L1, fixture.metaUpgrade.upgradeChance);
    fixture.metaUpgrade.chanceBehavior =
        stringOr(meta, "chanceBehavior"_L1, fixture.metaUpgrade.chanceBehavior);
    fixture.metaUpgrade.upgradeVector =
        stringOr(meta, "upgradeVector"_L1, fixture.metaUpgrade.upgradeVector);
}

void readAlchemyPetAndMechanics(const QJsonObject& root, WorldFixture& fixture) {
    const QJsonObject alchemy = root.value("alchemy"_L1).toObject();
    FixtureAlchemy& bench = fixture.alchemy;
    bench.skill = stringOr(alchemy, "skill"_L1, bench.skill);
    bench.recipes = namesFrom(alchemy.value("recipes"_L1).toArray());
    bench.correctionCount = intOr(alchemy, "correctionCount"_L1, bench.correctionCount);
    bench.drumsCount = intOr(alchemy, "drumsCount"_L1, bench.drumsCount);
    bench.drumSize = intOr(alchemy, "drumSize"_L1, bench.drumSize);
    bench.perfectBonus = intOr(alchemy, "perfectBonus"_L1, bench.perfectBonus);
    bench.perComponentBonus = intOr(alchemy, "perComponentBonus"_L1, bench.perComponentBonus);
    bench.unusedRollsBonus = doubleOr(alchemy, "unusedRollsBonus"_L1, bench.unusedRollsBonus);
    bench.defaultResultCount =
        intOr(alchemy, "defaultResultCount"_L1, bench.defaultResultCount);
    bench.active = boolOr(alchemy, "active"_L1, bench.active);
    bench.reactionInited = boolOr(alchemy, "reactionInited"_L1, bench.reactionInited);
    bench.finished = boolOr(alchemy, "finished"_L1, bench.finished);
    bench.availableLines = namesFrom(alchemy.value("availableLines"_L1).toArray());
    for (const QJsonValue value : alchemy.value("drums"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAlchemyDrum drum;
        drum.item = stringOr(fields, "item"_L1, drum.item);
        drum.components = namesFrom(fields.value("components"_L1).toArray());
        drum.maxCorrectionsPerColumn =
            intOr(fields, "maxCorrections"_L1, drum.maxCorrectionsPerColumn);
        drum.position = intOr(fields, "position"_L1, drum.position);
        drum.correction = intOr(fields, "correction"_L1, drum.correction);
        bench.drums.push_back(std::move(drum));
    }
    for (const QJsonValue value : alchemy.value("recipeDetails"_L1).toArray()) {
        const auto fields = value.toObject();
        auto recipe =
            FixtureAlchemyRecipe{.sysName = stringOr(fields, "sysName"_L1, QString()),
                                 .name = stringOr(fields, "name"_L1, QString()),
                                 .description = stringOr(fields, "description"_L1, QString()),
                                 .components = namesFrom(fields.value("components"_L1).toArray()),
                                 .result = stringOr(fields, "result"_L1, QString()),
                                 .score = intOr(fields, "score"_L1, 0)};
        if (bench.recipes.contains(recipe.sysName) && !recipe.sysName.isEmpty() &&
            !recipe.components.empty() && !recipe.result.isEmpty())
            bench.recipeDetails.push_back(std::move(recipe));
    }
    for (const QJsonValue value : alchemy.value("matches"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        bench.matches.push_back(
            FixtureAlchemyMatch{.line = intOr(fields, "line"_L1, 0),
                                .recipe = stringOr(fields, "recipe"_L1, QString()),
                                .perfect = boolOr(fields, "perfect"_L1, false)});
    }
    for (const QJsonValue value : alchemy.value("components"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        bench.components.push_back(
            FixtureComponent{.sysName = stringOr(fields, "sysName"_L1, QString()),
                             .name = stringOr(fields, "name"_L1, QString()),
                             .description = stringOr(fields, "description"_L1, QString()),
                             .imageSysName = stringOr(fields, "image"_L1, QString())});
    }
    for (const QJsonValue value : alchemy.value("afflatus"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        bench.afflatus.emplace_back(stringOr(fields, "recipe"_L1, QString()),
                                    stringOr(fields, "item"_L1, QString()));
    }
    const QJsonObject pet = root.value("pet"_L1).toObject();
    fixture.petSpells = namesFrom(pet.value("spells"_L1).toArray());
    fixture.petActiveSpell = intOr(pet, "activeSpell"_L1, fixture.petActiveSpell);
    fixture.petAggroMode = stringOr(pet, "aggroMode"_L1, fixture.petAggroMode);
    fixture.petMoveMode = stringOr(pet, "moveMode"_L1, fixture.petMoveMode);
    fixture.engineerPetCommands = namesFrom(pet.value("engineerCommands"_L1).toArray());
    fixture.druidCommandPoints = intOr(pet, "druidCommandPoints"_L1,
                                       fixture.druidCommandPoints);
    fixture.druidCommandPointsMax =
        intOr(pet, "druidCommandPointsMax"_L1, fixture.druidCommandPointsMax);
    fixture.druidCommandPointsMax = std::max(0, fixture.druidCommandPointsMax);
    fixture.druidCommandPoints = std::clamp(fixture.druidCommandPoints, 0, fixture.druidCommandPointsMax);
    const QJsonObject mechanics = root.value("classMechanics"_L1).toObject();
    fixture.necromancerBloodPool =
        intOr(mechanics, "bloodPool"_L1, fixture.necromancerBloodPool);
    fixture.necromancerBloodPoolMax =
        intOr(mechanics, "bloodPoolMax"_L1, fixture.necromancerBloodPoolMax);
    fixture.stalkerDamagePoolMs =
        intOr(mechanics, "stalkerDamagePoolMs"_L1, fixture.stalkerDamagePoolMs);
    for (const QJsonValue value : mechanics.value("arrows"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.stalkerArrows.push_back(
            FixtureStalkerArrow{.enchantSpell = stringOr(fields, "enchantSpell"_L1, QString()),
                                .shotSpell = stringOr(fields, "shotSpell"_L1, QString()),
                                .count = intOr(fields, "count"_L1, 0),
                                .maxCount = intOr(fields, "maxCount"_L1, 0)});
    }
    for (const QJsonValue value : mechanics.value("barriers"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.stalkerBarriers.push_back(
            FixtureStalkerBarrier{.damage = int64Or(fields, "damage"_L1, 0),
                                  .resolveTimeMs = int64Or(fields, "resolveTimeMs"_L1, 0),
                                  .internalId = intOr(fields, "internalId"_L1, 0)});
    }
    fixture.formSpells = namesFrom(mechanics.value("formSpells"_L1).toArray());
    for (const auto value : root.value("paladinBarriers"_L1).toArray()) {
        if (fixture.paladinBarriers.size() == 4)
            break;
        const auto fields = value.toObject();
        fixture.paladinBarriers.push_back(
            {.damage = std::max<qint64>(0, fields.value("damage"_L1).toInteger()),
             .resolveTimeMs = std::max<qint64>(0, fields.value("resolveTimeMs"_L1).toInteger()),
             .internalId = static_cast<int>(fixture.paladinBarriers.size()) + 1});
    }
    fixture.sparkCost = intOr(mechanics, "sparkCost"_L1, fixture.sparkCost);
    fixture.sparkReturnDelayMs =
        intOr(mechanics, "sparkReturnDelayMs"_L1, fixture.sparkReturnDelayMs);
    const QJsonObject fairy = root.value("fairyMechanics"_L1).toObject();
    fixture.fairyDescription = stringOr(fairy, "description"_L1, fixture.fairyDescription);
    for (const QJsonValue value : fairy.value("groups"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureFairyGroup group;
        group.spells = namesFrom(fields.value("spells"_L1).toArray());
        for (const QJsonValue entry : fields.value("entries"_L1).toArray()) {
            if (!entry.isObject())
                continue;
            const QJsonObject one = entry.toObject();
            group.entries.push_back(
                FixtureFairyEntry{.rank = intOr(one, "rank"_L1, 0),
                                  .immunityTimeMs = intOr(one, "immunityTimeMs"_L1, 0),
                                  .durationMod = doubleOr(one, "durationMod"_L1, 1.0)});
        }
        fixture.fairyGroups.push_back(std::move(group));
    }
}

void readSurroundings(const QJsonObject& root, WorldFixture& fixture) {
    fixture.meleeRange = doubleOr(root, "meleeRange"_L1, fixture.meleeRange);
    fixture.passenger = boolOr(root, "passenger"_L1, fixture.passenger);
    fixture.barriersDelayMs = intOr(root, "barriersDelayMs"_L1, fixture.barriersDelayMs);
    for (const QJsonValue value : root.value("conditions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.conditions.emplace_back(stringOr(fields, "alias"_L1, QString()),
                                        boolOr(fields, "valid"_L1, false));
    }
    const QJsonObject kick = root.value("instanceKick"_L1).toObject();
    fixture.instanceKickCause = stringOr(kick, "sysCause"_L1, fixture.instanceKickCause);
    fixture.instanceKickDurationMs =
        intOr(kick, "durationMs"_L1, fixture.instanceKickDurationMs);
    fixture.instanceKickRemainingMs =
        intOr(kick, "remainingMs"_L1, fixture.instanceKickRemainingMs);
    fixture.detectedObjects = namesFrom(root.value("detectedObjects"_L1).toArray());
    fixture.activeUsableDevice =
        intOr(root, "activeUsableDevice"_L1, fixture.activeUsableDevice);
    fixture.observedTransport = stringOr(root, "observedTransport"_L1,
                                         fixture.observedTransport);
    fixture.observedAstralUnit = stringOr(root, "observedAstralUnit"_L1,
                                          fixture.observedAstralUnit);
    fixture.navigatorTarget = stringOr(root, "navigatorTarget"_L1, fixture.navigatorTarget);
    fixture.navigatorTargetChests = namesFrom(root.value("navigatorTargetChests"_L1).toArray());
    if (root.contains("shipFollowed"_L1))
        fixture.shipFollowed = boolOr(root, "shipFollowed"_L1, false);
    for (const QJsonValue value : root.value("questShares"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.questShares.push_back(
            FixtureQuestShare{.sharer = stringOr(fields, "sharer"_L1, QString()),
                              .quest = stringOr(fields, "quest"_L1, QString())});
    }
    for (const QJsonValue value : root.value("secrets"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureSecret secret;
        secret.quest = stringOr(fields, "quest"_L1, secret.quest);
        secret.finished = boolOr(fields, "finished"_L1, secret.finished);
        secret.level = intOr(fields, "level"_L1, secret.level);
        secret.imageSysName = stringOr(fields, "image"_L1, secret.imageSysName);
        for (const QJsonValue part : fields.value("components"_L1).toArray()) {
            if (!part.isObject())
                continue;
            const QJsonObject one = part.toObject();
            secret.components.push_back(FixtureSecretComponent{
                .opened = boolOr(one, "opened"_L1, false),
                .closed = boolOr(one, "closed"_L1, false),
                .text = stringOr(one, "text"_L1, QString()),
                .level = intOr(one, "level"_L1, 1),
                .currentQuest = stringOr(one, "currentQuest"_L1, QString())});
        }
        fixture.secrets.push_back(std::move(secret));
    }
    for (const QJsonValue value : root.value("abilities"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAbility ability;
        ability.linkedTalents = namesFrom(fields.value("linkedTalents"_L1).toArray());
        ability.sysName = stringOr(fields, "sysName"_L1, ability.sysName);
        if (ability.sysName.isEmpty())
            continue;
        ability.name = stringOr(fields, "name"_L1, ability.name);
        ability.description = stringOr(fields, "description"_L1, ability.description);
        ability.level = intOr(fields, "level"_L1, ability.level);
        ability.rank = intOr(fields, "rank"_L1, ability.rank);
        ability.sysInfo = stringOr(fields, "sysInfo"_L1, ability.sysInfo);
        ability.imageSysName = stringOr(fields, "image"_L1, ability.imageSysName);
        ability.imageRef = stringOr(fields, "imageRef"_L1, ability.imageRef);
        ability.replacementSpells = namesFrom(fields.value("replacementSpells"_L1).toArray());
        fixture.abilities.push_back(std::move(ability));
    }
    for (const QJsonValue value : root.value("itemCategories"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureItemCategory category;
        category.sysName = stringOr(fields, "sysName"_L1, category.sysName);
        if (category.sysName.isEmpty())
            continue;
        category.name = stringOr(fields, "name"_L1, category.name);
        category.parent = stringOr(fields, "parent"_L1, category.parent);
        category.showAuction = boolOr(fields, "showAuction"_L1, category.showAuction);
        fixture.itemCategories.push_back(std::move(category));
    }
    fixture.groupLeader = stringOr(root, "groupLeader"_L1, fixture.groupLeader);
    fixture.atMailBox = boolOr(root, "atMailBox"_L1, fixture.atMailBox);
    const QJsonObject cfg = root.value("scriptCfgVars"_L1).toObject();
    for (auto at = cfg.constBegin(); at != cfg.constEnd(); ++at)
        fixture.scriptCfgVars.emplace_back(at.key(), at.value().toVariant().toString());
}

void readGoalsGroupAndMarkers(const QJsonObject& root, WorldFixture& fixture) {
    fixture.allodsGoals = goalsFrom(root.value("allodsGoals"_L1).toArray());
    for (const QJsonValue value : root.value("credits"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureCreditsOffice office;
        office.info = stringOr(fields, "info"_L1, office.info);
        for (const QJsonValue one : fields.value("groups"_L1).toArray()) {
            const QJsonObject groupFields = one.toObject();
            FixtureCreditsGroup group;
            group.header = stringOr(groupFields, "header"_L1, group.header);
            group.subHeader = stringOr(groupFields, "subHeader"_L1, group.subHeader);
            for (const QJsonValue member : groupFields.value("items"_L1).toArray()) {
                const QJsonObject memberFields = member.toObject();
                FixtureCreditsItem item;
                item.name = stringOr(memberFields, "name"_L1, item.name);
                if (item.name.isEmpty())
                    continue;
                item.type = stringOr(memberFields, "type"_L1, item.type);
                item.special = stringOr(memberFields, "special"_L1, item.special);
                group.items.push_back(std::move(item));
            }
            office.groups.push_back(std::move(group));
        }
        fixture.credits.push_back(std::move(office));
    }
    for (const QJsonValue value : root.value("paymentBonuses"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixturePaymentBonus bonus;
        bonus.minPayment = std::max(0, intOr(fields, "min"_L1, bonus.minPayment));
        bonus.bonus = std::max(0, intOr(fields, "bonus"_L1, bonus.bonus));
        bonus.backgroundSysName = stringOr(fields, "background"_L1, bonus.backgroundSysName);
        bonus.items = namesFrom(fields.value("items"_L1).toArray());
        fixture.paymentBonuses.push_back(std::move(bonus));
    }
    fixture.bestFriendTeleportSpell =
        stringOr(root, "bestFriendTeleportSpell"_L1, fixture.bestFriendTeleportSpell);
    fixture.revivalMaxActiveRolls =
        std::max(0, intOr(root, "revivalMaxActiveRolls"_L1, fixture.revivalMaxActiveRolls));
    fixture.raidLeader = stringOr(root, "raidLeader"_L1, fixture.raidLeader);
    fixture.groupAutomatic = boolOr(root, "groupAutomatic"_L1, fixture.groupAutomatic);
    fixture.raidAutomatic = boolOr(root, "raidAutomatic"_L1, fixture.raidAutomatic);
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView, FixturePartyInvite WorldFixture::*>>{
             {"groupInvite"_L1, &WorldFixture::groupInvite},
             {"raidInvite"_L1, &WorldFixture::raidInvite}}) {
        const QJsonObject invite = root.value(key).toObject();
        (fixture.*into).inviterName = stringOr(invite, "inviterName"_L1, QString());
        (fixture.*into).inviterShard = stringOr(invite, "inviterShard"_L1, QString());
    }
    for (const QJsonValue value : root.value("buffRanks"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureBuffRanks ranks;
        ranks.sysName = stringOr(fields, "sysName"_L1, ranks.sysName);
        if (ranks.sysName.isEmpty())
            continue;
        ranks.ranks = namesFrom(fields.value("ranks"_L1).toArray());
        fixture.buffRanks.push_back(std::move(ranks));
    }
    for (const QJsonValue value : root.value("zodiacSigns"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureZodiacSign sign;
        sign.sysName = stringOr(fields, "sysName"_L1, sign.sysName);
        if (sign.sysName.isEmpty())
            continue;
        sign.name = stringOr(fields, "name"_L1, sign.name);
        sign.description = stringOr(fields, "description"_L1, sign.description);
        sign.imageSysName = stringOr(fields, "image"_L1, sign.imageSysName);
        fixture.zodiacSigns.push_back(std::move(sign));
    }
    for (const QJsonValue value : root.value("setBonuses"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureSetBonus bonus;
        bonus.sysName = stringOr(fields, "sysName"_L1, bonus.sysName);
        if (bonus.sysName.isEmpty())
            continue;
        bonus.name = stringOr(fields, "name"_L1, bonus.name);
        bonus.description = stringOr(fields, "description"_L1, bonus.description);
        bonus.loreDescription = stringOr(fields, "loreDescription"_L1, bonus.loreDescription);
        bonus.sourceGlossary = stringOr(fields, "sourceGlossary"_L1, bonus.sourceGlossary);
        fixture.setBonuses.push_back(std::move(bonus));
    }
    for (const QJsonValue value : root.value("actionGroups"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureActionGroup group;
        group.sysName = stringOr(fields, "sysName"_L1, group.sysName);
        if (group.sysName.isEmpty())
            continue;
        group.characterClass = stringOr(fields, "characterClass"_L1, group.characterClass);
        group.spells = namesFrom(fields.value("spells"_L1).toArray());
        const QJsonObject bonus = fields.value("statBonus"_L1).toObject();
        for (auto at = bonus.constBegin(); at != bonus.constEnd(); ++at)
            group.statBonus.emplace_back(at.key(), at.value().toDouble(0.0));
        fixture.actionGroups.push_back(std::move(group));
    }
}

void readChannelsAndCooldowns(const QJsonObject& root, WorldFixture& fixture) {
    for (const QJsonValue value : root.value("contextActions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureContextAction action;
        action.sysName = stringOr(fields, "sysName"_L1, action.sysName);
        action.name = stringOr(fields, "name"_L1, action.name);
        action.description = stringOr(fields, "description"_L1, action.description);
        action.imageSysName = stringOr(fields, "image"_L1, action.imageSysName);
        action.imageRef = stringOr(fields, "imageRef"_L1, action.imageRef);
        action.sysType = stringOr(fields, "sysType"_L1, action.sysType);
        action.priority = intOr(fields, "priority"_L1, action.priority);
        action.enabled = boolOr(fields, "enabled"_L1, action.enabled);
        action.subject = stringOr(fields, "subject"_L1, action.subject);
        action.spell = stringOr(fields, "spell"_L1, action.spell);
        action.item = stringOr(fields, "item"_L1, action.item);
        action.cooldownMs = std::max(0, intOr(fields, "cooldownMs"_L1, action.cooldownMs));
        // The spell-book rule again: never more remaining than the whole
        // cooldown. Context actions were the one cooldown parse without it.
        action.cooldownRemainingMs = std::clamp(
            intOr(fields, "cooldownRemainingMs"_L1, action.cooldownRemainingMs), 0,
            action.cooldownMs);
        action.fromMount = boolOr(fields, "fromMount"_L1, action.fromMount);
        fixture.contextActions.push_back(std::move(action));
    }
    for (const QJsonValue value : root.value("channels"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.channels.push_back(
            FixtureChannel{.busyness = doubleOr(fields, "busyness"_L1, 0.0),
                           .groupMembers = namesFrom(fields.value("group"_L1).toArray()),
                           .raidMembers = namesFrom(fields.value("raid"_L1).toArray())});
    }
    fixture.currentChannel = intOr(root, "currentChannel"_L1, fixture.currentChannel);
    for (const QJsonValue value : root.value("psionicContacts"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        const auto type = fields.value("type"_L1).toString();
        if (type.isEmpty() || std::ranges::contains(fixture.psionicContacts, type, &FixturePsionicContact::type))
            continue;
        const auto duration = std::max(0, fields.value("durationMs"_L1).toInt());
        fixture.psionicContacts.push_back(FixturePsionicContact{
            .type = type,
            .subject = stringOr(fields, "subject"_L1, QString()),
            .durationMs = duration,
            .remainingMs = std::max(0, fields.value("remainingMs"_L1).toInt(duration))});
    }
    fixture.psionicOrders = namesFrom(root.value("psionicOrders"_L1).toArray());
    fixture.hasPsionicChannel =
        boolOr(root, "hasPsionicChannel"_L1, fixture.hasPsionicChannel);
    fixture.globalCooldownMs = std::max(0, intOr(root, "globalCooldownMs"_L1, fixture.globalCooldownMs));
    fixture.globalCooldownRemainingMs =
        std::max(0, intOr(root, "globalCooldownRemainingMs"_L1, fixture.globalCooldownRemainingMs));
    fixture.hearthStoneSpell = stringOr(root, "hearthStoneSpell"_L1, fixture.hearthStoneSpell);
    fixture.buildSwitchSpell = stringOr(root, "buildSwitchSpell"_L1, fixture.buildSwitchSpell);
    for (const QJsonValue value : root.value("actionPanels"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.actionPanels.push_back(
            {.build = intOr(fields, "build"_L1, -1),
             .data = stringOr(fields, "data"_L1, QString()),
             .actions = panelActionsFrom(fields.value("actions"_L1).toArray())});
    }
    fixture.pocketItemClasses = namesFrom(root.value("pocketItemClasses"_L1).toArray());
    for (const QJsonValue value : root.value("dressSlotLevels"_L1).toArray())
        fixture.dressSlotLevels.push_back(value.toInt());
    const QJsonObject loot = root.value("loot"_L1).toObject();
    if (!loot.isEmpty()) {
        fixture.loot.source = stringOr(loot, "source"_L1, {});
        fixture.loot.open = boolOr(loot, "open"_L1, true);
        fixture.loot.money = int64Or(loot, "money"_L1, 0);
        fixture.loot.slotCount = intOr(loot, "slotCount"_L1, 0);
        for (const QJsonValue value : loot.value("filled"_L1).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            fixture.loot.filled[intOr(fields, "slot"_L1, 0)] =
                itemFrom(fields.value("item"_L1).toObject());
        }
        // The rolls live under the same key, because everything about loot is
        // one thing to a fixture author. See WorldFixture::lootRolls.
        fixture.lootRolls.greedNeedTimeMs =
            int64Or(loot, "greedNeedTimeMs"_L1, fixture.lootRolls.greedNeedTimeMs);
        fixture.lootRolls.groups = namesFrom(loot.value("groups"_L1).toArray());
        fixture.lootRolls.group = stringOr(loot, "group"_L1, QString());
        for (const QJsonValue value : loot.value("rolls"_L1).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject fields = value.toObject();
            FixtureLootRoll roll;
            roll.item = itemFrom(fields.value("item"_L1).toObject());
            roll.count = std::max(1, intOr(fields, "count"_L1, roll.item.count));
            roll.greedNeed = boolOr(fields, "greedNeed"_L1, false);
            roll.remainingMs = std::max<std::int64_t>(0, int64Or(fields, "remainingMs"_L1, 0));
            // Keep the arrays parallel even for empty or malformed names.
            for (const QJsonValue looter : fields.value("looters"_L1).toArray())
                roll.looters << looter.toString();
            for (const QJsonValue choice : fields.value("choices"_L1).toArray())
                roll.choices << choice.toString();
            fixture.lootRolls.rolls.push_back(std::move(roll));
        }
    }
}

void classOptions(WorldFixture& fixture) {
    if (!std::ranges::contains(demoClasses(), fixture.avatar.className, &DemoClass::sysName))
        return;
    FixtureOptionCollection block;
    const auto flag = [&](const QString& id, const QString& name, int initial) {
        if (std::ranges::contains(fixture.options, id, &FixtureOption::sysCustomId))
            return;
        FixtureOption option;
        option.sysCustomId = id;
        option.name = name;
        option.data = OptionData::Boolean;
        option.view = OptionView::Checkbox;
        option.baseIndex = initial;
        option.defaultIndex = initial;
        option.valueCount = 2;
        block.children.push_back(fixture.options.size());
        fixture.options.push_back(std::move(option));
    };
    flag(QStringLiteral("option_swow_detailed_pet_commands"),
         QCoreApplication::translate("ClientHud", "Show all pet commands"), 0);
    flag(QStringLiteral("procs_visualization_show"),
         QCoreApplication::translate("ClientHud", "Show class procs"), 1);
    if (block.children.empty())
        return;
    const auto page = std::ranges::find(fixture.optionPages, QStringLiteral("OptionsPageInterface"),
                                        &FixtureOptionCollection::sysCustomType);
    // Keep an explicitly limited settings tree intact. Lua can still address
    // both defaults by custom id in a world without an interface page.
    if (page == fixture.optionPages.end())
        return;
    FixtureOptionCollection group;
    group.name = QCoreApplication::translate("ClientHud", "Class actions");
    group.children.push_back(fixture.optionBlocks.size());
    page->children.push_back(fixture.optionGroups.size());
    fixture.optionBlocks.push_back(std::move(block));
    fixture.optionGroups.push_back(std::move(group));
}

// Reuse the shipped pages before classOptions adds this avatar's settings.
// A fixture with its own pages (even an empty list) controls the whole tree.
[[nodiscard]] QJsonObject optionSettings(const QJsonObject& root) {
    auto options = root.value("options"_L1).toObject();
    if (!options.value("useDefaultPages"_L1).toBool() || options.contains("pages"_L1))
        return options;
    ensureEmuResources();
    QFile file(QString::fromUtf8(kDefaultFixture));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value("options"_L1).toObject();
}

void readServicesAndSettings(const QJsonObject& root, WorldFixture& fixture) {
    fixture.sheet = sheetFrom(root.value("sheet"_L1).toObject());
    fixture.npc = npcFrom(root.value("npc"_L1).toObject());
    fixture.account = accountFrom(root.value("account"_L1).toObject());
    if (root.contains("stable"_L1))
        fixture.stable = stableFrom(root.value("stable"_L1).toObject());
    const auto thresholds = root.value("reputationThresholds"_L1).toObject();
    for (const auto level : {"REPUTATION_LEVEL_HOSTILITY"_L1, "REPUTATION_LEVEL_ENEMY"_L1,
                             "REPUTATION_LEVEL_UNFRIENDLY"_L1, "REPUTATION_LEVEL_NEUTRAL"_L1,
                             "REPUTATION_LEVEL_KINDLY"_L1, "REPUTATION_LEVEL_FRIENDLY"_L1,
                             "REPUTATION_LEVEL_CONFIDENTIAL"_L1}) {
        const auto value = thresholds.value(level);
        if (value.isDouble() && value.toDouble() == value.toInt())
            fixture.reputationThresholds.emplace(QString(level), value.toInt());
    }
    for (const QJsonValue entry : root.value("reputations"_L1).toArray()) {
        if (!entry.isObject())
            continue;
        const QJsonObject object = entry.toObject();
        fixture.reputations.push_back(
            FixtureReputation{.factionId = stringOr(object, "factionId"_L1, QString()),
                              .rep = intOr(object, "rep"_L1, 0),
                              .level = intOr(object, "level"_L1, 0),
                              .nextLevel = intOr(object, "nextLevel"_L1, 0)});
    }
    fixture.fps = doubleOr(root, "fps"_L1, fixture.fps);
    fixture.epochMs = int64Or(root, "epochMs"_L1, fixture.epochMs);
    fixture.inspectAllowed = boolOr(root, "inspectAllowed"_L1, fixture.inspectAllowed);
    fixture.inExchange = boolOr(root, "inExchange"_L1, fixture.inExchange);
    fixture.exchangePartner = stringOr(root, "exchangePartner"_L1, {});
    fixture.exchangeIncoming = boolOr(root, "exchangeIncoming"_L1, false);
    fixture.exchangeAutoAccept = boolOr(root, "exchangeAutoAccept"_L1, true);
    fixture.exchangePartnerMoney =
        std::max<std::int64_t>(0, int64Or(root, "exchangePartnerMoney"_L1, 0));
    for (const QJsonValue value : root.value("exchangeItems"_L1).toArray()) {
        const auto fields = value.toObject();
        const int slot = intOr(fields, "slot"_L1, -1);
        const auto sysName = stringOr(fields, "sysName"_L1, {});
        if (slot >= 0 && slot < WorldFixture::kExchangeSlots && !sysName.isEmpty())
            fixture.exchangeItems.emplace(slot, sysName);
    }
    for (const QJsonValue value : root.value("exchangePartnerItems"_L1).toArray()) {
        const auto fields = value.toObject();
        const int slot = intOr(fields, "slot"_L1, -1);
        if (slot < 0 || slot >= WorldFixture::kExchangeSlots)
            continue;
        auto item = itemFrom(fields.value("item"_L1).toObject());
        if (!item.sysName.isEmpty() && item.count > 0)
            fixture.exchangePartnerItems.emplace(slot, std::move(item));
    }
    fixture.payToPlayShard = boolOr(root, "payToPlayShard"_L1, fixture.payToPlayShard);
    fixture.soundEnabled = boolOr(root, "soundEnabled"_L1, fixture.soundEnabled);
    fixture.shardName = stringOr(root, "shardName"_L1, fixture.shardName);
    fixture.readyCheckWindowMs =
        std::max<std::int64_t>(0, int64Or(root, "readyCheckWindowMs"_L1,
                                          fixture.readyCheckWindowMs));
    fixture.maxCharacterScenes =
        std::max(0, intOr(root, "maxCharacterScenes"_L1, fixture.maxCharacterScenes));
    for (const QJsonValue value : root.value("slashCommands"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.slashCommands.push_back(
            FixtureSlashCommand{.alias = stringOr(fields, "alias"_L1, QString()),
                                .sysId = stringOr(fields, "sysId"_L1, QString())});
    }
    fixture.cameraDirection = doubleOr(root, "cameraDirection"_L1, fixture.cameraDirection);
    fixture.unstuckSpell = stringOr(root, "unstuckSpell"_L1, fixture.unstuckSpell);
    const QJsonObject weakFaction = root.value("weakFaction"_L1).toObject();
    fixture.weakFaction = stringOr(weakFaction, "sysName"_L1, fixture.weakFaction);
    fixture.weakFactionExperienceFactor =
        doubleOr(weakFaction, "experienceFactor"_L1, fixture.weakFactionExperienceFactor);
    // Named rather than numbered: the numbers are ours (the engine's are not in
    // any document we have), so a fixture that spelled one out would be writing
    // down an implementation detail it cannot check.
    if (const auto named = zonePvPTypeFromName(stringOr(root, "zonePvPType"_L1, QString())))
        fixture.zonePvPType = *named;
    fixture.inGuild = boolOr(root, "inGuild"_L1, fixture.inGuild);
    fixture.guildName = stringOr(root, "guildName"_L1, fixture.guildName);
    fixture.currencyExchangeActive =
        boolOr(root, "currencyExchangeActive"_L1, fixture.currencyExchangeActive);
    fixture.accountUniqueId = stringOr(root, "accountUniqueId"_L1, fixture.accountUniqueId);
    fixture.warriorCombatAdvantage =
        intOr(root, "warriorCombatAdvantage"_L1, fixture.warriorCombatAdvantage);
    fixture.warriorDamagePool =
        int64Or(root, "warriorDamagePool"_L1, fixture.warriorDamagePool);
    fixture.warriorDamagePoolLimit =
        int64Or(root, "warriorDamagePoolLimit"_L1, fixture.warriorDamagePoolLimit);
    fixture.containers = containersFrom(root.value("containers"_L1).toArray());
    fixture.equipment = equipmentFrom(root.value("equipment"_L1).toArray());
    fixture.talents = talentsFrom(root.value("talents"_L1).toObject());
    // The map catalogue: one section, six lists. Read as a whole rather than
    // hung off the zone, because it describes the client's maps and not the
    // avatar's place among them -- the zone only says which of them is under
    // its feet.
    const QJsonObject catalogue = root.value("maps"_L1).toObject();
    fixture.mapBlocks = mapBlocksFrom(catalogue.value("blocks"_L1).toArray());
    fixture.zonesMaps = zonesMapsFrom(catalogue.value("zonesMaps"_L1).toArray());
    fixture.mapMarkers = mapMarkersFrom(catalogue.value("markers"_L1).toArray());
    fixture.mapModifiers = mapModifiersFrom(catalogue.value("modifiers"_L1).toArray());
    fixture.sosObjects = sosFrom(catalogue.value("sos"_L1).toArray());
    fixture.tracks = tracksFrom(catalogue.value("tracks"_L1).toArray());
    optionsFrom(optionSettings(root), fixture);
    classOptions(fixture);
    const QJsonObject battle = root.value("battle"_L1).toObject();
    fixture.checkpoints = checkpointsFrom(battle.value("checkpoints"_L1).toArray());
    fixture.dominationObjectives = dominationFrom(battle.value("objectives"_L1).toArray());
    fixture.dungeonGoals = dungeonGoalsFrom(battle.value("goals"_L1).toArray());
    for (const QJsonValue value : battle.value("scenarios"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureDungeonScenario one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        if (const auto state = memberFromName<GoalState>(
                kGoalStateNames, stringOr(fields, "state"_L1, QString())))
            one.state = *state;
        fixture.dungeonScenarios.push_back(std::move(one));
    }
    for (const QJsonValue value : battle.value("adventures"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAdventure one;
        one.categoryName = stringOr(fields, "category"_L1, one.categoryName);
        one.hasRooms = boolOr(fields, "hasRooms"_L1, one.hasRooms);
        if (fields.contains("level"_L1))
            one.level = intOr(fields, "level"_L1, 0);
        for (const QJsonValue reward : fields.value("rewards"_L1).toArray()) {
            if (!reward.isObject())
                continue;
            const QJsonObject prize = reward.toObject();
            one.rewards.push_back(
                FixtureAdventureReward{.name = stringOr(prize, "name"_L1, QString()),
                                       .count = intOr(prize, "count"_L1, 1)});
        }
        fixture.adventures.push_back(std::move(one));
    }
    fixture.avatarBattleMark = stringOr(battle, "avatarMark"_L1, fixture.avatarBattleMark);
    fixture.adventureTimeoutMs = intOr(battle, "adventureTimeoutMs"_L1,
                                       fixture.adventureTimeoutMs);
    fixture.adventureRemainingMs = intOr(battle, "adventureRemainingMs"_L1,
                                         fixture.adventureRemainingMs);
    fixture.adventureActive = boolOr(battle, "adventureActive"_L1, fixture.adventureActive);
    fixture.inProceduralDungeon =
        boolOr(battle, "inProceduralDungeon"_L1, fixture.inProceduralDungeon);
}

void readWarQueuesRulesAndOrder(const QJsonObject& root, WorldFixture& fixture) {
    const QJsonObject war = root.value("dominion"_L1).toObject();
    for (const QJsonValue value : war.value("guilds"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.warGuilds.push_back(
            FixtureWarGuild{.sysName = stringOr(fields, "sysName"_L1, QString()),
                            .name = stringOr(fields, "name"_L1, QString()),
                            .rating = intOr(fields, "rating"_L1, 0)});
    }
    for (const QJsonValue value : war.value("combats"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.warCombats.push_back(
            FixtureWarCombat{.timeMs = int64Or(fields, "timeMs"_L1, 0),
                             .winner = stringOr(fields, "winner"_L1, QString()),
                             .winLeadName = stringOr(fields, "winLeadName"_L1, QString()),
                             .winnerScore = intOr(fields, "winnerScore"_L1, 0),
                             .loser = stringOr(fields, "loser"_L1, QString()),
                             .lossLeadName = stringOr(fields, "lossLeadName"_L1, QString()),
                             .loserScore = intOr(fields, "loserScore"_L1, 0),
                             .ratingBattle = boolOr(fields, "ratingBattle"_L1, false)});
    }
    for (const QJsonValue value : war.value("stakes"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.warStakes.push_back(
            FixtureWarStake{.target = stringOr(fields, "target"_L1, QString()),
                            .owner = stringOr(fields, "owner"_L1, QString()),
                            .value = intOr(fields, "value"_L1, 0),
                            .timeMs = int64Or(fields, "timeMs"_L1, 0)});
    }
    fixture.warQueueEvent = stringOr(war, "queueEvent"_L1, fixture.warQueueEvent);
    fixture.warQueueTarget = stringOr(war, "queueTarget"_L1, fixture.warQueueTarget);
    fixture.warQueueRaid = boolOr(war, "queueRaid"_L1, fixture.warQueueRaid);
    fixture.warServiceIncreaseMax =
        intOr(war, "serviceIncreaseMax"_L1, fixture.warServiceIncreaseMax);
    fixture.warServiceExchangeCost =
        intOr(war, "serviceExchangeCost"_L1, fixture.warServiceExchangeCost);
    fixture.warRegionProgressIncome =
        intOr(war, "regionProgressIncome"_L1, fixture.warRegionProgressIncome);
    fixture.warMapProgressCap = intOr(war, "mapProgressCap"_L1, fixture.warMapProgressCap);
    fixture.warMaxInitialSectors =
        intOr(war, "maxInitialSectors"_L1, fixture.warMaxInitialSectors);
    fixture.warServiceIncomeIncrease =
        doubleOr(war, "serviceIncomeIncrease"_L1, fixture.warServiceIncomeIncrease);
    fixture.warServiceCostIncrease =
        doubleOr(war, "serviceCostIncrease"_L1, fixture.warServiceCostIncrease);
    fixture.warServiceExchangeFactor =
        doubleOr(war, "serviceExchangeFactor"_L1, fixture.warServiceExchangeFactor);
    fixture.warMinEffectiveness =
        doubleOr(war, "minEffectiveness"_L1, fixture.warMinEffectiveness);
    fixture.warServiceResource = stringOr(war, "serviceResource"_L1, fixture.warServiceResource);
    fixture.warPvpResource = stringOr(war, "pvpResource"_L1, fixture.warPvpResource);
    fixture.warPveResource = stringOr(war, "pveResource"_L1, fixture.warPveResource);
    fixture.warRaidEvent = stringOr(war, "raidEvent"_L1, fixture.warRaidEvent);
    fixture.warGroupEvent = stringOr(war, "groupEvent"_L1, fixture.warGroupEvent);
    const QJsonObject queues = root.value("queues"_L1).toObject();
    fixture.instancedEvents = instancedEventsFrom(queues.value("events"_L1).toArray());
    fixture.lfgDestinations = lfgDestinationsFrom(queues.value("destinations"_L1).toArray());
    fixture.battleProgress = battleProgressFrom(queues.value("battle"_L1).toObject());
    fixture.currentBattle = stringOr(queues, "currentBattle"_L1, fixture.currentBattle);
    fixture.currentDestination =
        stringOr(queues, "currentDestination"_L1, fixture.currentDestination);
    fixture.joinedQueues = namesFrom(queues.value("joined"_L1).toArray());
    fixture.lfgRoles = namesFrom(queues.value("roles"_L1).toArray());
    const auto roleAvailability = queues.value("roleAvailability"_L1).toObject();
    for (auto it = roleAvailability.constBegin(); it != roleAvailability.constEnd(); ++it) {
        const auto fields = it.value().toObject();
        auto& builds = fixture.lfgRoleBuilds[it.key()];
        for (const auto build : fields.value("builds"_L1).toArray())
            if (const int index = build.toInt(-1); index >= 0)
                builds.push_back(index);
        auto& required = fixture.lfgRoleRequiredSpells[it.key()];
        for (const auto combination : fields.value("requiredSpell"_L1).toArray())
            required.push_back(namesFrom(combination.toArray()));
    }
    fixture.ratingSeasons = ratingSeasonsFrom(queues.value("ratings"_L1).toArray());
    fixture.ratingUrl = stringOr(queues, "ratingUrl"_L1, fixture.ratingUrl);
    fixture.matchMakingFailCause =
        stringOr(queues, "failCause"_L1, fixture.matchMakingFailCause);
    fixture.canUseMatchMaking = boolOr(queues, "canUse"_L1, fixture.canUseMatchMaking);
    fixture.lfgAvailable = boolOr(queues, "lfgAvailable"_L1, fixture.lfgAvailable);
    const QJsonObject calendar = root.value("rules"_L1).toObject();
    fixture.ruleEvents = ruleEventsFrom(calendar.value("events"_L1).toArray());
    fixture.wishmasters = wishmastersFrom(calendar.value("wishmasters"_L1).toArray());
    fixture.billingBonuses = billingBonusesFrom(calendar.value("billingBonuses"_L1).toArray());
    const QJsonObject order = root.value("order"_L1).toObject();
    for (const QJsonValue value : order.value("orders"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.orders.push_back(
            FixtureOrder{.sysName = stringOr(fields, "sysName"_L1, QString()),
                         .name = stringOr(fields, "name"_L1, QString()),
                         .description = stringOr(fields, "description"_L1, QString()),
                         .available = boolOr(fields, "available"_L1, true),
                         .icon = stringOr(fields, "icon"_L1, QString()).toStdString()});
    }
    for (const QJsonValue value : order.value("bonuses"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        fixture.orderBonuses.push_back(
            FixtureOrderBonus{.sysName = stringOr(fields, "sysName"_L1, QString()),
                              .name = stringOr(fields, "name"_L1, QString()),
                              .description = stringOr(fields, "description"_L1, QString()),
                              .voteCount = intOr(fields, "voteCount"_L1, 0),
                              .disabled = boolOr(fields, "disabled"_L1, false),
                              .icon = stringOr(fields, "icon"_L1, QString()).toStdString()});
    }
    fixture.orderPrestige = orderSectionsFrom(order.value("prestige"_L1).toArray());
    fixture.orderRating = orderSectionsFrom(order.value("rating"_L1).toArray());
    if (order.contains("joined"_L1))
        fixture.joinedOrder = intOr(order, "joined"_L1, 0);
    fixture.orderVoteWeight = intOr(order, "voteWeight"_L1, fixture.orderVoteWeight);
    fixture.orderMaxVotes = intOr(order, "maxVotes"_L1, fixture.orderMaxVotes);
    fixture.orderBonusDurationDays =
        intOr(order, "bonusDurationDays"_L1, fixture.orderBonusDurationDays);
    fixture.orderScore = intOr(order, "score"_L1, fixture.orderScore);
    fixture.orderTopPosition = intOr(order, "topPosition"_L1, fixture.orderTopPosition);
    fixture.orderActiveBonus = stringOr(order, "activeBonus"_L1, fixture.orderActiveBonus);
    fixture.orderTrainingEvent = stringOr(order, "trainingEvent"_L1, fixture.orderTrainingEvent);
    fixture.orderRatingEvent = stringOr(order, "ratingEvent"_L1, fixture.orderRatingEvent);
    for (const QJsonValue part : order.value("seasonStart"_L1).toArray())
        fixture.orderSeasonStart.push_back(part.toInt());
}

void readRoomMentorAndMap(const QJsonObject& root, WorldFixture& fixture) {
    const QJsonObject dressing = root.value("changeRoom"_L1).toObject();
    fixture.changeRoomCosts = changeRoomCostsFrom(dressing.value("costs"_L1).toObject());
    fixture.appearancePetIndex = intOr(dressing, "petIndex"_L1, fixture.appearancePetIndex);
    for (const auto& [key, role] : std::initializer_list<std::pair<QLatin1StringView, SceneRole>>{
             {"primary"_L1, SceneRole::Primary},
             {"trio2"_L1, SceneRole::Trio2},
             {"trio3"_L1, SceneRole::Trio3},
             {"pet"_L1, SceneRole::Pet}}) {
        const QJsonValue value = dressing.value(key);
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureAppearance one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.sex = intOr(fields, "sex"_L1, one.sex);
        one.variations = indexMapFrom(fields.value("variations"_L1).toObject());
        fixture.appearance.emplace(role, std::move(one));
    }
    const QJsonObject mentorship = root.value("mentor"_L1).toObject();
    for (const QJsonValue value : mentorship.value("players"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureMentorPlayer one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.guild = stringOr(fields, "guild"_L1, one.guild);
        one.level = intOr(fields, "level"_L1, one.level);
        one.online = boolOr(fields, "online"_L1, one.online);
        one.unitName = stringOr(fields, "unit"_L1, one.unitName);
        one.mentorName = stringOr(fields, "mentor"_L1, one.mentorName);
        one.zonesMap = stringOr(fields, "zonesMap"_L1, one.zonesMap);
        one.raceClass = stringOr(fields, "raceClass"_L1, one.raceClass);
        one.sexName = stringOr(fields, "sex"_L1, one.sexName);
        one.startTimeMs = int64Or(fields, "startTimeMs"_L1, one.startTimeMs);
        one.lastOnlineMs = int64Or(fields, "lastOnlineMs"_L1, one.lastOnlineMs);
        one.moneyPercent = intOr(fields, "moneyPercent"_L1, one.moneyPercent);
        one.realMoney = intOr(fields, "realMoney"_L1, one.realMoney);
        for (const QJsonValue reward : fields.value("rewards"_L1).toArray()) {
            if (!reward.isObject())
                continue;
            const QJsonObject entry = reward.toObject();
            one.rewards.push_back(FixtureMentorPlayer::Reward{
                .itemName = stringOr(entry, "item"_L1, QString()),
                .percent = intOr(entry, "percent"_L1, 0),
                .realCount = intOr(entry, "realCount"_L1, 0)});
        }
        fixture.mentorPlayers.push_back(std::move(one));
    }
    fixture.mentorCooldowns = cooldownsFrom(mentorship.value("cooldowns"_L1).toObject());
    fixture.mentorPredictedCooldowns =
        cooldownsFrom(mentorship.value("predictedCooldowns"_L1).toObject());
    fixture.mentorMessage = stringOr(mentorship, "message"_L1, fixture.mentorMessage);
    fixture.mentorFlag = boolOr(mentorship, "mentorFlag"_L1, fixture.mentorFlag);
    fixture.apprenticeFlag = boolOr(mentorship, "apprenticeFlag"_L1, fixture.apprenticeFlag);
    fixture.canBeMentor = boolOr(mentorship, "canBeMentor"_L1, fixture.canBeMentor);
    fixture.canBeApprentice =
        boolOr(mentorship, "canBeApprentice"_L1, fixture.canBeApprentice);
    // The avatar's two seats are named rather than indexed: a fixture that
    // reordered its players would otherwise silently reseat the avatar.
    const auto seatOf = [&fixture](const QString& name) -> std::optional<std::size_t> {
        const std::vector<FixtureMentorPlayer>& players = fixture.mentorPlayers;
        const auto found = std::ranges::find(players, name, &FixtureMentorPlayer::name);
        if (found == players.end())
            return std::nullopt;
        return static_cast<std::size_t>(std::ranges::distance(players.begin(), found));
    };
    fixture.avatarAsMentor = seatOf(stringOr(mentorship, "avatarAsMentor"_L1, QString()));
    fixture.avatarAsApprentice =
        seatOf(stringOr(mentorship, "avatarAsApprentice"_L1, QString()));
    const QJsonObject map = root.value("map"_L1).toObject();
    fixture.mapIsTerrain = boolOr(map, "isTerrain"_L1, fixture.mapIsTerrain);
    fixture.mapIsAstralIsland = boolOr(map, "isAstralIsland"_L1, fixture.mapIsAstralIsland);
    fixture.mapIsStartInstance = boolOr(map, "isStartInstance"_L1, fixture.mapIsStartInstance);
    fixture.mapSize = doubleOr(map, "size"_L1, fixture.mapSize);
    fixture.mapDescription = stringOr(map, "description"_L1, fixture.mapDescription);
}

} // namespace

std::expected<WorldFixture, QString> WorldFixture::fromJson(const QByteArray& json) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (document.isNull())
        return std::unexpected(error.errorString());
    if (!document.isObject())
        return std::unexpected(QStringLiteral("a fixture must be a JSON object"));

    QJsonObject root = document.object();
    expandClassActionPreset(root);
    WorldFixture fixture;
    if (root.contains("localization"_L1)) {
        fixture.localization = root.value("localization"_L1).toString();
        if (fixture.localization != u"rus" && fixture.localization != u"eng" &&
            fixture.localization != u"ru")
            return std::unexpected(QStringLiteral("invalid localization (rus, eng or ru)"));
    }
    if (const auto timing = root.value("raidTiming"_L1); !timing.isUndefined()) {
        const auto fields = timing.toObject();
        const auto delay = [&](QLatin1StringView key) {
            return fields.contains(key) ? fields.value(key).toInteger(-1) : 0;
        };
        auto& raid = fixture.raidTiming;
        raid.applyDelayMs = delay("applyDelayMs"_L1);
        raid.notifyDelayMs = delay("notifyDelayMs"_L1);
        const auto drop = fields.value("dropNotification"_L1);
        constexpr std::int64_t dayMs = 24LL * 60 * 60 * 1000;
        if (!timing.isObject() || raid.applyDelayMs < 0 || raid.applyDelayMs > dayMs ||
            raid.notifyDelayMs < 0 || raid.notifyDelayMs > dayMs ||
            (!drop.isUndefined() && !drop.isBool()))
            return std::unexpected(QStringLiteral("invalid raidTiming"));
        raid.dropNotification = drop.toBool();
    }
    readAvatarAndCompany(root, fixture);
    if (root.contains("respawnPoint"_L1)) {
        const auto point = root.value("respawnPoint"_L1).toObject();
        const auto x = point.value("posX"_L1);
        const auto y = point.value("posY"_L1);
        const auto z = point.value("posZ"_L1);
        if (!x.isDouble() || !y.isDouble() || (!z.isUndefined() && !z.isDouble()))
            return std::unexpected(QStringLiteral("invalid respawnPoint coordinates"));
        fixture.respawnPoint =
            RespawnPoint{.x = x.toDouble(), .y = y.toDouble(), .z = z.toDouble()};
    }
    readBoards(root, fixture);
    readChargenSoulAndCraft(root, fixture);
    readMailBindingsAndSpells(root, fixture);
    readCurrenciesQuestsGuildAndBuilds(root, fixture);
    readAlchemyPetAndMechanics(root, fixture);
    if (!fixture.craftSamples.empty()) {
        // Both books share the RecipeId namespace. A second entry must not
        // change the output after a different row matched the ingredients.
        std::set<QString> recipes;
        for (const auto& recipe : fixture.diceRecipes)
            if (!recipes.insert(recipe.sysName).second)
                return std::unexpected(QStringLiteral("duplicate recipe %1").arg(recipe.sysName));
        for (const auto& recipe : fixture.alchemy.recipeDetails)
            if (!recipes.insert(recipe.sysName).second)
                return std::unexpected(QStringLiteral("duplicate recipe %1").arg(recipe.sysName));
        std::set<QString> samples;
        for (const auto& item : fixture.craftSamples)
            if (!samples.insert(item.sysName).second)
                return std::unexpected(
                    QStringLiteral("duplicate craft sample %1").arg(item.sysName));
    }
    readSurroundings(root, fixture);
    readGoalsGroupAndMarkers(root, fixture);
    readChannelsAndCooldowns(root, fixture);
    readServicesAndSettings(root, fixture);
    readWarQueuesRulesAndOrder(root, fixture);
    readRoomMentorAndMap(root, fixture);
    return fixture;
}

std::optional<UnitQuality> unitQualityFromName(QStringView name) {
    return memberFromName<UnitQuality>(kUnitQualityNames, name);
}

QString defaultSexName(int sex) {
    switch (sex) {
        case 1: return QStringLiteral("Мужчина");
        case 2: return QStringLiteral("Женщина");
        default: return QStringLiteral("Неизвестно");
    }
}

std::optional<ManaType> manaTypeFromName(QStringView name) {
    return memberFromName<ManaType>(kManaTypeNames, name);
}

std::optional<ZonePvPType> zonePvPTypeFromName(QStringView name) {
    return memberFromName<ZonePvPType>(kZonePvPTypeNames, name);
}

const WorldFixture& WorldFixture::builtin() {
    // Parsed once: the shipped fixture never changes within a process, and a
    // run that wants a different world loads its own file.
    static const WorldFixture fixture = [] {
        ensureEmuResources();
        QFile file(QString::fromUtf8(kDefaultFixture));
        if (!file.open(QIODevice::ReadOnly))
            return WorldFixture{};
        return fromJson(file.readAll()).value_or(WorldFixture{});
    }();
    return fixture;
}

} // namespace aoui::emu
