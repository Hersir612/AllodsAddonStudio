#include "app/perspectives.h"

#include <functional>
#include <optional>
#include <span>

#include <QString>
#include <QStringList>

#include <DockManager.h>
#include <DockWidget.h>

namespace aoui::app {

namespace {

constexpr QLatin1StringView kEditing("Editing");
constexpr QLatin1StringView kRunning("Running");
constexpr QLatin1StringView kStopped("Stopped");
constexpr QLatin1StringView kProfile("Profile");

} // namespace

QLatin1StringView perspectiveKey(Perspective which) noexcept {
    switch (which) {
    case Perspective::Editing:
        return kEditing;
    case Perspective::Running:
        return kRunning;
    case Perspective::Stopped:
        return kStopped;
    case Perspective::Profile:
        return kProfile;
    }
    return kEditing;
}

std::optional<Perspective> perspectiveFromKey(QStringView key) noexcept {
    for (const Perspective which : kPerspectives)
        if (key == perspectiveKey(which))
            return which;
    return std::nullopt;
}

Perspective perspectiveForPhase(RunPhase phase, HaveProfile profile) noexcept {
    switch (phase) {
    case RunPhase::Live:
        return Perspective::Running;
    case RunPhase::AtBreakpoint:
        return Perspective::Stopped;
    case RunPhase::Idle:
        return profile == HaveProfile::Yes ? Perspective::Profile : Perspective::Editing;
    }
    return Perspective::Editing;
}

int seedPerspectives(ads::CDockManager& manager, const QByteArray& factoryState,
                     std::span<const PerspectiveSeed> seeds,
                     std::function_ref<void(ads::CDockWidget&)> show) {
    const QStringList stored = manager.perspectiveNames();
    // Building a perspective means arranging the real window and photographing
    // it -- ADS has no other way to make one. Whatever is on screen has to come
    // back afterwards, so take its picture first.
    const QByteArray onScreen = manager.saveState();
    int built = 0;
    for (const PerspectiveSeed& seed : seeds) {
        const QString name(perspectiveKey(seed.which));
        if (stored.contains(name))
            continue; // the user's own arrangement of this job
        manager.restoreState(factoryState);
        for (ads::CDockWidget* const dock : seed.visible)
            if (dock != nullptr)
                show(*dock);
        manager.addPerspective(name);
        ++built;
    }
    if (built > 0)
        manager.restoreState(onScreen);
    return built;
}

void capturePerspective(ads::CDockManager& manager, Perspective which) {
    manager.addPerspective(QString(perspectiveKey(which)));
}

void switchPerspective(ads::CDockManager& manager, Perspective from, Perspective to) {
    capturePerspective(manager, from);
    if (from != to)
        manager.openPerspective(QString(perspectiveKey(to)));
}

} // namespace aoui::app
