#include "emu/world_services.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QStringView>

#include "emu/indexing.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_mounts.h"

namespace aoui::emu {
namespace {

[[nodiscard]] QString stockActionName(int number) {
    return QStringLiteral("action_%1").arg(number, 2, 10, QLatin1Char('0'));
}

[[nodiscard]] QString stockActionAlias(const QString& section, const QString& name) {
    if (section == u"Interface" && name == u"Interact")
        return QStringLiteral("context_01");
    constexpr QStringView prefix = u"ActionSlot";
    if (section != u"Interface" || !name.startsWith(prefix))
        return {};
    const auto suffix = QStringView(name).sliced(prefix.size());
    constexpr qsizetype maxDigits = 2;
    if (suffix.isEmpty() || suffix.size() > maxDigits || suffix.startsWith(u'0') ||
        !std::ranges::all_of(suffix, [](QChar digit) { return digit >= u'0' && digit <= u'9'; }))
        return {};
    const int number = suffix.toInt();
    return number <= ServiceWorld::kStockActionBinds ? stockActionName(number) : QString{};
}

[[nodiscard]] std::optional<FixtureBind> takeBind(FixtureBindSection& section, const QString& name) {
    const auto found = std::ranges::find(section.binds, name, &FixtureBind::sysName);
    if (found == section.binds.end())
        return std::nullopt;
    FixtureBind binding = *found;
    std::erase_if(section.binds, [&](const FixtureBind& candidate) { return candidate.sysName == name; });
    return binding;
}

[[nodiscard]] bool keyAssigned(const std::vector<FixtureBindSection>& sections, const QString& key) {
    const auto native = std::ranges::find(sections, QStringLiteral("mission_actions"),
                                          &FixtureBindSection::sysName);
    return std::ranges::any_of(sections, [&](const FixtureBindSection& section) {
        return std::ranges::any_of(section.binds, [&](const FixtureBind& candidate) {
            if (!candidate.keys.contains(key, Qt::CaseInsensitive))
                return false;
            // A native fixture binding supersedes its legacy alias even
            // before setup reaches that slot and removes the old record.
            const auto alias = stockActionAlias(section.sysName, candidate.sysName);
            return alias.isEmpty() || native == sections.end() ||
                   !std::ranges::contains(native->binds, alias, &FixtureBind::sysName);
        });
    });
}

} // namespace

int ServiceWorld::unread() const {
    return static_cast<int>(std::ranges::count(mail_, false, &FixtureMail::read));
}

void ServiceWorld::loadMail(ItemWorld& items) {
    for (auto& entry : mail_) {
        for (auto& description : entry.items) {
            if (std::cmp_greater_equal(entry.attachments.size(), kMaxMailItems))
                break;
            entry.attachments.emplace(static_cast<int>(entry.attachments.size()),
                                      items.addLoose(std::move(description)));
        }
        entry.items.clear();
        entry.hasItems = entry.hasItems || !entry.attachments.empty();
    }
}

FixtureMail* ServiceWorld::letter(std::size_t id) {
    const auto found = std::ranges::find(mail_, id, &FixtureMail::id);
    return found == mail_.end() ? nullptr : &*found;
}

const FixtureMail* ServiceWorld::letter(std::size_t id) const {
    const auto found = std::ranges::find(mail_, id, &FixtureMail::id);
    return found == mail_.end() ? nullptr : &*found;
}

std::span<const FixtureMail> ServiceWorld::requestedMail() const {
    if (!requested_ || from_ >= mail_.size())
        return {};
    return std::span{mail_}.subspan(from_, std::min(count_, mail_.size() - from_));
}

const FixtureBindSection* ServiceWorld::section(const QString& sysName) const {
    const auto found = std::ranges::find(bindings_, sysName, &FixtureBindSection::sysName);
    return found == bindings_.end() ? nullptr : &*found;
}

const FixtureBind* ServiceWorld::bind(const QString& sectionName, const QString& name) const {
    const auto lookup = [this](const QString& nameOfSection, const QString& nameOfBind) -> const FixtureBind* {
        const auto* where = section(nameOfSection);
        if (where == nullptr)
            return nullptr;
        const auto found = std::ranges::find(where->binds, nameOfBind, &FixtureBind::sysName);
        return found == where->binds.end() ? nullptr : &*found;
    };
    if (const auto* direct = lookup(sectionName, name))
        return direct;
    const auto alias = stockActionAlias(sectionName, name);
    return alias.isEmpty() ? nullptr : lookup(QStringLiteral("mission_actions"), alias);
}

void ServiceWorld::addDefaultBind(const QString& section, const QString& sectionName,
                                  const FixtureBind& value) {
    if (bind(section, value.sysName) != nullptr)
        return;
    for (auto* list : {&bindings_, &appliedBindings_, &defaultBindings_}) {
        auto unassigned = value;
        unassigned.keys.removeIf([list](const QString& key) { return keyAssigned(*list, key); });
        const auto found = std::ranges::find(*list, section, &FixtureBindSection::sysName);
        if (found == list->end())
            list->push_back({.sysName = section, .name = sectionName, .binds = {unassigned}});
        else
            found->binds.push_back(std::move(unassigned));
    }
}

void ServiceWorld::addStockActionBind(int slot, const QString& sectionName, const FixtureBind& fallback) {
    if (slot < 0 || slot >= kStockActionBinds)
        return;
    addMissionBind(stockActionName(slot + 1), sectionName, fallback);
}

void ServiceWorld::addMissionBind(const QString& nativeName, const QString& sectionName,
                                  const FixtureBind& fallback) {
    const QString nativeSection = QStringLiteral("mission_actions");
    for (auto* list : {&bindings_, &appliedBindings_, &defaultBindings_}) {
        const auto legacySection = std::ranges::find(*list, QStringLiteral("Interface"),
                                                     &FixtureBindSection::sysName);
        auto legacy = legacySection == list->end() ? std::nullopt : takeBind(*legacySection, fallback.sysName);
        // Keep the legacy Lua section discoverable even if only the action bar was imported.
        if (legacySection == list->end())
            list->push_back({.sysName = QStringLiteral("Interface"), .name = sectionName, .binds = {}});
        const auto native = std::ranges::find(*list, nativeSection, &FixtureBindSection::sysName);
        if (native != list->end() && std::ranges::contains(native->binds, nativeName, &FixtureBind::sysName))
            continue;

        auto value = fallback;
        if (legacy) {
            // Interact's generated label describes talking, only one of the
            // actions that can occupy context_01. Keep the client's label.
            if (legacy->sysName == u"Interact")
                value.keys = std::move(legacy->keys);
            else
                value = std::move(*legacy);
        } else
            value.keys.removeIf([list](const QString& key) { return keyAssigned(*list, key); });
        value.sysName = nativeName;
        auto& destination = native == list->end()
            ? list->emplace_back(FixtureBindSection{.sysName = nativeSection, .name = sectionName, .binds = {}})
            : *native;
        destination.binds.push_back(std::move(value));
    }
}

bool ActionPanel::clear() {
    const ActionPanel empty;
    if (*this == empty)
        return false;
    *this = empty;
    return true;
}

const PanelAction* ActionPanel::action(int slot) const {
    const auto* entry = atOrNull(actions_, slot);
    return entry && *entry ? &**entry : nullptr;
}

bool ActionPanel::bindAction(int slot, PanelAction action) {
    auto* entry = atOrNull(actions_, slot);
    if (!entry || *entry == action)
        return false;
    *entry = action;
    configured_ = true;
    return true;
}

bool ActionPanel::clearAction(int slot) {
    auto* entry = atOrNull(actions_, slot);
    if (!entry || !*entry)
        return false;
    entry->reset();
    configured_ = std::ranges::any_of(actions_, &std::optional<PanelAction>::has_value);
    return true;
}

bool ActionPanel::swapActions(int from, int to) {
    auto* one = atOrNull(actions_, from);
    auto* other = atOrNull(actions_, to);
    if (!one || !other || *one == *other)
        return false;
    one->swap(*other);
    return true;
}

namespace {

[[nodiscard]] std::optional<PanelAction>
fixtureAction(const FixtureAction& action, const WorldFixture& fixture, const ItemWorld& items) {
    switch (action.type) {
    case ActionType::Spell:
        for (const auto& [at, spell] : std::views::enumerate(fixture.spells))
            if (spell.sysName == action.sysName)
                return PanelAction{.type = action.type, .index = static_cast<std::size_t>(at)};
        break;
    case ActionType::Item:
        if (const auto id = items.idBySysName(action.sysName))
            return PanelAction{.type = action.type, .index = index(*id)};
        break;
    case ActionType::Emote:
        for (const auto& [at, emote] : std::views::enumerate(fixture.emotes))
            if (emote.sysName == action.sysName)
                return PanelAction{.type = action.type, .index = static_cast<std::size_t>(at)};
        break;
    case ActionType::Metamorph:
        if (const auto id = fixture.stable.metamorph; id && atOrNull(fixture.stable.mounts, *id))
            return PanelAction{.type = action.type, .index = *id};
        break;
    case ActionType::Mount:
    case ActionType::MountSkin:
        for (const auto& [at, mount] : std::views::enumerate(fixture.stable.mounts)) {
            const auto id = static_cast<std::size_t>(at);
            if (action.type == ActionType::Mount && mount.sysName == action.sysName)
                return PanelAction{.type = action.type, .index = id};
            if (action.type == ActionType::MountSkin)
                for (const auto& [skinAt, skin] : std::views::enumerate(mount.skins))
                    if (skin.sysName == action.sysName)
                        return PanelAction{.type = action.type,
                                           .index = id,
                                           .skin = static_cast<std::size_t>(skinAt)};
        }
        break;
    case ActionType::Macro:
        break;
    }
    return std::nullopt;
}

// V2 records carry a slot byte and a typed semantic key, never a native object index.
constexpr QByteArrayView kPanelVersion = "aoui:panel:2:";
constexpr qsizetype kDigestBytes = 32; // SHA-256
constexpr qsizetype kRecordBytes = 1 + kDigestBytes;
constexpr qsizetype kTagChars = 2 * kDigestBytes;
static_assert(kPanelVersion.size() + kTagChars + 1 + 2 * kRecordBytes * ActionPanel::kSlots <=
              ServiceWorld::kMaxPanelBytes);

[[nodiscard]] QByteArray panelTag(QByteArrayView body, QByteArrayView className) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(kPanelVersion);
    hash.addData(className);
    hash.addData(":");
    hash.addData(body);
    return hash.result().toHex();
}

[[nodiscard]] QByteArray namedKey(ActionType type, const QString& name,
                                  const QString& parent = {}) {
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << enumName(kActionTypeNames, type) << name << parent;
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

enum class StackOrigin : quint8 { Loose, Bag, Worn };
struct StackAddress {
    StackOrigin origin = StackOrigin::Loose;
    ItemContainer container = ItemContainer::Inventory;
    int slot{};
};

[[nodiscard]] QByteArray stackKey(const FixtureItem& item, StackAddress address) {
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << enumName(kActionTypeNames, ActionType::Item) << std::to_underlying(address.origin)
        << enumName(kItemContainerNames, address.container) << static_cast<qint32>(address.slot)
        << item.sysName << item.resourceId << item.fixtureFingerprint << item.name
        << static_cast<qint32>(item.count) << static_cast<qint32>(item.level)
        << std::to_underlying(item.quality) << item.bound << item.cursed;
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

// The other catalogues are immutable for the run. Item ids are never reused
// either, but a stack which has been spent no longer supplies an action.
[[nodiscard]] bool stillAvailable(PanelAction action, const ItemWorld& items) {
    if (action.type != ActionType::Item)
        return true;
    const auto all = items.entries();
    const auto* item = atOrNull(all, action.index);
    return item != nullptr && item->count > 0;
}

} // namespace

ServiceWorld::ServiceWorld(const WorldFixture& fixture)
    : mail_(fixture.mail), bindings_(fixture.bindings), defaultBindings_(bindings_),
      appliedBindings_(bindings_), emotes_(fixture.emotes) {
    std::size_t id = 0;
    for (auto& entry : mail_)
        entry.id = id++;
}

void ServiceWorld::indexPanelAction(PanelAction action, const QByteArray& identity) {
    auto [it, inserted] = actionsByKey_.try_emplace(identity, action);
    if (inserted)
        keysByAction_.emplace(action, identity);
    else if (it->second && *it->second != action) {
        // Never pick the first of several indistinguishable objects.
        keysByAction_.erase(*it->second);
        it->second.reset();
    }
}

void ServiceWorld::indexPanelItems(const WorldFixture& fixture, const ItemWorld& items) {
    // Capture the *initial* address. Moving or wearing a stack changes neither
    // its key nor its object id; reordering fixture declarations changes only the id.
    std::map<ItemId, StackAddress> addresses;
    for (const auto& bag : fixture.containers)
        for (const int slot : bag.filled | std::views::keys)
            if (const auto id = items.at(bag.slotType, slot))
                addresses.emplace(*id, StackAddress{.origin = StackOrigin::Bag,
                                                    .container = bag.slotType,
                                                    .slot = slot});
    for (const auto& dress : fixture.equipment)
        for (const auto slot : dress.worn | std::views::keys)
            if (const auto id = items.worn(dress.slotType, slot))
                addresses.emplace(*id, StackAddress{.origin = StackOrigin::Worn,
                                                    .container = dress.slotType,
                                                    .slot = std::to_underlying(slot)});
    for (const auto& [at, item] : std::views::enumerate(items.entries())) {
        const auto where = addresses.find(static_cast<ItemId>(at));
        const auto address = where != addresses.end() ? where->second : StackAddress{};
        indexPanelAction({.type = ActionType::Item, .index = static_cast<std::size_t>(at)},
                         stackKey(item, address));
    }
}

void ServiceWorld::indexPanelActions(const WorldFixture& fixture, const ItemWorld& items) {
    const auto add = [this](PanelAction action, const QString& name, const QString& parent = {}) {
        if (!name.isEmpty())
            indexPanelAction(action, namedKey(action.type, name, parent));
    };
    for (const auto& [at, spell] : std::views::enumerate(fixture.spells))
        add({.type = ActionType::Spell, .index = static_cast<std::size_t>(at)}, spell.sysName);
    for (const auto& [at, emote] : std::views::enumerate(emotes_))
        add({.type = ActionType::Emote, .index = static_cast<std::size_t>(at)}, emote.sysName);
    for (const auto& [at, mount] : std::views::enumerate(fixture.stable.mounts)) {
        const auto id = static_cast<std::size_t>(at);
        if (mount.sysName.isEmpty())
            continue;
        add({.type = ActionType::Mount, .index = id}, mount.sysName);
        if (fixture.stable.metamorph == id)
            add({.type = ActionType::Metamorph, .index = id}, mount.sysName);
        for (const auto& [skinAt, skin] : std::views::enumerate(mount.skins))
            add({.type = ActionType::MountSkin,
                 .index = id,
                 .skin = static_cast<std::size_t>(skinAt)},
                skin.sysName, mount.sysName);
    }
    indexPanelItems(fixture, items);
}

void ServiceWorld::seedPanels(const WorldFixture& fixture, const ItemWorld& items, int initialBuild,
                              const QString& className) {
    panelClass_ = className.toUtf8();
    indexPanelActions(fixture, items);
    const auto fill = [&](ActionPanel& panel, const std::vector<FixtureAction>& entries) {
        for (const auto& entry : entries)
            if (const auto action = fixtureAction(entry, fixture, items))
                static_cast<void>(
                    panel.bindAction(entry.slot, *action)); // Duplicate slots coalesce.
    };
    fill(panelFor(initialBuild), fixture.actions);
    for (auto&& [build, panel] : std::views::enumerate(panels_)) {
        const auto it = std::ranges::find(fixture.actionPanels, build, &FixturePanel::build);
        if (it == fixture.actionPanels.end())
            continue;
        fill(panel, it->actions);
        // An explicitly stored, empty layout is distinct from a missing layout.
        // An opaque fixture label is not proof that two worlds describe the same slots.
        if (!it->data.isEmpty())
            panel.configured_ = true;
    }
}

QByteArray ServiceWorld::savePanel(int build, const ItemWorld& items) const {
    const auto* panel = atOrNull(panels_, build);
    if (!panel || !panel->configured_)
        return {};
    QByteArray records;
    for (const auto& [slot, entry] : std::views::enumerate(panel->actions_)) {
        if (!entry)
            continue;
        const auto it = keysByAction_.find(*entry);
        if (it == keysByAction_.end() || !stillAvailable(*entry, items))
            return {};
        records.append(static_cast<char>(slot)).append(it->second);
    }
    const QByteArray body = records.toHex();
    return kPanelVersion + panelTag(body, panelClass_) + ':' + body;
}

bool ServiceWorld::loadPanel(int build, QByteArrayView data, const ItemWorld& items) {
    auto* target = atOrNull(panels_, build);
    if (!target || data.size() > kMaxPanelBytes || !data.startsWith(kPanelVersion))
        return false;
    const auto frame = data.sliced(kPanelVersion.size());
    if (frame.size() <= kTagChars || frame.at(kTagChars) != ':')
        return false;
    const auto body = frame.sliced(kTagChars + 1);
    if (body.size() % (2 * kRecordBytes) != 0 || body.size() > 2 * kRecordBytes * kActionSlots ||
        frame.first(kTagChars) != panelTag(body, panelClass_))
        return false;
    const QByteArray records = QByteArray::fromHex(body.toByteArray());
    if (records.toHex() != body) // fromHex alone skips non-hex bytes.
        return false;
    ActionPanel decoded;
    decoded.configured_ = true;
    int previous = -1;
    for (qsizetype at = 0; at < records.size(); at += kRecordBytes) {
        const int slot = static_cast<unsigned char>(records.at(at));
        if (slot <= previous || slot >= kActionSlots)
            return false;
        previous = slot;
        const auto found = actionsByKey_.find(records.sliced(at + 1, kDigestBytes));
        if (found == actionsByKey_.end() || !found->second ||
            !stillAvailable(*found->second, items) || !decoded.bindAction(slot, *found->second))
            return false;
    }
    if (*target == decoded)
        return false;
    *target = decoded;
    return true;
}

// ---- the rebinding flow -----------------------------------------------------

namespace {

// The bind at (section, name) in a list, mutable. Written once and used by both
// the const reader above and the writers below, so that "which bind" means the
// same thing in all of them.
[[nodiscard]] FixtureBind* findBind(std::vector<FixtureBindSection>& sections,
                                    const QString& section, const QString& name) {
    for (FixtureBindSection& one : sections) {
        if (one.sysName != section)
            continue;
        for (FixtureBind& bind : one.binds)
            if (bind.sysName == name)
                return &bind;
    }
    return nullptr;
}

} // namespace

std::optional<std::uint64_t> ServiceWorld::startRebind(const QString& section,
                                                      const QString& bind, int index) {
    const auto* found = this->bind(section, bind);
    if (index < 0 || found == nullptr)
        return std::nullopt;
    session_ = RebindSession{.section = found->sysName == bind ? section : QStringLiteral("mission_actions"),
                             .bind = found->sysName, .index = index,
                             .id = ++lastRebindId_};
    return session_->id;
}

bool ServiceWorld::deliverRebindKey(const QString& key) {
    if (!session_.has_value() || key.isEmpty())
        return false;
    session_->key = key;
    return true;
}

const FixtureBind* ServiceWorld::rebindConflict(QString& section) const {
    if (!hasRebind())
        return nullptr;
    for (const FixtureBindSection& one : bindings_)
        for (const FixtureBind& bind : one.binds) {
            // The bind being rebound is not in conflict with itself.
            if (one.sysName == session_->section && bind.sysName == session_->bind)
                continue;
            if (!bind.keys.contains(session_->key, Qt::CaseInsensitive))
                continue;
            section = one.sysName;
            return &bind;
        }
    return nullptr;
}

bool ServiceWorld::applyRebind() {
    if (!hasRebind())
        return false;
    FixtureBind* const bind = findBind(bindings_, session_->section, session_->bind);
    if (bind == nullptr) {
        session_.reset();
        return false;
    }
    // "таблица keys содержит только непустые элементы" -- a slot past the end
    // appends rather than leaving a hole, which is what the client's own list of
    // combinations looks like.
    if (QString* const slot = atOrNull(bind->keys, session_->index))
        *slot = session_->key;
    else
        bind->keys.append(session_->key);
    session_.reset();
    return true;
}

bool ServiceWorld::removeBind(const QString& section, const QString& bind, int index) {
    const auto* resolved = this->bind(section, bind);
    if (resolved == nullptr)
        return false;
    const auto resolvedSection = resolved->sysName == bind ? section : QStringLiteral("mission_actions");
    auto* const found = findBind(bindings_, resolvedSection, resolved->sysName);
    if (found == nullptr || index < 0 || index >= found->keys.size())
        return false;
    found->keys.removeAt(index);
    return true;
}

void ServiceWorld::applyBindings(Capture capture) {
    appliedBindings_ = bindings_;
    if (capture == Capture::Cancel)
        cancelRebind();
}

void ServiceWorld::cancelBindings(Capture capture) {
    bindings_ = appliedBindings_;
    if (capture == Capture::Cancel)
        cancelRebind();
}

void ServiceWorld::resetBindingsToDefault(Capture capture) {
    bindings_ = defaultBindings_;
    if (capture == Capture::Cancel)
        cancelRebind();
}


bool ServiceWorld::openMailBox() {
    // "Только в этом режиме можно открыть (активировать) почтовый ящик."
    if (!atPostbox_ || boxOpen_)
        return false;
    boxOpen_ = true;
    return true;
}

void ServiceWorld::closeMailBox() {
    boxOpen_ = false;
    // The page a shut box handed out is not one to go on reading.
    requested_ = false;
}

void ServiceWorld::requestMails(std::size_t from, std::size_t count) {
    requested_ = true;
    from_ = from;
    count_ = count;
}

bool ServiceWorld::deleteMail(std::size_t id) {
    if (std::erase_if(mail_, [id](const FixtureMail& entry) { return entry.id == id; }) == 0)
        return false;
    forgetMailRequest();
    return true;
}

std::vector<std::size_t> ServiceWorld::tickTimers(std::int64_t deltaMs) {
    std::vector<std::size_t> expired;
    if (deltaMs <= 0)
        return expired;
    for (std::size_t at = mail_.size(); at-- > 0;) {
        FixtureMail& letter = mail_.at(at);
        if (letter.remainingMs <= 0)
            continue; // no countdown recorded (the header says why zero is not "due")
        letter.remainingMs = std::max<std::int64_t>(0, letter.remainingMs - deltaMs);
        if (letter.remainingMs == 0)
            expired.push_back(letter.id);
    }
    return expired;
}

} // namespace aoui::emu
