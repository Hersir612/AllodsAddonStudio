#include "io/text_diff.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include <QChar>
#include <QLatin1StringView>
#include <QString>
#include <QStringList>

namespace aoui::io {

namespace {

// Myers' greedy algorithm walks a diagonal per edit, so its cost is O((N+M)·D)
// in time and, the way the trace is kept here, O(D²) in memory. On two texts
// that share almost nothing D approaches N+M, and a pair of five-thousand-line
// files would then ask for a hundred megabytes to answer a question whose
// honest answer is "these are different files". The cap turns that case into
// DiffQuality::TooDifferent instead of into a swap storm.
constexpr int kMaxEdits = 2000;

// One step of the edit script, as the walk produces it (reversed).
struct Step {
    DiffLine::Kind kind;
    int leftIndex = 0;  // 0-based into `before`, for Context and Removed
    int rightIndex = 0; // 0-based into `after`, for Context and Added
};

// The shortest edit script between a[0..n) and b[0..m), or nothing when it
// would take more than kMaxEdits edits. Steps come out in forward order.
//
// `v` is Myers' furthest-reaching endpoint array indexed by diagonal k = x - y,
// biased by `off` so a negative diagonal is a valid subscript; `trace` keeps
// one copy of it per edit count, which is what makes the backtrack below
// possible without storing the whole edit graph.
[[nodiscard]] bool shortestEdit(const QStringList& a, const QStringList& b,
                                std::vector<Step>& out) {
    const int n = static_cast<int>(a.size());
    const int m = static_cast<int>(b.size());
    const int maxD = std::min(n + m, kMaxEdits);
    const int off = maxD + 1;
    std::vector<int> v(static_cast<std::size_t>(off) * 2 + 1, 0);
    std::vector<std::vector<int>> trace;
    trace.reserve(static_cast<std::size_t>(maxD) + 1);

    const auto at = [off](std::vector<int>& row, int k) -> int& {
        const int index = k + off; // k is in [-maxD, maxD] and off is maxD + 1: always in range
        return row.at(static_cast<std::size_t>(index));
    };

    int found = -1;
    for (int d = 0; d <= maxD && found < 0; ++d) {
        trace.push_back(v); // the state BEFORE this edit, which is what we walk back through
        for (int k = -d; k <= d; k += 2) {
            // Which of the two neighbouring diagonals we came from: down (an
            // insertion, keeping x) or right (a deletion, advancing x). The
            // edge cases pick the only reachable one.
            const bool down = k == -d || (k != d && at(v, k - 1) < at(v, k + 1));
            int x = down ? at(v, k + 1) : at(v, k - 1) + 1;
            int y = x - k;
            while (x < n && y < m && a.at(x) == b.at(y)) { // the free diagonal: equal lines
                ++x;
                ++y;
            }
            at(v, k) = x;
            if (x >= n && y >= m) {
                found = d;
                break;
            }
        }
    }
    if (found < 0)
        return false;

    // Backwards through the trace: at each edit count the same rule that chose
    // a predecessor above chooses it again, and the free diagonal between the
    // predecessor and here is a run of context lines.
    out.clear();
    int x = n;
    int y = m;
    for (int d = found; d > 0; --d) {
        std::vector<int>& row = trace.at(static_cast<std::size_t>(d));
        const int k = x - y;
        const bool down = k == -d || (k != d && at(row, k - 1) < at(row, k + 1));
        const int prevK = down ? k + 1 : k - 1;
        const int prevX = at(row, prevK);
        const int prevY = prevX - prevK;
        while (x > prevX && y > prevY) {
            --x;
            --y;
            out.push_back({.kind = DiffLine::Kind::Context, .leftIndex = x, .rightIndex = y});
        }
        if (down) {
            --y;
            out.push_back({.kind = DiffLine::Kind::Added, .leftIndex = x, .rightIndex = y});
        } else {
            --x;
            out.push_back({.kind = DiffLine::Kind::Removed, .leftIndex = x, .rightIndex = y});
        }
    }
    while (x > 0 && y > 0) { // the common prefix the first edit never reached
        --x;
        --y;
        out.push_back({.kind = DiffLine::Kind::Context, .leftIndex = x, .rightIndex = y});
    }
    std::ranges::reverse(out);
    return true;
}

// The steps that spell "throw the left away and put the right there": what a
// pair of texts too far apart to align honestly reduces to.
[[nodiscard]] std::vector<Step> wholesaleReplacement(int n, int m) {
    std::vector<Step> steps;
    steps.reserve(static_cast<std::size_t>(n) + static_cast<std::size_t>(m));
    for (int i = 0; i < n; ++i)
        steps.push_back({.kind = DiffLine::Kind::Removed, .leftIndex = i, .rightIndex = 0});
    for (int j = 0; j < m; ++j)
        steps.push_back({.kind = DiffLine::Kind::Added, .leftIndex = n, .rightIndex = j});
    return steps;
}

// The steps, grouped into hunks: every run of changes plus `context` unchanged
// lines on each side of it, with runs that would overlap merged into one (two
// hunks sharing a context line read as one change, and printing it twice is
// how a diff stops being readable).
[[nodiscard]] std::vector<DiffHunk> group(const std::vector<Step>& steps, const QStringList& before,
                                          const QStringList& after, int context) {
    std::vector<DiffHunk> hunks;
    const auto count = static_cast<std::size_t>(steps.size());
    std::size_t at = 0;
    while (at < count) {
        if (steps.at(at).kind == DiffLine::Kind::Context) {
            ++at;
            continue;
        }
        // The run of changes, extended over any gap of context shorter than
        // twice the margin -- that is exactly the gap two hunks would share.
        std::size_t first = at;
        std::size_t last = at;
        for (std::size_t probe = at; probe < count;) {
            if (steps.at(probe).kind != DiffLine::Kind::Context) {
                last = probe;
                ++probe;
                continue;
            }
            std::size_t run = probe;
            while (run < count && steps.at(run).kind == DiffLine::Kind::Context)
                ++run;
            const bool joins =
                run < count && (run - probe) <= static_cast<std::size_t>(context) * 2;
            if (!joins)
                break;
            probe = run;
        }
        const auto margin = static_cast<std::size_t>(context);
        first = first > margin ? first - margin : 0;
        last = std::min(count - 1, last + margin);

        DiffHunk hunk;
        for (std::size_t i = first; i <= last; ++i) {
            const Step& step = steps.at(i);
            DiffLine line;
            line.kind = step.kind;
            switch (step.kind) {
            case DiffLine::Kind::Context:
                line.leftLine = step.leftIndex + 1;
                line.rightLine = step.rightIndex + 1;
                line.text = before.at(step.leftIndex);
                ++hunk.leftCount;
                ++hunk.rightCount;
                break;
            case DiffLine::Kind::Removed:
                line.leftLine = step.leftIndex + 1;
                line.text = before.at(step.leftIndex);
                ++hunk.leftCount;
                break;
            case DiffLine::Kind::Added:
                line.rightLine = step.rightIndex + 1;
                line.text = after.at(step.rightIndex);
                ++hunk.rightCount;
                break;
            }
            if (hunk.lines.empty()) {
                // The "@@" start of each side. A hunk that contributes nothing
                // to a side starts AFTER the line it follows, which is what the
                // step's index already holds.
                hunk.leftStart =
                    step.kind == DiffLine::Kind::Added ? step.leftIndex : step.leftIndex + 1;
                hunk.rightStart =
                    step.kind == DiffLine::Kind::Removed ? step.rightIndex : step.rightIndex + 1;
            }
            hunk.lines.push_back(std::move(line));
        }
        hunks.push_back(std::move(hunk));
        at = last + 1;
    }
    return hunks;
}

} // namespace

TextDiff diffLines(const QStringList& before, const QStringList& after, int context) {
    TextDiff diff;
    if (before == after)
        return diff;
    context = std::max(0, context);

    std::vector<Step> steps;
    if (!shortestEdit(before, after, steps)) {
        diff.quality = DiffQuality::TooDifferent;
        steps =
            wholesaleReplacement(static_cast<int>(before.size()), static_cast<int>(after.size()));
    }
    for (const Step& step : steps) {
        diff.stats.added += step.kind == DiffLine::Kind::Added ? 1 : 0;
        diff.stats.removed += step.kind == DiffLine::Kind::Removed ? 1 : 0;
    }
    diff.hunks = group(steps, before, after, context);
    return diff;
}

TextDiff diffText(const QString& before, const QString& after, int context) {
    // Line endings are a property of the file, not of the change: a buffer the
    // editor normalized to LF must not read as a rewrite of the CRLF file it
    // came from (io::readLuaText normalizes on the way in for the same reason).
    const auto split = [](const QString& text) {
        QStringList lines = text.split(QChar(u'\n'));
        for (QString& line : lines)
            if (line.endsWith(QChar(u'\r')))
                line.chop(1);
        // A text ending in a newline has no empty last line to compare -- every
        // differ drops it, and keeping it would report a phantom change against
        // a text that happens to end without one.
        if (!lines.isEmpty() && lines.back().isEmpty())
            lines.removeLast();
        return lines;
    };
    return diffLines(split(before), split(after), context);
}

QString toUnifiedText(const TextDiff& diff, const QString& leftName, const QString& rightName) {
    if (diff.hunks.empty())
        return {};
    QString out;
    out += QStringLiteral("--- a/%1\n+++ b/%2\n").arg(leftName, rightName);
    for (const DiffHunk& hunk : diff.hunks) {
        out += QStringLiteral("@@ -%1,%2 +%3,%4 @@\n")
                   .arg(hunk.leftStart)
                   .arg(hunk.leftCount)
                   .arg(hunk.rightStart)
                   .arg(hunk.rightCount);
        for (const DiffLine& line : hunk.lines) {
            switch (line.kind) {
            case DiffLine::Kind::Context:
                out += QLatin1StringView(" ");
                break;
            case DiffLine::Kind::Added:
                out += QLatin1StringView("+");
                break;
            case DiffLine::Kind::Removed:
                out += QLatin1StringView("-");
                break;
            }
            out += line.text;
            out += QChar(u'\n');
        }
    }
    return out;
}

} // namespace aoui::io
