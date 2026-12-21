#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include <QString>

#include "emu/world_roster.h"

namespace aoui::model {
class Widget;
}

namespace aoui::emu {
class EventPayload;

struct CombatText {
    enum class Kind : std::uint8_t { Damage, Healing, Mana, Energy, Points };
    struct Message {
        std::int64_t startMs{};
        QString text{};
        Kind kind{};
        bool critical{};
    };
    struct Channel {
        model::Widget* root{};
        std::vector<model::Widget*> rows{};
        std::deque<Message> messages{};
        std::optional<SlotId> unit{};
    };
    model::Widget* damage{};
    Channel avatar{}, pet{}, target{}, points{};
};

} // namespace aoui::emu
