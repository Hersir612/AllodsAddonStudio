// The unit-domain parsers of WorldFixture::fromJson: units and their buffs,
// mounts and the stable, the character sheet and the talent grids.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <tuple>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>

#include "emu/world_fixture.h"
#include "emu/world_fixture_parse.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_progress.h"
#include "emu/world_queue.h"
#include "emu/world_sheet.h"

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {

namespace {

[[nodiscard]] FixtureBuff buffFrom(const QJsonObject& object) {
    FixtureBuff buff;
    buff.description = stringOr(object, "description"_L1, buff.description);
    buff.sysName = stringOr(object, "sysName"_L1, buff.sysName);
    buff.name = stringOr(object, "name"_L1, buff.name);
    buff.imageRef = stringOr(object, "imageRef"_L1, buff.imageRef);
    buff.positive = boolOr(object, "positive"_L1, buff.positive);
    buff.needVisualize = boolOr(object, "needVisualize"_L1, buff.needVisualize);
    buff.interfacePriority = stringOr(object, "interfacePriority"_L1, buff.interfacePriority);
    buff.stackCount = intOr(object, "stackCount"_L1, buff.stackCount);
    buff.stackLimit = std::max(1, intOr(object, "stackLimit"_L1, buff.stackLimit));
    buff.gradual = boolOr(object, "isGradual"_L1, buff.gradual);
    if (const auto show = object.value("isNeedVisualizeDuration"_L1); show.isBool())
        buff.visualizeDuration = show.toBool();
    buff.gainSpells = namesFrom(object.value("gainSpells"_L1).toArray());
    buff.durationMs = std::max<std::int64_t>(0, int64Or(object, "durationMs"_L1, buff.durationMs));
    // A buff that says how long it lasts but not how much is left is fresh --
    // and never fresher than the whole duration (the spell-book rule: a ring
    // must not draw past full). A permanent aura, durationMs 0, keeps no
    // countdown at all.
    buff.remainingMs = int64Or(object, "remainingMs"_L1, buff.durationMs);
    buff.remainingMs = buff.durationMs > 0
                           ? std::clamp<std::int64_t>(buff.remainingMs, 0, buff.durationMs)
                           : 0;
    for (const QJsonValue group : object.value("groups"_L1).toArray())
        if (const QString name = group.toString(); !name.isEmpty())
            buff.groups.append(name);
    buff.producer = stringOr(object, "producer"_L1, buff.producer);
    buff.producerSpell = stringOr(object, "producerSpell"_L1, buff.producerSpell);
    buff.producerAbility = stringOr(object, "producerAbility"_L1, buff.producerAbility);
    buff.producerBuff = stringOr(object, "producerBuff"_L1, buff.producerBuff);
    buff.producerMapModifier =
        stringOr(object, "producerMapModifier"_L1, buff.producerMapModifier);
    buff.removable = boolOr(object, "removable"_L1, buff.removable);
    return buff;
}

[[nodiscard]] FixtureMountStats statsFrom(const QJsonObject& object) {
    FixtureMountStats stats;
    stats.speed = doubleOr(object, "speed"_L1, stats.speed);
    stats.health = intOr(object, "health"_L1, stats.health);
    stats.regen = doubleOr(object, "regen"_L1, stats.regen);
    stats.castTimeMs = int64Or(object, "castTimeMs"_L1, stats.castTimeMs);
    return stats;
}

[[nodiscard]] FixtureMountSkin skinFrom(const QJsonObject& object) {
    FixtureMountSkin skin;
    skin.sysName = stringOr(object, "sysName"_L1, skin.sysName);
    skin.imageRef = stringOr(object, "imageRef"_L1, skin.imageRef);
    skin.name = stringOr(object, "name"_L1, skin.name);
    skin.description = stringOr(object, "description"_L1, skin.description);
    skin.sourceDescription = stringOr(object, "sourceDescription"_L1, skin.sourceDescription);
    skin.enabled = boolOr(object, "enabled"_L1, skin.enabled);
    skin.switchCost = boolOr(object, "switchCost"_L1, skin.switchCost);
    return skin;
}

[[nodiscard]] FixtureMountTalentSlot talentSlotFrom(const QJsonObject& object) {
    FixtureMountTalentSlot slot;
    slot.name = stringOr(object, "name"_L1, slot.name);
    slot.description = stringOr(object, "description"_L1, slot.description);
    slot.hasCustomRank = boolOr(object, "hasCustomRank"_L1, slot.hasCustomRank);
    for (const QJsonValue talent : object.value("talents"_L1).toArray())
        if (talent.isString())
            slot.talents << talent.toString();
    return slot;
}

[[nodiscard]] FixtureMount mountFrom(const QJsonObject& object) {
    FixtureMount mount;
    mount.sysName = stringOr(object, "sysName"_L1, mount.sysName);
    mount.imageRef = stringOr(object, "imageRef"_L1, mount.imageRef);
    mount.name = stringOr(object, "name"_L1, mount.name);
    mount.description = stringOr(object, "description"_L1, mount.description);
    mount.grade = std::max(0, intOr(object, "grade"_L1, mount.grade));
    mount.level = std::max(0, intOr(object, "level"_L1, mount.level));
    mount.experience = int64Or(object, "experience"_L1, mount.experience);
    mount.levelExperience = int64Or(object, "levelExperience"_L1, mount.levelExperience);
    mount.nextLevelExperience =
        int64Or(object, "nextLevelExperience"_L1, mount.nextLevelExperience);
    mount.experienceToday = int64Or(object, "experienceToday"_L1, mount.experienceToday);
    mount.satiationMs = std::max<std::int64_t>(0, int64Or(object, "satiationMs"_L1, 0));
    mount.canGainExperience = boolOr(object, "canGainExperience"_L1, mount.canGainExperience);
    mount.canBeFeeded = boolOr(object, "canBeFeeded"_L1, mount.canBeFeeded);
    mount.canBeMorphed = boolOr(object, "canBeMorphed"_L1, mount.canBeMorphed);
    mount.isProbe = boolOr(object, "isProbe"_L1, mount.isProbe);
    mount.isExoMount = boolOr(object, "isExoMount"_L1, mount.isExoMount);
    // Absent unless the fixture says the mount has a lifetime: the docs make
    // both fields "or nil", and nil is what "no expiry" looks like.
    if (object.contains("timeActivatedLeftMs"_L1))
        mount.timeActivatedLeftMs = int64Or(object, "timeActivatedLeftMs"_L1, 0);
    if (object.contains("timeTotalLeftMs"_L1))
        mount.timeTotalLeftMs = int64Or(object, "timeTotalLeftMs"_L1, 0);
    mount.currentLevelStats = statsFrom(object.value("currentLevelStats"_L1).toObject());
    mount.nextLevelStats = statsFrom(object.value("nextLevelStats"_L1).toObject());
    for (const QJsonValue skin : object.value("skins"_L1).toArray())
        if (skin.isObject())
            mount.skins.push_back(skinFrom(skin.toObject()));
    // Which skin is worn, by index into the list just read. Out of range is
    // dropped rather than clamped: it names a skin the mount does not have.
    if (object.contains("activeSkin"_L1)) {
        const int at = intOr(object, "activeSkin"_L1, -1);
        if (at >= 0 && std::cmp_less(at, mount.skins.size()))
            mount.activeSkin = static_cast<std::size_t>(at);
    }
    mount.borrowedFrom = stringOr(object, "borrowedFrom"_L1, mount.borrowedFrom);
    if (object.contains("health"_L1))
        mount.health = std::max(0, intOr(object, "health"_L1, 0));
    for (const QJsonValue slot : object.value("talentSlots"_L1).toArray())
        if (slot.isObject())
            mount.talentSlots.push_back(talentSlotFrom(slot.toObject()));
    for (const QJsonValue chosen : object.value("selectedTalents"_L1).toArray())
        mount.selectedTalents << (chosen.isString() ? chosen.toString() : QString());
    return mount;
}

[[nodiscard]] FixtureMountTalent mountTalentFrom(const QJsonObject& object) {
    FixtureMountTalent talent;
    talent.sysName = stringOr(object, "sysName"_L1, talent.sysName);
    talent.name = stringOr(object, "name"_L1, talent.name);
    talent.description = stringOr(object, "description"_L1, talent.description);
    talent.price = std::max(0, intOr(object, "price"_L1, talent.price));
    talent.unlock = stringOr(object, "unlock"_L1, talent.unlock);
    for (const auto& [key, into] :
         std::initializer_list<std::pair<QLatin1StringView, QStringList*>>{
             {"unlockItems"_L1, &talent.unlockItems},
             {"talentGroups"_L1, &talent.talentGroups},
             {"conflictGroups"_L1, &talent.conflictGroups}})
        for (const QJsonValue value : object.value(key).toArray())
            if (value.isString())
                *into << value.toString();
    return talent;
}

} // namespace

// The stable. A fixture that says nothing about one has none, which is what
// mount.IsStableExist answers -- so the mere presence of the key is what turns
// the subsystem on.
[[nodiscard]] FixtureStable stableFrom(const QJsonObject& object) {
    FixtureStable stable;
    stable.exists = true;
    stable.singleFeedSatiationTime =
        int64Or(object, "singleFeedSatiationTime"_L1, stable.singleFeedSatiationTime);
    stable.maxSatiationTime = int64Or(object, "maxSatiationTime"_L1, stable.maxSatiationTime);
    stable.maxLevel = intOr(object, "maxLevel"_L1, stable.maxLevel);
    stable.maxGrade = intOr(object, "maxGrade"_L1, stable.maxGrade);
    stable.foodCount = std::max(0, intOr(object, "foodCount"_L1, stable.foodCount));
    stable.maxExperienceToday =
        int64Or(object, "maxExperienceToday"_L1, stable.maxExperienceToday);
    for (const QJsonValue talent : object.value("talents"_L1).toArray())
        if (talent.isObject())
            stable.talents.push_back(mountTalentFrom(talent.toObject()));
    stable.talentCurrency = stringOr(object, "talentCurrency"_L1, stable.talentCurrency);
    stable.metamorphSwitchCost =
        std::max(0, intOr(object, "metamorphSwitchCost"_L1, stable.metamorphSwitchCost));
    stable.metamorphSwitchCurrency =
        stringOr(object, "metamorphSwitchCurrency"_L1, stable.metamorphSwitchCurrency);
    for (const QJsonValue mount : object.value("mounts"_L1).toArray())
        if (mount.isObject())
            stable.mounts.push_back(mountFrom(mount.toObject()));
    // A stable with no slot count declared is exactly as big as what is in it.
    stable.slotsCount = std::max(static_cast<int>(stable.mounts.size()),
                                 intOr(object, "slotsCount"_L1, 0));
    const auto pick = [&object, &stable](QLatin1StringView key) -> std::optional<std::size_t> {
        if (!object.contains(key))
            return std::nullopt;
        const int at = intOr(object, key, -1);
        if (at < 0 || std::cmp_greater_equal(at, stable.mounts.size()))
            return std::nullopt;
        return static_cast<std::size_t>(at);
    };
    stable.active = pick("active"_L1);
    stable.exoMount = pick("exoMount"_L1);
    stable.metamorph = pick("metamorph"_L1);
    return stable;
}

namespace {

void readEquipmentRestrictions(FixtureUnit& unit, const QJsonObject& object) {
    unit.itemClasses = namesFrom(object.value("itemClasses"_L1).toArray());
    unit.itemClasses.removeDuplicates();
    for (const QJsonValue value : object.value("slotUnlocks"_L1).toArray()) {
        const QJsonObject fields = value.toObject();
        FixtureSlotUnlock one;
        one.slot = stringOr(fields, "slot"_L1, one.slot);
        if (!memberFromName<DressSlot>(kDressSlotNames, one.slot).has_value())
            continue;
        one.fullyUnlocked = boolOr(fields, "fullyUnlocked"_L1, one.fullyUnlocked);
        for (const QJsonValue quality : fields.value("qualities"_L1).toArray())
            if (const QString named = quality.toString();
                memberFromName<ItemQuality>(kItemQualityNames, named).has_value())
                one.qualities.append(named);
        unit.slotUnlocks.push_back(std::move(one));
    }
}

void readRatings(FixtureUnit& unit, const QJsonObject& ratings) {
    for (auto it = ratings.constBegin(); it != ratings.constEnd(); ++it) {
        const auto arena = memberFromName<RatingArena>(kRatingArenaNames, it.key());
        const auto fields = it.value().toObject();
        const auto current = fields.value("currentSeason"_L1);
        if (!arena || !current.isObject())
            continue;
        auto& rating = unit.ratings[*arena];
        rating.current = ratingSeasonFrom(current.toObject());
        if (const auto last = fields.value("lastSeason"_L1); last.isObject())
            rating.last = ratingSeasonFrom(last.toObject());
    }
}

} // namespace

[[nodiscard]] FixtureUnit unitFrom(const QJsonObject& object) {
    FixtureUnit unit;
    unit.name = stringOr(object, "name"_L1, unit.name);
    readRatings(unit, object.value("ratings"_L1).toObject());
    unit.primaryTarget = stringOr(object, "primaryTarget"_L1, unit.primaryTarget);
    unit.level = intOr(object, "level"_L1, unit.level);
    unit.player = boolOr(object, "player"_L1, unit.player);
    unit.dead = boolOr(object, "dead"_L1, unit.dead);
    unit.inCombat = boolOr(object, "inCombat"_L1, unit.inCombat);
    unit.className = stringOr(object, "className"_L1, unit.className);
    unit.classLabel = stringOr(object, "classLabel"_L1, unit.classLabel);
    unit.greatClassLabel = stringOr(object, "greatClassLabel"_L1, unit.greatClassLabel);
    unit.raceClassLabel = stringOr(object, "raceClassLabel"_L1, unit.raceClassLabel);
    unit.raceSysName = stringOr(object, "raceSysName"_L1, unit.raceSysName);
    unit.creatureRace = stringOr(object, "creatureRace"_L1, unit.creatureRace);
    unit.sex = intOr(object, "sex"_L1, unit.sex);
    unit.sexName = stringOr(object, "sexName"_L1, unit.sexName);
    unit.raceSexName = stringOr(object, "raceSexName"_L1, unit.raceSexName);
    unit.health = intOr(object, "health"_L1, unit.health);
    unit.maxHealth = intOr(object, "maxHealth"_L1, unit.maxHealth);
    unit.mana = intOr(object, "mana"_L1, unit.mana);
    unit.maxMana = intOr(object, "maxMana"_L1, unit.maxMana);
    unit.mountHealthLimit = std::max(0, intOr(object, "mountHealthLimit"_L1, 0));
    // What is left of it defaults to all of it: a fixture that says somebody is
    // mounted, without saying the animal is hurt, is describing a healthy one.
    unit.mountHealth =
        std::clamp(intOr(object, "mountHealth"_L1, unit.mountHealthLimit), 0, unit.mountHealthLimit);
    if (const auto mana = manaTypeFromName(stringOr(object, "manaType"_L1, QString())))
        unit.manaType = *mana;
    unit.normalizeMana();
    unit.posX = doubleOr(object, "posX"_L1, unit.posX);
    unit.posY = doubleOr(object, "posY"_L1, unit.posY);
    unit.posZ = doubleOr(object, "posZ"_L1, unit.posZ);
    unit.dir = doubleOr(object, "dir"_L1, unit.dir);
    unit.classId = stringOr(object, "classId"_L1, unit.classId);
    unit.rage = intOr(object, "rage"_L1, unit.rage);
    unit.pvpFlag = boolOr(object, "pvpFlag"_L1, unit.pvpFlag);
    unit.pet = boolOr(object, "pet"_L1, unit.pet);
    if (const auto quality = unitQualityFromName(stringOr(object, "quality"_L1, QString())))
        unit.quality = *quality;
    unit.woundsComplexity = intOr(object, "woundsComplexity"_L1, unit.woundsComplexity);
    unit.will = std::clamp(intOr(object, "will"_L1, unit.will), 0, 100);
    unit.veteranRank = stringOr(object, "veteranRank"_L1, unit.veteranRank);
    unit.veteranRankDescription =
        stringOr(object, "veteranRankDescription"_L1, unit.veteranRankDescription);
    unit.title = stringOr(object, "title"_L1, unit.title);
    for (const QJsonValue title : object.value("titles"_L1).toArray())
        if (const QString name = title.toString(); !name.isEmpty())
            unit.titles.append(name);
    unit.banner = stringOr(object, "banner"_L1, unit.banner);
    unit.banners = namesFrom(object.value("banners"_L1).toArray());
    unit.portrait = stringOr(object, "portrait"_L1, unit.portrait);
    unit.portraits = namesFrom(object.value("portraits"_L1).toArray());
    unit.playerShard = stringOr(object, "playerShard"_L1, unit.playerShard);
    unit.tagged = boolOr(object, "tagged"_L1, unit.tagged);
    unit.taggedByAvatar = boolOr(object, "taggedByAvatar"_L1, unit.taggedByAvatar);
    unit.aggressive = boolOr(object, "aggressive"_L1, unit.aggressive);
    unit.great = boolOr(object, "great"_L1, unit.great);
    unit.reputationLevel = stringOr(object, "reputationLevel"_L1, unit.reputationLevel);
    unit.gearScore = intOr(object, "gearScore"_L1, unit.gearScore);
    unit.soulLevel = intOr(object, "soulLevel"_L1, unit.soulLevel);
    unit.factionSysName = stringOr(object, "factionSysName"_L1, unit.factionSysName);
    unit.afk = boolOr(object, "afk"_L1, unit.afk);
    unit.farFromParty = boolOr(object, "farFromParty"_L1, false);
    unit.factionName = stringOr(object, "factionName"_L1, unit.factionName);
    unit.guildName = stringOr(object, "guildName"_L1, unit.guildName);
    unit.guildRank = intOr(object, "guildRank"_L1, unit.guildRank);
    unit.guildLevel = intOr(object, "guildLevel"_L1, unit.guildLevel);
    unit.guildId = intOr(object, "guildId"_L1, unit.guildId);
    unit.trainerClass = stringOr(object, "trainerClass"_L1, unit.trainerClass);
    unit.trainerClassName = stringOr(object, "trainerClassName"_L1, unit.trainerClassName);
    unit.trainerManaType = stringOr(object, "trainerManaType"_L1, unit.trainerManaType);
    unit.trioName2 = stringOr(object, "trioName2"_L1, unit.trioName2);
    unit.trioName3 = stringOr(object, "trioName3"_L1, unit.trioName3);
    unit.fairyPowerBonus = intOr(object, "fairyPowerBonus"_L1, unit.fairyPowerBonus);
    unit.fairyZodiacSign = stringOr(object, "fairyZodiacSign"_L1, unit.fairyZodiacSign);
    if (const auto patron = object.value("patron"_L1).toObject(); !patron.isEmpty()) {
        const auto timer = [&patron](QLatin1StringView field) -> std::optional<std::int64_t> {
            if (!patron.value(field).isDouble())
                return std::nullopt;
            return std::max<std::int64_t>(0, int64Or(patron, field, 0));
        };
        unit.patron = FixturePatron{
            .name = stringOr(patron, "name"_L1, {}),
            .description = stringOr(patron, "description"_L1, {}),
            .rank = intOr(patron, "rank"_L1, 0),
            .level = intOr(patron, "level"_L1, 0),
            .experience = int64Or(patron, "experience"_L1, 0),
            .levelExperience = int64Or(patron, "levelExperience"_L1, 0),
            .nextLevelExperience = int64Or(patron, "nextLevelExperience"_L1, 0),
            .hungry = boolOr(patron, "isHungry"_L1, false),
            .alwaysActive = boolOr(patron, "isAlwaysActive"_L1, false),
            .remainingMs = timer("remainingMs"_L1),
            .currentRankRemainingMs = timer("currentRankRemainingMs"_L1),
            .dpsBonus = intOr(patron, "dpsBonus"_L1, 0),
            .healBonus = intOr(patron, "healBonus"_L1, 0),
        };
        unit.fairyPowerBonus = intOr(patron, "powerBonus"_L1, unit.fairyPowerBonus);
    }
    unit.moodEmote = stringOr(object, "moodEmote"_L1, unit.moodEmote);
    unit.characterForm = stringOr(object, "characterForm"_L1, unit.characterForm);
    if (const QString view = stringOr(object, "overtipCustomView"_L1, QString());
        memberFromName<int>(kOvertipCustomViewNames, view).has_value())
        unit.overtipCustomView = view;
    unit.overtipTexture = stringOr(object, "overtipTexture"_L1, unit.overtipTexture);
    unit.healAbsorbValue = doubleOr(object, "healAbsorbValue"_L1, unit.healAbsorbValue);
    unit.healAbsorbLimit = doubleOr(object, "healAbsorbLimit"_L1, unit.healAbsorbLimit);
    unit.healAbsorbFactor = doubleOr(object, "healAbsorbFactor"_L1, unit.healAbsorbFactor);
    unit.transport = stringOr(object, "transport"_L1, unit.transport);
    unit.zonesMap = stringOr(object, "zonesMap"_L1, unit.zonesMap);
    unit.usable = boolOr(object, "usable"_L1, unit.usable);
    unit.bossPlate = boolOr(object, "bossPlate"_L1, unit.bossPlate);
    unit.fatalityDeath = boolOr(object, "fatalityDeath"_L1, unit.fatalityDeath);
    unit.ritualEnabled = boolOr(object, "ritualEnabled"_L1, unit.ritualEnabled);
    unit.canHaveEnemy = boolOr(object, "canHaveEnemy"_L1, unit.canHaveEnemy);
    readEquipmentRestrictions(unit, object);
    unit.raidRights = namesFrom(object.value("raidRights"_L1).toArray());
    unit.detectors = namesFrom(object.value("detectors"_L1).toArray());
    const QJsonObject diminishing = object.value("diminishing"_L1).toObject();
    for (auto at = diminishing.constBegin(); at != diminishing.constEnd(); ++at)
        unit.diminishing.emplace_back(at.key(), std::clamp(at.value().toInt(), 0, 3));
    unit.worldSecrets = namesFrom(object.value("worldSecrets"_L1).toArray());
    unit.finishesSecrets = boolOr(object, "finishesSecrets"_L1, !unit.worldSecrets.isEmpty());
    unit.astralUnit = boolOr(object, "astralUnit"_L1, unit.astralUnit);
    for (const QJsonValue buff : object.value("buffs"_L1).toArray())
        if (buff.isObject())
            unit.buffs.push_back(buffFrom(buff.toObject()));
    // One level deep, and deliberately: a pet with a pet is not a thing the
    // client has, and the recursion would have no floor in a hand-written file.
    for (const QJsonValue follower : object.value("followers"_L1).toArray()) {
        if (!follower.isObject())
            continue;
        FixtureUnit pet = unitFrom(follower.toObject());
        pet.followers.clear();
        pet.pet = boolOr(follower.toObject(), "pet"_L1, true); // a follower is one by default
        // And a pet is not a player character: it has no class and no sex, and
        // the client answers nil for both. Sayable, but false by default.
        pet.player = boolOr(follower.toObject(), "player"_L1, false);
        unit.followers.push_back(std::move(pet));
    }
    return unit;
}

namespace {

// One entry of a stat table. THE shape of the character sheet: six other cards
// say "возвращаемые значения как в avatar.GetInnateStats()", so it is read
// once. `effective` is not read at all -- it is base plus every source, and a
// fixture that wrote it could describe a sheet that does not add up.
[[nodiscard]] FixtureStat statFrom(const QJsonObject& object) {
    FixtureStat stat;
    stat.sysName = stringOr(object, "sysName"_L1, stat.sysName);
    stat.name = stringOr(object, "name"_L1, stat.name);
    stat.tooltipName = stringOr(object, "tooltipName"_L1, stat.tooltipName);
    stat.description = stringOr(object, "description"_L1, stat.description);
    stat.type = stringOr(object, "type"_L1, stat.type);
    stat.base = doubleOr(object, "base"_L1, stat.base);
    stat.talents = doubleOr(object, "talents"_L1, stat.talents);
    stat.equipment = doubleOr(object, "equipment"_L1, stat.equipment);
    stat.enchants = doubleOr(object, "enchants"_L1, stat.enchants);
    stat.buffs = doubleOr(object, "buffs"_L1, stat.buffs);
    stat.fairyBonus = doubleOr(object, "fairyBonus"_L1, stat.fairyBonus);
    stat.cursed = boolOr(object, "cursed"_L1, stat.cursed);
    stat.secondaryLow = boolOr(object, "secondaryLow"_L1, stat.secondaryLow);
    stat.secondaryReduced = boolOr(object, "secondaryReduced"_L1, stat.secondaryReduced);
    const QJsonArray secondary = object.value("secondary"_L1).toArray();
    const QJsonArray perPoint = object.value("secondaryPerPoint"_L1).toArray();
    // The destination decides how many there are, and QJsonArray::at answers a
    // short array with an undefined value -- so a fixture that wrote fewer still
    // fills the whole row with the default, as it did before.
    for (auto&& [at, cell] : std::views::enumerate(stat.secondary))
        cell = secondary.at(at).toDouble(0.0);
    for (auto&& [at, cell] : std::views::enumerate(stat.secondaryPerPoint))
        cell = perPoint.at(at).toDouble(0.0);
    return stat;
}

[[nodiscard]] std::vector<FixtureStat> statsFrom(const QJsonArray& array) {
    std::vector<FixtureStat> stats;
    for (const QJsonValue value : array)
        if (value.isObject())
            stats.push_back(statFrom(value.toObject()));
    return stats;
}

} // namespace

// The character sheet: the numbers a player reads about their own avatar.
[[nodiscard]] FixtureSheet sheetFrom(const QJsonObject& object) {
    FixtureSheet sheet;
    sheet.innate = statsFrom(object.value("innate"_L1).toArray());
    sheet.resistances = statsFrom(object.value("resistances"_L1).toArray());
    sheet.special = statsFrom(object.value("special"_L1).toArray());
    for (const auto& [key, field] :
         std::initializer_list<std::pair<QLatin1StringView, FixtureStat FixtureSheet::*>>{
             {"power"_L1, &FixtureSheet::power},
             {"wisdom"_L1, &FixtureSheet::wisdom},
             {"stamina"_L1, &FixtureSheet::stamina},
             {"manaRegen"_L1, &FixtureSheet::manaRegen}})
        sheet.*field = statFrom(object.value(key).toObject());
    sheet.manaRegenTickMs = intOr(object, "manaRegenTickMs"_L1, sheet.manaRegenTickMs);
    for (const auto& [key, field] :
         std::initializer_list<std::pair<QLatin1StringView, double FixtureSheet::*>>{
             {"mainhandSpeed"_L1, &FixtureSheet::mainhandSpeed},
             {"mainhandSpeedEffective"_L1, &FixtureSheet::mainhandSpeedEffective},
             {"offhandSpeed"_L1, &FixtureSheet::offhandSpeed},
             {"offhandSpeedEffective"_L1, &FixtureSheet::offhandSpeedEffective},
             {"rangedSpeed"_L1, &FixtureSheet::rangedSpeed},
             {"rangedSpeedEffective"_L1, &FixtureSheet::rangedSpeedEffective}})
        sheet.*field = doubleOr(object, key, sheet.*field);
    for (const QJsonValue value : object.value("pendingInnate"_L1).toArray())
        sheet.pendingInnate.push_back(value.toInt());
    const QJsonObject recommended = object.value("recommended"_L1).toObject();
    sheet.commonGoldStats = namesFrom(recommended.value("gold"_L1).toArray());
    sheet.commonSilverStats = namesFrom(recommended.value("silver"_L1).toArray());
    for (const QJsonValue value : recommended.value("slots"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.slotStats.emplace_back(
            intOr(fields, "slot"_L1, 0),
            std::pair{namesFrom(fields.value("gold"_L1).toArray()),
                      namesFrom(fields.value("silver"_L1).toArray())});
    }
    const QJsonObject fairy = object.value("fairyBonus"_L1).toObject();
    if (!fairy.isEmpty()) {
        sheet.hasFairyBonus = true;
        sheet.fairyStatPoints = intOr(fairy, "statPointsCount"_L1, sheet.fairyStatPoints);
        sheet.fairyCurrentStat = intOr(fairy, "currentStat"_L1, sheet.fairyCurrentStat);
        sheet.fairyAllowedStats = namesFrom(fairy.value("allowedStats"_L1).toArray());
    }
    for (const QJsonValue value : object.value("skills"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureSkill skill;
        skill.sysName = stringOr(fields, "sysName"_L1, skill.sysName);
        if (skill.sysName.isEmpty())
            continue;
        // "score = nil, если скилл не изучен игроком" -- an unlearned skill is
        // a real state and not a zero.
        if (fields.contains("score"_L1))
            skill.score = intOr(fields, "score"_L1, 0);
        if (fields.contains("exp"_L1))
            skill.exp = intOr(fields, "exp"_L1, 0);
        skill.maxScore = intOr(fields, "maxScore"_L1, skill.maxScore);
        skill.currentMaxScore = intOr(fields, "currentMaxScore"_L1, skill.currentMaxScore);
        skill.crafting = boolOr(fields, "crafting"_L1, skill.crafting);
        sheet.skills.push_back(std::move(skill));
    }
    sheet.activeCraftingSkill =
        stringOr(object, "activeCraftingSkill"_L1, sheet.activeCraftingSkill);
    for (const QJsonValue value : object.value("proficiencies"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.proficiencies.push_back(
            FixtureProficiency{.name = stringOr(fields, "name"_L1, QString()),
                               .description = stringOr(fields, "description"_L1, QString()),
                               .sysInfo = stringOr(fields, "sysInfo"_L1, QString()),
                               .imageSysName = stringOr(fields, "image"_L1, QString())});
    }
    for (const QJsonValue value : object.value("variables"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureVariable one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        if (one.sysName.isEmpty())
            continue;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.value = intOr(fields, "value"_L1, one.value);
        one.minValue = intOr(fields, "minValue"_L1, one.minValue);
        one.maxValue = intOr(fields, "maxValue"_L1, one.maxValue);
        one.hasRelatedSpell = boolOr(fields, "hasRelatedSpell"_L1, one.hasRelatedSpell);
        sheet.variables.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("unlocks"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureUnlock one;
        one.sysName = stringOr(fields, "sysName"_L1, one.sysName);
        if (one.sysName.isEmpty())
            continue;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.sourceGlossary = stringOr(fields, "sourceGlossary"_L1, one.sourceGlossary);
        one.sysDebugName = stringOr(fields, "sysDebugName"_L1, one.sysDebugName);
        one.imageSysName = stringOr(fields, "image"_L1, one.imageSysName);
        one.category = stringOr(fields, "category"_L1, one.category);
        one.categoryName = stringOr(fields, "categoryName"_L1, one.categoryName);
        one.temporary = boolOr(fields, "temporary"_L1, one.temporary);
        one.boundToRemort = boolOr(fields, "boundToRemort"_L1, one.boundToRemort);
        one.endTimeMs = int64Or(fields, "endTimeMs"_L1, one.endTimeMs);
        sheet.unlocks.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("bonusPools"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.bonusPools.push_back(
            FixtureBonusPool{.type = stringOr(fields, "type"_L1, QString()),
                             .total = intOr(fields, "total"_L1, 0),
                             .left = intOr(fields, "left"_L1, 0)});
    }
    for (const QJsonValue value : object.value("globalRates"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureGlobalRate rate;
        rate.type = stringOr(fields, "type"_L1, rate.type);
        rate.title = stringOr(fields, "title"_L1, rate.title);
        rate.description = stringOr(fields, "description"_L1, rate.description);
        rate.value = doubleOr(fields, "value"_L1, rate.value);
        if (fields.contains("remainingMs"_L1))
            rate.remainingMs = intOr(fields, "remainingMs"_L1, 0);
        sheet.globalRates.push_back(std::move(rate));
    }
    for (const QJsonValue value : object.value("factions"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.factions.push_back(
            FixtureFactionStanding{.sysName = stringOr(fields, "sysName"_L1, QString()),
                                   .same = boolOr(fields, "same"_L1, false),
                                   .friendly = boolOr(fields, "friendly"_L1, false),
                                   .passive = boolOr(fields, "passive"_L1, false)});
    }
    sheet.destinyPoints = intOr(object, "destinyPoints"_L1, sheet.destinyPoints);
    sheet.destinyBonus = intOr(object, "destinyBonus"_L1, sheet.destinyBonus);
    sheet.shardLevelCap = intOr(object, "shardLevelCap"_L1, sheet.shardLevelCap);
    sheet.rubyStartLevel = intOr(object, "rubyStartLevel"_L1, sheet.rubyStartLevel);
    sheet.talentSelectMinLevel =
        intOr(object, "talentSelectMinLevel"_L1, sheet.talentSelectMinLevel);
    sheet.fastLevelUp = boolOr(object, "fastLevelUp"_L1, sheet.fastLevelUp);
    const QJsonObject blocked = object.value("nextLevelUnlock"_L1).toObject();
    sheet.nextLevelUnlockName = stringOr(blocked, "name"_L1, sheet.nextLevelUnlockName);
    sheet.nextLevelUnlockDescription =
        stringOr(blocked, "description"_L1, sheet.nextLevelUnlockDescription);
    for (const QJsonValue value : object.value("achievements"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.achievements.emplace_back(stringOr(fields, "rule"_L1, QString()),
                                        intOr(fields, "value"_L1, 0));
    }
    for (const QJsonValue value : object.value("glossary"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        sheet.glossary.emplace_back(stringOr(fields, "sysName"_L1, QString()),
                                    stringOr(fields, "description"_L1, QString()));
    }
    return sheet;
}

namespace {

// One talent cell as a fixture spells it out. Only the cells that differ from
// a generated one are worth writing down, so this reads overrides.
[[nodiscard]] FixtureTalentCell talentCellFrom(const QJsonObject& object) {
    FixtureTalentCell cell;
    cell.empty = boolOr(object, "empty"_L1, cell.empty);
    cell.locked = boolOr(object, "locked"_L1, cell.locked);
    cell.requiredSpentTP = intOr(object, "requiredSpentTP"_L1, cell.requiredSpentTP);
    for (const auto& rank : object.value("ranks"_L1).toArray()) {
        const QJsonObject entry = rank.toObject();
        cell.ranks.push_back(
            FixtureTalentRank{.name = stringOr(entry, "name"_L1, QString()),
                              .description = stringOr(entry, "desc"_L1, QString()),
                              .imageRef = stringOr(entry, "imageRef"_L1, QString())});
    }
    const int requested =
        intOr(object, "currentRank"_L1, boolOr(object, "learned"_L1, false) ? 1 : 0);
    cell.currentRank = cell.empty || requested < 0 ? 0 : requested;
    if (std::cmp_greater(cell.currentRank, cell.ranks.size()))
        cell.currentRank = static_cast<int>(cell.ranks.size());
    return cell;
}

} // namespace

[[nodiscard]] FixtureTalents talentsFrom(const QJsonObject& object) {
    FixtureTalents talents;
    const QJsonObject base = object.value("base"_L1).toObject();
    talents.base.layers = intOr(base, "layers"_L1, talents.base.layers);
    talents.base.lines = intOr(base, "lines"_L1, talents.base.lines);
    for (const auto& value : base.value("cells"_L1).toArray()) {
        const QJsonObject cell = value.toObject();
        talents.base.cells.insert_or_assign(
            std::pair{intOr(cell, "layer"_L1, 0), intOr(cell, "line"_L1, 0)},
            talentCellFrom(cell));
    }
    const QJsonObject fields = object.value("fields"_L1).toObject();
    talents.fields.fields = intOr(fields, "fields"_L1, talents.fields.fields);
    talents.fields.rows = intOr(fields, "rows"_L1, talents.fields.rows);
    talents.fields.columns = intOr(fields, "columns"_L1, talents.fields.columns);
    for (const auto& value : fields.value("cells"_L1).toArray()) {
        const QJsonObject cell = value.toObject();
        talents.fields.cells.insert_or_assign(
            std::tuple{intOr(cell, "field"_L1, 0), intOr(cell, "row"_L1, 0),
                       intOr(cell, "column"_L1, 0)},
            talentCellFrom(cell));
    }
    talents.spentPoints = std::max(0, intOr(object, "spentPoints"_L1, talents.spentPoints));
    return talents;
}

} // namespace aoui::emu
