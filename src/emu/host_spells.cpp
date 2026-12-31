#include "emu/host_spells.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <lua.hpp>

#include "emu/event_payload.h"
#include "emu/host_common.h"
#include "emu/host_services.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/lua_string.h"
#include "emu/lua_vm.h"
#include "emu/resource_ids.h"
#include "emu/texture_ids.h"
#include "emu/valued_object.h"
#include "emu/valued_text.h"
#include "emu/world_fixture.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"
#include "emu/world_queue.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "emu/world_sheet.h"
#include "emu/wstring.h"

namespace aoui::emu {
namespace {

void pushSpellId(lua_State* L, const FixtureSpell& spell) {
    pushResourceId(L, ResourceKind::Spell, worldOf(L).spellResourceId(spell));
}

// Which spell a SpellId names. By sysName, because that is the key it was
// interned under and the only thing the resource carries back -- the same
// resolution the quest book makes.
[[nodiscard]] std::optional<std::size_t> spellIndexAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::Spell);
    if (info == nullptr)
        return std::nullopt;
    const auto& spells = worldOf(L).settings().spells;
    const auto found = std::ranges::find(spells, info->sysName, &FixtureSpell::sysName);
    if (found == spells.end())
        return std::nullopt;
    return static_cast<std::size_t>(found - spells.begin());
}

[[nodiscard]] const FixtureSpell* spellAt(lua_State* L, int at) {
    const auto index = spellIndexAt(L, at);
    return index ? &worldOf(L).settings().spells.at(*index) : nullptr;
}

// "список SpellId умений и заклинаний (индексация с 1)".
int avatarGetSpellBook(lua_State* L) {
    const std::vector<FixtureSpell>& book = worldOf(L).settings().spells;
    lua_newtable(L);
    for (const auto& [at, spell] : std::views::enumerate(book)) {
        pushSpellId(L, spell);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int avatarHasSpell(lua_State* L) {
    lua_pushboolean(L, spellAt(L, 1) != nullptr ? 1 : 0);
    return 1;
}

// A SpellId is a RESOURCE id, and a resource exists whether or not the
// character has learned it: the wardrobe hands out ids for auras nobody has
// bought, and checkroomLib.IsHideSpellWhileNotLearned exists precisely because
// that is a normal state. So spellLib describes anything that was interned as a
// spell, and only the parts that depend on HAVING it fall back to a default.
//
// Answering nil instead was a real break: HelpAura reads .name off the answer
// for every aura in the wardrobe collection, learned or not.
int spellGetDescription(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Spell);
    if (resource == nullptr)
        return 0;
    const auto index = spellIndexAt(L, 1);
    const auto* spell = index ? &worldOf(L).settings().spells.at(*index) : nullptr;
    lua_newtable(L);
    pushWString(L, spell != nullptr ? spell->name : resource->name);
    lua_setfield(L, -2, "name");
    // "description: ValuedText or nil -- описание с подставленными текущими
    // значениями параметров" -- a ValuedText, because a caller formats it.
    pushPlainValuedText(L, spell != nullptr ? spell->description : resource->description);
    lua_setfield(L, -2, "description");
    pushLuaText(L, resource->sysName);
    lua_setfield(L, -2, "sysName");
    // A book action has an ObjectId even before it is bound to the panel.
    if (index) {
        pushSheetId(L, SheetList::Spell, *index);
        lua_setfield(L, -2, "objectId");
    }
    return 1;
}

// The sysName is carried by the RESOURCE, so this answers for an unlearned
// spell too -- it is the one thing about a spell that never depends on having it.
int spellGetSysName(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Spell);
    if (resource == nullptr)
        return 0;
    pushLuaText(L, resource->sysName);
    return 1;
}

// Same rule as GetDescription: any spell resource answers. One that is not in
// the book is simply off in every way -- which is a state, not an absence, and
// is what an addon walking a wardrobe collection reads for the auras it has not
// bought yet.
int spellGetState(lua_State* L) {
    if (resourceIdAt(L, 1, ResourceKind::Spell) == nullptr)
        return 0;
    static const FixtureSpell kUnlearned; // QString members: not a literal type
    const FixtureSpell* const known = spellAt(L, 1);
    const FixtureSpell* const spell = known != nullptr ? known : &kUnlearned;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"enabled", known != nullptr && spell->enabled},
             {"autocastOn", spell->autocast},
             // "false, если не приготовлено, или подготовка вообще не требуется"
             // -- an instant spell is never "prepared", and a readied one is,
             // which is what avatar.PrepareSpell writes and this reads back.
             {"prepared", known != nullptr && worldOf(L).casting().prepared == spell->sysName},
             {"isActive", spell->active}}) {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, key);
    }
    return 1;
}

int spellGetCooldown(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(spell->cooldownMs));
    lua_setfield(L, -2, "durationMs");
    lua_pushnumber(L, static_cast<lua_Number>(worldOf(L).spellCooldownRemaining(*spell)));
    lua_setfield(L, -2, "remainingMs");
    lua_pushboolean(L, spell->ignoreGlobalCooldown ? 1 : 0);
    lua_setfield(L, -2, "ignoreGlobalCooldown");
    return 1;
}

int spellGetCurrentValues(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"manaCost", spell->manaCost}, {"prepareDuration", spell->prepareDurationMs}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"range", spell->range},
             {"minRange", spell->minRange},
             // "если спелл не AE-шный, то возвращается 0.0" -- zero is the
             // documented answer, not an absent field.
             {"radius", spell->radius}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    lua_pushnumber(L, static_cast<lua_Number>(spell->cooldownMs));
    lua_setfield(L, -2, "predictedCooldown");
    return 1;
}

// CanRunAvatar checks eligibility and optionally caster resources. Cooldown
// and the current cast matter when the spell is actually launched.
int spellCanRunAvatar(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    using enum WorldHost::CasterResources;
    const auto resources = lua_isboolean(L, 2) && lua_toboolean(L, 2) != 0 ? Ignore : Check;
    // CanRunAvatar ignores target restrictions. Launching the spell still
    // checks the actual target through WorldHost::startCasting.
    const auto& world = worldOf(L);
    const bool eligible =
        spell->enabled &&
        (spell->changeForm.isEmpty() || (world.avatar().className == u"WARLOCK" &&
                                         world.avatar().characterForm != spell->changeForm)) &&
        (resources == Ignore || world.avatar().mana >= spell->manaCost);
    lua_pushboolean(L, eligible ? 1 : 0);
    return 1;
}


// ---- casting ----------------------------------------------------------------
//
// "prepared" is a field spellLib reports, so preparing a spell is state a
// script reads back rather than something that only happens. Every writer here
// is refused for a spell the avatar does not know and for one the client would
// not let it throw -- a disabled spell fails, and the card says so outright
// ("если false, то спел не удастся").

// The activity comes from the current instance, not a character's PvP flag,
// a joined queue or an outdoor zone that happens to allow combat.
[[nodiscard]] bool spellInputAllowed(lua_State* L) {
    const auto& queues = worldOf(L).queues();
    const auto current = queues.currentBattle();
    const auto* event = current ? queues.event(*current) : nullptr;
    using enum LuaInputScope::Activity;
    return LuaInputScope::allowsSpell(L, event != nullptr && !event->pve ? PvP : Ordinary);
}

// RunTargetSpell has its own contract. Only the two documented entry points
// below share PrepareSpell's mouse-input requirement.
enum class SpellAim : std::uint8_t { Default, Target, Point };

template <SpellAim Aim>
int avatarRunSpell(lua_State* L) {
    if constexpr (Aim != SpellAim::Target)
        if (!spellInputAllowed(L))
            return 0;
    const auto spellIndex = spellIndexAt(L, 1);
    if (!spellIndex)
        return 0;
    if constexpr (Aim == SpellAim::Target)
        if (!objectIdUnitAt(L, 2).has_value())
            return 0;
    if constexpr (Aim == SpellAim::Point) {
        if (lua_istable(L, 2) == 0)
            return 0;
        for (const char* axis : {"posX", "posY", "posZ"}) {
            lua_getfield(L, 2, axis);
            const bool valid = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
            lua_pop(L, 1);
            if (!valid)
                return 0;
        }
    }
    // The Lua entry point returns no values, including when a timer blocks the cast.
    static_cast<void>(worldOf(L).startCasting(*spellIndex));
    return 0;
}

enum class Preparation : std::uint8_t { Ready, Cancelled };

void reportPrepared(WorldHost& world, const FixtureSpell& spell, Preparation state) {
    world.refreshContextActions();
    const auto id = ResourceRef{.kind = ResourceKind::Spell, .info = &world.spellResourceId(spell)};
    world.fireEvent("EVENT_SPELLBOOK_ELEMENT_CHANGED", EventPayload{}.set("id", id));
    world.fireEvent(
        "EVENT_SPELLBOOK_ELEMENT_EFFECT",
        EventPayload{}
            .set("id", id)
            .set("effect", ConstantRef{.name = QStringLiteral("EFFECT_TYPE_SPELL_PREPARED")})
            .set("prepared", state == Preparation::Ready));
}

int avatarPrepareSpell(lua_State* L) {
    if (!spellInputAllowed(L))
        return 0;
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr || !spell->enabled || spell->launchWhenReady ||
        !worldOf(L).prepareSpell(spell->sysName))
        return 0;
    reportPrepared(worldOf(L), *spell, Preparation::Ready);
    return 0;
}

// "Сбрасывает подготовленное заклинание" -- one spell -- and StopCasting,
// which stops whatever is happening. One body, because the difference is only
// which name it is told to clear.
enum class StopScope : std::uint8_t { OneSpell, Everything };

template <StopScope Scope>
int avatarStopCasting(lua_State* L) {
    // One named spell, or the empty name that stops whatever is being cast;
    // the everything form never looks at argument 1.
    const FixtureSpell* const spell = Scope == StopScope::OneSpell ? spellAt(L, 1) : nullptr;
    if (Scope == StopScope::OneSpell && spell == nullptr)
        return 0;
    const QString which = spell != nullptr ? spell->sysName : QString();
    auto& world = worldOf(L);
    const auto before = world.casting();
    if (Scope == StopScope::OneSpell && before.prepared != which)
        return 0;
    if (!world.stopCasting(which))
        return 0;
    const auto& book = world.settings().spells;
    const auto found = std::ranges::find(book, before.prepared, &FixtureSpell::sysName);
    if (found != book.end())
        reportPrepared(world, *found, Preparation::Cancelled);
    return 0;
}

// "duration ... если нет текущего - прогнозируемая следующего" -- the duration
// is always there, and only the remainder says whether one is running.
int avatarGetGlobalCooldown(lua_State* L) {
    const auto& world = worldOf(L);
    lua_newtable(L);
    for (const auto& [key, value] :
         std::initializer_list<std::pair<const char*, std::int64_t>>{
             {"duration", world.settings().globalCooldownMs},
             {"remaining", world.globalCooldownRemaining()}}) {
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_setfield(L, -2, key);
    }
    return 1;
}

// The two spells the avatar's own machinery reports for its own acts. Absent
// when the fixture named none, which is the documented nil.
template <QString WorldFixture::* Field>
int avatarNamedSpell(lua_State* L) {
    const QString& sysName = worldOf(L).settings().*Field;
    if (sysName.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Spell,
                   worldOf(L).resources().intern(
                       ResourceKind::Spell, sysName,
                       ResourceInfo{.name = sysName, .sysName = sysName}));
    return 1;
}

// ---- the passive abilities --------------------------------------------------

void pushAbilityId(lua_State* L, const FixtureAbility& ability) {
    pushResourceId(L, ResourceKind::Ability,
                   worldOf(L).resources().intern(
                       ResourceKind::Ability, ability.sysName,
                       ResourceInfo{.name = ability.name, .sysName = ability.sysName}));
}

[[nodiscard]] const FixtureAbility* abilityAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::Ability);
    if (info == nullptr)
        return nullptr;
    for (const FixtureAbility& ability : worldOf(L).settings().abilities)
        if (ability.sysName == info->sysName)
            return &ability;
    return nullptr;
}

int avatarGetAbilities(lua_State* L) {
    const std::vector<FixtureAbility>& abilities = worldOf(L).settings().abilities;
    lua_newtable(L);
    for (const auto& [at, ability] : std::views::enumerate(abilities)) {
        pushAbilityId(L, ability);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int avatarGetLinkedTalents(lua_State* L) {
    const auto* spell = spellAt(L, 1);
    const auto* ability = abilityAt(L, 1);
    lua_newtable(L);
    if (spell == nullptr && ability == nullptr)
        return 1;
    const auto& fixture = worldOf(L).settings();
    int count = 0;
    for (const auto& name : spell != nullptr ? spell->linkedTalents : ability->linkedTalents) {
        if (const auto it = std::ranges::find(fixture.spells, name, &FixtureSpell::sysName);
            it != fixture.spells.end())
            pushSpellId(L, *it);
        else if (const auto found =
                     std::ranges::find(fixture.abilities, name, &FixtureAbility::sysName);
                 found != fixture.abilities.end())
            pushAbilityId(L, *found);
        else
            continue;
        lua_rawseti(L, -2, ++count);
    }
    return 1;
}

int avatarGetAbilityInfo(lua_State* L) {
    const FixtureAbility* const ability = abilityAt(L, 1);
    if (ability == nullptr)
        return 0;
    lua_newtable(L);
    pushAbilityId(L, *ability);
    lua_setfield(L, -2, "id");
    pushWString(L, ability->name);
    lua_setfield(L, -2, "name");
    if (!ability->description.isEmpty()) {
        pushPlainValuedText(L, ability->description);
        lua_setfield(L, -2, "description");
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"level", ability->level}, {"rank", ability->rank}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    pushLuaText(L, ability->sysInfo);
    lua_setfield(L, -2, "sysInfo");
    // Derived, never written: a flag that disagreed with the list beside it
    // would be a record the client cannot send.
    lua_pushboolean(L, ability->replacementSpells.isEmpty() ? 0 : 1);
    lua_setfield(L, -2, "hasReplacementSpell");
    if (!ability->imageSysName.isEmpty()) {
        pushGameTextureId(L, ability->imageSysName.toStdString(), ability->imageRef.toStdString());
        lua_setfield(L, -2, "texture");
    }
    return 1;
}

// "Возвращает НОВЫЙ экземпляр ValuedObject" -- a fresh wrapper each call, which
// is what "новый" says and why these are not interned like an id.
int avatarGetAbilityValuedObject(lua_State* L) {
    const FixtureAbility* const ability = abilityAt(L, 1);
    if (ability == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectType::Ability, ResourceKind::Ability,
                     worldOf(L).resources().intern(
                         ResourceKind::Ability, ability->sysName,
                         ResourceInfo{.name = ability->name, .sysName = ability->sysName}));
    return 1;
}

// A BuffId is a resource and not the buff sitting on a creature, so this wraps
// whatever resource the id names -- learned or not.
int avatarGetBuffValuedObject(lua_State* L) {
    const ResourceInfo* const buff = resourceIdAt(L, 1, ResourceKind::Buff);
    if (buff == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectType::Buff, ResourceKind::Buff, *buff);
    return 1;
}

int avatarGetAbilityReplacementSpells(lua_State* L) {
    const FixtureAbility* const ability = abilityAt(L, 1);
    if (ability == nullptr || ability->replacementSpells.isEmpty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, replacement] : std::views::enumerate(ability->replacementSpells)) {
        pushResourceId(L, ResourceKind::Spell,
                       worldOf(L).resources().intern(
                           ResourceKind::Spell, replacement,
                           ResourceInfo{.name = replacement, .sysName = replacement}));
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексация с 1"
    }
    return 1;
}


// ---- the context actions ----------------------------------------------------
//
// What the client offers to do with whatever is under the cursor right now. An
// action can BE in the list and still be unavailable -- "может находиться в
// списке контекстных действий аватара, но в то же время быть недоступным" --
// which is why `enabled` is a field rather than a filter.

[[nodiscard]] std::optional<WorldHost::ContextAction> contextActionAt(lua_State* L, int at) {
    const auto which = objectIdSheetAt(L, at, SheetList::ContextAction);
    const auto& world = worldOf(L);
    const auto* entry = which ? world.contextAction(*which) : nullptr;
    if (!entry)
        return std::nullopt;
    auto action = *entry;
    if (action.spell)
        action.info = spellContextInfo(world, world.settings().spells.at(*action.spell),
                                       world.settings().contextActions.at(action.index));
    return action;
}

// "withMount: boolean or nil - true добавлять контекстные действия маунта; по
// умолчанию true" -- so an omitted argument INCLUDES them.
int avatarGetContextActions(lua_State* L) {
    const bool withMount = lua_isnoneornil(L, 1) != 0 || lua_toboolean(L, 1) != 0;
    lua_newtable(L);
    int at = 1; // "список[1, n]"
    for (const auto& action : worldOf(L).contextActions()) {
        if (action.info.fromMount && !withMount)
            continue;
        pushSheetId(L, SheetList::ContextAction, action.index);
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// The cooldown record, written by both the reader that answers only it and the
// short info that carries it inside.
void pushContextCooldown(lua_State* L, const FixtureContextAction& action) {
    lua_newtable(L);
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
             {"durationMs", action.cooldownMs}, {"remainingMs", action.cooldownRemainingMs}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
}

int avatarGetContextActionCooldown(lua_State* L) {
    const auto action = contextActionAt(L, 1);
    if (!action)
        return 0;
    pushContextCooldown(L, action->info);
    return 1;
}

// Both records share the optional cooldown and availability.
enum class ContextShape : std::uint8_t { Full, Short };

template <ContextShape Shape>
int avatarGetContextActionInfo(lua_State* L) {
    const auto entry = contextActionAt(L, 1);
    if (!entry)
        return 0;
    const auto* action = &entry->info;
    lua_newtable(L);
    lua_pushboolean(L, action->enabled ? 1 : 0);
    lua_setfield(L, -2, "enabled");
    pushLuaText(L, action->sysType);
    lua_setfield(L, -2, "sysType");
    if (!action->imageSysName.isEmpty()) {
        pushGameTextureId(L, action->imageSysName.toStdString(), action->imageRef.toStdString());
        lua_setfield(L, -2, "image");
    }
    const auto& world = worldOf(L);
    const auto subject = world.death().inRealm() ? world.soulMaster()
                                                 : world.roster().uniqueUnitNamed(action->subject);
    if (subject) {
        pushObjectId(L, *subject);
        lua_setfield(L, -2, "objectId");
    }
    if (action->cooldownMs > 0) {
        pushContextCooldown(L, *action);
        lua_setfield(L, -2, "cooldown");
    }
    if constexpr (Shape == ContextShape::Short)
        return 1;
    pushSheetId(L, SheetList::ContextAction, entry->index);
    lua_setfield(L, -2, "id");
    lua_pushinteger(L, action->priority);
    lua_setfield(L, -2, "priority");
    pushWString(L, action->name);
    lua_setfield(L, -2, "name");
    if (!action->description.isEmpty()) {
        pushPlainValuedText(L, action->description);
        lua_setfield(L, -2, "description");
    }
    if (!action->spell.isEmpty()) {
        pushResourceId(L, ResourceKind::Spell,
                       worldOf(L).resources().intern(
                           ResourceKind::Spell, action->spell,
                           ResourceInfo{.name = action->spell, .sysName = action->spell}));
        lua_setfield(L, -2, "spellId");
    }
    if (entry->item) {
        pushObjectId(L, ObjectSubject{ItemRef{.item = *entry->item}});
        lua_setfield(L, -2, "itemId");
    }
    return 1;
}

// ---- the zone's channels ----------------------------------------------------

// "currentChannel: number(int) ... key: number (int) [0..] - индекс канала" --
// ONE table that is both a list and a record: the channels sit under their
// numbers and the current one sits under a name. Odd, and the card's own
// example indexes it exactly that way.
int avatarGetChannelsInfo(lua_State* L) {
    const WorldFixture& settings = worldOf(L).settings();
    if (settings.channels.empty())
        return 0;
    lua_newtable(L);
    lua_pushinteger(L, settings.currentChannel);
    lua_setfield(L, -2, "currentChannel");
    for (const auto& [at, channel] : std::views::enumerate(settings.channels)) {
        lua_newtable(L);
        lua_pushnumber(L, channel.busyness);
        lua_setfield(L, -2, "busyness");
        // "groupMembers ... отсутствует если группа входит в отряд" -- so the
        // two lists are alternatives and never both.
        for (const auto& [key, names] :
             std::initializer_list<std::pair<const char*, const QStringList*>>{
                 {"raidMembers", &channel.raidMembers},
                 {"groupMembers", &channel.groupMembers}}) {
            if (names->isEmpty())
                continue;
            lua_newtable(L);
            int index = 1;
            for (const QString& name : *names)
                if (const WorldRoster::UnitSlot* const slot = unitNamed(L, name)) {
                    pushUniqueId(L, slot->id);
                    lua_rawseti(L, -2, index++);
                }
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    return 1;
}

int avatarSwitchToChannel(lua_State* L) {
    const int channel = indexArgument(L, 1);
    const WorldFixture& settings = worldOf(L).settings();
    if (channel < 0 || std::cmp_greater_equal(channel, settings.channels.size()) ||
        channel == settings.currentChannel)
        return 0;
    worldOf(L).switchChannel(channel);
    return 0;
}

// ---- the mystic's own machinery ---------------------------------------------

// "Table of pairs: ключ - number (enum PSIONIC_CONTACT_XXX)" -- keyed by the
// contact's KIND, because "каждый псионический контакт определенного типа
// может быть установлен с одной целью".
int avatarGetPsionicContacts(lua_State* L) {
    lua_newtable(L);
    for (const FixturePsionicContact& contact : worldOf(L).settings().psionicContacts) {
        const WorldRoster::UnitSlot* const subject = unitNamed(L, contact.subject);
        if (subject == nullptr)
            continue;
        lua_getglobal(L, contact.type.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_newtable(L);
        pushObjectId(L, subject->id);
        lua_setfield(L, -2, "unitId");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"durationMs", contact.durationMs}, {"remainingMs", contact.remainingMs}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawset(L, -3);
    }
    return 1;
}

int avatarGetPsionicOrders(lua_State* L) {
    const QStringList& orders = worldOf(L).settings().psionicOrders;
    lua_newtable(L);
    for (const auto& [at, order] : std::views::enumerate(orders)) {
        pushResourceId(L, ResourceKind::Spell,
                       worldOf(L).resources().intern(
                           ResourceKind::Spell, order,
                           ResourceInfo{.name = order, .sysName = order}));
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный с 1"
    }
    return 1;
}

int avatarHasPsionicChannel(lua_State* L) {
    lua_pushboolean(L, worldOf(L).settings().hasPsionicChannel ? 1 : 0);
    return 1;
}

// ---- the spell groups -------------------------------------------------------

[[nodiscard]] const FixtureActionGroup* actionGroupAt(lua_State* L, int at) {
    const ResourceInfo* const info = resourceIdAt(L, at, ResourceKind::ActionGroup);
    if (info == nullptr)
        return nullptr;
    for (const FixtureActionGroup& group : worldOf(L).settings().actionGroups)
        if (group.sysName == info->sysName)
            return &group;
    return nullptr;
}

// "заклинания из указанной группы, ПРИНАДЛЕЖАЩИЕ УКАЗАННОМУ КЛАССУ" -- both
// arguments matter, and a group belonging to another class answers an empty
// list rather than its own spells.
int avatarGetActionGroupSpells(lua_State* L) {
    const FixtureActionGroup* const group = actionGroupAt(L, 1);
    const ResourceInfo* const characterClass = resourceIdAt(L, 2, ResourceKind::CharacterClass);
    lua_newtable(L);
    if (group == nullptr || characterClass == nullptr ||
        (!group->characterClass.isEmpty() && group->characterClass != characterClass->sysName))
        return 1;
    for (const auto& [at, spell] : std::views::enumerate(group->spells)) {
        pushResourceId(L, ResourceKind::Spell,
                       worldOf(L).resources().intern(
                           ResourceKind::Spell, spell,
                           ResourceInfo{.name = spell, .sysName = spell}));
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированный с 0"
    }
    return 1;
}

// "ключ: number (ENUM_InnateStats) - системный номер стата" -- keyed by the
// stat's own number, so the pair travels rather than a list of records.
int avatarGetActionGroupStatBonus(lua_State* L) {
    const FixtureActionGroup* const group = actionGroupAt(L, 1);
    if (group == nullptr)
        return 0;
    lua_newtable(L);
    for (const auto& [stat, bonus] : group->statBonus) {
        lua_getglobal(L, stat.toUtf8().constData());
        if (lua_isnumber(L, -1) == 0) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushnumber(L, bonus);
        lua_rawset(L, -3);
    }
    return 1;
}

// ---- the action panel -------------------------------------------------------

// "string в случае наличия данных, класс не WARLOCK; table в случае наличия
// данных, класс WARLOCK" -- and nil when the (class, build) pair has none.
// The example passes avatar.GetClass() (a system name); the parameter section
// also spells the class as a SpellId. Both denote the same fixture class.
[[nodiscard]] bool currentPanelClass(lua_State* L) {
    const auto& name = worldOf(L).avatar().className;
    if (const auto text = asText(L, 1))
        return *text == name;
    const auto* resource = resourceIdAt(L, 1, ResourceKind::Spell);
    return resource != nullptr && resource->sysName == name;
}

int avatarSaveActionPanel(lua_State* L) {
    const int build = indexArgument(L, 2);
    auto& world = worldOf(L);
    if (!currentPanelClass(L))
        return 0;
    const auto data = world.services().savePanel(build, world.items());
    if (data.isEmpty())
        return 0;
    const bool warlock = world.avatar().className == QStringLiteral("WARLOCK");
    if (warlock)
        lua_createtable(L, 1, 0);
    lua_pushlstring(L, data.constData(), static_cast<std::size_t>(data.size()));
    if (warlock)
        lua_rawseti(L, -2, 1);
    return 1;
}

// A WARLOCK table is an envelope with exactly one raw field. Neither a cycle nor
// a metatable supplied by an addon can turn loading it into a traversal or a call.
[[nodiscard]] bool unpackWarlockPanel(lua_State* L) {
    if (!lua_istable(L, 3) || lua_getmetatable(L, 3) != 0)
        return false;
    lua_pushnil(L);
    if (lua_next(L, 3) == 0 || lua_type(L, -2) != LUA_TNUMBER || lua_tonumber(L, -2) != 1)
        return false;
    lua_pop(L, 1);
    if (lua_next(L, 3) != 0)
        return false;
    lua_rawgeti(L, 3, 1);
    return true;
}

int avatarLoadActionPanel(lua_State* L) {
    if (!mayReplaceActionPanel(L))
        return 0;
    const int build = indexArgument(L, 2);
    if (build < 0 || build >= ServiceWorld::kStoredBuilds || !currentPanelClass(L))
        return 0;
    auto& world = worldOf(L);
    const bool warlock = world.avatar().className == QStringLiteral("WARLOCK");
    if (warlock && !unpackWarlockPanel(L))
        return 0;
    const int at = warlock ? -1 : 3;
    if (lua_type(L, at) != LUA_TSTRING)
        return 0;
    std::size_t size{};
    const char* data = lua_tolstring(L, at, &size);
    if (size <= ServiceWorld::kMaxPanelBytes &&
        world.services().loadPanel(build, QByteArrayView(data, static_cast<qsizetype>(size)),
                                   world.items()) &&
        build == world.activeBuildIndex())
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

// The three ways a mount lands on the action bar. Each takes a different id --
// a mount, one of its skins, or nothing at all for the metamorph -- and all
// three end in the same place: a slot of the panel.
template <ActionType What>
int avatarBindMountToActionPanel(lua_State* L) {
    // The metamorph takes only the slot; the other two name what goes in it
    // first, which is why the slot's place differs.
    constexpr int kSlotAt = What == ActionType::Metamorph ? 1 : 2;
    const int slot = indexArgument(L, kSlotAt);
    auto& world = worldOf(L);
    const auto& stable = world.mounts();
    PanelAction action{.type = What};
    if constexpr (What == ActionType::Mount) {
        const auto ref = objectIdMountAt(L, 1);
        if (!ref || !stable.at(ref->mount))
            return 0;
        action.index = ref->mount;
    } else if constexpr (What == ActionType::MountSkin) {
        const auto ref = objectIdMountSkinAt(L, 1);
        const auto* mount = ref ? stable.at(ref->mount) : nullptr;
        if (!mount || !atOrNull(mount->skins, ref->skin))
            return 0;
        action.index = ref->mount;
        action.skin = ref->skin;
    } else {
        const auto ref = stable.stable().metamorph;
        if (!ref || !stable.at(*ref))
            return 0;
        action.index = *ref;
    }
    if (world.activePanel().bindAction(slot, action))
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
    return 0;
}

// ---- the pet, and the machinery one class each runs on -----------------------
//
// Every reader here is "nil unless the avatar is that class", and the fixture
// is what decides: a Druid has command points, a Necromancer a blood pool, a
// Stalker a quiver. A world that answered all of them at once would be
// describing a character the game cannot make.

// "PET_AGGRO_XXX" and "PET_MOVE_XXX" -- how a pet behaves and where it stands.
// Two NUMERIC families, declared by this file because it reports one of each.
constexpr std::array<const char*, 3> kPetAggroNames{"PET_AGGRO_AGGRESIVE",
                                                    "PET_AGGRO_DEFENSIVE",
                                                    "PET_AGGRO_PASSIVE"};
constexpr std::array<const char*, 2> kPetMoveNames{"PET_MOVE_FOLLOW", "PET_MOVE_STAY"};

// The pet the avatar has out, if any. A follower of the avatar's that is marked
// a pet -- the roster already knows both facts, so nothing here is a second
// list that could disagree with it.
[[nodiscard]] const WorldRoster::UnitSlot* activePet(lua_State* L) {
    const WorldRoster& roster = worldOf(L).roster();
    return roster.activePetOf(roster.avatarId());
}

int avatarGetPetSpells(lua_State* L) {
    const QStringList& spells = worldOf(L).settings().petSpells;
    lua_newtable(L);
    for (const auto& [at, spell] : std::views::enumerate(spells)) {
        pushNamedSpell(L, spell);
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексированная с 0"
    }
    return 1;
}

// "-1 в случае ошибки" -- and having no pet at all is one.
int avatarGetPetActiveSpell(lua_State* L) {
    const WorldHost& world = worldOf(L);
    const int chosen = world.petSpell().value_or(world.settings().petActiveSpell);
    lua_pushinteger(L, activePet(L) == nullptr ? -1 : chosen);
    return 1;
}

int avatarSetPetActiveSpell(lua_State* L) {
    const int index = indexArgument(L, 1);
    const QStringList& spells = worldOf(L).settings().petSpells;
    if (activePet(L) == nullptr || index < 0 || std::cmp_greater_equal(index, spells.size()))
        return 0;
    if (worldOf(L).petSpell().value_or(worldOf(L).settings().petActiveSpell) == index)
        return 0;
    worldOf(L).setPetSpell(index);
    worldOf(L).announceSpell("EVENT_ACTIVE_PET_SPELLS_CHANGED");
    return 0;
}

constexpr std::array kPetTypes{"PET_TYPE_UNKNOWN", "PET_TYPE_NECROMANCER", "PET_TYPE_DRUID",
                               "PET_TYPE_PSIONIC"};
constexpr std::array kContactTypes{"PSIONIC_CONTACT_NORMAL", "PSIONIC_CONTACT_CRUDE"};

[[nodiscard]] int namedMode(const QString& mode, std::span<const char* const> names) {
    for (const auto& [at, name] : std::views::enumerate(names))
        if (mode == QLatin1StringView(name))
            return static_cast<int>(at);
    return 0;
}

// Class actions are zero-based here. The last row of the detailed panel
// lists the three stances in reverse order of the PET_AGGRO constants.
constexpr int kAttack = 0;
constexpr int kFollow = 1;
constexpr int kStay = 2;
constexpr int kAggressive = 5;

} // namespace

int WorldHost::currentPetAggro() const {
    return petAggro_.value_or(namedMode(settings().petAggroMode, kPetAggroNames));
}

int WorldHost::currentPetMove() const {
    return petMove_.value_or(namedMode(settings().petMoveMode, kPetMoveNames));
}

bool WorldHost::canPetCommand(int slot) const {
    const auto* pet = roster_.activePetOf(roster_.avatarId());
    if (!pet || pet->unit.dead || avatar().dead || slot < kAttack || slot > kAggressive)
        return false;
    if (slot != kAttack)
        return true;
    const auto* victim = target_ ? roster_.find(*target_) : nullptr;
    if (!victim || victim->unit.dead)
        return false;
    if (victim->role == Role::Mob || victim->role == Role::Target)
        return true;
    const auto* owner = victim->owner ? roster_.find(*victim->owner) : nullptr;
    return owner != nullptr && owner->role == Role::Mob;
}

bool WorldHost::petCommand(int slot) {
    if (!canPetCommand(slot))
        return false;
    const auto* pet = roster_.activePetOf(roster_.avatarId());
    const auto id = pet->id;
    // setCombatOf announces a combat transition itself. Only announce here
    // when the command changes the mode or victim without such a transition.
    bool changed = false;
    if (slot == kAttack) {
        changed = pet->unit.inCombat && pet->primaryTarget != target_;
        setPrimaryTargetSlot(id, target_);
        setCombatOf(id, CombatState::Fighting);
    } else if (slot <= kStay) {
        changed = currentPetMove() != slot - kFollow;
        petMove_ = slot - kFollow;
        // A recall also calls off an attack. Stay only fixes the pet's position.
        if (slot == kFollow) {
            changed = !pet->unit.inCombat && (changed || pet->primaryTarget.has_value());
            setPrimaryTargetSlot(id, std::nullopt);
            setCombatOf(id, CombatState::Idle);
        }
    } else {
        changed = currentPetAggro() != kAggressive - slot;
        petAggro_ = kAggressive - slot;
    }
    if (changed && roster_.exists(id))
        fireEvent("EVENT_ACTIVE_PET_STATE_CHANGED");
    return true;
}

bool WorldHost::changePetPoints(int delta) {
    const int maximum = settings().druidCommandPointsMax;
    if (maximum <= 0 || !roster_.activePetOf(roster_.avatarId()))
        return false;
    const auto value = std::clamp<std::int64_t>(std::int64_t{petPoints()} + delta, 0, maximum);
    if (value == petPoints())
        return false;
    petPoints_ = static_cast<int>(value);
    fireEvent("EVENT_DRUID_PET_COMMAND_POINTS_CHANGED");
    return true;
}

namespace {
enum class PetMode : std::uint8_t { Aggro, Move };

template <PetMode Which>
int avatarGetPetMode(lua_State* L) {
    const WorldHost& world = worldOf(L);
    lua_pushinteger(L, Which == PetMode::Aggro ? world.currentPetAggro() : world.currentPetMove());
    return 1;
}

template <PetMode Which>
int avatarSetPetMode(lua_State* L) {
    const int mode = indexArgument(L, 1);
    const auto count = Which == PetMode::Aggro ? kPetAggroNames.size() : kPetMoveNames.size();
    if (mode >= 0 && std::cmp_less(mode, count))
        worldOf(L).petCommand(Which == PetMode::Aggro ? kAggressive - mode : kFollow + mode);
    return 0;
}

int avatarIsPetInCombat(lua_State* L) {
    const WorldRoster::UnitSlot* const pet = activePet(L);
    // The pet's OWN combat flag, not a field beside it: the roster already
    // knows whether the creature is fighting.
    lua_pushboolean(L, pet != nullptr && pet->unit.inCombat ? 1 : 0);
    return 1;
}

int avatarPetAttack(lua_State* L) {
    worldOf(L).petCommand(kAttack);
    return 0;
}

int pushClassPool(lua_State* L, int value, int maximum, int minimum = 0) {
    lua_newtable(L);
    lua_pushinteger(L, value);
    lua_setfield(L, -2, "value");
    lua_pushinteger(L, minimum);
    lua_setfield(L, -2, "minValue");
    lua_pushinteger(L, maximum);
    lua_setfield(L, -2, "maxValue");
    return 1;
}

int avatarDruidCommandPoints(lua_State* L) {
    const auto& world = worldOf(L);
    const int maximum = world.settings().druidCommandPointsMax;
    return maximum > 0 && activePet(L) ? pushClassPool(L, world.petPoints(), maximum) : 0;
}

int avatarBloodPool(lua_State* L) {
    const auto& world = worldOf(L);
    if (const auto* pool = world.sheet().variableNamed(QStringLiteral("BloodPool")))
        return pushClassPool(L, pool->value, pool->maxValue, pool->minValue);
    const auto& settings = world.settings();
    if (settings.necromancerBloodPoolMax <= 0)
        return 0;
    return pushClassPool(L, settings.necromancerBloodPool, settings.necromancerBloodPoolMax);
}

int avatarGetEngineerPetCommands(lua_State* L) {
    const QStringList& spells = worldOf(L).settings().engineerPetCommands;
    lua_newtable(L);
    for (const auto& [at, spell] : std::views::enumerate(spells)) {
        pushNamedSpell(L, spell);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный с 1"
    }
    return 1;
}

// ---- the Stalker's quiver ---------------------------------------------------

int avatarGetStalkerCartridge(lua_State* L) {
    const std::vector<FixtureStalkerArrow>& arrows = worldOf(L).settings().stalkerArrows;
    lua_newtable(L);
    for (const auto& [at, arrow] : std::views::enumerate(arrows)) {
        lua_newtable(L);
        pushNamedSpell(L, arrow.enchantSpell);
        lua_setfield(L, -2, "enchantSpellId");
        pushNamedSpell(L, arrow.shotSpell);
        lua_setfield(L, -2, "shotSpellId");
        for (const auto& [key, value] : std::initializer_list<std::pair<const char*, int>>{
                 {"arrowCount", arrow.count}, {"maxArrowCount", arrow.maxCount}}) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, key);
        }
        lua_rawseti(L, -2, static_cast<int>(at)); // "индексируется с 0"
    }
    return 1;
}

// "список таблиц (индексированный с 1) ИЛИ NIL, если барьеры отсутствуют".
int avatarGetStalkerDamagePoolInfo(lua_State* L) {
    const std::vector<FixtureStalkerBarrier>& barriers = worldOf(L).settings().stalkerBarriers;
    if (barriers.empty())
        return 0;
    lua_newtable(L);
    for (const auto& [at, barrier] : std::views::enumerate(barriers)) {
        lua_newtable(L);
        lua_pushnumber(L, static_cast<lua_Number>(barrier.damage));
        lua_setfield(L, -2, "damage");
        lua_pushnumber(L, static_cast<lua_Number>(barrier.resolveTimeMs));
        lua_setfield(L, -2, "resolveTime");
        lua_pushinteger(L, barrier.internalId);
        lua_setfield(L, -2, "internalId");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    return 1;
}

int avatarGetStalkerDamagePoolSize(lua_State* L) {
    lua_pushinteger(L, worldOf(L).settings().stalkerDamagePoolMs);
    return 1;
}

// ---- the spark and the patron -----------------------------------------------

template <int WorldFixture::* Field>
int avatarSparkNumber(lua_State* L) {
    const auto& world = worldOf(L);
    if (!world.death().waiting())
        return 0;
    lua_pushinteger(L, world.settings().*Field);
    return 1;
}

int avatarCallSpark(lua_State* L) {
    worldOf(L).callSpark();
    return 0;
}

// "Привязывает бонус от покровителя к заданной характеристике (ДОЛЖНА
// ПРИСУТСТВОВАТЬ в списке ... fairyBonus.allowedStats)".
int avatarChangeFairyBonus(lua_State* L) {
    const int stat = indexArgument(L, 1);
    const FixtureSheet& sheet = worldOf(L).sheet().sheet();
    if (!sheet.hasFairyBonus || stat < 1 ||
        std::cmp_greater(stat, sheet.fairyAllowedStats.size()))
        return 0;
    worldOf(L).roster().settings().sheet.fairyCurrentStat = stat;
    worldOf(L).announceSpell("EVENT_FAIRY_BONUS_CHANGED");
    return 0;
}

int avatarGetFairyMechanicsInfo(lua_State* L) {
    const WorldFixture& settings = worldOf(L).settings();
    if (settings.fairyGroups.empty())
        return 0;
    lua_newtable(L);
    // "description: WString - ... МОЖЕТ БЫТЬ ПУСТЫМ", so it is always written.
    pushWString(L, settings.fairyDescription);
    lua_setfield(L, -2, "description");
    lua_newtable(L);
    for (const auto& [at, group] : std::views::enumerate(settings.fairyGroups)) {
        lua_newtable(L);
        lua_newtable(L);
        for (const auto& [spell, named] : std::views::enumerate(group.spells)) {
            pushNamedSpell(L, named);
            lua_rawseti(L, -2, static_cast<int>(spell)); // "индексированный с 0"
        }
        lua_setfield(L, -2, "spells");
        lua_newtable(L);
        for (const auto& [entry, rank] : std::views::enumerate(group.entries)) {
            lua_newtable(L);
            for (const auto& [key, value] :
                 std::initializer_list<std::pair<const char*, int>>{
                     {"fairyRank", rank.rank}, {"immunityTimeMs", rank.immunityTimeMs}}) {
                lua_pushinteger(L, value);
                lua_setfield(L, -2, key);
            }
            lua_pushnumber(L, rank.durationMod);
            lua_setfield(L, -2, "durationMod");
            lua_rawseti(L, -2, static_cast<int>(entry));
        }
        lua_setfield(L, -2, "entries");
        lua_rawseti(L, -2, static_cast<int>(at));
    }
    lua_setfield(L, -2, "groups");
    return 1;
}


// ---- what the client knows about the spell RESOURCE --------------------------
//
// Everything here describes the spell in the game's database rather than this
// character's copy of it: two characters who know the same spell see all of it
// identically, which is what makes SpellId a resource in the first place.

int spellGetIcon(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (!spell || (spell->imageSysName.isEmpty() && spell->imageRef.isEmpty()))
        return 0;
    const auto& key = spell->imageSysName.isEmpty() ? spell->sysName : spell->imageSysName;
    pushGameTextureId(L, key.toStdString(), spell->imageRef.toStdString());
    return 1;
}

int spellGetProperties(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0; // "nil, если такого умения нет"
    lua_newtable(L);
    lua_pushboolean(L, spell->launchWhenReady ? 1 : 0);
    lua_setfield(L, -2, "launchWhenReady");
    lua_pushboolean(L, spell->helpful ? 1 : 0);
    lua_setfield(L, -2, "isHelpful");
    const auto page = spell->spellbookPage.value_or(spell->familyProgress ? SpellbookPage::Family
                                                                          : SpellbookPage::Normal);
    static constexpr std::array pages{"SPELLBOOK_PAGE_NORMAL", "SPELLBOOK_PAGE_HALO",
                                      "SPELLBOOK_PAGE_SPOUSE", "SPELLBOOK_PAGE_OTHER"};
    lua_getglobal(L, pages.at(std::to_underlying(page)));
    lua_setfield(L, -2, "uiSpellBookPageType");
    lua_pushboolean(L, page == SpellbookPage::Halo ? 1 : 0);
    lua_setfield(L, -2, "isFairySpell");
    lua_pushboolean(L, !spell->helpful && spell->targetType != u"SPELL_TYPE_SELF" ? 1 : 0);
    lua_setfield(L, -2, "isHarmful");
    lua_pushboolean(L, 0); // WorldHost::beginCast models non-channelled spells.
    lua_setfield(L, -2, "isChanneled");
    constexpr int sector = 2;
    lua_pushinteger(L, spell->sectorAngle > 0 ? sector : 0);
    lua_setfield(L, -2, "typeAEMark");
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, lua_Integer>>{
             {"prepareDuration", spell->prepareDurationMs},
             {"level", spell->level},
             {"rank", spell->rank}}) {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, double>>{
             {"baseManaCostPercentage", spell->manaCostPercent},
             {"range", spell->range},
             {"minRange", spell->minRange},
             // "если спелл не AE-шный, то возвращается 0.0" -- a number always.
             {"radius", spell->radius}}) {
        lua_pushnumber(L, value);
        lua_setfield(L, -2, key);
    }
    // "targetType: number (enum)" -- the constant, so a script can compare it.
    lua_getglobal(L, spell->targetType.toUtf8().constData());
    lua_setfield(L, -2, "targetType");
    // ...and sysSubElement is the STRING half of its family, the cut
    // unit.GetInfo already makes for creature races.
    // Use the same fallback as the combat event for an unspecified school.
    pushLuaText(L, spell->subElement.isEmpty() ? QStringLiteral("ENUM_SubElement_PHYSICAL")
                                               : spell->subElement);
    lua_setfield(L, -2, "sysSubElement");
    return 1;
}

// "индексированный с 1 список ActionGroupId" and, beside it, the extra line
// each of those groups adds to the spell's description.
//
// One template over two lists, because they are the SAME list read twice: entry
// i of one belongs to entry i of the other, and a caller draws them together.
enum class SpellGroups : std::uint8_t { Ids, Descriptions };

template <SpellGroups Which>
int spellGetActionGroups(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    const QStringList& list =
        Which == SpellGroups::Ids ? spell->actionGroups : spell->actionGroupDescriptions;
    lua_newtable(L);
    for (const auto& [at, group] : std::views::enumerate(list)) {
        if constexpr (Which == SpellGroups::Ids)
            pushResourceId(L, ResourceKind::ActionGroup,
                           worldOf(L).resources().intern(
                               ResourceKind::ActionGroup, group,
                               ResourceInfo{.name = group, .sysName = group}));
        else
            pushWString(L, group);
        lua_rawseti(L, -2, static_cast<int>(at) + 1); // "индексированный с 1"
    }
    return 1;
}

// "таблица подстановочных значений для описания умения" -- pairs of a tag name
// and what goes in its place, indexed from 1.
int spellGetDescriptionParams(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    lua_newtable(L);
    int at = 1;
    for (const auto& [key, value] : spell->descriptionParams) {
        lua_newtable(L);
        pushWString(L, key);
        lua_setfield(L, -2, "key");
        // "value: ValuedText OR FLOAT" -- a number when the substitution is
        // one, and a piece of text otherwise. A caller draws both, and telling
        // them apart is what the two types are for.
        bool numeric = false;
        const double number = value.toDouble(&numeric);
        if (numeric)
            lua_pushnumber(L, number);
        else
            pushPlainValuedText(L, value);
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

int spellGetDurationBuffId(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr || spell->durationBuff.isEmpty())
        return 0;
    pushResourceId(L, ResourceKind::Buff,
                   worldOf(L).resources().intern(
                       ResourceKind::Buff, spell->durationBuff,
                       ResourceInfo{.name = spell->durationBuff, .sysName = spell->durationBuff}));
    return 1;
}

// What a spell needs before it can be cast.
int spellGetRequiredBuffs(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    lua_newtable(L);
    int at = 1; // "table[1] of tables"
    for (const auto& [buff, stacks] : spell->requiredBuffs) {
        lua_newtable(L);
        pushResourceId(L, ResourceKind::Buff,
                       worldOf(L).resources().intern(
                           ResourceKind::Buff, buff,
                           ResourceInfo{.name = buff, .sysName = buff}));
        lua_setfield(L, -2, "buffId");
        lua_pushinteger(L, stacks);
        lua_setfield(L, -2, "stackCount");
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "список ПРЕДМЕТОВ, требующихся для применения" -- ObjectIds, so only the ones
// the bag actually holds can be named. The card's own example feeds one
// straight to itemLib.GetOverallStackCount.
[[nodiscard]] std::optional<ItemId> bagItem(const WorldHost& world, const QString& name) {
    for (const auto& [slot, id] : world.items().contentsOf(ItemContainer::Inventory)) {
        const auto* item = world.items().find(id);
        if (item && item->sysName == name && item->count > 0)
            return id;
    }
    return std::nullopt;
}

int spellGetRequiredResources(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr)
        return 0;
    lua_newtable(L);
    int at = 1;
    for (const QString& sysName : spell->requiredItems) {
        const std::optional<ItemId> item = bagItem(worldOf(L), sysName);
        if (!item.has_value())
            continue;
        pushObjectId(L, ObjectSubject{ItemRef{.item = *item}});
        lua_rawseti(L, -2, at++);
    }
    return 1;
}

// "casterConditions / casterResources / targetConditions" -- three lists, and
// the client shows them in three places, which is why they are three fields
// rather than one bag of requirements.
struct SpellCondition {
    int cause = 0;
    const char* sysCause = "ENUM_ActionFailCause_NoFail";
};

void pushSpellConditions(lua_State* L, const QStringList& texts, SpellCondition state) {
    lua_newtable(L);
    for (const auto& [at, text] : std::views::enumerate(texts)) {
        lua_newtable(L);
        lua_pushboolean(L, state.cause == 0 ? 1 : 0);
        lua_setfield(L, -2, "success");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "isInNotPredicate");
        lua_pushinteger(L, state.cause);
        lua_setfield(L, -2, "cause");
        lua_pushstring(L, state.sysCause);
        lua_setfield(L, -2, "sysCause");
        pushWString(L, text);
        lua_setfield(L, -2, "text");
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
}

int spellGetRequirements(lua_State* L) {
    const auto* spell = spellAt(L, 1);
    if (!spell)
        return 0;
    const auto& world = worldOf(L);
    // Fixture descriptions are grouped by predicate. Evaluate each group
    // from live state so that lost stacks or an empty slot change the result.
    SpellCondition caster;
    const auto* avatar = world.roster().find(world.roster().avatarId());
    for (const auto& [name, stacks] : spell->requiredBuffs) {
        if (!avatar || !std::ranges::any_of(avatar->buffs, [&](const auto& slot) {
                return !slot.removing && slot.buff.sysName == name &&
                       slot.buff.stackCount >= stacks;
            })) {
            caster = {.cause = 1, .sysCause = "ENUM_ActionFailCause_NoBuff"};
            break;
        }
    }
    SpellCondition resources;
    if (world.avatar().mana < spell->manaCost)
        resources = {.cause = 2, .sysCause = "ENUM_ActionFailCause_NotEnoughMana"};
    else if (std::ranges::any_of(spell->requiredItems,
                                 [&](const auto& name) { return !bagItem(world, name); }))
        resources = {.cause = 3, .sysCause = "ENUM_ActionFailCause_NoItem"};
    SpellCondition target;
    const auto selected = world.targetSlot();
    const auto* unit = selected ? world.roster().find(*selected) : nullptr;
    if (!unit)
        target = {.cause = 4, .sysCause = "ENUM_ActionFailCause_NoTarget"};
    else if (unit->unit.dead)
        target = {.cause = 5, .sysCause = "ENUM_ActionFailCause_NotAlive"};
    else if (!spell->helpful && unit->id == world.roster().avatarId())
        target = {.cause = 6, .sysCause = "ENUM_ActionFailCause_NotEnemy"};

    lua_newtable(L);
    pushSpellConditions(L, spell->casterConditions, caster);
    lua_setfield(L, -2, "casterConditions");
    pushSpellConditions(L, spell->casterResources, resources);
    lua_setfield(L, -2, "casterResources");
    pushSpellConditions(L, spell->targetConditions, target);
    lua_setfield(L, -2, "targetConditions");
    return 1;
}

// "информация о AEMark типа AEMarkSector" -- the cone an area spell paints.
// A spell with no sector answers nil, and so does one whose AEMark is of
// another type, which is the same answer for a different reason.
int spellGetAESectorProps(lua_State* L) {
    const FixtureSpell* const spell = spellAt(L, 1);
    if (spell == nullptr || spell->sectorAngle <= 0.0)
        return 0;
    lua_newtable(L);
    lua_pushnumber(L, spell->sectorAngle);
    lua_setfield(L, -2, "angle");
    // The four vis-objects that draw it are the client's own effects, and a run
    // has nothing to draw them with -- every one of them is "or nil".
    return 1;
}

int spellGetObjectSpell(lua_State* L) {
    const auto index = objectIdSheetAt(L, 1, SheetList::Spell);
    const auto& spells = worldOf(L).settings().spells;
    if (!index || *index >= spells.size())
        return 0;
    pushSpellId(L, spells.at(*index));
    return 1;
}

int spellGetValuedObject(lua_State* L) {
    const ResourceInfo* const resource = resourceIdAt(L, 1, ResourceKind::Spell);
    if (resource == nullptr)
        return 0;
    pushValuedObject(L, ValuedObjectType::Spell, ResourceKind::Spell, *resource);
    return 1;
}

} // namespace

void pushNamedSpell(lua_State* L, const QString& sysName) {
    const auto& book = worldOf(L).settings().spells;
    const auto it = std::ranges::find(book, sysName, &FixtureSpell::sysName);
    if (it != book.end()) {
        pushSpellId(L, *it);
        return;
    }
    pushResourceId(
        L, ResourceKind::Spell,
        worldOf(L).resources().intern(ResourceKind::Spell, sysName,
                                      ResourceInfo{.name = sysName, .sysName = sysName}));
}

void installSpellLibraries(LuaVm& vm) {
    lua_State* const L = vm.state();
    // An action group or a pet may return the same spell before the book is read.
    for (const auto& spell : worldOf(L).settings().spells)
        static_cast<void>(worldOf(L).spellResourceId(spell));
    installLibrary(
        L, "avatar",
        {{"GetSpellBook", avatarGetSpellBook},
         {"HasSpell", avatarHasSpell},
         {"RunSpell", avatarRunSpell<SpellAim::Default>},
         {"RunTargetSpell", avatarRunSpell<SpellAim::Target>},
         {"RunAESpell", avatarRunSpell<SpellAim::Point>},
         {"PrepareSpell", avatarPrepareSpell},
         {"DropSpell", avatarStopCasting<StopScope::OneSpell>},
         {"StopCasting", avatarStopCasting<StopScope::Everything>},
         {"GetGlobalCooldown", avatarGetGlobalCooldown},
         {"GetHearthStoneSpell", avatarNamedSpell<&WorldFixture::hearthStoneSpell>},
         {"GetBuildSwitchSpell", avatarNamedSpell<&WorldFixture::buildSwitchSpell>},
         {"GetAbilities", avatarGetAbilities},
         {"GetAbilityInfo", avatarGetAbilityInfo},
         {"GetLinkedTalents", avatarGetLinkedTalents},
         {"GetAbilityReplacementSpells", avatarGetAbilityReplacementSpells},
         {"GetAbilityValuedObject", avatarGetAbilityValuedObject},
         {"GetBuffValuedObject", avatarGetBuffValuedObject},
         {"GetContextActions", avatarGetContextActions},
         {"GetContextActionInfo", avatarGetContextActionInfo<ContextShape::Full>},
         {"GetContextActionShortInfo", avatarGetContextActionInfo<ContextShape::Short>},
         {"GetContextActionCooldown", avatarGetContextActionCooldown},
         {"GetChannelsInfo", avatarGetChannelsInfo},
         {"SwitchToChannel", avatarSwitchToChannel},
         {"GetPsionicContacts", avatarGetPsionicContacts},
         {"GetPsionicOrders", avatarGetPsionicOrders},
         {"HasPsionicChannel", avatarHasPsionicChannel},
         {"GetActionGroupSpells", avatarGetActionGroupSpells},
         {"GetActionGroupStatBonus", avatarGetActionGroupStatBonus},
         {"SaveActionPanel", avatarSaveActionPanel},
         {"LoadActionPanel", avatarLoadActionPanel},
         {"BindMountToActionPanel", avatarBindMountToActionPanel<ActionType::Mount>},
         {"BindMountSkinToActionPanel", avatarBindMountToActionPanel<ActionType::MountSkin>},
         {"BindMountMetamorphToActionPanel", avatarBindMountToActionPanel<ActionType::Metamorph>},
         {"GetPetSpells", avatarGetPetSpells},
         {"GetPetActiveSpell", avatarGetPetActiveSpell},
         {"SetPetActiveSpell", avatarSetPetActiveSpell},
         {"GetPetAggroMode", avatarGetPetMode<PetMode::Aggro>},
         {"SetPetAggroMode", avatarSetPetMode<PetMode::Aggro>},
         {"GetPetMoveMode", avatarGetPetMode<PetMode::Move>},
         {"SetPetMoveMode", avatarSetPetMode<PetMode::Move>},
         {"IsPetInCombat", avatarIsPetInCombat},
         {"PetAttack", avatarPetAttack},
         {"GetEngineerPetCommands", avatarGetEngineerPetCommands},
         {"GetDruidPetCommandPoints", avatarDruidCommandPoints},
         {"GetNecromancerBloodPool", avatarBloodPool},
         {"GetStalkerCartridge", avatarGetStalkerCartridge},
         {"GetStalkerDamagePoolInfo", avatarGetStalkerDamagePoolInfo},
         {"GetStalkerDamagePoolSize", avatarGetStalkerDamagePoolSize},
         {"GetSparkCost", avatarSparkNumber<&WorldFixture::sparkCost>},
         {"GetSparkReturnDelay", avatarSparkNumber<&WorldFixture::sparkReturnDelayMs>},
         {"CallSpark", avatarCallSpark},
         {"ChangeFairyBonus", avatarChangeFairyBonus},
         {"GetFairyMechanicsInfo", avatarGetFairyMechanicsInfo}});
    for (const auto& family :
         {std::span<const char* const>(kPetAggroNames), std::span<const char* const>(kPetMoveNames),
          std::span<const char* const>(kPetTypes), std::span<const char* const>(kContactTypes)})
        for (const auto& [at, name] : std::views::enumerate(family))
            vm.declareGlobal(name, [at](lua_State* stateL) {
                lua_pushinteger(stateL, static_cast<lua_Integer>(at));
            });
    installLibrary(L, "spellLib",
                   {{"GetDescription", spellGetDescription},
                    {"GetIcon", spellGetIcon},
                    {"GetProperties", spellGetProperties},
                    {"GetActionGroups", spellGetActionGroups<SpellGroups::Ids>},
                    {"GetActionGroupsDescriptions", spellGetActionGroups<SpellGroups::Descriptions>},
                    {"GetDescriptionParams", spellGetDescriptionParams},
                    {"GetDurationBuffId", spellGetDurationBuffId},
                    {"GetRequiredBuffs", spellGetRequiredBuffs},
                    {"GetRequiredResources", spellGetRequiredResources},
                    {"GetRequirements", spellGetRequirements},
                    {"GetAESectorProps", spellGetAESectorProps},
                    {"GetObjectSpell", spellGetObjectSpell},
                    {"GetValuedObject", spellGetValuedObject},
                    {"GetSysName", spellGetSysName},
                    {"GetState", spellGetState},
                    {"GetCooldown", spellGetCooldown},
                    {"GetCurrentValues", spellGetCurrentValues},
                    {"CanRunAvatar", spellCanRunAvatar},
                    // The spellbook lists resources the avatar's immutable properties permit.
                    {"CanRunAvatarEx", avatarHasSpell}});
}

} // namespace aoui::emu
