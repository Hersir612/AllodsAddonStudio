#include "emu/host_services.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_items.h"
#include "emu/host_spells.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_services.h"
#include "emu/wstring.h"

namespace aoui::emu {

bool mayReplaceActionPanel(lua_State* L) {
    return LuaInputScope::insideMouseButton(L) && !worldOf(L).avatar().inCombat;
}

namespace {
constexpr int kMaxLetters = 20;
constexpr std::array kMailOperations{"CmdMailGroupOperationOperationType_MARKREAD",
                                     "CmdMailGroupOperationOperationType_GETATTACHMENT",
                                     "CmdMailGroupOperationOperationType_DELETE",
                                     "CmdMailGroupOperationOperationType_GETATTACHMENT_DELETE"};

void mailResult(WorldHost& world, const QString& status) {
    world.fireEvent("EVENT_MAILBOX_SERVER_OPERATION_RESULT",
                    EventPayload().set("sysResult", Ascii{.text = status}));
}
} // namespace

void openPostbox(WorldHost& world) {
    if (world.npc().interlocutor() && !world.selectService(NpcService::Mail))
        return;
    if (world.services().openMailBox()) {
        world.fireEvent("EVENT_MAILBOX_ACTIVATED");
        if (world.services().mailBoxOpen())
            world.fireEvent("EVENT_MAILBOX_CHANGED");
    }
}

void closePostbox(WorldHost& world) {
    if (!world.services().mailBoxOpen())
        return;
    if (world.npc().service() == NpcService::Mail)
        world.leaveService();
    else {
        world.services().closeMailBox();
        world.fireEvent("EVENT_MAILBOX_CLOSED");
        if (!world.services().mailBoxOpen())
            world.fireEvent("EVENT_MAILBOX_CHANGED");
    }
}

void WorldHost::requestMailPage(std::size_t from, std::size_t count) {
    if (!services_.mailBoxOpen() || count == 0)
        return;
    services_.requestMails(from, count);
    fireEvent("EVENT_MAILBOX_CHANGED");
    mailResult(*this, QStringLiteral("ENUM_MailServiceReply_Succeeded"));
}

bool WorldHost::operateMail(MailOperation operation, std::span<const std::size_t> ids, int slot) {
    using enum MailOperation;
    if (ids.empty() || std::cmp_greater(ids.size(), kMaxLetters))
        return false;
    const bool groupTake = operation == Take || operation == TakeAndDelete;
    const bool remove = operation == Delete || operation == Return || operation == TakeAndDelete;
    const bool takeMoney = groupTake || operation == Money;
    const bool takeItems = groupTake || operation == Items;
    // Callbacks can delete letters, switch services or issue another request.
    // Keep only value copies of the event destinations across the first event.
    struct Notice {
        std::size_t id = 0;
        const char* event = nullptr;
    };
    std::vector<Notice> notices;
    for (const auto id : ids) {
        const auto* entry = services_.letter(id);
        if (operation == Money || (groupTake && entry && entry->money > 0))
            notices.push_back({.id = id, .event = "EVENT_MAIL_EXTRACT_MONEY_RESULT"});
        if (operation == Items || (groupTake && entry && entry->hasItems))
            notices.push_back({.id = id, .event = "EVENT_MAIL_EXTRACT_ITEMS_RESULT"});
        if (operation == Return)
            notices.push_back({.id = id, .event = "EVENT_MAIL_RETURN_RESULT"});
        else if (remove)
            notices.push_back({.id = id, .event = "EVENT_MAIL_DELETE_RESULT"});
    }
    const auto finish = [this, &notices](const QString& status) {
        for (const auto& [id, event] : notices) {
            const SubjectRef mail{.subject =
                                      ServiceEntryRef{.kind = ServiceList::Mail, .entry = id}};
            fireEvent(event,
                      EventPayload().set("mailId", mail).set("sysResult", Ascii{.text = status}));
        }
        mailResult(*this, status);
        return status == u"ENUM_MailServiceReply_Succeeded";
    };
    if (!services_.mailBoxOpen())
        return finish(QStringLiteral("ENUM_MailServiceReply_NotTalkingToMailBox"));
    if (slot < -1 || slot >= ServiceWorld::kMaxMailItems)
        return finish(QStringLiteral("ENUM_MailServiceReply_MailItemNotFound"));
    // Plan the entire transfer before spending any of the attachments. Their
    // existing item ids follow them into the bag, including partial extraction.
    std::vector<std::pair<int, ItemId>> placements;
    std::map<QString, std::int64_t> incoming;
    std::int64_t amount = 0;
    int next = 0;
    constexpr auto bag = ItemContainer::Inventory;
    for (const auto id : ids) {
        const auto* entry = services_.letter(id);
        if (!entry || std::ranges::count(ids, id) != 1)
            return finish(QStringLiteral("ENUM_MailServiceReply_MailNotFound"));
        if (operation == Return && !entry->returnAllowed)
            return finish(QStringLiteral("ENUM_MailServiceReply_CannotReturnMail"));
        if (takeMoney) {
            if (entry->money < 0 ||
                entry->money > std::numeric_limits<std::int64_t>::max() - amount)
                return finish(QStringLiteral("ENUM_MailServiceReply_MoneyOverflow"));
            amount += entry->money;
        }
        if (!takeItems)
            continue;
        for (const auto& [position, item] : entry->attachments) {
            if (slot != -1 && slot != position)
                continue;
            const auto* attachment = items_.find(item);
            if (!attachment || attachment->count <= 0 || items_.placementOf(item))
                return finish(QStringLiteral("ENUM_MailServiceReply_MailItemRemoved"));
            while (next < items_.sizeOf(bag) && items_.at(bag, next))
                ++next;
            if (next >= items_.sizeOf(bag))
                return finish(QStringLiteral("ENUM_MailServiceReply_BagFull"));
            incoming[attachment->resourceId] += attachment->count;
            placements.emplace_back(next++, item);
        }
    }
    for (const auto& placement : placements) {
        const auto& item = *items_.find(placement.second);
        if (!withinOwnershipLimit(items_, item, incoming.at(item.resourceId)))
            return finish(QStringLiteral("ENUM_MailServiceReply_OwnershipLimitExceeded"));
    }
    if (operation == Money && amount == 0)
        return finish(QStringLiteral("ENUM_MailServiceReply_NoMoneyInMail"));
    if (operation == Items && placements.empty())
        return finish(QStringLiteral("ENUM_MailServiceReply_MailItemNotFound"));
    if (amount > 0 && !changeMoney(amount))
        return finish(QStringLiteral("ENUM_MailServiceReply_MoneyOverflow"));
    for (const auto& [target, item] : placements)
        items_.place(bag, target, item);
    for (const auto id : ids) {
        if (remove) {
            // Existence and uniqueness were checked before the first transfer.
            static_cast<void>(services_.deleteMail(id));
            continue;
        }
        auto& entry = *services_.letter(id);
        entry.read = true;
        if (takeMoney)
            entry.money = 0;
        if (takeItems && !entry.attachments.empty()) {
            if (slot == -1)
                entry.attachments.clear();
            else
                entry.attachments.erase(slot);
            entry.hasItems = !entry.attachments.empty();
        }
    }
    const bool invalidate = remove || groupTake || operation == Read;
    if (invalidate)
        services_.forgetMailRequest();
    if (amount > 0)
        announceMoney();
    if (!placements.empty())
        announceItems("EVENT_INVENTORY_CHANGED");
    fireEvent(invalidate ? "EVENT_MAILBOX_CHANGED_ON_SERVER" : "EVENT_MAILBOX_MAIL_CHANGED");
    return finish(QStringLiteral("ENUM_MailServiceReply_Succeeded"));
}

namespace {

[[nodiscard]] ServiceWorld& servicesOf(lua_State* L) { return worldOf(L).services(); }

// ---- the mail box -----------------------------------------------------------

void pushMailId(lua_State* L, std::size_t which) {
    pushObjectId(L, ObjectSubject{ServiceEntryRef{.kind = ServiceList::Mail, .entry = which}});
}

// "d, h, m, s" -- the client reports a remaining time broken up rather than as
// one number, because that is what a letter's countdown is drawn from.
void pushRemaining(lua_State* L, std::int64_t remainingMs) {
    constexpr std::int64_t kSecond = 1000;
    constexpr std::int64_t kMinute = 60 * kSecond;
    constexpr std::int64_t kHour = 60 * kMinute;
    constexpr std::int64_t kDay = 24 * kHour;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"d", remainingMs / kDay},
             {"h", remainingMs % kDay / kHour},
             {"m", remainingMs % kHour / kMinute},
             {"s", remainingMs % kMinute / kSecond}}) {
        lua_pushinteger(L, static_cast<lua_Integer>(value));
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "remainingTime");
}

void pushLetter(lua_State* L, std::size_t which, const FixtureMail& letter) {
    lua_newtable(L);
    pushMailId(L, which);
    lua_setfield(L, -2, "mailId");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"subject", &letter.subject},
             {"body", &letter.body},
             {"participantName", &letter.participantName}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(letter.money));
    lua_setfield(L, -2, "money");
    lua_pushboolean(L, letter.read ? 1 : 0);
    lua_setfield(L, -2, "isRead");
    lua_pushboolean(L, letter.hasItems ? 1 : 0);
    lua_setfield(L, -2, "hasItems");
    lua_newtable(L);
    lua_pushboolean(L, letter.read ? 1 : 0);
    lua_setfield(L, -2, "readByOwner");
    lua_pushboolean(L, letter.read ? 1 : 0);
    lua_setfield(L, -2, "readByRecipient");
    lua_pushboolean(L, letter.returnAllowed ? 1 : 0);
    lua_setfield(L, -2, "returnAllowed");
    for (const auto* key : {"accountShared", "returned", "fromSystem"}) {
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, key);
    }
    lua_setfield(L, -2, "flags");
    lua_newtable(L);
    for (const auto& [position, id] : letter.attachments) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = id}});
        lua_rawseti(L, -2, position);
    }
    lua_setfield(L, -2, "items");
    pushRemaining(L, letter.remainingMs);
}

// "table of tables или nil - NIL ЕСЛИ ПИСЕМ НЕТ" -- an empty box answers
// nothing at all, not an empty list, and an addon branches on exactly that.
// "Пришедшие с сервера данные можно получить посредством GetMails ... пока
// запрос не будет выполнен заново, GetMails будет возвращать NIL."
//
// So the list is the answer to a REQUEST and not the box itself: an addon that
// has not asked gets nothing, and one whose page went stale gets nothing again.
// The window is the one RequestMails asked for -- start and count, not the
// whole box.
int mailGetMails(lua_State* L) {
    const auto page = servicesOf(L).requestedMail();
    if (page.empty())
        return 0;
    lua_newtable(L);
    int at = 0;
    for (const auto& letter : page) {
        pushLetter(L, letter.id, letter);
        lua_rawseti(L, -2, at++); // "индексируемый с 0"
    }
    return 1;
}

// ---- the postbox as a state machine ------------------------------------------

int mailIsInteracting(lua_State* L) {
    lua_pushboolean(L, servicesOf(L).mailBoxInteracting() ? 1 : 0);
    return 1;
}

int mailOpen(lua_State* L) {
    openPostbox(worldOf(L));
    return 0;
}

int mailClose(lua_State* L) {
    closePostbox(worldOf(L));
    return 0;
}

int mailRequestMails(lua_State* L) {
    const int from = indexArgument(L, 1);
    const int count = indexArgument(L, 2);
    if (from >= 0 && count > 0)
        worldOf(L).requestMailPage(static_cast<std::size_t>(from), static_cast<std::size_t>(count));
    return 0;
}

int mailRequestGroupOperation(lua_State* L) {
    if (!lua_istable(L, 2) || lua_isnumber(L, 1) == 0)
        return 0;
    const auto operation = enumAt(lua_tonumber(L, 1), MailOperation::TakeAndDelete);
    if (!operation || static_cast<double>(std::to_underlying(*operation)) != lua_tonumber(L, 1))
        return 0;
    // The request list starts at one, even though GetMails returns zero-based rows.
    std::vector<std::size_t> ids;
    const auto count = lua_objlen(L, 2);
    if (count == 0 || count > kMaxLetters)
        return 0;
    for (int at = 1; std::cmp_less_equal(at, count); ++at) {
        lua_rawgeti(L, 2, at);
        const auto ref = objectIdServiceAt(L, -1);
        lua_pop(L, 1);
        if (!ref || ref->kind != ServiceList::Mail)
            return 0;
        ids.push_back(ref->entry);
    }
    // The asynchronous result event is the group's only output.
    static_cast<void>(worldOf(L).operateMail(*operation, ids));
    return 0;
}

[[nodiscard]] int attachmentSlot(lua_State* L) {
    if (lua_isnoneornil(L, 2))
        return -1;
    const int index = intFromStack(L, 2);
    if (lua_isnumber(L, 2) == 0 || lua_tonumber(L, 2) != static_cast<double>(index) || index < -1)
        return ServiceWorld::kMaxMailItems;
    return index;
}

template <MailOperation Operation>
int mailSingle(lua_State* L) {
    const auto ref = objectIdServiceAt(L, 1);
    const int slot = Operation == MailOperation::Items ? attachmentSlot(L) : -1;
    const bool done = ref && ref->kind == ServiceList::Mail &&
                      worldOf(L).operateMail(Operation, std::array{ref->entry}, slot);
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

int mailGetMail(lua_State* L) {
    const std::optional<ServiceEntryRef> ref = objectIdServiceAt(L, 1);
    if (!ref.has_value() || ref->kind != ServiceList::Mail)
        return 0;
    const auto page = servicesOf(L).requestedMail();
    const auto letter = std::ranges::find(page, ref->entry, &FixtureMail::id);
    if (letter == page.end())
        return 0;
    pushLetter(L, ref->entry, *letter);
    return 1;
}

int mailGetInfo(lua_State* L) {
    const ServiceWorld& services = servicesOf(L);
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(services.mail().size()));
    lua_setfield(L, -2, "totalMessages");
    lua_pushinteger(L, services.unread());
    lua_setfield(L, -2, "unreadMessages");
    return 1;
}

int mailGetLimits(lua_State* L) {
    lua_newtable(L);
    lua_pushinteger(L, ServiceWorld::kMaxMailItems);
    lua_setfield(L, -2, "maxMailItemsCount");
    return 1;
}

// "Операции можно выполнять только с АКТИВНЫМ почтовым ящиком", and active is
// what mailBox.Open makes it -- which is why this is no longer "there are
// letters, so it must be open".
int mailIsActive(lua_State* L) {
    lua_pushboolean(L, servicesOf(L).mailBoxOpen() ? 1 : 0);
    return 1;
}

// ---- the key bindings -------------------------------------------------------

int bindingGetSections(lua_State* L) {
    const std::vector<FixtureBindSection>& sections = servicesOf(L).bindings();
    lua_newtable(L);
    for (const auto& [at, section] : std::views::enumerate(sections)) {
        pushLuaText(L, section.sysName);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексация [0..]"
    }
    return 1;
}

int bindingGetSection(lua_State* L) {
    const auto& services = servicesOf(L);
    const FixtureBindSection* const section = services.section(checkLuaText(L, 1));
    if (section == nullptr)
        return 0;
    lua_newtable(L);
    pushLuaText(L, section->sysName);
    lua_setfield(L, -2, "sysName");
    pushWString(L, section->name);
    lua_setfield(L, -2, "name");
    lua_newtable(L);
    int index = 0;
    const auto pushBindName = [&](const QString& name) {
        pushLuaText(L, name);
        lua_rawseti(L, -2, index++);
    };
    for (const auto& bind : section->binds)
        pushBindName(bind.sysName);
    if (section->sysName == u"Interface") {
        const auto interact = QStringLiteral("Interact");
        if (const auto* binding = services.bind(section->sysName, interact);
            binding != nullptr && binding->sysName != interact)
            pushBindName(interact);
        for (int slot = 1; slot <= ServiceWorld::kStockActionBinds; ++slot) {
            const auto alias = QStringLiteral("ActionSlot%1").arg(slot);
            if (const auto* binding = services.bind(section->sysName, alias);
                binding != nullptr && binding->sysName != alias)
                pushBindName(alias);
        }
    }
    lua_setfield(L, -2, "bindNames");
    return 1;
}

int bindingGetBind(lua_State* L) {
    const auto name = checkLuaText(L, 2);
    const FixtureBind* const bind = servicesOf(L).bind(checkLuaText(L, 1), name);
    if (bind == nullptr)
        return 0;
    lua_newtable(L);
    pushLuaText(L, name);
    lua_setfield(L, -2, "sysName");
    pushWString(L, bind->name);
    lua_setfield(L, -2, "name");
    // "keys: table - список КОМБИНАЦИЙ клавиш бинда, индексация [0..], значения:
    // table - список клавиш из которых состоит данная комбинация". Two levels,
    // not one: a combination is written "Ctrl+W" in the fixture and reported as
    // the keys it is made of.
    lua_newtable(L);
    for (const auto& [at, combination] : std::views::enumerate(bind->keys)) {
        lua_newtable(L);
        int key = 0;
        for (const QString& part : combination.split(QLatin1Char('+'), Qt::SkipEmptyParts)) {
            pushWString(L, part);
            lua_rawseti(L, -2, key++);
        }
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексация [0..]"
    }
    lua_setfield(L, -2, "keys");
    return 1;
}

// ---- the action panel -------------------------------------------------------

int avatarGetMaxActionCount(lua_State* L) {
    lua_pushinteger(L, ServiceWorld::kActionSlots);
    return 1;
}

void pushEmoteId(lua_State* L, std::size_t which) {
    pushObjectId(L, ObjectSubject{ServiceEntryRef{.kind = ServiceList::Emote, .entry = which}});
}

// "nil, если действия в слоте нет" -- an empty slot answers nothing.
int avatarGetActionInfo(lua_State* L) {
    auto& world = worldOf(L);
    const auto* entry = world.activePanel().action(indexArgument(L, 1));
    if (!entry)
        return 0;
    const auto action = *entry;
    lua_newtable(L);
    lua_getglobal(L, enumName(kActionTypeNames, action.type));
    lua_setfield(L, -2, "type");
    switch (action.type) {
    case ActionType::Spell:
        if (!atOrNull(world.settings().spells, action.index))
            return 0;
        pushSheetId(L, SheetList::Spell, action.index);
        break;
    case ActionType::Item: {
        const auto item = static_cast<ItemId>(action.index);
        if (!world.items().find(item))
            return 0;
        pushObjectId(L, ItemRef{.item = item});
        break;
    }
    case ActionType::Emote:
        pushEmoteId(L, action.index);
        break;
    case ActionType::Mount:
    case ActionType::Metamorph:
        pushMountId(L, action.index);
        break;
    case ActionType::MountSkin:
        pushMountSkinId(L, action.index, action.skin);
        break;
    case ActionType::Macro:
        return 0;
    }
    lua_setfield(L, -2, "id");
    return 1;
}

template <ActionType Kind>
int avatarBindToActionPanel(lua_State* L) {
    auto& world = worldOf(L);
    if constexpr (Kind == ActionType::Spell || Kind == ActionType::Item)
        if (world.avatar().inCombat)
            return 0;
    const int slot = indexArgument(L, 2);
    PanelAction action{.type = Kind};
    if constexpr (Kind == ActionType::Spell) {
        const auto* info = resourceIdAt(L, 1, ResourceKind::Spell);
        if (!info)
            return 0;
        const auto& book = world.settings().spells;
        const auto it = std::ranges::find(book, info->sysName, &FixtureSpell::sysName);
        if (it == book.end())
            return 0;
        action.index = static_cast<std::size_t>(it - book.begin());
    } else if constexpr (Kind == ActionType::Item) {
        const auto id = objectIdItemAt(L, 1);
        if (!id || !world.items().placementOf(*id))
            return 0;
        action.index = index(*id);
    } else {
        const auto id = objectIdServiceAt(L, 1);
        if (!id || id->kind != ServiceList::Emote ||
            !atOrNull(world.services().emotes(), id->entry))
            return 0;
        action.index = id->entry;
    }
    if (world.activePanel().bindAction(slot, action))
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

int avatarUnBindFromActionPanel(lua_State* L) {
    auto& world = worldOf(L);
    if (!world.avatar().inCombat && world.activePanel().clearAction(indexArgument(L, 1)))
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

int avatarClearActionPanel(lua_State* L) {
    auto& world = worldOf(L);
    if (mayReplaceActionPanel(L) && world.activePanel().clear())
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

int avatarSwapActionsInActionPanel(lua_State* L) {
    const int from = indexArgument(L, 1);
    const int to = indexArgument(L, 2);
    auto& world = worldOf(L);
    if (!world.avatar().inCombat && world.activePanel().swapActions(from, to))
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

// ---- the emote list ---------------------------------------------------------

int avatarGetEmotes(lua_State* L) {
    const std::vector<FixtureEmote>& emotes = servicesOf(L).emotes();
    lua_newtable(L);
    for (std::size_t at = 0; at < emotes.size(); ++at) {
        pushEmoteId(L, at);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексация с 1"
    }
    return 1;
}

int avatarGetEmoteInfo(lua_State* L) {
    const std::optional<ServiceEntryRef> ref = objectIdServiceAt(L, 1);
    const std::vector<FixtureEmote>& emotes = servicesOf(L).emotes();
    const FixtureEmote* const emote =
        ref.has_value() && ref->kind == ServiceList::Emote ? atOrNull(emotes, ref->entry) : nullptr;
    if (emote == nullptr)
        return 0;
    lua_newtable(L);
    pushEmoteId(L, ref->entry);
    lua_setfield(L, -2, "id");
    pushWString(L, emote->name);
    lua_setfield(L, -2, "name");
    pushWString(L, emote->description);
    lua_setfield(L, -2, "description");
    // "canRun: можно ли проиграть эмоцию сейчас" -- anything is playable while
    // standing still, which is what a run always is.
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "canRun");
    lua_pushboolean(L, emote->hasMood ? 1 : 0);
    lua_setfield(L, -2, "hasMood");
    lua_newtable(L);
    for (const auto& [at, alias] : std::views::enumerate(emote->aliases)) {
        pushWString(L, alias);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    lua_setfield(L, -2, "aliases");
    // "sysName ... совпадающее с идентификатором эмоции при запуске через чат"
    // -- a plain string, and the card's own example concatenates it without a
    // check. It was missing, and unit.GetMoodEmoteId's example reads it too.
    if (!emote->imageRef.isEmpty()) {
        pushGameTextureId(L, emote->sysName.toStdString(), emote->imageRef.toStdString());
        lua_setfield(L, -2, "image");
    }
    pushLuaText(L, emote->sysName);
    lua_setfield(L, -2, "sysName");
    for (const auto& [key, text] : std::initializer_list<std::pair<const char*, const QString*>>{
             {"textTarget", &emote->textTarget}, {"textNoTarget", &emote->textNoTarget}}) {
        pushWString(L, *text);
        lua_setfield(L, -2, key);
    }
    return 1;
}

// ---- the rebinding flow -----------------------------------------------------
//
// A run has no keyboard, so the KEY is what a fixture or the dock plays the part
// of; everything else about the flow is real state. Modelled whole because half
// of it answers worse than none: an addon that sees IsWaitingRebind() true and
// never sees a key draws its "press a key" dialog forever.

int bindingStartRebind(lua_State* L) {
    WorldHost& world = worldOf(L);
    // "Сторонним аддонам запрещено использовать данную функцию пока персонаж
    // игрока находится в бою" -- the client's own restriction, and the only one
    // of this library that depends on the world outside it.
    if (world.avatar().inCombat)
        return 0;
    if (world.services().startRebind(checkLuaText(L, 1), checkLuaText(L, 2), indexArgument(L, 3)))
        world.fireEvent("EVENT_BINDING_CHANGED");
    return 0;
}

int bindingIsWaitingRebind(lua_State* L) {
    lua_pushboolean(L, servicesOf(L).waitingRebind() ? 1 : 0);
    return 1;
}

int bindingHasRebind(lua_State* L) {
    lua_pushboolean(L, servicesOf(L).hasRebind() ? 1 : 0);
    return 1;
}

// "string - системное имя горячей клавиши" -- and nothing at all while the UI
// is still listening, which is the branch that keeps the dialog up.
int bindingGetRebindKey(lua_State* L) {
    const ServiceWorld& services = servicesOf(L);
    if (!services.hasRebind())
        return 0;
    pushLuaText(L, services.rebind()->key);
    return 1;
}

// "Конфликт сообщается только в том случае, если есть распознанная, но еще не
// применённая горячая клавиша" -- so the record is always a table, and only its
// isConflict flag says whether the other two fields are there.
int bindingGetRebindConflict(lua_State* L) {
    QString section;
    const FixtureBind* const conflict = servicesOf(L).rebindConflict(section);
    lua_newtable(L);
    lua_pushboolean(L, conflict != nullptr ? 1 : 0);
    lua_setfield(L, -2, "isConflict");
    if (conflict == nullptr)
        return 1;
    pushLuaText(L, section);
    lua_setfield(L, -2, "sysSection");
    pushLuaText(L, conflict->sysName);
    lua_setfield(L, -2, "sysBind");
    return 1;
}

int bindingApplyRebind(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.services().applyRebind())
        world.fireEvent("EVENT_BINDING_CHANGED");
    return 0;
}

int bindingCancelRebind(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (!world.services().waitingRebind())
        return 0;
    world.services().cancelRebind();
    world.fireEvent("EVENT_BINDING_CHANGED");
    return 0;
}

int bindingRemoveBind(lua_State* L) {
    WorldHost& world = worldOf(L);
    if (world.services().removeBind(checkLuaText(L, 1), checkLuaText(L, 2), indexArgument(L, 3)))
        world.fireEvent("EVENT_BINDING_CHANGED");
    return 0;
}

// The three that move the whole set at once. Each announces, because each is a
// change an addon redraws its whole key list from.
enum class BindingEdit : std::uint8_t { Apply, Cancel, Reset };

template <BindingEdit Which>
int bindingEditAll(lua_State* L) {
    WorldHost& world = worldOf(L);
    if constexpr (Which == BindingEdit::Apply)
        world.services().applyBindings();
    else if constexpr (Which == BindingEdit::Cancel)
        world.services().cancelBindings();
    else
        world.services().resetBindingsToDefault();
    world.fireEvent("EVENT_BINDING_CHANGED");
    return 0;
}

} // namespace

void installServiceLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    for (const auto& [at, name] : std::views::enumerate(kActionTypeNames))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });

    for (const auto& [at, name] : std::views::enumerate(kMailOperations))
        vm.declareGlobal(name, [at](lua_State* stateL) {
            lua_pushinteger(stateL, static_cast<lua_Integer>(at));
        });
    installLibrary(L, "mailBox",
                   {{"GetMails", mailGetMails},
                    {"GetMail", mailGetMail},
                    {"GetInfo", mailGetInfo},
                    {"GetLimits", mailGetLimits},
                    {"IsActive", mailIsActive},
                    {"IsReady", mailIsActive},
                    {"ExtractMailItems", mailSingle<MailOperation::Items>},
                    {"ExtractMailMoney", mailSingle<MailOperation::Money>},
                    {"IsInteracting", mailIsInteracting},
                    {"Open", mailOpen},
                    {"Close", mailClose},
                    {"RequestMails", mailRequestMails},
                    {"RequestMailGroupOperation", mailRequestGroupOperation},
                    {"ReturnMailToSender", mailSingle<MailOperation::Return>}});

    installLibrary(L, "binding",
                   {{"GetSections", bindingGetSections},
                    {"GetSection", bindingGetSection},
                    {"GetBind", bindingGetBind},
                    {"StartRebind", bindingStartRebind},
                    {"IsWaitingRebind", bindingIsWaitingRebind},
                    {"HasRebind", bindingHasRebind},
                    {"GetRebindKey", bindingGetRebindKey},
                    {"GetRebindConflict", bindingGetRebindConflict},
                    {"ApplyRebind", bindingApplyRebind},
                    {"CancelRebind", bindingCancelRebind},
                    {"RemoveBind", bindingRemoveBind},
                    {"Apply", bindingEditAll<BindingEdit::Apply>},
                    {"Cancel", bindingEditAll<BindingEdit::Cancel>},
                    {"ResetToDefault", bindingEditAll<BindingEdit::Reset>}});

    installLibrary(L, "avatar",
                   {{"GetMaxActionCount", avatarGetMaxActionCount},
                    {"GetActionInfo", avatarGetActionInfo},
                    {"BindSpellToActionPanel", avatarBindToActionPanel<ActionType::Spell>},
                    {"BindItemToActionPanel", avatarBindToActionPanel<ActionType::Item>},
                    {"BindEmoteToActionPanel", avatarBindToActionPanel<ActionType::Emote>},
                    {"UnBindFromActionPanel", avatarUnBindFromActionPanel},
                    {"ClearActionPanel", avatarClearActionPanel},
                    {"SwapActionsInActionPanel", avatarSwapActionsInActionPanel},
                    {"GetEmotes", avatarGetEmotes},
                    {"GetEmoteInfo", avatarGetEmoteInfo}});
}

} // namespace aoui::emu
