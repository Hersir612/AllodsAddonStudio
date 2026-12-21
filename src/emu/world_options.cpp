#include "emu/world_options.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/indexing.h"

namespace aoui::emu {

OptionWorld::OptionWorld(std::vector<FixtureOptionCollection> pages,
                         std::vector<FixtureOptionCollection> groups,
                         std::vector<FixtureOptionCollection> blocks,
                         std::vector<FixtureOption> options)
    : pages_(std::move(pages)), groups_(std::move(groups)), blocks_(std::move(blocks)),
      options_(std::move(options)) {
    // GetCollectionInfo.isEnabled also governs the collection's descendants.
    const auto inheritEnabled = [](const std::vector<FixtureOptionCollection>& parents,
                                   IndexableRange auto& children) {
        for (const auto& node : parents)
            if (!node.enabled)
                for (const auto index : node.children)
                    if (auto* child = atOrNull(children, index))
                        child->enabled = false;
    };
    inheritEnabled(pages_, groups_);
    inheritEnabled(groups_, blocks_);
    inheritEnabled(blocks_, options_);
    states_.reserve(options_.size());
    for (const FixtureOption& option : options_)
        states_.push_back(State{.currentIndex = option.baseIndex, .baseIndex = option.baseIndex});
}

const std::vector<FixtureOptionCollection>* OptionWorld::level(OptionLevel which) const {
    switch (which) {
        case OptionLevel::Page:   return &pages_;
        case OptionLevel::Group:  return &groups_;
        case OptionLevel::Block:  return &blocks_;
        case OptionLevel::Option: return nullptr; // an option is not a collection
    }
    return nullptr;
}

const FixtureOptionCollection* OptionWorld::collection(OptionLevel which,
                                                       std::size_t entry) const {
    const std::vector<FixtureOptionCollection>* const list = level(which);
    return list == nullptr ? nullptr : atOrNull(*list, entry);
}

std::vector<std::size_t> OptionWorld::reach(OptionLevel which, std::size_t entry) const {
    if (which == OptionLevel::Option)
        return entry < options_.size() ? std::vector<std::size_t>{entry}
                                       : std::vector<std::size_t>{};
    const FixtureOptionCollection* const collection = this->collection(which, entry);
    if (collection == nullptr)
        return {};
    if (which == OptionLevel::Block) {
        std::vector<std::size_t> found;
        for (const std::size_t child : collection->children)
            if (child < options_.size())
                found.push_back(child);
        return found;
    }
    // A page reaches through its groups, a group through its blocks: one level
    // down and then whatever that level reaches.
    const OptionLevel below = which == OptionLevel::Page ? OptionLevel::Group : OptionLevel::Block;
    std::vector<std::size_t> found;
    for (const std::size_t child : collection->children)
        for (const std::size_t option : reach(below, child))
            found.push_back(option);
    return found;
}

std::optional<std::size_t> OptionWorld::byCustomId(const QString& sysCustomId) const {
    if (sysCustomId.isEmpty())
        return std::nullopt;
    for (const auto& [at, option] : std::views::enumerate(options_))
        if (option.sysCustomId == sysCustomId)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::vector<std::size_t> OptionWorld::byCustomType(const QString& sysCustomType) const {
    std::vector<std::size_t> found;
    if (sysCustomType.isEmpty())
        return found;
    for (const auto& [at, option] : std::views::enumerate(options_))
        if (option.sysCustomType == sysCustomType)
            found.push_back(static_cast<std::size_t>(at));
    return found;
}

int OptionWorld::rangeOf(const FixtureOption& option) {
    if (!option.values.empty())
        return static_cast<int>(option.values.size());
    return std::max(0, option.valueCount);
}

bool OptionWorld::setCurrent(std::size_t entry, int index) {
    const FixtureOption* const option = this->option(entry);
    if (option == nullptr || !option->enabled)
        return false;
    if (option->data == OptionData::Fixed)
        return false;
    const int range = rangeOf(*option);
    if (index < 0)
        return false;
    State* const state = mutableState(entry);
    if (state == nullptr)
        return false;
    if (option->data == OptionData::Action) {
        // A push button need not declare a values list. Its integer is the
        // command argument, not a persistent setting to compare with baseIndex.
        if (range > 0 && index >= range)
            return false;
        state->pendingAction = index;
        return true;
    }
    if (index >= range)
        return false;
    state->currentIndex = index;
    return true;
}

std::vector<std::size_t> OptionWorld::apply(OptionLevel which, std::size_t entry) {
    std::vector<std::size_t> changed;
    for (const std::size_t at : reach(which, entry)) {
        State* const state = mutableState(at);
        if (state == nullptr)
            continue;
        const bool action = state->pendingAction.has_value();
        if (action)
            state->lastAppliedAction = std::exchange(state->pendingAction, std::nullopt);
        const bool moved = state->baseIndex != state->currentIndex;
        state->baseIndex = state->currentIndex;
        state->preview = false; // "также принимает результаты режима ... и сбрасывает его"
        if (moved || action)
            changed.push_back(at);
    }
    return changed;
}

std::vector<std::size_t> OptionWorld::cancel(OptionLevel which, std::size_t entry) {
    std::vector<std::size_t> changed;
    for (const std::size_t at : reach(which, entry)) {
        State* const state = mutableState(at);
        if (state == nullptr)
            continue;
        const bool moved = state->currentIndex != state->baseIndex;
        state->pendingAction.reset();
        state->currentIndex = state->baseIndex;
        state->preview = false;
        if (moved)
            changed.push_back(at);
    }
    return changed;
}

std::vector<std::size_t> OptionWorld::resetToDefault(OptionLevel which, std::size_t entry) {
    std::vector<std::size_t> changed;
    for (const std::size_t at : reach(which, entry)) {
        State* const state = mutableState(at);
        const FixtureOption* const option = this->option(at);
        if (state == nullptr || option == nullptr)
            continue;
        const int fallback = option->defaultIndex;
        state->pendingAction.reset();
        // "Новое и базовое значения устанавливаются в значение по умолчанию."
        const bool moved = state->currentIndex != fallback || state->baseIndex != fallback;
        state->currentIndex = fallback;
        state->baseIndex = fallback;
        state->preview = false;
        if (moved)
            changed.push_back(at);
    }
    return changed;
}

void OptionWorld::preview(OptionLevel which, std::size_t entry, Previewing state) {
    for (const std::size_t at : reach(which, entry))
        if (State* const current = mutableState(at); current != nullptr)
            current->preview = state == Previewing::On;
}

void OptionWorld::update() {
    for (State& state : states_) {
        state.currentIndex = state.baseIndex;
        state.preview = false;
        state.pendingAction.reset();
    }
}

bool OptionWorld::isPreviewing(OptionLevel which, std::size_t entry) const {
    for (const std::size_t at : reach(which, entry))
        if (const State* const current = state(at); current != nullptr && current->preview)
            return true;
    return false;
}

} // namespace aoui::emu
