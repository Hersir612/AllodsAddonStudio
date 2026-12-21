#include "emu/world_enchant.h"
#include <map>
#include <optional>

#include "emu/indexing.h"
#include "emu/world_items.h"

namespace aoui::emu {

const std::map<EnchantSlot, ItemId>* EnchantWorld::inserted(ItemId carrier) const {
    const auto at = inserted_.find(carrier);
    return at == inserted_.end() ? nullptr : &at->second;
}

EnchantWorld::Verdict EnchantWorld::canInsert(const FixtureItem& enchant,
                                              const FixtureItem& carrier) const {
    // Not an enchant, or not a carrier: the docs have no reason code for either,
    // because neither is a refusal the player can act on. UNKNOWN is what the
    // card keeps for exactly that ("причина неклассифицируема").
    if (!enchant.enabled || !carrier.enabled || enchant.enchantSlot.isEmpty() ||
        carrier.enchantSlots.isEmpty())
        return {.success = false, .cause = kInsertionUnknown};
    // "предмет ... не привязан к аватару" -- checked first, because it is the
    // check the client makes first and an addon shows one reason, not all.
    if (!carrier.bound)
        return {.success = false, .cause = kInsertionUnbound};
    if (!carrier.enchantSlots.contains(enchant.enchantSlot))
        return {.success = false, .cause = kInsertionUnfittedStats};
    // "слот эквипмента ... не позволяет вставлять предметы с качеством,
    // соответствующим качеству данного энчанта" -- the carrier's quality has to
    // be one this enchant lists.
    const QString quality = QString::fromUtf8(enumName(kItemQualityNames, carrier.quality));
    if (!enchant.enchantQualities.isEmpty() && !enchant.enchantQualities.contains(quality))
        return {.success = false, .cause = kInsertionUnfittedSlot};
    return {.success = true, .cause = kInsertionSuccess};
}

EnchantWorld::Insertion EnchantWorld::insert(ItemId enchant, EnchantSlot slot, ItemId carrier) {
    std::map<EnchantSlot, ItemId>& holes = inserted_[carrier];
    std::optional<ItemId> displaced;
    if (const auto at = holes.find(slot); at != holes.end())
        displaced = at->second;
    holes[slot] = enchant;
    return {.done = true, .displaced = displaced};
}

std::optional<ItemId> EnchantWorld::extract(ItemId carrier, EnchantSlot slot) {
    const auto holes = inserted_.find(carrier);
    if (holes == inserted_.end())
        return std::nullopt;
    const auto at = holes->second.find(slot);
    if (at == holes->second.end())
        return std::nullopt;
    const ItemId out = at->second;
    holes->second.erase(at);
    return out;
}

bool EnchantWorld::install(ItemId item) {
    if (!active_.has_value())
        return false;
    activeItem_ = item;
    return true;
}

bool EnchantWorld::uninstall() {
    if (!active_.has_value() || !activeItem_.has_value())
        return false;
    activeItem_.reset();
    return true;
}

} // namespace aoui::emu
