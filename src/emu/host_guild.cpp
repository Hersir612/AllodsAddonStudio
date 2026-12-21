#include "emu/host_guild.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QLatin1StringView>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_push.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_text.h"
#include "emu/world_guild.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

[[nodiscard]] GuildWorld& guildOf(lua_State* L) { return worldOf(L).guild(); }

// The member an ObjectId argument names, or null when the value is not a member
// id or names one this guild does not have.
[[nodiscard]] const FixtureGuildMember* memberAt(lua_State* L, int at) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, at);
    return ref.has_value() ? guildOf(L).at(ref->member) : nullptr;
}

// Every one of these answers for a guild that exists. A character with none
// gets the documented nothing rather than an empty guild, which is a different
// and false statement -- "no guild" and "a guild with no members" are branches
// an addon takes differently.
[[nodiscard]] bool inGuild(lua_State* L) { return guildOf(L).guild().exists; }

int guildIsExist(lua_State* L) {
    lua_pushboolean(L, inGuild(L) ? 1 : 0);
    return 1;
}

int guildGetName(lua_State* L) {
    if (!inGuild(L))
        return 0;
    pushWString(L, guildOf(L).guild().name);
    return 1;
}

template <QString FixtureGuild::* Field>
int guildText(lua_State* L) {
    if (!inGuild(L))
        return 0;
    pushWString(L, guildOf(L).guild().*Field);
    return 1;
}

int guildGetMoney(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(inGuild(L) ? guildOf(L).guild().money : 0));
    return 1;
}

// Guild member ids are returned in a 1-based list.
int guildGetMembers(lua_State* L) {
    const GuildWorld& guild = guildOf(L);
    lua_newtable(L);
    for (std::size_t at = 0; at < guild.memberCount(); ++at) {
        pushGuildMemberId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

void pushScore(lua_State* L, const FixtureGuildScore& score, const char* total, const char* month,
               const char* week, const char* day) {
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {total, score.total}, {month, score.month}, {week, score.week}, {day, score.day}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
}

// The whole card. `playerId` is present only for a member the client can still
// see in the world -- "или nil, если его нет в игре (порвалась связь и т.п.)" --
// which is exactly what makes a member id and a player id different things.
int guildGetMemberInfo(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    const FixtureGuildMember* const member =
        ref.has_value() ? guildOf(L).at(ref->member) : nullptr;
    if (member == nullptr)
        return 0;
    lua_newtable(L);
    pushGuildMemberId(L, ref->member);
    lua_setfield(L, -2, "id");
    if (const auto player = worldOf(L).guildPlayer(*member)) {
        pushObjectId(L, *player);
        lua_setfield(L, -2, "playerId");
    }
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"name", &member->name},
             {"description", &member->description},
             {"zoneName", &member->zoneName},
             {"subZoneName", &member->subZoneName},
             {"class", &member->className}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"onlineStatus", &member->onlineStatus},
             {"sysClassName", &member->sysClassName},
             {"sysTabardType", &member->sysTabardType}}) {
        pushLuaText(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"level", member->level}, {"loyalty", member->loyalty}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    pushScore(L, member->authority, "authority", "monthAuthority", "weekAuthority",
              "dayAuthority");
    pushScore(L, member->fame, "fame", "monthFame", "weekFame", "dayFame");
    for (const auto* name : kTabardTypeNames) {
        if (member->sysTabardType == QLatin1StringView(name)) {
            lua_getglobal(L, name);
            lua_setfield(L, -2, "tabardType");
            break;
        }
    }
    return 1;
}

int guildGetAvatarMemberId(lua_State* L) {
    const std::optional<std::size_t> at = guildOf(L).avatarMember();
    if (!at.has_value())
        return 0;
    pushGuildMemberId(L, *at);
    return 1;
}

int guildGetLeader(lua_State* L) {
    const std::optional<std::size_t> at = guildOf(L).leader();
    if (!at.has_value())
        return 0;
    pushGuildMemberId(L, *at);
    return 1;
}

int guildIsLeader(lua_State* L) {
    const GuildWorld& guild = guildOf(L);
    const auto leader = guild.leader();
    const auto member = objectIdGuildMemberAt(L, 1);
    const bool matches =
        lua_isnoneornil(L, 1) ? guild.avatarMember() == leader : member && member->member == leader;
    lua_pushboolean(L, inGuild(L) && leader && matches ? 1 : 0);
    return 1;
}

int guildGetMember(lua_State* L) {
    const std::optional<QString> name = asText(L, 1);
    if (!name.has_value())
        return 0;
    const std::optional<std::size_t> at = guildOf(L).byName(*name);
    if (!at.has_value())
        return 0;
    pushGuildMemberId(L, *at);
    return 1;
}

void pushRankResource(lua_State* L, const FixtureGuildRank& rank);

int guildGetRank(lua_State* L) {
    const FixtureGuildMember* const member = memberAt(L, 1);
    if (member == nullptr)
        return 0;
    lua_pushinteger(L, member->rank);
    if (const auto* rank = guildOf(L).rank(member->rank)) {
        pushRankResource(L, *rank);
        return 2;
    }
    return 1;
}

int guildGetRanksCount(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(guildOf(L).guild().ranks.size()));
    return 1;
}

void pushRankResource(lua_State* L, const FixtureGuildRank& rank) {
    pushResourceId(L, ResourceKind::GuildRank,
                   worldOf(L).resources().intern(ResourceKind::GuildRank, rank.sysName,
                       ResourceInfo{.name = rank.name, .sysName = rank.sysName,
                                    .description = rank.description}));
}

void pushGuildRight(lua_State* L, const QString& name) {
    for (const auto& [legacy, current] : {
             std::pair{"GUILD_RIGHT_INVITE", "GUILD_MEMBER_RIGHT_RECRUIT"},
             {"GUILD_RIGHT_KICK", "GUILD_MEMBER_RIGHT_KICK"},
             {"GUILD_RIGHT_MESSAGE", "GUILD_MEMBER_RIGHT_MODIFY_MESSAGE"},
             {"GUILD_RIGHT_BANK", "GUILD_MEMBER_RIGHT_GET_MONEY"}}) {
        if (name == QLatin1String(legacy)) {
            lua_getglobal(L, current);
            return;
        }
    }
    lua_getglobal(L, name.toUtf8().constData());
}

void pushRights(lua_State* L, const FixtureGuildRank* rank) {
    lua_newtable(L);
    if (rank == nullptr)
        return;
    for (const auto& name : rank->rights) {
        pushGuildRight(L, name);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
}

// Rank zero is the leader. A fractional argument must never truncate to a valid rank.
[[nodiscard]] int nonnegativeIndex(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TNUMBER)
        return -1;
    const int rank = indexArgument(L, at);
    return rank >= 0 && lua_tonumber(L, at) == rank ? rank : -1;
}

int guildGetRankInfo(lua_State* L) {
    const auto& guild = guildOf(L);
    const int index = nonnegativeIndex(L, 1);
    const bool byIndex = index >= 0;
    const FixtureGuildRank* rank = byIndex ? guild.rank(index) : nullptr;
    if (const auto* resource = resourceIdAt(L, 1, ResourceKind::GuildRank)) {
        const auto& ranks = guild.guild().ranks;
        const auto found = std::ranges::find(ranks, resource->sysName, &FixtureGuildRank::sysName);
        if (found != ranks.end())
            rank = &*found;
    }
    if (rank == nullptr)
        return 0;
    lua_newtable(L);
    if (byIndex) {
        lua_pushinteger(L, index);
        lua_setfield(L, -2, "rank");
        pushRights(L, rank);
        lua_setfield(L, -2, "rights");
    }
    pushRankResource(L, *rank);
    lua_setfield(L, -2, "resource");
    pushLuaText(L, rank->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, rank->name);
    lua_setfield(L, -2, "name");
    pushWString(L, rank->description);
    lua_setfield(L, -2, "description");
    return 1;
}

int guildGetRights(lua_State* L) {
    const auto* member = memberAt(L, 1);
    pushRights(L, member == nullptr ? nullptr : guildOf(L).rank(member->rank));
    return 1;
}

[[nodiscard]] bool hasGuildRight(lua_State* L, const FixtureGuildRank& rank, int at) {
    if (lua_isnoneornil(L, at))
        return false;
    for (const auto& name : rank.rights) {
        pushGuildRight(L, name);
        const bool same = !lua_isnil(L, -1) && lua_rawequal(L, at, -1) != 0;
        lua_pop(L, 1);
        if (same)
            return true;
    }
    return false;
}

[[nodiscard]] const FixtureGuildRank* avatarGuildRank(lua_State* L) {
    return guildOf(L).avatarRank();
}

int guildHasRight(lua_State* L) {
    const auto* rank = avatarGuildRank(L);
    lua_pushboolean(L, rank != nullptr && hasGuildRight(L, *rank, 1) ? 1 : 0);
    return 1;
}

// "table or nil - если гильдия есть". CalcAuthority reads .level off the answer
// without a nil check, so a guild that exists must give all seven numbers.
int guildGetProgress(lua_State* L) {
    if (!inGuild(L))
        return 0;
    const FixtureGuild& guild = guildOf(L).guild();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"authority", guild.progress.authority},
             {"monthAuthority", guild.progress.monthAuthority},
             {"minAuthority", guild.progress.minAuthority},
             {"maxAuthority", guild.progress.maxAuthority},
             {"unlockedLevel", guild.progress.unlockedLevel},
             {"level", guild.level}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    // Money, so a number rather than an integer: the guild bank runs past what
    // a 32-bit price would hold, as guild.GetMoney already answers.
    lua_pushnumber(L, static_cast<lua_Number>(guild.progress.nextLevelPrice));
    lua_setfield(L, -2, "nextLevelPrice");
    return 1;
}

int guildGetLimits(lua_State* L) {
    // The loyalty range the docs state (1..100), the ceiling a guild can reach,
    // and how long a new member waits before wearing the tabard. None of these
    // is a fixture field: they are the RULES, the same for every guild, and a
    // fixture that could disagree with itself about them would be describing a
    // different game. `guildMemberDescrptionLimit` is spelled as the docs spell
    // it -- an addon reads the key the client sends.
    constexpr int kMinLoyalty = 1;
    constexpr int kMaxLoyalty = 100;
    constexpr int kMaxGuildLevel = 12;
    constexpr std::int64_t kTabardDelayMs = std::int64_t{7} * 24 * 60 * 60 * 1000; // a week
    const FixtureGuild& guild = guildOf(L).guild();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"guildMembersLimit", guild.membersLimit},
             {"guildMessageLimit", guild.messageLimit},
             {"guildMemberDescrptionLimit", guild.memberDescriptionLimit},
             {"guildDescriptionLimit", guild.descriptionLimit},
             {"minGuildLoyalty", kMinLoyalty},
             {"maxGuildLoyalty", kMaxLoyalty},
             {"maxGuildLevel", kMaxGuildLevel}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(kTabardDelayMs));
    lua_setfield(L, -2, "tabardDistributionDelayMs");
    // The same timeout as a record. The card names its fields "d, m, h, s",
    // which is days/hours/minutes/seconds in the order it writes them.
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"d", 7}, {"h", 0}, {"m", 0}, {"s", 0}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "tabardDistributionDelay");
    return 1;
}

// The writers a member with the right can use. Each changes the roster and is
// read back by the same call that shows it, which is the whole contract: an
// addon offering an edit box shows what it just saved.
int guildSetMessage(lua_State* L) {
    const std::optional<QString> text = asText(L, 1);
    if (!inGuild(L) || !text.has_value())
        return 0;
    worldOf(L).setGuildText(GuildText::Message, *text);
    return 0;
}

int guildSetMemberDescription(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    const std::optional<QString> text = asText(L, 2);
    if (ref && text)
        worldOf(L).setGuildText(GuildText::Member, *text, ref->member);
    return 0;
}

// ---- the estate: bank, talents, boss, hall, rewards -------------------------
//
// The half of the library that is not the roster. It arrived as one block
// because the client's own screens are one: the bank pays for the talents, the
// talents feed the boss, and the boss lives in the hall.

void pushGuildCurrency(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::Currency,
                   worldOf(L).resources().intern(ResourceKind::Currency, sysName,
                                                 ResourceInfo{.name = sysName,
                                                              .sysName = sysName}));
}

void pushGuildItem(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::Item,
                   worldOf(L).resources().intern(ResourceKind::Item, sysName,
                                                 ResourceInfo{.name = sysName,
                                                              .sysName = sysName}));
}

void pushGuildAbilityId(lua_State* L, const QString& sysName) {
    pushResourceId(L, ResourceKind::Ability,
                   worldOf(L).resources().intern(ResourceKind::Ability, sysName,
                                                 ResourceInfo{.name = sysName,
                                                              .sysName = sysName}));
}

// A list of resource ids of one kind, indexed the way its card asks.
template <ResourceKind Kind, int First>
void pushResourceList(lua_State* L, const QStringList& names) {
    lua_newtable(L);
    for (const auto& [at, name] : std::views::enumerate(names)) {
        pushResourceId(L, Kind,
                       worldOf(L).resources().intern(Kind, name,
                                                     ResourceInfo{.name = name, .sysName = name}));
        lua_rawseti(L, -2, static_cast<int>(at) + First);
    }
}

// ---- the bank ---------------------------------------------------------------

int guildGetBankInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"realMinimumTransaction", guild.bank.realMinimumTransaction},
             {"minimumTransaction", guild.bank.minimumTransaction},
             {"maximumTransaction", guild.bank.maximumTransaction},
             {"maximumGuildMoney", guild.bank.maximumGuildMoney}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"operationHistorySize", guild.bank.operationHistorySize},
             {"moneyHistorySize", guild.bank.moneyHistorySize},
             {"memberHistorySize", guild.bank.memberHistorySize},
             {"guildHistoryPageSize", guild.bank.guildHistoryPageSize},
             {"guildHistorySize", static_cast<int>(guild.operations.size())},
             {"storageTabsLimit", guild.bank.storageTabsLimit},
             {"storageTabSlots", guild.bank.storageTabSlots},
             {"storageTabNameLimit", guild.bank.storageTabNameLimit},
             {"storageTabColorsCount", guild.bank.storageTabColorsCount}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int guildGetItemsInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"operationHistorySize", guild.bank.operationHistorySize},
             {"guildHistoryPageSize", guild.bank.guildHistoryPageSize},
             {"guildHistorySize", static_cast<int>(guild.itemOperations.size())}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The member an operation names, when the roster still holds them.
void pushOperationActor(lua_State* L, const QString& name) {
    const std::optional<std::size_t> member = guildOf(L).byName(name);
    if (!member.has_value())
        return; // "если информация доступна" -- and here it is not
    pushGuildMemberId(L, *member);
    lua_setfield(L, -2, "actorMemberId");
}

constexpr auto kHistoryReady = "EVENT_GUILD_OPERATION_HISTORY_READY";
constexpr auto kSelfHistoryReady = "EVENT_GUILD_SELF_OPERATION_HISTORY_READY";
[[nodiscard]] std::optional<HistoryType> readHistoryType(lua_State* L) {
    if (lua_type(L, 1) != LUA_TNUMBER)
        return std::nullopt;
    for (const auto& [index, name] : std::views::enumerate(kHistoryTypes)) {
        lua_getglobal(L, name);
        const bool same = lua_rawequal(L, 1, -1) != 0;
        lua_pop(L, 1);
        if (same)
            return static_cast<HistoryType>(index);
    }
    return std::nullopt;
}

[[nodiscard]] std::size_t historySize(const FixtureGuild& guild, HistoryType type) {
    if (type == HistoryType::Money)
        return guild.operations.size();
    return static_cast<std::size_t>(std::ranges::count_if(
        guild.itemOperations, [type](const FixtureGuildItemOperation& item) {
            return item.vendor.isEmpty() == (type == HistoryType::Items);
        }));
}

void pushGuildRankSet(lua_State* L, const std::vector<int>& ranks) {
    lua_newtable(L);
    for (const int index : ranks)
        if (const auto* rank = guildOf(L).rank(index)) {
            pushRankResource(L, *rank);
            lua_pushboolean(L, 1);
            lua_rawset(L, -3);
        }
}

int guildGetGrantedItems(lua_State* L, std::span<const FixtureGuildGrantedItem> grants) {
    if (!inGuild(L))
        return 0;
    const auto& items = worldOf(L).items();
    lua_newtable(L);
    int index = 0;
    for (const auto& grant : grants) {
        const auto item = items.idBySysName(grant.item);
        if (!item)
            continue;
        lua_newtable(L);
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
        lua_setfield(L, -2, "id");
        pushGuildRankSet(L, grant.ranks);
        lua_setfield(L, -2, "ranks");
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

int guildHasStorage(lua_State* L) {
    lua_pushboolean(L, guildOf(L).guild().storageTabs.empty() ? 0 : 1);
    return 1;
}

int guildGetStorageTabsInfo(lua_State* L) {
    const auto& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    int index = 0;
    for (const auto& tab : guild.storageTabs) {
        lua_newtable(L);
        for (const auto& [name, value] : {std::pair{"index", tab.index}, {"color", tab.color},
                                         {"occupiedSlots", tab.occupiedSlots}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, name);
        }
        pushWString(L, tab.name);
        lua_setfield(L, -2, "name");
        pushGuildRankSet(L, tab.ranks);
        lua_setfield(L, -2, "ranks");
        pushGuildRankSet(L, tab.viewRanks);
        lua_setfield(L, -2, "viewRanks");
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

int guildGetStorageActiveTab(lua_State* L) {
    lua_pushinteger(L, guildOf(L).guild().storageActiveTab);
    return 1;
}

int guildSetStorageActiveTab(lua_State* L) {
    const int index = nonnegativeIndex(L, 1);
    auto& guild = guildOf(L);
    if (guild.storageTab(index) != nullptr)
        guild.setStorageActiveTab(index);
    return 0;
}

int guildSetStorageTabParams(lua_State* L) {
    auto& guild = guildOf(L);
    auto* tab = guild.storageTab(nonnegativeIndex(L, 1));
    const auto name = asText(L, 2);
    const auto* avatarRank = avatarGuildRank(L);
    if (tab == nullptr || !name || avatarRank == nullptr || !lua_istable(L, 4))
        return 0;
    lua_getglobal(L, "GUILD_MEMBER_RIGHT_MANAGE_GUILD_STORAGE");
    const bool allowed = hasGuildRight(L, *avatarRank, lua_gettop(L));
    lua_pop(L, 1);
    const auto& bank = guild.guild().bank;
    const int color = nonnegativeIndex(L, 3);
    if (!allowed || (bank.storageTabNameLimit > 0 && name->size() > bank.storageTabNameLimit) ||
        color < 0 || (bank.storageTabColorsCount > 0 && color >= bank.storageTabColorsCount))
        return 0;
    std::vector<int> ranks;
    for (const auto& [index, rank] : std::views::enumerate(guild.guild().ranks)) {
        pushRankResource(L, rank);
        lua_rawget(L, 4);
        if (lua_toboolean(L, -1) != 0)
            ranks.push_back(static_cast<int>(index));
        lua_pop(L, 1);
    }
    if (!std::ranges::contains(ranks, 0) || !std::ranges::contains(ranks, 1))
        return 0;
    tab->name = *name;
    tab->color = color;
    tab->ranks = std::move(ranks);
    return 0;
}

int guildGetHistoryInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [index, name] : std::views::enumerate(kHistoryTypes)) {
        lua_getglobal(L, name);
        lua_newtable(L);
        lua_pushinteger(L, static_cast<lua_Integer>(historySize(guild, static_cast<HistoryType>(index))));
        lua_setfield(L, -2, "size");
        lua_pushinteger(L, std::max(1, guild.bank.guildHistoryPageSize));
        lua_setfield(L, -2, "pageSize");
        lua_rawset(L, -3);
    }
    return 1;
}

void pushHistoryTime(lua_State* L, std::int64_t timeMs) {
    lua_pushnumber(L, static_cast<lua_Number>(timeMs));
    lua_setfield(L, -2, "timeMs");
}

void pushHistoryActor(lua_State* L, const QString& actor) {
    pushOperationActor(L, actor);
    if (!actor.isEmpty()) {
        pushWString(L, actor);
        lua_setfield(L, -2, "actorMemberName");
    }
}

enum class HistoryAudience : std::uint8_t { Guild, Self };

void pushMoneyHistoryRow(lua_State* L, const FixtureGuildOperation& line, HistoryAudience audience) {
    const bool own = audience == HistoryAudience::Self;
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(line.balanceChange));
    lua_setfield(L, -2, own ? "moneyChange" : "balanceChange");
    pushWString(L, line.comment);
    lua_setfield(L, -2, "comment");
    const char* const reason = enumName(kMoneyChangeReasonNames, line.reason);
    lua_getglobal(L, reason);
    lua_setfield(L, -2, own ? "changeReason" : "operationType");
    lua_pushstring(L, reason);
    lua_setfield(L, -2, own ? "sysChangeReason" : "sysOperationType");
    pushHistoryTime(L, line.timeMs);
    if (own)
        return;
    pushHistoryActor(L, line.actor);
    lua_newtable(L);
    int touched = 0;
    for (const QString& name : line.members) {
        lua_newtable(L);
        if (const auto member = guildOf(L).byName(name)) {
            pushGuildMemberId(L, *member);
            lua_setfield(L, -2, "id");
        }
        pushWString(L, name);
        lua_setfield(L, -2, "name");
        lua_rawseti(L, -2, ++touched);
    }
    lua_setfield(L, -2, "members");
    lua_newtable(L);
    for (const auto& [rank, held] : std::views::enumerate(line.ranks)) {
        lua_pushinteger(L, held);
        lua_rawseti(L, -2, static_cast<int>(rank) + 1);
    }
    lua_setfield(L, -2, "ranks");
    lua_newtable(L);
    for (const auto& [tabard, worn] : std::views::enumerate(line.tabards)) {
        lua_getglobal(L, worn.toUtf8().constData());
        lua_rawseti(L, -2, static_cast<int>(tabard) + 1);
    }
    lua_setfield(L, -2, "tabards");
}

void pushItemHistoryRow(lua_State* L, const FixtureGuildItemOperation& line, HistoryType type) {
    lua_newtable(L);
    pushHistoryTime(L, line.timeMs);
    pushHistoryActor(L, line.actor);
    if (!line.item.isEmpty()) {
        if (const auto id = worldOf(L).items().idBySysName(line.item)) {
            pushObjectId(L, ObjectSubject{ItemRef{.item = *id}});
            lua_setfield(L, -2, "itemId");
        }
    }
    if (type == HistoryType::Vendor) {
        pushWString(L, line.vendor);
        lua_setfield(L, -2, "vendorName");
    } else {
        const auto operation = line.operationType.isEmpty()
                                   ? QByteArray("ENUM_GuildItemOperationType_Deposit")
                                   : line.operationType.toUtf8();
        lua_getglobal(L, operation.constData());
        lua_setfield(L, -2, "operationType");
        lua_pushinteger(L, line.tabIndex);
        lua_setfield(L, -2, "tabIndex");
    }
}

template <HistoryAudience Audience>
int guildGetOperationHistory(lua_State* L) {
    if (!EventBus::fromLua(L).pushResponse(
            L, Audience == HistoryAudience::Self ? kSelfHistoryReady : kHistoryReady))
        return 0;
    lua_pushvalue(L, 1);
    lua_rawget(L, -2);
    return 1;
}

enum class HistoryOrder : std::uint8_t { Time, Avatar, Operation, Money, Vendor, Tab };

[[nodiscard]] std::optional<HistoryOrder> historyOrder(lua_State* L, HistoryType type) {
    const auto matches = [L](const char* name) {
        if (lua_type(L, 3) == LUA_TSTRING)
            return luaTextAt(L, 3) == QString::fromLatin1(name);
        lua_getglobal(L, name);
        const bool same = lua_rawequal(L, 3, -1) != 0;
        lua_pop(L, 1);
        return same;
    };
    if (type == HistoryType::Money) {
        constexpr auto fields = std::to_array({HistoryOrder::Time, HistoryOrder::Operation,
                                               HistoryOrder::Money, HistoryOrder::Avatar});
        for (const auto& [index, name] : std::views::enumerate(kGuildHistoryOrderNames))
            if (matches(name))
                return fields.at(static_cast<std::size_t>(index));
    } else {
        constexpr auto fields = std::to_array({HistoryOrder::Time, HistoryOrder::Vendor,
                                               HistoryOrder::Avatar, HistoryOrder::Operation,
                                               HistoryOrder::Tab});
        for (const auto& [index, name] : std::views::enumerate(kGuildItemsHistoryOrderNames)) {
            if (!matches(name))
                continue;
            const auto field = fields.at(static_cast<std::size_t>(index));
            const bool valid = type == HistoryType::Vendor
                                   ? field != HistoryOrder::Operation && field != HistoryOrder::Tab
                                   : field != HistoryOrder::Vendor;
            return valid ? std::optional{field} : std::nullopt;
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool moneyBefore(const FixtureGuildOperation& a, const FixtureGuildOperation& b,
                               HistoryOrder order) {
    switch (order) {
    case HistoryOrder::Money: return a.balanceChange < b.balanceChange;
    case HistoryOrder::Avatar: return a.actor < b.actor;
    case HistoryOrder::Operation: return a.reason < b.reason;
    default: return a.timeMs < b.timeMs;
    }
}

[[nodiscard]] bool itemBefore(const FixtureGuildItemOperation& a, const FixtureGuildItemOperation& b,
                              HistoryOrder order) {
    switch (order) {
    case HistoryOrder::Vendor: return a.vendor < b.vendor;
    case HistoryOrder::Avatar: return a.actor < b.actor;
    case HistoryOrder::Operation: return a.operationType < b.operationType;
    case HistoryOrder::Tab: return a.tabIndex < b.tabIndex;
    default: return a.timeMs < b.timeMs;
    }
}

int guildRequestOperationHistory(lua_State* L) {
    const auto type = readHistoryType(L);
    if (!type || lua_type(L, 2) != LUA_TNUMBER || lua_type(L, 4) != LUA_TBOOLEAN)
        return 0;
    const auto order = historyOrder(L, *type);
    const auto& guild = guildOf(L).guild();
    const int page = intFromStack(L, 2);
    if (!order || page < 1 || lua_tonumber(L, 2) != page)
        return 0;
    const auto pageSize = static_cast<std::size_t>(std::max(1, guild.bank.guildHistoryPageSize));
    const auto first = static_cast<std::size_t>(page - 1) * pageSize;
    const auto size = historySize(guild, *type);
    if (!guild.exists || first >= size)
        return 0;
    const auto last = std::min(first + pageSize, size);
    const bool reverse = lua_toboolean(L, 4) != 0;
    lua_newtable(L);
    for (const auto& [key, index] : {std::pair{"historyType", 1}, {"page", 2},
                                     {"orderBy", 3}, {"rearOrder", 4}}) {
        lua_pushvalue(L, index);
        lua_setfield(L, -2, key);
    }
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_newtable(L);
    if (*type == HistoryType::Money) {
        std::vector<std::reference_wrapper<const FixtureGuildOperation>> rows(
            guild.operations.begin(), guild.operations.end());
        std::ranges::stable_sort(rows, [order, reverse](const auto& a, const auto& b) {
            return reverse ? moneyBefore(b, a, *order) : moneyBefore(a, b, *order);
        });
        for (auto index = first; index < last; ++index) {
            pushMoneyHistoryRow(L, rows.at(index), HistoryAudience::Guild);
            lua_rawseti(L, -2, static_cast<int>(index - first) + 1);
        }
    } else {
        std::vector<std::reference_wrapper<const FixtureGuildItemOperation>> rows;
        for (const auto& row : guild.itemOperations)
            if (row.vendor.isEmpty() == (*type == HistoryType::Items))
                rows.emplace_back(row);
        std::ranges::stable_sort(rows, [order, reverse](const auto& a, const auto& b) {
            return reverse ? itemBefore(b, a, *order) : itemBefore(a, b, *order);
        });
        for (auto index = first; index < last; ++index) {
            pushItemHistoryRow(L, rows.at(index), *type);
            lua_rawseti(L, -2, static_cast<int>(index - first) + 1);
        }
    }
    lua_rawset(L, -3);
    EventBus::fromLua(L).postWithResponse(L, kHistoryReady);
    return 0;
}

int guildRequestSelfOperationHistory(lua_State* L) {
    if (readHistoryType(L) != HistoryType::Money || !guildOf(L).guild().exists)
        return 0;
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "historyType");
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_newtable(L);
    const auto& avatar = worldOf(L).avatar().name;
    int index = 0;
    for (const auto& line : guildOf(L).guild().operations) {
        if (line.actor == avatar || line.members.contains(avatar)) {
            pushMoneyHistoryRow(L, line, HistoryAudience::Self);
            lua_rawseti(L, -2, ++index);
        }
    }
    lua_rawset(L, -3);
    EventBus::fromLua(L).postWithResponse(L, kSelfHistoryReady);
    return 0;
}

int guildGetMemberBalance(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    const FixtureGuildMember* const member =
        ref.has_value() ? guildOf(L).at(ref->member) : nullptr;
    if (member == nullptr)
        return 0;
    lua_pushnumber(L, static_cast<lua_Number>(guildOf(L).balanceOf(member->name)));
    return 1;
}

int guildGetMemberDescriptionById(lua_State* L) {
    const FixtureGuildMember* const member = memberAt(L, 1);
    if (member == nullptr)
        return 0;
    pushWString(L, member->description);
    return 1;
}

// ---- the talent fields ------------------------------------------------------

int guildGetCommonTalentsInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"fieldsCount", static_cast<int>(guild.talentFields.size())},
             {"rowsCount", guild.talentRows},
             {"columnsCount", guild.talentColumns}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, sysName] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"learnTalentCurrency", &guild.learnTalentCurrency},
             {"dropTalentCurrency", &guild.dropTalentCurrency}}) {
        if (sysName->isEmpty())
            continue; // "CurrencyId or nil"
        pushGuildCurrency(L, *sysName);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int guildGetFieldInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    const FixtureGuildField* const field = atOrNull(guild.talentFields, indexArgument(L, 1));
    if (field == nullptr)
        return 0;
    lua_newtable(L);
    pushWString(L, field->name);
    lua_setfield(L, -2, "name");
    if (!field->description.isEmpty()) {
        pushWString(L, field->description);
        lua_setfield(L, -2, "description");
    }
    if (!field->icon.empty()) {
        pushTextureId(L, nullptr, field->icon);
        lua_setfield(L, -2, "image");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"startRow", field->startRow}, {"startColumn", field->startColumn}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The three coordinates every talent reader takes, read once.
struct TalentCell {
    int field = 0;
    int row = 0;
    int column = 0;
};

[[nodiscard]] TalentCell cellAt(lua_State* L, int at) {
    return TalentCell{.field = indexArgument(L, at),
                      .row = indexArgument(L, at + 1),
                      .column = indexArgument(L, at + 2)};
}

int guildGetTalentInfo(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    const GuildWorld& guild = guildOf(L);
    const FixtureGuildTalent* const talent = guild.talent(cell.field, cell.row, cell.column);
    if (talent == nullptr)
        return 0; // "nil в случае, если таланта в данной ячейке не существует"
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"field", talent->field},
             {"row", talent->row},
             {"column", talent->column},
             {"groupQuality", talent->quality}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    const bool empty = talent->ability.isEmpty();
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"canUpdate", !talent->learned && !talent->locked && !empty},
             {"isStart", talent->start},
             {"isStored", guild.isStored(cell.field, cell.row, cell.column)},
             {"isLocked", talent->locked},
             {"isEmpty", empty},
             {"isLearned", talent->learned}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    if (!talent->group.isEmpty()) {
        pushLuaText(L, talent->group);
        lua_setfield(L, -2, "groupName"); // "string or nil"
    }
    if (!empty) {
        pushGuildAbilityId(L, talent->ability);
        lua_setfield(L, -2, "abilityId");
    }
    return 1;
}

int guildGetAbilityInfo(lua_State* L) {
    const ResourceInfo* const info = resourceIdAt(L, 1, ResourceKind::Ability);
    const FixtureGuildAbility* const ability =
        info == nullptr ? nullptr : guildOf(L).ability(info->sysName);
    if (ability == nullptr)
        return 0;
    lua_newtable(L);
    pushGuildAbilityId(L, ability->sysName);
    lua_setfield(L, -2, "id");
    pushWString(L, ability->name);
    lua_setfield(L, -2, "name");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"description", &ability->description},
             {"shortDescription", &ability->shortDescription}}) {
        if (text->isEmpty())
            continue; // "ValuedText or nil"
        pushPlainValuedText(L, *text);
        lua_setfield(L, -2, key);
    }
    lua_pushinteger(L, ability->rank);
    lua_setfield(L, -2, "rank");
    pushLuaText(L, ability->sysInfo);
    lua_setfield(L, -2, "sysInfo");
    if (!ability->spells.isEmpty()) {
        pushResourceList<ResourceKind::Spell, 1>(L, ability->spells);
        lua_setfield(L, -2, "spells"); // "or nil если не задано ни единого"
    }
    if (!ability->icon.empty()) {
        pushTextureId(L, nullptr, ability->icon);
        lua_setfield(L, -2, "texture");
    }
    return 1;
}

int guildGetTalentsByGroup(lua_State* L) {
    const QString group = checkLuaText(L, 1);
    const FixtureGuild& guild = guildOf(L).guild();
    lua_newtable(L);
    int at = 0;
    for (const FixtureGuildTalent& talent : guild.talents) {
        if (talent.group != group)
            continue;
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"field", talent.field}, {"row", talent.row}, {"column", talent.column}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int guildCanLearnTalent(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    const GuildWorld& world = guildOf(L);
    const FixtureGuild& guild = world.guild();
    const FixtureGuildTalent* const talent = world.talent(cell.field, cell.row, cell.column);
    if (talent == nullptr)
        return 0;
    const bool can = !talent->learned && !talent->locked && !talent->ability.isEmpty();
    lua_newtable(L);
    lua_pushboolean(L, can ? 1 : 0);
    lua_setfield(L, -2, "result");
    lua_newtable(L);
    // "nearFieldClosed: true если РЯДОМ нет открытых талантов" -- the rule that
    // makes the tree a tree, checked against the four neighbours.
    bool neighbour = talent->start;
    for (const FixtureGuildTalent& other : guild.talents) {
        if (!other.learned || other.field != talent->field)
            continue;
        const int rows = std::abs(other.row - talent->row);
        const int columns = std::abs(other.column - talent->column);
        neighbour = neighbour || (rows + columns == 1);
    }
    lua_pushboolean(L, neighbour ? 0 : 1);
    lua_setfield(L, -2, "nearFieldClosed");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"talentsPoint", guild.talentPoints},
             {"talentsPointRequired", 1},
             {"experience", static_cast<int>(guild.experience)},
             {"experienceRequired", 0}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    if (!guild.learnTalentCurrency.isEmpty()) {
        pushGuildCurrency(L, guild.learnTalentCurrency);
        lua_setfield(L, -2, "requiredCurrency");
    }
    lua_setfield(L, -2, "requirements");
    return 1;
}

// "result: можно ли сбросить ... talents: таланты, которые удалятся" -- two
// values, and the second one is the cells that hang off this one.
int guildCanDropTalent(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    const GuildWorld& world = guildOf(L);
    const FixtureGuildTalent* const talent = world.talent(cell.field, cell.row, cell.column);
    const bool can = talent != nullptr && talent->learned && !talent->start;
    lua_pushboolean(L, can ? 1 : 0);
    if (!can)
        return 1;
    lua_newtable(L);
    int at = 0;
    for (const FixtureGuildTalent& other : world.guild().talents) {
        if (!other.learned || other.field != talent->field || &other == talent)
            continue;
        if (std::abs(other.row - talent->row) + std::abs(other.column - talent->column) != 1)
            continue;
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"field", other.field}, {"row", other.row}, {"column", other.column}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, at++);
    }
    return 2;
}

int guildGetDropTalentCost(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(guildOf(L).guild().dropTalentCost));
    return 1;
}

int guildGetStoredTalentsCount(lua_State* L) {
    lua_pushinteger(L, guildOf(L).storedCount());
    return 1;
}

int guildIsStoredTalent(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    lua_pushboolean(L, guildOf(L).isStored(cell.field, cell.row, cell.column) ? 1 : 0);
    return 1;
}

int guildStoreTalent(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    WorldHost& world = worldOf(L);
    if (world.guild().storeTalent(cell.field, cell.row, cell.column))
        world.fireEvent("EVENT_GUILD_TALENTS_CHANGED");
    return 0;
}

int guildClearStoredTalents(lua_State* L) {
    WorldHost& world = worldOf(L);
    std::optional<std::array<int, 3>> cell;
    if (!lua_isnoneornil(L, 1)) {
        const TalentCell named = cellAt(L, 1);
        cell = std::array<int, 3>{named.field, named.row, named.column};
    }
    if (world.guild().clearStored(cell))
        world.fireEvent("EVENT_GUILD_TALENTS_CHANGED");
    return 0;
}

int guildApplyStoredTalents(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.guild().applyStored() > 0)
        world.fireEvent("EVENT_GUILD_TALENTS_CHANGED");
    return 0;
}

int guildDropTalent(lua_State* L) {
    const TalentCell cell = cellAt(L, 1);
    WorldHost& world = worldOf(L);
    if (world.guild().dropTalent(cell.field, cell.row, cell.column))
        world.fireEvent("EVENT_GUILD_TALENTS_CHANGED");
    return 0;
}

// ---- what the guild has and grants -----------------------------------------

int guildGetSeasonProgress(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"bonusPool", guild.season.bonusPool},
             {"authority", guild.season.authority},
             {"secureAuthority", guild.season.secureAuthority},
             {"maxAuthority", guild.season.maxAuthority},
             {"minAuthority", guild.season.minAuthority},
             {"unlockedLevel", guild.season.unlockedLevel},
             {"level", guild.season.level}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int guildGetBossInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    lua_pushboolean(L, guild.boss.exists ? 1 : 0);
    lua_setfield(L, -2, "hasBoss");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"experience", guild.boss.experience}, {"gearScore", guild.boss.gearScore}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    if (!guild.boss.exists)
        return 1; // the four "or nil" fields belong to a boss that is there
    pushWString(L, guild.boss.name);
    lua_setfield(L, -2, "name");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"maxAvailableAbilities", guild.boss.maxAvailableAbilities},
             {"currentState", guild.boss.currentState}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    lua_newtable(L);
    for (const auto& [at, state] : std::views::enumerate(guild.boss.states)) {
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"experienceRequired", state.experienceRequired},
                 {"maxAvailableAbilities", state.maxAvailableAbilities}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная с 1"
    }
    lua_setfield(L, -2, "states");
    return 1;
}

int guildGetRootInfo(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [key, sysName] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"championTabard", &guild.championTabardItem}, {"tabard", &guild.tabardItem}}) {
        if (sysName->isEmpty())
            continue;
        pushGuildItem(L, *sysName);
        lua_setfield(L, -2, key);
    }
    if (guild.bannerItems.isEmpty())
        return 1; // "banners: table or nil"
    lua_newtable(L);
    for (const auto& [at, banner] : std::views::enumerate(guild.bannerItems)) {
        lua_newtable(L);
        pushGuildItem(L, banner);
        lua_setfield(L, -2, "previewItem");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "banners");
    return 1;
}

int guildGetRewards(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_newtable(L);
    for (const auto& [at, reward] : std::views::enumerate(guild.rewards)) {
        lua_newtable(L);
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"level", reward.level}, {"amount", reward.amount}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        pushWString(L, reward.name);
        lua_setfield(L, -2, "name");
        pushWString(L, reward.description);
        lua_setfield(L, -2, "description");
        if (!reward.icon.empty()) {
            pushTextureId(L, nullptr, reward.icon);
            lua_setfield(L, -2, "image");
        }
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

int guildGetMissions(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (guild.missions.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, mission] : std::views::enumerate(guild.missions)) {
        lua_newtable(L);
        pushGuildCurrency(L, mission.currency);
        lua_setfield(L, -2, "currency");
        lua_pushinteger(L, mission.softCap);
        lua_setfield(L, -2, "softCap");
        pushWString(L, mission.name);
        lua_setfield(L, -2, "name");
        pushWString(L, mission.description);
        lua_setfield(L, -2, "description");
        if (!mission.icon.empty()) {
            pushTextureId(L, nullptr, mission.icon);
            lua_setfield(L, -2, "image");
        }
        // "reward: аналогично avatar.GetQuestReward( questId )".
        lua_newtable(L);
        lua_pushnumber(L, static_cast<lua_Number>(mission.rewardMoney));
        lua_setfield(L, -2, "money");
        lua_pushnumber(L, static_cast<lua_Number>(mission.rewardExperience));
        lua_setfield(L, -2, "experience");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"loyalty", mission.rewardLoyalty},
                 {"authority", mission.rewardAuthority},
                 {"mandatoryItemsCount", 0},
                 {"selectableItemsCount", 0}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        for (const char* const key : {"mandatoryItems", "selectableItems"}) {
            lua_newtable(L);
            lua_setfield(L, -2, key);
        }
        lua_setfield(L, -2, "reward");
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированная с 1"
    }
    return 1;
}

int guildGetMounts(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (guild.mounts.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, mount] : std::views::enumerate(guild.mounts)) {
        lua_newtable(L);
        pushGuildItem(L, mount.item);
        lua_setfield(L, -2, "id");
        std::vector<int> allowed;
        for (const auto& [rank, value] : std::views::enumerate(mount.ranks))
            if (value >= 0)
                allowed.push_back(static_cast<int>(rank));
        pushGuildRankSet(L, allowed);
        lua_setfield(L, -2, "ranks");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

// Both currency lists, which differ only in what they mean and how they index.
enum class Currencies : std::uint8_t { All, Profitable };

template <Currencies Which>
int guildGetCurrencies(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    const QStringList& names =
        Which == Currencies::Profitable ? guild.profitableCurrencies : guild.currencies;
    if (Which == Currencies::Profitable && names.isEmpty())
        return 0; // "table of CurrencyId or nil"
    pushResourceList<ResourceKind::Currency, 1>(L, names);
    return 1;
}

int guildGetBuffs(lua_State* L) {
    // "table of ObjectId - список идентификаторов бафов НА ОБЪЕКТЕ": the guild's
    // buffs hang on the avatar, so these are the ids the roster already holds.
    const WorldRoster::UnitSlot* const avatar = worldOf(L).roster().find(
        worldOf(L).roster().avatarId());
    const QStringList& wanted = guildOf(L).guild().buffs;
    lua_newtable(L);
    if (avatar == nullptr)
        return 1;
    int at = 0;
    for (const WorldRoster::BuffSlot& buff : avatar->buffs) {
        if (!wanted.contains(buff.buff.sysName))
            continue;
        pushObjectId(L, avatar->id, buff.id);
        lua_rawseti(L, -2, at++); // "индексированный с 0"
    }
    return 1;
}

// The two tabard counters, keyed BY THE TYPE ("проиндексированными по типу
// награды") rather than listed.
enum class Tabards : std::uint8_t { All, Distributed };

template <Tabards Which>
int guildGetTabards(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    const auto& counts =
        Which == Tabards::Distributed ? guild.distributedTabards : guild.tabards;
    lua_newtable(L);
    for (const auto& [name, count] : counts) {
        for (const auto& [at, tabard] : std::views::enumerate(kTabardTypeNames)) {
            if (name != QLatin1StringView(tabard))
                continue;
            lua_pushinteger(L, count);
            lua_rawseti(L, -2, static_cast<int>(at));
        }
    }
    return 1;
}

int guildGetTabardBonus(lua_State* L) {
    const FixtureTabardBonus& bonus = guildOf(L).guild().tabardBonus;
    lua_newtable(L);
    lua_pushinteger(L, bonus.alchemyDurationPercent);
    lua_setfield(L, -2, "alchemyDurationPercent");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"characteristicBonus", bonus.characteristicBonus},
             {"characteristicPercent", bonus.characteristicPercent},
             {"reputationBonus", bonus.reputationBonus},
             {"reputationPercent", bonus.reputationPercent}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int guildGetRewardFactor(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists)
        return 0;
    lua_pushnumber(L, guild.rewardFactor);
    return 1;
}

// The two times. Creation is a full date record; the enable time is three
// numbers, and the cards ask for them differently.
int guildGetCreationTime(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists || guild.creationTimeMs == 0)
        return 0;
    pushFullDateTime(L, guild.creationTimeMs);
    return 1;
}

int guildGetEnableTime(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    if (!guild.exists || guild.enableTimeMs == 0)
        return 0;
    pushFullDateTime(L, guild.enableTimeMs);
    // The card asks for y/m/d only, and the full record already carries them.
    return 1;
}

enum class RenameQuestion : std::uint8_t { Can, Needs };

template <RenameQuestion Which>
int guildRenameFlag(lua_State* L) {
    const FixtureGuild& guild = guildOf(L).guild();
    lua_pushboolean(L, (Which == RenameQuestion::Can ? guild.canRename : guild.needRename) ? 1 : 0);
    return 1;
}

// ---- the writers ------------------------------------------------------------

int guildChangeRank(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    if (ref)
        worldOf(L).changeGuildRank(ref->member, nonnegativeIndex(L, 2));
    return 0;
}

int guildCanDistributeTabard(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    lua_pushboolean(L, ref.has_value() && guildOf(L).canDistributeTabard(ref->member) ? 1 : 0);
    return 1;
}

int guildDistributeTabard(lua_State* L) {
    const auto ref = objectIdGuildMemberAt(L, 1);
    const auto which = static_cast<std::size_t>(nonnegativeIndex(L, 2));
    if (!ref || which >= kTabardTypeNames.size())
        return 0;
    auto& world = worldOf(L);
    if (!world.guild().distributeTabard(ref->member,
                                        QString::fromUtf8(nameAt(kTabardTypeNames, which))))
        return 0;
    const auto& member = *world.guild().at(ref->member);
    EventPayload payload;
    payload.set("id", SubjectRef{.subject = *ref}).set("name", Wide{.text = member.name});
    if (const auto player = world.guildPlayer(member))
        payload.set("playerId", ObjectRef{.unit = *player});
    world.fireEvent("EVENT_GUILD_MEMBER_TABARD_CHANGED", payload);
    world.announceGuildMember(ref->member);
    world.fireEvent("EVENT_GUILD_TABARDS_CHANGED");
    return 0;
}

constexpr std::array kDirections{"ENUM_TransferMoneyOperationDirection_Avatar2GuildBank",
                                 "ENUM_TransferMoneyOperationDirection_GuildBank2Avatar"};

void announceBankOperation(WorldHost& world, const QString& operation, bool success) {
    world.fireEvent(
        "EVENT_GUILD_BANK_OPERATION_RESULT",
        EventPayload{}.set("sysOperationType", Ascii{.text = operation}).set("success", success));
}

int guildTransferMoney(lua_State* L) {
    const auto sum = int64FromStack(L, 1);
    const int reason = nonnegativeIndex(L, 2);
    const int direction = nonnegativeIndex(L, 3);
    WorldHost& world = worldOf(L);
    const bool done =
        inGuild(L) && reason >= 0 && std::cmp_less(reason, kMoneyChangeReasonNames.size()) &&
        direction >= 0 && std::cmp_less(direction, kDirections.size()) &&
        world.guild().transferMoney(sum, static_cast<MoneyChangeReason>(reason),
                                    static_cast<MoneyDirection>(direction),
                                    asText(L, 4).value_or(QString()), world.avatar().name,
                                    base::addSaturating(world.settings().epochMs, world.nowMs()));
    if (done) {
        world.fireEvent("EVENT_GUILD_BANK_MONEY_CHANGED");
        world.fireEvent("EVENT_GUILD_BANK_HISTORY_CHANGED");
    }
    announceBankOperation(world, QStringLiteral("ENUM_GuildBankOperation_TransferMoney"), done);
    return 0;
}

int guildCorrectMemberBalance(lua_State* L) {
    const std::optional<GuildMemberRef> ref = objectIdGuildMemberAt(L, 1);
    const FixtureGuildMember* const member =
        ref.has_value() ? guildOf(L).at(ref->member) : nullptr;
    if (member == nullptr)
        return 0;
    WorldHost& world = worldOf(L);
    if (world.guild().correctBalance(
            member->name, int64FromStack(L, 2), asText(L, 3).value_or(QString()),
            base::addSaturating(world.settings().epochMs, world.nowMs()))) {
        world.fireEvent("EVENT_GUILD_MEMBER_BALANCE_CHANGED",
                        EventPayload{}.set("id", SubjectRef{.subject = *ref}));
        world.fireEvent("EVENT_GUILD_BANK_HISTORY_CHANGED");
    }
    return 0;
}

// The two lists a fund-raising call carries: ranks by index, tabards by their
// constant.
[[nodiscard]] std::vector<int> intListAt(lua_State* L, int at) {
    std::vector<int> values;
    if (lua_type(L, at) != LUA_TTABLE)
        return values;
    lua_pushnil(L);
    while (lua_next(L, at) != 0) {
        values.push_back(intFromStack(L, -1));
        lua_pop(L, 1);
    }
    return values;
}

int guildRaiseFunds(lua_State* L) {
    WorldHost& world = worldOf(L);
    QStringList tabards;
    for (const int type : intListAt(L, 4))
        if (type >= 0 && std::cmp_less(type, kTabardTypeNames.size()))
            tabards << QString::fromUtf8(nameAt(kTabardTypeNames, static_cast<std::size_t>(type)));
    std::vector<int> ranks;
    if (lua_istable(L, 3)) {
        const auto count = static_cast<int>(lua_objlen(L, 3));
        const auto& available = world.guild().guild().ranks;
        for (int index = 1; index <= count; ++index) {
            lua_rawgeti(L, 3, index);
            if (const auto* resource = resourceIdAt(L, -1, ResourceKind::GuildRank)) {
                const auto found = std::ranges::find(available, resource->sysName, &FixtureGuildRank::sysName);
                if (found != available.end())
                    ranks.push_back(static_cast<int>(found - available.begin()));
            }
            lua_pop(L, 1);
        }
    }
    const bool done =
        inGuild(L) &&
        world.guild().raiseFunds(int64FromStack(L, 1), asText(L, 2).value_or(QString()),
                                 std::move(ranks), std::move(tabards), world.avatar().name,
                                 base::addSaturating(world.settings().epochMs, world.nowMs()));
    if (done)
        world.fireEvent("EVENT_GUILD_BANK_HISTORY_CHANGED");
    announceBankOperation(world, QStringLiteral("ENUM_GuildBankOperation_RaiseFunds"), done);
    return 0;
}

int guildSetMinimumTransaction(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (inGuild(L) && world.guild().setMinimumTransaction(int64FromStack(L, 1))) {
        world.fireEvent("EVENT_GUILD_BANK_MINIMUM_TRANSACTION_CHANGED");
        world.fireEvent("EVENT_GUILD_BANK_CHANGED");
    }
    return 0;
}

int guildSetDescription(lua_State* L) {
    if (const auto text = asText(L, 1))
        worldOf(L).setGuildText(GuildText::Description, *text);
    return 0;
}

int guildRename(lua_State* L) {
    WorldHost& world = worldOf(L);
    const bool needed = world.guild().guild().needRename;
    if (world.guild().rename(asText(L, 1).value_or(QString()))) {
        world.fireEvent("EVENT_GUILD_NAME_CHANGED");
        if (needed)
            world.fireEvent("EVENT_GUILD_NEED_RENAME_CHANGED");
    }
    return 0;
}

enum class Answer : std::uint8_t { Accept, Decline };

template <Answer Which>
int guildAnswerInvitation(lua_State* L) {
    WorldHost& world = worldOf(L);
    const auto inviter = world.guild().guild().invitedBy;
    if (!world.guild().answerInvitation(Which == Answer::Accept))
        return 0;
    if constexpr (Which == Answer::Accept) {
        world.fireEvent("EVENT_GUILD_ACCEPTED",
                        EventPayload{}
                            .set("inviter", Wide{.text = inviter})
                            .set("invitee", Wide{.text = world.avatar().name})
                            .set("guild", Wide{.text = world.guild().guild().name}));
        world.fireEvent("EVENT_GUILD_APPEARED");
    }
    world.fireEvent("EVENT_GUILD_INFO_CHANGED");
    return 0;
}

int guildCreateHall(lua_State* L) {
    auto& world = worldOf(L);
    if (world.guild().createHall(asText(L, 1).value_or(QString())))
        world.fireEvent("EVENT_GUILD_HALL_STATE_CHANGED");
    return 0;
}

[[nodiscard]] bool hasGuildCharter(lua_State* L) {
    const auto id = objectIdItemAt(L, 1);
    if (!id)
        return false;
    const auto& items = worldOf(L).items();
    const auto* item = items.find(*id);
    const auto placement = items.placementOf(*id);
    return item != nullptr && item->kinds.guildCreator && placement &&
           placement->container == ItemContainer::Inventory;
}

int guildCanCreateHere(lua_State* L) {
    worldOf(L).fireEvent("EVENT_CAN_CREATE_GUILD_HERE_RESPONSE",
                         EventPayload{}.set("success", !inGuild(L) && hasGuildCharter(L)));
    return 0;
}

int guildCreate(lua_State* L) {
    auto& world = worldOf(L);
    if (!hasGuildCharter(L))
        return 0;
    const auto name = asText(L, 2).value_or(QString());
    if (name.trimmed().isEmpty()) {
        world.fireEvent(
            "EVENT_GUILD_NAME_NOT_AVAILABLE",
            EventPayload{}
                .set("name", Wide{.text = name})
                .set("sysNameErrorKind",
                     Ascii{.text = QStringLiteral("ENUM_InvalidNameKind_InvalidLength")})
                .set("notAllowedSubstring", Wide{.text = QString()}));
        return 0;
    }
    if (world.guild().create(name, world.avatar().name,
                             base::addSaturating(world.settings().epochMs, world.nowMs()))) {
        world.fireEvent("EVENT_GUILD_CREATED",
                        EventPayload{}
                            .set("guildName", Wide{.text = name})
                            .set("leaderName", Wide{.text = world.avatar().name}));
        world.fireEvent("EVENT_GUILD_APPEARED");
    }
    return 0;
}

int guildInvite(lua_State* L) {
    if (!LuaInputScope::insideMouseButton(L))
        return 0;
    auto& world = worldOf(L);
    auto name = asText(L, 1).value_or(QString());
    if (const auto id = objectIdUnitAt(L, 1)) {
        const auto* unit = world.roster().find(*id);
        if (!unit || !unit->unit.player)
            return 0;
        name = unit->unit.name;
    }
    if (name.isEmpty())
        return 0;
    const auto* rank = avatarGuildRank(L);
    lua_getglobal(L, "GUILD_MEMBER_RIGHT_RECRUIT");
    const bool allowed = rank != nullptr && hasGuildRight(L, *rank, lua_gettop(L));
    lua_pop(L, 1);
    if (!allowed) {
        world.fireEvent(
            "EVENT_GUILD_FAILED",
            EventPayload{}.set(
                "sysCause", Ascii{.text = QStringLiteral("ENUM_GUILD_RESULT_NOT_ENOUGH_RIGHTS")}));
    } else if (world.guild().byName(name)) {
        world.fireEvent("EVENT_GUILD_ALREADY_IN_GUILD",
                        EventPayload{}.set("declinerName", Wide{.text = name}));
    } else {
        // No peer can accept a new invitation in a single-player run.
        world.fireEvent("EVENT_GUILD_DECLINE",
                        EventPayload{}.set("declinerName", Wide{.text = name}));
    }
    return 0;
}

int guildEnableProgressReply(lua_State* L) {
    if (lua_isboolean(L, 1) &&
        EventBus::fromLua(L).pushResponse(L, "EVENT_GUILD_ENABLE_PROGRESS_REQUEST") &&
        lua_istable(L, -1)) {
        lua_getfield(L, -1, "accepted");
        const bool pending = lua_isnil(L, -1);
        lua_pop(L, 1);
        if (pending) {
            lua_pushvalue(L, 1);
            lua_setfield(L, -2, "accepted");
        }
    }
    return 0;
}

} // namespace

void installGuildLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    installLibrary(L, "guild",
                   {{"IsExist", guildIsExist},
                    {"GetName", guildGetName},
                    {"GetDescription", guildText<&FixtureGuild::description>},
                    {"GetMessage", guildText<&FixtureGuild::message>},
                    {"GetMoney", guildGetMoney},
                    {"GetMembers", guildGetMembers},
                    {"GetMemberInfo", guildGetMemberInfo},
                    {"GetMember", guildGetMember},
                    {"GetAvatarMemberId", guildGetAvatarMemberId},
                    {"GetLeader", guildGetLeader},
                    {"IsLeader", guildIsLeader},
                    {"GetRank", guildGetRank},
                    {"GetRanksCount", guildGetRanksCount},
                    {"GetRankInfo", guildGetRankInfo},
                    {"GetRights", guildGetRights},
                    {"HasRight", guildHasRight},
                    {"GetAbilities",
                     [](lua_State* state) {
                         return guildGetGrantedItems(state, guildOf(state).guild().abilityItems);
                     }},
                    {"GetSpells",
                     [](lua_State* state) {
                         return guildGetGrantedItems(state, guildOf(state).guild().spellItems);
                     }},
                    {"GetTitles",
                     [](lua_State* state) {
                         return guildGetGrantedItems(state, guildOf(state).guild().titleItems);
                     }},
                    {"GetLifestyle",
                     [](lua_State* state) {
                         return guildGetGrantedItems(state, guildOf(state).guild().lifestyleItems);
                     }},
                    {"HasStorage", guildHasStorage},
                    {"GetStorageTabsInfo", guildGetStorageTabsInfo},
                    {"GetStorageActiveTab", guildGetStorageActiveTab},
                    {"SetStorageActiveTab", guildSetStorageActiveTab},
                    {"SetStorageTabParams", guildSetStorageTabParams},
                    {"GetLimits", guildGetLimits},
                    {"SetMessage", guildSetMessage},
                    {"SetMemberDescription", guildSetMemberDescription},
                    {"GetProgress", guildGetProgress},
                    // ---- the estate --------------------------------------------------
                    {"GetBankInfo", guildGetBankInfo},
                    {"GetItemsInfo", guildGetItemsInfo},
                    {"GetHistoryInfo", guildGetHistoryInfo},
                    {"GetOperationHistory", guildGetOperationHistory<HistoryAudience::Guild>},
                    {"GetSelfOperationHistory", guildGetOperationHistory<HistoryAudience::Self>},
                    {"RequestOperationHistory", guildRequestOperationHistory},
                    {"RequestSelfOperationHistory", guildRequestSelfOperationHistory},
                    {"GetMemberBalance", guildGetMemberBalance},
                    {"GetMemberDescription", guildGetMemberDescriptionById},
                    {"GetCommonTalentsInfo", guildGetCommonTalentsInfo},
                    {"GetFieldInfo", guildGetFieldInfo},
                    {"GetTalentInfo", guildGetTalentInfo},
                    {"GetAbilityInfo", guildGetAbilityInfo},
                    {"GetTalentsByGroup", guildGetTalentsByGroup},
                    {"CanLearnTalent", guildCanLearnTalent},
                    {"CanDropTalent", guildCanDropTalent},
                    {"GetDropTalentCost", guildGetDropTalentCost},
                    {"GetStoredTalentsCount", guildGetStoredTalentsCount},
                    {"IsStoredTalent", guildIsStoredTalent},
                    {"StoreTalent", guildStoreTalent},
                    {"ClearStoredTalents", guildClearStoredTalents},
                    {"ApplyStoredTalents", guildApplyStoredTalents},
                    {"DropTalent", guildDropTalent},
                    {"GetSeasonProgress", guildGetSeasonProgress},
                    {"GetBossInfo", guildGetBossInfo},
                    {"GetRootInfo", guildGetRootInfo},
                    {"GetRewards", guildGetRewards},
                    {"GetMissions", guildGetMissions},
                    {"GetMounts", guildGetMounts},
                    {"GetCurrencies", guildGetCurrencies<Currencies::All>},
                    {"GetProfitableCurrencies", guildGetCurrencies<Currencies::Profitable>},
                    {"GetBuffs", guildGetBuffs},
                    {"GetTabards", guildGetTabards<Tabards::All>},
                    {"GetDistributedTabards", guildGetTabards<Tabards::Distributed>},
                    {"GetTabardBonus", guildGetTabardBonus},
                    {"GetRewardFactor", guildGetRewardFactor},
                    {"GetCreationTime", guildGetCreationTime},
                    {"GetEnableTime", guildGetEnableTime},
                    {"CanRename", guildRenameFlag<RenameQuestion::Can>},
                    {"IsNeedRename", guildRenameFlag<RenameQuestion::Needs>},
                    {"ChangeRank", guildChangeRank},
                    {"CanDistributeTabard", guildCanDistributeTabard},
                    {"DistributeTabard", guildDistributeTabard},
                    {"TransferMoney", guildTransferMoney},
                    {"CorrectMemberBalance", guildCorrectMemberBalance},
                    {"RaiseFunds", guildRaiseFunds},
                    {"SetMinimumTransaction", guildSetMinimumTransaction},
                    {"SetDescription", guildSetDescription},
                    {"Rename", guildRename},
                    {"Accept", guildAnswerInvitation<Answer::Accept>},
                    {"Decline", guildAnswerInvitation<Answer::Decline>},
                    // The five that ask a server this run does not have. Each says so once
                    // rather than accepting the press and doing nothing.
                    {"Invite", guildInvite},
                    {"InviteByName", guildInvite},
                    {"Create", guildCreate},
                    {"CreateGuildHall", guildCreateHall},
                    {"CanCreateGuildHereRequest", guildCanCreateHere},
                    {"EnableProgressReply", guildEnableProgressReply}});

    // Whoever reports a constant declares it: the tabard type, the reason a
    // balance moved and the two history sort orders are all reported here.
    for (const auto& family : {std::span<const char* const>(kTabardTypeNames),
                               std::span<const char* const>(kMoneyChangeReasonNames),
                               std::span<const char* const>(kDirections),
                               std::span<const char* const>(kGuildTalentTypeNames),
                               std::span<const char* const>(kGuildHistoryOrderNames),
                               std::span<const char* const>(kGuildItemsHistoryOrderNames),
                               std::span<const char* const>(kGuildBossSlotNames)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });
}

} // namespace aoui::emu
