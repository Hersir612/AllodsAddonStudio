#pragma once

#include <cstdint>
#include <vector>

#include <QString>
#include <QStringList>

// Two versions of one text, line by line.
//
// The editor grew three questions with the same answer and no way to ask it:
// "what exactly would I lose by discarding this buffer" (the unsaved-changes
// dialog), "what did the tool that just rewrote my file on disk change" (the
// reload bar's Diff, a debt the output milestone left open) and "what is in
// this draft that is not in the file" (autosave recovery). All three are a
// line diff of two strings, so there is one here rather than three.
//
// This is NOT the XDB graph diff (model/graph_diff.h). That one compares two
// object graphs field by field and is the right tool for "how do these two
// addons differ"; this one compares text, and knows nothing about what the text
// holds.
namespace aoui::io {

// One line of the comparison. A context line carries both numbers, an added
// line only the right one, a removed line only the left one -- which is what a
// gutter has to print, and computing it while walking the edit script is
// cheaper (and less wrong) than counting it again later.
struct DiffLine {
    enum class Kind : std::uint8_t { Context, Added, Removed };
    Kind kind = Kind::Context;
    int leftLine = 0;  // 1-based line in `before`, 0 when the line was added
    int rightLine = 0; // 1-based line in `after`, 0 when the line was removed
    QString text;
};

// A run of changes with unchanged lines around it, addressed the way a unified
// diff's "@@" header addresses one: 1-based starts and the counts each side
// contributes. A count of 0 means the hunk adds to (or removes from) an empty
// side, and then the start is the line it comes after -- the same convention
// `diff -u` uses, so a header printed from these fields reads correctly.
struct DiffHunk {
    int leftStart = 0;
    int leftCount = 0;
    int rightStart = 0;
    int rightCount = 0;
    std::vector<DiffLine> lines;
};

// How much moved, for a one-line summary ("+12 −3").
struct DiffStats {
    int added = 0;
    int removed = 0;
    [[nodiscard]] bool any() const { return added != 0 || removed != 0; }
};

// Why a comparison came out the way it did. `Exact` is the diff; `TooDifferent`
// means the two texts are far enough apart that finding the smallest edit
// script would have cost more than the answer is worth, and the differing
// middle is reported as one wholesale replacement. Saying so is the point: a
// caller that prints "12 lines changed" must not print it when the real answer
// is "this file is not that file".
enum class DiffQuality : std::uint8_t { Exact, TooDifferent };

struct TextDiff {
    std::vector<DiffHunk> hunks;
    DiffStats stats;
    DiffQuality quality = DiffQuality::Exact;
    [[nodiscard]] bool identical() const { return hunks.empty(); }
};

// The comparison, with `context` unchanged lines kept around each run of
// changes. Identical inputs produce no hunks at all (not one empty one).
[[nodiscard]] TextDiff diffLines(const QStringList& before, const QStringList& after,
                                 int context = 3);

// The same over whole texts, split on '\n' with a trailing '\r' dropped, so a
// CRLF file and the editor's LF buffer do not read as a whole-file rewrite.
[[nodiscard]] TextDiff diffText(const QString& before, const QString& after, int context = 3);

// The hunks as unified-diff text, "--- a/`leftName`" / "+++ b/`rightName`" and
// an "@@" header per hunk. For the clipboard, the log, and the suites -- one
// spelling of a diff that a person can paste into anything that reads diffs.
[[nodiscard]] QString toUnifiedText(const TextDiff& diff, const QString& leftName,
                                    const QString& rightName);

} // namespace aoui::io
