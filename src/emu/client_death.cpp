#include <algorithm>
#include <cstdint>

#include <QString>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/death_state.h"
#include "emu/host_world.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {

[[nodiscard]] QString countdown(std::int64_t ms) {
    constexpr std::int64_t kSecond = 1000;
    constexpr int kMinute = 60;
    const auto seconds = ms / kSecond + (ms % kSecond > 0 ? 1 : 0);
    return QStringLiteral("%1:%2").arg(seconds / kMinute).arg(seconds % kMinute, 2, 10, u'0');
}

} // namespace

void ClientHud::setupDeath(model::Widget& form) {
    deathForm_ = &form;
    form.PickChildrenOnly = true;
    form.Placement.X.HighPos = 216.0F; // clear the rim of the minimap
    using enum model::WidgetAlign;
    if (auto* const button = dynamic_cast<model::WidgetButton*>(at(&form, {"Death", "Button"})))
        button->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
    if (auto* const title = at(&form, {"Death", "Header", "HeaderLabel"}))
        title->Placement.X = {.Align = WIDGET_ALIGN_CENTER, .Size = 252.0F};
    if (auto* const body = dynamic_cast<model::WidgetTextView*>(at(&form, {"Death", "Text"}))) {
        body->Placement.Y = {.Align = WIDGET_ALIGN_BOTH, .Pos = 48.0F, .HighPos = 50.0F};
        body->TextStyle.multiline = true;
        body->TextStyle.wrapText = true;
    }
    auto* const timer = at(&form, {"Death", "ProgressBar", "ProgressBarLabel"});
    if (timer) {
        timer->Placement.X.Size = 300.0F;
        markup(timer,
               QStringLiteral("<body alignx='center' aligny='middle'><r name='value'/></body>"));
    }
}

void ClientHud::updateDeath() {
    const auto& world = *run_->world();
    const auto& death = world.death();
    const bool active = live(deathForm_) && world.avatar().dead;
    if (pendingDialog_ == MenuDialog::Resurrection &&
        (!active || !death.offer || death.serial != resurrectionSerial_ || !live(dialog_))) {
        pendingDialog_.reset();
        show(dialog_, false);
    }
    if (!live(deathForm_))
        return;
    auto* const panel = at(deathForm_, {"Death"});
    show(panel, active);
    if (!active || !live(panel))
        return;

    // The client script fits the panel to its localized paragraphs. Reserve
    // extra lines for the price, balance and instructions while waiting.
    const float height = death.waiting() ? 238.0F : (death.ready() ? 200.0F : 162.0F);
    if (panel->Placement.Y.Size != height) {
        panel->Placement.Y = {.Align = model::WidgetAlign::WIDGET_ALIGN_LOW, .Size = height};
        run_->binding().registry().touch();
    }

    if (death.offer && !pendingDialog_ && !quantityOpen()) {
        closePopup();
        openMenuDialog(MenuDialog::Resurrection);
    }
    if (pendingDialog_ == MenuDialog::Resurrection && death.deadlineMs)
        textValue(readyTimer_,
                  countdown(std::max<std::int64_t>(0, *death.deadlineMs - world.nowMs())));

    auto* const button = at(panel, {"Button"});
    auto* const bar = at(panel, {"ProgressBar"});
    auto* const header = at(panel, {"Header", "HeaderLabel"});
    auto* const body = at(panel, {"Text"});
    show(bar, death.waiting());
    show(button, !death.waiting());
    markup(header, death.inRealm() ? stockText("Death", "RespawnStatusHeader", "Purgatory")
                                   : stockText("Death", "RespawnRequestHeader", "You have died"));
    if (!death.waiting()) {
        markup(body, death.ready() ? stockText("Death", "RespawnReady", "Your spark has returned.")
                                   : stockText("Death", "RespawnRequest", "Go to Purgatory?"));
        textValue(button, death.ready() ? caption("Resurrect") : caption("OK"),
                  QStringLiteral("label"));
        action(button, death.ready() ? Control::FinallyRespawn : Control::Respawn);
        return;
    }

    const auto& settings = world.settings();
    const auto myrrh = std::ranges::find_if(settings.currencies, isMyrrh);
    const int balance = myrrh == settings.currencies.end() ? 0 : myrrh->value;
    const int delay = settings.sparkReturnDelayMs;
    const int elapsed = world.timeAfterRespawn();
    markup(body, stockText("Death", "RespawnStatus",
                           "<body>Call your spark for <r name='cost'/> myrrh.</body>"));
    textValue(body, countdown(delay), QStringLiteral("delay"));
    textValue(body, QString::number(settings.sparkCost), QStringLiteral("cost"));
    textValue(body, QString::number(balance), QStringLiteral("myrrh"));
    textValue(
        body,
        balance >= settings.sparkCost
            ? stockText("Death", "RespawnStatusEndingPositive", "Talk to the Servant of Light.")
            : stockText("Death", "RespawnStatusEndingNegative", "Not enough myrrh."),
        QStringLiteral("ending"));
    textValue(at(bar, {"ProgressBarLabel"}), countdown(delay - elapsed));
    if (auto* progress = at(bar, {"Progress"}); live(progress) && delay > 0) {
        constexpr float kWidth = 312.0F;
        const auto width = kWidth * static_cast<float>(delay - elapsed) / static_cast<float>(delay);
        if (progress->Placement.X.Size != width) {
            progress->Placement.X.Size = width;
            run_->binding().registry().touch();
        }
    }
}

} // namespace aoui::emu
