// Private declarations shared by world_fixture.cpp and the domain translation
// units world_fixture_parse_*.cpp; not part of the emulator API.
#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QString>
#include <QStringList>

#include "emu/world_fixture.h"

namespace aoui::emu {

// Readers that leave the default in place when a key is absent -- a fixture
// only has to say what differs from the default world. Defined in
// world_fixture.cpp, next to the fromJson skeleton they serve.
[[nodiscard]] QString stringOr(const QJsonObject& object, QLatin1StringView key,
                               const QString& fallback);
[[nodiscard]] int intOr(const QJsonObject& object, QLatin1StringView key, int fallback);
[[nodiscard]] bool boolOr(const QJsonObject& object, QLatin1StringView key, bool fallback);
[[nodiscard]] double doubleOr(const QJsonObject& object, QLatin1StringView key, double fallback);
[[nodiscard]] std::int64_t int64Or(const QJsonObject& object, QLatin1StringView key,
                                   std::int64_t fallback);
[[nodiscard]] QStringList namesFrom(const QJsonArray& array);

// world_fixture_parse_units.cpp -- units, mounts, the sheet, the talents.
[[nodiscard]] FixtureUnit unitFrom(const QJsonObject& object);
[[nodiscard]] FixtureStable stableFrom(const QJsonObject& object);
[[nodiscard]] FixtureSheet sheetFrom(const QJsonObject& object);
[[nodiscard]] FixtureTalents talentsFrom(const QJsonObject& object);

// world_fixture_parse_items.cpp -- items, the bags, the worn equipment.
[[nodiscard]] FixtureItem itemFrom(const QJsonObject& object);
[[nodiscard]] std::vector<FixtureContainer> containersFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureEquipment> equipmentFrom(const QJsonArray& array);

// world_fixture_parse_world.cpp -- goals, NPCs, quests, maps, options.
// Which list is being read: the goals themselves, or the stages one of them
// carries. A stage has no stages of its own -- that is the cut.
[[nodiscard]] std::vector<FixtureGoal> goalsFrom(const QJsonArray& array,
                                                 GoalLevel level = GoalLevel::Goal);
[[nodiscard]] FixtureNpc npcFrom(const QJsonObject& object);
[[nodiscard]] FixtureQuestLocation locationFrom(const QJsonObject& object);
[[nodiscard]] FixtureQuest questFrom(const QJsonObject& object);
[[nodiscard]] std::vector<FixtureMapBlock> mapBlocksFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureZonesMap> zonesMapsFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureMapMarker> mapMarkersFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureMapModifier> mapModifiersFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureSos> sosFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureTrack> tracksFrom(const QJsonArray& array);
void optionsFrom(const QJsonObject& root, WorldFixture& fixture);

// world_fixture_parse_social.cpp -- the account, the guild, the services.
[[nodiscard]] FixtureAccount accountFrom(const QJsonObject& object);
[[nodiscard]] FixtureGuild guildFrom(const QJsonObject& object);
void guildEstateFrom(const QJsonObject& object, FixtureGuild& guild);
[[nodiscard]] std::map<QString, int> indexMapFrom(const QJsonObject& object);
[[nodiscard]] FixtureChangeRoomCosts changeRoomCostsFrom(const QJsonObject& object);
[[nodiscard]] FixtureTimePoint timePointFrom(const QJsonObject& object);
[[nodiscard]] std::vector<FixtureRuleEvent> ruleEventsFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureWishmaster> wishmastersFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureBillingBonus> billingBonusesFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureOrderSection> orderSectionsFrom(const QJsonArray& array);
[[nodiscard]] FixtureMentorCooldowns cooldownsFrom(const QJsonObject& object);

// world_fixture_parse_ships.cpp -- ships, the hangar, battles, the queues.
[[nodiscard]] FixturePoweredWeapons poweredWeaponsFrom(const QJsonObject& object);
[[nodiscard]] FixtureHangar hangarFrom(const QJsonObject& object);
[[nodiscard]] std::vector<FixtureCheckpoint> checkpointsFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureDominationObjective> dominationFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureDungeonGoal> dungeonGoalsFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureInstancedEvent> instancedEventsFrom(const QJsonArray& array);
[[nodiscard]] std::vector<FixtureLfgDestination> lfgDestinationsFrom(const QJsonArray& array);
[[nodiscard]] FixtureBattleProgress battleProgressFrom(const QJsonObject& object);
[[nodiscard]] std::vector<FixtureRatingSeason> ratingSeasonsFrom(const QJsonArray& array);
[[nodiscard]] FixtureRatingSeason ratingSeasonFrom(const QJsonObject& fields);

} // namespace aoui::emu
