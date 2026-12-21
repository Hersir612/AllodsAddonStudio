#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

#include <QScopedValueRollback>
#include <QString>

#include "emu/death_state.h"
#include "emu/event_bus.h"
#include "emu/event_payload.h"
#include "emu/input_journal.h"
#include "emu/personal_events.h"
#include "emu/resource_ids.h"
#include "emu/world_account.h"
#include "emu/world_battle.h"
#include "emu/world_catalogues.h"
#include "emu/world_chargen.h"
#include "emu/world_craft.h"
#include "emu/world_enchant.h"
#include "emu/world_fixture.h"
#include "emu/world_guild.h"
#include "emu/world_mentor.h"
#include "emu/world_mounts.h"
#include "emu/world_npc.h"
#include "emu/world_options.h"
#include "emu/world_order.h"
#include "emu/world_progress.h"
#include "emu/world_quests.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_rules.h"
#include "emu/world_services.h"
#include "emu/world_sheet.h"
#include "emu/world_ships.h"
#include "emu/world_social.h"

struct lua_State;

namespace aoui::emu {

class EventBus;
class LuaVm;
class WorldHost;

// The world host, as a Lua boundary function sees it: one per Lua state, found
// through the registry. Every host file needs it, so it is declared once here
// rather than copied into each of their anonymous namespaces.
[[nodiscard]] WorldHost& worldOf(lua_State* L);

// The creature the roster holds under this name, or null.
//
// Three domains want it -- a map track follows somebody, a mentorship subject is
// somebody, a battle participant is somebody -- and each of them names that
// somebody by NAME, because a fixture writes its lists independently of the ids
// the roster hands out at load.
[[nodiscard]] const WorldRoster::UnitSlot* unitNamed(lua_State* L, const QString& name);

// The creature a party call's `memberId` names.
//
// "memberId: WString / UniqueId / ObjectId" -- all three forms are in the docs
// and all three are in use across the corpus, so the resolver is ONE function
// and every group and raid call goes through it. Shared because host_party.cpp
// answers the other half of those libraries.
[[nodiscard]] const WorldRoster::UnitSlot* memberAt(lua_State* L, int at);

// The handful of world functions the emulator answers for real, over a fixture.
//
// Which ones: the ones addons cannot start without. Counting the calls across
// ModernUI, Universe and UniverseMeter puts object.IsExist / GetName /
// IsPlayer / IsDead / IsInCombat / GetHealthInfo, avatar.GetId / IsExist /
// GetTarget / GetUnitList, unit.GetLevel / GetClass / GetRace / GetSex and
// cartographer.GetCurrentZoneInfo at the top, and those are exactly the calls
// whose nil answer stops an addon on its first frame. Everything else stays on
// the API wall, which is the honest answer: the emulator has no model for it.
//
// The knobs below are what the editor's dock drives. Each one both changes the
// fixture and sends the event the client sends, because an addon reacts to the
// event, not to the change.
// The buses a world speaks to.
//
// One in an ordinary run. When several addons run together it is one per addon,
// because a world event reaches EVERY addon that is listening for it -- that is
// what makes them the same world rather than several worlds that happen to have
// been wound up the same way. The world fires through this and never holds a
// bus of its own, so "who hears this" is answered in one place.
class BusFanout {
public:
    explicit BusFanout(EventBus& first) : buses_{&first} {}

    // Idempotent: the world is built against its first addon's bus, and that
    // addon then joins the set like any other. Adding it twice would deliver
    // every world event to it twice.
    void add(EventBus& bus) {
        if (std::ranges::find(buses_, &bus) == buses_.end())
            buses_.push_back(&bus);
    }

    void fire(const std::string& event, const EventPayload& payload = EventPayload()) const {
        // Most events have no follow-up that depends on whether a listener ran.
        static_cast<void>(fireAndCheckDelivery(event, payload));
    }

    [[nodiscard]] bool fireAndCheckDelivery(const std::string& event,
                                            const EventPayload& payload) const {
        // The claim table controls generation, not which addon in this fan-out
        // happens to run before a handler gives back the world's last claim.
        const auto emission = buses_.front()->emissionFor(event, payload);
        bool received = false;
        for (EventBus* bus : buses_)
            received |= bus->dispatch(event, payload, emission, eventTime_);
        return received;
    }
    void atTime(std::int64_t atMs, std::function_ref<void()> perform) {
        const QScopedValueRollback clock(eventTime_, std::optional{atMs});
        perform();
    }
    // From the first bus: every bus in a set is stepped by the same call with
    // the same elapsed time, so they cannot disagree about the hour.
    [[nodiscard]] std::int64_t nowMs() const {
        return eventTime_.value_or(buses_.empty() ? 0 : buses_.front()->dispatchMs());
    }
    [[nodiscard]] std::int64_t frameStartMs() const { return buses_.front()->nowMs(); }

    void setPersonalEvents(PersonalEvents* events) const {
        for (EventBus* bus : buses_)
            bus->setPersonalEvents(events);
    }

private:
    std::vector<EventBus*> buses_;
    std::optional<std::int64_t> eventTime_;
};

class WorldHost {
public:
    WorldHost(EventBus& bus, WorldFixture fixture);

    // The Lua registry holds a pointer to this object, so there is exactly one
    // per run; a copy would answer for a world nothing is pointing at, and a
    // move would leave that registry pointer dangling.
    WorldHost(const WorldHost&) = delete("the world host is installed into one Lua state");
    WorldHost& operator=(const WorldHost&) = delete("the world host is installed into one Lua state");
    WorldHost(WorldHost&&) = delete("the Lua registry points at this host");
    WorldHost& operator=(WorldHost&&) = delete("the Lua registry points at this host");
    ~WorldHost() = default;

    // Installs the world libraries over the API wall, into `vm`.
    //
    // The VM is an argument rather than a member because ONE world can stand
    // behind SEVERAL addons: each has its own Lua state, and each needs the
    // libraries installed into it and the registry pointed at this host. What
    // the world knows must not depend on which addon is asking.
    void install(LuaVm& vm);

    // A second (third, ...) addon listening to this world. Its bus joins the
    // fan-out, so every event the world fires reaches it too.
    void alsoTellsEventsTo(EventBus& bus) {
        bus_.add(bus);
        bus.setPersonalEvents(&personal_);
    }

    // The world minus its creatures: the zone, the avatar's progression, the
    // frame rate, the clock's epoch. Creatures live in the roster, and only
    // there -- see world_roster.h for why position stopped being an identity.
    [[nodiscard]] const WorldFixture& settings() const { return roster_.settings(); }
    [[nodiscard]] const WorldRoster& roster() const { return roster_; }
    [[nodiscard]] WorldRoster& roster() { return roster_; }

    // Which (event : creature) pairs this run reports about. Lives with the
    // world because it is about creatures, and is consulted by the bus, which
    // is where an event is either delivered or quietly not.
    [[nodiscard]] PersonalEvents& personalEvents() { return personal_; }



    // The resources this run has ids for. Non-const because asking for one
    // interns it: a resource exists here from the first time somebody names it.
    [[nodiscard]] ResourceTable& resources() { return resources_; }

    // What the avatar carries and wears. Non-const because equipping moves
    // things: see ItemWorld.
    [[nodiscard]] ItemWorld& items() { return items_; }
    [[nodiscard]] const ItemWorld& items() const { return items_; }

    // The stable. Non-const because riding, feeding and dressing change it.
    // The guild. Non-const because a leader edits the news and the roster.
    // The quest book. Non-const because tracking and abandoning change it.
    // The hangar. Non-const because summoning and renaming change it.
    // The friend and ignore lists. Non-const because both are edited.
    // The mail box, the key bindings, the action panel and the emotes.
    [[nodiscard]] ServiceWorld& services() { return services_; }
    [[nodiscard]] const ServiceWorld& services() const { return services_; }

    // The five browsable catalogues. Const: nothing in a run bids, wears an
    // outfit or posts, so they are read and never written.
    [[nodiscard]] CatalogueWorld& catalogues() { return catalogues_; }
    [[nodiscard]] const CatalogueWorld& catalogues() const { return catalogues_; }

    // The workshop. NOT const, unlike the catalogues: the reforge is a sequence
    // an addon drives, and the dice board is a game it plays.
    [[nodiscard]] CraftWorld& craft() { return craft_; }
    [[nodiscard]] const CraftWorld& craft() const { return craft_; }
    enum class DiceCommand : std::uint8_t {
        Open,
        PutItem,
        Place,
        EmptySlot,
        StartGame,
        Lock,
        Reroll,
        UseInspiration,
        FinishGame,
        CancelGame
    };
    struct DiceMove {
        DiceCommand command = DiceCommand::Open;
        int slot = -1;
        CraftWorld::Material material{};
        QString recipe{};
        CraftWorld::Lock lock = CraftWorld::Lock::Set;
    };
    void openCraft();
    void cancelDice();
    void playDice(DiceMove move);
    [[nodiscard]] std::optional<ItemId> availableMaterial(const QString& name, int slot) const;

private:
    void applyDice(const DiceMove& move);
    void announceDice(const char* event, EventPayload payload = {});
    enum class CraftEntry : std::uint8_t { Initial, Repeat };
    void announceCraftPrepared(CraftEntry entry);
    std::deque<DiceMove> pendingDice_;
    bool handlingDice_ = false;

public:
    [[nodiscard]] bool workshop() const { return !craftSamples_.empty(); }
    [[nodiscard]] const QString& workshopSkill() const { return workshopSkill_; }
    void setWorkshopSkill(const QString& skill) { workshopSkill_ = skill; }
    [[nodiscard]] std::optional<ItemId> craftSample(const QString& sysName) const;
    [[nodiscard]] std::optional<ItemId> inventoryItem(const QString& sysName) const;
    void forgetItemObject(ItemId id);
    [[nodiscard]] bool completeCraft(const std::map<ItemId, int>& costs, ItemId product,
                                     int quantity);

    // The workbench: enchants pressed into items, and the customization session.
    [[nodiscard]] EnchantWorld& bench() { return bench_; }
    [[nodiscard]] const EnchantWorld& bench() const { return bench_; }

    // The character-creation scene, the alternate bodies and the soul graph.
    [[nodiscard]] ChargenWorld& chargen() { return chargen_; }
    [[nodiscard]] const ChargenWorld& chargen() const { return chargen_; }

    // The map catalogue: the blocks, the interface maps, what is marked on them
    // and who is calling for help. Const -- the documented library is
    // twenty-six readers and no writer, so nothing in a run moves a map.
    [[nodiscard]] const MapWorld& maps() const { return maps_; }

    // The calendar: the game events on a schedule, the magic lamp and the
    // account's billing bonuses. NOT const -- the lamp is a gamble a run plays
    // and the billing limits arrive on request.
    [[nodiscard]] RuleWorld& rules() { return rules_; }
    [[nodiscard]] const RuleWorld& rules() const { return rules_; }
    // "resourceId: WishmasterResourceId" -- the lamp whose bonus was just rolled.
    void announceWishmaster(const QString& sysName);

    // The Order, and mentorship. Both hold state a run moves: a vote, a flag, a
    // message, an apprentice thrown out.
    [[nodiscard]] OrderWorld& order() { return order_; }
    [[nodiscard]] const OrderWorld& order() const { return order_; }
    // "isOk: bool, result: string" -- the answer to a vote, which arrives
    // whether the vote was taken or refused.
    void announceOrderVote(bool accepted, const QString& reason);

    [[nodiscard]] MentorWorld& mentors() { return mentors_; }
    [[nodiscard]] const MentorWorld& mentors() const { return mentors_; }
    void announceMentorMessage(std::size_t mentor);
    void announceApprenticeGone(std::size_t mentor, std::size_t apprentice);

    // Where a queue has SENT the avatar: the control points, the Domination
    // objectives, the procedural dungeon and the Dominion ladder. NOT const --
    // a personal adventure is chosen, a bid is placed, a ladder is subscribed to.
    [[nodiscard]] BattleWorld& battles() { return battles_; }
    [[nodiscard]] const BattleWorld& battles() const { return battles_; }

    // The queues: the instanced events, the battle one of them turns into, and
    // the LFG destinations a group is assembled for. NOT const -- standing in a
    // queue, stepping out of a battle and joining a search are all state a run
    // moves.
    [[nodiscard]] QueueWorld& queues() { return queues_; }
    [[nodiscard]] const QueueWorld& queues() const { return queues_; }
    enum class LfgBuilds : std::uint8_t { All, Active };
    [[nodiscard]] bool lfgRoleAvailable(LfgRole role, LfgBuilds builds = LfgBuilds::All) const;
    void joinLfg(std::optional<std::size_t> destination, std::vector<LfgRole> roles);
    void leaveLfg();
    void departLfg(std::optional<std::size_t> destination);
    void startLfgVote(const QString& initiator, const QString& destination, std::int64_t durationMs,
                      const std::vector<LfgRole>& roles);
    void endLfgVote();
    void setQueueRoles(const QString& name, const std::vector<LfgRole>& roles);
    void setQueueVisits(const QString& name, std::optional<int> visits);
    void setMatchMakingAvailable(bool available);
    [[nodiscard]] bool canLeaveInstancedEventQueue(std::size_t event) const;
    [[nodiscard]] bool leaveInstancedEventQueue(std::size_t event);

    // The account services: the premium track, the polls, the wheels of loot
    // and the lottery. NOT const -- a poll is answered, a login reward is
    // collected, and the lottery's past draws become known when asked for.
    [[nodiscard]] AccountWorld& accounts() { return accounts_; }
    [[nodiscard]] const AccountWorld& accounts() const { return accounts_; }

    // The NPC on the other side of a conversation. NOT const -- a conversation
    // is walked, a shelf is bought from, an offer is turned down.
    // The character sheet: the numbers a player reads about their own avatar.
    // Const -- every one of the fifty calls here is a reader.
    [[nodiscard]] const SheetWorld& sheet() const { return sheet_; }

    [[nodiscard]] NpcWorld& npc() { return npc_; }
    [[nodiscard]] const NpcWorld& npc() const { return npc_; }
    // The conversation's own field-less notifications, by name: one entry point
    // rather than seven, for the reason announceHangar gives.
    void announceTalk(const char* event);
    [[nodiscard]] bool startTalking(const QString& name);
    void stopTalking();
    [[nodiscard]] bool selectService(NpcService service, const QString& auction = {});
    void leaveService();
    [[nodiscard]] bool canBuy(const FixtureVendorItem& ware, int quantity) const;
    [[nodiscard]] bool buyFromVendor(NpcWorld::Shelf shelf, std::size_t entry, int quantity,
                                     std::optional<int> slot = {});
    [[nodiscard]] bool sellToVendor(int slot);
    // The bag's own field-less notifications, by name, and the answer to
    // avatar.OpenBox -- which is an event and never a return value.
    // Finish the inventory/service mutation before notifying Lua. A callback
    // can immediately begin another transaction in this same world.
    [[nodiscard]] bool changeMoney(std::int64_t delta);
    void announceMoney();
    void announceItems(const char* event);
    void requestItemUse(ItemId id, int count);
    void setInventoryItemEnabled(const QString& name, bool enabled);
    [[nodiscard]] bool containerOpen(ItemContainer container) const;
    [[nodiscard]] bool containerInteracting(ItemContainer container) const;
    void setContainerOpen(ItemContainer container, bool open);
    [[nodiscard]] bool toggleDepositInteraction();
    [[nodiscard]] bool moveContainerSlot(ItemContainer from, int source, ItemContainer to,
                                         int destination, std::optional<int> count = {});
    // The spell book's own field-less notifications, by name.
    void announceSpell(const char* event);
    // The quest screen's own field-less notifications, by name.
    void announceQuest(const char* event);
    // "false, если клиент находится в состоянии ожидания ответа от сервера на
    // аналогичный запрос" -- so the SECOND ask in a row answers false, and the
    // wait ends when the answer arrives.
    [[nodiscard]] bool askForNextQuest();
    void announceBoxOpened(bool opened);
    [[nodiscard]] bool operateMail(MailOperation operation, std::span<const std::size_t> ids,
                                   int slot = -1);
    void requestMailPage(std::size_t from, std::size_t count);
    // "id: ObjectId - идентификатор удалённого вопроса".
    void announceQuestionRemoved(std::size_t question);
    // "wheelId ... slots ... prizes" -- the answer to a request for a wheel's
    // items, which is an event and never a return value.
    void announceWheelItems(std::int64_t wheel);

    // The settings screen. NOT const: six of the fifteen calls are writers, and
    // an addon reads back what it set.
    [[nodiscard]] OptionWorld& options() { return options_; }
    [[nodiscard]] const OptionWorld& options() const { return options_; }
    // "Уведомление об изменении значения опций" -- sent for the option whose
    // value went into force, carrying the sysCustomId the event documents. Only
    // the writers that MOVE a value in force send it; setting the value the
    // player is editing changes nothing anyone else can see yet.
    void announceOptionChanged(const QString& sysCustomId);

    [[nodiscard]] SocialWorld& social() { return social_; }
    [[nodiscard]] const SocialWorld& social() const { return social_; }
    void addSocialEntry(SocialList which, const QString& name, const QString& description = {});
    void removeSocialEntry(SocialList which, std::size_t entry);
    void announceSocial(SocialList which);
    // Sends one event with no payload. For the handful of subsystems whose
    // whole announcement IS the name -- the exchange table opening and closing,
    // for instance -- where a dedicated announcer would be a wrapper around
    // this and nothing else.
    void fireEvent(const char* name, const EventPayload& payload = EventPayload());

    // Flips the avatar's PvP flag, and stands the avatar back up. Both are
    // writers over the roster, so both announce -- an addon shows a PvP badge
    // and a death panel from the events, never from a poll.
    void switchPvPFlag();
    void respawn();
    [[nodiscard]] const DeathState& death() const { return death_; }
    void finallyRespawn();
    void callSpark();
    void offerResurrection(SlotId unit, int timeoutMs);
    void setSparkCost(int cost);
    [[nodiscard]] int timeAfterRespawn() const;
    [[nodiscard]] std::optional<SlotId> soulMaster() const { return soulMaster_; }

    [[nodiscard]] ShipWorld& ships() { return ships_; }
    [[nodiscard]] const ShipWorld& ships() const { return ships_; }
    void summonShip(std::optional<std::size_t> ship);
    void lendShip();
    void announceShips();
    // The hangar's field-less notifications, by name: a customization that
    // started, finished or changed, a hull or a skin swapped, a device list
    // that arrived. One entry point rather than seven, because the events
    // differ only in which name the bus carries -- and the caller names it, so
    // nothing here can raise one the docs do not have.
    void announceHangar(const char* event);
    // "success ... sysNameErrorKind ... name" -- the answer to hangar.Rename,
    // which the client sends whether the name was taken or refused.
    void announceRenameReply(bool success, const QString& sysNameErrorKind, const QString& name);
    // "id ... sectorId ... isSuccess ... failEntries" -- the answer to
    // astral.CheckJump, which is an event and never a return value.
    void announceJumpCheck(std::size_t poi, const QString& sector, bool success);

    [[nodiscard]] QuestWorld& quests() { return quests_; }
    [[nodiscard]] const QuestWorld& quests() const { return quests_; }
    // Tracking changed, and the book changed. Two events because the client
    // sends two, and an addon redraws different things from each.
    // Commits earmarked stat points. A writer, so it goes through the world:
    // an addon redraws the sheet from EVENT_AVATAR_STATS_CHANGED, not a poll.
    void spendStatPoints(int points);

    void announceCurrentQuest();
    void announceQuestBook();

    [[nodiscard]] GuildWorld& guild() { return guild_; }
    [[nodiscard]] const GuildWorld& guild() const { return guild_; }
    [[nodiscard]] std::optional<SlotId> guildPlayer(const FixtureGuildMember& member) const;
    void setGuildText(GuildText field, const QString& text, std::optional<std::size_t> member = {});
    void changeGuildRank(std::size_t member, int rank);
    void announceGuildMember(std::size_t member);

    [[nodiscard]] MountWorld& mounts() { return mounts_; }
    [[nodiscard]] const MountWorld& mounts() const { return mounts_; }

    void summon(MountRide ride);
    void dismount();
    void feedMount(std::size_t mount, int amount);
    [[nodiscard]] bool setMountSkin(MountSkinRef skin);
    void setMetamorphSkin(MountSkinRef skin);

    // The talent grid of ONE animal changed. Separate from announceMounts
    // because it is a different event with a field in it: "id: ObjectId -
    // идентификатор ездового животного", and a panel redraws one row from it.
    void announceMountTalents(std::size_t mount);

    [[nodiscard]] std::optional<SlotId> lootSource() const;
    [[nodiscard]] bool lootAvailable() const;
    [[nodiscard]] bool openLootBag();
    void closeLootBag();
    [[nodiscard]] bool takeLootItem(int slot);
    [[nodiscard]] bool takeLootMoney();

    void selectGreedNeed(std::size_t roll, int choice);
    void selectLootWinner(std::size_t roll, SlotId winner);
    void switchToGreedNeed(std::size_t roll);
    [[nodiscard]] bool isLootMaster() const;
    [[nodiscard]] std::vector<SlotId> lootCandidates(const ItemWorld::LootRoll& roll) const;
    [[nodiscard]] bool canChooseLoot(const ItemWorld::LootRoll& roll) const;

    // The Lua id is the fixture position, even when the HUD sorts the actions.
    struct ContextAction {
        std::size_t index = 0;
        FixtureContextAction info{};
        std::optional<ItemId> item{};
        std::optional<std::size_t> spell{};
    };
    [[nodiscard]] std::span<const ContextAction> contextActions() const { return contextActions_; }
    [[nodiscard]] const ContextAction* contextAction(std::size_t index) const;
    [[nodiscard]] bool useContextAction(std::size_t index);
    void refreshContextActions();

    void announceLootForGreedNeed(std::size_t roll);
    void announceGreedNeedSelected(std::size_t roll, std::size_t looter);

    // An exchange belongs to the world. The avatar owns the left-hand offer,
    // whether it sent the invitation or received it.
    enum class ExchangeReply : std::uint8_t { Accept, Decline };
    enum class ExchangeConfirmation : std::uint8_t { Primary, Final };
    enum class ExchangeState : std::uint8_t {
        Invitation, InProgress, Completed, Canceled, Failed, NoBagSpace, Lost
    };
    struct ExchangeOffer {
        std::array<std::optional<ItemId>, WorldFixture::kExchangeSlots> items{};
        std::array<int, WorldFixture::kExchangeSlots> counts{};
        std::int64_t money = 0;
        bool primaryConfirmed = false;
        bool finalConfirmed = false;
    };
    struct Exchange {
        std::uint64_t serial = 0;
        SlotId partner{};
        bool incoming = false;
        bool invited = true;
        ExchangeOffer mine{};
        ExchangeOffer theirs{};
    };
    [[nodiscard]] const std::optional<Exchange>& exchange() const { return exchange_; }
    [[nodiscard]] bool canReceiveExchange(SlotId partner) const;
    void receiveExchange(SlotId partner);
    void inviteToExchange(SlotId partner);
    void inviteToExchange(const QString& name);
    void answerExchange(ExchangeReply answer);
    void cancelExchange();
    void addExchangeItem(int slot, ItemId item);
    void removeExchangeItem(int slot);
    void setExchangeMoney(std::int64_t amount);
    void confirmExchange(ExchangeConfirmation phase);

    // The three request-and-answer calls of the catalogues. Each is documented
    // as "результатом вызова является эвент", and a run answers at once: there
    // is no server to wait for, and a request whose answer never came would
    // leave an addon's search box spinning forever.
    void fireInspectedMedals(SlotId unit);
    void fireFoundMedalRanks(const std::vector<const ResourceInfo*>& ranks);
    void fireFoundTutorials(const QString& request,
                            std::vector<const ResourceInfo*> tutorials,
                            std::vector<const ResourceInfo*> categories);

    // What the avatar has learned. Non-const for the same reason: marking and
    // applying talents changes it.
    [[nodiscard]] TalentWorld& talents() { return talents_; }
    [[nodiscard]] const TalentWorld& talents() const { return talents_; }

    // Commits the marked talents and announces it. The commit is a WRITER, so
    // it goes through the world rather than straight into TalentWorld: an addon
    // redraws its tree from EVENT_TALENTS_CHANGED, never from a poll.
    void applyStoredTalents();
    void setMood(const QString& sysName);
    [[nodiscard]] QString playEmote(std::size_t index);

    // common.GetRandInt( min, max ), inclusive at both ends.
    //
    // Pseudo-random, but not unpredictable: a run promises that the same inputs
    // replay to the same run, so the sequence is seeded from the fixture (which
    // the journal records verbatim) rather than from a clock or a device. Two
    // runs of the same fixture therefore roll the same numbers -- which is what
    // makes an addon that shuffles anything testable at all.
    [[nodiscard]] int randomBetween(int low, int high);
    // The same sequence, drawn as a real number: common.GetRandFloat. Sharing
    // one generator is what keeps a replay rolling the same numbers -- two
    // engines would drift apart the moment a script called only one of them.
    // Nothing when the range has no width a real number can hold: a NaN or
    // infinite end, or ends so far apart that their distance overflows.
    // std::uniform_real_distribution is undefined on those (libstdc++ aborts
    // on a NaN end in a debug build), and both ends come from an addon.
    [[nodiscard]] std::optional<double> randomBetween(double low, double high);

    // The avatar, which every fixture has and no run removes.
    [[nodiscard]] const FixtureUnit& avatar() const {
        return roster_.find(roster_.avatarId())->unit;
    }
    [[nodiscard]] FixtureUnit& avatar() { return roster_.find(roster_.avatarId())->unit; }

    // The run's own virtual milliseconds. The world reports a clock (the server
    // time a script counts deltas from) and it has to be THIS clock, or an
    // addon measuring elapsed time would measure the host's wall clock and stop
    // being reproducible.
    [[nodiscard]] std::int64_t nowMs() const;

    // Every creature still in the world, in the order ids were handed out: the
    // avatar, its target if any, then the group.
    [[nodiscard]] std::vector<const WorldRoster::UnitSlot*> units() const {
        return roster_.live();
    }

    // Which of units() the avatar has targeted, if any. The dock's list and the
    // input journal speak in this index; everything inside speaks in slots.
    [[nodiscard]] std::optional<std::size_t> targetIndex() const {
        return target_.has_value() ? roster_.positionOf(*target_) : std::nullopt;
    }
    [[nodiscard]] std::optional<SlotId> targetSlot() const { return target_; }
    [[nodiscard]] std::optional<SlotId> primaryTargetSlot(SlotId unit) const;
    [[nodiscard]] std::optional<SlotId> targetOfTargetSlot() const;

    // What an addon has hung on the world, and what it has marked.
    //
    // Five lists rather than five flags, because every one of them is
    // per-object and the client keeps them apart: an object can be in the
    // projection list, wearing a highlight, carrying a 2D widget and running a
    // visual script all at once. What a run can honestly hold is WHICH objects
    // are in each list -- the pictures (a colour, a decal, a screen position)
    // need a camera, and there is none here.
    struct SceneMarks {
        // object.AddToProjected: the objects a caller asked to be projected,
        // with the attachment point each was added at.
        std::vector<std::pair<ObjectSubject, int>> projected;
        // object.AttachWidget2D: which widget hangs over which object.
        std::vector<std::pair<ObjectSubject, const model::Widget*>> widgets2D;
        // object.Highlight: which objects carry a highlight of which kind
        // ("SELECTION", "AMBIENT", "OCCLUSION"). A colour of nil takes it off.
        std::vector<std::pair<ObjectSubject, QString>> highlights;
        // object.StartVisualAction: (object, channel) pairs that are running.
        std::vector<std::pair<ObjectSubject, int>> visualActions;
        // object.SetCutTerrainArea: at most one object at a time, because the
        // call takes "либо nil, если такая область не нужна".
        std::optional<ObjectSubject> cutTerrain;
    };
    [[nodiscard]] SceneMarks& scene() { return scene_; }
    [[nodiscard]] const SceneMarks& scene() const { return scene_; }

    // ---- the group and the raid -------------------------------------------
    //
    // Which of the two a call is about. The client keeps them apart all the way
    // down -- two invitations, two leaders, two "can I" questions -- and an
    // enum here is what stops a group call from answering a raid's state.
    enum class Party : std::uint8_t { Group, Raid };

    // Who leads. Resolved from the fixture's name once, and moved by
    // group.SetLeader / raid.ChangeLeader -- so the four readers that ask and
    // the two writers that answer are looking at ONE fact.
    [[nodiscard]] SlotId leaderOf(Party which) const {
        const std::optional<SlotId>& leader = which == Party::Group ? groupLeader_ : raidLeader_;
        return leader && roster_.exists(*leader) ? *leader : roster_.avatarId();
    }
    void setLeader(Party which, SlotId who) {
        (which == Party::Group ? groupLeader_ : raidLeader_) = who;
    }

    // Shared by the stock frames and the group.* / raid.* Lua bindings.
    enum class RaidRight : std::uint8_t { Helper, LootMaster };
    enum class RightChange : std::uint8_t { Add, Remove };
    static constexpr std::size_t kRaidGroupSize = 6; // Raid/Line/Plate01 through Plate06
    [[nodiscard]] bool canCommand(Party which) const;
    void changeLeader(Party which, SlotId member);
    void appointRaidLeader(SlotId member);
    [[nodiscard]] bool hasRaidRight(SlotId member, RaidRight right) const;
    void changeRaidRight(SlotId member, RaidRight right, RightChange change);
    enum class RaidMove : std::uint8_t { Append, Isolate };
    void moveRaidMember(SlotId member, int group, RaidMove how = RaidMove::Append);
    void swapRaidMembers(SlotId first, SlotId second);

    // The invitation the avatar is holding. Answering it takes it away, which
    // is what makes a second Accept the documented error rather than a second
    // join.
    [[nodiscard]] const FixturePartyInvite& inviteTo(Party which) const {
        return which == Party::Group ? roster_.settings().groupInvite
                                     : roster_.settings().raidInvite;
    }
    void answerInvite(Party which) {
        (which == Party::Group ? roster_.settings().groupInvite
                               : roster_.settings().raidInvite) = FixturePartyInvite{};
    }

    // Whom this run has invited, by name. Nothing in the API reads it back --
    // an invitation lives on the other player's screen -- so the run holds it
    // for the same reason it holds a selection: a writer whose effect vanishes
    // is one nothing can be said about.
    void inviteSent(Party which, const QString& name) {
        (which == Party::Group ? groupInvited_ : raidInvited_).append(name);
    }
    [[nodiscard]] const QStringList& invitesSent(Party which) const {
        return which == Party::Group ? groupInvited_ : raidInvited_;
    }

    // ---- the ship's navigator ---------------------------------------------
    //
    // What it is WATCHING and what its camera is ZOOMED on are two facts, and
    // the docs keep them apart: "влияет только на камеру, не затрагивая цель".
    // Each half names a ship OR an astral unit, because the navigator watches
    // both kinds -- and the two halves are apart so that zooming onto a ship
    // stops the astral reader answering. The camera is on one thing at a time.
    struct NavigatorMark {
        QString transport;
        QString astral;
    };
    [[nodiscard]] const NavigatorMark& navigatorTarget() const { return navTarget_; }
    [[nodiscard]] const NavigatorMark& navigatorZoom() const { return navZoom_; }
    void setNavigatorTarget(NavigatorMark mark) { navTarget_ = std::move(mark); }
    void setNavigatorZoom(NavigatorMark mark) { navZoom_ = std::move(mark); }

    // Who an addon has drawn a selection decal under (unit.Select).
    //
    // The API has no reader for it, and that is exactly why the run remembers
    // it: a writer whose effect vanishes is a writer nothing can be said about,
    // and the report and the editor's inspector both show what a run did. Same
    // bargain object.AttachWidget3D makes about a widget hung on the world --
    // the attachment is remembered, the camera is not.
    void selectUnit(SlotId unit, bool selected) {
        if (selected)
            selected_.insert(unit);
        else
            selected_.erase(unit);
    }
    [[nodiscard]] bool isSelected(SlotId unit) const { return selected_.contains(unit); }
    [[nodiscard]] const std::set<SlotId>& selectedUnits() const { return selected_; }

    // ---- live knobs -------------------------------------------------------
    // Moves the avatar to another zone and announces it.
    // Where the dock's knobs are written down. The runtime hands over its own
    // recorder rather than the journal itself, so a knob turned DURING a replay
    // is not recorded again -- the gate that decides lives there, and there is
    // exactly one of it.
    void setRecorder(std::function<void(InputEntry)> recorder) {
        recorder_ = std::move(recorder);
    }

    void setZone(const QString& zone, const QString& subZone);

    // Targets one of units() by index, or nothing. Out-of-range clears the
    // target rather than raising: the dock's list and the fixture can disagree
    // for a frame after a reload.
    void setTarget(std::optional<std::size_t> unitIndex);
    // The same, by identity: what a script means by avatar.SelectTarget( id ).
    enum class TargetInput : std::uint8_t { Record, AlreadyRecorded };
    void setTargetSlot(std::optional<SlotId> slot);
    void setTargetSlot(std::optional<SlotId> slot, TargetInput input);
    void setPrimaryTargetSlot(SlotId unit, std::optional<SlotId> target);

    // Whether the avatar is fighting; addons hide and show whole panels on it.
    enum class CombatState : std::uint8_t { Idle, Fighting };
    void setCombat(CombatState state);
    // A scenario already has a journal entry. Only the manual control above records one.
    void applyCombat(CombatState state);
    // One more creature into (or out of) the fight: the one a scenario names
    // as the opponent. setCombat moves the avatar and the training Targets
    // only, and a raid boss is a Mob in its world -- a boss mod that arms on
    // the boss's EVENT_OBJECT_COMBAT_STATUS_CHANGED never heard of the fight.
    // Nothing for the avatar or a Target (setCombat moved them), for a
    // creature that is gone, or when the state does not change.
    void setCombatOf(SlotId unit, CombatState state);

    // ---- composition ------------------------------------------------------
    // Everything here changes WHO is in the world, and every one of them sends
    // the event the client sends. A roster edit without its event is the bug
    // this milestone is built to avoid: an addon rebuilds its frames from an
    // event, never from a poll.
    SlotId spawn(FixtureUnit unit, Role role, std::optional<SlotId> owner = std::nullopt);
    // The creature is gone: removed from the roster, its id dead for the rest
    // of the run. A targeted creature that leaves clears the target too.
    void despawn(SlotId unit);
    // Alive or not. A corpse is still in the world -- it keeps its id, its
    // buffs and its place in the raid frame, which is what "dead" has to mean
    // for an addon that greys the row rather than removing it.
    enum class Vitality : std::uint8_t { Alive, Dead };
    void setVitality(SlotId unit, Vitality state);

    // The party becomes a raid, and back. `Small` is the client's second form
    // of the same thing (raid.CreateSmall), which differs only in the cap.
    enum class RaidSize : std::uint8_t { Full, Small };
    void createRaid(RaidSize size = RaidSize::Full);
    void disbandRaid();
    void leaveParty(Party which);
    // One player leaves, by their own hand or somebody else's -- the events are
    // the same, and so is the roster change.
    void removeMember(SlotId unit);

    // Which loot scheme the party is on (LOOT_SCHEME_TYPE_...). Held rather
    // than acted on: an addon reads back what it set, and a setter that forgets
    // is worse than one that refuses.
    // Wears an item, or says why it could not.
    //
    // A writer, and one that cannot be left silent: an addon that asks for a
    // swap waits for the event that says it happened, so this either moves the
    // item and announces EVENT_UNIT_EQUIPMENT_CHANGED, or refuses and announces
    // EVENT_EQUIP_FAILED with the client's own "ENUM_DressResult_..." code. The
    // world changes FIRST and the event goes out after, as everywhere here.
    void equipItem(ItemId item, DressSlot slot);
    // Puts worn equipment into the given inventory slot, if it is free.
    [[nodiscard]] bool unequipItemToSlot(ItemId item, int inventorySlot);
    // The refusal on its own, for an ask that never named an item or a slot.
    void reportEquipFailed();

    [[nodiscard]] int lootScheme() const { return lootScheme_; }
    void setLootScheme(int scheme);
    // And the quality threshold that goes with it, which is a separate setting
    // in the client and a separate one here.
    [[nodiscard]] int lootMinQuality() const { return lootMinQuality_; }
    void setLootMinQuality(int quality);

    // ---- the ready check ---------------------------------------------------
    enum class Ready : std::uint8_t { Unknown, Yes, No };
    // How long the poll runs before it ends by itself -- the fixture's
    // readyCheckWindowMs, so a case that wants to watch a poll time out does
    // not have to step half a minute of virtual time to see it.
    [[nodiscard]] std::int64_t readyCheckWindowMs() const {
        return settings().readyCheckWindowMs;
    }

    struct ReadyCheck {
        std::uint64_t serial = 0;
        SlotId initiator{};
        std::optional<std::int64_t> autoReplyAtMs{};
        std::int64_t endsAtMs = 0;
        bool inProgress = false;
        // Everyone the poll covers, avatar first, in roster order.
        std::vector<std::pair<SlotId, Ready>> members;
    };

    [[nodiscard]] bool canStartReadyCheck() const;
    [[nodiscard]] std::int64_t readyCheckRemainingMs() const;
    void startReadyCheck();
    // The avatar's own answer. Ignored when no poll is running, which is what
    // a stale dialog's button would send.
    void reportReadyCheck(Ready answer);
    // The last poll, running or finished. Absent until one is started -- the
    // docs' "nil если его не было".
    [[nodiscard]] const std::optional<ReadyCheck>& readyCheck() const { return readyCheck_; }

    // Virtual time moved. Every countdown the world holds comes down by the
    // frame being closed -- buff rings, cooldowns of every family, letters,
    // SOS calls and tracks, the collapsing island -- and what runs out is
    // announced the way the client announces it (BUFF_REMOVED, SOS_FINISHED,
    // TRACK_REMOVED, MAILBOX_CHANGED_ON_SERVER), before the removal, so the
    // id in the payload still resolves. A poll whose window has run out ends
    // here too. Each owner ticks its own clocks and only reports; events are
    // this side's alone.
    void advance(std::int64_t nowMs, std::size_t auctionRequests);
    // Already-due combat notifications precede a script action at the same instant.
    enum class BattlePresence : std::uint8_t { Away, Present };
    void setBattlePresence(BattlePresence presence);
    void changeCheckpoint(const FixtureCheckpoint& change);
    void setBattleScore(ScoreRecipient recipient, const QString& target, const QString& achievement,
                        int amount);
    void finishBattle(const QString& winner);
    void runCombatStep(std::int64_t atMs, std::function_ref<void()> perform);

    // ---- portrait slots ----------------------------------------------------
    // The client renders a unit's portrait into one of a fixed set of scenes
    // and hands the result to a widget's background layer. What matters to an
    // addon is the bookkeeping, not the picture: slots are scarce, taking an
    // occupied one evicts whoever had it, and the evicted script is told so it
    // can clear the widgets that were showing it.
    enum class PortraitSize : std::uint8_t { Normal, Small };
    // "0..3 для нормальных портретов, 0..15 для маленьких".
    static constexpr int kPortraitSlots = 4;
    static constexpr int kSmallPortraitSlots = 16;
    [[nodiscard]] static constexpr int portraitSlotCount(PortraitSize size) {
        return size == PortraitSize::Small ? kSmallPortraitSlots : kPortraitSlots;
    }
    // False when `slotIndex` is out of range for the size; the caller raises.
    [[nodiscard]] bool setPortrait(int slotIndex, PortraitSize size, SlotId unit);
    void freePortrait(int slotIndex, PortraitSize size);
    [[nodiscard]] std::optional<SlotId> portrait(int slotIndex, PortraitSize size) const;

    // ---- character scenes --------------------------------------------------
    // The 3D control a portrait is really made of: a scene holds one unit, at
    // an offset and a scale the addon sets. There is no 3D renderer here, so
    // what is modelled is the state an addon reads back and the ranges it can
    // get wrong -- an index outside [0, GetMaxCharacterSceneCount()) is an
    // error in the addon, and the client is where it would have been caught.
    //
    // WHO stands in a scene is a sum and not an optional unit: the client fills
    // one of these controls four different ways (a creature, a mount skin, the
    // guild's boss, a bare visual effect) and each has its own setter. One
    // alternative per kind means a scene can never be half a mount and half a
    // boss, and adding the fifth kind is a new alternative rather than another
    // optional field beside four others.
    struct EmptyScene {
        [[nodiscard]] friend bool operator==(EmptyScene, EmptyScene) = default;
    };
    // "bossIndex ... stateIndex: Number(int) or nil -- необязательный параметр":
    // absent means the guild's own boss rather than a preview of another.
    struct GuildBossFigure {
        std::optional<int> variation;
        std::optional<int> state;
        [[nodiscard]] friend bool operator==(GuildBossFigure, GuildBossFigure) = default;
    };
    struct VisObjectFigure {
        [[nodiscard]] friend bool operator==(VisObjectFigure, VisObjectFigure) = default;
    };
    using SceneFigure =
        std::variant<EmptyScene, SlotId, MountSkinRef, GuildBossFigure, VisObjectFigure>;

    struct CharacterScene {
        SceneFigure figure;
        double posX = 0.0;
        double posY = 0.0;
        double posZ = 0.0;
        double scale = 1.0;
        // How far the figure has been turned, in radians, and whether turning
        // it is animated. Rotation ACCUMULATES: "поворачивает персонажа ... на
        // сколько радиан повернуть" is a delta, which is why there is a
        // separate call to put it back to zero.
        double rotation = 0.0;
        bool smoothRotation = true;
        // What is being tried on. "Если nil, то ничего не примериваем" -- so an
        // empty list is a real instruction and not a missing argument.
        std::vector<ItemId> dressed;
    };
    [[nodiscard]] int characterSceneCount() const;
    [[nodiscard]] const CharacterScene* characterScene(int index) const;
    // False when `index` is outside the range; the caller raises.
    [[nodiscard]] bool setCharacterSceneFigure(int index, SceneFigure figure);
    [[nodiscard]] bool setCharacterScenePosition(int index, double posX, double posY,
                                                 double posZ);
    [[nodiscard]] bool setCharacterSceneScale(int index, double scale);
    // Turns the figure by `angle` radians, or puts it back where it started.
    [[nodiscard]] bool rotateCharacterScene(int index, double angle);
    [[nodiscard]] bool resetCharacterSceneRotation(int index);
    [[nodiscard]] bool setCharacterSceneSmoothRotation(int index, bool smooth);
    [[nodiscard]] bool dressCharacterScene(int index, std::vector<ItemId> items);

    // ---- the astral-echo mark ----------------------------------------------
    // The circle and the cone the client paints on the ground while a
    // ground-targeted spell is being aimed. An addon sets it up once and then
    // shows and hides it as the cursor moves, so what it can get wrong is the
    // SHAPE -- and the shape is the numbers.
    //
    // The decals and the visual objects are remembered as "one was given" and
    // nothing more: the calls that mint a DecalObjectId or a VisObjectId
    // (common.GetAddonRelatedDecal / GetAddonRelatedVisObject) are not in the
    // API database at all, so no run can produce one to remember.
    struct AstralEchoMark {
        bool hasDecal = false;
        bool hasOutOfRangeDecal = false;
        bool hasVisObject = false;
        double radius = 0.0;
        double range = 0.0;
        double minRange = 0.0;
        double sectorRange = 0.0;
        double sectorAngle = 0.0;
        // How many of the four corners of the cone were given a visual object.
        int sectorVisObjects = 0;
        bool markShown = false;
        bool sectorShown = false;
    };
    [[nodiscard]] const AstralEchoMark& astralEchoMark() const { return echo_; }
    [[nodiscard]] AstralEchoMark& astralEchoMark() { return echo_; }

    // ---- what the avatar is doing with a spell ------------------------------
    // "prepared: boolean - приготовлено ли заклинание" is a field spellLib
    // reports, so preparing one is state a script reads back rather than
    // something that only happens. Two names and not one flag: a spell can be
    // prepared and a DIFFERENT one being cast.
    struct SpellCasting {
        QString prepared{}; // what PrepareSpell readied, by resource name
        QString casting{};  // what a Run* started
        std::int64_t endsAtMs = 0;
    };
    [[nodiscard]] SpellCasting casting() const;
    [[nodiscard]] const ResourceInfo& spellResourceId(const FixtureSpell& spell);
    // Readies a spell. False when it is already the prepared one -- preparing
    // twice is not two preparations, and the client sends nothing.
    [[nodiscard]] bool prepareSpell(const QString& sysName);
    enum class CasterResources : std::uint8_t { Check, Ignore };
    [[nodiscard]] bool canRunSpell(const FixtureSpell& spell, CasterResources resources) const;
    [[nodiscard]] bool startCasting(std::size_t spellIndex);
    [[nodiscard]] std::int64_t spellCooldownRemaining(const FixtureSpell& spell) const;
    [[nodiscard]] std::int64_t globalCooldownRemaining() const;
    // Clears whichever the name matches, or everything when the name is empty.
    [[nodiscard]] bool stopCasting(const QString& sysName);

    // ---- the zone's channels and the action bar ----------------------------
    [[nodiscard]] int channel() const;
    void switchChannel(int channel);
    [[nodiscard]] int activeBuildIndex() const {
        const int build = activeBuild_.value_or(settings().activeBuild);
        return settings().canActivateBuild(build) ? build : 0;
    }
    [[nodiscard]] ActionPanel& activePanel() { return services_.panelFor(activeBuildIndex()); }

    // ---- how the avatar moves and what it is doing --------------------------
    // A handful of small client states an addon writes and reads back. None of
    // them is in the world an addon can see through another call, which is why
    // they live here rather than in the fixture: the fixture says where the run
    // STARTS, and these are what the run has done since.
    struct Motion {
        bool walking = false;
        bool following = false;
        bool navigating = false;
        // "position: таблица с координатами целевой точки" -- only while
        // isMoving, which is what the optional says.
        std::optional<std::array<double, 3>> movingTo;
        // "показать ближнее оружие / показать дальнее оружие / убрать оружие",
        // cycled by one call and by nothing else.
        int sheath = 0;
        bool freeKeys = false;
        QString fatalityPhrase;
    };
    [[nodiscard]] const Motion& motion() const { return motion_; }
    [[nodiscard]] Motion& motion() { return motion_; }
    // "Циклически переключаются следующие состояния" -- three of them.
    static constexpr int kSheathStates = 3;

    // Which client-side detectors are on. A set rather than a flag per kind:
    // the docs give nine kinds and expect more.
    [[nodiscard]] bool detectorEnabled(int kind) const { return detectors_.contains(kind); }
    void enableDetector(int kind, bool enable);

    // The answers to the two questions the server asks: a resurrection offer
    // and an instance's saved progress.
    [[nodiscard]] std::optional<bool> resurrectAnswer() const { return resurrect_; }
    [[nodiscard]] std::optional<bool> mapVarsAnswer() const { return mapVars_; }
    [[nodiscard]] bool answerResurrect(bool accept);
    [[nodiscard]] bool answerMapVars(bool accept);

    // Use belongs to the installed device, not to its mount point.
    [[nodiscard]] std::optional<ShipDeviceRef> activeUsableDevice() const;
    [[nodiscard]] bool stopUsingDevice();
    void refitDevice(std::optional<std::size_t> replacement);

    // ---- the pet ------------------------------------------------------------
    // What the player has told the pet to do since the run started. Absent
    // means "whatever the fixture said", which is where the run begins.
    [[nodiscard]] std::optional<int> petSpell() const { return petSpell_; }
    [[nodiscard]] std::optional<int> petAggroMode() const { return petAggro_; }
    [[nodiscard]] std::optional<int> petMoveMode() const { return petMove_; }
    void setPetSpell(int index) { petSpell_ = index; }
    [[nodiscard]] int currentPetAggro() const;
    [[nodiscard]] int currentPetMove() const;
    [[nodiscard]] bool canPetCommand(int slot) const;
    bool petCommand(int slot);
    bool changePetPoints(int delta);
    [[nodiscard]] int petPoints() const { return petPoints_.value_or(settings().druidCommandPoints); }
    void acceptProc(SlotId unit, SlotId id, const FixtureBuff& effect);
    [[nodiscard]] const std::array<std::optional<SlotId>, 6>& procs() const { return procs_; }
    bool setBarrier(int id, std::int64_t damage, std::int64_t durationMs);
    bool setClassVariable(const QString& name, std::int64_t value);
    bool setContact(const QString& type, const QString& subject, int durationMs);
    [[nodiscard]] bool classSpellReady(const FixtureSpell& spell) const;

    // ---- the builds and the two benches -------------------------------------
    // What the player has changed since the run started. Absent means
    // "whatever the fixture said", which is where the run begins.
    void setActiveBuild(int index);
    [[nodiscard]] std::optional<int> activeBuild() const { return activeBuild_; }
    [[nodiscard]] std::optional<int> ritualPreset() const { return ritualPreset_; }
    // False when that preset is already worn: the client announces a CHANGE.
    [[nodiscard]] bool setRitualPreset(int preset);
    [[nodiscard]] bool classChangeCancelled() const { return classChangeCancelled_; }
    [[nodiscard]] bool cancelClassChange();
    [[nodiscard]] bool metaDialogOpen() const { return metaDialog_; }
    void showMetaDialog(bool shown) { metaDialog_ = shown; }
    // Alchemy uses inventory stack identities, even when two stacks have the same name.
    static constexpr int kAlchemyColumns = 5; // physical tubes in AlchemyV2
    [[nodiscard]] bool alchemyActive() const { return settings().alchemy.active; }
    [[nodiscard]] bool alchemyBusy() const;
    [[nodiscard]] int alchemyColumns() const;
    [[nodiscard]] std::optional<ItemId> alchemySlot(int drum) const;
    [[nodiscard]] QStringList alchemyProperties(int drum) const;
    [[nodiscard]] QString alchemyProperty(int drum, int line) const;
    [[nodiscard]] bool alchemyReady() const;
    [[nodiscard]] bool alchemyLineAvailable(int line) const;
    [[nodiscard]] std::optional<FixtureAlchemyMatch> alchemyMatch(int line) const;
    [[nodiscard]] const FixtureAlchemyRecipe* alchemyRecipe(const QString& name) const;
    [[nodiscard]] int alchemyQuantity(const FixtureAlchemyMatch& match) const;
    [[nodiscard]] int alchemyTurnsLeft() const;
    [[nodiscard]] std::optional<int> alchemySelectedLine() const { return alchemyLine_; }
    void openAlchemy();
    void cancelAlchemy();
    [[nodiscard]] bool putAlchemyItem(int drum, std::optional<ItemId> item);
    [[nodiscard]] bool fillAlchemyRecipe(const FixtureAlchemyRecipe& recipe);
    void reactAlchemy();
    [[nodiscard]] bool canTurnAlchemy(int drum) const;
    void turnAlchemy(int drum, int direction);
    void chooseAlchemyLine(int line);
    [[nodiscard]] bool takeAlchemyResult();

    // ---- the marker on the ground ------------------------------------------
    // "Ставит в заданную точку или убирает модель маркера" -- one marker, and
    // the same call removes it.
    struct MarkerObject {
        double posX = 0.0;
        double posY = 0.0;
        double posZ = 0.0;
    };
    [[nodiscard]] const std::optional<MarkerObject>& marker() const { return marker_; }
    void setMarker(std::optional<MarkerObject> marker) { marker_ = marker; }

    // ---- leaving the mission -----------------------------------------------
    // "Попытаться завершить миссию" and the call that takes it back. A run does
    // not end here -- the run ends when the run ends -- but an addon that shows
    // a countdown reads this back, and both calls are refused when there is
    // nothing to do: logging out twice is not two logouts.
    [[nodiscard]] bool loggingOut() const { return loggingOut_; }
    [[nodiscard]] bool setLoggingOut(bool leaving);

    // ---- inspection --------------------------------------------------------
    // Looking at another player's gear. The docs bound it tightly: the subject
    // must be a player and the avatar's own target, and losing the target ends
    // the inspection with its own event. Everything an addon does with the
    // result -- gear score, equipment, patron -- reads off the fixture.
    [[nodiscard]] std::optional<SlotId> inspecting() const { return inspecting_; }
    // False when the unit cannot be inspected (not a player, not the target).
    [[nodiscard]] bool startInspect(SlotId unit);
    void endInspect();

    // ---- what happens in a fight ------------------------------------------
    // The verbs a scenario is written in. Each one changes the world FIRST and
    // announces it after, so a handler that reads a pool back agrees with the
    // number it was handed -- and each sends everything the client sends for
    // it, which for a hit is the damage event AND the health event.

    // Whether the blow was a critical one; addons colour and size the number by
    // it, so it is a parameter rather than a flag buried in a struct.
    enum class Blow : std::uint8_t { Normal, Critical };
    void damage(std::optional<SlotId> source, CombatTarget target, int amount,
                const QString& ability, Blow blow = Blow::Normal, int revealSourceAfterMs = 0);
    void heal(std::optional<SlotId> healer, CombatTarget target, int amount, const QString& ability,
              Blow blow = Blow::Normal, int revealSourceAfterMs = 0, int healthLevel = 0);

    // An effect goes on or comes off. The id is the buff's own, as the docs
    // hand it back through object.GetBuffs.
    //
    // Put on again -- the same sysName from the same producer on the same
    // creature -- it is the buff already there with new numbers, not a second
    // icon beside it: "если обновляются параметры существующего, то приходит
    // EVENT_OBJECT_BUFF_CHANGED". Sent only when the stack, the full duration
    // or the time left actually changed; the id handed back is the old one.
    SlotId addBuff(SlotId unit, FixtureBuff buff);
    [[nodiscard]] const ResourceInfo& buffResourceId(const FixtureBuff& buff);
    void removeBuff(SlotId unit, SlotId buff);

    // A creature starts casting something. The client tells the mob's cast and
    // the avatar's own through different events; both carry the bar an addon
    // draws (duration and how much of it is already gone).
    void startCast(SlotId caster, const QString& name, std::int64_t durationMs,
                   bool emitStart = true);
    struct CastAction {
        QString name{};
        std::int64_t durationMs = 0;
        std::int64_t beganAtMs = 0;
        std::int64_t endsAtMs = 0;
        const ResourceInfo* spell = nullptr;
        QString imageRef{};
        std::optional<MountRide> summon{};
        std::optional<std::size_t> effectSpell{};
        std::optional<SlotId> effectTarget{};
    };
    [[nodiscard]] const CastAction* castAction(SlotId caster) const;
    [[nodiscard]] std::int64_t castProgressMs(const CastAction& cast) const;

    // The avatar's pools and its PvP flag. Every one of these both edits the
    // fixture AND sends the event the client sends, because an addon reacts to
    // the event and not to the change -- a bar that only redraws on
    // EVENT_OBJECT_HEALTH_CHANGED would sit still through a silent edit, and
    // that difference is exactly what a run is for.
    void setHealth(int value);
    // The same for anyone in the roster, without the journal entry a knob
    // leaves: this is what a fight moves, and a fight is recorded as itself.
    void setHealthOf(SlotId unit, int value);
    void setMana(int value);
    void changeMana(SlotId caster, SlotId target, int amount);
    void startCheckingDiminishing(SlotId unit);
    void setDiminishing(SlotId unit, const QString& group, int level);
    void setRage(int value);
    // Not a bool parameter: the two states are named at every call site.
    enum class PvPFlag : std::uint8_t { Off, On };
    void setPvPFlag(PvPFlag flag);

private:
    void noteKnob(InputEntry::Verb verb, int value);
    void announceEquipmentChanged();
    void announceCombat(SlotId unit, CombatState state);
    // The three member events (raid added/removed, group added/removed) share
    // their fields; `event` picks which one is being told.
    void announceMember(SlotId unit, const char* event);
    void announceFollowers(std::optional<SlotId> owner);
    void announceActivePet(SlotId owner);
    // The health event's documented fields, shared by the knob and (from the
    // next phase) by everything in a fight that hurts or heals someone.
    [[nodiscard]] static EventPayload healthPayload(CombatTarget target, int delta,
                                                    int percentsDelta);
    void announceCombatHealth(CombatTarget target, int delta, int percentDelta);
    void updateManaPool(SlotId target, int value, std::optional<SlotId> caster);
    // The four buff events share their fields exactly.
    [[nodiscard]] EventPayload buffPayload(SlotId unit, SlotId buff, const FixtureBuff& effect);

    BusFanout bus_;
    friend void pushObjectId(lua_State* L, ObjectSubject subject);
    friend const ObjectSubject* objectIdAt(lua_State* L, int at);
    std::map<std::tuple<std::size_t, std::size_t, std::size_t, std::uint64_t>, int> objectIds_;
    // Discarded crafting previews leave holes. Never reuse their Lua ids.
    std::map<int, ObjectSubject> objectsById_;
    int lastObjectId_ = 0;

    std::set<SlotId> diminishingWatch_;
    WorldRoster roster_;
    PersonalEvents personal_;
    // The resources this world has handed ids out for. It lives here because a
    // ResourceId borrows into it for the whole run, and the world outlives the
    // Lua state; interning is what makes two questions about one faction (or
    // one item) answer with the same object, which is what a script keying a
    // table by resource depends on.
    ResourceTable resources_;
    ItemWorld items_;

    void loadExchange();
    void openExchangeTable();
    void advanceExchange();
    void finishExchange(ExchangeState state);
    void settleExchange();
    void reviseExchange(const char* event);
    void announceExchange(std::function_ref<void()> notify);
    void reportExchangeError(const QString& partner, const QString& error);
    [[nodiscard]] bool exchangeTermsValid() const;
    [[nodiscard]] bool exchangeParticipant(SlotId partner) const;
    std::optional<Exchange> exchange_;
    std::uint64_t exchangeSerial_ = 0;
    std::optional<SlotId> initialExchangeInvite_;
    ExchangeOffer partnerOffer_{};
    bool dispatchingExchange_ = false;
    bool cancelExchangePending_ = false;
    std::array<bool, WorldFixture::kExchangeSlots> removeExchangePending_{};

    MountWorld mounts_;
    GuildWorld guild_;
    QuestWorld quests_;
    ShipWorld ships_;
    SocialWorld social_;
    ServiceWorld services_;
    MapWorld maps_;
    OptionWorld options_;
    RuleWorld rules_;
    OrderWorld order_;
    MentorWorld mentors_;
    BattleWorld battles_;
    QueueWorld queues_;
    struct PendingItemUse {
        ItemId id{};
        int count{};
        int previousCount{};
        ItemWorld::Placement origin{};
    };
    std::multimap<std::int64_t, PendingItemUse> pendingItemUses_{};
    void completeItemUse(const PendingItemUse& use);
    void completeNextItemUse();
    bool announcingBattlePresence_ = false;
    bool announcingLfg_ = false;
    bool pendingLfgLeave_ = false;
    void announceLfg(std::function_ref<void()> notify);
    void rejectLfg(LfgActionFail cause);
    AccountWorld accounts_;
    NpcWorld npc_;
    struct DepositAccess {
        std::uint64_t conversation = 0;
        bool open = false;
    };
    std::optional<DepositAccess> depositAccess_;
    std::set<ItemContainer> openContainers_;
    SheetWorld sheet_;
    CatalogueWorld catalogues_;
    CraftWorld craft_;
    std::map<QString, ItemId> craftSamples_;
    QString workshopSkill_;
    EnchantWorld bench_;
    ChargenWorld chargen_;
    TalentWorld talents_;
    // The run's pseudo-random source. Seeded from the fixture in the
    // constructor, for the reason randomBetween() states.
    std::mt19937 rng_;
    // Who the avatar has selected; nullopt means nothing. Held as an identity,
    // not an index: the creature it names can die mid-run.
    std::optional<SlotId> target_;
    std::optional<SlotId> announcedTargetOfTarget_;
    void announceTargetOfTarget();
    // Who unit.Select has a decal under. See selectUnit().
    std::set<SlotId> selected_;
    // What an addon hung on the world. See SceneMarks.
    SceneMarks scene_;
    // Who leads each party, once somebody has been appointed. Absent means the
    // fixture's own answer; see leaderOf().
    std::optional<SlotId> groupLeader_;
    std::optional<SlotId> raidLeader_;
    QStringList groupInvited_;
    QStringList raidInvited_;
    // What the ship's navigator watches and what it is zoomed on. See
    // NavigatorMark.
    NavigatorMark navTarget_;
    NavigatorMark navZoom_;
    [[nodiscard]] std::optional<ContextAction> resolveContextAction(std::size_t index) const;
    std::vector<ContextAction> contextActions_;
    int lootScheme_ = 0;
    int lootMinQuality_ = 0;
    std::optional<ReadyCheck> readyCheck_;
    void autoReplyReadyCheck();
    void finishReadyCheck();
    void checkReadyQuorum();
    void announceReadyChange();
    // Complete a transition and its synchronous notifications before applying
    // a command issued by any of their listeners. The two domains are independent.
    class TransitionQueue {
    public:
        void run(std::function<void()> command);

    private:
        std::deque<std::function<void()>> pending_;
        bool running_ = false;
    };
    TransitionQueue partyChanges_;
    void applyLeadership(Party which, SlotId member);
    void scheduleRaidAction(std::int64_t delayMs, std::move_only_function<void()> action);
    void notifyRaidPlacement();
    std::multimap<std::int64_t, std::move_only_function<void()>> raidActions_;
    TransitionQueue shipChanges_;
    void applyDespawn(SlotId unit);
    void applyCreateRaid(RaidSize size);
    void applyDisbandRaid();

    bool announcingReady_ = false;
    bool pendingReadyChange_ = false;
    void announceDistribution(std::size_t roll);
    std::optional<SlotId> lootOwner_;
    bool lootAnnounced_ = false;
    std::optional<std::int64_t> lootLoadedAtMs_;
    void freeLoot(ItemId item);
    [[nodiscard]] bool awardLoot(ItemId item, SlotId winner);
    void advanceRolls();
    void loadLootIfReady();
    void seedItemResources(std::size_t first);
    void announceLootAvailability();
    void resolveDistribution(std::size_t roll, std::optional<SlotId> pick = {});
    void advanceCombat(std::int64_t untilMs);
    void announceDepositChange();
    void syncNpcService();
    void announceTrade(std::int64_t amount);
    [[nodiscard]] bool receiveLoot(ItemId item, std::optional<int> lootSlot);
    void announceLootRemoved(std::optional<int> lootSlot);
    std::int64_t buffClockMs_ = 0;
    std::map<SlotId, CastAction> casts_;
    enum class CastEnd : std::uint8_t { Interrupted, Completed };
    void finishCast(SlotId caster, CastEnd end = CastEnd::Interrupted);
    void changeRide(std::optional<MountRide> ride);
    void beginCast(SlotId caster, const QString& name, std::int64_t durationMs,
                   const FixtureSpell* spell, std::optional<MountRide> summon = {},
                   std::optional<std::size_t> effectSpell = {}, bool emitStart = true);
    void announceCheckpoint(std::size_t index);
    void notifyMemberScores();
    std::int64_t nextMemberNoticeMs_ = 0;
    std::optional<std::int64_t> pendingMemberNoticeMs_;
    void tickBuffsToward(std::int64_t untilMs);
    // An 18.0 combat header promises live ids during delivery. Queue only
    // mutations that would retire one of those identities; no Lua stack
    // values escape the handler. Scopes can nest during synchronous delivery.
    // Source, its master and the target's master in the main header.
    using RelatedUnits = std::array<std::optional<SlotId>, 3>;
    struct CombatDelivery {
        CombatTarget target{};
        RelatedUnits related{};
        CombatDelivery* parent{};
        std::vector<std::function<void()>> after{};
    };
    CombatDelivery* delivery_ = nullptr;
    [[nodiscard]] CombatDelivery* protecting(CombatTarget id);
    bool fireCombat(const char* event, const EventPayload& header, RelatedUnits related = {});
    void announceBlow(const char* event, EventPayload& payload, std::optional<SlotId> source,
                      CombatTarget target, int revealSourceAfterMs);
    struct Attribution {
        std::string event;
        EventPayload header;
    };
    std::multimap<std::int64_t, Attribution> attributions_;
    std::int64_t sequence_ = 0;
    std::map<CombatTarget, std::int64_t> pendingDamage_;
    std::optional<std::int64_t> damageFlushAtMs_;
    // Who each portrait slot is showing, or nothing. Two fixed-size rows
    // rather than a map: the slots are the client's, four and sixteen of them,
    // and an index outside them is an error rather than a new entry.
    std::array<std::optional<SlotId>, kPortraitSlots> portraits_{};
    std::array<std::optional<SlotId>, kSmallPortraitSlots> smallPortraits_{};
    // Sized once from the fixture's maxCharacterScenes, so a fixture that
    // offers fewer scenes really offers fewer.
    std::vector<CharacterScene> scenes_;
    AstralEchoMark echo_;
    std::optional<MarkerObject> marker_;
    bool loggingOut_ = false;
    void advanceFrame(std::int64_t nowMs, std::size_t auctionRequests);
    void advanceSpellTimers(std::int64_t atMs);
    [[nodiscard]] std::int64_t cooldownRemaining(std::int64_t remaining) const;
    QString preparedSpell_;
    std::int64_t spellTimerMs_ = 0;
    std::optional<int> channel_;
    bool waitingForNextQuest_ = false;
    Motion motion_;
    std::set<int> detectors_;
    DeathState death_;
    void expireDeathTimer();
    void announceDeath(const char* event, const EventPayload& payload = {});
    void enterDeathRealm();
    void leaveDeathRealm();
    void announceZoneChange(const FixtureZone& previous);
    FixtureZone homeZone_;
    QString homeZonesMap_;
    RespawnPoint returnPoint_;
    std::optional<SlotId> soulMaster_;
    std::optional<bool> resurrect_;
    std::optional<bool> mapVars_;
    std::optional<ShipDeviceRef> usedDevice_;
    std::optional<int> petPoints_;
    std::array<std::optional<SlotId>, 6> procs_{};
    void tickBarriers(std::int64_t deltaMs);
    [[nodiscard]] std::int64_t barrierInterval(std::int64_t deltaMs) const;
    void tickContacts(std::int64_t deltaMs);
    void applyClassEffect(const FixtureSpell& spell);
    std::optional<int> petSpell_;
    std::optional<int> petAggro_;
    std::optional<int> petMove_;
    std::optional<int> activeBuild_;
    std::optional<int> ritualPreset_;
    std::map<int, std::optional<ItemId>> alchemySlots_;
    std::optional<int> alchemyLine_;
    std::array<int, kAlchemyColumns> alchemyTurns_{};
    bool notifyingAlchemy_ = false;
    bool pendingAlchemyCancel_ = false;
    void finishAlchemy();
    void notifyAlchemy(const char* name, const EventPayload& payload = EventPayload());
    bool classChangeCancelled_ = false;
    bool metaDialog_ = false;
    std::optional<SlotId> inspecting_;
    std::function<void(InputEntry)> recorder_;
};

} // namespace aoui::emu
