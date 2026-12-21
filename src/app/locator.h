#pragma once

// The locator engine: filters turn a typed query into ranked, highlighted
// entries (fuzzy camel/snake matching via the vendored Qt Creator
// FuzzyMatcher). Header-only and UI-free so tests can drive it directly;
// LocatorPopup owns the widgets. Modeled on Qt Creator's locator: prefix
// routing ("f name" scopes to one filter), four rank buckets instead of a
// numeric score, all-lowercase queries match case-insensitively.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

#include <QList>
#include <QRegularExpression>
#include <QString>

#include <fuzzymatcher.h>

namespace aoui::app {

// One run of matched characters in an entry's name: where it starts and how
// many. A run is one thing; the matcher this comes from hands back starts and
// lengths as two lists that have to stay the same length, and that shape stops
// at the line that reads it.
struct MatchRun {
    int start = 0;
    int length = 0;
    [[nodiscard]] friend constexpr bool operator==(const MatchRun&, const MatchRun&) = default;
};

// One result row. `accept` runs the entry's action (Enter); `keepOpen`
// entries re-query instead of closing the popup (the filter directory).
struct LocatorEntry {
    // Sort buckets, best first (Qt Creator's MatchLevel scheme).
    enum class Rank : std::uint8_t { Prefix = 0, Contains = 1, AtStart = 2, Fuzzy = 3 };

    QString display{};
    QString extra{};
    std::function<void()> accept{};
    QList<MatchRun> highlights{};
    Rank rank = Rank::Fuzzy;
    bool keepOpen = false;
};

// A locator scope: a prefix ("f"), a human name and a candidate provider.
// Candidates are fetched once per query and matched against the needle here.
class LocatorFilter {
public:
    struct Candidate {
        QString display;
        QString extra;
        std::function<void()> accept;
    };
    using Provider = std::function<QList<Candidate>()>;

    // Whether the scope also runs on prefix-less queries.
    enum class DefaultScope : std::uint8_t { OptIn, Included };

    LocatorFilter(QString prefix, QString displayName, DefaultScope scope,
                  Provider provider)
        : prefix_(std::move(prefix)), displayName_(std::move(displayName)),
          includedByDefault_(scope == DefaultScope::Included),
          provider_(std::move(provider)) {}
    virtual ~LocatorFilter() = default;

    // Polymorphic base held by pointer (C.67): copying would slice.
    LocatorFilter(const LocatorFilter&) = delete("polymorphic base: a copy would slice");
    LocatorFilter& operator=(const LocatorFilter&) = delete("polymorphic base: a copy would slice");
    LocatorFilter(LocatorFilter&&) = delete("polymorphic base: a copy would slice");
    LocatorFilter& operator=(LocatorFilter&&) = delete("polymorphic base: a copy would slice");

    [[nodiscard]] const QString& prefix() const { return prefix_; }
    [[nodiscard]] const QString& displayName() const { return displayName_; }
    [[nodiscard]] bool includedByDefault() const { return includedByDefault_; }

    // Per-filter result cap: keeps one huge scope from drowning the others.
    static constexpr int kMaxResults = 200;

    [[nodiscard]] virtual QList<LocatorEntry> match(const QString& needle) const {
        const QList<Candidate> candidates = provider_ ? provider_() : QList<Candidate>();
        if (needle.isEmpty()) {
            // Bare prefix: list the whole scope in provider order.
            QList<LocatorEntry> all;
            for (const Candidate& c : candidates) {
                all.push_back({.display = c.display,
                               .extra = c.extra,
                               .accept = c.accept,
                               .rank = LocatorEntry::Rank::Prefix});
                if (all.size() >= kMaxResults)
                    break;
            }
            return all;
        }

        // Typing any uppercase letter opts into case-sensitive matching.
        const bool hasUpper =
            std::ranges::any_of(needle, [](QChar c) { return c.isUpper(); });
        const QRegularExpression re = FuzzyMatcher::createRegExp(
            needle,
            hasUpper ? FuzzyMatcher::CaseSensitivity::CaseSensitive
                     : FuzzyMatcher::CaseSensitivity::CaseInsensitive,
            /*multiWord=*/true);
        if (!re.isValid())
            return {};

        QList<LocatorEntry> out;
        for (const Candidate& c : candidates) {
            std::optional<LocatorEntry> entry = matchCandidate(c, re, needle);
            if (!entry)
                continue;
            out.push_back(std::move(*entry));
            if (out.size() >= kMaxResults)
                break;
        }
        return out;
    }

private:
    [[nodiscard]] static std::optional<LocatorEntry>
    matchCandidate(const Candidate& c, const QRegularExpression& re, const QString& needle) {
        const QRegularExpressionMatch m = re.match(c.display);
        const bool inDisplay = m.hasMatch();
        if (!inDisplay) {
            // Fall back to the secondary column (menu path, file dir); those
            // matches rank last and carry no highlight.
            if (!re.match(c.extra).hasMatch())
                return std::nullopt;
            return LocatorEntry{.display = c.display,
                                .extra = c.extra,
                                .accept = c.accept,
                                .rank = LocatorEntry::Rank::Fuzzy};
        }

        LocatorEntry entry{.display = c.display, .extra = c.extra, .accept = c.accept};
        const auto runs = FuzzyMatcher::highlightingPositions(m);
        for (const auto& [start, length] : std::views::zip(runs.starts, runs.lengths))
            entry.highlights.push_back({.start = start, .length = length});

        if (c.display.startsWith(needle, Qt::CaseInsensitive))
            entry.rank = LocatorEntry::Rank::Prefix;
        else if (c.display.contains(needle, Qt::CaseInsensitive))
            entry.rank = LocatorEntry::Rank::Contains;
        else if (!runs.starts.isEmpty() && runs.starts.first() == 0)
            entry.rank = LocatorEntry::Rank::AtStart;
        else
            entry.rank = LocatorEntry::Rank::Fuzzy;
        return entry;
    }

    QString prefix_;
    QString displayName_;
    bool includedByDefault_ = true;
    Provider provider_;
};

// Split an input into (filters to run, needle): a first token equal to some
// filter's prefix scopes the query ("f name", or a bare "f " listing the
// whole scope); otherwise every included-by-default filter runs on the whole
// input. The trailing space matters — "f" alone is a needle, "f " a scope —
// so only leading whitespace is stripped before the prefix check.
struct LocatorQuery {
    std::vector<const LocatorFilter*> filters;
    QString needle;
    bool scoped = false; // a prefix routed the query to one scope
};

[[nodiscard]] inline LocatorQuery
parseLocatorInput(std::span<const std::unique_ptr<LocatorFilter>> filters, const QString& input) {
    qsizetype begin = 0;
    while (begin < input.size() && input.at(begin).isSpace())
        ++begin;
    const qsizetype space = input.indexOf(QChar::Space, begin);
    if (space > begin) {
        const QString head = input.mid(begin, space - begin);
        LocatorQuery scoped;
        for (const auto& f : filters)
            if (!f->prefix().isEmpty() && f->prefix() == head)
                scoped.filters.push_back(f.get());
        if (!scoped.filters.empty()) {
            scoped.needle = input.mid(space + 1).trimmed();
            scoped.scoped = true;
            return scoped;
        }
    }
    LocatorQuery all;
    for (const auto& f : filters)
        if (f->includedByDefault())
            all.filters.push_back(f.get());
    all.needle = input.mid(begin).trimmed();
    return all;
}

// Run the query over its filters and merge: stable-sorted by rank bucket, so
// provider order (e.g. MRU-first commands) survives inside a bucket.
[[nodiscard]] inline QList<LocatorEntry>
runLocatorQuery(std::span<const std::unique_ptr<LocatorFilter>> filters, const QString& input) {
    const LocatorQuery query = parseLocatorInput(filters, input);
    if (query.needle.isEmpty() && !query.scoped)
        return {}; // bare input lists the filter directory (popup-level)

    QList<LocatorEntry> merged;
    for (const LocatorFilter* f : query.filters)
        merged.append(f->match(query.needle));
    std::ranges::stable_sort(merged, {}, &LocatorEntry::rank);
    return merged;
}

} // namespace aoui::app
