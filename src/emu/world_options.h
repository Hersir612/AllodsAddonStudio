#pragma once

// The client's settings screen: pages of groups of blocks of options.
//
// Its own domain because it owns a small state machine nothing else here has.
// Every option carries THREE values -- the one the player is editing (current),
// the one in force (base) and the one it shipped with (default) -- plus a
// preview flag on top of them; Apply, Cancel, ResetToDefault, Preview,
// CancelPreview and Update each move a different subset of those. A single
// "value" would collapse five of those six writers into the same no-op.
//
// The tree is FLATTENED into four lists with parent links, so that an id is one
// index into one list rather than a path through four. That is what lets the
// ObjectId behind it be the same (which list, which entry) pair the social,
// service and catalogue lists already use.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QString>

#include "emu/indexing.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

// "dataType: number( enum )", in the order the card lists them.
enum class OptionData : std::uint8_t { Fixed, Boolean, Discrete, DiscreteFloat, Action };

inline constexpr std::array<const char*, 5> kOptionDataNames{
    "UI_OPTION_DATA_FIXED", "UI_OPTION_DATA_BOOLEAN", "UI_OPTION_DATA_DISCRETE",
    "UI_OPTION_DATA_DISCRETE_FLOAT", "UI_OPTION_DATA_ACTION"};
static_assert(reflect::namesCoverEnum<OptionData>(kOptionDataNames), "one name per enumerator");

// "viewType: number (enum)", likewise.
enum class OptionView : std::uint8_t { Label, Checkbox, Radio, Slider, List, PushButton };

inline constexpr std::array<const char*, 6> kOptionViewNames{
    "UI_OPTION_VIEW_LABEL",  "UI_OPTION_VIEW_CHECKBOX", "UI_OPTION_VIEW_RADIO",
    "UI_OPTION_VIEW_SLIDER", "UI_OPTION_VIEW_LIST",     "UI_OPTION_VIEW_PUSH_BUTTON"};
static_assert(reflect::namesCoverEnum<OptionView>(kOptionViewNames), "one name per enumerator");

// Which level of the tree an id names. A collection is a page, a group or a
// block -- the three GetCollectionInfo answers for -- and an option is the leaf
// GetOptionInfo answers for. Four levels rather than two, because GetGroupIds
// takes a PAGE, and answering it for a block would be answering a question
// nobody asked.
enum class OptionLevel : std::uint8_t { Page, Group, Block, Option };

// One entry of an option's value range: "описание и данные для всех элементов
// диапазона значений опции".
struct FixtureOptionValue {
    QString name;
    QString description;
    QString stringValue; // "если используются символьные константы"
    double floatValue = 0.0;
};

struct FixtureOption {
    QString sysCustomId;   // what GetOptionByCustomId finds it by
    QString sysCustomType; // what GetOptionsByCustomType groups it by
    QString name;
    QString description;
    QString useAttemptWarning;
    QString minName;
    QString minDescription;
    QString maxName;
    QString maxDescription;
    OptionData data = OptionData::Discrete;
    OptionView view = OptionView::List;
    bool enabled = true;
    bool needPreview = false;
    bool restartToApply = false;
    // "значение (индекс) по умолчанию", and "значение (индекс) опции, которое
    // используется в текущий момент (исключая превью)". The value the player is
    // editing starts equal to the base one; only a writer separates them.
    int defaultIndex = 0;
    int baseIndex = 0;
    // "диапазон значений опции [0..valueCount - 1] для случая, когда не
    // используется таблица values (пуста)". Ignored when there are values, so
    // the two can never disagree about how many there are.
    int valueCount = 0;
    std::vector<FixtureOptionValue> values;
};

// A page, a group or a block. One type for the three, because the card gives
// them one record with one set of fields, and three near-identical structs
// would be three places for that record to drift.
struct FixtureOptionCollection {
    QString sysCustomType;
    QString name;
    QString description;
    bool enabled = true;
    bool needPreview = false;
    // Indices into the list of the level below: groups for a page, blocks for a
    // group, options for a block.
    std::vector<std::size_t> children;
};

// The settings screen of one run.
class OptionWorld {
public:
    // What a run has done to an option, on top of what the fixture said.
    struct State {
        int currentIndex = 0;
        int baseIndex = 0;
        bool preview = false;
        std::optional<int> pendingAction{};
        std::optional<int> lastAppliedAction{};
    };

    OptionWorld() = default;
    OptionWorld(std::vector<FixtureOptionCollection> pages,
                std::vector<FixtureOptionCollection> groups,
                std::vector<FixtureOptionCollection> blocks, std::vector<FixtureOption> options);

    [[nodiscard]] const std::vector<FixtureOptionCollection>& pages() const { return pages_; }
    [[nodiscard]] const std::vector<FixtureOption>& options() const { return options_; }

    // The collections of one level, so a reader can walk the level it was asked
    // about without knowing which member holds it.
    [[nodiscard]] const std::vector<FixtureOptionCollection>* level(OptionLevel which) const;
    [[nodiscard]] const FixtureOptionCollection* collection(OptionLevel which,
                                                            std::size_t entry) const;
    [[nodiscard]] const FixtureOption* option(std::size_t entry) const {
        return atOrNull(options_, entry);
    }
    [[nodiscard]] const State* state(std::size_t entry) const {
        return atOrNull(states_, entry);
    }

    // Every option under a collection -- or the option itself, when that is what
    // the id names. What each of the five writers that take "опция или
    // коллекция" acts on.
    [[nodiscard]] std::vector<std::size_t> reach(OptionLevel which, std::size_t entry) const;

    [[nodiscard]] std::optional<std::size_t> byCustomId(const QString& sysCustomId) const;
    [[nodiscard]] std::vector<std::size_t> byCustomType(const QString& sysCustomType) const;

    // How many values an option offers: the table when it has one, valueCount
    // otherwise. Zero for the kinds with no range at all.
    [[nodiscard]] static int rangeOf(const FixtureOption& option);

    // Accepts an edit (even the same index, so Apply can commit a pending one)
    // or stages an action until Apply. Refused for an index outside the
    // option's range and for an option nothing can edit -- a refusal rather
    // than a silent clamp, because an addon reads the value straight back and a
    // clamp would look like a value it never asked for.
    [[nodiscard]] bool setCurrent(std::size_t entry, int index);

    // The three writers that MOVE values. Each answers which options it actually
    // changed, so the caller announces exactly those: "everything under this
    // page" is usually nothing at all.
    [[nodiscard]] std::vector<std::size_t> apply(OptionLevel which, std::size_t entry);
    [[nodiscard]] std::vector<std::size_t> cancel(OptionLevel which, std::size_t entry);
    [[nodiscard]] std::vector<std::size_t> resetToDefault(OptionLevel which, std::size_t entry);

    // And the one that only moves the preview flag.
    enum class Previewing : std::uint8_t { Off, On };
    void preview(OptionLevel which, std::size_t entry, Previewing state);

    // "Обновляет значения всех опций по актуальной информации из системы.
    // Сбрасывает все текущие изменения." The live base is the last applied
    // value; the fixture only supplies its initial value.
    void update();

    // Whether anything under a collection is being previewed, which is what
    // GetCollectionInfo reports as isPreview.
    [[nodiscard]] bool isPreviewing(OptionLevel which, std::size_t entry) const;

private:
    // The state of `entry` for the writers above, or null when no option is
    // filed there. Private on purpose: an addon reads a state, only the world
    // moves one.
    [[nodiscard]] State* mutableState(std::size_t entry) {
        const auto* leaf = option(entry);
        return leaf != nullptr && leaf->enabled ? atOrNull(states_, entry) : nullptr;
    }

    std::vector<FixtureOptionCollection> pages_;
    std::vector<FixtureOptionCollection> groups_;
    std::vector<FixtureOptionCollection> blocks_;
    std::vector<FixtureOption> options_;
    std::vector<State> states_;
};

} // namespace aoui::emu
