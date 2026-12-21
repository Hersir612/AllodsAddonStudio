#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include <QString>
#include <QStringView>

#include "emu/world_fixture.h"

struct lua_State;

namespace aoui::emu {

class LuaVm;

// The client does not publish the numbers. These symbolic channels supplement
// WHISPER from the API cards, without renumbering any existing globals.
inline constexpr std::array kScenarioChannels{
    "CHAT_TYPE_PARTY",         "CHAT_TYPE_GROUP",    "CHAT_TYPE_RAID",  "CHAT_TYPE_GUILD",
    "CHAT_TYPE_GUILD_OFFICER", "CHAT_TYPE_WORLD",    "CHAT_TYPE_ZONE",  "CHAT_TYPE_SAY",
    "CHAT_TYPE_NEAR",          "CHAT_TYPE_SHOUT",    "CHAT_TYPE_YELL",  "CHAT_TYPE_TRADE",
    "CHAT_TYPE_BATTLEGROUND",  "CHAT_TYPE_ALLIANCE", "CHAT_TYPE_SYSTEM"};

// The client's chat input line, the avatar's free stat points, the hearth stone
// and the teleport network.
//
// Four small subsystems in one file because each is a handful of calls over a
// little state, and four files of thirty lines would be four places to look for
// the same shape. They share nothing but that.
void installChatAndProgressLibraries(LuaVm& vm);

// What the client makes of a line the player sends from its chat box.
//
// A slash command the client knows -- a channel, an emote, the fixture's
// slashCommands -- it acts on itself. Any OTHER slash line it cannot parse, and
// that is the moment EVENT_UNKNOWN_SLASH_COMMAND goes out to every addon: "при
// невозможности распознать слеш-команду". It is the only way the client hands
// an addon a command of its own (AceConsole's RegisterChatCommand, ModernUI's
// /mui), so a run that never sent it could not be told one at all.
//
// Known commands are matched by alias, case aside, because the alias is what a
// player types; the sysId is the client's name for it and is never typed.
enum class ChatLine : std::uint8_t { Text, KnownCommand, UnknownCommand };
[[nodiscard]] std::optional<std::size_t> emoteCommand(QStringView line,
                                                       std::span<const FixtureEmote> emotes);
[[nodiscard]] ChatLine classifyChatLine(QStringView line,
                                        std::span<const FixtureSlashCommand> known);

// The chat box's own bookkeeping for a sent line: parsed into what
// mission.GetChatInput answers, and remembered in the history the two walkers
// step through -- the two things mission.SetChatInputData does for the stock
// chat addon when the player presses Enter.
void rememberSentChatLine(lua_State* L, const QString& line);
void parseChatDraft(lua_State* L, const QString& line);
enum class ChatHistoryDirection : std::uint8_t { Older, Newer };
[[nodiscard]] std::optional<QString> walkChatHistory(lua_State* L, ChatHistoryDirection direction);

// The selected whisper recipient may live on another shard; there is no
// local ObjectId for it. GetChatInput only exposes the parsed command text.
[[nodiscard]] std::optional<std::int64_t> chatInputTarget(lua_State* L);

} // namespace aoui::emu
