#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <utility>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_catalogues.h"
#include "emu/host_services.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/widget_binding.h"
#include "emu/world_npc.h"
#include "emu/world_roster.h"
#include "io/client_interface.h"
#include "model/widget_align.h"

namespace aoui::emu {
namespace {
using enum model::WidgetAlign;
constexpr std::size_t kAnswersPerPage = 9;
constexpr float kAnswerHeight = 42.0F;

} // namespace

bool ClientHud::talkToNpc(std::optional<SlotId> id) {
    auto& world = *run_->world();
    auto& npc = world.npc();
    const auto available = [&](const WorldRoster::UnitSlot* unit) {
        return unit && (!world.death().inRealm() || unit->id == world.soulMaster()) &&
               !unit->unit.dead && !unit->unit.aggressive && !unit->unit.player &&
               npc.interactorNamed(unit->unit.name).has_value();
    };
    const auto selected = id ? id : world.targetSlot();
    const auto* unit = selected ? world.roster().find(*selected) : nullptr;
    if (!available(unit)) {
        // A portrait action belongs only to its target. The interaction key
        // also works when the currently targeted object offers no dialogue.
        if (id)
            return false;
        const auto nearby = world.roster().live();
        const auto first = std::ranges::find_if(nearby, available);
        if (first == nearby.end())
            return false;
        unit = *first;
    }
    const auto next = npc.conversation() + 1;
    if (!world.startTalking(unit->unit.name))
        return false;
    if (npc.conversation() == next && npc.requestInteractions())
        world.announceTalk("EVENT_INTERACTION_STARTED");
    update();
    return true;
}

void ClientHud::setupNpc() {
    npcPanel_ = {};
    auto* main = window(Window::Npc);
    auto* choices = at(main, {"TalkListPanel"});
    const auto* sample = at(source_->form("NpcTalk"), {"TalkEntry"});
    if (!choices || !sample)
        return;
    show(at(choices, {"Container"}), false);
    if (auto* title = at(main, {"Title"}))
        title->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 35.0F, .Size = 24.0F};
    if (auto* cue = at(main, {"CueText"})) {
        cue->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 36.0F, .HighPos = 36.0F};
        cue->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = 95.0F, .Size = 56.0F};
        show(cue, true);
    }
    auto* buttons = at(main, {"ButtonsPanel"});
    auto* close = at(buttons, {"Close"});
    action(close, Control::WindowClose, static_cast<int>(Window::Npc));
    show(close, true);
    markup(close, clientHeading(caption("Close")));
    if (auto* back = at(buttons, {"Back"})) {
        back->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Size = 105.0F};
        action(back, Control::NpcReturn);
        markup(back, clientHeading(caption("Back")));
    }
    for (std::size_t i = 0; i < kAnswersPerPage; ++i) {
        auto* row = copy(*choices, *sample, std::format("TalkEntry{:02}", i + 1));
        if (!row)
            break;
        row->Placement.Y = {.Align = WIDGET_ALIGN_LOW,
                            .Pos = 86.0F + kAnswerHeight * static_cast<float>(i),
                            .Size = kAnswerHeight - 4.0F};
        show(at(row, {"Icon"}), false);
        if (auto* name = at(row, {"Name"})) {
            name->Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = 12.0F, .HighPos = 4.0F};
            name->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
            name->TransparentInput = true;
        }
        npcPanel_.rows.push_back(row);
    }
    if (!close)
        return;
    for (const int direction : {-1, 1}) {
        auto* button = copy(*choices, *close, direction < 0 ? "Previous" : "Next");
        if (!button)
            continue;
        button->Placement.X = {.Align = WIDGET_ALIGN_CENTER,
                               .Pos = static_cast<float>(direction) * 64.0F,
                               .Size = 105.0F};
        button->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 6.0F, .Size = 30.0F};
        markup(button, clientHeading(direction < 0 ? caption("Previous") : caption("Next")));
        action(button, Control::NpcPage, direction);
    }
}

void ClientHud::updateNpc() {
    auto* main = window(Window::Npc);
    if (!live(main))
        return;
    const auto& npc = run_->world()->npc();
    const auto* speaker = npc.interlocutor();
    if (!speaker || !npc.interactionsKnown() || npc.service() != NpcService::Dialogue) {
        show(main, false);
        return;
    }
    if (!main->Visible.value_or(true))
        noteWindow(Window::Npc);
    show(main, true);
    if (npcPanel_.conversation != npc.conversation() || npcPanel_.cue != npc.cueIndex()) {
        npcPanel_.conversation = npc.conversation();
        npcPanel_.cue = npc.cueIndex();
        npcPanel_.page = 0;
    }
    const auto* cue = npc.cue();
    markup(at(main, {"WindowHeader", "HeaderText"}), clientHeading(speaker->name));
    markup(at(main, {"Title"}), clientHeading(cue ? cue->name : caption("Services")));
    markup(at(main, {"CueText"}), clientParchmentText(cue ? cue->text : QString{}));
    show(at(main, {"ButtonsPanel", "Back"}), npc.cueIndex() != 0);

    auto* list = at(main, {"TalkListPanel"});
    const auto first = npcPanel_.page * kAnswersPerPage;
    std::size_t count = 0;
    const auto add = [&](Control control, int index, const QString& name,
                         std::optional<std::size_t> auction = {}) {
        const auto pos = count++;
        if (pos < first || pos - first >= npcPanel_.rows.size())
            return;
        auto* row = npcPanel_.rows.at(pos - first);
        show(row, true);
        action(row, control, index, auction);
        const auto color = control == Control::NpcAnswer ? "0xff40230f" : "0xff783111";
        markup(at(row, {"Name"}), QStringLiteral("<body aligny='middle' color='%1'>•  %2</body>")
                                      .arg(QString::fromLatin1(color), name.toHtmlEscaped()));
    };
    if (cue) {
        int answer = 0;
        for (const auto next : cue->answers)
            if (const auto* line = atOrNull(speaker->cues, next))
                add(Control::NpcAnswer, answer++, line->name);
    }
    if (run_->world()->death().waiting() &&
        speaker->extended.contains(QStringLiteral("INTERACTION_SOUL_MASTER")))
        add(Control::CallSpark, run_->world()->settings().sparkCost,
            caption("Call the spark for %1 myrrh").arg(run_->world()->settings().sparkCost));
    if (speaker->isVendor && live(window(Window::Vendor)))
        add(Control::NpcServiceChoice, static_cast<int>(NpcService::Vendor), caption("Trade"));
    if (speaker->isDepositeBoxAccessor && live(deposit_))
        add(Control::NpcServiceChoice, static_cast<int>(NpcService::Deposit), caption("Bank"));
    if (speaker->isMailBox && live(window(Window::Mail)))
        add(Control::NpcServiceChoice, static_cast<int>(NpcService::Mail), caption("Mail"));
    if (speaker->isAuction && live(window(Window::Auction)))
        for (const auto& [i, name] : std::views::enumerate(speaker->auctions))
            add(Control::NpcServiceChoice, static_cast<int>(NpcService::Auction),
                caption("Auction — %1").arg(name), static_cast<std::size_t>(i));
    for (std::size_t i = 0; i < npcPanel_.rows.size(); ++i)
        if (first + i >= count)
            show(npcPanel_.rows.at(i), false);
    show(at(list, {"Previous"}), first > 0);
    show(at(list, {"Next"}), count > first + kAnswersPerPage);
}

void ClientHud::npcClick(Button button) {
    auto& world = *run_->world();
    auto& npc = world.npc();
    const auto* speaker = npc.interlocutor();
    if (!speaker || npc.service() != NpcService::Dialogue ||
        npcPanel_.conversation != npc.conversation() || npcPanel_.cue != npc.cueIndex())
        return;
    if (button.control == Control::CallSpark) {
        if (world.death().waiting() && button.index == world.settings().sparkCost &&
            speaker->extended.contains(QStringLiteral("INTERACTION_SOUL_MASTER"))) {
            world.callSpark();
        }
    } else if (button.control == Control::NpcPage) {
        if (button.index > 0)
            ++npcPanel_.page;
        else if (npcPanel_.page > 0)
            --npcPanel_.page;
    } else if (button.control == Control::NpcServiceChoice) {
        const auto service = static_cast<NpcService>(button.index);
        if (service == NpcService::Mail)
            openPostbox(world);
        else if (service == NpcService::Auction) {
            if (button.objective && std::cmp_less(*button.objective, speaker->auctions.size()))
                openAuctionHouse(world,
                                 speaker->auctions.at(static_cast<qsizetype>(*button.objective)));
        } else {
            // A Lua handler may immediately close the selected service.
            static_cast<void>(world.selectService(service));
        }
    } else if ((button.control == Control::NpcAnswer && npc.selectCue(button.index)) ||
               (button.control == Control::NpcReturn && npc.returnToStartCue())) {
        world.announceTalk("EVENT_INTERACTION_STARTED");
    }
    update();
}

} // namespace aoui::emu
