#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <QByteArray>
#include <QLatin1StringView>
#include <QStringView>

namespace ads {
class CDockManager;
class CDockWidget;
} // namespace ads

// The window remembers a layout per job, not one for the whole session.
//
// Editing an addon, watching it run, standing at a breakpoint and reading a
// profile each want a different half of the panels, and arranging them by hand
// four times a session is the work Qt Creator's modes take away. A perspective
// is one saved dock layout with a name; switching captures where the user left
// the outgoing one first, so an arrangement made once is the arrangement that
// comes back -- these are the user's layouts after the first switch, not ours.
//
// The names are Latin and never translated: a layout saved under the Russian
// UI has to reopen under the English one, and ADS stores a perspective by its
// name (the same trap three docks fell into when their object name came from
// their translated title).
namespace aoui::app {

enum class Perspective : std::uint8_t { Editing, Running, Stopped, Profile };

inline constexpr std::array kPerspectives{Perspective::Editing, Perspective::Running,
                                          Perspective::Stopped, Perspective::Profile};

// The name the layout lives under, in ADS and in the config file.
[[nodiscard]] QLatin1StringView perspectiveKey(Perspective which) noexcept;

// The reverse, for a config file written by any version: an unknown name is
// no perspective at all rather than a guess.
[[nodiscard]] std::optional<Perspective> perspectiveFromKey(QStringView key) noexcept;

// What the run is doing, as far as the layout cares -- the emulator's four
// states seen through the two questions a layout asks: is anything running,
// and is it standing still waiting to be looked at.
enum class RunPhase : std::uint8_t { Idle, Live, AtBreakpoint };

// Whether the session has numbers to show, once a run is over.
enum class HaveProfile : std::uint8_t { No, Yes };

// The perspective a run in this phase calls for. A finished run goes to the
// profile when there is one to read and back to editing when there is not --
// nobody wants an empty table where the canvas was.
[[nodiscard]] Perspective perspectiveForPhase(RunPhase phase, HaveProfile profile) noexcept;

// The panels a perspective opens on, in raise order: the last one named in an
// area is the tab that ends up current there.
struct PerspectiveSeed {
    Perspective which;
    std::vector<ads::CDockWidget*> visible;
};

// Build the perspectives the manager has not got, each starting from
// `factoryState` (the layout captured before any restore) with its own panels
// shown through `show` -- the window's own "put this dock back where it belongs
// and raise it", because an unassigned dock shown any other way comes up as an
// undecorated floating window (dock_util.h says why).
//
// A perspective already loaded from the config is left alone: it is the user's
// version of that job. The layout on screen is put back afterwards, so seeding
// at startup is invisible. Returns how many were built.
int seedPerspectives(ads::CDockManager& manager, const QByteArray& factoryState,
                     std::span<const PerspectiveSeed> seeds,
                     std::function_ref<void(ads::CDockWidget&)> show);

// Store the layout on screen as `which` -- a splitter dragged, a tab raised, a
// panel closed by hand. Run before anything overwrites the window, and once
// more on the way out, so the session ends with what the user actually left.
void capturePerspective(ads::CDockManager& manager, Perspective which);

// Capture `from`, then put `to` on screen. Docks the stored layout never heard
// of come back unassigned, exactly as they do after restoreState -- the caller
// re-homes them.
void switchPerspective(ads::CDockManager& manager, Perspective from, Perspective to);

} // namespace aoui::app
