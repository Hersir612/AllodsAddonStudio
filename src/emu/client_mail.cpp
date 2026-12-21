#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "emu/addon_runtime.h"
#include "emu/client_caption.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/widget_binding.h"
#include "emu/widget_registry.h"
#include "emu/world_services.h"
#include "model/widget_align.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;

constexpr std::size_t kMailRows = 8;
constexpr float kMailStep = 58.0F;
constexpr std::int64_t kHour = 3'600'000;
enum class MailButton : std::uint8_t {
    Open,
    Check,
    All,
    First,
    Previous,
    Next,
    Last,
    Back,
    Money,
    Item,
    Take,
    Return,
    Delete,
    GroupTake,
    GroupDelete,
    Confirm,
    Cancel
};

void place(Widget* widget, float left, float top, float width, float height) {
    if (!widget)
        return;
    widget->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = left, .Size = width};
    widget->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = top, .Size = height};
}
} // namespace

void ClientHud::setupMail() {
    mail_ = {};
    auto* main = window(Window::Mail);
    const auto* record = run_->binding().registry().find(*main);
    auto* form = record ? record->parent : nullptr;
    auto* inbox = at(main, {"InBox"});
    auto* current = at(main, {"CurrentMessage"});
    const auto* sample = at(form, {"InBoxContainerItem"});
    const auto* attachment = at(form, {"CurrentMessageAttachmentItem"});
    if (!inbox || !current || !sample || !attachment)
        return;
    main->PickChildrenOnly = true;
    for (auto* side : {inbox, current})
        side->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 583.0F};
    for (const auto* name : {"InBoxControlOptions", "BottomTabs", "NewMessage"})
        show(at(main, {name}), false);
    const auto bindButton = [&](Widget* widget, MailButton kind,
                                std::optional<std::size_t> row = {}) {
        action(widget, Control::Mail, static_cast<int>(kind), row);
    };
    action(at(inbox, {"GoldenCorner", "CornerCross"}), Control::WindowClose,
           static_cast<int>(Window::Mail));
    bindButton(at(current, {"GoldenCorner", "CornerCross"}), MailButton::Back);
    auto* page = at(inbox, {"Container", "Controls"});
    bindButton(at(page, {"LeftDouble"}), MailButton::First);
    bindButton(at(page, {"Left"}), MailButton::Previous);
    bindButton(at(page, {"Right"}), MailButton::Next);
    bindButton(at(page, {"RightDouble"}), MailButton::Last);
    place(at(page, {"Pages"}), 85, 2, 170, 22);
    for (std::size_t i = 0; i < kMailRows; ++i) {
        auto* row = copy(*inbox, *sample, std::format("Mail{:02}", i + 1));
        place(row, 20, 36 + kMailStep * static_cast<float>(i), 356, kMailStep);
        bindButton(row, MailButton::Open, i);
        bindButton(at(row, {"CheckBox"}), MailButton::Check, i);
        show(at(row, {"Locked"}), false);
        show(at(row, {"Slot"}), false);
        place(at(row, {"From"}), 38, 6, 233, 22);
        place(at(row, {"Subject"}), 38, 29, 310, 22);
        place(at(row, {"LifeTime"}), 274, 6, 78, 22);
    }
    auto* controls = at(inbox, {"Controls"});
    bindButton(at(controls, {"CheckBox"}), MailButton::All);
    bindButton(at(controls, {"Action"}), MailButton::GroupTake);
    show(at(controls, {"Arrow"}), false);
    auto* remove = at(current, {"Controls", "Delete"});
    if (controls && remove) {
        auto* group = copy(*controls, *remove, "Delete");
        place(group, 191, 2, 158, 30);
        bindButton(group, MailButton::GroupDelete);
    }
    bindButton(remove, MailButton::Delete);
    bindButton(at(current, {"Controls", "Return"}), MailButton::Return);
    bindButton(at(current, {"Controls", "Reply"}), MailButton::Take);
    markup(at(current, {"Controls", "Reply"}), clientHeading(caption("Take all")));
    markup(at(current, {"Controls", "Return"}), clientHeading(caption("Return")));
    markup(remove, clientHeading(caption("Delete")));
    markup(at(current, {"WindowHeader", "HeaderText"}), clientHeading(caption("Message")));
    place(at(current, {"Header", "From"}), 83, 7, 306, 22);
    place(at(current, {"Header", "Subject"}), 83, 29, 306, 22);
    auto* body = label(*current, "MessageText");
    body->TextStyle.multiline = true;
    body->TextStyle.wrapText = true;
    place(body, 36, 103, 350, 282);
    place(label(*current, "Attachments"), 33, 398, 360, 28);
    show(at(current, {"Bottom", "NoAttachments"}), false);
    if (remove) {
        auto* money = copy(*current, *remove, "Money");
        place(money, 24, 482, 150, 40);
        bindButton(money, MailButton::Money);
    }
    for (int i = 0; i < ServiceWorld::kMaxMailItems; ++i) {
        auto* item = copy(*current, *attachment, std::format("Attachment{:02}", i + 1));
        if (!item)
            continue;
        constexpr int perRow = 6;
        const int row = i / perRow;
        place(item, 182.0F + 36.0F * static_cast<float>(i % perRow),
              464.0F + 35.0F * static_cast<float>(row), 34, 34);
        bindButton(item, MailButton::Item, static_cast<std::size_t>(i));
        show(at(item, {"TopLeftIcon"}), false);
        show(at(item, {"StatIcon"}), false);
        mail_.attachments.push_back(slotWidget(*item));
    }
}

void ClientHud::updateMail() {
    auto* main = window(Window::Mail);
    if (!live(main))
        return;
    auto& service = run_->world()->services();
    if (!service.mailBoxOpen()) {
        mail_.selected.reset();
        mail_.checked.clear();
        mail_.confirmation.clear();
        mail_.page = 0;
        return;
    }
    auto* inbox = at(main, {"InBox"});
    auto* current = at(main, {"CurrentMessage"});
    const auto count = service.mail().size();
    const auto pages = count == 0 ? 1 : (count - 1) / kMailRows + 1;
    mail_.page = std::min(mail_.page, pages - 1);
    // Refresh the HUD's own page when a server change invalidates it. A Lua
    // request for a different range remains authoritative until invalidated.
    const auto first = mail_.page * kMailRows;
    if (!service.mailRequested())
        service.requestMails(first, kMailRows);
    markup(at(inbox, {"WindowHeader", "HeaderText"}),
           clientHeading(caption("Inbox (%1)").arg(service.unread())));
    markup(at(inbox, {"Container", "Controls", "Pages"}),
           clientHeading(QStringLiteral("%1 / %2").arg(mail_.page + 1).arg(pages)));
    mail_.rows.clear();
    auto& registry = run_->binding().registry();
    for (std::size_t i = 0; i < kMailRows; ++i) {
        auto* row = at(inbox, {std::format("Mail{:02}", i + 1)});
        const auto* letter = atOrNull(service.mail(), first + i);
        show(row, letter != nullptr);
        if (!letter)
            continue;
        mail_.rows.push_back(letter->id);
        show(at(row, {"Current"}), mail_.selected == letter->id);
        if (const auto* check = at(row, {"CheckBox"}))
            registry.setVariant(*check, std::ranges::contains(mail_.checked, letter->id) ? 1 : 0);
        const auto sender = letter->read ? letter->participantName
                                         : QStringLiteral("● %1").arg(letter->participantName);
        markup(at(row, {"From"}), clientParchmentText(sender));
        markup(at(row, {"Subject"}), clientParchmentText(letter->subject));
        const auto hours = letter->remainingMs / kHour;
        const auto lifetime = letter->remainingMs <= 0 ? QString{}
                              : hours >= 24            ? caption("%1 d").arg(hours / 24)
                                                       : caption("%1 h").arg(hours);
        markup(at(row, {"LifeTime"}), clientParchmentText(lifetime));
    }
    const auto absent = [this](std::size_t id) { return !std::ranges::contains(mail_.rows, id); };
    std::erase_if(mail_.checked, absent);
    if (std::ranges::any_of(mail_.confirmation, absent))
        mail_.confirmation.clear();
    if (mail_.selected && absent(*mail_.selected))
        mail_.selected.reset();
    auto* controls = at(inbox, {"Controls"});
    const auto pending = !mail_.confirmation.empty();
    const auto prompt = mail_.returning ? caption("Return mail?") : caption("Delete mail?");
    markup(at(controls, {"Action"}), clientHeading(pending ? prompt : caption("Take selected")));
    markup(at(controls, {"Delete"}),
           clientHeading(pending ? caption("Cancel") : caption("Delete selected")));
    if (const auto* check = at(controls, {"CheckBox"}))
        registry.setVariant(
            *check, !mail_.rows.empty() && mail_.rows.size() == mail_.checked.size() ? 1 : 0);
    const auto* letter = mail_.selected ? service.letter(*mail_.selected) : nullptr;
    show(current, letter != nullptr);
    if (!letter)
        return;
    text(at(current, {"Header", "From"}), letter->participantName);
    text(at(current, {"Header", "Subject"}), letter->subject);
    markup(at(current, {"MessageText"}), clientParchmentText(letter->body));
    show(at(current, {"Controls", "Return"}), letter->returnAllowed);
    auto* money = at(current, {"Money"});
    show(money, letter->money > 0);
    markup(money, clientHeading(caption("%1 copper").arg(letter->money)));
    QStringList names;
    for (auto&& [i, cell] : std::views::enumerate(mail_.attachments)) {
        const auto found = letter->attachments.find(static_cast<int>(i));
        const auto present = found != letter->attachments.end();
        show(cell.widget, present);
        if (present) {
            updateSlot(cell, found->second);
            if (const auto* item = run_->world()->items().find(found->second))
                names.append(item->name);
        }
    }
    if (names.isEmpty() && letter->hasItems)
        names.append(caption("Attachment details unavailable"));
    markup(at(current, {"Attachments"}), clientParchmentText(names.join(QStringLiteral(", "))));
}

void ClientHud::mailClick(Button button) {
    auto& world = *run_->world();
    auto& box = world.services();
    if (!box.mailBoxOpen())
        return;
    using enum MailButton;
    auto command = static_cast<MailButton>(button.index);
    if (!mail_.confirmation.empty()) {
        if (command == GroupTake)
            command = Confirm;
        else if (command == GroupDelete)
            command = Cancel;
        else
            mail_.confirmation.clear();
    }
    const auto* row = button.objective ? atOrNull(mail_.rows, *button.objective) : nullptr;
    std::vector<std::size_t> ids;
    if (mail_.selected)
        ids.push_back(*mail_.selected);
    std::optional<MailOperation> operation;
    int slot = -1;
    switch (command) {
    case Open:
        if (row) {
            mail_.selected = *row;
            ids = {*row};
            if (const auto* letter = box.letter(*row); letter && !letter->read)
                operation = MailOperation::Read;
        }
        break;
    case Check:
        if (row && std::erase(mail_.checked, *row) == 0)
            mail_.checked.push_back(*row);
        break;
    case All:
        if (mail_.checked.size() == mail_.rows.size())
            mail_.checked.clear();
        else
            mail_.checked = mail_.rows;
        break;
    case First:
    case Previous:
    case Next:
    case Last: {
        const auto last = box.mail().empty() ? 0 : (box.mail().size() - 1) / kMailRows;
        if (command == First)
            mail_.page = 0;
        else if (command == Last)
            mail_.page = last;
        else if (command == Next && mail_.page < last)
            ++mail_.page;
        else if (command == Previous && mail_.page > 0)
            --mail_.page;
        world.requestMailPage(mail_.page * kMailRows, kMailRows);
        break;
    }
    case Back:
        mail_.selected.reset();
        break;
    case Money:
        operation = MailOperation::Money;
        break;
    case Item:
        if (button.objective && *button.objective < ServiceWorld::kMaxMailItems) {
            slot = static_cast<int>(*button.objective);
            operation = MailOperation::Items;
        }
        break;
    case Take:
        operation = MailOperation::Take;
        break;
    case Return:
    case Delete:
    case GroupDelete:
        mail_.returning = command == Return;
        mail_.confirmation = command == GroupDelete ? mail_.checked : ids;
        break;
    case GroupTake:
        ids = mail_.checked;
        operation = MailOperation::Take;
        break;
    case Confirm:
        ids = std::exchange(mail_.confirmation, {});
        operation = mail_.returning ? MailOperation::Return : MailOperation::Delete;
        break;
    case Cancel:
        mail_.confirmation.clear();
        break;
    }
    if (operation && world.operateMail(*operation, ids, slot))
        mail_.checked.clear();
    update();
}

} // namespace aoui::emu
