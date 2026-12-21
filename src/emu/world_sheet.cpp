#include "emu/world_sheet.h"

#include <algorithm>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <ranges>

#include "emu/indexing.h"

namespace aoui::emu {

const FixtureSkill* SheetWorld::skillNamed(const QString& sysName) const {
    const auto found = std::ranges::find(sheet_.skills, sysName, &FixtureSkill::sysName);
    return found == sheet_.skills.end() ? nullptr : &*found;
}

std::int64_t SheetWorld::setVariable(const QString& name, std::int64_t value) {
    const auto found = std::ranges::find(sheet_.variables, name, &FixtureVariable::sysName);
    if (found == sheet_.variables.end() || found->minValue > found->maxValue)
        return 0;
    const auto previous = found->value;
    found->value =
        static_cast<int>(std::clamp<std::int64_t>(value, found->minValue, found->maxValue));
    return std::int64_t{found->value} - previous;
}

const FixtureVariable* SheetWorld::variableNamed(const QString& sysName) const {
    const auto found = std::ranges::find(sheet_.variables, sysName, &FixtureVariable::sysName);
    return found == sheet_.variables.end() ? nullptr : &*found;
}

std::optional<std::size_t> SheetWorld::unlockNamed(const QString& sysName) const {
    if (sysName.isEmpty())
        return std::nullopt;
    for (const auto& [at, one] : std::views::enumerate(sheet_.unlocks))
        if (one.sysName == sysName)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

const FixtureUnlock* SheetWorld::unlock(std::size_t entry) const {
    return atOrNull(sheet_.unlocks, entry);
}

const FixtureProficiency* SheetWorld::proficiency(std::size_t entry) const {
    return atOrNull(sheet_.proficiencies, entry);
}

QStringList SheetWorld::unlockCategories() const {
    QStringList categories;
    for (const FixtureUnlock& unlock : sheet_.unlocks)
        if (!unlock.category.isEmpty() && !categories.contains(unlock.category))
            categories << unlock.category;
    return categories;
}

int SheetWorld::achievement(const QString& rule) const {
    for (const auto& [named, points] : sheet_.achievements)
        if (named == rule)
            return points;
    // "количество очков заработанных в событии" -- an event nobody has scored in
    // is zero rather than absent: the card types the answer as a number.
    return 0;
}

QString SheetWorld::glossary(const QString& sysName) const {
    for (const auto& [named, text] : sheet_.glossary)
        if (named == sysName)
            return text;
    return {};
}

const FixtureFactionStanding* SheetWorld::faction(const QString& sysName) const {
    const auto found =
        std::ranges::find(sheet_.factions, sysName, &FixtureFactionStanding::sysName);
    return found == sheet_.factions.end() ? nullptr : &*found;
}

} // namespace aoui::emu
