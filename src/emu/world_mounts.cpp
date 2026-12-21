#include "emu/world_mounts.h"

#include <algorithm>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <vector>

#include "emu/indexing.h"

namespace aoui::emu {

const FixtureMountSkin* MountWorld::skin(MountSkinRef ref) const {
    const auto* mount = at(ref.mount);
    return mount ? atOrNull(mount->skins, ref.skin) : nullptr;
}

std::optional<MountSkinRef> MountWorld::worn(std::size_t mount) const {
    if (mount == stable_.metamorph && borrowedLook_)
        return borrowedLook_;
    const auto* animal = at(mount);
    if (!animal || !animal->activeSkin)
        return std::nullopt;
    return MountSkinRef{.mount = mount, .skin = *animal->activeSkin};
}

std::optional<MountSkinRef> MountWorld::activeSkin() const {
    return active() ? worn(*active()) : std::nullopt;
}

bool MountWorld::available(MountRide ride) const {
    const auto* look = skin(ride.look);
    if (!stable_.exists || !look || !look->enabled || !at(ride.mount))
        return false;
    if (ride.mount != stable_.metamorph)
        return ride.mount == ride.look.mount;
    if (worn(ride.mount) == ride.look)
        return true;
    return !look->switchCost &&
           (ride.look.mount == ride.mount || at(ride.look.mount)->canBeMorphed);
}

std::optional<MountRide> MountWorld::preferred(std::size_t mount) const {
    const auto* animal = at(mount);
    if (!animal)
        return std::nullopt;
    if (const auto look = worn(mount); look && available({.mount = mount, .look = *look}))
        return MountRide{.mount = mount, .look = *look};
    for (std::size_t i = 0; i < animal->skins.size(); ++i) {
        const MountRide ride{.mount = mount, .look = {.mount = mount, .skin = i}};
        if (available(ride))
            return ride;
    }
    return std::nullopt;
}

QString MountWorld::image(MountRide ride) const {
    const auto* look = skin(ride.look);
    if (look && !look->imageRef.isEmpty())
        return look->imageRef;
    const auto* animal = at(ride.mount);
    return animal ? animal->imageRef : QString{};
}

bool MountWorld::ride(std::optional<MountRide> ride) {
    if (!stable_.exists || (ride && !available(*ride)))
        return false;
    if (!ride) {
        stable_.active.reset();
        return true;
    }
    if (ride->mount == stable_.metamorph)
        borrowedLook_.reset();
    if (ride->look.mount != ride->mount)
        borrowedLook_ = ride->look;
    else
        at(ride->mount)->activeSkin = ride->look.skin;
    stable_.active = ride->mount;
    return true;
}

bool MountWorld::wear(MountSkinRef look) {
    if (active() != look.mount || activeSkin() == look)
        return false;
    return ride(MountRide{.mount = look.mount, .look = look});
}

bool MountWorld::morph(MountSkinRef look) {
    const auto meta = stable_.metamorph;
    if (!meta || worn(*meta) == look || !available({.mount = *meta, .look = look}))
        return false;
    if (look.mount == *meta) {
        borrowedLook_.reset();
        at(*meta)->activeSkin = look.skin;
    } else {
        borrowedLook_ = look;
    }
    return true;
}

int MountWorld::feedLimit(std::size_t index) const {
    const auto* mount = at(index);
    const auto portion = stable_.singleFeedSatiationTime;
    if (!stable_.exists || !mount || !mount->canBeFeeded || portion <= 0 ||
        stable_.foodCount <= 0 || mount->satiationMs < 0 ||
        mount->satiationMs >= stable_.maxSatiationTime)
        return 0;
    const auto missing = stable_.maxSatiationTime - mount->satiationMs;
    return static_cast<int>(std::min<std::int64_t>(stable_.foodCount, 1 + (missing - 1) / portion));
}

int MountWorld::feed(std::size_t index, int amount) {
    const int used = std::min(amount, feedLimit(index));
    if (used <= 0)
        return 0;
    auto& time = at(index)->satiationMs;
    const auto portion = stable_.singleFeedSatiationTime;
    // The last portion may overfill even an int64. Multiply only if it fits.
    if (used > (stable_.maxSatiationTime - time) / portion)
        time = stable_.maxSatiationTime;
    else
        time += portion * used;
    stable_.foodCount -= used;
    return used;
}

const FixtureMountTalent* MountWorld::talent(const QString& sysName) const {
    if (sysName.isEmpty())
        return nullptr;
    const auto at = std::ranges::find(stable_.talents, sysName, &FixtureMountTalent::sysName);
    return at == stable_.talents.end() ? nullptr : &*at;
}

MountWorld::TalentResult MountWorld::selectTalents(std::size_t mount, const QStringList& choice) {
    FixtureMount* const target = at(mount);
    if (target == nullptr)
        return TalentResult::NoSuchMount;
    if (target->talentSlots.empty())
        return TalentResult::NoTalents;
    // Checked whole before anything is written: see the all-or-nothing note on
    // the declaration.
    std::vector<const FixtureMountTalent*> chosen;
    for (const auto& [slot, wanted] : std::views::enumerate(choice)) {
        if (wanted.isEmpty())
            continue; // the slot is being left empty, which is allowed
        const FixtureMountTalentSlot* const offered = atOrNull(target->talentSlots, slot);
        if (offered == nullptr || !offered->talents.contains(wanted))
            return TalentResult::NotOffered;
        const FixtureMountTalent* const entry = talent(wanted);
        if (entry == nullptr)
            return TalentResult::NotOffered; // named, but the catalogue has no such talent
        chosen.push_back(entry);
    }
    // "conflictGroups - список групп талантов маунта, с которыми конфликтует
    // данный талант": one talent's conflict list is checked against what the
    // OTHERS belong to, both ways round, because a conflict declared by either
    // side is a conflict.
    for (const FixtureMountTalent* const one : chosen)
        for (const FixtureMountTalent* const other : chosen) {
            if (one == other)
                continue;
            for (const QString& group : one->conflictGroups)
                if (other->talentGroups.contains(group))
                    return TalentResult::Conflict;
        }
    target->selectedTalents = choice;
    // A trailing run of empty slots is the same grid as one that stops short,
    // and keeping them apart would make two spellings of one state.
    while (!target->selectedTalents.isEmpty() && target->selectedTalents.back().isEmpty())
        target->selectedTalents.removeLast();
    return TalentResult::Ok;
}

} // namespace aoui::emu
