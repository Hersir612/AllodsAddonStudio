#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include <QStringView>

#include "emu/world_fixture.h"

// Who is in the world right now, and who each id refers to.
//
// A fixture is data: it says the avatar has a target and three group members,
// and for as long as that list never changed, an id could be an index into it.
// A run changes it -- a creature dies, a raid member leaves, a scenario spawns
// a boss -- and the moment composition moves, POSITION STOPS BEING AN IDENTITY:
// removing the target re-points every id after it at its neighbour, so a script
// holding "the tank" is suddenly holding the healer and nothing anywhere
// raises. The widget side learned this already (WidgetRegistry keeps records in
// a deque and never reuses one, so GetInstanceId is a stable table key); this is
// that rule for creatures.
//
// Slots are handed out in creation order, never reused, and a removed slot
// answers "gone" for the rest of the run -- which is what object.IsExist is for,
// and what the docs mean when they warn that a damage event's target "может уже
// исчезнуть и надо проверять его на существование".
namespace aoui::emu {

// A creature's or an effect's identity for the length of a run. Opaque on
// purpose: the only operations are comparison and lookup, never arithmetic.
enum class SlotId : std::uint32_t {};

[[nodiscard]] constexpr std::uint32_t index(SlotId id) {
    return std::to_underlying(id);
}

// Where the fixture put a creature. Not "what it is to the avatar right now":
// targeting moves (avatar.SelectTarget), roles do not.
enum class Role : std::uint8_t {
    Avatar,
    Target, // the creature the fixture designated as the starting target
    Group,  // the avatar's party, when it is not in a raid
    Raid,   // a raider; which subgroup is on the slot
    Mob,    // anything else standing nearby: a boss, an add, a dummy
    Follower, // somebody's pet, mercenary or turret; the owner is on the slot
};

class WorldRoster {
public:
    // One effect on a creature. It carries an id because the docs hand buff ids
    // back as ObjectIds and a fight adds and removes them: indexing into a
    // vector of buffs has exactly the problem this file exists to solve.
    struct BuffSlot {
        SlotId id{};
        FixtureBuff buff;
        bool removing = false;
    };

    // One creature. `unit.buffs` is deliberately left EMPTY here: the fixture's
    // list is moved into `buffs` on intake, so there is one place a buff can be
    // read from and one place it can be changed.
    struct UnitSlot {
        SlotId id{};
        // Whether the creature is still in the world. Held HERE rather than in
        // a container running alongside: two sequences that must stay the same
        // length are two chances to disagree, and this one decides whether an
        // id resolves at all.
        bool present = true;
        Role role = Role::Group;
        // Which subgroup of the raid this player is in, counted from 0. Only
        // meaningful for Role::Raid.
        int raidGroup = -1;
        // A swap exchanges positions without changing either creature's stable id.
        std::uint32_t raidOrder = index(id);
        // Whose follower this is. Only meaningful for Role::Follower.
        std::optional<SlotId> owner{};
        FixtureUnit unit{};
        std::optional<SlotId> primaryTarget{};
        std::deque<BuffSlot> buffs{};
        // The next buff id this creature will hand out. Only ever climbs.
        std::uint32_t nextBuff = 0;

        [[nodiscard]] const FixtureBuff* buff(SlotId buffId) const {
            for (const BuffSlot& slot : buffs)
                if (slot.id == buffId)
                    return &slot.buff;
            return nullptr;
        }
    };

    // Unpacks a fixture into slots, in the order the world reports units:
    // the avatar, its target if it has one, then the group. That order is what
    // avatar.GetUnitList and the dock's target list show, and the input journal
    // records a target as an index into it -- so it has to stay this order.
    explicit WorldRoster(WorldFixture fixture) : settings_(std::move(fixture)) {
        avatar_ = add(std::move(settings_.avatar), Role::Avatar);
        if (settings_.target.has_value())
            target_ = add(std::move(*settings_.target), Role::Target);
        for (FixtureUnit& member : settings_.group)
            add(std::move(member), Role::Group);
        const std::size_t raidList = settings_.raid.size();
        for (std::size_t group = 0; group < settings_.raid.size(); ++group)
            for (FixtureUnit& member : settings_.raid.at(group))
                slots_.at(index(add(std::move(member), Role::Raid))).raidGroup =
                    static_cast<int>(group);
        for (FixtureUnit& mob : settings_.mobs)
            add(std::move(mob), Role::Mob);
        // Followers come last so the ids of everyone a fixture NAMES stay in the
        // order it named them: the journal's target verb counts positions.
        for (const SlotId owner : withFollowers())
            adoptFollowers(owner);
        seedPrimaryTargets();
        // The creatures now live in slots. What is left in the fixture is the
        // world around them, and clearing the rest keeps a stale read obvious
        // rather than plausible.
        settings_.avatar = FixtureUnit{};
        settings_.target.reset();
        settings_.group.clear();
        settings_.raid.clear();
        settings_.mobs.clear();
        // The raid's shape is what the fixture LISTED, empty subgroups and all.
        raidGroups_ = static_cast<int>(raidList);
    }

    // The parts of the fixture that are not creatures: the zone, the avatar's
    // progression, the frame rate and the clock's epoch.
    [[nodiscard]] auto& settings(this auto& self) { return self.settings_; }

    [[nodiscard]] SlotId avatarId() const { return avatar_; }
    // The creature the fixture designated as the starting target, if any. Who
    // the avatar has selected NOW is the world host's business, not the
    // roster's.
    [[nodiscard]] std::optional<SlotId> fixtureTargetId() const { return target_; }

    // One body, both constnesses: deducing this hands back UnitSlot* for a
    // mutable roster and const UnitSlot* for a const one.
    [[nodiscard]] auto* find(this auto& self, SlotId id) {
        const std::uint32_t at = index(id);
        using Slot = decltype(&self.slots_.at(at)); // UnitSlot* or const UnitSlot*
        if (at >= self.slots_.size() || !self.slots_.at(at).present)
            return Slot{nullptr};
        return &self.slots_.at(at);
    }

    [[nodiscard]] bool exists(SlotId id) const { return find(id) != nullptr; }

    // Every creature still in the world, in creation order.
    [[nodiscard]] std::vector<const UnitSlot*> live() const {
        std::vector<const UnitSlot*> out;
        out.reserve(slots_.size());
        for (const UnitSlot& slot : slots_)
            if (slot.present)
                out.push_back(&slot);
        return out;
    }

    // Those in one role, in creation order.
    [[nodiscard]] std::vector<const UnitSlot*> withRole(Role role) const {
        std::vector<const UnitSlot*> out;
        for (const auto& slot : slots_)
            if (slot.present && slot.role == role)
                out.push_back(&slot);
        return out;
    }

    [[nodiscard]] std::optional<SlotId> uniqueUnitNamed(QStringView name) const {
        if (name.isEmpty())
            return std::nullopt;
        if (name == kAvatarAlias)
            return avatar_;
        std::optional<SlotId> result;
        for (const auto& slot : slots_) {
            if (!slot.present || slot.unit.name != name)
                continue;
            if (result)
                return std::nullopt;
            result = slot.id;
        }
        return result;
    }

    // Where `id` sits in live() -- the index the dock's target list and the
    // input journal speak in. Absent when the creature is gone.
    [[nodiscard]] std::optional<std::size_t> positionOf(SlotId id) const {
        std::size_t position = 0;
        for (const UnitSlot& slot : slots_) {
            if (!slot.present)
                continue;
            if (slot.id == id)
                return position;
            ++position;
        }
        return std::nullopt;
    }

    // The creature at that index of live(), for the same two callers.
    [[nodiscard]] std::optional<SlotId> at(std::size_t position) const {
        const std::vector<const UnitSlot*> units = live();
        if (position >= units.size())
            return std::nullopt;
        return std::span{units}.subspan(position).front()->id;
    }

    // Everyone in the raid's subgroup `group`, in display order.
    // The avatar's own subgroup is 0 -- the client puts it there and
    // group.GetMembers answers from it.
    [[nodiscard]] std::vector<const UnitSlot*> raidGroup(int group) const {
        std::vector<const UnitSlot*> out;
        for (const UnitSlot* const slot : withRole(Role::Raid))
            if (slot->raidGroup == group)
                out.push_back(slot);
        std::ranges::sort(out, {}, &UnitSlot::raidOrder);
        return out;
    }

    // How many subgroups the raid has, or nothing when there is no raid.
    // How many subgroups the raid HAS -- "максимальное количество групп в
    // рейде", which is a capacity and not a census.
    //
    // Remembered rather than derived from who stands where. Derived, a group
    // that emptied stopped existing, and then raid.MoveMemberToGroup refused to
    // move anybody back into it and raid.IsolateMember had nowhere to isolate
    // to. A raid does not shrink because a subgroup went empty.
    [[nodiscard]] std::optional<int> raidGroupCount() const {
        return raidGroups_ > 0 ? std::optional<int>(raidGroups_) : std::nullopt;
    }

    // Sets it: the raid was created, or disbanded (zero).
    void setRaidGroupCount(int groups) { raidGroups_ = std::max(0, groups); }

    // Whoever follows `owner`: pets, mercenaries, a turret.
    [[nodiscard]] std::vector<const UnitSlot*> followersOf(SlotId owner) const {
        std::vector<const UnitSlot*> out;
        for (const UnitSlot* const slot : withRole(Role::Follower))
            if (slot->owner == owner)
                out.push_back(slot);
        return out;
    }

    [[nodiscard]] const UnitSlot* activePetOf(SlotId owner) const {
        const auto* member = find(owner);
        if (member == nullptr || (member->role != Role::Avatar && member->role != Role::Group &&
                                  member->role != Role::Raid))
            return nullptr;
        for (const UnitSlot& slot : slots_)
            if (slot.present && slot.role == Role::Follower && slot.owner == owner && slot.unit.pet)
                return &slot;
        return nullptr;
    }

    SlotId add(FixtureUnit unit, Role role, std::optional<SlotId> owner = std::nullopt) {
        // Every live-pool reader (including spell costs) must see the same
        // zeros as GetManaInfo, for both JSON and programmatically added units.
        unit.normalizeMana();
        const SlotId id{static_cast<std::uint32_t>(slots_.size())};
        UnitSlot slot{.id = id, .role = role, .owner = owner, .unit = std::move(unit), .buffs = {}};
        for (FixtureBuff& buff : slot.unit.buffs) {
            rememberBuffResource(buff);
            slot.buffs.push_back(BuffSlot{.id = nextBuffId(slot), .buff = std::move(buff)});
        }
        slot.unit.buffs.clear(); // one place a buff lives; see UnitSlot
        slots_.push_back(std::move(slot));
        return id;
    }

    // The creature is gone from the world. Its id keeps answering "does not
    // exist" for the rest of the run, and no later creature is given it.
    void remove(SlotId id) {
        if (const std::uint32_t at = index(id); id != avatar_ && at < slots_.size())
            slots_.at(at).present = false;
    }

    // The buff this creature already carries that `like` would be put on again:
    // the same sysName from the same producer. Null when there is none, and for
    // a nameless buff, which nothing could recognise a second time.
    [[nodiscard]] BuffSlot* sameBuff(SlotId unitId, const FixtureBuff& like) {
        UnitSlot* const slot = find(unitId);
        if (slot == nullptr || like.sysName.isEmpty())
            return nullptr;
        for (BuffSlot& held : slot->buffs)
            if (held.buff.sysName == like.sysName && held.buff.producer == like.producer)
                return &held;
        return nullptr;
    }

    SlotId addBuff(SlotId unitId, FixtureBuff buff) {
        UnitSlot* const slot = find(unitId);
        if (slot == nullptr)
            return SlotId{0};
        const SlotId id = nextBuffId(*slot);
        rememberBuffResource(buff);
        slot->buffs.push_back(BuffSlot{.id = id, .buff = std::move(buff)});
        return id;
    }

    // A resource outlives all its wearers. A visible instance establishes that
    // the resource can be shown; losing that wearer does not change the resource.
    void rememberBuffResource(const FixtureBuff& buff) {
        auto& card = buffResources_.try_emplace(buff.sysName, buff).first->second;
        card.needVisualize |= buff.needVisualize;
        card.stackLimit = std::max({card.stackLimit, buff.stackLimit, buff.stackCount});
    }

    [[nodiscard]] const FixtureBuff* buffResource(const QString& sysName) const {
        const auto it = buffResources_.find(sysName);
        return it == buffResources_.end() ? nullptr : &it->second;
    }

    void removeBuff(SlotId unitId, SlotId buffId) {
        UnitSlot* const slot = find(unitId);
        if (slot == nullptr)
            return;
        // Erased rather than flagged: unlike a creature, a buff id is only ever
        // handed out with its creature, and object.IsValidBuff is a lookup.
        // Ids still never repeat -- the counter only ever climbs.
        for (auto it = slot->buffs.begin(); it != slot->buffs.end(); ++it) {
            if (it->id == buffId) {
                slot->buffs.erase(it);
                return;
            }
        }
    }

    // One buff whose countdown ran out this tick. The roster only REPORTS it:
    // removal is the host's move, because the host is what announces
    // EVENT_OBJECT_BUFF_REMOVED before the erase.
    struct ExpiredBuff {
        SlotId unit{};
        SlotId buff{};
    };

    // Stop at the first expiry: its synchronous handler must see *all* rings
    // at that instant, and can remove another ring before the next interval.
    [[nodiscard]] std::int64_t buffInterval(std::int64_t availableMs) const {
        for (const auto& slot : slots_)
            if (slot.present)
                for (const auto& held : slot.buffs)
                    if (held.buff.durationMs > 0)
                        availableMs = std::min(availableMs, held.buff.remainingMs);
        return std::max<std::int64_t>(0, availableMs);
    }

    [[nodiscard]] std::vector<ExpiredBuff> tickBuffs(std::int64_t deltaMs) {
        std::vector<ExpiredBuff> expired;
        for (UnitSlot& slot : slots_) {
            if (!slot.present)
                continue;
            for (BuffSlot& held : slot.buffs) {
                if (held.buff.durationMs <= 0)
                    continue;
                held.buff.remainingMs = std::max<std::int64_t>(0, held.buff.remainingMs - deltaMs);
                // Including one that was ALREADY at zero: a ring at zero is
                // over, and leaving it would freeze it there for the run.
                if (held.buff.remainingMs == 0)
                    expired.push_back(ExpiredBuff{.unit = slot.id, .buff = held.id});
            }
        }
        return expired;
    }

    // The remaining clocks are polled once per frame; buff rings have already
    // followed the combat timeline and must not consume its elapsed time twice.
    void tickTimers(std::int64_t deltaMs) {
        const auto shrink = [deltaMs](auto& remaining) {
            using Held = std::remove_reference_t<decltype(remaining)>;
            remaining = std::max<Held>(0, remaining - static_cast<Held>(deltaMs));
        };
        for (auto& slot : slots_) {
            if (!slot.present || !slot.unit.patron)
                continue;
            auto& patron = *slot.unit.patron;
            if (patron.remainingMs)
                shrink(*patron.remainingMs);
            if (patron.currentRankRemainingMs)
                shrink(*patron.currentRankRemainingMs);
        }
        shrink(settings_.instanceKickRemainingMs);
        shrink(settings_.adventureRemainingMs);
    }

private:
    static constexpr QStringView kAvatarAlias = u"avatar";

    void seedPrimaryTargets() {
        const auto hasTarget = [this](const UnitSlot& slot) {
            return slot.id != avatar_ && !slot.unit.primaryTarget.isEmpty();
        };
        if (std::ranges::none_of(slots_, hasTarget))
            return;

        // The views borrow names from the roster for this setup pass.
        std::map<QStringView, std::optional<SlotId>> names;
        for (const auto& slot : slots_) {
            if (slot.unit.name.isEmpty())
                continue;
            const auto [entry, inserted] = names.try_emplace(slot.unit.name, slot.id);
            if (!inserted)
                entry->second.reset();
        }
        for (auto& slot : slots_ | std::views::filter(hasTarget)) {
            const QStringView target = slot.unit.primaryTarget;
            if (target == kAvatarAlias)
                slot.primaryTarget = avatar_;
            else if (const auto entry = names.find(target); entry != names.end())
                slot.primaryTarget = entry->second;
        }
    }

    // How many subgroups the raid has. Zero means there is no raid.
    int raidGroups_ = 0;    // Everyone the fixture gave followers to, before any of them are added --
    // the loop that adds them must not walk a list it is appending to.
    [[nodiscard]] std::vector<SlotId> withFollowers() const {
        std::vector<SlotId> out;
        for (const UnitSlot& slot : slots_)
            if (!slot.unit.followers.empty())
                out.push_back(slot.id);
        return out;
    }

    void adoptFollowers(SlotId owner) {
        std::vector<FixtureUnit> followers;
        followers.swap(slots_.at(index(owner)).unit.followers); // one place again
        for (FixtureUnit& follower : followers)
            add(std::move(follower), Role::Follower, owner);
    }

    // Buff ids are per creature (the handle carries both halves, so the pair is
    // unique) and climb forever within it, so a removed buff's id never comes
    // back on the next one.
    [[nodiscard]] static SlotId nextBuffId(UnitSlot& slot) {
        const SlotId id{slot.nextBuff};
        ++slot.nextBuff;
        return id;
    }

    WorldFixture settings_;
    std::map<QString, FixtureBuff> buffResources_{};
    // Records never move (a deque, like WidgetRegistry's) and are never reused:
    // a removed creature keeps its slot, marked absent.
    std::deque<UnitSlot> slots_;
    SlotId avatar_{0};
    std::optional<SlotId> target_;
};

} // namespace aoui::emu
