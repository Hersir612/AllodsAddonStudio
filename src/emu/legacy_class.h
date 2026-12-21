#pragma once

#include <QStringView>

namespace aoui::emu {

// These seven map-only names were replaced by ClassAddon* in build 630.
[[nodiscard]] constexpr bool legacyClass(QStringView name) {
    return name == u"EngineerOverheating" || name == u"MageEnergyInstability3" ||
           name == u"NecromancerPet2" || name == u"PaladinShields" ||
           name == u"WarriorCombatAdvantage" || name == u"PetCommandPoints" ||
           name == u"PsionicContact2";
}

} // namespace aoui::emu
