#include "emu/host_chat.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>

#include <lua.hpp>

#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/text_values.h"
#include "emu/widget_binding.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_services.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

// ---- the chat input line ---------------------------------------------------
// A state pair, and it has to be one: an addon that offers a chat box writes the
// text and reads back how the client PARSED it -- which slash command it found,
// what the argument was, what text was left. Answering a constant would leave
// every such addon showing the same parse forever.

constexpr const char* kChatKey = "aoui.chat.input";

void pushChat(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kChatKey);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kChatKey);
}

void setChatField(lua_State* L, const char* key, const QString& value) {
    pushChat(L);
    pushLuaText(L, value);
    lua_setfield(L, -2, key);
    lua_pop(L, 1);
}

[[nodiscard]] QString chatField(lua_State* L, const char* key) {
    pushChat(L);
    lua_getfield(L, -1, key);
    const QString out = luaTextAt(L, -1).value_or(QString());
    lua_pop(L, 2);
    return out;
}

void setChatNumber(lua_State* L, const char* key, int value) {
    pushChat(L);
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
    lua_pop(L, 1);
}

[[nodiscard]] int chatNumber(lua_State* L, const char* key, int fallback) {
    pushChat(L);
    lua_getfield(L, -1, key);
    const int out = lua_isnumber(L, -1) != 0 ? intFromStack(L, -1) : fallback;
    lua_pop(L, 2);
    return out;
}

// The parse the client runs as the line is typed, so that what GetChatInput
// answers is the RESULT of a parse and not the raw line. Shared, because three
// calls put text into the line and all three parse it the same way.
void parseChatInput(lua_State* L, const QString& text) {
    setChatField(L, "raw", text);
    // "hasPrefix: boolean - есть ли префикс (и слеш-команды)". A slash starts a
    // command; everything up to the first space is its name, the rest its
    // argument, and what is left over is the plain text.
    if (text.startsWith(QLatin1Char('/'))) {
        const qsizetype space = text.indexOf(QLatin1Char(' '));
        const QString command = space < 0 ? text.mid(1) : text.mid(1, space - 1);
        setChatField(L, "cmdName", command);
        setChatField(L, "sysCmdType", command);
        for (const auto& entry : worldOf(L).settings().slashCommands)
            if (entry.alias.compare(command, Qt::CaseInsensitive) == 0) {
                setChatField(L, "sysCmdType", entry.sysId);
                break;
            }
        setChatField(L, "cmdArg", space < 0 ? QString() : text.mid(space + 1));
        setChatField(L, "text", QString());
    } else {
        setChatField(L, "sysCmdType", QString());
        setChatField(L, "cmdName", QString());
        setChatField(L, "cmdArg", QString());
        setChatField(L, "text", text);
    }
}

// ---- the input history -----------------------------------------------------
// A list of lines, newest LAST, with a cursor an addon walks with the two
// stepping calls. Kept in the registry beside the line itself, because it is
// the same piece of client state: the history is what the line was.

constexpr int kDefaultHistoryLimit = 10;

// The history table, left on the stack.
void pushHistory(lua_State* L) {
    pushChat(L);
    lua_getfield(L, -1, "history");
    if (lua_istable(L, -1)) {
        lua_remove(L, -2);
        return;
    }
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, "history");
    lua_remove(L, -2);
}

[[nodiscard]] int historyCount(lua_State* L) {
    pushHistory(L);
    const auto count = static_cast<int>(lua_objlen(L, -1));
    lua_pop(L, 1);
    return count;
}

// Drops the oldest lines until the history fits its limit.
void trimChatHistory(lua_State* L) {
    const int limit = chatNumber(L, "historyLimit", kDefaultHistoryLimit);
    while (historyCount(L) > limit) {
        pushHistory(L);
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int at = 1; at < count; ++at) {
            lua_rawgeti(L, -1, at + 1);
            lua_rawseti(L, -2, at);
        }
        lua_pushnil(L);
        lua_rawseti(L, -2, count);
        lua_pop(L, 1);
    }
}

// Remembers a line. The cursor goes back past the newest entry, which is where
// the client leaves it after a line is sent.
void pushChatHistory(lua_State* L, const QString& text) {
    if (text.isEmpty())
        return;
    pushHistory(L);
    pushLuaText(L, text);
    lua_rawseti(L, -2, static_cast<int>(lua_objlen(L, -2)) + 1);
    lua_pop(L, 1);
    trimChatHistory(L);
    setChatNumber(L, "historyCursor", historyCount(L) + 1);
}

// Steps the cursor and answers the line it lands on, or nothing when it would
// walk off either end -- which is what the client does: the oldest line stays
// on screen rather than being replaced by an empty one.
[[nodiscard]] std::optional<QString> stepChatHistory(lua_State* L, int step) {
    const int count = historyCount(L);
    if (count == 0)
        return std::nullopt;
    const int cursor = std::clamp(chatNumber(L, "historyCursor", count + 1), 1, count + 1);
    const int moved = cursor + step;
    if (moved < 1 || moved > count)
        return std::nullopt;
    setChatNumber(L, "historyCursor", moved);
    pushHistory(L);
    lua_rawgeti(L, -1, moved);
    // Not const: it is the return value, and const would copy it into the
    // optional instead of moving.
    QString out = luaTextAt(L, -1).value_or(QString());
    lua_pop(L, 2);
    return out;
}

// mission.SetChatInputText( text, cursorPos ).
int missionSetChatInputText(lua_State* L) {
    parseChatInput(L, asText(L, 1).value_or(QString()));
    return 0;
}

int missionGetChatInput(lua_State* L) {
    const QString cmdName = chatField(L, "cmdName");
    lua_newtable(L);
    pushLuaText(L, chatField(L, "sysCmdType"));
    lua_setfield(L, -2, "sysCmdType");
    lua_pushboolean(L, cmdName.isEmpty() ? 0 : 1);
    lua_setfield(L, -2, "hasPrefix");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, QString>>{
             {"cmdName", cmdName},
             {"cmdArg", chatField(L, "cmdArg")},
             {"text", chatField(L, "text")}}) {
        pushWString(L, value);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int missionClearChatInput(lua_State* L) {
    for (const char* const key : {"raw", "cmdName", "cmdArg", "text", "sysCmdType"})
        setChatField(L, key, QString());
    return 0;
}

int missionSetChatInputType(lua_State* L) {
    const QString type = checkLuaText(L, 1);
    for (const auto& command : worldOf(L).settings().slashCommands)
        if (command.sysId == type) {
            parseChatInput(L, QLatin1Char('/') + command.alias);
            break;
        }
    return 0;
}


// mission.SetChatInputArg( arg ) -- the argument of the active slash command,
// set without touching which command it is.
int missionSetChatInputArg(lua_State* L) {
    setChatField(L, "cmdArg", asText(L, 1).value_or(QString()));
    return 0;
}

// "uniqueId: UniqueId - уникальный идентификатор персонажа" -- whom a
// cross-server whisper is aimed at. That player need not be in the local roster.
int missionSetChatInputTarget(lua_State* L) {
    if (!uniqueIdValueAt(L, 1))
        return 0;
    pushChat(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "target");
    lua_pop(L, 1);
    return 0;
}

// "Начальное значение 10, предельное 100" -- both bounds are the docs', and a
// limit outside them is clamped rather than refused: the client keeps a history
// either way.
int missionSetChatInputHistoryMaxSize(lua_State* L) {
    constexpr int kSmallestHistory = 1;
    constexpr int kLargestHistory = 100;
    setChatNumber(L, "historyLimit",
                  std::clamp(indexArgument(L, 1), kSmallestHistory, kLargestHistory));
    trimChatHistory(L);
    return 0;
}

// mission.SetChatInputData( wtEditLine ) -- takes what is in the edit line,
// parses it as a chat line and REMEMBERS it: that is what puts an entry in the
// history the two walkers below step through.
int missionSetChatInputData(lua_State* L) {
    const model::Widget& line = WidgetBinding::check(L, 1);
    const QString text =
        bindingFor(L).textValues().value(line, QStringView{}).value_or(QString());
    parseChatInput(L, text);
    pushChatHistory(L, text);
    return 0;
}

// The two walkers. "Возвращает строку ввода чата в предыдущее состояние" -- so
// they WRITE into the edit line rather than answering, which is why both take
// the widget and neither returns anything.
enum class HistoryStep : std::uint8_t { Older, Newer };

template <HistoryStep Step>
int missionWalkChatHistory(lua_State* L) {
    const model::Widget& line = WidgetBinding::check(L, 1);
    const std::optional<QString> text = stepChatHistory(L, Step == HistoryStep::Older ? -1 : 1);
    if (!text.has_value())
        return 0;
    bindingFor(L).textValues().set(line, QString(), *text);
    bindingFor(L).registry().touch();
    parseChatInput(L, *text);
    return 0;
}

// "список команд, являющихся подходящими вариантами-продолжениями для
// переданной строки" -- indexed from ZERO, which the card's own example walks
// with GetTableSize rather than ipairs.
int missionGetChatInputSimilarCommands(lua_State* L) {
    const QString typed = asText(L, 1).value_or(QString());
    // A leading slash is part of what the player typed and not part of a
    // command's name, so it is dropped before matching.
    const QStringView stem =
        QStringView{typed}.mid(typed.startsWith(QLatin1Char('/')) ? 1 : 0);
    lua_newtable(L);
    int at = 0;
    for (const FixtureSlashCommand& command : worldOf(L).settings().slashCommands) {
        if (!stem.isEmpty() && !command.alias.startsWith(stem, Qt::CaseInsensitive))
            continue;
        lua_newtable(L);
        pushWString(L, command.alias);
        lua_setfield(L, -2, "alias");
        pushLuaText(L, command.sysId);
        lua_setfield(L, -2, "sysId");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// ---- the free stat points --------------------------------------------------
// The pair a character sheet is built on: how many points are unspent, how many
// have been earmarked, and the act of committing them. Earmarking is separate
// from spending in the client, and an addon shows both -- so both are here.

constexpr const char* kStatsKey = "aoui.stats.pending";

void pushPending(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kStatsKey);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kStatsKey);
}

[[nodiscard]] int pendingTotal(lua_State* L) {
    pushPending(L);
    int total = 0;
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        total += intFromStack(L, -1);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return total;
}

int avatarGetFreeStatPoints(lua_State* L) {
    lua_pushinteger(L, worldOf(L).settings().freeStatPoints - pendingTotal(L));
    return 1;
}

int avatarCanImproveInnateStats(lua_State* L) {
    lua_pushboolean(L, worldOf(L).settings().freeStatPoints - pendingTotal(L) > 0 ? 1 : 0);
    return 1;
}

// "таблица с ключами, соответствующими значениям множества InnateStats и
// значениями (integer), равными количеству пунктов, которые намечены".
int avatarGetStatPointsToDistribute(lua_State* L) {
    pushPending(L);
    return 1;
}

// "не может быть больше текущего количества" -- an addon that offers a plus
// button must not be able to earmark more than the character has, and finding
// that out from the server is exactly the round trip this replaces.
int avatarImproveInnateStat(lua_State* L) {
    const int stat = indexArgument(L, 1);
    const int amount = indexArgument(L, 2);
    if (stat < 0 || amount <= 0)
        return 0;
    if (amount > worldOf(L).settings().freeStatPoints - pendingTotal(L))
        return 0;
    pushPending(L);
    lua_rawgeti(L, -1, stat);
    const int already = intFromStack(L, -1);
    lua_pop(L, 1);
    lua_pushinteger(L, already + amount);
    lua_rawseti(L, -2, stat);
    lua_pop(L, 1);
    return 0;
}

// Committing spends the earmarked points for good, which is why the free count
// is read from the world afterwards rather than from what is left pending.
int avatarDistributeStatPoints(lua_State* L) {
    WorldHost& host = worldOf(L);
    const int spending = pendingTotal(L);
    if (spending <= 0)
        return 0;
    host.spendStatPoints(spending);
    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, kStatsKey);
    return 0;
}

// ---- the hearth stone ------------------------------------------------------

// "remainingMs, durationMs" -- TWO returns, not a table. Nothing here puts the
// stone on cooldown, so nothing is remaining; the duration is the client's, and
// an addon drawing a cooldown ring divides one by the other.
int avatarGetHearthStoneCooldown(lua_State* L) {
    constexpr lua_Integer kHearthStoneCooldownMs = lua_Integer{30} * 60 * 1000;
    lua_pushinteger(L, 0);
    lua_pushinteger(L, kHearthStoneCooldownMs);
    return 2;
}

} // namespace

std::optional<std::size_t> emoteCommand(QStringView line, std::span<const FixtureEmote> emotes) {
    if (!line.startsWith(u'/'))
        return {};
    const auto space = line.indexOf(u' ');
    const auto name = line.mid(1, space < 0 ? -1 : space - 1);
    if (name.isEmpty())
        return {};
    const auto matches = [name](QStringView alias) {
        if (alias.startsWith(u'/'))
            alias = alias.sliced(1);
        return name.compare(alias, Qt::CaseInsensitive) == 0;
    };
    for (const auto& [index, emote] : std::views::enumerate(emotes))
        if (matches(emote.sysName) || std::ranges::any_of(emote.aliases, matches))
            return static_cast<std::size_t>(index);
    return {};
}

ChatLine classifyChatLine(QStringView line, std::span<const FixtureSlashCommand> known) {
    if (!line.startsWith(u'/'))
        return ChatLine::Text;
    // The command's name is what parseChatInput calls cmdName: everything up to
    // the first space, the slash dropped.
    const qsizetype space = line.indexOf(u' ');
    const QStringView name = line.mid(1, space < 0 ? -1 : space - 1);
    const bool isKnown =
        !name.isEmpty() && std::ranges::any_of(known, [name](const FixtureSlashCommand& command) {
            return name.compare(command.alias, Qt::CaseInsensitive) == 0;
        });
    return isKnown ? ChatLine::KnownCommand : ChatLine::UnknownCommand;
}

void rememberSentChatLine(lua_State* L, const QString& line) {
    parseChatInput(L, line);
    pushChatHistory(L, line);
}

void parseChatDraft(lua_State* L, const QString& line) {
    parseChatInput(L, line);
}

std::optional<QString> walkChatHistory(lua_State* L, ChatHistoryDirection direction) {
    return stepChatHistory(L, direction == ChatHistoryDirection::Older ? -1 : 1);
}

std::optional<std::int64_t> chatInputTarget(lua_State* L) {
    pushChat(L);
    lua_getfield(L, -1, "target");
    const auto target = uniqueIdValueAt(L, -1);
    lua_pop(L, 2);
    return target;
}

void installChatAndProgressLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    constexpr lua_Integer firstChannel = 10'000;
    for (const auto& [i, name] : std::views::enumerate(kScenarioChannels))
        vm.declareGlobal(name,
                         [id = firstChannel + i](lua_State* state) { lua_pushinteger(state, id); });
    installLibrary(L, "mission",
                   {{"GetChatInput", missionGetChatInput},
                    {"SetChatInputText", missionSetChatInputText},
                    {"ClearChatInput", missionClearChatInput},
                    {"SetChatInputType", missionSetChatInputType},
                    {"GetChatInputSimilarCommands", missionGetChatInputSimilarCommands},
                    {"SetChatInputArg", missionSetChatInputArg},
                    {"SetChatInputData", missionSetChatInputData},
                    {"SetChatInputPrevData", missionWalkChatHistory<HistoryStep::Older>},
                    {"SetChatInputNextData", missionWalkChatHistory<HistoryStep::Newer>},
                    {"SetChatInputHistoryMaxSize", missionSetChatInputHistoryMaxSize},
                    {"SetChatInputTarget", missionSetChatInputTarget}});

    installLibrary(L, "avatar",
                   {{"GetFreeStatPointsToDistribute", avatarGetFreeStatPoints},
                    {"CanImproveInnateStats", avatarCanImproveInnateStats},
                    {"GetStatPointsToDistribute", avatarGetStatPointsToDistribute},
                    {"ImproveInnateStat", avatarImproveInnateStat},
                    {"DistributeStatPoints", avatarDistributeStatPoints},
                    {"GetHearthStoneCooldown", avatarGetHearthStoneCooldown}});
}

} // namespace aoui::emu
