#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringView>

#include "emu/host_spells.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"

namespace aoui::emu {
namespace {

constexpr std::size_t kVisibleActions = 8;
constexpr QStringView kLoot = u"ENUM_CONTEXT_ACTION_TYPE_LOOT";
constexpr QStringView kTalk = u"ENUM_CONTEXT_ACTION_TYPE_NPC_TALK";
constexpr QStringView kSpell = u"ENUM_CONTEXT_ACTION_TYPE_SPELL";
constexpr QStringView kItem = u"ENUM_CONTEXT_ACTION_TYPE_ITEM";

// A stack which was consumed still has an id. Look through the owned slots
// so another stack of the same kind can take over, without using a shop copy.
[[nodiscard]] std::optional<ItemId> contextItem(const ItemWorld& items, const QString& name) {
    std::optional<ItemId> first;
    for (const auto& [slot, id] : items.contentsOf(ItemContainer::Inventory)) {
        const auto* item = items.find(id);
        if (!item || item->sysName != name)
            continue;
        if (item->canUse())
            return id;
        if (!first)
            first = id;
    }
    return first;
}

void includeCooldown(FixtureContextAction& action, std::int64_t remaining, std::int64_t duration) {
    if (remaining <= action.cooldownRemainingMs)
        return;
    constexpr auto limit = std::numeric_limits<int>::max();
    action.cooldownRemainingMs = static_cast<int>(std::min<std::int64_t>(remaining, limit));
    action.cooldownMs =
        static_cast<int>(std::min<std::int64_t>(std::max(duration, remaining), limit));
}

} // namespace

FixtureContextAction spellContextInfo(const WorldHost& world, const FixtureSpell& spell,
                                      FixtureContextAction info) {
    if (info.cooldownMs == 0)
        info.cooldownMs = static_cast<int>(
            std::min<std::int64_t>(spell.cooldownMs, std::numeric_limits<int>::max()));
    includeCooldown(info, world.spellCooldownRemaining(spell), spell.cooldownMs);
    if (!spell.ignoreGlobalCooldown)
        includeCooldown(info, world.globalCooldownRemaining(), world.settings().globalCooldownMs);
    info.enabled = info.enabled && !world.avatar().dead && info.cooldownRemainingMs == 0 &&
                   world.canRunSpell(spell, WorldHost::CasterResources::Check) &&
                   world.casting().casting != spell.sysName;
    if (info.imageRef.isEmpty())
        info.imageRef =
            spell.imageRef.isEmpty()
                ? QStringLiteral("/Interface/Icons/Context/ContextSpell.(UITexture).xdb")
                : spell.imageRef;
    if (info.imageSysName.isEmpty())
        info.imageSysName = info.imageRef;
    return info;
}

const WorldHost::ContextAction* WorldHost::contextAction(std::size_t index) const {
    const auto found = std::ranges::lower_bound(contextActions_, index, {}, &ContextAction::index);
    return found == contextActions_.end() || found->index != index ? nullptr : &*found;
}

std::optional<WorldHost::ContextAction> WorldHost::resolveContextAction(std::size_t index) const {
    const auto& definitions = settings().contextActions;
    ContextAction action{.index = index};
    auto& info = action.info;
    if (death_.inRealm()) {
        // Use the extra action id, never a fixture cooldown or a stale Z slot.
        const auto* master = soulMaster_ ? roster_.find(*soulMaster_) : nullptr;
        if (!death_.waiting() || !master || index != definitions.size())
            return std::nullopt;
        info.sysType = kTalk.toString();
        info.name = info.subject = master->unit.name;
    } else if (const auto* configured = atOrNull(definitions, index)) {
        info = *configured;
    } else {
        // The extra id follows every fixture id. A source-less legacy bag
        // needs a way back in after Esc, without displacing its usual Z action.
        const bool legacy = settings().loot.source.isEmpty();
        if (index != definitions.size() || !lootAvailable() ||
            (legacy ? items_.lootBagOpen() : targetSlot() != lootSource()) ||
            std::ranges::any_of(definitions,
                                [this, legacy](const FixtureContextAction& definition) {
                                    return definition.sysType == kLoot &&
                                           (legacy || definition.subject.isEmpty() ||
                                            definition.subject == settings().loot.source);
                                }))
            return std::nullopt;
        info.sysType = kLoot.toString();
        info.name = QStringLiteral("Собрать добычу");
        // Preserve the usual Z binding if the extra action fits at the end.
        info.priority = legacy && definitions.size() < kVisibleActions
                            ? std::numeric_limits<int>::min()
                            : std::numeric_limits<int>::max();
        info.subject = settings().loot.source;
    }

    QString fallback = QStringLiteral("ContextUnknown");
    if (info.sysType == kLoot) {
        const auto& source = settings().loot.source;
        if (!lootAvailable() ||
            (!source.isEmpty() &&
             (targetSlot() != lootSource() || (!info.subject.isEmpty() && info.subject != source))))
            return std::nullopt;
        if (info.subject.isEmpty())
            info.subject = source;
        fallback = QStringLiteral("ContextLootAll");
    } else if (info.sysType == kTalk) {
        const auto subject = death_.waiting()         ? soulMaster_
                             : info.subject.isEmpty() ? targetSlot()
                                                      : roster_.uniqueUnitNamed(info.subject);
        const auto* npc = subject ? roster_.find(*subject) : nullptr;
        info.enabled = info.enabled && npc != nullptr && !npc->unit.dead && !npc->unit.player &&
                       !npc->unit.aggressive && npc_.interactorNamed(npc->unit.name);
        if (npc)
            info.subject = npc->unit.name;
        fallback = QStringLiteral("ContextTalk");
    } else if (info.sysType == kSpell && !info.spell.isEmpty()) {
        const auto& spells = settings().spells;
        const auto found = std::ranges::find(spells, info.spell, &FixtureSpell::sysName);
        if (found == spells.end()) {
            info.enabled = false;
        } else {
            action.spell = static_cast<std::size_t>(found - spells.begin());
            info = spellContextInfo(*this, *found, std::move(info));
            return action;
        }
        fallback = QStringLiteral("ContextSpell");
    } else if ((info.sysType == kItem || info.sysType == kSpell) && !info.item.isEmpty()) {
        action.item = contextItem(items_, info.item);
        const auto* item = action.item ? items_.find(*action.item) : nullptr;
        info.enabled = info.enabled && item != nullptr && item->canUse();
        if (item) {
            const auto* previous = contextAction(index);
            const auto duration = previous && previous->item == action.item
                                      ? previous->info.cooldownMs
                                      : item->stateCooldownMs;
            includeCooldown(info, item->stateCooldownMs, duration);
            if (info.imageRef.isEmpty())
                info.imageRef = item->imageRef;
        }
        fallback = QStringLiteral("ContextUse");
    } else {
        info.enabled = false;
    }
    info.enabled =
        info.enabled && (!avatar().dead || death_.waiting()) && info.cooldownRemainingMs == 0;
    if (info.imageRef.isEmpty())
        info.imageRef = QStringLiteral("/Interface/Icons/Context/%1.(UITexture).xdb").arg(fallback);
    if (info.imageSysName.isEmpty())
        info.imageSysName = info.imageRef;
    return action;
}

void WorldHost::refreshContextActions() {
    if (!death_.waiting() && contextActions_.empty() && settings().contextActions.empty() &&
        !lootAvailable())
        return;
    std::vector<ContextAction> next;
    next.reserve(settings().contextActions.size() + 1);
    for (std::size_t index = 0; index <= settings().contextActions.size(); ++index)
        if (auto action = resolveContextAction(index))
            next.push_back(std::move(*action));

    // The timer text is polled. Only changes in membership or availability
    // are events, and callbacks see the new list even on nested interactions.
    const auto same = [](const ContextAction& a, const ContextAction& b) {
        return a.index == b.index && a.info.enabled == b.info.enabled &&
               a.info.sysType == b.info.sysType && a.info.subject == b.info.subject;
    };
    const bool changed = !std::ranges::equal(next, contextActions_, same);
    contextActions_ = std::move(next);
    if (changed)
        fireEvent("EVENT_CONTEXT_ACTIONS_CHANGED");
}

bool WorldHost::useContextAction(std::size_t index) {
    // All four operations can re-enter Lua. Carry a snapshot, never a pointer
    // into the published list, and re-check eligibility at the time of use.
    const auto action = resolveContextAction(index);
    if (!action || !action->info.enabled || !contextAction(index))
        return false;
    auto* configured = atOrNull(roster_.settings().contextActions, index);
    if (configured)
        configured->cooldownRemainingMs = configured->cooldownMs;
    bool used = false;
    if (action->info.sysType == kLoot) {
        used = openLootBag();
    } else if (action->info.sysType == kTalk) {
        const auto next = npc_.conversation() + 1;
        used = startTalking(action->info.subject);
        if (used && npc_.conversation() == next && npc_.requestInteractions())
            announceTalk("EVENT_INTERACTION_STARTED");
    } else if (action->spell) {
        used = startCasting(*action->spell);
    } else if (action->item) {
        // resolveContextAction just checked ownership and availability.
        requestItemUse(*action->item, 1);
        used = true;
    }
    if (configured && !used)
        configured->cooldownRemainingMs = 0;
    refreshContextActions();
    return used;
}

} // namespace aoui::emu
