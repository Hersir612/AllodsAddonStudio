#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <QString>

#include "emu/resource_ids.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_roster.h"

struct lua_State;

namespace aoui::model {
class Widget;
}

// What an event carries.
//
// Every event in the client comes with a table of named fields, and the docs
// spell out the name and the type of each one. The emulator used to send an
// EMPTY table for every event it raised (EventBus::fire pushed `{}`), which is
// wrong twice over: a handler reading `params.id` got nil, and -- quieter -- a
// handler registered with a filter got nothing at all, because a filter is a
// subset test against the payload and no field matches an absent one. That is
// the ordinary way an addon subscribes to one unit: oUF-Allods asks for
// EVENT_OBJECT_HEALTH_CHANGED with `{ id = <the frame's unit> }`.
//
// The types are kept apart on purpose. A `string` and a `WString` are different
// values in the client and addons treat them differently (userMods.FromWString
// on a plain string is a mistake that shows up as a blank label), so the payload
// says which one the docs asked for rather than guessing from the C++ type.
namespace aoui::emu {

// A field's value, in the shapes the event docs name.
struct Ascii {
    QString text;
}; // "string" in the docs: a system name, never shown to a player
struct Wide {
    QString text;
}; // "WString": a name the player reads
struct ObjectRef {
    SlotId unit{};
    std::optional<SlotId> buff{};
};
// "itemId: ObjectId": an item, which is an ObjectId too but never a creature.
// Kept apart from ObjectRef for the same reason UniqueRef is -- an event field
// that names an item is a different field from one that names a creature, and
// the personal-event gate must not mistake one for the other.
struct ItemObjectRef {
    ItemId item{};
};
// "UniqueId": the identity that outlives a session, which the docs ask for by
// name in the member events and in the ready check. Kept apart from ObjectRef
// because the two are different objects in the client -- an addon that keys a
// table by one and looks up by the other finds nothing.
struct UniqueRef {
    SlotId unit{};
};
// "table of ObjectId - индексированная с 1 таблица": a spawn list, a raid.
struct ObjectList {
    std::vector<SlotId> units;
};
// "таблица UniqueId (not nil) ... (индексируется [0...])": the same people, by
// the identity that survives leaving the zone. Kept apart from ObjectList
// because the two are not interchangeable -- an ObjectId names a creature
// standing here, a UniqueId names a character wherever it is -- and because
// this one is indexed from ZERO, which is the docs' word for it.
struct UniqueList {
    std::vector<SlotId> units;
};
struct RollResult {
    std::optional<SlotId> unit{};
    QString name{};
    int roll = 0;
};
struct RollResults {
    std::vector<RollResult> entries{};
};
struct ValuedItem {
    ItemId item{};
};
// "WidgetSafe": the widget object itself, as the drag-and-drop events carry it
// (srcWidget, targetWidget). Pushed through the run's widget binding, so the
// handler gets the same userdata every other lookup of that widget gives it and
// `==` against a remembered one holds.
struct WidgetRef {
    model::Widget* widget = nullptr;
};

// A field the docs type as one of the ResourceId family -- "resourceId:
// WishmasterResourceId", say. The resource is BORROWED: it lives in the world's
// ResourceTable, which outlives the Lua state, and that is what lets the handle
// stay trivially copyable and the payload stay free of ownership.
struct ResourceRef {
    ResourceKind kind = ResourceKind::Faction;
    const ResourceInfo* info = nullptr;
};

// "table of TutorialId", "table of MedalRankId": a list of RESOURCE ids, all of
// one kind. Borrowed for the same reason ResourceRef's single one is.
struct ResourceList {
    ResourceKind kind = ResourceKind::Faction;
    std::vector<const ResourceInfo*> infos;
};

enum class LfgRole : std::uint8_t;
struct CraftDice {
    std::vector<int> values{};
};
struct LfgRoles {
    std::vector<LfgRole> roles{};
};

// A field that names something other than a creature, an item or a resource: a
// mentorship subject, a map, a settings option. ObjectRef stays as it is because
// nearly every event field IS a creature and the personal-event gate reads it;
// this is the general form for the rest.
struct SubjectRef {
    ObjectSubject subject;
};

// "interfacePriority: int (ENUM_UIBuffPriority)": one of the client's enum
// constants, by NAME. The number is whatever the run declared under that name
// -- the wall numbers them, a host may declare its own, and the docs never say
// -- so it is read from the state the event is delivered to rather than
// guessed here.
struct ConstantRef {
    QString name;
};

using EventValue =
    std::variant<std::monostate, // an absent field: the docs' "or nil"
                 bool, std::int64_t, double, Ascii, Wide, ObjectRef, ItemObjectRef, UniqueRef,
                 ObjectList, UniqueList, WidgetRef, ResourceRef, ResourceList, SubjectRef,
                 ConstantRef, RollResults, ValuedItem, LfgRoles, CraftDice>;

class EventPayload {
public:
    // Fields are pushed in the order they are set, which is the order the docs
    // list them -- it makes a payload readable next to its documentation.
    // `name` is borrowed and must outlive the payload: in practice every caller
    // passes a string literal, which is what the field names in the docs are.
    // A monostate value writes nothing: "or nil" fields are absent, not nil,
    // and a filter would not match a key that exists with a nil value anyway.
    EventPayload& set(const char* name, EventValue value) {
        fields_.emplace_back(name, std::move(value));
        return *this;
    }

    [[nodiscard]] const EventValue* field(std::string_view key) const {
        for (const auto& [name, value] : fields_)
            if (key == name)
                return &value;
        return nullptr;
    }

    // Which creature this event is about, when it is about one. Only the raiser
    // knows -- the field that names the subject is called `id` in one event,
    // `unitId` in the next and `objectId` in a third -- and the personal-event
    // gate needs it to decide whether the client would have sent this at all.
    EventPayload& about(CombatTarget unit) {
        subject_ = unit;
        return *this;
    }
    [[nodiscard]] std::optional<CombatTarget> subject() const { return subject_; }
    // Routing facts belong to the hit, even when its Lua header withholds a name
    // or a pet leaves the roster before its attribution is delivered.
    EventPayload& participants(std::optional<SlotId> source, std::optional<SlotId> sourceOwner,
                               std::optional<SlotId> targetOwner) {
        source_ = source;
        sourceOwner_ = sourceOwner;
        targetOwner_ = targetOwner;
        return *this;
    }
    [[nodiscard]] std::optional<SlotId> source() const { return source_; }
    [[nodiscard]] std::optional<SlotId> sourceOwner() const { return sourceOwner_; }
    [[nodiscard]] std::optional<SlotId> targetOwner() const { return targetOwner_; }

    // Some events' params ARE one value rather than a table with fields in it:
    // EVENT_MEDALS_SEARCH_RESULTS documents its "поля" as "table of MedalRankId
    // ... индексация начинается с 1" and gives no field name at all. push()
    // then emits that value alone. A payload like this carries no fields, so a
    // filtered handler cannot match it -- which is right: there is nothing to
    // filter ON.
    EventPayload& whole(EventValue value) {
        whole_ = std::move(value);
        return *this;
    }

    [[nodiscard]] bool empty() const { return fields_.empty() && !whole_.has_value(); }

    // Leaves exactly one table on `L`'s stack.
    void push(lua_State* L) const;

private:
    std::vector<std::pair<const char*, EventValue>> fields_;
    std::optional<EventValue> whole_;
    std::optional<CombatTarget> subject_;
    std::optional<SlotId> source_;
    std::optional<SlotId> sourceOwner_;
    std::optional<SlotId> targetOwner_;
};

} // namespace aoui::emu
