#include <algorithm>
#include <cstdint>
#include <utility>

#include <QStringList>

#include "emu/event_payload.h"
#include "emu/host_world.h"
#include "emu/resource_ids.h"
#include "emu/world_fixture.h"

namespace aoui::emu {

bool WorldHost::setClassVariable(const QString& name, std::int64_t value) {
    if (name == u"druidCommandPoints") {
        const auto limit = std::max(0, settings().druidCommandPointsMax);
        const auto wanted = std::clamp<std::int64_t>(value, 0, limit);
        return changePetPoints(static_cast<int>(wanted) - std::clamp(petPoints(), 0, limit));
    }
    const auto delta = sheet_.setVariable(name, value);
    if (delta == 0)
        return false;
    const auto& resource = resources().intern(ResourceKind::Variable, name,
                                              ResourceInfo{.name = name, .sysName = name});
    const auto* variable = sheet_.variableNamed(name);
    if (name == u"WarriorCombatAdvantage")
        roster_.settings().warriorCombatAdvantage = variable->value;
    if (name == u"BloodPool")
        roster_.settings().necromancerBloodPool = variable->value;
    bus_.fire("EVENT_VARIABLE_VALUE_CHANGED",
              EventPayload{}
                  .set("id", ResourceRef{.kind = ResourceKind::Variable, .info = &resource})
                  .set("sysName", Ascii{.text = name})
                  .set("delta", delta));
    if (name == u"BloodPool")
        bus_.fire("EVENT_NECROMANCER_BLOOD_POOL_CHANGED");
    return true;
}

bool WorldHost::classSpellReady(const FixtureSpell& spell) const {
    return !avatar().dead && canRunSpell(spell, CasterResources::Check) &&
           spellCooldownRemaining(spell) == 0 &&
           (spell.ignoreGlobalCooldown || globalCooldownRemaining() == 0) &&
           casting().casting != spell.sysName;
}

void WorldHost::applyClassEffect(const FixtureSpell& spell) {
    if (spell.classDelta != 0) {
        if (spell.classVariable == u"druidCommandPoints")
            changePetPoints(spell.classDelta);
        else if (const auto* pool = sheet_.variableNamed(spell.classVariable))
            setClassVariable(spell.classVariable, std::int64_t{pool->value} + spell.classDelta);
    }
    if (!spell.changeForm.isEmpty() && avatar().characterForm != spell.changeForm) {
        avatar().characterForm = spell.changeForm;
        bus_.fire("EVENT_AVATAR_CLASS_FORM_CHANGED");
    }
}

bool WorldHost::setContact(const QString& type, const QString& subject, int durationMs) {
    if ((type != u"PSIONIC_CONTACT_NORMAL" && type != u"PSIONIC_CONTACT_CRUDE") || durationMs < 0)
        return false;
    auto& contacts = roster_.settings().psionicContacts;
    const auto found = std::ranges::find(contacts, type, &FixturePsionicContact::type);
    const auto payload = EventPayload{}.set("type", ConstantRef{.name = type});
    if (durationMs == 0) {
        if (found == contacts.end())
            return false;
        contacts.erase(found);
        // The general fixture includes sample contacts for Lua queries on
        // other classes. Their expiry must not send a warrior a psionic event.
        if (avatar().className == u"PSIONIC")
            bus_.fire("EVENT_AVATAR_PSIONIC_CONTACT_REMOVED", payload);
        return true;
    }
    if (avatar().className != u"PSIONIC" || !roster_.uniqueUnitNamed(subject))
        return false;
    FixturePsionicContact contact{
        .type = type, .subject = subject, .durationMs = durationMs, .remainingMs = durationMs};
    if (found == contacts.end()) {
        contacts.push_back(std::move(contact));
        bus_.fire("EVENT_AVATAR_PSIONIC_CONTACT_ADDED", payload);
    } else {
        const bool changed = found->subject != subject || found->durationMs != durationMs;
        *found = std::move(contact);
        if (changed)
            bus_.fire("EVENT_AVATAR_PSIONIC_CONTACT_CHANGED", payload);
    }
    return true;
}

void WorldHost::tickContacts(std::int64_t deltaMs) {
    auto& contacts = roster_.settings().psionicContacts;
    QStringList expired;
    for (auto& contact : contacts) {
        if (contact.remainingMs > 0)
            contact.remainingMs -=
                static_cast<int>(std::min<std::int64_t>(contact.remainingMs, deltaMs));
        if ((contact.durationMs > 0 && contact.remainingMs == 0) ||
            !roster_.uniqueUnitNamed(contact.subject))
            expired.append(contact.type);
    }
    for (const auto& type : expired)
        setContact(type, {}, 0);
}

} // namespace aoui::emu
