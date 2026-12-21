#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <variant>

#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/client_hud.h"
#include "emu/host_world.h"
#include "emu/indexing.h"
#include "emu/reaction_bus.h"
#include "emu/world_fixture.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"

namespace aoui::emu {
namespace {

constexpr std::array kBookmarkNames{"Spells", "Abilities", "Halo", "Family", "Other"};
constexpr auto kPagesPerSpread = 2;

} // namespace

void ClientHud::setupSpellbook(model::Widget&) {
    static_assert(kBookTabs == kBookmarkNames.size());
    auto* const book = window(Window::Spellbook);
    auto* const bookmarks = at(book, {"Bookmarks"});
    for (const auto& [i, name] : std::views::enumerate(kBookmarkNames)) {
        auto* const tab = at(bookmarks, {name});
        bookTabs_.at(static_cast<std::size_t>(i)) = tab;
        action(tab, Control::SpellbookTab, static_cast<int>(i));
        show(tab, true);
    }
    show(at(bookmarks, {"LongTime"}), false);
    show(at(bookmarks, {"Premium"}), false);
    action(at(book, {"Pagemarks", "Left"}), Control::SpellbookTurn, -1);
    action(at(book, {"Pagemarks", "Right"}), Control::SpellbookTurn, 1);
    show(at(book, {"Tube"}), false);
    show(at(book, {"Tongue"}), false);

    auto* const page = at(book, {"SpellPage"});
    for (auto&& [i, row] : std::views::enumerate(bookRows_)) {
        row = {};
        row.root = at(page, {std::format("Spell{:02}", i + 1)});
        if (row.root == nullptr)
            continue;
        row.label = at(row.root, {"Label"});
        if (auto* const slot = at(row.root, {"Slot"}))
            row.slot = slotWidget(*slot);
        for (const auto* name : {"Cooldown", "Prepared", "Countdown"})
            show(at(row.root, {"Slot", "Frame", name}), false);
        show(at(row.root, {"Tag"}), false);
        show(at(row.root, {"Slot", "Blink"}), false);
        show(at(row.root, {"Slot", "Autocast"}), false);
        show(at(row.root, {"Slot", "TopLeftIcon"}), false);
        action(row.root, Control::SpellbookEntry, static_cast<int>(i));
    }
    auto* const empty = page == nullptr ? nullptr : label(*page, "Empty");
    emptyBook_ = empty;
    if (empty != nullptr) {
        using enum model::WidgetAlign;
        empty->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
        empty->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = 32.0F};
        empty->TextStyle.Align = model::WidgetTextStyleAlign::ALIGNY_MIDDLE;
        markup(empty, QStringLiteral("<body alignx=\"center\">%1</body>")
                          .arg(caption("No entries").toHtmlEscaped()));
    }

    for (auto& entries : bookEntries_)
        entries.clear();
    const auto& fixture = run_->world()->settings();
    const auto tabFor = [](SpellbookPage kind) -> BookTab {
        switch (kind) {
        case SpellbookPage::Normal:
            return BookTab::Spells;
        case SpellbookPage::Halo:
            return BookTab::Halo;
        case SpellbookPage::Family:
            return BookTab::Family;
        case SpellbookPage::Other:
            return BookTab::Other;
        }
        return BookTab::Spells;
    };
    for (const auto& [index, spell] : std::views::enumerate(fixture.spells)) {
        const auto pageType = spell.spellbookPage.value_or(
            spell.familyProgress ? SpellbookPage::Family : SpellbookPage::Normal);
        bookEntries_.at(static_cast<std::size_t>(tabFor(pageType)))
            .emplace_back(BookSpell{.index = static_cast<std::size_t>(index)});
    }
    for (const auto& ability : fixture.abilities)
        bookEntries_.at(static_cast<std::size_t>(BookTab::Abilities)).emplace_back(&ability);
    bookTab_ = BookTab::Spells;
    bookSpread_ = 0;
    updateSpellbook();
}

void ClientHud::updateSpellbook() {
    auto* const book = window(Window::Spellbook);
    if (!live(book))
        return;
    const auto tab = static_cast<std::size_t>(bookTab_);
    const auto& entries = bookEntries_.at(tab);
    const auto first = bookSpread_ * kBookRows;
    const auto leftPage = bookSpread_ * kPagesPerSpread + 1;
    const auto headingKey = std::string("SpellbookLabel") + kBookmarkNames.at(tab);
    const auto heading = stockText("Spellbook", headingKey, kBookmarkNames.at(tab));
    selectTabs(bookTabs_, tab);
    text(at(book, {"LabelLeft"}), heading);
    text(at(book, {"LabelRight"}), heading);
    show(at(book, {"Pagemarks", "Left"}), bookSpread_ > 0);
    show(at(book, {"Pagemarks", "Right"}), first + kBookRows < entries.size());
    text(at(book, {"Pagemarks", "PageLeft"}), QString::number(leftPage));
    text(at(book, {"Pagemarks", "PageRight"}), QString::number(leftPage + 1));
    show(emptyBook_, entries.empty());

    const auto& spells = run_->world()->settings().spells;
    for (const auto& [i, row] : std::views::enumerate(bookRows_)) {
        const auto* entry = atOrNull(entries, first + static_cast<std::size_t>(i));
        show(row.root, entry != nullptr);
        if (!live(row.root) || entry == nullptr)
            continue;
        const auto fillRow = [&](const QString& name, int rank, const QString& imageRef) {
            markup(row.label,
                   QStringLiteral("<body alignx=\"center\" aligny=\"middle\" color=\"0xff372a16\""
                                  " fontsize=\"18\">%1</body>")
                       .arg(name.toHtmlEscaped()));
            textValue(row.slot.count, rank > 0 ? QString::number(rank) : QString{});
            if (live(row.slot.icon)) {
                const auto* texture = resolveTexture_ && !imageRef.isEmpty()
                                          ? resolveTexture_(imageRef.toStdString())
                                          : nullptr;
                run_->binding().textures().set(*row.slot.icon, texture);
                show(row.slot.icon, texture != nullptr);
            }
        };
        if (const auto* spell = std::get_if<BookSpell>(entry)) {
            const auto& record = spells.at(spell->index);
            fillRow(record.name.isEmpty() ? record.sysName : record.name, record.rank,
                    record.imageRef);
        } else {
            const auto& record = *std::get<const FixtureAbility*>(*entry);
            fillRow(record.name.isEmpty() ? record.sysName : record.name, record.rank,
                    record.imageRef);
        }
    }
}

bool ClientHud::spellbookClick(Button button) {
    if (button.control == Control::SpellbookTab) {
        const auto tab = static_cast<BookTab>(button.index);
        if (bookTab_ == tab)
            return true;
        bookTab_ = tab;
        bookSpread_ = 0;
    } else {
        const auto& entries = bookEntries_.at(static_cast<std::size_t>(bookTab_));
        if (button.index < 0 && bookSpread_ > 0)
            --bookSpread_;
        else if (button.index > 0 && (bookSpread_ + 1) * kBookRows < entries.size())
            ++bookSpread_;
        else
            return false;
    }
    if (const auto* book = window(Window::Spellbook); live(book))
        cancelDragFrom(*book);
    updateSpellbook();
    return true;
}

const ClientHud::BookEntry* ClientHud::bookEntry(int index) const {
    const auto* row = atOrNull(bookRows_, index);
    if (row == nullptr || !shown(row->root))
        return nullptr;
    const auto& entries = bookEntries_.at(static_cast<std::size_t>(bookTab_));
    return atOrNull(entries, bookSpread_ * kBookRows + static_cast<std::size_t>(index));
}

TooltipRequest ClientHud::bookTooltip(int index) const {
    const auto* row = atOrNull(bookRows_, index);
    const auto* entry = bookEntry(index);
    if (row == nullptr || entry == nullptr)
        return {};
    if (const auto* spell = std::get_if<BookSpell>(entry))
        return spellTooltip(run_->world()->settings().spells.at(spell->index), row->root);
    const auto* ability = std::get<const FixtureAbility*>(*entry);
    return {.active = true,
            .name = ability->name.isEmpty() ? ability->sysName : ability->name,
            .description = ability->description,
            .rect = run_->layout().rectOf(*row->root)};
}

TooltipRequest ClientHud::spellTooltip(const FixtureSpell& spell,
                                       const model::Widget* anchor) const {
    QStringList details;
    if (spell.rank > 0)
        details.append(caption("Rank %1").arg(spell.rank));
    if (spell.range > 0.0)
        details.append(caption("Range %1").arg(spell.range));
    if (spell.cooldownMs > 0)
        details.append(
            caption("Cooldown %1 s").arg(static_cast<double>(spell.cooldownMs) / 1000.0));
    if (!spell.description.isEmpty())
        details.append(spell.description);
    details.append(spell.casterConditions);
    details.append(spell.casterResources);
    details.append(spell.targetConditions);
    return {.active = true,
            .name = spell.name.isEmpty() ? spell.sysName : spell.name,
            .description = details.join(u'\n'),
            .rect = live(anchor) ? run_->layout().rectOf(*anchor) : std::nullopt};
}

} // namespace aoui::emu
