#pragma once

// The workbench: enchants pressed into an item's slots, and the customization
// session that is the client's word for "the player is configuring one slot".
//
// One file because they are one activity from the player's side, and because
// both are STATE over items that already exist -- neither owns an item, both
// move ones ItemWorld handed out.

#include <array>
#include <cstdint>
#include <map>
#include <optional>

#include <QString>

#include "emu/world_items.h"

namespace aoui::emu {

// ENUM_EnchantInsertionResult_..., a pure STRING enum -- the docs quote every
// member, and none of them is ever a number. So the name IS the answer, as with
// the creature races, and there is nothing here for a global to be.
inline constexpr const char* kInsertionSuccess = "ENUM_EnchantInsertionResult_SUCCESS";
inline constexpr const char* kInsertionUnknown = "ENUM_EnchantInsertionResult_UNKNOWN";
inline constexpr const char* kInsertionUnbound = "ENUM_EnchantInsertionResult_ITEM_UNBOUND";
inline constexpr const char* kInsertionUnfittedStats =
    "ENUM_EnchantInsertionResult_UNFITTED_ITEM_STATS";
inline constexpr const char* kInsertionUnfittedSlot =
    "ENUM_EnchantInsertionResult_UNFITTED_DRESS_SLOT_UNLOCKS";

class EnchantWorld {
public:
    // What is pressed into one carrier, by slot. A carrier with an entry -- even
    // an empty one -- is a carrier; one with none is not, which is the
    // difference between GetEnchants answering an empty table and answering nil.
    [[nodiscard]] const std::map<EnchantSlot, ItemId>* inserted(ItemId carrier) const;

    // Whether an enchant may go into this carrier, and why not when it may not.
    // The reasons are the docs' own list, and the ORDER matters: an unbound item
    // is refused before its stats are even looked at, because that is the check
    // the client makes first and an addon shows the first reason, not all of
    // them.
    struct Verdict {
        bool success = false;
        const char* cause = kInsertionSuccess;
    };
    [[nodiscard]] Verdict canInsert(const FixtureItem& enchant, const FixtureItem& carrier) const;

    // Presses an enchant in, taking whatever was in that slot back out. Answers
    // the item that came out, so the caller can put it back in the bag -- an
    // enchant that vanished on replacement would be an item the run leaked.
    struct Insertion {
        bool done = false;
        std::optional<ItemId> displaced;
    };
    Insertion insert(ItemId enchant, EnchantSlot slot, ItemId carrier);
    // Answers what came out, or nothing when the slot was already empty.
    [[nodiscard]] std::optional<ItemId> extract(ItemId carrier, EnchantSlot slot);

    // ---- the customization session -----------------------------------------

    [[nodiscard]] bool customizing() const { return active_.has_value(); }
    [[nodiscard]] std::optional<DressSlot> activeSlot() const { return active_; }
    [[nodiscard]] std::optional<ItemId> activeItem() const { return activeItem_; }

    // Opening and closing the session is not an API call -- nothing in the
    // documented library starts one, the client does when the player walks up to
    // the bench. So a fixture that describes a slot being configured is the only
    // thing that can open it, and InstallItem/UninstallItem move what is in it.
    void beginSession(DressSlot slot) { active_ = slot; }
    [[nodiscard]] bool install(ItemId item);
    [[nodiscard]] bool uninstall();

private:
    std::map<ItemId, std::map<EnchantSlot, ItemId>> inserted_;
    std::optional<DressSlot> active_;
    std::optional<ItemId> activeItem_;
};

} // namespace aoui::emu
