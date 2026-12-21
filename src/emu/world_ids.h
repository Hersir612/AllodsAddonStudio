#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>

#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_roster.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"

struct lua_State;

// The two identity handles the world hands to scripts, as functions anything in
// the emulator can call.
//
// They live with the world (host_world.cpp owns their metatables, so there is
// one of each per Lua state), but they are needed wherever a payload names a
// creature -- an event carries `id`, `unitId`, `source`, `target`, `buffId` --
// and an event is not the world's business alone.
namespace aoui::emu {

// What an ObjectId names.
//
// The client has ONE id type and several kinds of subject behind it: a
// creature, one of its buffs, an item in a bag. Each alternative is its own
// type rather than another optional field, so that an item's identity can never
// be handed to something expecting a creature's -- and so that adding the next
// kind is a new alternative rather than a wider struct nobody can read.
struct CreatureRef {
    SlotId unit{};
    [[nodiscard]] friend bool operator==(CreatureRef, CreatureRef) = default;
};
struct BuffRef {
    SlotId unit{}; // the pair is the identity: a buff belongs to somebody
    SlotId buff{};
    [[nodiscard]] friend bool operator==(BuffRef, BuffRef) = default;
};
struct ItemRef {
    ItemId item{};
    [[nodiscard]] friend bool operator==(ItemRef, ItemRef) = default;
};
// A mount in the stable, by its place in it. The index IS the identity for the
// length of the run -- nothing removes a mount from the middle of the list --
// which is the same bargain SlotId makes for creatures.
struct MountRef {
    std::size_t mount{};
    [[nodiscard]] friend bool operator==(MountRef, MountRef) = default;
};
// One of a player's titles, by its place in that player's list. The pair is the
// identity for the same reason a buff's is: a title belongs to somebody.
struct TitleRef {
    SlotId unit{};
    std::size_t title{};
    [[nodiscard]] friend bool operator==(TitleRef, TitleRef) = default;
};

// A member of the guild, by place in its roster. NOT the player's own id --
// guild.GetMemberInfo carries both, and the docs make `playerId` nil for
// somebody the client has lost contact with, so the two identities are
// genuinely different things.
struct GuildMemberRef {
    std::size_t member{};
    [[nodiscard]] friend bool operator==(GuildMemberRef, GuildMemberRef) = default;
};

// One objective of one quest. The pair is the identity, as with a buff: an
// objective belongs to a quest, and its number alone would collide across them.
struct QuestObjectiveRef {
    std::size_t quest{};
    std::size_t objective{};
    [[nodiscard]] friend bool operator==(QuestObjectiveRef, QuestObjectiveRef) = default;
};

// A ship in the hangar, by its place in it. The same bargain every other index
// identity makes here: nothing removes one from the middle of the list.
struct ShipRef {
    std::size_t ship{};
    [[nodiscard]] friend bool operator==(ShipRef, ShipRef) = default;
};
using CombatTarget = std::variant<SlotId, ShipDeviceRef>;

// An entry of one of the NPC screen's lists: a point a teleport master can
// send the avatar to, or an offer the shop is pushing. The same (which list,
// which entry) shape the other entry refs use.
//
// A ware on a vendor's shelf is NOT one of these: the card's own example feeds
// its `id` straight to avatar.GetItemInfo, so a vendor's ware is an ItemRef
// like anything else in the world -- one that nobody owns.
enum class NpcList : std::uint8_t { Location, Sale };
struct NpcEntryRef {
    NpcList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(NpcEntryRef, NpcEntryRef) = default;
};

// An entry of one of the character sheet's own lists. Both are ObjectIds in
// the docs rather than resources -- an unlock the avatar HOLDS is a different
// thing from the unlock resource, and GetUnlockInfo takes either.
enum class SheetList : std::uint8_t { Unlock, Proficiency, ContextAction, Spell };
struct SheetEntryRef {
    SheetList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(SheetEntryRef, SheetEntryRef) = default;
};

// An entry of one of the quest screen's own lists: an invitation another
// player sent, or a world secret. Both are ObjectIds in the docs where the
// quests themselves are QuestId RESOURCES -- an invitation is not a quest, and
// a secret is the book a line of quests is written in.
enum class QuestList : std::uint8_t { Share, Secret };
struct QuestListRef {
    QuestList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(QuestListRef, QuestListRef) = default;
};

// One poll the server is waiting for an answer to. Its own kind rather than a
// place in some shared list: three of the four questionLib calls take it, and
// each says "должен быть одним из списка, получаемого посредством
// questionLib.GetQuestions()" -- so handing any other id in is a mistake the
// library has to be able to see.
struct QuestionRef {
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(QuestionRef, QuestionRef) = default;
};

// An entry of one of the astral map's lists. The same (which list, which
// entry) shape again -- and needed twice over here, because GetSectorPOIs takes
// a sector where GetPOIInfo takes a point, and both cards call the argument
// "ObjectId".
//
// A sector is ALSO an AstralSectorId (a resource), and two of its readers say
// "ObjectId or AstralSectorId" outright. Both are accepted where the docs say
// both; this is the object half.
enum class AstralList : std::uint8_t { Sector, Poi, Object, Unit, Addon };
struct AstralEntryRef {
    AstralList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(AstralEntryRef, AstralEntryRef) = default;
};

// An entry of one of the hangar's own lists: a device the hangar stores, or a
// slot of the visual customization. The same (which list, which entry) shape
// the social, service, catalogue, map and battle lists use -- and needed for
// the same reason: ChangeSlotCustomization takes a slot AND a device, and a
// bare index would let the two be swapped without a word.
//
// A device bolted to a ship is NOT one of these: it is a ShipDeviceRef, because
// its identity is the mount point it sits in rather than a pile in the hangar.
enum class HangarList : std::uint8_t { Device, Slot };
struct HangarEntryRef {
    HangarList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(HangarEntryRef, HangarEntryRef) = default;
};

// An entry of the friend or ignore list. The list is part of the identity: entry
// 0 of one is not entry 0 of the other, and a single index would confuse them.
struct SocialEntryRef {
    SocialList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(SocialEntryRef, SocialEntryRef) = default;
};

// Which of the small per-character lists an entry belongs to. Same shape as
// SocialEntryRef and for the same reason: entry 0 of the mail box is not entry
// 0 of the emote list.
enum class ServiceList : std::uint8_t { Mail, Emote };
struct ServiceEntryRef {
    ServiceList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(ServiceEntryRef, ServiceEntryRef) = default;
};

// An entry of one of the browsable catalogues. Same shape as the two entry refs
// above, and for the same reason: lot 0 of the auction is not medal 0.
enum class CatalogueList : std::uint8_t { Lot, Medal, AuctionHouse };
struct CatalogueEntryRef {
    CatalogueList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(CatalogueEntryRef, CatalogueEntryRef) = default;
};

// An entry of one of the map lists. Same shape as the entry refs above, and for
// the same reason: block 0 is not zones map 0, and a single index would let a
// block id be handed where a map is wanted -- which is exactly the mistake the
// map library invites, since GetMapBlockInfo and GetZonesMapInfo both take "an
// ObjectId" and answer nil for the other one's.
enum class MapList : std::uint8_t { Block, ZonesMap, Sos, Track };
struct MapEntryRef {
    MapList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(MapEntryRef, MapEntryRef) = default;
};

// One entry of the settings tree: which level it is on, and which entry of that
// level. The same (which list, which entry) shape again, and here the level
// carries more weight than usual -- five of the option library's writers take
// "опция или коллекция", and the level is what tells them how far down to reach.
//
// Named rather than defined here: OptionLevel belongs with the settings world,
// and world_options.h cannot include this header without closing a cycle
// through world_fixture.h. A fixed underlying type makes the opaque declaration
// legal and the enum complete.
enum class OptionLevel : std::uint8_t;
struct OptionEntryRef {
    OptionLevel kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(OptionEntryRef, OptionEntryRef) = default;
};

// One event of the calendar, by its place in it. An ObjectId and not a
// resource: rules.GetEventInfo carries BOTH this id and a separate `resourceId`
// of type RuleId, and the docs keep them apart deliberately -- the resource is
// the event's description, this is the description the client is currently
// running.
struct RuleEventRef {
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(RuleEventRef, RuleEventRef) = default;
};

// One subject of the mentorship relation. Not a creature: the docs never call
// these players, and GetPlayerInfo carries this id AND a playerId that is nil
// while the person is offline. The relationship outlives the presence, which is
// exactly why it needs an identity the presence does not own.
struct MentorRef {
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(MentorRef, MentorRef) = default;
};

// One instanced event of the match-making queues. An ObjectId and not the
// InstancedEventResourceId beside it: the card carries both, and the resource is
// the event's description where this is the event the client is running.
struct QueueEventRef {
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(QueueEventRef, QueueEventRef) = default;
};

// An entry of one of the lists that describe where a battle is being fought:
// a control point, a Domination objective, a procedural dungeon's scenario or
// goal, a guild on the Dominion ladder. The same (which list, which entry) shape
// the social, service, catalogue, map and settings lists use.
enum class BattleList : std::uint8_t { Checkpoint, Objective, Scenario, Goal, Guild };
struct BattleEntryRef {
    BattleList kind{};
    std::size_t entry{};
    [[nodiscard]] friend bool operator==(BattleEntryRef, BattleEntryRef) = default;
};

// A figure standing on the character-creation scene. Four roles and no more --
// the docs name exactly primaryId, trio2Id, trio3Id and petId -- so a role is
// an enum rather than an index, and a fifth figure is a compile error instead
// of a number nothing draws.
enum class SceneRole : std::uint8_t { Primary, Trio2, Trio3, Pet };
struct SceneCharacterRef {
    SceneRole role{};
    [[nodiscard]] friend bool operator==(SceneCharacterRef, SceneCharacterRef) = default;
};

// One item being handed out to a group: "уникальный идентификатор ролла". Its
// own alternative rather than an entry of one of the *List enums, because a roll
// is not an entry of a catalogue the fixture wrote -- it starts, it is decided,
// and the id is what every one of the loot events carries.
struct LootRollRef {
    std::size_t roll{};
    [[nodiscard]] friend bool operator==(LootRollRef, LootRollRef) = default;
};

// A fixture has a single loot bag, including worlds without a named corpse.
struct LootBagRef {
    [[nodiscard]] friend bool operator==(LootBagRef, LootBagRef) = default;
};

using ObjectSubject =
    std::variant<CreatureRef, BuffRef, ItemRef, MountRef, MountSkinRef, TitleRef, GuildMemberRef,
                 QuestObjectiveRef, ShipRef, ShipDeviceRef, SocialEntryRef, ServiceEntryRef,
                 CatalogueEntryRef, SceneCharacterRef, MapEntryRef, OptionEntryRef, RuleEventRef,
                 MentorRef, QueueEventRef, BattleEntryRef, HangarEntryRef, AstralEntryRef,
                 QuestionRef, NpcEntryRef, SheetEntryRef, QuestListRef, LootRollRef, LootBagRef>;

// Assign the same numeric ObjectId to a subject in every VM in the world.
void pushObjectId(lua_State* L, ObjectSubject subject);

// The two shorthands the world uses constantly.
inline void pushObjectId(lua_State* L, SlotId unit) {
    pushObjectId(L, ObjectSubject{CreatureRef{.unit = unit}});
}
inline void pushObjectId(lua_State* L, SlotId unit, SlotId buff) {
    pushObjectId(L, ObjectSubject{BuffRef{.unit = unit, .buff = buff}});
}

// A UniqueId: the identity of a character that outlives its presence nearby.
void pushUniqueId(lua_State* L, SlotId unit);
void pushUniqueIdValue(lua_State* L, std::int64_t id);
// Cross-shard identities need not name a local slot. Resolve against the roster
// only when a caller needs the local object.
[[nodiscard]] std::optional<std::int64_t> uniqueIdValueAt(lua_State* L, int at);
[[nodiscard]] std::optional<SlotId> uniqueIdSlotAt(lua_State* L, int at);

// What the ObjectId at `at` names, or nothing when the value is not one of ours.
[[nodiscard]] std::optional<ObjectSubject> objectSubjectAt(lua_State* L, int at);

// The creature an ObjectId at `at` names, or nothing when the value is not one
// of ours or names something other than a creature.
[[nodiscard]] std::optional<SlotId> objectIdUnitAt(lua_State* L, int at);

// The item an ObjectId at `at` names, on the same terms.
[[nodiscard]] std::optional<ItemId> objectIdItemAt(lua_State* L, int at);

// The mount, and the mount skin, on the same terms again.
[[nodiscard]] std::optional<MountRef> objectIdMountAt(lua_State* L, int at);
[[nodiscard]] std::optional<MountSkinRef> objectIdMountSkinAt(lua_State* L, int at);

inline void pushMountId(lua_State* L, std::size_t mount) {
    pushObjectId(L, ObjectSubject{MountRef{.mount = mount}});
}
inline void pushMountSkinId(lua_State* L, std::size_t mount, std::size_t skin) {
    pushObjectId(L, ObjectSubject{MountSkinRef{.mount = mount, .skin = skin}});
}
[[nodiscard]] std::optional<LootRollRef> objectIdLootRollAt(lua_State* L, int at);

inline void pushGuildMemberId(lua_State* L, std::size_t member) {
    pushObjectId(L, ObjectSubject{GuildMemberRef{.member = member}});
}
[[nodiscard]] std::optional<GuildMemberRef> objectIdGuildMemberAt(lua_State* L, int at);

inline void pushQuestObjectiveId(lua_State* L, std::size_t quest, std::size_t objective) {
    pushObjectId(L, ObjectSubject{QuestObjectiveRef{.quest = quest, .objective = objective}});
}
[[nodiscard]] std::optional<QuestObjectiveRef> objectIdQuestObjectiveAt(lua_State* L, int at);

inline void pushShipId(lua_State* L, std::size_t ship) {
    pushObjectId(L, ObjectSubject{ShipRef{.ship = ship}});
}
inline void pushShipDeviceId(lua_State* L, ShipDeviceRef device) {
    pushObjectId(L, ObjectSubject{device});
}
void pushMountedDeviceList(lua_State* L, const ShipWorld& ships, std::optional<std::size_t> ship);
inline void pushQuestListId(lua_State* L, QuestList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{QuestListRef{.kind = kind, .entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdQuestListAt(lua_State* L, int at,
                                                             QuestList kind);

inline void pushSheetId(lua_State* L, SheetList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{SheetEntryRef{.kind = kind, .entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdSheetAt(lua_State* L, int at, SheetList kind);

inline void pushNpcId(lua_State* L, NpcList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{NpcEntryRef{.kind = kind, .entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdNpcAt(lua_State* L, int at, NpcList kind);

inline void pushQuestionId(lua_State* L, std::size_t entry) {
    pushObjectId(L, ObjectSubject{QuestionRef{.entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdQuestionAt(lua_State* L, int at);

inline void pushAstralId(lua_State* L, AstralList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{AstralEntryRef{.kind = kind, .entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdAstralAt(lua_State* L, int at, AstralList kind);

inline void pushHangarId(lua_State* L, HangarList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{HangarEntryRef{.kind = kind, .entry = entry}});
}
// The hangar entry an ObjectId names, narrowed to one list -- which is what
// every caller wants, since each of them takes exactly one kind.
[[nodiscard]] std::optional<std::size_t> objectIdHangarAt(lua_State* L, int at, HangarList kind);

[[nodiscard]] std::optional<ShipRef> objectIdShipAt(lua_State* L, int at);
[[nodiscard]] std::optional<ShipDeviceRef> objectIdShipDeviceAt(lua_State* L, int at);
[[nodiscard]] inline std::optional<CombatTarget> combatTargetAt(lua_State* L, int at) {
    if (auto unit = objectIdUnitAt(L, at))
        return *unit;
    if (auto device = objectIdShipDeviceAt(L, at))
        return *device;
    return std::nullopt;
}
[[nodiscard]] std::optional<SocialEntryRef> objectIdSocialAt(lua_State* L, int at);
[[nodiscard]] std::optional<ServiceEntryRef> objectIdServiceAt(lua_State* L, int at);
[[nodiscard]] std::optional<CatalogueEntryRef> objectIdCatalogueAt(lua_State* L, int at);
[[nodiscard]] std::optional<SceneCharacterRef> objectIdSceneCharacterAt(lua_State* L, int at);

inline void pushMapId(lua_State* L, MapList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{MapEntryRef{.kind = kind, .entry = entry}});
}
// The map entry an ObjectId names, or nothing when it names something else --
// which is how one map call refuses another's id rather than answering for the
// wrong list.
[[nodiscard]] std::optional<MapEntryRef> objectIdMapAt(lua_State* L, int at);
// The same, narrowed to one list: the shorthand every map reader wants, since
// each of them takes exactly one kind of id.
[[nodiscard]] std::optional<std::size_t> objectIdMapAt(lua_State* L, int at, MapList kind);

// The settings entry an ObjectId names, whole or narrowed to one level. Both
// forms are wanted here: the five collection-or-option writers need the level,
// and the readers each take exactly one.
[[nodiscard]] std::optional<OptionEntryRef> objectIdOptionAt(lua_State* L, int at);
[[nodiscard]] std::optional<std::size_t> objectIdOptionAt(lua_State* L, int at,
                                                          OptionLevel level);

// The calendar event and the mentorship subject an ObjectId names.
inline void pushRuleEventId(lua_State* L, std::size_t entry) {
    pushObjectId(L, ObjectSubject{RuleEventRef{.entry = entry}});
}
inline void pushMentorId(lua_State* L, std::size_t entry) {
    pushObjectId(L, ObjectSubject{MentorRef{.entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdRuleEventAt(lua_State* L, int at);
[[nodiscard]] std::optional<std::size_t> objectIdMentorAt(lua_State* L, int at);

inline void pushQueueEventId(lua_State* L, std::size_t entry) {
    pushObjectId(L, ObjectSubject{QueueEventRef{.entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdQueueEventAt(lua_State* L, int at);

inline void pushBattleId(lua_State* L, BattleList kind, std::size_t entry) {
    pushObjectId(L, ObjectSubject{BattleEntryRef{.kind = kind, .entry = entry}});
}
[[nodiscard]] std::optional<std::size_t> objectIdBattleAt(lua_State* L, int at, BattleList kind);

inline void pushTitleId(lua_State* L, SlotId unit, std::size_t title) {
    pushObjectId(L, ObjectSubject{TitleRef{.unit = unit, .title = title}});
}

} // namespace aoui::emu
