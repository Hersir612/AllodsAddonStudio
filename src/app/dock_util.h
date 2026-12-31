#pragma once

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>

#include <cstdint>

#include <QLatin1StringView>

// Dock plumbing shared by every panel the window opens on its own.
//
// The two rules here exist because ADS answers "show this dock" differently
// depending on whether the dock still belongs to a dock area. A layout restored
// from a previous session marks anything it does not mention as unassigned
// (CDockManager::restoreState -> CDockWidget::flagAsUnassigned), and
// toggleView(true) on an unassigned dock does not put it back in a tab -- it
// builds a new CFloatingDockContainer for it. On Linux that floating window has
// no close button anywhere: ADS hides its own title bar for a single-widget
// floating container unless AlwaysShowTabs is set, the QDockWidget title bar is
// replaced by an empty QWidget, and the decoration ADS asks the window manager
// for is Qt::CustomizeWindowHint | Qt::WindowCloseButtonHint *without*
// Qt::WindowTitleHint, which most X11 window managers draw with no title bar at
// all. The panel then cannot be closed by any means the user has.
namespace aoui::app {

// Global ADS settings. Must run before the first CDockManager is constructed --
// the flags are static and the manager reads them in its constructor.
inline void applyDockConfigFlags() {
    using ads::CDockManager;
    // Linux only (the branch that reads it is under Q_OS_UNIX): draw ADS's own
    // title bar on floating containers instead of trusting the window manager
    // to decorate a window that never asked for a title bar. That title bar
    // carries a real close button; the WM decoration often carries none.
    CDockManager::setConfigFlag(CDockManager::FloatingContainerForceQWidgetTitleBar, true);
    // A close button on every tab, not just the active one: closing a panel
    // should not require making it current first.
    CDockManager::setConfigFlag(CDockManager::AllTabsHaveCloseButton, true);
    // Scroll a crowded tab strip instead of reducing Properties and
    // Prototypes to the same "Pr…". The tabs menu lists all names.
    CDockManager::setConfigFlag(CDockManager::DisableTabTextEliding, true);
    // The close button in the area's corner closes the current tab. Without
    // this it closes the whole area -- ten panels at once, from one click on
    // what looks like "close this panel".
    CDockManager::setConfigFlag(CDockManager::DockAreaCloseButtonClosesTab, true);
}

// Show `dock`, first putting it back where it belongs if it belongs nowhere.
//
// `home` is the neighbour whose dock area this panel calls its own and `where`
// is its place relative to that neighbour -- the same pair the initial layout
// used. Both are only consulted when `dock` is unassigned, so a panel the user
// has since moved, tabbed elsewhere or floated on purpose stays put. A null (or
// itself unassigned) `home` means the dock is an anchor of its own: it goes
// straight into the main container at `where`.
inline void ensureDockVisible(ads::CDockManager& manager, ads::CDockWidget& dock,
                              const ads::CDockWidget* home, ads::DockWidgetArea where) {
    if (dock.dockAreaWidget() == nullptr) {
        ads::CDockAreaWidget* const area = home != nullptr ? home->dockAreaWidget() : nullptr;
        if (area != nullptr)
            manager.addDockWidget(where, &dock, area);
        else
            manager.addDockWidget(where, &dock);
    }
    dock.toggleView(true);
    dock.setAsCurrentTab();
}

// Give an unassigned dock its area back without opening it.
//
// Run this once over every dock right after CDockManager::restoreState, in
// layout order (anchors before the panels that tab onto them). A dock that
// stays unassigned is a trap: the next thing to show it -- the View ▸ Panels
// toggle, a jump to a finding, a run that hit an error -- gets a floating
// window instead of the tab it asked for. Afterwards the panel is closed
// exactly as it was, but closed *somewhere*.
inline void rehomeUnassignedDock(ads::CDockManager& manager, ads::CDockWidget& dock,
                                 const ads::CDockWidget* home, ads::DockWidgetArea where) {
    if (dock.dockAreaWidget() != nullptr)
        return;
    ads::CDockAreaWidget* const area = home != nullptr ? home->dockAreaWidget() : nullptr;
    if (area != nullptr)
        manager.addDockWidget(where, &dock, area);
    else
        manager.addDockWidget(where, &dock);
    dock.toggleView(false); // docking opened it; it was closed, and stays closed
}

// A panel the window is not usable without: no close button on its tab, none in
// its area's corner, and a floating window holding it ignores its own close.
// It can still be dragged, tabbed and floated -- the user decides where it
// lives, not whether.
inline void makeDockPermanent(ads::CDockWidget& dock) {
    dock.setFeature(ads::CDockWidget::DockWidgetClosable, false);
}

[[nodiscard]] inline bool isDockPermanent(const ads::CDockWidget& dock) {
    return !dock.features().testFlag(ads::CDockWidget::DockWidgetClosable);
}

// Open a permanent dock that a stored layout recorded as closed.
//
// The closable flag stops the user closing it from now on; it does nothing for
// a layout written by a version in which the panel could be closed, and
// restoreState puts such a panel back exactly as closed as it was saved. Run
// after every restore, after the unassigned docks got their areas back. A
// panel merely behind another tab is left alone: that is the user's
// arrangement, and one click away.
inline void reopenPermanentDock(ads::CDockManager& manager, ads::CDockWidget& dock,
                                const ads::CDockWidget* home, ads::DockWidgetArea where) {
    if (dock.isClosed() || dock.dockAreaWidget() == nullptr)
        ensureDockVisible(manager, dock, home, where);
}

// The factory layout's generation. Raised whenever the arrangement a new
// install opens on changes enough that a user of the old one should be offered
// it: a stored layout is otherwise the user's own and outlives every release.
//   1 -- everything up to v0.32.1: Tree tabbed with three other panels over
//        Properties in one right-hand column, eleven tabs in the bottom strip.
//   2 -- Tree alone in a left column, the bottom strip down to four tabs.
inline constexpr int kLayoutVersion = 2;

// Where the generation of the stored layout is kept. Absent in a config file
// written before the key existed, which reads as generation 0.
inline constexpr QLatin1StringView kLayoutVersionKey("ui/layoutVersion");

// Whether the window had a layout of its own to come back to.
enum class StoredLayout : std::uint8_t { None, Present };

// Whether there is a person to ask. A self-test and a documentation shot have
// nobody at the keyboard, and a modal question would hang them.
enum class Audience : std::uint8_t { Unattended, Person };

enum class LayoutMigration : std::uint8_t {
    None,          // nothing stored, or stored by this generation: nothing to decide
    Ask,           // an older layout is on screen -- offer the new one, once
    ApplySilently, // an older layout and nobody to ask: take the new one
};

// What to do about a layout stored by generation `storedVersion` (0 when the
// config file predates the key).
[[nodiscard]] constexpr LayoutMigration layoutMigration(int storedVersion, StoredLayout stored,
                                                        Audience audience) noexcept {
    if (stored == StoredLayout::None || storedVersion >= kLayoutVersion)
        return LayoutMigration::None;
    return audience == Audience::Person ? LayoutMigration::Ask : LayoutMigration::ApplySilently;
}
static_assert(layoutMigration(0, StoredLayout::None, Audience::Person) == LayoutMigration::None);
static_assert(layoutMigration(0, StoredLayout::Present, Audience::Person) == LayoutMigration::Ask);
static_assert(layoutMigration(1, StoredLayout::Present, Audience::Unattended) ==
              LayoutMigration::ApplySilently);
static_assert(layoutMigration(kLayoutVersion, StoredLayout::Present, Audience::Person) ==
              LayoutMigration::None);

} // namespace aoui::app
