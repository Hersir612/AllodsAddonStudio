#include "emu/host_common.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <QLocale>
#include <QRegularExpression>
#include <QStringList>
#include <QStringView>
#include <lua.hpp>

#include "base/narrow_number.h"
#include "emu/event_bus.h"
#include "emu/event_marshal.h"
#include "emu/frame_scope.h"
#include "emu/global_constants.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/peer_widgets.h"
#include "emu/run_styles.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/valued_text.h"
#include "emu/wstring.h"
#include "io/cur.h"
#include "model/textures.h"

namespace aoui::emu {
namespace {

constexpr const char* kSinkKey = "aoui.logsink";

[[nodiscard]] LogSink* sinkOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kSinkKey);
    auto* const sink = static_cast<LogSink*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sink;
}

// The global Log* helpers separate printable arguments. The common library
// takes a filter before the message and concatenates the message parts verbatim.
enum class LogStyle : std::uint8_t { Global, Filtered };

[[nodiscard]] QString joinArguments(lua_State* L, LogStyle style) {
    QString out;
    const int count = lua_gettop(L);
    const int first = style == LogStyle::Filtered && count > 1 ? 2 : 1;
    for (int i = first; i <= count; ++i) {
        if (style == LogStyle::Global && i > first)
            out += u' ';
        if (const auto text = asText(L, i)) {
            out += *text;
            continue;
        }
        lua_getglobal(L, "tostring");
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        out += luaTextAt(L, -1).value_or(QStringLiteral("?"));
        lua_pop(L, 1);
    }
    return out;
}

template <LogLine::Level Level>
int logAt(lua_State* L) {
    if (const LogSink* const sink = sinkOf(L); sink != nullptr && *sink)
        (*sink)(LogLine{.level = Level, .text = joinArguments(L, LogStyle::Global)});
    return 0;
}

template <LogLine::Level Level>
int commonLogAt(lua_State* L) {
    if (insideFrameHandler(L)) {
        EventBus::fromLua(L).noteFrameViolation("common.Log*");
        return 0;
    }
    if (const LogSink* const sink = sinkOf(L); sink != nullptr && *sink)
        (*sink)(LogLine{.level = Level,
                        .text = QStringLiteral("script: ") + joinArguments(L, LogStyle::Filtered)});
    return 0;
}

// userMods.SendSelfChatMessage( text, [channel] ) -- a line the player sees in
// their own chat, and nobody else. There is no chat window here, so it goes to
// the log: every addon in the corpus greets the player from the end of its
// initialisation, which makes it the plainest possible "I got this far".
int hostSendSelfChatMessage(lua_State* L) {
    const auto channel = luaTextAt(L, 2);
    auto level = LogLine::Level::Info;
    if (channel == u"warning")
        level = LogLine::Level::Warning;
    else if (channel == u"error")
        level = LogLine::Level::Error;
    logLine(L, level, QStringLiteral("chat: ") + asText(L, 1).value_or(QString()));
    return 0;
}

// Says, once per run, that a call was taken and what of it the run cannot do.
// The shape every "accepted, and here is what that did not do" host shares:
// a function that answers nothing and says nothing is indistinguishable from
// one nobody wrote, and the coverage counter would call it real.
void acceptedOnce(lua_State* L, const char* subject, const char* why) {
    const QString name = QString::fromLatin1(subject);
    if (firstSighting(L, name))
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::StandIn,
                           .subject = name,
                           .text = QString::fromLatin1(why)});
}

// The run's own text kept in the Lua registry, where C++ reads it back: UTF-8
// both ways, whatever the addon's scripts are in -- a script never sees these
// bytes, only what the host functions push from them in its own encoding.
void setRegistryText(lua_State* L, const char* key, const QString& text) {
    lua_pushstring(L, text.toUtf8().constData());
    lua_setfield(L, LUA_REGISTRYINDEX, key);
}
[[nodiscard]] QString registryText(lua_State* L, const char* key) {
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    const char* const text = lua_tostring(L, -1);
    const QString out = text != nullptr ? QString::fromUtf8(text) : QString();
    lua_pop(L, 1);
    return out;
}

// common.SetCursor( name ) -- "курсор берется по указанному имени (alias) из
// ресурсной системы". The alias is state the run keeps (cursorAlias below): the
// dock shows it, the report carries it, and the canvas wears the client's own
// cursor of that name in Play (app/run_cursor.h) -- the client keeps one file
// per name in Interface/System/Cursors (io/cur.h). A name it has no cursor for
// is said once: the canvas can only guess at it.
constexpr const char* kCursorKey = "aoui.cursor";

int hostSetCursor(lua_State* L) {
    const QString alias = checkLuaText(L, 1);
    setRegistryText(L, kCursorKey, alias);
    if (!io::clientCursorStem(alias).has_value())
        acceptedOnce(L, "common.SetCursor",
                     "the run keeps the cursor the addon asked for, but the client has no cursor "
                     "by that name (Interface/System/Cursors): the canvas shows a system pointer "
                     "instead");
    return 0;
}

// Global( name, value ) -- declares a global so the sandbox's guard lets later
// assignments through. The client documents value as optional.
int declareGlobal(lua_State* L) {
    const int arguments = lua_gettop(L);
    std::size_t length = 0;
    const char* const name = luaL_checklstring(L, 1, &length);
    if (std::string_view(name, length).contains('\0'))
        return luaL_argerror(L, 1, "a global name cannot contain NUL");
    if (userGlobalConstant(L, 1).has_value())
        return luaL_error(L, "cannot redeclare global constant '%s'", name);
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, name);
    if (arguments >= 2)
        lua_pushvalue(L, 2);
    else
        lua_pushnil(L);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    // Declaring is what matters, not the value: Global( name ) with no value
    // still means "assignments to this name are allowed from now on".
    markGlobalDeclared(L, name);
    return 0;
}

// apitype( value ) -- the client's type() extended with its own userdata
// types. Host objects carry their name in their metatable; everything else
// falls back to type().
int apiType(lua_State* L) {
    luaL_checkany(L, 1);
    if (lua_type(L, 1) == LUA_TUSERDATA && lua_getmetatable(L, 1) != 0) {
        lua_getfield(L, -1, "apitype");
        if (lua_type(L, -1) == LUA_TSTRING)
            return 1;
        lua_pop(L, 2);
    }
    lua_pushstring(L, lua_typename(L, lua_type(L, 1)));
    return 1;
}


// ---- the pieces the client's own common scripts reach for ----------------

constexpr const char* kAddonNameKey = "aoui.addonname";
constexpr const char* kAddonSysNameKey = "aoui.addonsysname";
constexpr const char* kStyleSheetsKey = "aoui.addonCss";
constexpr const char* kCommonScriptsKey = "aoui.commonscripts";
constexpr const char* kUserAddonFactsKey = "aoui.useraddonfacts";

[[nodiscard]] QString addonNameOf(lua_State* L) {
    return registryText(L, kAddonNameKey);
}
[[nodiscard]] QString addonSysNameOf(lua_State* L) {
    return registryText(L, kAddonSysNameKey);
}

int hostAddonName(lua_State* L) {
    pushLuaText(L, addonNameOf(L));
    return 1;
}

// common.GetAddonSysName() -- "UserAddon/" + the folder, not the descriptor's
// name: «Является действительным именем аддона используемым клиентом во всех
// связанных функциях событиях» (emu/addon_identity.h).
int hostAddonSysName(lua_State* L) {
    pushLuaText(L, addonSysNameOf(L));
    return 1;
}

constexpr const char* kPeerInfo = "aoui.peerInfo";

void pushOwnInfo(lua_State* L) {
    const QString wanted = addonSysNameOf(L);
    lua_newtable(L);
    // «sysName: string - системное название аддона», «rawSysName: string -
    // имя аддона в ресурсе».
    pushLuaText(L, wanted);
    lua_setfield(L, -2, "sysName");
    pushLuaText(L, addonNameOf(L));
    lua_setfield(L, -2, "rawSysName");
    // A run is by definition a loaded, managed, user addon using the common
    // scripts; the numbers come from the API wall's constants.
    lua_getglobal(L, "ADDON_STATE_LOADED");
    lua_setfield(L, -2, "state");
    for (const char* const flag : {"userAddon", "managed"}) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, flag);
    }
    // Whether this run loaded the CoreScripts, not a wish: an addon that asks
    // and branches on the answer must get the same one the client would give.
    lua_getfield(L, LUA_REGISTRYINDEX, kCommonScriptsKey);
    lua_pushboolean(L, lua_toboolean(L, -1));
    lua_remove(L, -2);
    lua_setfield(L, -2, "useCommonScripts");
    // "autoStart ... (для пользовательских всегда false)": the card's own
    // words, whatever the descriptor's AutoStart says -- for a user addon the
    // player's switch in the addon manager decides, not the file.
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "autoStart");
    // "Только для пользовательских аддонов" -- and a run's addon is one. Copied
    // field by field onto the answer from the table setUserAddonFacts built.
    lua_getfield(L, LUA_REGISTRYINDEX, kUserAddonFactsKey);
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            // answer, facts, key, value -> answer, facts, key, key, value
            lua_pushvalue(L, -2);
            lua_insert(L, -2);
            lua_settable(L, -5);
        }
    }
    lua_pop(L, 1);
}

// Peer metadata is immutable. Give each caller its own copy so that editing
// the result cannot change a subsequent query, even within the same VM.
int hostAddonInfo(lua_State* L) {
    const QString wanted = checkLuaText(L, 1);
    if (wanted == addonSysNameOf(L)) {
        pushOwnInfo(L);
        return 1;
    }
    lua_getfield(L, LUA_REGISTRYINDEX, kPeerInfo);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, wanted.toUtf8().constData());
        lua_rawget(L, -2);
        if (lua_istable(L, -1) && copyEventPayload(L, -1, L).ok())
            return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}

// The saved-settings pair (userMods.Get/SetGlobalConfigSection and the avatar
// variants). The client persists these between sessions; a run keeps them in
// memory, which is enough for the addon to save and read back its own settings
// -- and deliberately stops short of writing anything to disk, since a run must
// not leave traces on the machine.
enum class ConfigScope : std::uint8_t { Global, Avatar };

[[nodiscard]] constexpr const char* configKey(ConfigScope scope) {
    return scope == ConfigScope::Global ? "aoui.config.global" : "aoui.config.avatar";
}

void pushConfigStore(lua_State* L, const char* key) {
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, key);
}

template <ConfigScope Scope>
int hostGetConfigSection(lua_State* L) {
    if (insideFrameHandler(L)) {
        EventBus::fromLua(L).noteFrameViolation("userMods.Get*ConfigSection");
        lua_pushnil(L);
        return 1;
    }
    luaL_checktype(L, 1, LUA_TSTRING);
    pushConfigStore(L, configKey(Scope));
    lua_pushvalue(L, 1);
    lua_rawget(L, -2);
    lua_remove(L, -2);
    return 1; // nil for a section never saved, as in the client
}

template <ConfigScope Scope>
int hostSetConfigSection(lua_State* L) {
    if (insideFrameHandler(L)) {
        EventBus::fromLua(L).noteFrameViolation("userMods.Set*ConfigSection");
        return 0;
    }
    luaL_checktype(L, 1, LUA_TSTRING);
    if (!lua_isnil(L, 2))
        luaL_checktype(L, 2, LUA_TTABLE);
    pushConfigStore(L, configKey(Scope));
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    return 0;
}

// Retain the historical default for standalone VMs and old fixtures.
int hostLocalization(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "aoui.localization");
    if (lua_isnil(L, -1))
        lua_pushstring(L, "ru");
    return 1;
}

int hostToWString(lua_State* L) {
    if (const auto text = asText(L, 1)) {
        pushWString(L, *text);
        return 1;
    }
    pushWString(L, QString());
    return 1;
}

// Into the addon's own encoding (emu/lua_string.h), so what comes out compares
// equal to -- and concatenates with -- the literals of its scripts.
int hostFromWString(lua_State* L) {
    pushLuaText(L, asText(L, 1).value_or(QString()));
    return 1;
}

int hostEmptyWString(lua_State* L) {
    pushWString(L, QString());
    return 1;
}

int hostIsWidget(lua_State* L) {
    // A widget is our userdata with the widget marker; asking the metatable
    // keeps this layer free of the binding's internals.
    bool isWidget = false;
    if (lua_type(L, 1) == LUA_TUSERDATA && lua_getmetatable(L, 1) != 0) {
        lua_getfield(L, -1, "__aoui_widget");
        isWidget = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, -1, "apitype");
        isWidget = isWidget && luaTextAt(L, -1) != u"FactoryCacheSafe";
        lua_pop(L, 2);
    }
    lua_pushboolean(L, isWidget ? 1 : 0);
    return 1;
}

int hostIsWString(lua_State* L) {
    lua_pushboolean(L, asWString(L, 1).has_value() ? 1 : 0);
    return 1;
}

int hostIsValidText(lua_State* L) {
    const auto text = asWString(L, 1).or_else([L] { return resolvedValuedTextAt(L, 1); });
    const bool valid = (text && !text->isEmpty()) || valuedObjectAt(L, 1).has_value();
    lua_pushboolean(L, valid ? 1 : 0);
    return 1;
}

int hostIsEmptyWString(lua_State* L) {
    const auto text = asText(L, 1);
    lua_pushboolean(L, (!text.has_value() || text->isEmpty()) ? 1 : 0);
    return 1;
}

// The deprecated free-function halves of what WString:IsContain and
// WString:Compare do as methods. Deprecated is not gone: the published LibDnD
// and BagList both still call them, and the client still answers.
enum class Casing : std::uint8_t { Sensitive, Insensitive };

template <Casing casing>
int hostIsSubstring(lua_State* L) {
    const auto haystack = asText(L, 1);
    const auto needle = asText(L, 2);
    constexpr Qt::CaseSensitivity kMode =
        casing == Casing::Sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    lua_pushboolean(L, haystack && needle && haystack->contains(*needle, kMode) ? 1 : 0);
    return 1;
}

template <Casing casing>
int hostCompareWString(lua_State* L) {
    const auto left = asWString(L, 1);
    const auto right = asWString(L, 2);
    constexpr auto mode = casing == Casing::Sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const int difference = left && right ? QString::compare(*left, *right, mode) : -1;
    lua_pushinteger(L, (difference > 0) - (difference < 0));
    return 1;
}

// "сокращённая (по первым буквам каждого присутствующего в строке слова)" --
// the same walk WString:ToAbbr does, and "nil, если строка-аргумент была
// пустой" is a real answer rather than an empty string.
int hostGetShortString(lua_State* L) {
    const auto text = asText(L, 1);
    if (!text || text->isEmpty()) {
        lua_pushnil(L);
        return 1;
    }
    QString out;
    bool afterSpace = true;
    for (const QChar ch : *text) {
        if (ch.isSpace()) {
            afterSpace = true;
            continue;
        }
        if (afterSpace)
            out.append(ch);
        afterSpace = false;
    }
    pushWString(L, out);
    return 1;
}

// ---- the run's own settings ------------------------------------------------
// Three of these are a state PAIR: something the script sets and reads back.
// A reader alone could answer honestly from nothing, but a writer cannot -- an
// addon that turns the interface off and then asks whether it is off has to be
// told what it just did. The state lives in the registry, per VM, because it
// belongs to the run rather than to the world the fixture describes.

constexpr const char* kSettingsKey = "aoui.common.settings";

// The run's settings table, created on first use.
void pushSettings(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kSettingsKey);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kSettingsKey);
}

[[nodiscard]] bool settingFlag(lua_State* L, const char* name, bool fallback) {
    pushSettings(L);
    lua_getfield(L, -1, name);
    const bool set = !lua_isnil(L, -1);
    const bool value = set ? lua_toboolean(L, -1) != 0 : fallback;
    lua_pop(L, 2);
    return value;
}

void setSettingFlag(lua_State* L, const char* name, bool value) {
    pushSettings(L);
    lua_pushboolean(L, value ? 1 : 0);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

// common.EnableUIRender( enable ) / IsUIRenderEnabled(). The emulator draws the
// addon either way -- the canvas is the editor's, not the client's interface --
// but the flag is remembered, because an addon that hides the UI for a
// screenshot and restores it afterwards reads its own state back in between.
int hostEnableUIRender(lua_State* L) {
    setSettingFlag(L, "uiRender", lua_toboolean(L, 1) != 0);
    return 0;
}

int hostIsUIRenderEnabled(lua_State* L) {
    lua_pushboolean(L, settingFlag(L, "uiRender", true) ? 1 : 0);
    return 1;
}

// common.GetLocale() / SetLocale( locale ) / GetLocaleList(). The run has one
// locale and it is the one the addon's own texts are written for; a fixture
// does not choose it, because nothing in the world depends on it.
constexpr const char* kRunLocale = "ru";

int hostGetLocale(lua_State* L) {
    pushSettings(L);               // settings
    lua_getfield(L, -1, "locale"); // settings, value
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);                 // settings
        lua_pushstring(L, kRunLocale); // settings, default
    }
    lua_remove(L, -2); // the value alone, with the table taken out from under it
    return 1;
}

int hostSetLocale(lua_State* L) {
    // A numeric argument is a one-based index in GetLocaleList.
    if (lua_type(L, 1) == LUA_TNUMBER) {
        if (lua_tonumber(L, 1) != 1)
            return 0;
        lua_pushstring(L, kRunLocale);
        lua_replace(L, 1);
    }
    const char* const locale = luaL_checkstring(L, 1);
    pushSettings(L);
    lua_pushstring(L, locale);
    lua_setfield(L, -2, "locale");
    lua_pop(L, 1);
    return 0;
}

// "table of string or nil - список локалей, индексация начинается с 1". One
// entry, because that is how many this run has -- an empty list would say the
// client offers none, which is a different and false statement.
int hostGetLocaleList(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, kRunLocale);
    lua_rawseti(L, -2, 1);
    return 1;
}

// common.GetClientArch() -- "number (enum CLIENT_ARCH_*)". Addons pick which
// bytecode variant to loadstring() with it, so answering wrong makes them load
// a chunk this VM cannot run. The vendored LuaJIT is GC64, which is what the
// x64 client ships, and the constants are declared beside this answer.
int hostGetClientArch(lua_State* L) {
    lua_getglobal(L, "CLIENT_ARCH_WIN64");
    return 1;
}

// common.IsCapsLockEnabled() -- the run has no keyboard of its own to ask. False
// rather than nil: the question has an answer, and "no key is held" is the
// honest one for a run nobody is typing into.
int hostIsCapsLockEnabled(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}

// common.IsKeyEnabled( vkCode ) -- whether the client would let a binding use
// that key. Nothing here reserves any, so every key is available.
int hostIsKeyEnabled(lua_State* L) {
    static_cast<void>(luaL_checknumber(L, 1));
    lua_pushboolean(L, 1);
    return 1;
}

// common.IsAvatarNameValid( name ) -- a real check rather than a constant,
// because an addon that offers a rename box shows the player which names are
// refused. The rule is the client's shape (a non-empty run of letters within
// the length the server accepts), not its exact table of allowed alphabets.
int hostIsAvatarNameValid(lua_State* L) {
    constexpr int kShortestName = 2;
    constexpr int kLongestName = 20;
    const std::optional<QString> name = asText(L, 1);
    const bool sized =
        name && name->size() >= kShortestName && name->size() <= kLongestName;
    const bool lettersOnly =
        sized && std::ranges::all_of(*name, [](QChar c) { return c.isLetter(); });
    lua_pushboolean(L, lettersOnly ? 1 : 0);
    return 1;
}

// common.IsTextFiltered( text ) -- the client's profanity filter. This one has
// no word list and inventing one would refuse text the client accepts, so
// nothing is filtered. Said plainly rather than left to the wall, because the
// answer "false" is what an unfiltered client gives too.
int hostIsTextFiltered(lua_State* L) {
    static_cast<void>(asText(L, 1));
    lua_pushboolean(L, 0);
    return 1;
}

// common.IsFatalityPhraseFiltered( text ) -- same filter, richer shape: "table
// with filtered: Boolean, reason: table of WString or nil". The reason list is
// absent, which is what "or nil" asks for when nothing was rejected.
int hostIsFatalityPhraseFiltered(lua_State* L) {
    static_cast<void>(asText(L, 1));
    lua_newtable(L);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "filtered");
    return 1;
}

// common.GetFatalityPhraseLimits() -- "minLength / maxLength". The docs name no
// numbers, so these are the run's, and they are named rather than spelled into
// the table so the next reader can see they were chosen.
int hostGetFatalityPhraseLimits(lua_State* L) {
    constexpr lua_Integer kShortestPhrase = 1;
    constexpr lua_Integer kLongestPhrase = 64;
    lua_newtable(L);
    lua_pushinteger(L, kShortestPhrase);
    lua_setfield(L, -2, "minLength");
    lua_pushinteger(L, kLongestPhrase);
    lua_setfield(L, -2, "maxLength");
    return 1;
}

// common.EscapeWString( str ) -- makes a string safe to put where markup is
// parsed. The emulator resolves widget text through an XML parser (see
// render::resolveFormatMarkup), so the three characters that parser reads are
// exactly the ones this has to hide.
int hostEscapeWString(lua_State* L) {
    QString text = asText(L, 1).value_or(QString());
    text.replace(QLatin1Char('&'), QLatin1String("&amp;"));
    text.replace(QLatin1Char('<'), QLatin1String("&lt;"));
    text.replace(QLatin1Char('>'), QLatin1String("&gt;"));
    pushWString(L, text);
    return 1;
}

// common.IsValuedObject( value ) -- "имеет ли переданное значение тип
// ValuedObject".
//
// Answered by the wrapper's own identity, not by a constant: the card names its
// replacement outright ("следует использовать apitype( value ) ==
// ValuedObjectLua"), so the two questions have to agree, and they do because
// both read the same metatable. It used to answer a flat false, on the ground
// that the emulator had no such type -- a comment that outlived its subject by
// several milestones: valued_object.h defines twenty-six kinds and
// common.CreateValuedObject hands one out. An addon that boxed a value and then
// asked took the wrong branch about its own object.
int hostIsValuedObject(lua_State* L) {
    luaL_checkany(L, 1);
    lua_pushboolean(L, valuedObjectAt(L, 1).has_value() ? 1 : 0);
    return 1;
}

// common.MakeUserScreenshot / QuitGame / PlayMusic -- writers whose effect is
// outside the run entirely: a file on the player's disk, the process ending,
// the music bus. Accepted rather than walled, because an addon that calls one is
// not missing anything the emulator could give it, and a stub would put "not
// implemented" in a report that is meant to list real gaps -- but said once,
// because "accepted and dropped" in silence is what a missing function looks
// like from outside.
int hostMakeUserScreenshot(lua_State* L) {
    acceptedOnce(L, "common.MakeUserScreenshot",
                 "a run has no game window to photograph; the screenshot was not taken");
    return 0;
}

int hostQuitGame(lua_State* L) {
    acceptedOnce(L, "common.QuitGame", "the addon asked the client to quit; the run went on");
    return 0;
}

int hostPlayMusic(lua_State* L) {
    static_cast<void>(luaL_checkstring(L, 1));
    acceptedOnce(L, "common.PlayMusic", "a run has no music bus; nothing was played");
    return 0;
}

// common.GetTextureInfo( textureId ) / GetTextureSize( textureId ). Both read a
// picture the run really resolved, so an addon sizing a widget to its icon gets
// the icon's true pixels rather than a guess.
//
// "xdbFile ... может быть недоступен, в таком случае будет возвращена строка
// (serialized)" -- which is exactly this world's case for a texture that came
// out of a pak rather than off disk, so that literal is the honest answer.
// Both sizes come from the descriptor's realWidth/realHeight -- the size of the
// picture the artist drew, not the power-of-two block it is stored in. That is
// the number a widget is sized against, and the one the client reports.
void pushTextureSize(lua_State* L, const model::UITexture& texture) {
    lua_pushinteger(L, texture.realWidth.value_or(0));
    lua_setfield(L, -2, "sizeX");
    lua_pushinteger(L, texture.realHeight.value_or(0));
    lua_setfield(L, -2, "sizeY");
}

int hostGetTextureInfo(lua_State* L) {
    const model::UITexture* const texture = textureIdAt(L, 1);
    if (texture == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushstring(L, texture->file.empty() ? "(serialized)" : texture->file.c_str());
    lua_setfield(L, -2, "xdbFile");
    lua_pushstring(L, texture->binaryFile.c_str());
    lua_setfield(L, -2, "binaryFile");
    lua_pushinteger(L, texture->realWidth.value_or(0));
    lua_setfield(L, -2, "realWidth");
    lua_pushinteger(L, texture->realHeight.value_or(0));
    lua_setfield(L, -2, "realHeight");
    // GetTextureInfo numbers the supported compression formats from zero.
    const int format = texture->type == "DXT5" ? 2 : texture->type == "DXT3" ? 1 : 0;
    lua_pushinteger(L, format);
    lua_setfield(L, -2, "type");
    pushTextureSize(L, *texture);
    return 1;
}

int hostGetTextureSize(lua_State* L) {
    const model::UITexture* const texture = textureIdAt(L, 1);
    if (texture == nullptr)
        return 0;
    lua_newtable(L);
    pushTextureSize(L, *texture);
    return 1;
}

// common.GetStateName() -- "имя стейта аддона, в котором выполняется скрипт".
// A run loads one addon into one state, and the client names that state after
// the addon, so this is the addon's own name rather than an invented label.
int hostGetStateName(lua_State* L) { return hostAddonName(L); }

// common.GetTerritoryInfo() -- how the client should behave when entering the
// world. Every field is a real answer for a run: there is one shard, nobody
// picks a zone, and no queue exists to wait in.
int hostGetTerritoryInfo(lua_State* L) {
    lua_newtable(L);
    // showRaitingInfo is spelled exactly as the docs
    // spell it, typo and all: an addon reads the key the client sends, not the
    // one it should have been called.
    for (const char* const flag : {"ignoreAutoShard", "showZoneSelection", "showRaitingInfo", "showEula"}) {
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, flag);
    }
    return 1;
}

// common.IsEqualStats( first, second ) -- "влияют ли обе характеристики на один
// и тот же параметр". This world models no stat table, so two stats affect the
// same parameter exactly when they are the same stat -- which is what the
// identity of an interned ResourceId already answers.
int hostIsEqualStats(lua_State* L) {
    luaL_checkany(L, 1);
    luaL_checkany(L, 2);
    lua_pushboolean(L, lua_equal(L, 1, 2) != 0 ? 1 : 0);
    return 1;
}

// userMods.GetCallStack() -- where the script is, for an addon's own error
// reporting. Real rather than empty: this is one of the few calls whose answer
// the emulator can give better than the client, and an addon that logs it while
// hunting a bug is exactly who is running here.
// Walked with lua_getstack/lua_getinfo rather than through debug.traceback: the
// sandbox declares no `debug` global (the client's does not hand one to addons
// either), so reaching for it would trip the read guard and report the emulator
// to itself -- which is exactly what this call is supposed to help diagnose.
int hostGetCallStack(lua_State* L) {
    lua_newtable(L);
    lua_Debug frame{};
    // Level 1 is the script's caller, the first element in the documented list.
    for (int level = 1; lua_getstack(L, level, &frame) != 0; ++level) {
        if (lua_getinfo(L, "Sln", &frame) == 0)
            break;
        const QString what = frame.name != nullptr ? QString::fromUtf8(frame.name)
                                                   : QStringLiteral("?");
        pushLuaText(L, QStringLiteral("%1:%2: in %3")
                           .arg(QString::fromUtf8(frame.short_src))
                           .arg(frame.currentline)
                           .arg(what));
        lua_rawseti(L, -2, level);
    }
    return 1;
}

// Fixed grammars only. Never pass a format supplied by Lua to printf.
constexpr int kGroupDigits = 3;
constexpr int kCompactThreshold = 5;
constexpr int kDefaultPrecision = 2;

[[nodiscard]] QString groupedDigits(QString text, const QString& separator) {
    if (separator.isEmpty() || text.contains(u'e', Qt::CaseInsensitive))
        return text;
    const qsizetype sign = text.startsWith(u'+') || text.startsWith(u'-') ? 1 : 0;
    // The integer ends before the decimal point or the compact suffix (100K).
    auto end = sign;
    while (end < text.size() && text.at(end).isDigit())
        ++end;
    for (auto at = end - kGroupDigits; at > sign; at -= kGroupDigits)
        text.insert(at, separator);
    return text;
}

struct NumberStyle {
    int width = 1;
    int precision = kDefaultPrecision;
    int total = 0;
    int abbreviate = 0;
    bool positiveSign = false;
    bool comma = false;
};

[[nodiscard]] QString formattedNumber(double number, const NumberStyle& style) {
    if (!std::isfinite(number))
        return QString::number(number);
    double value = std::abs(number);
    constexpr double kThousand = 1000;
    constexpr auto kSuffixes = u"KMBT";
    constexpr QStringView suffixes(kSuffixes);
    const auto digits = [](double n) { return QString::number(std::floor(n), 'f', 0).size(); };
    qsizetype scale = 0;
    if (style.abbreviate > 0 && digits(value) >= style.abbreviate) {
        while (value >= kThousand && scale < suffixes.size()) {
            value /= kThousand;
            ++scale;
        }
    }
    int precision = style.precision;
    if (style.total > 0)
        precision = std::min(precision, std::max(0, style.total - static_cast<int>(digits(value))));
    QString result = QString::number(value, 'f', precision);
    if (result.contains(u'.')) {
        while (result.endsWith(u'0'))
            result.chop(1);
        if (result.endsWith(u'.'))
            result.chop(1);
    }
    const auto dot = result.indexOf(u'.');
    const auto integerSize = dot < 0 ? result.size() : dot;
    if (style.width > integerSize)
        result.prepend(QString(style.width - integerSize, u'0'));
    if (style.comma)
        result.replace(u'.', u',');
    if (scale > 0)
        result.append(suffixes.at(scale - 1));
    if (number < 0)
        result.prepend(u'-');
    else if (style.positiveSign)
        result.prepend(u'+');
    return result;
}

int hostFormatNumber(lua_State* L) {
    const double value = luaL_checknumber(L, 1);
    const auto format = asText(L, 2).value_or(QString());
    static const QRegularExpression kPattern(QStringLiteral(
        R"(^(\+)?([0-9]{0,3})(?:([.,])([0-9]{1,2}))?(?:\[([0-9]{1,3})\])?(?:A([0-9]{1,3}))?$)"));
    const auto match = kPattern.match(format);
    NumberStyle style;
    if (match.hasMatch()) {
        style.positiveSign = match.hasCaptured(1);
        style.width = match.captured(2).toInt();
        style.comma = match.captured(3) == u",";
        if (match.hasCaptured(4))
            style.precision = match.captured(4).toInt();
        style.total = match.captured(5).toInt();
        style.abbreviate = match.captured(6).toInt();
    }
    pushWString(L, formattedNumber(value, style));
    return 1;
}

int hostFormatFloat(lua_State* L) {
    const double value = luaL_checknumber(L, 1);
    const auto format = asText(L, 2).value_or(QString());
    QString result;
    if (format == u"%f3" || format == u"%f3K5") {
        result = formattedNumber(
            value, {.total = kGroupDigits, .abbreviate = format == u"%f3" ? 0 : kCompactThreshold});
    } else if (format == u"%<100?.2f:d" && value >= 100) {
        result = QString::number(std::round(value), 'f', 0);
    } else if (format == u"%.1f" || format == u"%.2f" || format == u"%.3f" ||
               format == u"%<100?.2f:d") {
        const int precision = format == u"%.1f" ? 1 : format == u"%.3f" ? 3 : 2;
        // Slice the shortest decimal representation. Multiplying 1.15 by 100
        // in binary and truncating would incorrectly produce 1.14.
        result = QString::number(value, 'f', QLocale::FloatingPointShortest);
        if (std::isfinite(value)) {
            if (!result.contains(u'.'))
                result.append(u'.');
            const auto length = result.indexOf(u'.') + 1 + precision;
            result.resize(length, u'0');
        }
    } else {
        result = QString::number(value);
    }
    pushWString(L, groupedDigits(result, asText(L, 3).value_or(QString())));
    return 1;
}

int hostFormatInt(lua_State* L) {
    const auto value = int64Argument(L, 1);
    const auto format = asText(L, 2).value_or(QString());
    auto text = QString::number(qlonglong{value});
    if (format == u"%+d" && value >= 0)
        text.prepend(u'+');
    else if (format == u"%02d" && text.size() == 1)
        text.prepend(u'0');
    else if (format == u"%dK5")
        text = formattedNumber(static_cast<double>(value),
                               {.precision = 0, .abbreviate = kCompactThreshold});
    pushWString(L, groupedDigits(text, asText(L, 3).value_or(QString())));
    return 1;
}

// The client's advEvent validator asks this of every userdata used as an event
// filter value (AdvancedHandlersUserMods.lua:845) and refuses the filter when
// the answer is no. Ours was missing, so the answer was nil and every such
// filter was rejected with "non-indexable userdata" -- a live trap, found by
// the read guard rather than by anyone's bug report.
// "Indexable" is NOT "has an __index": by that rule the answers come out
// inverted, because our WString carries a method table and ObjectId does not.
// The client's own header says which is which -- "Поддерживается фильтрация по
// значениям: boolean, number, string, indexable userdata … Напоминание: WString
// НЕ является indexable userdata и не поддерживается!"
// (AdvancedHandlersUserMods.lua:113-115). IsIndexableUdata also excludes
// ValuedText and ValuedObject. Handles are recognised by the apitype
// their metatable carries, which is how the engine's own apitype() finds it.
int hostIsIndexableUdata(lua_State* L) {
    bool indexable = false;
    if (lua_type(L, 1) == LUA_TUSERDATA && lua_getmetatable(L, 1) != 0) {
        lua_getfield(L, -1, "apitype");
        const char* const type = lua_tostring(L, -1);
        const std::string_view name = type != nullptr ? type : "";
        indexable = !name.empty() && name != "WString" && name != "ValuedText" &&
                    name != kValuedObjectApiType;
        lua_pop(L, 2);
    }
    lua_pushboolean(L, indexable ? 1 : 0);
    return 1;
}

// A stub that names itself once and then stays quiet. Better than a missing
// function (an addon dies on "attempt to call nil" and the author cannot tell
// whether the gap is theirs or ours) and better than a silent no-op.
int unimplemented(lua_State* L) {
    const char* const name = lua_tostring(L, lua_upvalueindex(1));
    lua_pushvalue(L, lua_upvalueindex(2));
    const bool announced = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!announced) {
        lua_pushboolean(L, 1);
        lua_replace(L, lua_upvalueindex(2));
        const QString subject = QString::fromUtf8(name != nullptr ? name : "?");
        logLine(L, LogLine{.level = LogLine::Level::Warning,
                           .kind = LogLine::Kind::Unimplemented,
                           .subject = subject,
                           .text = QStringLiteral("not implemented by the emulator: %1")
                                       .arg(subject)});
    }
    return 0;
}

// Installs `name` in the table on top of the stack as a self-announcing stub.
void addStub(lua_State* L, const char* table, const char* name) {
    lua_pushfstring(L, "%s.%s", table, name);
    lua_pushboolean(L, 0);
    lua_pushcclosure(L, unimplemented, 2);
    lua_setfield(L, -2, name);
}


// Our own prelude, kept small and in-tree (MIT) rather than vendored: these
// are globals the real client's AddonBase provides but the published common
// scripts do not carry, so an addon that uses them cannot even start without
// them. The timing they report is the emulator's virtual clock.
constexpr const char* kPrelude = R"lua(
local lastStamp = nil

function LogInfoTS( ... )
    lastStamp = common.GetAbsTimeMs()
    LogInfo( ... )
end

function LogInfoTN( ... )
    local now = common.GetAbsTimeMs()
    local delta = lastStamp and ( now - lastStamp ) or 0
    lastStamp = now
    LogInfo( string.format( "[+%dms]", delta ), ... )
end

function LogInfoCommon( ... ) LogInfo( ... ) end

-- The client also extends the built-in libraries (see "Особенности Lua
-- runtime": math.sign / round / clamp / wrap and table.clone). The published
-- common scripts do not carry them, so without these an addon that uses one --
-- the reaction sample cycles its window position through math.wrap -- would die
-- on a nil the game never has.
function math.sign( value )
    return value > 0 and 1 or ( value < 0 and -1 or 0 )
end

-- `limit` is a decimal place, as in the client's own scripts: round( ms, -3 )
-- rounds milliseconds to whole seconds.
function math.round( value, limit )
    local scale = 10 ^ -( limit or 0 )
    return math.floor( value / scale + 0.5 ) * scale
end

function math.clamp( value, low, high )
    if low and value < low then return low end
    if high and value > high then return high end
    return value
end

-- Cyclic within [low, high): wrap( 5, 0, 5 ) is 0.
function math.wrap( value, low, high )
    return low + ( value - low ) % ( high - low )
end

function table.clone( source )
    local copy = {}
    for key, value in pairs( source ) do
        copy[ key ] = value
    end
    return copy
end

-- table.nkeys is NOT in that documented list, and yet published addons call it
-- and work in the game: OLDodin's AddonBase caches it (`local cachedNKeys =
-- table.nkeys`) and UniverseMeter counts every enum with it. Both table.clone
-- and table.nkeys are extensions of the OpenResty LuaJIT fork, so the client is
-- almost certainly built on it while we vendor stock LuaJIT -- where nkeys does
-- not exist and table.new/table.clear are reachable only through require(),
-- which this sandbox bans. Stock LuaJIT's absence was worth four load errors in
-- UniverseMeter (the count died, and with it DMGTYPES and onMyEvent).
-- Counts every key, hash part included -- # would only see the array part.
-- The fork's siblings (isempty/isarray/new/clear) are deliberately NOT added:
-- no addon here asks for one, and the library-field guard now names them aloud
-- the moment one does, which beats guessing at the client's surface.
function table.nkeys( source )
    local count = 0
    for _ in pairs( source ) do
        count = count + 1
    end
    return count
end

-- table.sclone is the same story, and the guard is exactly what named it: it
-- was the ONE thing standing between UniverseMeter and a run (BuffCondition
-- died on it, and with it the whole meter GUI, leaving all 26 of its reactions
-- unsubscribed). Universe leans on it in nine more places.
--
-- Shallow, as the "s" says and as every live call needs: a class table cloned
-- and then given :Init(), a colour table, an event params table. No addon here
-- copies anything whose sub-tables it then expects to be its own.
--
-- table.clone above stays shallow too. The one hint that the client's might be
-- deep is UniverseMeter's AoUMeterUtil, which swapped its own recursive copy
-- for table.clone -- but that function has NO callers in either addon, so it is
-- evidence about a dead line of code and not a reason to change a call that
-- every other addon in the corpus is already using happily.
function table.sclone( source )
    local copy = {}
    for key, value in pairs( source ) do
        copy[ key ] = value
    end
    return copy
end

-- The client's AddonBase aliases a handful of common.* calls as bare globals,
-- and its own interface scripts lean on them; a script that runs in the game
-- would die here without them.
GetEWs = common.GetEmptyWString
IsWs = common.IsWString
IsEWs = common.IsEmptyWString
IsValidWs = common.IsValidText
IntWs = common.FormatInt
FloatWs = common.FormatFloat
NumberWs = common.FormatNumber
CompWs = common.CompareWString
GetIntWs = common.GetIntFromWString

-- Localized strings, as the client's AddonBase exposes them over the text
-- groups. Missing text is an empty WString rather than nil, because callers
-- concatenate the result straight into a tooltip -- and it is reported, unless
-- the caller said the text was optional.
local function groupText( group, sysGroup, sysName, optional )
    if group and group:HasText( sysName ) then
        return group:GetText( sysName )
    end
    if not optional then
        LogError( string.format( "requested text [%s] missing from group [%s]",
            tostring( sysName ), tostring( sysGroup ) ) )
    end
    return common.GetEmptyWString()
end

function GetAddonText( sysGroup, sysName, optional )
    sysGroup = sysGroup or "Common"
    return groupText( common.GetAddonRelatedTextGroup( sysGroup, true ), sysGroup, sysName,
        optional )
end

function GetStateText( sysGroup, sysName, optional )
    sysGroup = sysGroup or "Common"
    return groupText( common.GetStateRelatedTextGroup( sysGroup, true ), sysGroup, sysName,
        optional )
end
)lua";

[[nodiscard]] RunStyles* stylesOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kStyleSheetsKey);
    auto* const styles = static_cast<RunStyles*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return styles;
}


int hostGetCssList(lua_State* L) {
    const bool filtered = !lua_isnoneornil(L, 1);
    if (filtered)
        luaL_checktype(L, 1, LUA_TSTRING);
    lua_newtable(L);
    if (const auto* styles = stylesOf(L)) {
        const QStringList names =
            filtered ? styles->classes(checkLuaText(L, 1)) : styles->classes();
        for (const auto& [at, name] : std::views::enumerate(names)) {
            pushWString(L, name);
            lua_rawseti(L, -2, static_cast<int>(at + 1));
        }
    }
    return 1;
}

} // namespace

void installCommonHost(LuaVm& vm, LogSink sink) {
    lua_State* const L = vm.state();

    // The sink outlives the state: it is owned by the registry as a full
    // userdata with a __gc that destroys the std::function.
    auto* const storage = static_cast<LogSink*>(lua_newuserdata(L, sizeof(LogSink)));
    std::construct_at(storage, std::move(sink));
    lua_newtable(L);
    lua_pushcfunction(L, [](lua_State* state) {
        static_cast<LogSink*>(lua_touserdata(state, 1))->~LogSink();
        return 0;
    });
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, -2);
    lua_setfield(L, LUA_REGISTRYINDEX, kSinkKey);

    vm.declareGlobal("Global", [](lua_State* state) { lua_pushcfunction(state, declareGlobal); });
    vm.declareGlobal("apitype", [](lua_State* state) { lua_pushcfunction(state, apiType); });

    installWStringType(vm);

    vm.declareGlobal("common", [](lua_State* state) {
        lua_newtable(state);
        lua_pushcfunction(state, commonLogAt<LogLine::Level::Info>);
        lua_setfield(state, -2, "LogInfo");
        lua_pushcfunction(state, commonLogAt<LogLine::Level::Warning>);
        lua_setfield(state, -2, "LogWarning");
        lua_pushcfunction(state, commonLogAt<LogLine::Level::Error>);
        lua_setfield(state, -2, "LogError");
        for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
                 {"GetAddonName", hostAddonName},
                 {"GetAddonSysName", hostAddonSysName},
                 {"GetAddonInfo", hostAddonInfo},
                 {"GetLocalization", hostLocalization},
                 // "DEPRECATED... следует использовать apitype" -- and it is
                 // the same answer, so it is literally the same function. The
                 // published LibDnD still calls this one.
                 {"GetApiType", apiType},
                 {"IsWidget", hostIsWidget},
                 {"IsWString", hostIsWString},
                 {"IsValidText", hostIsValidText},
                 {"GetEmptyWString", hostEmptyWString},
                 {"IsEmptyWString", hostIsEmptyWString},
                 {"CompareWString", hostCompareWString<Casing::Sensitive>},
                 {"CompareWStringEx", hostCompareWString<Casing::Insensitive>},
                 {"IsSubstring", hostIsSubstring<Casing::Sensitive>},
                 {"IsSubstringEx", hostIsSubstring<Casing::Insensitive>},
                 {"GetShortString", hostGetShortString},
                 {"SetCursor", hostSetCursor},
                 {"EnableUIRender", hostEnableUIRender},
                 {"IsUIRenderEnabled", hostIsUIRenderEnabled},
                 {"GetLocale", hostGetLocale},
                 {"SetLocale", hostSetLocale},
                 {"GetLocaleList", hostGetLocaleList},
                 {"GetClientArch", hostGetClientArch},
                 {"IsCapsLockEnabled", hostIsCapsLockEnabled},
                 {"IsKeyEnabled", hostIsKeyEnabled},
                 {"IsAvatarNameValid", hostIsAvatarNameValid},
                 {"IsTextFiltered", hostIsTextFiltered},
                 {"IsFatalityPhraseFiltered", hostIsFatalityPhraseFiltered},
                 {"GetFatalityPhraseLimits", hostGetFatalityPhraseLimits},
                 {"EscapeWString", hostEscapeWString},
                 {"IsValuedObject", hostIsValuedObject},
                 {"MakeUserScreenshot", hostMakeUserScreenshot},
                 {"QuitGame", hostQuitGame},
                 {"PlayMusic", hostPlayMusic},
                 {"GetTextureInfo", hostGetTextureInfo},
                 {"GetTextureSize", hostGetTextureSize},
                 {"GetStateName", hostGetStateName},
                 {"GetTerritoryInfo", hostGetTerritoryInfo},
                 {"IsEqualStats", hostIsEqualStats},
                 // The CSS list is answered here and not over the world,
                 // because the classes belong to the ADDON rather than to the
                 // world -- see setAddonStyleSheets. The rest of what used to
                 // sit here (the config vars, the goals, the credits, the
                 // first-payment offer, the set bonuses and the special stats)
                 // is answered over the world by host_rest.cpp.
                 {"GetCSSList", hostGetCssList},
                 // NB no GetStateManagedAddons / State{Load,Unload,Reload}-
                 // ManagedAddon here. They used to answer an empty list and a
                 // flat refusal from this layer; they now answer over the
                 // registry of the client's own stock addons, and they live
                 // with the binding that owns those addons' forms -- the same
                 // place GetAddonMainForm is installed, and the only place
                 // where a binding is certain to exist when they are called.
                 // NB no EnablePersonalEvent/DisablePersonalEvent here. They
                 // were silent no-ops until the world grew a personal-event
                 // gate, and WorldHost::install now registers the real pair over
                 // the top of them. The order happened to be the right way round,
                 // so nothing broke -- but installLibrary's duplicate check found
                 // them, and a registration whose only effect is to be overwritten
                 // is one reorder away from silently winning.
                 {"FormatInt", hostFormatInt},
                 {"FormatFloat", hostFormatFloat},
                 {"FormatNumber", hostFormatNumber}}) {
            lua_pushcfunction(state, fn);
            lua_setfield(state, -2, name);
        }
        // Events, reactions, timers and the resource groups arrive in later
        // layers; until then they announce themselves rather than being absent,
        // because the client's own scripts alias them into api_* globals at
        // load time and a nil would stop the addon before it started.
        for (const char* const name :
             {"RegisterEventHandler", "UnRegisterEventHandler", "RegisterEventHandlerRaw",
              "UnRegisterEventHandlerRaw", "UnRegisterEvent", "RegisterReactionHandlerRaw",
              "UnRegisterReactionHandlerRaw", "RegisterFrameHandler", "UnRegisterFrameHandler",
              "HitFrameHandler", "DelayedCall", "CancelDelayedCall", "GetDelayedCalls",
              "GetAbsTimeMs", "GetIntFromWString"})
            addStub(state, "common", name);
        // "common.CreateValuedObject( text, table, ... )" -- the wrapper an
        // ADDON makes. The two mouse-button masks are accepted and ignored:
        // there is no cursor here to click one with, and the card makes both
        // optional.
        lua_pushcfunction(state, [](lua_State* inner) {
            pushCustomValuedObject(inner, 1, 2);
            return 1;
        });
        lua_setfield(state, -2, "CreateValuedObject");
    });

    // userMods.* -- the addon-facing half of the host.
    vm.declareGlobal("userMods", [](lua_State* state) {
        lua_newtable(state);
        lua_pushcfunction(state, hostToWString);
        lua_setfield(state, -2, "ToWString");
        lua_pushcfunction(state, hostFromWString);
        lua_setfield(state, -2, "FromWString");
        lua_pushcfunction(state, hostSendSelfChatMessage);
        lua_setfield(state, -2, "SendSelfChatMessage");
        lua_pushcfunction(state, hostGetCallStack);
        lua_setfield(state, -2, "GetCallStack");
        for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
                 {"GetGlobalConfigSection", hostGetConfigSection<ConfigScope::Global>},
                 {"SetGlobalConfigSection", hostSetConfigSection<ConfigScope::Global>},
                 {"GetAvatarConfigSection", hostGetConfigSection<ConfigScope::Avatar>},
                 {"SetAvatarConfigSection", hostSetConfigSection<ConfigScope::Avatar>}}) {
            lua_pushcfunction(state, fn);
            lua_setfield(state, -2, name);
        }
        for (const char* const name :
             {"FromValuedText", "GetAccountUniqueId",
              "GetResourcePersistentId", "RegisterEscSequence",
              "NotifyEscSequence"})
            addStub(state, "userMods", name);
    });

    // The client's own AddonBase aliases these as bare globals; addons that run
    // without the common scripts (SampleHelloWorld) call them directly.
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, lua_CFunction>>{
             {"LogInfo", logAt<LogLine::Level::Info>},
             {"LogWarning", logAt<LogLine::Level::Warning>},
             {"LogError", logAt<LogLine::Level::Error>}})
        vm.declareGlobal(name, [fn](lua_State* state) { lua_pushcfunction(state, fn); });

    vm.declareGlobal("isindexableudata", [](lua_State* state) {
        lua_pushcfunction(state, hostIsIndexableUdata);
    });

    // Escape-sequence ranks. The API database does not carry them (they are
    // engine globals, not a documented library), but the client's own plug-in
    // both uses them and prints the real values in its header comment
    // (Scripts/EscapeSequencePlugInUserMods.lua:27-37) -- so unlike the wall's
    // invented constants, these are the game's actual numbers.
    lua_Integer rank = 0;
    for (const char* const name :
         {"ESCAPE_SEQUENCE_RANK_NONE", "ESCAPE_SEQUENCE_RANK_TARGET",
          "ESCAPE_SEQUENCE_RANK_WINDOWS", "ESCAPE_SEQUENCE_RANK_CASTING",
          "ESCAPE_SEQUENCE_RANK_AEMARKER", "ESCAPE_SEQUENCE_RANK_SUPER_WINDOWS",
          "ESCAPE_SEQUENCE_RANK_POPUP_MENU", "ESCAPE_SEQUENCE_RANK_MENU",
          "ESCAPE_SEQUENCE_RANK_SUB_MENU", "ESCAPE_SEQUENCE_RANK_DRAG_N_DROP"}) {
        vm.declareGlobal(name, [rank](lua_State* state) { lua_pushinteger(state, rank); });
        ++rank;
    }

    // After the libraries it reaches into (common, userMods) exist, and before
    // the prelude, which is Lua and could legitimately use it.
    installValuedTextType(vm);
    installValuedObjectType(vm);

    static_cast<void>(vm.run(std::span<const char>(kPrelude, std::char_traits<char>::length(kPrelude)),
                             "emulator prelude", ChunkKind::Source));
}

void setAddonName(LuaVm& vm, const QString& name) {
    setRegistryText(vm.state(), kAddonNameKey, name);
}

void setAddonSysName(LuaVm& vm, const QString& sysName) {
    setRegistryText(vm.state(), kAddonSysNameKey, sysName);
}

void bindAddonStyles(LuaVm& vm, RunStyles& styles) {
    lua_State* const L = vm.state();
    lua_pushlightuserdata(L, &styles);
    lua_setfield(L, LUA_REGISTRYINDEX, kStyleSheetsKey);
}

void setCommonScriptsUsed(LuaVm& vm, bool used) {
    lua_State* const L = vm.state();
    lua_pushboolean(L, used ? 1 : 0);
    lua_setfield(L, LUA_REGISTRYINDEX, kCommonScriptsKey);
}

QString cursorAlias(LuaVm& vm) {
    return registryText(vm.state(), kCursorKey);
}

void publishAddonInfo(LuaVm& source, LuaVm& recipient) {
    auto* from = source.state();
    auto* to = recipient.state();
    lua_getfield(to, LUA_REGISTRYINDEX, kPeerInfo);
    if (!lua_istable(to, -1)) {
        lua_pop(to, 1);
        lua_newtable(to);
        lua_pushvalue(to, -1);
        lua_setfield(to, LUA_REGISTRYINDEX, kPeerInfo);
    }
    pushOwnInfo(from);
    lua_pushstring(to, addonSysNameOf(from).toUtf8().constData());
    if (copyEventPayload(from, -1, to).ok())
        lua_rawset(to, -3);
    else
        lua_pop(to, 1);
    lua_pop(from, 1);
    lua_pop(to, 1);
}

void setUserAddonFacts(LuaVm& vm, const UserAddonFacts& facts) {
    lua_State* const L = vm.state();
    lua_newtable(L);
    for (const auto& [key, text] : {std::pair{"name", &facts.name},
                                    std::pair{"description", &facts.description},
                                    std::pair{"license", &facts.license},
                                    std::pair{"sourceUrl", &facts.sourceUrl},
                                    std::pair{"supportUrl", &facts.supportUrl}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, text] :
         {std::pair{"author", &facts.author}, std::pair{"version", &facts.version}}) {
        pushLuaText(L, *text);
        lua_setfield(L, -2, key);
    }
    // Every LuaJIT number is a double, and a build stamp (~1.8e12 ms) is well
    // inside what one holds exactly.
    lua_pushnumber(L, static_cast<lua_Number>(facts.apiVersion));
    lua_setfield(L, -2, "apiVersion");
    lua_pushnumber(L, static_cast<lua_Number>(facts.buildTime));
    lua_setfield(L, -2, "buildTime");
    lua_setfield(L, LUA_REGISTRYINDEX, kUserAddonFactsKey);
}

void logLine(lua_State* L, LogLine::Level level, const QString& text) {
    logLine(L, LogLine{.level = level, .text = text});
}

bool firstSighting(lua_State* L, const QString& subject) {
    constexpr const char* kSeenKey = "aoui.reported.subjects";
    const QByteArray utf8 = subject.toUtf8();
    lua_getfield(L, LUA_REGISTRYINDEX, kSeenKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kSeenKey);
    }
    lua_pushlstring(L, utf8.constData(), static_cast<std::size_t>(utf8.size()));
    lua_rawget(L, -2);
    const bool seen = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!seen) {
        lua_pushlstring(L, utf8.constData(), static_cast<std::size_t>(utf8.size()));
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    lua_pop(L, 1);
    return !seen;
}

void logLine(lua_State* L, const LogLine& line) {
    if (const LogSink* const sink = sinkOf(L); sink != nullptr && *sink)
        (*sink)(line);
}

void pushUnimplementedStub(lua_State* L, const QString& qualifiedName) {
    lua_pushstring(L, qualifiedName.toUtf8().constData());
    lua_pushboolean(L, 0); // "already announced" flag, flipped on the first call
    lua_pushcclosure(L, unimplemented, 2);
}

// Has to live in this translation unit: `unimplemented` is in the anonymous
// namespace above, so this is the only place its address can be named.
bool isUnimplementedStub(lua_State* L, int index) {
    return lua_tocfunction(L, index) == &unimplemented;
}

int answerNothing(lua_State*) { return 0; }

int answerEmptyTable(lua_State* L) {
    lua_newtable(L);
    return 1;
}

bool isPlaceholder(lua_State* L, int index) {
    const lua_CFunction fn = lua_tocfunction(L, index);
    return fn == &answerNothing || fn == &answerEmptyTable;
}

int indexArgument(lua_State* L, int at) {
    const lua_Number raw = luaL_checknumber(L, at);
    // Truncation toward zero, as the integer read always did: -0.5 is index 0.
    // NaN fails both comparisons and lands on -1 with everything else that
    // names no index.
    constexpr lua_Number kPastInt = 2147483648.0; // 2^31, the first value an int cannot hold
    static_assert(kPastInt == static_cast<lua_Number>(std::numeric_limits<int>::max()) + 1.0);
    return raw > -1.0 && raw < kPastInt ? base::saturateToInteger<int>(raw) : -1;
}

int intArgument(lua_State* L, int at) {
    return base::saturateToInteger<int>(luaL_checknumber(L, at));
}

int intArgumentOr(lua_State* L, int at, int fallback) {
    return base::saturateToInteger<int>(luaL_optnumber(L, at, static_cast<lua_Number>(fallback)));
}

int intFromStack(lua_State* L, int at) { return base::saturateToInteger<int>(lua_tonumber(L, at)); }

std::int64_t int64Argument(lua_State* L, int at) {
    return base::saturateToInteger<std::int64_t>(luaL_checknumber(L, at));
}

std::int64_t int64ArgumentOr(lua_State* L, int at, std::int64_t fallback) {
    // The fallback is not routed through luaL_optnumber: an int64 past 2^53
    // would not survive the trip into a double and back.
    return lua_isnoneornil(L, at) ? fallback : int64Argument(L, at);
}

std::int64_t int64FromStack(lua_State* L, int at) {
    return base::saturateToInteger<std::int64_t>(lua_tonumber(L, at));
}

} // namespace aoui::emu
