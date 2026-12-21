#pragma once

#include <vector>

#include <QObject>
#include <QString>

#include "app/issue.h"
#include "emu/addon_runtime.h"
#include "emu/sandbox_layout.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "model/widget.h"
#include "model/widget_types.h"
#include "render/layout.h"

namespace aoui::app::validate {

struct RuntimeLayout {
    int checked = 0;
    bool modalShown = false;
    std::vector<Issue> issues;
};

// Inspect the final frame without synthesizing clicks or waking hidden windows.
// A label or icon inside a button may legitimately receive the centre hit.
[[nodiscard]] inline RuntimeLayout checkRuntimeLayout(emu::AddonRuntime& runtime,
                                                      const QString& modal = {}) {
    RuntimeLayout result;
    auto& layout = runtime.layout();
    const auto& registry = runtime.binding().registry();
    const render::Rect screen{
        .x = 0, .y = 0, .w = layout.screenWidth(), .h = layout.screenHeight()};
    const auto modalName = modal.toStdString();
    const auto inModal = [&](const model::Widget* widget) {
        while (widget) {
            if (widget->Name == modalName)
                return true;
            const auto* record = registry.find(*widget);
            widget = record ? record->parent : nullptr;
        }
        return false;
    };
    if (!modal.isEmpty()) {
        for (const auto& pick : layout.layout().picks) {
            if (pick.widget && layout.isShown(*pick.widget) && inModal(pick.widget)) {
                result.modalShown = true;
                break;
            }
        }
    }
    for (const auto& pick : layout.layout().picks) {
        const auto* button = dynamic_cast<const model::WidgetButton*>(pick.widget);
        if (!button || !pick.pickable || button->isIngame || !layout.isShown(*button))
            continue;
        // A visible modal intentionally covers the buttons behind it.
        if (result.modalShown && !inModal(button))
            continue;
        ++result.checked;
        const auto name = QString::fromStdString(button->Name);
        const auto rect = render::intersect(screen, pick.rect);
        // Off-viewport rows of a scrolling list are intentionally clipped.
        if (pick.clip && render::isEmptyRect(render::intersect(*pick.clip, pick.rect)))
            continue;
        if (render::isEmptyRect(rect)) {
            result.issues.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = QStringLiteral("Runtime off-screen"),
                 .message =
                     QObject::tr("Button '%1' has no area inside the game window.").arg(name),
                 .target = name});
            continue;
        }
        const auto area = pick.clip ? render::intersect(*pick.clip, rect) : rect;
        if (render::isEmptyRect(area))
            continue;
        const auto* hit = layout.pickAt(area.x + area.w * 0.5F, area.y + area.h * 0.5F);
        auto* ancestor = hit;
        while (ancestor && ancestor != button &&
               !dynamic_cast<const model::WidgetButton*>(ancestor)) {
            const auto* record = registry.find(*ancestor);
            ancestor = record ? record->parent : nullptr;
        }
        if (ancestor != button)
            result.issues.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = QStringLiteral("Runtime button centre"),
                 .message =
                     QObject::tr("The centre of button '%1' hits '%2'.")
                         .arg(name, hit ? QString::fromStdString(hit->Name) : QStringLiteral("-")),
                 .target = name});
    }
    return result;
}

} // namespace aoui::app::validate
