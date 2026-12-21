#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QStringView>

// What a line of output IS, and which lines a filter lets through.
//
// Every block of the output document carries a packed state word (its level
// and its category) in QTextBlock::userState, so filtering by "only errors"
// or "only what the addon said" never parses prose -- the same reason
// emu::LogLine travels with a Kind beside its text. The filter itself is Qt
// Creator's output-pane filter: a pattern (plain or regular expression, with
// or without case), optionally inverted, with grep's -B/-A context lines
// around every match.
//
// moc reads this header through OutputPane.h and loses its place in the
// namespaces somewhere in the templates below; it has no use for any of it.
#ifndef Q_MOC_RUN

namespace aoui::app::output {

enum class Level : std::uint8_t { Info, Warning, Error };

enum class Category : std::uint8_t {
    Editor,   // the editor about its own work: loads, saves, imports, validation
    Emulator, // the emulator about the run: stand-ins, gaps, the client's interface
    Addon,    // what the addon itself said through common.Log*
    Tools,    // external tools' output
    Plugins,  // what the editor's Lua extensions said, and what they got wrong
};
constexpr int kCategoryCount = 5;

[[nodiscard]] constexpr unsigned categoryBit(Category category) {
    return 1U << std::to_underlying(category);
}
constexpr unsigned kAllCategories = (1U << static_cast<unsigned>(kCategoryCount)) - 1U;

// The packed block state. QTextBlock::userState() is -1 until set, and every
// packed value is >= 0, so an unset block is told apart from any real one.
struct BlockState {
    Level level = Level::Info;
    Category category = Category::Editor;
};

[[nodiscard]] constexpr int packState(BlockState state) {
    constexpr unsigned kLevelBits = 2;
    return static_cast<int>(
        (static_cast<unsigned>(std::to_underlying(state.category)) << kLevelBits) |
        static_cast<unsigned>(std::to_underlying(state.level)));
}

[[nodiscard]] constexpr std::optional<BlockState> unpackState(int packed) {
    constexpr unsigned kLevelMask = 0b11;
    constexpr unsigned kLevelBits = 2;
    if (packed < 0)
        return std::nullopt;
    const auto bits = static_cast<unsigned>(packed);
    const int level = static_cast<int>(bits & kLevelMask);
    const int category = static_cast<int>(bits >> kLevelBits);
    if (std::cmp_greater(level, std::to_underlying(Level::Error)) || category >= kCategoryCount)
        return std::nullopt;
    return BlockState{.level = static_cast<Level>(level), .category = static_cast<Category>(category)};
}

struct FilterSpec {
    QString pattern;
    bool regex = false;
    bool caseSensitive = false;
    bool inverted = false; // show the lines that do NOT match
    int before = 0;        // context lines above a match
    int after = 0;         // context lines below a match
    unsigned categories = kAllCategories;

    [[nodiscard]] bool operator==(const FilterSpec&) const = default;
};

// A compiled filter. An invalid regular expression is refused with its
// message so the field can turn red, instead of a filter that silently
// matches nothing.
class Filter {
public:
    [[nodiscard]] static std::expected<Filter, QString> compile(FilterSpec spec) {
        Filter filter;
        if (spec.regex && !spec.pattern.isEmpty()) {
            QRegularExpression re(spec.pattern, spec.caseSensitive
                                                    ? QRegularExpression::NoPatternOption
                                                    : QRegularExpression::CaseInsensitiveOption);
            if (!re.isValid())
                return std::unexpected(re.errorString());
            filter.m_regex = std::move(re);
        }
        filter.m_spec = std::move(spec);
        return filter;
    }

    [[nodiscard]] const FilterSpec& spec() const { return m_spec; }

    // Nothing to filter by: every line shows, whatever the inversion says.
    [[nodiscard]] bool isPassThrough() const {
        return m_spec.pattern.isEmpty() && m_spec.categories == kAllCategories;
    }

    // The pattern alone, before inversion.
    [[nodiscard]] bool textMatches(QStringView text) const {
        if (m_spec.pattern.isEmpty())
            return true;
        if (m_regex)
            return m_regex->matchView(text).hasMatch();
        return text.contains(m_spec.pattern,
                             m_spec.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
    }

    [[nodiscard]] bool categoryShown(int packedState) const {
        const std::optional<BlockState> state = unpackState(packedState);
        // A block nobody stamped (there are none, but a document is untrusted
        // input to a filter) shows rather than vanishes.
        return !state || (m_spec.categories & categoryBit(state->category)) != 0U;
    }

    // Does the line pass on its own merits: category shown, and the pattern
    // (inverted or not) agrees.
    [[nodiscard]] bool passes(QStringView text, int packedState) const {
        if (!categoryShown(packedState))
            return false;
        if (m_spec.pattern.isEmpty())
            return true;
        return textMatches(text) != m_spec.inverted;
    }

private:
    FilterSpec m_spec;
    std::optional<QRegularExpression> m_regex;
};

// Visibility of every line under a filter, context included: a line shows
// when it passes on its own, or lies within `before` lines above / `after`
// lines below one that does. A line whose category is hidden never shows,
// not even as context -- the user switched that voice off.
[[nodiscard]] inline std::vector<bool> visibleLines(const Filter& filter,
                                                    std::span<const QString> texts,
                                                    std::span<const int> states) {
    const std::size_t count = std::min(texts.size(), states.size());
    std::vector<bool> visible(count, false);
    const FilterSpec& spec = filter.spec();
    const auto before = static_cast<std::size_t>(std::max(0, spec.before));
    const auto after = static_cast<std::size_t>(std::max(0, spec.after));
    for (std::size_t i = 0; i < count; ++i) {
        if (!filter.passes(texts.at(i), states.at(i)))
            continue;
        const std::size_t from = i >= before ? i - before : 0;
        const std::size_t to = std::min(count - 1, i + after);
        for (std::size_t j = from; j <= to; ++j)
            if (filter.categoryShown(states.at(j)))
                visible.at(j) = true;
    }
    return visible;
}

} // namespace aoui::app::output

#endif // Q_MOC_RUN
