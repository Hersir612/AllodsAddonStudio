#pragma once

#include <cstdint>
#include <expected>
#include <vector>

#include <QString>

#include "emu/addon_runtime.h"
#include "emu/input_journal.h"

// What a replay is set up with.
//
// A journal's header says what the recorded run was started with -- the world
// it stood in, the window it began in, the CoreScripts folder it was given --
// because «replaying into a differently configured runtime would answer a
// different question than the one recorded» (input_journal.h). The header used
// to be written and never read: both the CLI and the dock replayed into
// whatever the replaying side happened to be configured with, and a journal of
// a raid replayed into the default world as a DIFFERENT run that looked like
// the same one. This is the one place both sides read it.
namespace aoui::emu {

// Who said it: the journal, or the caller explicitly (a flag on the command line).
enum class Given : std::uint8_t { ByJournal, ByCaller };

struct ReplayGiven {
    // A world the caller named. It must BE the journal's world: a replay in a
    // different world is not a replay, so a mismatch is refused, not preferred.
    Given fixture = Given::ByJournal;
    // A CoreScripts folder the caller named. It wins: the folder is a path on
    // the recording machine, and the caller knows where they live on this one.
    Given common = Given::ByJournal;
};

// Sets `options` up as the header says the recorded run was: its world (the
// built-in one when the header carries none), its starting window, its
// CoreScripts folder when that folder exists here. Answers what is worth
// telling the person (a folder this machine does not have, and what was used
// instead), or why the replay could not be of the same run -- a world the
// header carries but that does not read, a window size no window can have, a
// world the caller named that is not the journal's.
[[nodiscard]] std::expected<std::vector<QString>, QString>
applyJournalHeader(const InputJournal::Header& header, RunOptions& options, ReplayGiven given = {});

} // namespace aoui::emu
