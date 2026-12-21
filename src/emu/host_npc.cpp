#include "emu/host_npc.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <QString>
#include <QStringList>
#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_push.h"
#include "emu/host_quests.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_quests.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] NpcWorld& npcOf(lua_State* L) { return worldOf(L).npc(); }

void pushNpcResource(lua_State* L, ResourceKind kind, const QString& sysName) {
    pushResourceId(L, kind,
                   worldOf(L).resources().intern(
                       kind, sysName, ResourceInfo{.name = sysName, .sysName = sysName}));
}

void pushItemObject(lua_State* L, ItemId item) {
    pushObjectId(L, ObjectSubject{ItemRef{.item = item}});
}

// The interactive object an ObjectId names, or null. An id that names a
// creature the fixture never described as an interactor answers nothing: not
// everything alive has a conversation.
[[nodiscard]] const FixtureInteractor* interactorAt(lua_State* L, int at) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, at);
    const WorldRoster::UnitSlot* const slot =
        unit.has_value() ? worldOf(L).roster().find(*unit) : nullptr;
    if (!slot || (worldOf(L).death().inRealm() && unit != worldOf(L).soulMaster()))
        return nullptr;
    const NpcWorld& npc = npcOf(L);
    const std::optional<std::size_t> which = npc.interactorNamed(slot->unit.name);
    return which.has_value() ? atOrNull(npc.interactors(), *which) : nullptr;
}

// ---- what an interactive object offers -------------------------------------

// "table or nil - если нет ошибки, то таблица с полями" -- one flat record that
// says at once what every service button on the screen should do. Written once
// and answered by BOTH object.GetInteractorInfo (about a thing over there) and
// avatar.GetInteractorInfo (about the one being talked to): "возвращаемая
// информация такая же".
void pushInteractorInfo(lua_State* L, const FixtureInteractor& npc, SlotId unit) {
    lua_newtable(L);
    pushObjectId(L, unit);
    lua_setfield(L, -2, "interactorId");
    lua_pushinteger(L, static_cast<lua_Integer>(std::to_underlying(npc.vendorType)));
    lua_setfield(L, -2, "vendorType");
    // "hasInteraction: boolean - ИТОГОВЫЙ результат, есть ли у объекта
    // какое-либо взаимодействие из вышеперечисленных" -- computed, never
    // written by a fixture, because a fixture that disagreed with its own
    // flags would be a record the client cannot produce.
    bool any = npc.vendorType != VendorType::NoVendor || !npc.extended.isEmpty();
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"isVendor", npc.isVendor},
             {"isRawVendor", npc.isRawVendor},
             {"isReputationVendor", npc.isReputationVendor},
             {"isQuestGiver", npc.isQuestGiver},
             {"isSecretFinisher", npc.isSecretFinisher},
             {"isTrainer", npc.isTrainer},
             {"isMailBox", npc.isMailBox},
             {"isAuction", npc.isAuction},
             {"isTeleportMaster", npc.isTeleportMaster},
             {"isRemortMaster", npc.isRemortMaster},
             {"isDepositeBoxAccessor", npc.isDepositeBoxAccessor},
             {"isBestiary", npc.isBestiary},
             {"isCurrencyExchanger", npc.isCurrencyExchanger},
             {"isChangeRoomMaster", npc.isChangeRoomMaster},
             {"isBattlegroundControlpoint", npc.isBattlegroundControlpoint},
             {"isRewardsExchange", npc.isRewardsExchange},
             {"canTakeRestedExp", npc.canTakeRestedExp},
             {"hasCues", !npc.cues.empty()}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
        any = any || value;
    }
    // "extended: table of bool - ИНДЕКСИРОВАННЫЕ ПО ЗНАЧЕНИЮ enum-a
    // INTERACTION_... дополнительные признаки" -- keyed by the constant, so the
    // key is the number and not the name.
    lua_newtable(L);
    for (const auto& [at, interaction] : std::views::enumerate(kInteractionNames)) {
        lua_pushinteger(L, static_cast<lua_Integer>(at));
        lua_pushboolean(L, npc.extended.contains(QString::fromLatin1(interaction)) ? 1 : 0);
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "extended");
    if (!npc.auctions.isEmpty()) {
        lua_newtable(L);
        int index = 0;
        for (const auto& name : npc.auctions) {
            pushNpcResource(L, ResourceKind::Auction, name);
            lua_rawseti(L, -2, ++index);
        }
        lua_setfield(L, -2, "auctions");
    }
    lua_pushboolean(L, any ? 1 : 0);
    lua_setfield(L, -2, "hasInteraction");
}

int objectGetInteractorInfo(lua_State* L) {
    const FixtureInteractor* const npc = interactorAt(L, 1);
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    if (npc == nullptr || !unit.has_value())
        return 0;
    pushInteractorInfo(L, *npc, *unit);
    return 1;
}

int objectIsInteractable(lua_State* L) {
    const auto id = objectIdUnitAt(L, 1);
    lua_pushboolean(L, id && interactorAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

int objectIsVendor(lua_State* L) {
    const FixtureInteractor* const npc = interactorAt(L, 1);
    lua_pushboolean(L, npc != nullptr && npc->isVendor ? 1 : 0);
    return 1;
}

// "таблица таблиц со списками квестов (для каждой категории свой список)" --
// four lists, each indexed from 0, and the whole record absent when the object
// is not a quest giver at all.
int objectGetInteractorQuests(lua_State* L) {
    const FixtureInteractor* const npc = interactorAt(L, 1);
    if (npc == nullptr)
        return 0;
    const QuestWorld& book = worldOf(L).quests();
    lua_newtable(L);
    for (const auto& [key, names] :
         std::initializer_list<std::pair<const char*, const QStringList*>>{
             {"readyToGive", &npc->readyToGive},
             {"readyToAccept", &npc->readyToAccept},
             {"soonToGive", &npc->soonToGive},
             {"soonToAccept", &npc->soonToAccept}}) {
        lua_newtable(L);
        int at = 0;
        for (const QString& name : *names) {
            std::optional<std::size_t> held;
            for (std::size_t quest = 0; quest < book.count(); ++quest)
                if (book.at(quest)->sysName == name)
                    held = quest;
            if (held.has_value())
                pushQuestId(L, *held);
            else
                pushNpcResource(L, ResourceKind::Quest, name);
            lua_rawseti(L, -2, at++);
        }
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- the conversation -------------------------------------------------------

[[nodiscard]] const WorldRoster::UnitSlot* interlocutorSlot(lua_State* L, const QString& name) {
    const auto& world = worldOf(L);
    const auto master = world.soulMaster();
    return world.death().inRealm() && master ? world.roster().find(*master) : unitNamed(L, name);
}

int avatarGetInterlocutor(lua_State* L) {
    const FixtureInteractor* const npc = npcOf(L).interlocutor();
    if (npc == nullptr)
        return 0;
    const WorldRoster::UnitSlot* const slot = interlocutorSlot(L, npc->name);
    if (slot == nullptr)
        return 0;
    pushObjectId(L, slot->id);
    return 1;
}

int avatarIsTalking(lua_State* L) {
    lua_pushboolean(L, npcOf(L).interlocutor() != nullptr ? 1 : 0);
    return 1;
}

int avatarGetInteractorInfo(lua_State* L) {
    const NpcWorld& npc = npcOf(L);
    const FixtureInteractor* const talking = npc.interlocutor();
    // "Возвращает информацию по собеседнику, ЕСЛИ ОН ЕСТЬ" -- and only once the
    // conversation has actually been asked about.
    if (talking == nullptr || !npc.interactionsKnown())
        return 0;
    const WorldRoster::UnitSlot* const slot = interlocutorSlot(L, talking->name);
    if (slot == nullptr)
        return 0;
    pushInteractorInfo(L, *talking, slot->id);
    return 1;
}

int avatarStartInteract(lua_State* L) {
    const std::optional<SlotId> unit = objectIdUnitAt(L, 1);
    if (!unit.has_value())
        return luaL_error(L, "avatar.StartInteract: unitId must be an ObjectId");
    const WorldRoster::UnitSlot* const slot = worldOf(L).roster().find(*unit);
    if (slot && !slot->unit.dead &&
        (!worldOf(L).death().inRealm() || unit == worldOf(L).soulMaster()))
        // The Lua API signals success by event only.
        static_cast<void>(worldOf(L).startTalking(slot->unit.name));
    return 0;
}

int avatarStopInteract(lua_State* L) {
    worldOf(L).stopTalking();
    return 0;
}

// "Попытка начала разговора с собеседником (спросить список заданий, торговец
// ли он и т.п.)" -- which is what makes the record and the lines readable.
int avatarRequestInteractions(lua_State* L) {
    if (npcOf(L).requestInteractions())
        worldOf(L).announceTalk("EVENT_INTERACTION_STARTED");
    return 0;
}

// One line of dialogue, as both readers answer it.
void pushCue(lua_State* L, const FixtureCue& line) {
    lua_newtable(L);
    pushWString(L, line.name);
    lua_setfield(L, -2, "name");
    pushWString(L, line.text);
    lua_setfield(L, -2, "text");
    lua_pushboolean(L, line.isSpecial ? 1 : 0);
    lua_setfield(L, -2, "isSpecial");
    // "data: table of CueData - индексированный с 0 список".
    lua_newtable(L);
    for (const auto& [at, element] : std::views::enumerate(line.data)) {
        lua_newtable(L);
        if (!element.alias.isEmpty()) {
            pushLuaText(L, element.alias);
            lua_setfield(L, -2, "alias");
        }
        for (const auto& [key, texture] :
             std::initializer_list<std::pair<const char*, const QString*>>{
                 {"image", &element.imageSysName},
                 {"titlePicture", &element.titlePictureSysName}}) {
            if (texture->isEmpty())
                continue;
            pushTextureId(L, nullptr, texture->toStdString());
            lua_setfield(L, -2, key);
        }
        // The mutually exclusive four: exactly one is written, and which one is
        // what the sum in the world already decided.
        std::visit(
            [L](const auto& wants) {
                using Held = std::decay_t<decltype(wants)>;
                if constexpr (std::is_same_v<Held, CueMoney>) {
                    lua_pushinteger(L, wants.amount);
                    lua_setfield(L, -2, "money");
                } else if constexpr (std::is_same_v<Held, CueNumber>) {
                    lua_pushinteger(L, wants.value);
                    lua_setfield(L, -2, "number");
                } else if constexpr (std::is_same_v<Held, CueItemWanted>) {
                    pushItemObject(L, wants.item);
                    lua_setfield(L, -2, "itemId");
                } else if constexpr (std::is_same_v<Held, CueText>) {
                    pushWString(L, wants.text);
                    lua_setfield(L, -2, "string");
                }
            },
            element.wants);
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "data");
}

int avatarGetInteractorCue(lua_State* L) {
    const FixtureCue* const line = npcOf(L).cue();
    if (line == nullptr)
        return 0;
    pushCue(L, *line);
    return 1;
}

// "список реплик, приходящих ПОСЛЕ соответствующего ответа по индексу от 0" --
// so each entry is the NEXT line, not the answer's own text. That is what makes
// a conversation a graph rather than a tree of strings.
int avatarGetInteractorNextCues(lua_State* L) {
    const NpcWorld& npc = npcOf(L);
    const FixtureCue* const line = npc.cue();
    lua_newtable(L);
    if (line == nullptr)
        return 1;
    const std::vector<FixtureCue>& all = npc.interlocutor()->cues;
    int at = 0;
    for (const std::size_t answer : line->answers) {
        const FixtureCue* const next = atOrNull(all, answer);
        if (next == nullptr)
            continue;
        pushCue(L, *next);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int avatarSelectInteractorCue(lua_State* L) {
    if (npcOf(L).selectCue(indexArgument(L, 1)))
        worldOf(L).announceTalk("EVENT_INTERACTION_STARTED");
    return 0;
}

int avatarReturnToStartCue(lua_State* L) {
    if (npcOf(L).returnToStartCue())
        worldOf(L).announceTalk("EVENT_INTERACTION_STARTED");
    return 0;
}

int avatarHasInteractorCue(lua_State* L) {
    lua_pushboolean(L, npcOf(L).cue() != nullptr ? 1 : 0);
    return 1;
}

int avatarIsInteractorRootCue(lua_State* L) {
    const NpcWorld& npc = npcOf(L);
    lua_pushboolean(L, npc.cue() != nullptr && npc.cueIndex() == 0 ? 1 : 0);
    return 1;
}

// The three questions about the one being talked to. Each answers false when
// nobody is, which is not the same as an interlocutor that is not one.
template <bool FixtureInteractor::* Field>
int avatarInteractorIs(lua_State* L) {
    const FixtureInteractor* const npc = npcOf(L).interlocutor();
    lua_pushboolean(L, npc != nullptr && npc->*Field ? 1 : 0);
    return 1;
}

int avatarHasInteractorQuest(lua_State* L) {
    const FixtureInteractor* const npc = npcOf(L).interlocutor();
    lua_pushboolean(L, npc != nullptr &&
                               (!npc->readyToGive.isEmpty() || !npc->readyToAccept.isEmpty())
                           ? 1
                           : 0);
    return 1;
}

// ---- the shop ---------------------------------------------------------------

int avatarRequestVendor(lua_State* L) {
    // A non-vendor produces no event.
    static_cast<void>(worldOf(L).selectService(NpcService::Vendor));
    return 0;
}

// One ware, as all three shelf readers answer it. The buyback pile is
// documented with a SHORTER record -- no second-hand flag, no requirements --
// so it is written by the same walker and told which fields it may write.
enum class ShelfShape : std::uint8_t { OnSale, Buyback };

template <ShelfShape Shape>
void pushWare(lua_State* L, const FixtureVendorItem& ware, bool secondhand) {
    lua_newtable(L);
    pushItemObject(L, ware.item);
    lua_setfield(L, -2, "id");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"quantity", ware.quantity}, {"counter", ware.counter}, {"price", ware.price}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushboolean(L, ware.bound ? 1 : 0);
    lua_setfield(L, -2, "isBound");
    if constexpr (Shape == ShelfShape::Buyback)
        return;
    lua_pushboolean(L, secondhand ? 1 : 0);
    lua_setfield(L, -2, "isSecondhand");
    // The three "or nil" lists. An empty one is absent rather than empty: the
    // card says "nil если нет информации", and a shelf with no requirement has
    // none rather than an empty list of them.
    if (!ware.requiredUnlocks.isEmpty()) {
        lua_newtable(L);
        for (const auto& [at, unlock] : std::views::enumerate(ware.requiredUnlocks)) {
            pushNpcResource(L, ResourceKind::Unlock, unlock);
            lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексация с 1"
        }
        lua_setfield(L, -2, "requiredUnlocks");
    }
    if (!ware.requiredAchievements.empty()) {
        lua_newtable(L);
        for (const auto& [at, required] : std::views::enumerate(ware.requiredAchievements)) {
            const auto& [rule, points] = required;
            lua_newtable(L);
            pushNpcResource(L, ResourceKind::Rule, rule);
            lua_setfield(L, -2, "ruleId");
            lua_pushinteger(L, points);
            lua_setfield(L, -2, "achievement");
            lua_rawseti(L, -2, static_cast<int>(at) + 1);
        }
        lua_setfield(L, -2, "requiredAchievements");
    }
    if (!ware.alternativePrices.empty()) {
        lua_newtable(L);
        for (const auto& [at, price] : std::views::enumerate(ware.alternativePrices)) {
            const auto& [currency, value] = price;
            lua_newtable(L);
            pushNpcResource(L, ResourceKind::Currency, currency);
            lua_setfield(L, -2, "currencyId");
            lua_pushinteger(L, value);
            lua_setfield(L, -2, "value");
            lua_rawseti(L, -2, static_cast<int>(at)); // "индексируется от 0"
        }
        lua_setfield(L, -2, "alternativePrices");
    }
}

template <NpcWorld::Shelf Which>
int avatarGetShelf(lua_State* L) {
    const std::vector<FixtureVendorItem>* const shelved = npcOf(L).shelf(Which);
    lua_newtable(L);
    if (shelved == nullptr)
        return 1;
    for (const auto& [at, ware] : std::views::enumerate(*shelved)) {
        if constexpr (Which == NpcWorld::Shelf::Buyback)
            pushWare<ShelfShape::Buyback>(L, ware, false);
        else
            pushWare<ShelfShape::OnSale>(L, ware, Which == NpcWorld::Shelf::Secondhand);
        lua_rawseti(L, -2, static_cast<int>(at)); // walked with GetTableSize from 0
    }
    return 1;
}

// Which shelf holds the ware this ObjectId names, and where on it. The id is an
// ITEM id -- the card's example feeds it straight to GetItemInfo -- so buying
// starts by finding it again.
struct FoundWare {
    NpcWorld::Shelf shelf = NpcWorld::Shelf::Stock;
    std::size_t entry = 0;
    bool found = false;
};

[[nodiscard]] FoundWare wareAt(lua_State* L, int at) {
    const std::optional<ItemId> item = objectIdItemAt(L, at);
    if (!item.has_value())
        return {};
    const NpcWorld& npc = npcOf(L);
    for (const NpcWorld::Shelf which : {NpcWorld::Shelf::Stock, NpcWorld::Shelf::Secondhand,
                                        NpcWorld::Shelf::Buyback}) {
        const std::vector<FixtureVendorItem>* const shelved = npc.shelf(which);
        if (shelved == nullptr)
            continue;
        for (const auto& [entry, ware] : std::views::enumerate(*shelved))
            if (ware.item == *item)
                return {.shelf = which, .entry = static_cast<std::size_t>(entry), .found = true};
    }
    return {};
}

enum class BuyForm : std::uint8_t { Anywhere, ToSlot };

template <BuyForm Form>
int avatarBuy(lua_State* L) {
    const FoundWare ware = wareAt(L, 1);
    if (!ware.found)
        return 0;
    const auto slot = Form == BuyForm::ToSlot ? std::optional{indexArgument(L, 3)} : std::nullopt;
    // Lua observes the changed inventory and vendor list via events.
    static_cast<void>(worldOf(L).buyFromVendor(ware.shelf, ware.entry, indexArgument(L, 2), slot));
    return 0;
}

// ---- the teleport master ----------------------------------------------------

// "locationId: ObjectId or TeleportMasterId or table" -- three shapes for one
// argument, and this world mints one of them: the object id the two list
// readers hand out.
[[nodiscard]] std::optional<std::size_t> locationAt(lua_State* L, int at) {
    return objectIdNpcAt(L, at, NpcList::Location);
}

int avatarGetTeleportLocationInfo(lua_State* L) {
    const std::optional<std::size_t> which = locationAt(L, 1);
    const NpcWorld& npc = npcOf(L);
    const FixtureTeleportLocation* const location =
        which.has_value() ? atOrNull(npc.locations(), *which) : nullptr;
    if (location == nullptr)
        return 0;
    lua_newtable(L);
    pushNpcId(L, NpcList::Location, *which);
    lua_setfield(L, -2, "id");
    pushWString(L, location->name);
    lua_setfield(L, -2, "name");
    lua_pushboolean(L, location->highPriority ? 1 : 0);
    lua_setfield(L, -2, "isHighPriority");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"minLevel", location->minLevel}, {"maxLevel", location->maxLevel}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int avatarIsTeleportLocationValid(lua_State* L) {
    const std::optional<std::size_t> which = locationAt(L, 1);
    lua_pushboolean(L, which.has_value() && *which < npcOf(L).locations().size() ? 1 : 0);
    return 1;
}

// The avatar's own list, and the one the master in front of it offers. Two
// lists and not one: "известных ГЛАВНОМУ ИГРОКУ" is what it has unlocked,
// where the master's is what it can be sent to right now.
enum class LocationList : std::uint8_t { Known, OfferedHere };

template <LocationList Which>
int avatarGetTeleportLocations(lua_State* L) {
    const NpcWorld& npc = npcOf(L);
    const FixtureInteractor* const master = npc.interlocutor();
    lua_newtable(L);
    if constexpr (Which == LocationList::OfferedHere)
        if (master == nullptr || !master->isTeleportMaster)
            return 1;
    const QStringList& names = Which == LocationList::Known ? npc.knownLocations()
                                                            : master->teleportLocations;
    int at = 0;
    for (const QString& name : names) {
        const std::optional<std::size_t> which = npc.locationNamed(name);
        if (!which.has_value())
            continue;
        pushNpcId(L, NpcList::Location, *which);
        lua_rawseti(L, -2, ++at);
    }
    return 1;
}

int avatarGetInteractorCurrentLocation(lua_State* L) {
    const NpcWorld& npc = npcOf(L);
    const FixtureInteractor* const master = npc.interlocutor();
    if (master == nullptr || !master->isTeleportMaster)
        return 0;
    const std::optional<std::size_t> which = npc.locationNamed(master->currentLocation);
    if (!which.has_value())
        return 0;
    pushNpcId(L, NpcList::Location, *which);
    return 1;
}

int avatarTeleportToLocation(lua_State* L) {
    const std::optional<std::size_t> which = locationAt(L, 1);
    if (!which.has_value() || !npcOf(L).teleportTo(*which))
        return 0;
    worldOf(L).announceTalk("EVENT_AVATAR_ZONE_CHANGED");
    return 0;
}

int avatarTeleportOfferReply(lua_State* L) {
    static_cast<void>(npcOf(L).replyToTeleportOffer(lua_toboolean(L, 1) != 0));
    return 0;
}

// ---- the offers the store pushes --------------------------------------------

// "table or nil: -- список предложений индексированный с 1 или nil если
// предложений нет" -- so an empty list is a nil, not an empty table.
int avatarGetTargetSales(lua_State* L) {
    const std::vector<FixtureTargetSale>& sales = npcOf(L).sales();
    lua_newtable(L);
    int shown = 0;
    for (const auto& [at, sale] : std::views::enumerate(sales)) {
        if (sale.rejected)
            continue;
        lua_newtable(L);
        pushNpcId(L, NpcList::Sale, static_cast<std::size_t>(at));
        lua_setfield(L, -2, "id");
        for (const auto& [key, name] :
             std::initializer_list<std::pair<const char*, const QString*>>{
                 {"item", &sale.item}, {"alternativeItem", &sale.alternativeItem}}) {
            if (name->isEmpty())
                continue;
            pushNpcResource(L, ResourceKind::Item, *name);
            lua_setfield(L, -2, key);
        }
        pushWString(L, sale.text);
        lua_setfield(L, -2, "text");
        pushLuaText(L, sale.tag);
        lua_setfield(L, -2, "tag");
        pushFullDateTime(L, sale.endTimeMs);
        lua_setfield(L, -2, "endTime");
        if (sale.amount.has_value()) {
            lua_newtable(L);
            lua_pushinteger(L, sale.amount->first);
            lua_setfield(L, -2, "min");
            lua_pushinteger(L, sale.amount->second);
            lua_setfield(L, -2, "max");
            lua_setfield(L, -2, "amount");
        }
        lua_rawseti(L, -2, ++shown);
    }
    if (shown == 0) {
        lua_pop(L, 1);
        return 0; // "nil если предложений нет" -- an empty list is not a list
    }
    return 1;
}

int avatarRejectTargetSale(lua_State* L) {
    const std::optional<std::size_t> which = objectIdNpcAt(L, 1, NpcList::Sale);
    if (which.has_value() && npcOf(L).rejectSale(*which))
        worldOf(L).announceTalk("EVENT_TARGET_SALES_CHANGED");
    return 0;
}

using enum ItemContainer;

} // namespace

bool WorldHost::canBuy(const FixtureVendorItem& ware, int quantity) const {
    if (npc_.service() != NpcService::Vendor || quantity <= 0 || ware.price < 0 ||
        (ware.quantity != -1 && quantity > ware.quantity) ||
        (ware.price == 0 && !ware.alternativePrices.empty()) ||
        settings().money < static_cast<std::int64_t>(quantity) * ware.price)
        return false;
    const auto* item = items_.find(ware.item);
    if (!item || item->sysName.isEmpty() || item->stackLimit <= 0 || !item->enabled || item->locked)
        return false;
    for (const auto& unlock : ware.requiredUnlocks)
        if (!sheet_.unlockNamed(unlock))
            return false;
    for (const auto& [rule, points] : ware.requiredAchievements)
        if (rule.isEmpty() || points < 0 || sheet_.achievement(rule) < points)
            return false;
    return withinOwnershipLimit(items_, *item, quantity);
}

void WorldHost::announceTrade(std::int64_t amount) {
    const auto conversation = npc_.conversation();
    announceItems("EVENT_INVENTORY_CHANGED");
    if (amount != 0)
        announceMoney();
    if (conversation == npc_.conversation() && npc_.service() == NpcService::Vendor)
        announceTalk("EVENT_VENDOR_LIST_UPDATED");
}

bool WorldHost::buyFromVendor(NpcWorld::Shelf shelf, std::size_t entry, int quantity,
                              std::optional<int> slot) {
    const auto* stock = npc_.shelf(shelf);
    const auto* ware = stock ? atOrNull(*stock, entry) : nullptr;
    if (!ware || !canBuy(*ware, quantity))
        return false;
    auto item = *items_.find(ware->item);
    item.bound = item.bound || ware->bound;
    if (ware->counter >= 0)
        item.chargesCount = ware->counter;
    const auto plan = allocateInventory(items_, item, quantity, slot, {});
    const auto cost = static_cast<std::int64_t>(quantity) * ware->price;
    const auto id = ware->item;
    const bool restore = shelf == NpcWorld::Shelf::Buyback && quantity == ware->quantity;
    if (plan.empty() || !changeMoney(-cost))
        return false;
    if (!npc_.buy(shelf, entry, quantity)) {
        // Reversing the debit before firing any event restores the exact balance.
        static_cast<void>(changeMoney(cost));
        return false;
    }
    // A buyback may have erased its shelf row. Growing items_ may move
    // every item descriptor, so retain values and IDs only.
    for (const auto& part : plan) {
        if (const auto existing = items_.at(Inventory, part.slot)) {
            items_.find(*existing)->count += part.count;
        } else if (restore && part.count == quantity) {
            item.count = quantity;
            *items_.find(id) = item;
            items_.place(Inventory, part.slot, id);
        } else {
            item.count = part.count;
            items_.place(Inventory, part.slot, items_.addLoose(item));
        }
    }
    announceTrade(cost);
    return true;
}

bool WorldHost::sellToVendor(int slot) {
    if (npc_.service() != NpcService::Vendor || slot < 0 || slot >= items_.sizeOf(Inventory))
        return false;
    const auto id = items_.at(Inventory, slot);
    const auto* item = id ? items_.find(*id) : nullptr;
    if (!item || item->locked || !item->enabled || !item->tradable || item->bound || item->cursed ||
        item->sellPrice <= 0 || item->count <= 0)
        return false;
    const auto amount = static_cast<std::int64_t>(item->count) * item->sellPrice;
    if (!changeMoney(amount))
        return false;
    npc_.offerBuyback(*id, *item);
    items_.detach(*id);
    announceTrade(amount);
    return true;
}

void installNpcLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // Whoever reports a constant declares it. Both families are NUMERIC and
    // both are indexed into by addons -- `extended` is keyed by the
    // INTERACTION_ value itself.
    for (const auto& family : {std::span<const char* const>(kVendorTypeNames),
                               std::span<const char* const>(kInteractionNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });

    installLibrary(L, "object",
                   {{"GetInteractorInfo", objectGetInteractorInfo},
                    {"IsInteractable", objectIsInteractable},
                    {"GetInteractorQuests", objectGetInteractorQuests},
                    {"IsVendor", objectIsVendor}});

    installLibrary(
        L, "avatar",
        {{"GetInterlocutor", avatarGetInterlocutor},
         {"IsTalking", avatarIsTalking},
         {"StartInteract", avatarStartInteract},
         {"StopInteract", avatarStopInteract},
         {"RequestInteractions", avatarRequestInteractions},
         {"GetInteractorInfo", avatarGetInteractorInfo},
         {"GetInteractorCue", avatarGetInteractorCue},
         {"GetInteractorNextCues", avatarGetInteractorNextCues},
         {"SelectInteractorCue", avatarSelectInteractorCue},
         {"ReturnToStartCue", avatarReturnToStartCue},
         {"HasInteractorCue", avatarHasInteractorCue},
         {"HasInteractorQuest", avatarHasInteractorQuest},
         {"IsInteractorRootCue", avatarIsInteractorRootCue},
         {"IsInteractorTrainer", avatarInteractorIs<&FixtureInteractor::isTrainer>},
         {"IsInteractorVendor", avatarInteractorIs<&FixtureInteractor::isVendor>},
         {"RequestVendor", avatarRequestVendor},
         {"GetVendorList", avatarGetShelf<NpcWorld::Shelf::Stock>},
         {"GetSecondhandList", avatarGetShelf<NpcWorld::Shelf::Secondhand>},
         {"GetVendorBuyback", avatarGetShelf<NpcWorld::Shelf::Buyback>},
         {"Buy", avatarBuy<BuyForm::Anywhere>},
         {"BuyToSlot", avatarBuy<BuyForm::ToSlot>},
         {"GetTeleportLocations", avatarGetTeleportLocations<LocationList::Known>},
         {"GetInteractorTeleportLocations",
          avatarGetTeleportLocations<LocationList::OfferedHere>},
         {"GetInteractorCurrentLocation", avatarGetInteractorCurrentLocation},
         {"GetTeleportLocationInfo", avatarGetTeleportLocationInfo},
         {"IsTeleportLocationValid", avatarIsTeleportLocationValid},
         {"TeleportToLocation", avatarTeleportToLocation},
         {"TeleportOfferReply", avatarTeleportOfferReply},
         {"GetTargetSales", avatarGetTargetSales},
         {"RejectTargetSale", avatarRejectTargetSale}});
}

} // namespace aoui::emu
