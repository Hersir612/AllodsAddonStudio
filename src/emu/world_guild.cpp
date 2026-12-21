#include "emu/world_guild.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "base/narrow_number.h" // addSaturating: sums arrive from an addon

namespace aoui::emu {

FixtureGuildTab* GuildWorld::storageTab(int index) {
    const auto found = std::ranges::find(guild_.storageTabs, index, &FixtureGuildTab::index);
    return found == guild_.storageTabs.end() ? nullptr : &*found;
}

std::optional<std::size_t> GuildWorld::avatarMember() const {
    for (const auto& [at, member] : std::views::enumerate(guild_.members))
        if (member.isAvatar)
            return static_cast<std::size_t>(at);
    return std::nullopt;
}

std::optional<std::size_t> GuildWorld::leader() const {
    // Rank 0 is the top of the ladder, so the leader is whoever holds the
    // lowest rank number -- not the first member in the list, which is only an
    // order the fixture happened to write them in. min_element keeps the first
    // of a tie, which is the member the hand-written scan used to pick.
    const auto best = std::ranges::min_element(guild_.members, {}, &FixtureGuildMember::rank);
    return best == guild_.members.end()
               ? std::nullopt
               : std::optional<std::size_t>(
                     static_cast<std::size_t>(best - guild_.members.begin()));
}

std::optional<std::size_t> GuildWorld::byName(const QString& name) const {
    const auto found = std::ranges::find(guild_.members, name, &FixtureGuildMember::name);
    return found == guild_.members.end()
               ? std::nullopt
               : std::optional<std::size_t>(
                     static_cast<std::size_t>(found - guild_.members.begin()));
}

// ---- the estate -------------------------------------------------------------

const FixtureGuildTalent* GuildWorld::talent(int field, int row, int column) const {
    for (const FixtureGuildTalent& cell : guild_.talents)
        if (cell.field == field && cell.row == row && cell.column == column)
            return &cell;
    return nullptr;
}

const FixtureGuildAbility* GuildWorld::ability(const QString& sysName) const {
    if (sysName.isEmpty())
        return nullptr;
    for (const FixtureGuildAbility& one : guild_.abilities)
        if (one.sysName == sysName)
            return &one;
    return nullptr;
}

std::int64_t GuildWorld::balanceOf(const QString& member) const {
    for (const auto& [name, balance] : guild_.balances)
        if (name == member)
            return balance;
    return 0;
}

bool GuildWorld::isStored(int field, int row, int column) const {
    return std::ranges::find(stored_, std::array<int, 3>{field, row, column}) != stored_.end();
}

bool GuildWorld::storeTalent(int field, int row, int column) {
    const FixtureGuildTalent* const cell = talent(field, row, column);
    if (cell == nullptr || cell->learned || cell->locked || cell->ability.isEmpty())
        return false;
    if (isStored(field, row, column))
        return false;
    stored_.push_back({field, row, column});
    return true;
}

bool GuildWorld::clearStored(std::optional<std::array<int, 3>> cell) {
    if (!cell.has_value()) {
        // "нет - если нужно сбросить ВСЕ вехи на изучение".
        const bool had = !stored_.empty();
        stored_.clear();
        return had;
    }
    const auto found = std::ranges::find(stored_, *cell);
    if (found == stored_.end())
        return false;
    stored_.erase(found);
    return true;
}

int GuildWorld::applyStored() {
    int learned = 0;
    for (const auto& [field, row, column] : stored_)
        for (FixtureGuildTalent& one : guild_.talents)
            if (one.field == field && one.row == row && one.column == column && !one.learned) {
                one.learned = true;
                ++learned;
            }
    stored_.clear();
    return learned;
}

bool GuildWorld::dropTalent(int field, int row, int column) {
    for (FixtureGuildTalent& one : guild_.talents)
        if (one.field == field && one.row == row && one.column == column && one.learned &&
            !one.start) {
            // A start cell is what the tree hangs from: forgetting it would
            // leave every cell above it learned and unreachable.
            one.learned = false;
            return true;
        }
    return false;
}

namespace {

// One ledger line, written the same way by all three writers that make one.
[[nodiscard]] FixtureGuildOperation ledgerLine(std::int64_t change, MoneyChangeReason reason,
                                               const QString& comment, const QString& actor,
                                               std::int64_t timeMs) {
    return FixtureGuildOperation{.balanceChange = change,
                                 .comment = comment,
                                 .reason = reason,
                                 .timeMs = timeMs,
                                 .actor = actor};
}

} // namespace

bool GuildWorld::transferMoney(std::int64_t sum, MoneyChangeReason reason,
                               MoneyDirection direction,
                               const QString& comment, const QString& actor,
                               std::int64_t timeMs) {
    const bool intoBank = direction == MoneyDirection::IntoBank;
    // "минимальное реальное ограничение по величине транзакции" -- the bank
    // refuses anything under it rather than rounding up to it.
    if (sum < guild_.bank.realMinimumTransaction || sum <= 0)
        return false;
    if (guild_.bank.maximumTransaction > 0 && sum > guild_.bank.maximumTransaction)
        return false;
    const std::int64_t change = intoBank ? sum : -sum;
    if (!intoBank && guild_.money < sum)
        return false;
    // The sum came from an addon as a number, so it can be INT64_MAX after
    // saturation (base/narrow_number.h) -- adding that to the treasury outright
    // is signed overflow. Saturating keeps the comparison and the write honest:
    // a preposterous deposit hits the ceiling instead of wrapping.
    if (intoBank && guild_.bank.maximumGuildMoney > 0 &&
        base::addSaturating(guild_.money, sum) > guild_.bank.maximumGuildMoney)
        return false;
    guild_.money = base::addSaturating(guild_.money, change);
    guild_.operations.insert(guild_.operations.begin(),
                             ledgerLine(change, reason, comment, actor, timeMs));
    return true;
}

bool GuildWorld::correctBalance(const QString& member, std::int64_t change,
                                const QString& comment, std::int64_t timeMs) {
    if (change == 0 || !byName(member).has_value())
        return false;
    for (auto& [name, balance] : guild_.balances)
        if (name == member) {
            balance = base::addSaturating(balance, change);
            guild_.operations.insert(
                guild_.operations.begin(),
                ledgerLine(change, MoneyChangeReason::Correction, comment, member, timeMs));
            return true;
        }
    guild_.balances.emplace_back(member, change);
    guild_.operations.insert(
        guild_.operations.begin(),
        ledgerLine(change, MoneyChangeReason::Correction, comment, member, timeMs));
    return true;
}

bool GuildWorld::raiseFunds(std::int64_t sum, const QString& comment, std::vector<int> ranks,
                            QStringList tabards, const QString& actor, std::int64_t timeMs) {
    if (sum <= 0)
        return false;
    FixtureGuildOperation line =
        ledgerLine(sum, MoneyChangeReason::TaxPayment, comment, actor, timeMs);
    line.ranks = std::move(ranks);
    line.tabards = std::move(tabards);
    guild_.operations.insert(guild_.operations.begin(), std::move(line));
    return true;
}

bool GuildWorld::setMinimumTransaction(std::int64_t minimum) {
    if (minimum == guild_.bank.realMinimumTransaction || minimum < guild_.bank.minimumTransaction ||
        minimum > guild_.bank.maximumTransaction)
        return false;
    guild_.bank.realMinimumTransaction = minimum;
    return true;
}

const FixtureGuildRank* GuildWorld::avatarRank() const {
    const auto avatar = avatarMember();
    return guild_.exists && avatar ? rank(at(*avatar)->rank) : nullptr;
}

bool GuildWorld::canEdit(GuildText field) const {
    const auto* actor = avatarRank();
    if (!actor)
        return false;
    const auto& rights = actor->rights;
    switch (field) {
    case GuildText::Message:
        return rights.contains(QStringLiteral("GUILD_MEMBER_RIGHT_MODIFY_MESSAGE")) ||
               rights.contains(QStringLiteral("GUILD_RIGHT_MESSAGE"));
    case GuildText::Description:
        return rights.contains(QStringLiteral("GUILD_MEMBER_RIGHT_MODIFY_DESCRIPTION"));
    case GuildText::Member:
        return rights.contains(QStringLiteral("GUILD_MEMBER_RIGHT_MODIFY_MEMBER_DESCRIPTION"));
    }
    return false;
}

int GuildWorld::textLimit(GuildText field) const {
    switch (field) {
    case GuildText::Message:
        return std::max(0, guild_.messageLimit);
    case GuildText::Description:
        return std::max(0, guild_.descriptionLimit);
    case GuildText::Member:
        return std::max(0, guild_.memberDescriptionLimit);
    }
    return 0;
}

bool GuildWorld::setText(GuildText field, const QString& text, std::optional<std::size_t> member) {
    if (!canEdit(field))
        return false;
    QString* destination = field == GuildText::Message ? &guild_.message : &guild_.description;
    if (field == GuildText::Member) {
        auto* entry = member ? at(*member) : nullptr;
        if (!entry)
            return false;
        destination = &entry->description;
    }
    // Preserve the emulator's truncation policy without splitting a UTF-16 pair.
    auto limited = text.left(textLimit(field));
    if (!limited.isEmpty() && limited.back().isHighSurrogate())
        limited.chop(1);
    if (*destination == limited)
        return false;
    *destination = std::move(limited);
    ++revision_;
    return true;
}

bool GuildWorld::canChangeRank(std::size_t member, int next) const {
    const auto* actor = avatarRank();
    const auto* target = at(member);
    if (!actor || !actor->rights.contains(QStringLiteral("GUILD_MEMBER_RIGHT_PROMOTE_DEMOTE")) ||
        !target || target->isAvatar || !rank(target->rank) || !rank(next) || target->rank == next ||
        leader() == member)
        return false;
    const int own = at(*avatarMember())->rank;
    return target->rank > own && next > own;
}

bool GuildWorld::changeRank(std::size_t member, int rank) {
    if (!canChangeRank(member, rank))
        return false;
    at(member)->rank = rank;
    ++revision_;
    return true;
}

bool GuildWorld::canDistributeTabard(std::size_t member) const {
    const FixtureGuildMember* const one = at(member);
    // A leader hands marks out, and not to itself: the two rules the client's
    // own button is greyed out by.
    const std::optional<std::size_t> leader = this->leader();
    return one != nullptr && leader.has_value() && at(*leader)->isAvatar && !one->isAvatar;
}

bool GuildWorld::distributeTabard(std::size_t member, const QString& tabard) {
    if (!canDistributeTabard(member) || tabard.isEmpty() || at(member)->sysTabardType == tabard)
        return false;
    auto& distributed = guild_.distributedTabards;
    const auto total = std::ranges::find(guild_.tabards, tabard, &std::pair<QString, int>::first);
    const auto used = std::ranges::find(distributed, tabard, &std::pair<QString, int>::first);
    const bool clear = tabard == QStringLiteral("ENUM_TabardType_None");
    if (!clear && (total == guild_.tabards.end() ||
                   total->second <= (used == distributed.end() ? 0 : used->second)))
        return false;
    for (auto& [name, count] : distributed)
        if (name == at(member)->sysTabardType && count > 0)
            --count;
    if (!clear) {
        if (used == distributed.end())
            distributed.emplace_back(tabard, 1);
        else
            ++used->second;
    }
    at(member)->sysTabardType = tabard;
    ++revision_;
    return true;
}

bool GuildWorld::create(const QString& name, const QString& leader, std::int64_t createdAt) {
    if (guild_.exists || name.trimmed().isEmpty() || leader.isEmpty())
        return false;
    FixtureGuild created;
    created.exists = true;
    created.name = name;
    created.creationTimeMs = createdAt;
    FixtureGuildRank head;
    head.sysName = QStringLiteral("Leader");
    head.name = QStringLiteral("Глава");
    head.rights = {QStringLiteral("GUILD_MEMBER_RIGHT_RECRUIT"),
                   QStringLiteral("GUILD_MEMBER_RIGHT_MODIFY_MESSAGE"),
                   QStringLiteral("GUILD_MEMBER_RIGHT_MODIFY_DESCRIPTION")};
    created.ranks.push_back(std::move(head));
    FixtureGuildMember member;
    member.isAvatar = true;
    member.name = leader;
    member.onlineStatus = QStringLiteral("ENUM_AvatarOnlineStatus_Online");
    created.members.push_back(std::move(member));
    guild_ = std::move(created);
    ++revision_;
    return true;
}

bool GuildWorld::createHall(const QString& name, const QString& bossName,
                            std::optional<int> bossIndex) {
    if (!guild_.exists || !guild_.hall.canCreate || guild_.hall.exists || name.trimmed().isEmpty())
        return false;
    if (bossIndex) {
        if (*bossIndex <= 0 || std::cmp_greater(*bossIndex, guild_.boss.variations.size()) ||
            bossName.trimmed().isEmpty())
            return false;
        const auto& choice = guild_.boss.variations.at(static_cast<std::size_t>(*bossIndex - 1));
        guild_.boss.exists = true;
        guild_.boss.name = choice.name;
        guild_.boss.description = choice.description;
        guild_.boss.selfName = bossName;
    }
    guild_.hall.exists = true;
    guild_.hall.canCreate = false;
    guild_.hall.name = name;
    ++revision_;
    return true;
}

bool GuildWorld::answerInvitation(bool accept) {
    if (guild_.invitedBy.isEmpty())
        return false;
    guild_.invitedBy.clear();
    // Accepting an invitation is the one way a run's avatar joins a guild; the
    // roster itself is the fixture's, so what changes here is that the guild
    // exists for this character at all.
    if (accept)
        guild_.exists = true;
    ++revision_;
    return true;
}

bool GuildWorld::selectBossAbilities(QStringList spells, QStringList abilities) {
    if (!guild_.boss.exists)
        return false;
    guild_.boss.selectedSpells = std::move(spells);
    guild_.boss.selectedAbilities = std::move(abilities);
    return true;
}

bool GuildWorld::rename(const QString& name) {
    if (!guild_.exists || !guild_.canRename || name.isEmpty() || name == guild_.name)
        return false;
    guild_.name = name;
    ++revision_;
    guild_.needRename = false;
    return true;
}

} // namespace aoui::emu
