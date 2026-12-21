#include "emu/host_quests.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_map.h"
#include "emu/world_npc.h"
#include "emu/world_quests.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] QuestWorld& questsOf(lua_State* L) { return worldOf(L).quests(); }

} // namespace

// A QuestId is a ResourceId, not an ObjectId: two characters on the same quest
// hold the SAME id, which is what lets an addon compare them. The index into
// the book is the interning key, so one quest is one id for the whole run.
const ResourceInfo& questResource(WorldHost& world, const FixtureQuest& quest) {
    return world.resources().intern(ResourceKind::Quest, quest.sysName,
                                    ResourceInfo{.name = quest.name, .sysName = quest.sysName,
                                                 .description = quest.goal});
}

void pushQuestId(lua_State* L, std::size_t which) {
    WorldHost& world = worldOf(L);
    const FixtureQuest* const quest = world.quests().at(which);
    if (quest == nullptr) {
        lua_pushnil(L);
        return;
    }
    pushResourceId(L, ResourceKind::Quest, questResource(world, *quest));
}

// Which quest a QuestId argument names. Resolved by sysName, because that is the
// key the resource was interned under and the only thing a ResourceId carries
// back -- the alternative would be a second identity for the same quest.
[[nodiscard]] std::optional<std::size_t> questArgument(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::Quest);
    if (info == nullptr)
        return std::nullopt;
    const QuestWorld& quests = questsOf(L);
    for (std::size_t which = 0; which < quests.count(); ++which)
        if (quests.at(which)->sysName == info->sysName)
            return which;
    return std::nullopt;
}

// "locations: table of QuestLocation - таблица с описаниями точек цели
// задания". A point names the interface map it is shown on, which is what
// cartographer.GetQuestObjectiveGeodata projects it against -- so a point on a
// map the catalogue does not describe reports no zonesMapId rather than an id
// for a map that is not there.
void pushQuestLocation(lua_State* L, const FixtureQuestLocation& location) {
    const MapWorld& maps = worldOf(L).maps();
    lua_newtable(L);
    if (const std::optional<std::size_t> map = maps.mapNamed(location.zonesMap)) {
        pushMapId(L, MapList::ZonesMap, *map);
        lua_setfield(L, -2, "zonesMapId");
    }
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"posX", location.posX}, {"posY", location.posY}, {"posZ", location.posZ}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "position");
    lua_pushboolean(L, location.indoor ? 1 : 0);
    lua_setfield(L, -2, "isIndoor");
    if (location.radius.has_value()) {
        lua_pushnumber(L, *location.radius);
        lua_setfield(L, -2, "radius"); // "nil, если радиус не указан или нулевой"
    }
}

namespace {

void pushQuestLocations(lua_State* L, const std::vector<FixtureQuestLocation>& locations) {
    lua_newtable(L);
    for (const auto& [at, location] : std::views::enumerate(locations)) {
        pushQuestLocation(L, location);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
}

// "cписок (индексирован с 1) идентификаторов квестов".
// The book is what the avatar HOLDS. A quest an NPC is merely offering and one
// finished long ago are both in the world's quest list -- their ids have to
// keep working, and their records have to be readable -- but neither is in the
// book, and GetQuestsLimit counts the book.
int avatarGetQuestBook(lua_State* L) {
    const QuestWorld& quests = questsOf(L);
    lua_newtable(L);
    int at = 1;
    for (std::size_t which = 0; which < quests.count(); ++which) {
        const FixtureQuest& quest = *quests.at(which);
        if (quest.offered || quest.completed)
            continue;
        pushQuestId(L, which);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int avatarGetQuestInfo(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    if (!which.has_value() || questsOf(L).at(*which) == nullptr)
        return 0;
    pushQuestInfo(L, *which);
    return 1;
}

} // namespace

void pushQuestInfo(lua_State* L, std::size_t which) {
    const FixtureQuest* const quest = worldOf(L).quests().at(which);
    if (quest == nullptr) {
        lua_pushnil(L);
        return;
    }
    lua_newtable(L);
    pushQuestId(L, which);
    lua_setfield(L, -2, "id");
    pushLuaText(L, quest->sysName);
    lua_setfield(L, -2, "sysName");
    pushLuaText(L, quest->plotLine);
    lua_setfield(L, -2, "plotLine");
    // "name / goal: ValuedText or nil" -- a ValuedText, not a WString: a caller
    // that gets the wrong one dies on :ToWString(), which a WString does not have.
    pushPlainValuedText(L, quest->name);
    lua_setfield(L, -2, "name");
    pushPlainValuedText(L, quest->goal);
    lua_setfield(L, -2, "goal");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"level", quest->level}, {"requiredLevel", quest->requiredLevel}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isHideLevel", quest->hideLevel},
             {"shared", quest->shared},
             {"canCancel", quest->canCancel},
             {"canBeSkipped", quest->canBeSkipped},
             {"isAutomatic", quest->automatic},
             {"isForInstance", quest->forInstance},
             {"isPvP", quest->pvp},
             {"isInSecretSequence", false}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    // The four narration texts are "ValuedText or nil", and a fixture writes no
    // story: absent is what the docs ask for when there is none.
}

namespace {

// "objectives: table of ObjectId - список (индекс с 0)". Zero-based here and
// one-based in the quest book itself -- the cards say so, and an addon that
// walks both indexes them differently.
int avatarGetQuestProgress(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    const FixtureQuest* const quest = which.has_value() ? questsOf(L).at(*which) : nullptr;
    if (quest == nullptr || quest->offered || quest->completed) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    pushQuestId(L, *which);
    lua_setfield(L, -2, "id");
    lua_getglobal(L, enumName(kQuestStateNames, quest->state));
    lua_setfield(L, -2, "state");
    if (quest->timerDurationMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*quest->timerDurationMs));
        lua_setfield(L, -2, "timerDurationMs");
    }
    if (quest->timerTimeLeftMs.has_value()) {
        lua_pushnumber(L, static_cast<lua_Number>(*quest->timerTimeLeftMs));
        lua_setfield(L, -2, "timerTimeLeftMs");
    }
    lua_newtable(L);
    for (std::size_t at = 0; at < quest->objectives.size(); ++at) {
        pushQuestObjectiveId(L, *which, at);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "objectives");
    return 1;
}

int avatarGetQuestObjectiveInfo(lua_State* L) {
    const std::optional<QuestObjectiveRef> ref = objectIdQuestObjectiveAt(L, 1);
    const FixtureQuest* const quest = ref.has_value() ? questsOf(L).at(ref->quest) : nullptr;
    const FixtureQuestObjective* const objective =
        quest == nullptr ? nullptr : atOrNull(quest->objectives, ref->objective);
    if (objective == nullptr || quest->offered || quest->completed) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    pushQuestId(L, ref->quest);
    lua_setfield(L, -2, "questId");
    pushQuestObjectiveId(L, ref->quest, ref->objective);
    lua_setfield(L, -2, "id");
    pushWString(L, objective->name);
    lua_setfield(L, -2, "name");
    pushWString(L, objective->description);
    lua_setfield(L, -2, "description");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"progress", objective->progress}, {"required", objective->required}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isInternal", objective->internal},
             {"showCounterValue", objective->showCounterValue},
             {"alwaysShowMarker", objective->alwaysShowMarker}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    lua_getglobal(L, enumName(kQuestCountNames, objective->type));
    lua_setfield(L, -2, "type");
    // "items / dressSlots": an objective in this world counts creatures, not
    // carried things and not worn ones, so both are empty rather than absent --
    // every caller walks them.
    for (const char* const key : {"items", "dressSlots"}) {
        lua_newtable(L);
        lua_setfield(L, -2, key);
    }
    pushQuestLocations(L, objective->locations);
    lua_setfield(L, -2, "locations");
    return 1;
}

int avatarGetQuestReward(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    if (!which.has_value() || questsOf(L).at(*which) == nullptr)
        return 0;
    pushQuestReward(L, *which);
    return 1;
}

} // namespace

void pushQuestReward(lua_State* L, std::size_t which) {
    const FixtureQuest* const quest = worldOf(L).quests().at(which);
    if (quest == nullptr) {
        lua_pushnil(L);
        return;
    }
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(quest->rewardMoney));
    lua_setfield(L, -2, "money");
    lua_pushnumber(L, static_cast<lua_Number>(quest->rewardExperience));
    lua_setfield(L, -2, "experience");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"loyalty", quest->rewardLoyalty},
             {"authority", quest->rewardAuthority},
             {"mandatoryItemsCount", 0},
             {"selectableItemsCount", 0}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const char* const key : {"mandatoryItems", "selectableItems", "alternativeItems",
                                  "reputations", "currencies", "unlocks"}) {
        lua_newtable(L);
        lua_setfield(L, -2, key);
    }
}

namespace {

int avatarIsQuestFinished(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    const FixtureQuest* const quest = which.has_value() ? questsOf(L).at(*which) : nullptr;
    lua_pushboolean(L, quest != nullptr && quest->state == QuestState::Completed ? 1 : 0);
    return 1;
}

// "number (int) - текущее количество заданий" AND "number (int) - максимальное":
// two returns, not a table. A caller writes `local held, max = ...`.
int avatarGetQuestsLimit(lua_State* L) {
    // "текущее количество заданий" is what the BOOK holds: a quest an NPC is
    // offering and one finished long ago are in the world's list and count
    // against nothing.
    const QuestWorld& quests = questsOf(L);
    int held = 0;
    for (std::size_t which = 0; which < quests.count(); ++which)
        if (!quests.at(which)->offered && !quests.at(which)->completed)
            ++held;
    lua_pushinteger(L, held);
    lua_pushinteger(L, QuestWorld::kQuestLimit);
    return 2;
}

int avatarGetCurrentQuest(lua_State* L) {
    const std::optional<std::size_t> which = questsOf(L).current();
    if (!which.has_value())
        return 0;
    pushQuestId(L, *which);
    return 1;
}

int avatarSetCurrentQuest(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    // nil is a real argument here: it means "stop tracking".
    if (!which.has_value() && !lua_isnoneornil(L, 1))
        return 0;
    if (questsOf(L).track(which))
        worldOf(L).announceCurrentQuest();
    return 0;
}

void announceQuestId(WorldHost& world, const char* event, const FixtureQuest& quest) {
    world.fireEvent(
        event, EventPayload{}.set("questId", ResourceRef{.kind = ResourceKind::Quest,
                                                         .info = &questResource(world, quest)}));
}

// QuestWorld::accept rejects an existing quest or an offer beyond the book limit.
void announceQuestRefusal(WorldHost& world, const FixtureQuest& quest) {
    const auto reason = quest.completed  ? QStringLiteral("ACCEPT_ERROR_QUEST_IS_FINISHED")
                        : !quest.offered ? QStringLiteral("ACCEPT_ERROR_QUEST_IS_STARTED")
                                         : QStringLiteral("ACCEPT_ERROR_TOO_MANY_ACTIVE_QUESTS");
    world.fireEvent("EVENT_QUEST_ACCEPT_ERROR",
                    EventPayload{}.set("result", ConstantRef{.name = reason}));
    if (reason == QStringLiteral("ACCEPT_ERROR_TOO_MANY_ACTIVE_QUESTS"))
        announceQuestId(world, "EVENT_QUEST_START_FAILED_LOG_FULL", quest);
}

int avatarDiscardQuest(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    if (!which.has_value())
        return 0;
    auto& world = worldOf(L);
    const auto previous = world.quests().current();
    if (world.quests().discard(*which)) {
        if (previous != world.quests().current())
            world.announceCurrentQuest();
        world.fireEvent("EVENT_QUEST_DISCARDED",
                        EventPayload{}.set("name", Wide{.text = world.quests().at(*which)->name}));
        world.announceQuestBook();
    }
    return 0;
}


// ---- the three lists a quest can be in BESIDE the book ----------------------
//
// One an NPC is offering, one an NPC will take back, one the avatar finished
// long ago. A quest can be in the book AND returnable at once, which is why
// they are flags on the quest rather than a state.

enum class QuestList2 : std::uint8_t { Offered, Returnable, Completed, FromItem };

template <QuestList2 Which>
int avatarQuestList(lua_State* L) {
    const QuestWorld& book = worldOf(L).quests();
    // The item form asks a THING for its quests, so it needs one first; the
    // other three forms never look at argument 1. An id that names no item is
    // answered with the empty table, which is what the client answers.
    const std::optional<ItemId> item =
        Which == QuestList2::FromItem ? objectIdItemAt(L, 1) : std::nullopt;
    const FixtureItem* const held = item.has_value() ? worldOf(L).items().find(*item) : nullptr;
    if (Which == QuestList2::FromItem && held == nullptr) {
        lua_newtable(L);
        return 1;
    }
    const QString fromItem = held != nullptr ? held->sysName : QString();
    lua_newtable(L);
    int at = 1; // "индексирован с 1"
    for (std::size_t quest = 0; quest < book.count(); ++quest) {
        const FixtureQuest& one = *book.at(quest);
        const bool wanted = Which == QuestList2::Offered      ? one.offered && one.fromItem.isEmpty()
                            : Which == QuestList2::Returnable ? one.returnable
                            : Which == QuestList2::Completed  ? one.completed
                                                              : one.fromItem == fromItem;
        if (!wanted)
            continue;
        pushQuestId(L, quest);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "Нельзя получить задание у NPC, не являющегося текущей целью. Вызывать можно
// только после RequestInteractions" -- both conditions, and both are refusals
// rather than something that quietly works anyway.
int avatarAcceptQuest(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    if (!which.has_value() || !worldOf(L).npc().interactionsKnown())
        return 0;
    auto& world = worldOf(L);
    const auto& quest = *world.quests().at(*which);
    if (!world.quests().accept(*which)) {
        announceQuestRefusal(world, quest);
        return 0;
    }
    announceQuestId(world, "EVENT_QUEST_RECEIVED", quest);
    world.announceQuestBook();
    return 0;
}

// "Попытка сдать задание юнита, который является текущей целью" -- and
// "rewardId: ObjectId" is documented as an argument that may be nil, which the
// card's own example passes.
int avatarReturnQuest(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    if (!which.has_value() || !worldOf(L).npc().interactionsKnown())
        return 0;
    auto& world = worldOf(L);
    const auto previous = world.quests().current();
    if (!world.quests().returnQuest(*which))
        return 0;
    if (previous != world.quests().current())
        world.announceCurrentQuest();
    announceQuestId(world, "EVENT_QUEST_COMPLETED", *world.quests().at(*which));
    world.announceQuestBook();
    return 0;
}

// ---- sharing ----------------------------------------------------------------

// "Задание должно быть разделяемым" -- a quest nobody may share is not shared.
int avatarShareQuest(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    const FixtureQuest* const quest =
        which.has_value() ? worldOf(L).quests().at(*which) : nullptr;
    if (quest == nullptr || !quest->shared)
        return 0;
    worldOf(L).announceQuest("EVENT_QUEST_SHARE_INVITATION_ADDED");
    return 0;
}

int avatarGetQuestShareInvitations(lua_State* L) {
    const QuestWorld& book = worldOf(L).quests();
    lua_newtable(L);
    int at = 1;
    for (const auto& [share, one] : std::views::enumerate(book.shares())) {
        if (one.answered)
            continue;
        const std::optional<std::size_t> quest = book.named(one.quest);
        if (!quest.has_value())
            continue;
        lua_newtable(L);
        pushQuestListId(L, QuestList::Share, static_cast<std::size_t>(share));
        lua_setfield(L, -2, "shareId");
        pushQuestId(L, *quest);
        lua_setfield(L, -2, "questId");
        pushWString(L, one.sharer);
        lua_setfield(L, -2, "sharerName");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

enum class Answer : std::uint8_t { Accept, Decline };

template <Answer Which>
int avatarAnswerShareQuest(lua_State* L) {
    const std::optional<std::size_t> share = objectIdQuestListAt(L, 1, QuestList::Share);
    auto& world = worldOf(L);
    if (!share || *share >= world.quests().shares().size())
        return 0;
    const auto& invitation = world.quests().shares().at(*share);
    if (invitation.answered)
        return 0;
    const auto id = world.quests().named(invitation.quest);
    const auto* quest = id ? world.quests().at(*id) : nullptr;
    if (!world.quests().answerShare(*share, Which == Answer::Accept)) {
        if (quest != nullptr)
            announceQuestRefusal(world, *quest);
        return 0;
    }
    EventPayload result;
    result.set("questName", Wide{.text = quest ? quest->name : invitation.quest})
        .set("sharerName", Wide{.text = invitation.sharer})
        .set("result", ConstantRef{.name = Which == Answer::Accept
                                               ? QStringLiteral("QuestShareResult_Success")
                                               : QStringLiteral("QuestShareResult_Decline")});
    if (const auto sharer = world.roster().uniqueUnitNamed(invitation.sharer))
        result.set("sharerId", ObjectRef{.unit = *sharer});
    world.announceQuest("EVENT_QUEST_SHARE_INVITATION_REMOVED");
    world.fireEvent("EVENT_QUEST_SHARE_INVITATION_RESULT", result);
    if constexpr (Which == Answer::Accept) {
        if (quest != nullptr)
            announceQuestId(world, "EVENT_QUEST_RECEIVED", *quest);
        world.announceQuestBook();
    }
    return 0;
}

// ---- finding the next one ---------------------------------------------------

// "false, если клиент находится в состоянии ожидания ответа от сервера на
// аналогичный запрос; иначе true" -- so asking twice in a row answers false,
// and the real answer comes as an event either way.
int avatarFindNextQuest(lua_State* L) {
    const bool asked = worldOf(L).askForNextQuest();
    lua_pushboolean(L, asked ? 1 : 0);
    if (asked)
        worldOf(L).announceQuest("EVENT_QUEST_FIND_NEXT_RESULT");
    return 1;
}

// "В ответ придет сообщение EVENT_ITEM_QUESTS_RECEIVED".
int avatarRequestQuestsForItem(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    if (!id)
        return 0;
    auto& world = worldOf(L);
    const auto where = world.items().placementOf(*id);
    if (where && where->slot)
        world.fireEvent("EVENT_ITEM_QUESTS_RECEIVED", EventPayload{}
                                                          .set("itemId", ItemObjectRef{.item = *id})
                                                          .set("slot", std::int64_t{*where->slot}));
    return 0;
}

int avatarIsQuestAutoNavigationAllowed(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    const FixtureQuest* const quest =
        which.has_value() ? worldOf(L).quests().at(*which) : nullptr;
    lua_pushboolean(L, quest != nullptr && quest->autoNavigation ? 1 : 0);
    return 1;
}

int avatarGetQuestImage(lua_State* L) {
    const std::optional<std::size_t> which = questArgument(L, 1);
    const FixtureQuest* const quest =
        which.has_value() ? worldOf(L).quests().at(*which) : nullptr;
    if (quest == nullptr || quest->imageSysName.isEmpty())
        return 0;
    pushTextureId(L, nullptr, quest->imageSysName.toStdString());
    return 1;
}

// ---- the world secrets ------------------------------------------------------

[[nodiscard]] const FixtureSecret* secretAt(lua_State* L, int at) {
    const std::optional<std::size_t> which = objectIdQuestListAt(L, at, QuestList::Secret);
    const std::vector<FixtureSecret>& secrets = worldOf(L).quests().secrets();
    return which.has_value() ? atOrNull(secrets, *which) : nullptr;
}

int avatarGetSecrets(lua_State* L) {
    const std::vector<FixtureSecret>& secrets = worldOf(L).quests().secrets();
    lua_newtable(L);
    for (std::size_t at = 0; at < secrets.size(); ++at) {
        pushQuestListId(L, QuestList::Secret, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int avatarGetSecretInfo(lua_State* L) {
    const std::optional<std::size_t> which = objectIdQuestListAt(L, 1, QuestList::Secret);
    const FixtureSecret* const secret = secretAt(L, 1);
    if (secret == nullptr)
        return 0;
    lua_newtable(L);
    pushQuestListId(L, QuestList::Secret, *which);
    lua_setfield(L, -2, "id");
    if (const std::optional<std::size_t> quest = worldOf(L).quests().named(secret->quest))
        pushQuestId(L, *quest);
    else
        pushResourceId(L, ResourceKind::Quest,
                       worldOf(L).resources().intern(
                           ResourceKind::Quest, secret->quest,
                           ResourceInfo{.name = secret->quest, .sysName = secret->quest}));
    lua_setfield(L, -2, "questId");
    // "closed: true, если ВСЕ компоненты завершены" -- derived, so a fixture
    // cannot describe a secret that is closed with a line still open.
    bool closed = !secret->components.empty();
    for (const FixtureSecretComponent& component : secret->components)
        closed = closed && component.closed;
    lua_pushboolean(L, closed ? 1 : 0);
    lua_setfield(L, -2, "closed");
    lua_pushboolean(L, secret->finished ? 1 : 0);
    lua_setfield(L, -2, "finished");
    lua_pushinteger(L, secret->level);
    lua_setfield(L, -2, "level");
    if (!secret->imageSysName.isEmpty()) {
        pushTextureId(L, nullptr, secret->imageSysName.toStdString());
        lua_setfield(L, -2, "image");
    }
    return 1;
}

int avatarGetSecretComponents(lua_State* L) {
    const FixtureSecret* const secret = secretAt(L, 1);
    lua_newtable(L);
    if (secret == nullptr)
        return 1;
    for (const auto& [at, component] : std::views::enumerate(secret->components)) {
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
                 {"opened", component.opened}, {"closed", component.closed}}) {
            lua_pushboolean(L, value ? 1 : 0);
            lua_setfield(L, -2, key);
        }
        // "text: WString or nil - текст компоненты, ЕСЛИ ОНА РАСКРЫТА".
        if (component.closed && !component.text.isEmpty()) {
            pushWString(L, component.text);
            lua_setfield(L, -2, "text");
        }
        lua_pushinteger(L, component.level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, static_cast<lua_Integer>(at));
        lua_setfield(L, -2, "index");
        lua_rawseti(L, -2,
                    static_cast<int>(at) + 1); // the field is zero-based, the sequence is not
    }
    return 1;
}

// The quest of one line of a secret: the one the avatar is on now, and the
// request for the next. The first ANSWERS, the second only asks.
enum class SecretStep : std::uint8_t { Current, Next };

template <SecretStep Step>
int avatarSecretComponentQuest(lua_State* L) {
    const auto* secret = secretAt(L, 1);
    if (const auto* resource = resourceIdAt(L, 1, ResourceKind::Quest)) {
        const auto& secrets = worldOf(L).quests().secrets();
        const auto match = std::ranges::find(secrets, resource->sysName, &FixtureSecret::quest);
        if (match != secrets.end())
            secret = &*match;
    }
    const FixtureSecretComponent* const component =
        secret == nullptr ? nullptr : atOrNull(secret->components, indexArgument(L, 2));
    if (component == nullptr)
        return 0;
    if constexpr (Step == SecretStep::Next) {
        if (worldOf(L).askForNextQuest())
            worldOf(L).announceQuest("EVENT_QUEST_FIND_NEXT_RESULT");
        return 0;
    }
    const std::optional<std::size_t> quest = worldOf(L).quests().named(component->currentQuest);
    if (!quest.has_value())
        return 0;
    pushQuestId(L, *quest);
    return 1;
}

} // namespace

void installQuestLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // The two enum families this world REPORTS, declared beside the world that
    // reports them -- the rule SEX_* was fixed by.
    const auto declareFamily = [&vm](const auto& names) {
        for (const auto& [at, name] : std::views::enumerate(names))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });
    };
    declareFamily(kQuestStateNames);
    declareFamily(kQuestCountNames);

    installLibrary(L, "avatar",
                   {{"GetQuestBook", avatarGetQuestBook},
                    {"GetQuestInfo", avatarGetQuestInfo},
                    {"GetQuestProgress", avatarGetQuestProgress},
                    {"GetQuestObjectiveInfo", avatarGetQuestObjectiveInfo},
                    {"GetQuestReward", avatarGetQuestReward},
                    {"IsQuestFinished", avatarIsQuestFinished},
                    {"GetQuestsLimit", avatarGetQuestsLimit},
                    {"GetCurrentQuest", avatarGetCurrentQuest},
                    {"SetCurrentQuest", avatarSetCurrentQuest},
                    {"DiscardQuest", avatarDiscardQuest},
                    {"GetAvailableQuests", avatarQuestList<QuestList2::Offered>},
                    {"GetAvailableItemQuests", avatarQuestList<QuestList2::FromItem>},
                    {"GetReturnableQuests", avatarQuestList<QuestList2::Returnable>},
                    {"GetQuestHistory", avatarQuestList<QuestList2::Completed>},
                    {"GetQuestShareInvitations", avatarGetQuestShareInvitations},
                    {"AcceptQuest", avatarAcceptQuest},
                    {"ReturnQuest", avatarReturnQuest},
                    {"ShareQuest", avatarShareQuest},
                    {"AcceptShareQuest", avatarAnswerShareQuest<Answer::Accept>},
                    {"DeclineShareQuest", avatarAnswerShareQuest<Answer::Decline>},
                    {"RequestQuestsForItem", avatarRequestQuestsForItem},
                    {"FindNextQuest", avatarFindNextQuest},
                    {"GetSecrets", avatarGetSecrets},
                    {"GetSecretInfo", avatarGetSecretInfo},
                    {"GetSecretComponents", avatarGetSecretComponents},
                    {"FindCurrentSecretComponentQuest",
                     avatarSecretComponentQuest<SecretStep::Current>},
                    {"FindNextSecretComponentQuest",
                     avatarSecretComponentQuest<SecretStep::Next>},
                    {"GetQuestImage", avatarGetQuestImage},
                    {"IsQuestAutoNavigationAllowed", avatarIsQuestAutoNavigationAllowed}});
    static constexpr std::array results{
        "QuestShareResult_Success", "QuestShareResult_NoQuest",     "QuestShareResult_NoInvite",
        "QuestShareResult_Decline", "QuestShareResult_QuestFailed", "QuestShareResult_NotPossible",
        "QuestShareResult_Cancel"};
    for (const auto& [at, name] : std::views::enumerate(results))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    // Whoever reports a constant declares it.
    for (const auto& [at, name] : std::views::enumerate(kFindNextQuestModeNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
}

} // namespace aoui::emu
