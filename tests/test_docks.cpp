// The dock plumbing in app/dock_util.h, and the per-job layouts in
// app/perspectives.h built on top of it.
//
// What the first half is really about is a panel the user cannot close. A
// layout saved before a panel existed comes back with that panel belonging to
// no dock area, and ADS answers "show it" for such a dock with a floating
// window -- one that on Linux is drawn with no title bar and therefore no close
// button. The negative control below reproduces exactly that; the rest checks
// the two ways out of it.
//
// The second half is about a promise perspectives make: an arrangement made
// once comes back. Its negative control is the plain ADS call, which forgets.

#include <array>
#include <optional>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <DockWidgetTab.h>

#include <QAbstractButton>
#include <QImage>
#include <QMainWindow>
#include <QWidget>
#include <QtTest/QtTest>

#include "ads_globals.h"
#include "app/dock_util.h"
#include "app/perspectives.h"

using aoui::app::applyDockConfigFlags;
using aoui::app::Audience;
using aoui::app::capturePerspective;
using aoui::app::ensureDockVisible;
using aoui::app::HaveProfile;
using aoui::app::isDockPermanent;
using aoui::app::kLayoutVersion;
using aoui::app::LayoutMigration;
using aoui::app::layoutMigration;
using aoui::app::makeDockPermanent;
using aoui::app::reopenPermanentDock;
using aoui::app::StoredLayout;
using aoui::app::Perspective;
using aoui::app::perspectiveForPhase;
using aoui::app::perspectiveFromKey;
using aoui::app::perspectiveKey;
using aoui::app::PerspectiveSeed;
using aoui::app::rehomeUnassignedDock;
using aoui::app::RunPhase;
using aoui::app::seedPerspectives;
using aoui::app::switchPerspective;

namespace {

// A dock with a real widget in it -- ADS refuses to lay out an empty one.
ads::CDockWidget* makeDock(ads::CDockManager* manager, const QString& name) {
    auto* dock = new ads::CDockWidget(manager, name);
    dock->setObjectName(name);
    dock->setWidget(new QWidget);
    return dock;
}

// A manager holding one docked panel, plus a saved layout that knows only about
// that one. Restoring it later is what strands everything added since.
struct Fixture {
    QMainWindow window;
    ads::CDockManager* manager;
    ads::CDockWidget* home;
    QByteArray stateWithHomeOnly;

    Fixture()
        : manager(new ads::CDockManager(&window)),
          home(makeDock(manager, QStringLiteral("dock_home"))) {
        manager->addDockWidget(ads::BottomDockWidgetArea, home);
        stateWithHomeOnly = manager->saveState();
    }

    // A panel the saved layout never heard of, stranded by restoring it.
    ads::CDockWidget* strandedDock(const QString& name) {
        ads::CDockWidget* const dock = makeDock(manager, name);
        manager->addDockWidget(ads::CenterDockWidgetArea, dock, home->dockAreaWidget());
        manager->restoreState(stateWithHomeOnly);
        return dock;
    }
};

// A fixture plus two panels for the perspectives to arrange, and the window's
// own way of showing one.
struct Jobs {
    Fixture fx;
    ads::CDockWidget* first = makeDock(fx.manager, QStringLiteral("dock_first"));
    ads::CDockWidget* second = makeDock(fx.manager, QStringLiteral("dock_second"));

    void show(ads::CDockWidget& dock) {
        ensureDockVisible(*fx.manager, dock, fx.home, ads::CenterDockWidgetArea);
    }

    // Two jobs: one opens on the first panel, the other on the second.
    [[nodiscard]] std::array<PerspectiveSeed, 2> seeds() const {
        return {PerspectiveSeed{.which = Perspective::Editing, .visible = {first}},
                PerspectiveSeed{.which = Perspective::Running, .visible = {second}}};
    }

    int seed() {
        return seedPerspectives(*fx.manager, fx.stateWithHomeOnly, seeds(),
                                [this](ads::CDockWidget& dock) { show(dock); });
    }
};

class DocksTest : public QObject {
    Q_OBJECT

private slots:
    void configFlagsMakeEveryPanelClosable();
    void dockIcons_data();
    void dockIcons();
    void plainToggleViewStrandsThePanelInAWindow();
    void ensureDockVisibleTabsItBesideItsNeighbour();
    void ensureDockVisibleLeavesAPlacedPanelWhereItIs();
    void rehomeGivesBackTheAreaWithoutOpeningThePanel();
    void perspectiveNamesRoundTripAndRejectStrangers();
    void eachRunPhaseHasItsPerspective();
    void seedingBuildsOnlyTheMissingOnesAndLeavesTheScreenAlone();
    void aSeededPerspectiveOpensItsOwnPanels();
    void switchingKeepsWhatTheUserDidToTheOldPerspective();
    void plainOpenPerspectiveForgetsIt();
    void aStalePerspectiveStrandsThePanelItPredates();
    void aPermanentPanelCannotBeClosedButStillMoves();
    void aLayoutThatClosedAPermanentPanelGetsItBack();
    void anOlderLayoutIsOfferedTheNewOneOnceAndOnlyToAPerson();
};

// The Tree: no close button, but still the user's to drag about.
void DocksTest::aPermanentPanelCannotBeClosedButStillMoves() {
    const Fixture fx;
    QVERIFY(!isDockPermanent(*fx.home));
    makeDockPermanent(*fx.home);
    QVERIFY(isDockPermanent(*fx.home));
    using ads::CDockWidget;
    QVERIFY(!fx.home->features().testFlag(CDockWidget::DockWidgetClosable));
    QVERIFY(fx.home->features().testFlag(CDockWidget::DockWidgetMovable));
    QVERIFY(fx.home->features().testFlag(CDockWidget::DockWidgetFloatable));
}

// What the closable flag cannot do: a layout written while the panel could
// still be closed restores it closed. reopenPermanentDock is the other half.
void DocksTest::aLayoutThatClosedAPermanentPanelGetsItBack() {
    const Fixture fx;
    ads::CDockWidget* const tree = makeDock(fx.manager, QStringLiteral("dock_tree"));
    fx.manager->addDockWidget(ads::LeftDockWidgetArea, tree);
    tree->toggleView(false);
    const QByteArray closedTree = fx.manager->saveState(); // as an older version saved it
    tree->toggleView(true);
    makeDockPermanent(*tree);

    fx.manager->restoreState(closedTree);
    QVERIFY(tree->isClosed()); // the flag alone does not undo the stored layout
    reopenPermanentDock(*fx.manager, *tree, nullptr, ads::LeftDockWidgetArea);
    QVERIFY(!tree->isClosed());
    QVERIFY(tree->dockAreaWidget() != nullptr);

    // And one a layout never heard of at all: given an area and opened, not
    // floated (the trap the top of dock_util.h describes).
    fx.manager->restoreState(fx.stateWithHomeOnly);
    QVERIFY(tree->dockAreaWidget() == nullptr);
    reopenPermanentDock(*fx.manager, *tree, nullptr, ads::LeftDockWidgetArea);
    QVERIFY(!tree->isClosed());
    QVERIFY(!tree->isFloating());
}

void DocksTest::anOlderLayoutIsOfferedTheNewOneOnceAndOnlyToAPerson() {
    using enum LayoutMigration;
    // A first launch has nothing to migrate, whoever is watching.
    QCOMPARE(layoutMigration(0, StoredLayout::None, Audience::Person), None);
    QCOMPARE(layoutMigration(0, StoredLayout::None, Audience::Unattended), None);
    // A config file from before the key (0) and from generation 1 are both old.
    for (const int old : {0, 1}) {
        QCOMPARE(layoutMigration(old, StoredLayout::Present, Audience::Person), Ask);
        QCOMPARE(layoutMigration(old, StoredLayout::Present, Audience::Unattended),
                 ApplySilently);
    }
    // Answered once -- the version is stored -- and never asked again; a config
    // file written by a NEWER build is not "older" either.
    QCOMPARE(layoutMigration(kLayoutVersion, StoredLayout::Present, Audience::Person), None);
    QCOMPARE(layoutMigration(kLayoutVersion + 1, StoredLayout::Present, Audience::Person), None);
}

// The three settings that decide whether a panel has a close button at all.
void DocksTest::configFlagsMakeEveryPanelClosable() {
    applyDockConfigFlags();
    using ads::CDockManager;
    // Every tab, not just the active one.
    QVERIFY(CDockManager::testConfigFlag(CDockManager::AllTabsHaveCloseButton));
    // The corner button closes one panel, not the whole strip of them.
    QVERIFY(CDockManager::testConfigFlag(CDockManager::DockAreaCloseButtonClosesTab));
    // Linux: ADS draws the floating window's title bar itself, rather than
    // asking the window manager for a decoration it never requested a title
    // for. Without this the floating panel comes up with no close button.
    QVERIFY(CDockManager::testConfigFlag(CDockManager::FloatingContainerForceQWidgetTitleBar));
}

// QIcon can hold an SVG path even when Qt cannot rasterize it.
[[nodiscard]] bool hasVisibleIcon(const QAbstractButton* button) {
    if (!button || !button->isVisible())
        return false;
    const QImage image = button->icon().pixmap(button->iconSize()).toImage();
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixelColor(x, y).alpha() != 0)
                return true;
    return false;
}

using Scheme = ads::CDockManager::ColorSchemeMode;

void DocksTest::dockIcons_data() {
    QTest::addColumn<Scheme>("scheme");
    QTest::newRow("light") << Scheme::Light;
    QTest::newRow("dark") << Scheme::Dark;
}

void DocksTest::dockIcons() {
    QFETCH(const Scheme, scheme);
    applyDockConfigFlags();
    Jobs jobs;
    auto& fx = jobs.fx;
    fx.manager->setColorSchemeMode(scheme);
    makeDockPermanent(*fx.home);
    jobs.show(*jobs.first);
    jobs.show(*jobs.second);
    fx.window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&fx.window));

    const auto closeButton = [](const ads::CDockWidget& dock) {
        return dock.tabWidget()->findChild<QAbstractButton*>(QStringLiteral("tabCloseButton"));
    };
    const auto* area = fx.home->dockAreaWidget();
    QVERIFY(area != nullptr);
    QCOMPARE(area->currentDockWidget(), jobs.second);
    QVERIFY(hasVisibleIcon(closeButton(*jobs.second)));
    QVERIFY(hasVisibleIcon(closeButton(*jobs.first)));
    QVERIFY(hasVisibleIcon(area->findChild<QAbstractButton*>(QStringLiteral("tabsMenuButton"))));
    QVERIFY(hasVisibleIcon(area->findChild<QAbstractButton*>(QStringLiteral("detachGroupButton"))));
    const auto* permanent = closeButton(*fx.home);
    QVERIFY(!permanent || !permanent->isVisible());

    // Close the inactive tab, then the active one. The permanent panel stays open.
    jobs.first->setAsCurrentTab();
    QCOMPARE(area->currentDockWidget(), jobs.first);
    auto* const inactive = closeButton(*jobs.second);
    QVERIFY(hasVisibleIcon(inactive));
    QVERIFY(inactive->isEnabled());
    QTest::mouseClick(inactive, Qt::LeftButton);
    QVERIFY(jobs.second->isClosed());
    QCOMPARE(area->currentDockWidget(), jobs.first);
    QVERIFY(!jobs.first->isClosed());
    auto* const active = closeButton(*jobs.first);
    QVERIFY(hasVisibleIcon(active));
    QVERIFY(active->isEnabled());
    QTest::mouseClick(active, Qt::LeftButton);
    QVERIFY(jobs.first->isClosed());
    QVERIFY(!fx.home->isClosed());
    QCOMPARE(area->currentDockWidget(), fx.home);
}

// The bug, reproduced: this is what every call site used to do.
void DocksTest::plainToggleViewStrandsThePanelInAWindow() {
    Fixture fx;
    ads::CDockWidget* const late = fx.strandedDock(QStringLiteral("dock_late"));
    QCOMPARE(late->dockAreaWidget(), nullptr); // the restored layout dropped it

    late->toggleView(true);
    QVERIFY(late->isFloating()); // a window of its own, not a tab
}

void DocksTest::ensureDockVisibleTabsItBesideItsNeighbour() {
    Fixture fx;
    ads::CDockWidget* const late = fx.strandedDock(QStringLiteral("dock_late"));
    QCOMPARE(late->dockAreaWidget(), nullptr);

    ensureDockVisible(*fx.manager, *late, fx.home, ads::CenterDockWidgetArea);

    QVERIFY(!late->isFloating());
    QCOMPARE(late->dockAreaWidget(), fx.home->dockAreaWidget());
    QVERIFY(!late->isClosed());
    QCOMPARE(late->dockAreaWidget()->currentDockWidget(), late); // raised, not just open
}

// A panel the user has already moved keeps the place the user gave it: the
// neighbour is only consulted for a dock that has no area at all.
void DocksTest::ensureDockVisibleLeavesAPlacedPanelWhereItIs() {
    const Fixture fx;
    ads::CDockWidget* const other = makeDock(fx.manager, QStringLiteral("dock_other"));
    fx.manager->addDockWidget(ads::RightDockWidgetArea, other);
    ads::CDockAreaWidget* const chosen = other->dockAreaWidget();
    QVERIFY(chosen != nullptr);
    QCOMPARE_NE(chosen, fx.home->dockAreaWidget());

    ensureDockVisible(*fx.manager, *other, fx.home, ads::CenterDockWidgetArea);

    QCOMPARE(other->dockAreaWidget(), chosen);
}

void DocksTest::rehomeGivesBackTheAreaWithoutOpeningThePanel() {
    Fixture fx;
    ads::CDockWidget* const late = fx.strandedDock(QStringLiteral("dock_late"));
    QCOMPARE(late->dockAreaWidget(), nullptr);
    QVERIFY(late->isClosed());

    rehomeUnassignedDock(*fx.manager, *late, fx.home, ads::CenterDockWidgetArea);

    QVERIFY(late->dockAreaWidget() != nullptr);
    QVERIFY(!late->isFloating());
    QVERIFY(late->isClosed()); // it was closed before, and the user did not ask

    // And now the ordinary path works: a later show lands in a tab.
    late->toggleView(true);
    QVERIFY(!late->isFloating());
}

// The names ADS files a layout under. They are written to the config, so they
// are Latin and stable; anything else in the config is not a perspective.
void DocksTest::perspectiveNamesRoundTripAndRejectStrangers() {
    QSet<QString> seen;
    for (const Perspective which : aoui::app::kPerspectives) {
        const QString name(perspectiveKey(which));
        QVERIFY(!name.isEmpty());
        QVERIFY(!seen.contains(name)); // two jobs sharing a name would share a layout
        seen.insert(name);
        QCOMPARE(perspectiveFromKey(name), which);
    }
    QCOMPARE(perspectiveFromKey(QStringLiteral("Editing ")), std::nullopt); // not trimmed
    QCOMPARE(perspectiveFromKey(QStringLiteral("editing")), std::nullopt);  // not folded
    QCOMPARE(perspectiveFromKey(QString()), std::nullopt);                  // no key saved yet
}

// Where a run's state sends the window. The one that is not obvious: a run that
// has just finished goes to the profile only when there is a profile -- an
// empty table where the canvas was would be a worse place than the canvas.
void DocksTest::eachRunPhaseHasItsPerspective() {
    QCOMPARE(perspectiveForPhase(RunPhase::Live, HaveProfile::No), Perspective::Running);
    QCOMPARE(perspectiveForPhase(RunPhase::Live, HaveProfile::Yes), Perspective::Running);
    QCOMPARE(perspectiveForPhase(RunPhase::AtBreakpoint, HaveProfile::No), Perspective::Stopped);
    QCOMPARE(perspectiveForPhase(RunPhase::Idle, HaveProfile::Yes), Perspective::Profile);
    QCOMPARE(perspectiveForPhase(RunPhase::Idle, HaveProfile::No), Perspective::Editing);
}

// Building a perspective means arranging the real window and photographing it,
// so seeding at startup has to put the screen back the way it found it -- and
// must not touch a job the config file already holds, which is the user's own.
void DocksTest::seedingBuildsOnlyTheMissingOnesAndLeavesTheScreenAlone() {
    Jobs jobs;
    const std::array<PerspectiveSeed, 1> onlyEditing = {
        PerspectiveSeed{.which = Perspective::Editing, .visible = {jobs.first}}};
    QCOMPARE(seedPerspectives(*jobs.fx.manager, jobs.fx.stateWithHomeOnly, onlyEditing,
                              [&jobs](ads::CDockWidget& dock) { jobs.show(dock); }),
             1);
    // The scratch work is not on screen: the panel the seed raised is closed
    // again, exactly as it was before seeding.
    QVERIFY(jobs.first->isClosed());
    QVERIFY(!jobs.fx.home->isClosed());

    QCOMPARE(jobs.seed(), 1); // Editing is there already; only Running is built
    QCOMPARE(jobs.fx.manager->perspectiveNames().size(), 2);
    QVERIFY(jobs.second->isClosed());
}

void DocksTest::aSeededPerspectiveOpensItsOwnPanels() {
    Jobs jobs;
    QCOMPARE(jobs.seed(), 2);

    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Running)));
    QVERIFY(!jobs.second->isClosed()); // the job's own panel
    QVERIFY(jobs.first->isClosed());   // the other job's

    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Editing)));
    QVERIFY(!jobs.first->isClosed());
    QVERIFY(jobs.second->isClosed());
}

// The promise: a panel opened by hand in one job is still there the next time
// that job comes round, because leaving a perspective photographs it first.
void DocksTest::switchingKeepsWhatTheUserDidToTheOldPerspective() {
    Jobs jobs;
    QCOMPARE(jobs.seed(), 2);
    switchPerspective(*jobs.fx.manager, Perspective::Running, Perspective::Editing);
    QVERIFY(jobs.second->isClosed());

    jobs.show(*jobs.second); // the user wants this panel here too

    switchPerspective(*jobs.fx.manager, Perspective::Editing, Perspective::Running);
    switchPerspective(*jobs.fx.manager, Perspective::Running, Perspective::Editing);

    QVERIFY(!jobs.second->isClosed()); // as the user left it
    QVERIFY(!jobs.first->isClosed());

    // And capturing on the way out is what a closing window does with the job
    // it is closing in: the same photograph, without going anywhere.
    jobs.second->toggleView(false);
    capturePerspective(*jobs.fx.manager, Perspective::Editing);
    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Running)));
    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Editing)));
    QVERIFY(jobs.second->isClosed());
}

// The negative control: ADS on its own restores what was seeded and drops
// whatever the user did in between. Not a bug in ADS -- the reason
// switchPerspective exists.
void DocksTest::plainOpenPerspectiveForgetsIt() {
    Jobs jobs;
    QCOMPARE(jobs.seed(), 2);
    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Editing)));

    jobs.show(*jobs.second);
    QVERIFY(!jobs.second->isClosed());

    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Running)));
    jobs.fx.manager->openPerspective(QString(perspectiveKey(Perspective::Editing)));

    QVERIFY(jobs.second->isClosed()); // gone, as if the user had never asked
}

// Why every switch is followed by a re-home. A perspective stored in a config
// file is as old as the release that wrote it, and opening one is a
// restoreState like any other: a panel added since belongs nowhere afterwards,
// which is the undecorated-floating-window trap the top of this file is about.
// switchPerspective does not re-home by itself -- only the window knows where
// each panel lives -- so this pins the contract rather than a bug.
void DocksTest::aStalePerspectiveStrandsThePanelItPredates() {
    Jobs jobs;
    // "Editing" as an older release would have saved it: before dock_second
    // existed at all.
    jobs.show(*jobs.first);
    capturePerspective(*jobs.fx.manager, Perspective::Editing);
    jobs.show(*jobs.second);
    QVERIFY(jobs.second->dockAreaWidget() != nullptr);

    switchPerspective(*jobs.fx.manager, Perspective::Running, Perspective::Editing);

    QCOMPARE(jobs.second->dockAreaWidget(), nullptr); // stranded, exactly as after restoreState
    rehomeUnassignedDock(*jobs.fx.manager, *jobs.second, jobs.fx.home, ads::CenterDockWidgetArea);
    QVERIFY(jobs.second->dockAreaWidget() != nullptr);
}

} // namespace

QTEST_MAIN(DocksTest)
#include "test_docks.moc"
