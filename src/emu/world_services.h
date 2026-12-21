#pragma once

// The mail box, the key bindings, the action panel and the emote list.
//
// Four small services with one thing in common: each is a list the client keeps
// FOR the character rather than part of the world around them, and each is read
// and written by an addon that draws a panel over it. None owns geometry or
// combat state, which is why they share a file.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>

#include "emu/indexing.h"
#include "emu/world_items.h"
#include "reflect/enum_count.h"

namespace aoui::emu {

struct WorldFixture;


// "type: number (enum ACTION_TYPE_XXX)" -- what sits in an action slot. The
// names travel with the values because the world reports one.
enum class ActionType : std::uint8_t { Spell, Item, Emote, Mount, MountSkin, Macro, Metamorph };

inline constexpr std::array<const char*, 7> kActionTypeNames{
    "ACTION_TYPE_SPELL",     "ACTION_TYPE_ITEM",  "ACTION_TYPE_EMOTE",          "ACTION_TYPE_MOUNT",
    "ACTION_TYPE_MOUNTSKIN", "ACTION_TYPE_MACRO", "ACTION_TYPE_MOUNT_METAMORPH"};
static_assert(reflect::namesCoverEnum<ActionType>(kActionTypeNames), "one name per enumerator");

enum class MailOperation : std::uint8_t { Read, Take, Delete, TakeAndDelete, Return, Money, Items };

struct FixtureMail {
    QString subject;
    QString body;
    QString participantName; // sender, or recipient for a sent letter
    std::int64_t money = 0;
    bool read = false;
    bool hasItems = false;
    bool returnAllowed = true;
    std::vector<FixtureItem> items{};
    // Runtime identity survives erasure of earlier letters and attachment slots.
    std::size_t id{};
    std::map<int, ItemId> attachments{};
    // How long the letter has left in the box, which the client reports broken
    // into days/hours/minutes/seconds.
    std::int64_t remainingMs = 0;
};

struct FixtureBind {
    QString sysName;
    QString name;
    // "keys: table - список комбинаций клавиш бинда, индексация [0..]".
    QStringList keys;
    [[nodiscard]] friend bool operator==(const FixtureBind&, const FixtureBind&) = default;
};

struct FixtureBindSection {
    QString sysName;
    QString name;
    std::vector<FixtureBind> binds;
    [[nodiscard]] friend bool operator==(const FixtureBindSection&, const FixtureBindSection&) = default;
};

struct FixtureEmote {
    QString sysName;
    QString name;
    QString description;
    QStringList aliases; // the slash commands that play it
    bool hasMood = false;
    QString imageRef{};
    // The two lines the client writes into the chat when the emote is played:
    // one for an emote aimed at somebody, one for an emote aimed at nobody.
    QString textTarget;
    QString textNoTarget;
};

// A named slot in a fixture. Resolve it to a live id once the world exists.
struct FixtureAction {
    int slot = 0;
    ActionType type = ActionType::Spell;
    QString sysName{};
};

struct FixturePanel {
    int build{};
    QString data{};
    std::vector<FixtureAction> actions{};
};

// The index names a spellbook/stable/service entry or an actual item instance.
// A skin's identity includes its mount; two stacks sharing a resource stay distinct.
struct PanelAction {
    ActionType type{};
    std::size_t index{};
    std::size_t skin{};
    [[nodiscard]] friend auto operator<=>(PanelAction, PanelAction) = default;
};

class ActionPanel {
public:
    static constexpr int kSlots = 60;
    [[nodiscard]] const PanelAction* action(int slot) const;
    [[nodiscard]] bool bindAction(int slot, PanelAction action);
    [[nodiscard]] bool clearAction(int slot);
    [[nodiscard]] bool swapActions(int from, int to);
    [[nodiscard]] bool clear();
    [[nodiscard]] friend bool operator==(const ActionPanel&, const ActionPanel&) = default;

private:
    friend class ServiceWorld;
    std::array<std::optional<PanelAction>, kSlots> actions_{};
    bool configured_ = false;
};

// The rebinding flow: the client puts the UI into a listening mode, a key
// arrives, and the addon either applies it or throws it away.
//
// Modelled whole rather than as the two readers an addon polls, for the same
// reason the ready check is: half of this answers worse than none of it. An
// addon that sees IsWaitingRebind() true and never sees a key draws its "press
// a key" dialog forever.
struct RebindSession {
    QString section{};
    QString bind{};
    int index = 0;
    // The key the client recognised, empty while it is still listening.
    QString key{};
    std::uint64_t id = 0;
};

class ServiceWorld {
public:
    // The client's panel is this many slots; avatar.GetMaxActionCount says so.
    static constexpr int kActionSlots = ActionPanel::kSlots;
    static constexpr int kStoredBuilds = 10;
    static constexpr int kMaxPanelBytes = 4096;
    // "maxMailItemsCount" -- the same for every letter and every player.
    static constexpr int kMaxMailItems = 12;

    explicit ServiceWorld(const WorldFixture& fixture);

    [[nodiscard]] const std::vector<FixtureMail>& mail() const { return mail_; }
    [[nodiscard]] const std::vector<FixtureBindSection>& bindings() const { return bindings_; }
    [[nodiscard]] const std::vector<FixtureEmote>& emotes() const { return emotes_; }

    void loadMail(ItemWorld& items);
    [[nodiscard]] FixtureMail* letter(std::size_t id);
    [[nodiscard]] const FixtureMail* letter(std::size_t id) const;
    [[nodiscard]] int unread() const;
    [[nodiscard]] std::span<const FixtureMail> requestedMail() const;

    // ---- the postbox as a state machine ----
    //
    // Three states and the client walks all three: standing at the box's owner,
    // having opened it, and having asked the server for a page of letters.
    // "Операции можно выполнять только с АКТИВНЫМ почтовым ящиком", and
    // "открыть можно только в режиме взаимодействия".
    [[nodiscard]] bool mailBoxInteracting() const { return atPostbox_; }
    void setAtPostbox(bool there) { atPostbox_ = there; }
    [[nodiscard]] bool mailBoxOpen() const { return boxOpen_; }
    [[nodiscard]] bool openMailBox();
    void closeMailBox();

    // Which letters the last RequestMails asked for. "Пока запрос не будет
    // выполнен заново, GetMails будет возвращать nil" -- so an unasked box has
    // no list at all, which is a different answer from an empty one.
    [[nodiscard]] bool mailRequested() const { return requested_; }
    [[nodiscard]] std::size_t mailFrom() const { return from_; }
    [[nodiscard]] std::size_t mailCount() const { return count_; }
    void requestMails(std::size_t from, std::size_t count);
    // What EVENT_MAILBOX_CHANGED_ON_SERVER does to it: the page goes stale.
    void forgetMailRequest() { requested_ = false; }

    // "Попытка вернуть письмо отправителю" -- and a letter that has been
    // returned is gone from the box, which is why this removes it.
    [[nodiscard]] bool deleteMail(std::size_t index);

    // Virtual time passed: every letter that keeps a countdown comes down by
    // `deltaMs`. Returns the ones that ran out, DESCENDING, for the caller to
    // delete and announce (EVENT_MAILBOX_CHANGED_ON_SERVER carries no fields,
    // so one notice covers however many expired). A letter recorded at zero
    // keeps no countdown -- unlike a buff there is no duration field to say
    // "timed", so zero means untracked rather than due.
    [[nodiscard]] std::vector<std::size_t> tickTimers(std::int64_t deltaMs);

    [[nodiscard]] const FixtureBindSection* section(const QString& sysName) const;
    [[nodiscard]] const FixtureBind* bind(const QString& section, const QString& name) const;
    void addDefaultBind(const QString& section, const QString& sectionName, const FixtureBind& bind);
    static constexpr int kStockActionBinds = 48;
    void addStockActionBind(int slot, const QString& sectionName, const FixtureBind& fallback);
    void addMissionBind(const QString& nativeName, const QString& sectionName,
                        const FixtureBind& fallback);

    void seedPanels(const WorldFixture& fixture, const ItemWorld& items, int initialBuild,
                    const QString& className);
    [[nodiscard]] ActionPanel& panelFor(int build) {
        return panels_.at(static_cast<std::size_t>(build));
    }
    [[nodiscard]] QByteArray savePanel(int build, const ItemWorld& items) const;
    [[nodiscard]] bool loadPanel(int build, QByteArrayView data, const ItemWorld& items);

    // ---- the rebinding flow -------------------------------------------------
    [[nodiscard]] bool waitingRebind() const { return session_.has_value(); }
    [[nodiscard]] bool hasRebind() const {
        return session_.has_value() && !session_->key.isEmpty();
    }
    [[nodiscard]] const RebindSession* rebind() const {
        return session_.has_value() ? &*session_ : nullptr;
    }

    // Starts listening for a key on one bind. Refuses a bind the sections do not
    // have: the client has nothing to rebind there, and an addon that got a
    // "listening" answer for it would wait for a key that can never land.
    [[nodiscard]] std::optional<std::uint64_t> startRebind(const QString& section,
                                                           const QString& bind, int index);
    // The key the client recognised. A run has no keyboard, so this is what the
    // dock (or a test) plays the part of -- it is the ONLY way a key arrives.
    [[nodiscard]] bool deliverRebindKey(const QString& key);
    void cancelRebind() { session_.reset(); }

    // The bind the recognised key already sits on, if any. "Конфликты ищутся
    // только среди пользовательских настроек", and the first one found wins.
    [[nodiscard]] const FixtureBind* rebindConflict(QString& section) const;

    // Writes the recognised key into the bind that asked for it, replacing
    // whatever combination was in that slot. Answers whether anything changed.
    [[nodiscard]] bool applyRebind();
    // Takes one combination off a bind.
    [[nodiscard]] bool removeBind(const QString& section, const QString& bind, int index);
    // The two ends of the edit session: Apply fixes the current state as the one
    // Cancel goes back to, and Cancel restores it.
    enum class Capture : std::uint8_t { Cancel, Preserve };
    void applyBindings(Capture capture = Capture::Cancel);
    void cancelBindings(Capture capture = Capture::Cancel);
    // "Выставляет клавиатурные настройки в значения по умолчанию (из базы)" --
    // the fixture's own bindings, which are what this run's database is.
    void resetBindingsToDefault(Capture capture = Capture::Cancel);

private:
    void indexPanelAction(PanelAction action, const QByteArray& identity);
    void indexPanelItems(const WorldFixture& fixture, const ItemWorld& items);
    void indexPanelActions(const WorldFixture& fixture, const ItemWorld& items);
    std::vector<FixtureMail> mail_;
    bool atPostbox_ = false;
    bool boxOpen_ = false;
    bool requested_ = false;
    std::size_t from_ = 0;
    std::size_t count_ = 0;
    std::vector<FixtureBindSection> bindings_;
    // Two more copies of the same list: what the client shipped with, and what
    // Apply last fixed. Three states rather than one, because Cancel and
    // ResetToDefault go back to DIFFERENT places and a single list would make
    // them the same call.
    std::vector<FixtureBindSection> defaultBindings_;
    std::vector<FixtureBindSection> appliedBindings_;
    std::optional<RebindSession> session_;
    std::uint64_t lastRebindId_ = 0;
    std::vector<FixtureEmote> emotes_;
    std::array<ActionPanel, kStoredBuilds> panels_{};
    std::map<PanelAction, QByteArray> keysByAction_{};
    std::map<QByteArray, std::optional<PanelAction>> actionsByKey_{};
    QByteArray panelClass_{};
};

} // namespace aoui::emu
