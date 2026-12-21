#pragma once

#include <Qt>

// What the EmulatorPanel*.cpp translation units share: the item-data roles of
// the dock's lists. One numbered sequence and one place for it -- a role is a
// number a row is asked by, and two lists that share rows (the stack opens a
// script the way a profile row does) must agree on it.
namespace aoui::app {

inline constexpr int kReactionIndexRole = Qt::UserRole + 1;
// Where a profile row points, when it points anywhere: a script's path and the
// line its function was defined on.
inline constexpr int kProfilePathRole = Qt::UserRole + 2;
inline constexpr int kProfileLineRole = Qt::UserRole + 3;
// Which frame of the stopped stack a row stands for.
inline constexpr int kFrameIndexRole = Qt::UserRole + 4;
// The handle the debugger handed out for a table (emu::Variable::ref), and
// whether its children have been read already. The second one is not a
// convenience: every read mints a fresh registry reference, so filling the same
// row twice grows the run's reference table for nothing.
inline constexpr int kVarRefRole = Qt::UserRole + 5;
inline constexpr int kVarFilledRole = Qt::UserRole + 6;
// Which of the session's armed breakpoints a row of the list stands for.
inline constexpr int kBreakIndexRole = Qt::UserRole + 7;
// A value row remembers what it was rendered from, so a change of display
// format can re-render it without another trip into the run.
inline constexpr int kVarNumberRole = Qt::UserRole + 8;
inline constexpr int kVarBytesRole = Qt::UserRole + 9;
inline constexpr int kVarTypeRole = Qt::UserRole + 10;
inline constexpr int kVarRawRole = Qt::UserRole + 11;
// A profile row that stands for a Lua function (and so has callers and
// callees) rather than a handler or an API name.
inline constexpr int kProfileFunctionRole = Qt::UserRole + 12;
// What a row IS, for the note somebody left on it (profile_notes.h). Absent on
// the group headings, which are not a place work happened.
inline constexpr int kProfileNoteKeyRole = Qt::UserRole + 13;

} // namespace aoui::app
