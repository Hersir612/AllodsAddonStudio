// The world-domain parsers of WorldFixture::fromJson: avatar goals, the NPCs,
// the quests, the map catalogue and the settings screen.

#include "emu/world_fixture.h"
#include "emu/world_fixture_parse.h"
#include "emu/world_npc.h"
#include "emu/world_items.h"
#include "emu/world_quests.h"
#include "emu/world_map.h"
#include "emu/world_options.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>

using namespace Qt::Literals::StringLiterals; // "key"_L1 for the JSON keys

namespace aoui::emu {

// The avatar's goals, and the stages under them. ONE LEVEL DEEP and no
// further: the card describes a goal with stages and a stage without, and a
// hand-written file has no floor for a deeper recursion -- the same cut the
// follower list makes.
[[nodiscard]] std::vector<FixtureGoal> goalsFrom(const QJsonArray& array, GoalLevel level) {
    std::vector<FixtureGoal> goals;
    for (const QJsonValue value : array) {
        const QJsonObject fields = value.toObject();
        FixtureGoal goal;
        goal.sysName = stringOr(fields, "sysName"_L1, goal.sysName);
        if (goal.sysName.isEmpty())
            continue;
        goal.done = boolOr(fields, "done"_L1, goal.done);
        goal.title = stringOr(fields, "title"_L1, {});
        goal.description = stringOr(fields, "description"_L1, {});
        goal.shortDescription = stringOr(fields, "shortDescription"_L1, {});
        if (const auto show = fields.value("showOnLoadingScreen"_L1); show.isBool())
            goal.showOnLoadingScreen = show.toBool();
        goal.zonesMap = stringOr(fields, "zonesMap"_L1, goal.zonesMap);
        goal.posX = doubleOr(fields, "posX"_L1, goal.posX);
        goal.posY = doubleOr(fields, "posY"_L1, goal.posY);
        goal.posZ = doubleOr(fields, "posZ"_L1, goal.posZ);
        if (level == GoalLevel::Goal)
            goal.stages = goalsFrom(fields.value("stages"_L1).toArray(), GoalLevel::Stage);
        goals.push_back(std::move(goal));
    }
    return goals;
}

namespace {

// One ware on a vendor's shelf: the item itself, written inline the way a
// container's contents are, plus what the shop wants for it.
[[nodiscard]] FixtureVendorItem vendorItemFrom(const QJsonObject& object) {
    FixtureVendorItem ware;
    ware.description = itemFrom(object.value("item"_L1).toObject());
    ware.quantity = intOr(object, "quantity"_L1, ware.quantity);
    ware.counter = intOr(object, "counter"_L1, ware.counter);
    ware.bound = boolOr(object, "bound"_L1, ware.bound);
    ware.price = intOr(object, "price"_L1, ware.price);
    ware.requiredUnlocks = namesFrom(object.value("requiredUnlocks"_L1).toArray());
    for (const QJsonValue value : object.value("requiredAchievements"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        ware.requiredAchievements.emplace_back(stringOr(fields, "rule"_L1, QString()),
                                               intOr(fields, "achievement"_L1, 0));
    }
    for (const QJsonValue value : object.value("alternativePrices"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        ware.alternativePrices.emplace_back(stringOr(fields, "currency"_L1, QString()),
                                            intOr(fields, "value"_L1, 0));
    }
    return ware;
}

// One line of dialogue. Its answers are places in the SAME list, because "ответ
// представлен полной информацией о следующей реплике" -- a conversation is a
// graph and an answer is an edge in it.
[[nodiscard]] FixtureCue cueFrom(const QJsonObject& object) {
    FixtureCue line;
    line.name = stringOr(object, "name"_L1, line.name);
    line.text = stringOr(object, "text"_L1, line.text);
    line.isSpecial = boolOr(object, "isSpecial"_L1, line.isSpecial);
    for (const QJsonValue value : object.value("answers"_L1).toArray())
        if (const int answer = value.toInt(-1); answer >= 0)
            line.answers.push_back(static_cast<std::size_t>(answer));
    for (const QJsonValue value : object.value("data"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureCueData element;
        element.alias = stringOr(fields, "alias"_L1, element.alias);
        element.imageSysName = stringOr(fields, "image"_L1, element.imageSysName);
        element.titlePictureSysName =
            stringOr(fields, "titlePicture"_L1, element.titlePictureSysName);
        // The four mutually exclusive wants, in the docs' own order. The FIRST
        // one present wins, so a fixture that writes two is a fixture bug that
        // cannot become a record the client could not produce.
        if (fields.contains("money"_L1))
            element.wants = CueMoney{.amount = intOr(fields, "money"_L1, 0)};
        else if (fields.contains("number"_L1))
            element.wants = CueNumber{.value = intOr(fields, "number"_L1, 0)};
        else if (fields.contains("item"_L1))
            element.wants =
                CueItemWanted{.description = itemFrom(fields.value("item"_L1).toObject())};
        else if (fields.contains("string"_L1))
            element.wants = CueText{.text = stringOr(fields, "string"_L1, QString())};
        line.data.push_back(std::move(element));
    }
    return line;
}

} // namespace

// The NPCs: what each interactive object offers, what it says, what it sells,
// and where the teleport masters can send the avatar.
[[nodiscard]] FixtureNpc npcFrom(const QJsonObject& object) {
    FixtureNpc npc;
    for (const QJsonValue value : object.value("interactors"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureInteractor one;
        one.name = stringOr(fields, "name"_L1, one.name);
        if (one.name.isEmpty())
            continue; // an interactor nobody is has no identity
        for (const auto& [key, field] :
             std::initializer_list<std::pair<QLatin1StringView, bool FixtureInteractor::*>>{
                 {"isVendor"_L1, &FixtureInteractor::isVendor},
                 {"isRawVendor"_L1, &FixtureInteractor::isRawVendor},
                 {"isReputationVendor"_L1, &FixtureInteractor::isReputationVendor},
                 {"isQuestGiver"_L1, &FixtureInteractor::isQuestGiver},
                 {"isSecretFinisher"_L1, &FixtureInteractor::isSecretFinisher},
                 {"isTrainer"_L1, &FixtureInteractor::isTrainer},
                 {"isMailBox"_L1, &FixtureInteractor::isMailBox},
                 {"isAuction"_L1, &FixtureInteractor::isAuction},
                 {"isTeleportMaster"_L1, &FixtureInteractor::isTeleportMaster},
                 {"isRemortMaster"_L1, &FixtureInteractor::isRemortMaster},
                 {"isDepositeBoxAccessor"_L1, &FixtureInteractor::isDepositeBoxAccessor},
                 {"isBestiary"_L1, &FixtureInteractor::isBestiary},
                 {"isCurrencyExchanger"_L1, &FixtureInteractor::isCurrencyExchanger},
                 {"isChangeRoomMaster"_L1, &FixtureInteractor::isChangeRoomMaster},
                 {"isBattlegroundControlpoint"_L1,
                  &FixtureInteractor::isBattlegroundControlpoint},
                 {"isRewardsExchange"_L1, &FixtureInteractor::isRewardsExchange},
                 {"canTakeRestedExp"_L1, &FixtureInteractor::canTakeRestedExp}})
            one.*field = boolOr(fields, key, one.*field);
        if (const auto vendor = memberFromName<VendorType>(
                kVendorTypeNames, stringOr(fields, "vendorType"_L1, QString())))
            one.vendorType = *vendor;
        one.extended = namesFrom(fields.value("extended"_L1).toArray());
        one.auctions = namesFrom(fields.value("auctions"_L1).toArray());
        one.isAuction = one.isAuction || !one.auctions.isEmpty();
        for (const QJsonValue cue : fields.value("cues"_L1).toArray())
            if (cue.isObject())
                one.cues.push_back(cueFrom(cue.toObject()));
        for (const auto& [key, into] :
             std::initializer_list<std::pair<QLatin1StringView, QStringList FixtureInteractor::*>>{
                 {"readyToGive"_L1, &FixtureInteractor::readyToGive},
                 {"readyToAccept"_L1, &FixtureInteractor::readyToAccept},
                 {"soonToGive"_L1, &FixtureInteractor::soonToGive},
                 {"soonToAccept"_L1, &FixtureInteractor::soonToAccept}})
            one.*into = namesFrom(fields.value(key).toArray());
        for (const auto& [key, shelf] :
             std::initializer_list<std::pair<QLatin1StringView,
                                             std::vector<FixtureVendorItem> FixtureInteractor::*>>{
                 {"stock"_L1, &FixtureInteractor::stock},
                 {"secondhand"_L1, &FixtureInteractor::secondhand},
                 {"buyback"_L1, &FixtureInteractor::buyback}})
            for (const QJsonValue ware : fields.value(key).toArray())
                if (ware.isObject())
                    (one.*shelf).push_back(vendorItemFrom(ware.toObject()));
        one.teleportLocations = namesFrom(fields.value("teleportLocations"_L1).toArray());
        one.currentLocation = stringOr(fields, "currentLocation"_L1, one.currentLocation);
        npc.interactors.push_back(std::move(one));
    }
    for (const QJsonValue value : object.value("locations"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureTeleportLocation location;
        location.sysName = stringOr(fields, "sysName"_L1, location.sysName);
        if (location.sysName.isEmpty())
            continue;
        location.name = stringOr(fields, "name"_L1, location.name);
        location.highPriority = boolOr(fields, "highPriority"_L1, location.highPriority);
        location.minLevel = intOr(fields, "minLevel"_L1, location.minLevel);
        location.maxLevel = intOr(fields, "maxLevel"_L1, location.maxLevel);
        npc.locations.push_back(std::move(location));
    }
    npc.knownLocations = namesFrom(object.value("knownLocations"_L1).toArray());
    for (const QJsonValue value : object.value("sales"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureTargetSale sale;
        sale.sysName = stringOr(fields, "sysName"_L1, sale.sysName);
        sale.item = stringOr(fields, "item"_L1, sale.item);
        sale.alternativeItem = stringOr(fields, "alternativeItem"_L1, sale.alternativeItem);
        sale.text = stringOr(fields, "text"_L1, sale.text);
        sale.tag = stringOr(fields, "tag"_L1, sale.tag);
        sale.endTimeMs = int64Or(fields, "endTimeMs"_L1, sale.endTimeMs);
        // "при значениях менее 1 пользователь сам выбирает необходимое
        // количество" -- so a range the fixture never wrote is the player
        // choosing, not a range of nothing.
        const QJsonObject amount = fields.value("amount"_L1).toObject();
        if (!amount.isEmpty())
            sale.amount = std::pair{intOr(amount, "min"_L1, 1), intOr(amount, "max"_L1, 1)};
        npc.sales.push_back(std::move(sale));
    }
    npc.talkingTo = stringOr(object, "talkingTo"_L1, npc.talkingTo);
    return npc;
}

// A point of a quest on the world map. The radius stays absent unless the
// fixture gives a positive one: "nil, если радиус не указан или нулевой".
[[nodiscard]] FixtureQuestLocation locationFrom(const QJsonObject& object) {
    FixtureQuestLocation location;
    location.zonesMap = stringOr(object, "zonesMap"_L1, location.zonesMap);
    location.posX = doubleOr(object, "posX"_L1, location.posX);
    location.posY = doubleOr(object, "posY"_L1, location.posY);
    location.posZ = doubleOr(object, "posZ"_L1, location.posZ);
    location.indoor = boolOr(object, "indoor"_L1, location.indoor);
    if (const double radius = doubleOr(object, "radius"_L1, 0.0); radius > 0.0)
        location.radius = radius;
    return location;
}

[[nodiscard]] FixtureQuest questFrom(const QJsonObject& object) {
    FixtureQuest quest;
    quest.sysName = stringOr(object, "sysName"_L1, quest.sysName);
    quest.name = stringOr(object, "name"_L1, quest.name);
    quest.goal = stringOr(object, "goal"_L1, quest.goal);
    quest.plotLine = stringOr(object, "plotLine"_L1, quest.plotLine);
    quest.level = intOr(object, "level"_L1, quest.level);
    quest.requiredLevel = intOr(object, "requiredLevel"_L1, quest.requiredLevel);
    quest.hideLevel = boolOr(object, "hideLevel"_L1, quest.hideLevel);
    quest.shared = boolOr(object, "shared"_L1, quest.shared);
    quest.canCancel = boolOr(object, "canCancel"_L1, quest.canCancel);
    quest.canBeSkipped = boolOr(object, "canBeSkipped"_L1, quest.canBeSkipped);
    quest.automatic = boolOr(object, "automatic"_L1, quest.automatic);
    quest.forInstance = boolOr(object, "forInstance"_L1, quest.forInstance);
    quest.pvp = boolOr(object, "pvp"_L1, quest.pvp);
    if (const auto state = memberFromName<QuestState>(
            kQuestStateNames, stringOr(object, "state"_L1, QString())))
        quest.state = *state;
    if (object.contains("timerDurationMs"_L1))
        quest.timerDurationMs = int64Or(object, "timerDurationMs"_L1, 0);
    if (object.contains("timerTimeLeftMs"_L1))
        quest.timerTimeLeftMs = int64Or(object, "timerTimeLeftMs"_L1, 0);
    quest.rewardMoney = int64Or(object, "rewardMoney"_L1, quest.rewardMoney);
    quest.rewardExperience = int64Or(object, "rewardExperience"_L1, quest.rewardExperience);
    quest.rewardLoyalty = intOr(object, "rewardLoyalty"_L1, quest.rewardLoyalty);
    quest.rewardAuthority = intOr(object, "rewardAuthority"_L1, quest.rewardAuthority);
    for (const QJsonValue objective : object.value("objectives"_L1).toArray()) {
        if (!objective.isObject())
            continue;
        const QJsonObject fields = objective.toObject();
        FixtureQuestObjective one;
        one.name = stringOr(fields, "name"_L1, one.name);
        one.description = stringOr(fields, "description"_L1, one.description);
        one.progress = std::max(0, intOr(fields, "progress"_L1, one.progress));
        one.required = std::max(1, intOr(fields, "required"_L1, one.required));
        if (const auto type = memberFromName<QuestCount>(
                kQuestCountNames, stringOr(fields, "type"_L1, QString())))
            one.type = *type;
        one.internal = boolOr(fields, "internal"_L1, one.internal);
        one.showCounterValue = boolOr(fields, "showCounterValue"_L1, one.showCounterValue);
        one.alwaysShowMarker = boolOr(fields, "alwaysShowMarker"_L1, one.alwaysShowMarker);
        one.item = stringOr(fields, "item"_L1, one.item);
        one.unit = stringOr(fields, "unit"_L1, one.unit);
        one.device = stringOr(fields, "device"_L1, one.device);
        for (const QJsonValue location : fields.value("locations"_L1).toArray())
            if (location.isObject())
                one.locations.push_back(locationFrom(location.toObject()));
        quest.objectives.push_back(std::move(one));
    }
    quest.zonesMap = stringOr(object, "zonesMap"_L1, quest.zonesMap);
    quest.offered = boolOr(object, "offered"_L1, quest.offered);
    quest.returnable = boolOr(object, "returnable"_L1, quest.returnable);
    quest.completed = boolOr(object, "completed"_L1, quest.completed);
    quest.autoNavigation = boolOr(object, "autoNavigation"_L1, quest.autoNavigation);
    quest.imageSysName = stringOr(object, "image"_L1, quest.imageSysName);
    quest.fromItem = stringOr(object, "fromItem"_L1, quest.fromItem);
    quest.lowQuest = boolOr(object, "lowQuest"_L1, quest.lowQuest);
    quest.finalQuest = boolOr(object, "finalQuest"_L1, quest.finalQuest);
    if (const QJsonValue point = object.value("returnLocation"_L1); point.isObject())
        quest.returnLocation = locationFrom(point.toObject());
    return quest;
}

// ---- the map catalogue ------------------------------------------------------

namespace {

// A level bound, a ceiling or a floor the fixture may simply not have an
// opinion about: "number (integer) or nil ... Может быть не задан".
[[nodiscard]] std::optional<int> optionalInt(const QJsonObject& object, QLatin1StringView key) {
    const QJsonValue value = object.value(key);
    return value.isDouble() ? std::optional<int>(value.toInt()) : std::nullopt;
}

// Where a map sits in the world. Absent unless the fixture gives it a size:
// a rectangle of no width covers nothing, and MapWorld::geodata has an answer
// for a map without one.
[[nodiscard]] std::optional<FixtureGeoRect> geoFrom(const QJsonObject& object) {
    const QJsonValue value = object.value("geodata"_L1);
    if (!value.isObject())
        return std::nullopt;
    const QJsonObject fields = value.toObject();
    const FixtureGeoRect rect{.x = doubleOr(fields, "x"_L1, 0.0),
                              .y = doubleOr(fields, "y"_L1, 0.0),
                              .width = doubleOr(fields, "width"_L1, 0.0),
                              .height = doubleOr(fields, "height"_L1, 0.0)};
    return rect.width > 0.0 && rect.height > 0.0 ? std::optional<FixtureGeoRect>(rect)
                                                 : std::nullopt;
}

} // namespace

[[nodiscard]] std::vector<FixtureMapBlock> mapBlocksFrom(const QJsonArray& array) {
    std::vector<FixtureMapBlock> blocks;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureMapBlock block;
        block.sysName = stringOr(fields, "sysName"_L1, block.sysName);
        block.name = stringOr(fields, "name"_L1, block.name);
        block.description = stringOr(fields, "description"_L1, block.description);
        block.showInList = boolOr(fields, "showInList"_L1, block.showInList);
        blocks.push_back(std::move(block));
    }
    return blocks;
}

[[nodiscard]] std::vector<FixtureZonesMap> zonesMapsFrom(const QJsonArray& array) {
    std::vector<FixtureZonesMap> maps;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureZonesMap map;
        map.sysName = stringOr(fields, "sysName"_L1, map.sysName);
        map.name = stringOr(fields, "name"_L1, map.name);
        map.description = stringOr(fields, "description"_L1, map.description);
        map.block = stringOr(fields, "block"_L1, map.block);
        map.showInList = boolOr(fields, "showInList"_L1, map.showInList);
        map.showPositions = boolOr(fields, "showPositions"_L1, map.showPositions);
        map.showQuestProgress = boolOr(fields, "showQuestProgress"_L1, map.showQuestProgress);
        map.unknown = boolOr(fields, "unknown"_L1, map.unknown);
        map.needTeleportUnlock = boolOr(fields, "needTeleportUnlock"_L1, map.needTeleportUnlock);
        map.navigable = boolOr(fields, "navigable"_L1, map.navigable);
        map.anonymized = boolOr(fields, "anonymized"_L1, map.anonymized);
        map.rift = boolOr(fields, "rift"_L1, map.rift);
        map.common = boolOr(fields, "common"_L1, map.common);
        map.inCalendar = boolOr(fields, "inCalendar"_L1, map.inCalendar);
        map.minLevel = optionalInt(fields, "minLevel"_L1);
        map.maxLevel = optionalInt(fields, "maxLevel"_L1);
        map.zoneCeil = optionalInt(fields, "zoneCeil"_L1);
        map.zoneFloor = optionalInt(fields, "zoneFloor"_L1);
        map.geo = geoFrom(fields);
        map.zones = namesFrom(fields.value("zones"_L1).toArray());
        map.modifiers = namesFrom(fields.value("modifiers"_L1).toArray());
        map.texture = stringOr(fields, "texture"_L1, QString()).toStdString();
        for (const QJsonValue object : fields.value("markerObjects"_L1).toArray()) {
            if (!object.isObject())
                continue;
            const QJsonObject marker = object.toObject();
            map.markerObjects.push_back(
                FixtureMapMarkerObject{.marker = stringOr(marker, "marker"_L1, QString()),
                                       .posX = doubleOr(marker, "posX"_L1, 0.0),
                                       .posY = doubleOr(marker, "posY"_L1, 0.0),
                                       .posZ = doubleOr(marker, "posZ"_L1, 0.0)});
        }
        maps.push_back(std::move(map));
    }
    return maps;
}

[[nodiscard]] std::vector<FixtureMapMarker> mapMarkersFrom(const QJsonArray& array) {
    std::vector<FixtureMapMarker> markers;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureMapMarker marker;
        marker.sysName = stringOr(fields, "sysName"_L1, marker.sysName);
        marker.name = stringOr(fields, "name"_L1, marker.name);
        marker.description = stringOr(fields, "description"_L1, marker.description);
        marker.priority = std::max(0, intOr(fields, "priority"_L1, marker.priority));
        marker.icon = stringOr(fields, "icon"_L1, QString()).toStdString();
        markers.push_back(std::move(marker));
    }
    return markers;
}

[[nodiscard]] std::vector<FixtureMapModifier> mapModifiersFrom(const QJsonArray& array) {
    std::vector<FixtureMapModifier> modifiers;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureMapModifier modifier;
        modifier.sysName = stringOr(fields, "sysName"_L1, modifier.sysName);
        modifier.name = stringOr(fields, "name"_L1, modifier.name);
        modifier.description = stringOr(fields, "description"_L1, modifier.description);
        modifier.difficult = intOr(fields, "difficult"_L1, modifier.difficult);
        if (fields.contains("finishTimeMs"_L1))
            modifier.finishTimeMs = int64Or(fields, "finishTimeMs"_L1, 0);
        modifier.icon = stringOr(fields, "icon"_L1, QString()).toStdString();
        modifiers.push_back(std::move(modifier));
    }
    return modifiers;
}

[[nodiscard]] std::vector<FixtureSos> sosFrom(const QJsonArray& array) {
    std::vector<FixtureSos> calls;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureSos call;
        call.requesterName = stringOr(fields, "requesterName"_L1, call.requesterName);
        call.message = stringOr(fields, "message"_L1, call.message);
        call.zonesMap = stringOr(fields, "zonesMap"_L1, call.zonesMap);
        call.posX = doubleOr(fields, "posX"_L1, call.posX);
        call.posY = doubleOr(fields, "posY"_L1, call.posY);
        call.posZ = doubleOr(fields, "posZ"_L1, call.posZ);
        call.durationMs = int64Or(fields, "durationMs"_L1, call.durationMs);
        // A call that says how long it lasts but not how much is left is fresh,
        // as a buff is.
        call.remainingMs = int64Or(fields, "remainingMs"_L1, call.durationMs);
        calls.push_back(std::move(call));
    }
    return calls;
}

[[nodiscard]] std::vector<FixtureTrack> tracksFrom(const QJsonArray& array) {
    std::vector<FixtureTrack> tracks;
    for (const QJsonValue value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        FixtureTrack track;
        track.sysName = stringOr(fields, "sysName"_L1, track.sysName);
        track.playerName = stringOr(fields, "playerName"_L1, track.playerName);
        track.text = stringOr(fields, "text"_L1, track.text);
        track.unitName = stringOr(fields, "unit"_L1, track.unitName);
        track.level = intOr(fields, "level"_L1, track.level);
        track.posX = doubleOr(fields, "posX"_L1, track.posX);
        track.posY = doubleOr(fields, "posY"_L1, track.posY);
        track.posZ = doubleOr(fields, "posZ"_L1, track.posZ);
        track.durationMs = int64Or(fields, "durationMs"_L1, track.durationMs);
        track.remainingMs = int64Or(fields, "remainingMs"_L1, track.durationMs);
        tracks.push_back(std::move(track));
    }
    return tracks;
}

// ---- the settings screen ----------------------------------------------------

namespace {

// The fields a page, a group and a block share -- the card gives the three one
// record, so one reader fills it.
[[nodiscard]] FixtureOptionCollection collectionFrom(const QJsonObject& object) {
    FixtureOptionCollection collection;
    collection.sysCustomType = stringOr(object, "sysCustomType"_L1, collection.sysCustomType);
    collection.name = stringOr(object, "name"_L1, collection.name);
    collection.description = stringOr(object, "description"_L1, collection.description);
    collection.enabled = boolOr(object, "enabled"_L1, collection.enabled);
    collection.needPreview = boolOr(object, "needPreview"_L1, collection.needPreview);
    return collection;
}

[[nodiscard]] FixtureOption optionFrom(const QJsonObject& object) {
    FixtureOption option;
    option.sysCustomId = stringOr(object, "sysCustomId"_L1, option.sysCustomId);
    option.sysCustomType = stringOr(object, "sysCustomType"_L1, option.sysCustomType);
    option.name = stringOr(object, "name"_L1, option.name);
    option.description = stringOr(object, "description"_L1, option.description);
    option.useAttemptWarning =
        stringOr(object, "useAttemptWarning"_L1, option.useAttemptWarning);
    option.minName = stringOr(object, "minName"_L1, option.minName);
    option.minDescription = stringOr(object, "minDescription"_L1, option.minDescription);
    option.maxName = stringOr(object, "maxName"_L1, option.maxName);
    option.maxDescription = stringOr(object, "maxDescription"_L1, option.maxDescription);
    if (const auto data =
            memberFromName<OptionData>(kOptionDataNames, stringOr(object, "data"_L1, QString())))
        option.data = *data;
    if (const auto view =
            memberFromName<OptionView>(kOptionViewNames, stringOr(object, "view"_L1, QString())))
        option.view = *view;
    option.enabled = boolOr(object, "enabled"_L1, option.enabled);
    option.needPreview = boolOr(object, "needPreview"_L1, option.needPreview);
    option.restartToApply = boolOr(object, "restartToApply"_L1, option.restartToApply);
    option.defaultIndex = std::max(0, intOr(object, "defaultIndex"_L1, option.defaultIndex));
    option.baseIndex = std::max(0, intOr(object, "baseIndex"_L1, option.defaultIndex));
    option.valueCount = std::max(0, intOr(object, "valueCount"_L1, option.valueCount));
    for (const QJsonValue value : object.value("values"_L1).toArray()) {
        if (!value.isObject())
            continue;
        const QJsonObject fields = value.toObject();
        option.values.push_back(
            FixtureOptionValue{.name = stringOr(fields, "name"_L1, QString()),
                               .description = stringOr(fields, "description"_L1, QString()),
                               .stringValue = stringOr(fields, "stringValue"_L1, QString()),
                               .floatValue = doubleOr(fields, "floatValue"_L1, 0.0)});
    }
    return option;
}

} // namespace

// Flattens the fixture's nested settings screen into the four lists the world
// holds. Children are recorded by index as they are appended, so a fixture
// cannot write a link to something that is not there.
void optionsFrom(const QJsonObject& root, WorldFixture& fixture) {
    for (const QJsonValue page : root.value("pages"_L1).toArray()) {
        if (!page.isObject())
            continue;
        FixtureOptionCollection pageEntry = collectionFrom(page.toObject());
        for (const QJsonValue group : page.toObject().value("groups"_L1).toArray()) {
            if (!group.isObject())
                continue;
            FixtureOptionCollection groupEntry = collectionFrom(group.toObject());
            for (const QJsonValue block : group.toObject().value("blocks"_L1).toArray()) {
                if (!block.isObject())
                    continue;
                FixtureOptionCollection blockEntry = collectionFrom(block.toObject());
                for (const QJsonValue option : block.toObject().value("options"_L1).toArray()) {
                    if (!option.isObject())
                        continue;
                    blockEntry.children.push_back(fixture.options.size());
                    fixture.options.push_back(optionFrom(option.toObject()));
                }
                groupEntry.children.push_back(fixture.optionBlocks.size());
                fixture.optionBlocks.push_back(std::move(blockEntry));
            }
            pageEntry.children.push_back(fixture.optionGroups.size());
            fixture.optionGroups.push_back(std::move(groupEntry));
        }
        fixture.optionPages.push_back(std::move(pageEntry));
    }
}

} // namespace aoui::emu
