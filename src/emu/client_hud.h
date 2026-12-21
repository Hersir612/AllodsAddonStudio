#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <QColor>
#include <QDate>
#include <QHash>
#include <QString>

#include "emu/client_combat_text.h"
#include "emu/texture_ids.h"
#include "emu/world_fixture.h"
#include "emu/world_guild.h"
#include "emu/world_ids.h"
#include "emu/world_items.h"
#include "emu/world_npc.h"
#include "emu/world_queue.h"
#include "emu/world_services.h"
#include "emu/world_social.h"
#include "model/widget_placement.h"
#include "render/layout.h"

namespace aoui::io {
class ClientInterface;
}
namespace aoui::model {
class UITexture;
class Widget;
class WidgetLayer;
class WidgetTextView;
}
namespace aoui::emu {
class AddonRuntime;
struct FixtureAbility;
struct FixtureSpell;
struct FixtureZonesMap;
struct FixtureGeoRect;
struct FixtureQuest;
struct TooltipRequest;

// Native behaviours of the imported in-game forms, backed by the same world
// and input paths as addon widgets.
class ClientHud final {
public:
    ClientHud(AddonRuntime& runtime, io::ClientInterface& source, GameTextureResolver texture);
    void attach(std::string_view addon, model::Widget& form);
    void update();
    void updateCasts();
    void combatEvent(std::string_view name, const EventPayload& payload, std::int64_t now);
    void updateQuestPanels();
    void updateSocial();
    void updateGuild();
    [[nodiscard]] bool quantityOpen() const;
    void updateQuantity();
    void submitQuantity();
    void closeQuantity();
    [[nodiscard]] bool editingAuction() const;
    void submitAuction();
    [[nodiscard]] bool editingTrade() const;
    void tradeMoneyChanged();
    [[nodiscard]] bool wheel(const model::Widget* picked, int delta);
    [[nodiscard]] bool editingCalendar() const;
    void updateCalendar();
    [[nodiscard]] bool editingCraft() const;
    [[nodiscard]] bool editingAlchemy() const;
    void updateCraft();
    void updateAlchemy();
    [[nodiscard]] bool editingGuild() const;
    [[nodiscard]] bool socialInputOpen() const;
    [[nodiscard]] bool editingSocialName() const;
    void acceptSocialInput();
    [[nodiscard]] bool bind(std::string_view name);
    [[nodiscard]] bool key(const QString& text);
    [[nodiscard]] bool hasKey(const QString& key) const;
    [[nodiscard]] bool openChat(const QString& initial = {});
    [[nodiscard]] bool ownsChatField(const model::Widget* widget) const;
    [[nodiscard]] bool canOpenChat() const;
    [[nodiscard]] QString takeChat();
    void setChatDraft(const QString& text);
    void closeChat();
    void addChatLine(const QString& line);
    [[nodiscard]] bool acceptsPointer(const model::Widget* picked) const;
    [[nodiscard]] bool captureKey(const QString& key);
    [[nodiscard]] TooltipRequest tooltipAt(const model::Widget* picked) const;
    [[nodiscard]] std::optional<render::RunHooks::DragPreview> dragPreview(float x, float y) const;
    [[nodiscard]] bool dismissPopupOutside(const model::Widget* picked);
    [[nodiscard]] bool click(const model::Widget* picked, bool right, float vx, float vy,
                             int modifiers);
    void movePointer(float vx, float vy);
    void drop(const model::Widget* picked, float vx, float vy, int modifiers);
    [[nodiscard]] bool hasPointerGesture() const { return drag_ || frameDrag_; }
    void cancelDrag();
    void cancelDragFrom(const model::Widget& ancestor);
    [[nodiscard]] bool escape();
    void flushVisibility();

private:
    enum class Control : std::uint8_t {
        BuffSlot,
        BuffMove,
        BuffExpand,
        Loot,
        Roll,
        Context,
        BagClose,
        DepositClose,
        BagTab,
        BagSlot,
        DepositSlot,
        BagSort,
        DepositSort,
        ClassAction,
        PetPortrait,
        PsiTarget,
        Action,
        ActionSettings,
        ActionClose,
        ActionConfig,
        ActionDefaults,
        ActionLock,
        ZoomIn,
        ZoomOut,
        MinimapShape,
        WindowToggle,
        WindowClose,
        Resume,
        OpenOptions,
        MenuWindow,
        MenuDialog,
        MenuBack,
        DialogAccept,
        DialogCancel,
        AddonReload,
        AddonDetails,
        Portrait,
        PopupChoice,
        InspectClose,
        RaidMember,
        RaidEmpty,
        PartyMember,
        BossMember,
        BossMove,
        TargetOfTarget,
        QuestSelect,
        QuestPage,
        QuestFind,
        QuestCurrent,
        QuestMap,
        TrackerFilter,
        TrackerHide,
        TrackerSelect,
        TrackerExpand,
        TrackerCurrent,
        TrackerJournal,
        MapZones,
        MapZone,
        CharacterPage,
        CharacterFeatures,
        CharacterTitleList,
        CharacterTitle,
        CharacterItem,
        CharacterFolder,
        CharacterVeteran,
        SpellbookTab,
        SpellbookTurn,
        SpellbookEntry,
        StableTab,
        StableMountPage,
        StableSkinPage,
        StableCell,
        StablePortion,
        StableFeed,
        StableRide,
        StableDismount,
        TalentCell,
        TalentField,
        TalentBuild,
        TalentActivate,
        TalentApply,
        TalentClear,
        TalentPage,
        EmoteCell,
        ClearMood,
        Respawn,
        FinallyRespawn,
        CallSpark,
        NpcAnswer,
        NpcServiceChoice,
        NpcReturn,
        NpcPage,
        VendorTab,
        VendorPage,
        VendorCell,
        QuantityStep,
        QuantityAccept,
        QuantityCancel,
        QuantityEdit,
        Mail,
        Auction,
        AuctionItem,
        Lfg,
        Calendar,
        Craft,
        Alchemy,
        ScoreBoard,
        BattleGrounds,
        TradeSlot,
        TradeClose,
        TradePrimary,
        TradeFinal,
        TradeMoney,
        GuildTab,
        GuildRow,
        GuildSort,
        GuildOffline,
        GuildEdit,
        GuildSave,
        GuildCancel,
        SocialTab,
        SocialRow,
        SocialSort,
        SocialOffline,
        SocialPage,
        SocialAdd,
        SocialRemove,
        SocialWhisper,
        SocialAccept,
        SocialCancel,
        SocialVisit,
        SocialReturn,
        ChatMinimize,
        OptionsPage,
        OptionStep,
        OptionPrevious,
        OptionSet,
        OptionsApply,
        OptionsAccept,
        OptionsCancel,
        OptionsDefault,
        OptionsReset,
        Rebind
    };
    enum class Window : std::uint8_t {
        Bag,
        Deposit,
        Npc,
        Vendor,
        Mail,
        Auction,
        Map,
        QuestLog,
        Character,
        Spellbook,
        Social,
        Guild,
        Stable,
        Talents,
        Emotions,
        Moods,
        Lfg,
        Calendar,
        Craft,
        Alchemy,
        ScoreBoard,
        Count
    };
    enum class BookTab : std::uint8_t { Spells, Abilities, Halo, Family, Other, Count };
    enum class SettingsPage : std::uint8_t { Video, AdvancedVideo, Audio, Interface, Hotkeys };
    enum class FolderState : std::uint8_t { Collapsed, Expanded };
    enum class MenuDialog : std::uint8_t {
        News,
        Social,
        Logout,
        Exit,
        RemoveBuff,
        ReadyCheck,
        TradeInvite,
        Resurrection
    };
    enum class PopupChoice : std::uint8_t {
        Close,
        Lock,
        ReadyCheck,
        Inspect,
        Tell,
        Talk,
        Friend,
        Ignore,
        Unfriend,
        Unignore,
        GroupLeader,
        RaidLeader,
        GrantHelper,
        RevokeHelper,
        GrantLoot,
        RevokeLoot,
        BuffSplit,
        BuffLock,
        BuffReset,
        QuestCurrent,
        QuestJournal,
        QuestMap,
        GuildNote,
        GuildPromote,
        GuildDemote,
        Trade
    };
    struct WindowShortcut {
        Window window{};
        const char* action = "";
        const char* key = "";
        const char* caption = "";
    };
    static constexpr std::array kWindowShortcuts{
        WindowShortcut{.window = Window::Bag, .action = "ToggleBag", .key = "B", .caption = "Bag"},
        WindowShortcut{.window = Window::Npc, .action = "Interact", .key = "Z", .caption = "Talk"},
        WindowShortcut{.window = Window::Map, .action = "ToggleMap", .key = "M", .caption = "Map"},
        WindowShortcut{.window = Window::QuestLog,
                       .action = "ToggleQuestLog",
                       .key = "L",
                       .caption = "Quest log"},
        WindowShortcut{.window = Window::Character,
                       .action = "ToggleCharacter",
                       .key = "I",
                       .caption = "Character"},
        WindowShortcut{.window = Window::Character,
                       .action = "ToggleCurrency",
                       .key = "K",
                       .caption = "Valuables"},
        WindowShortcut{.window = Window::Spellbook,
                       .action = "ToggleSpellbook",
                       .key = "P",
                       .caption = "Spellbook"},
        WindowShortcut{
            .window = Window::Guild, .action = "ToggleGuild", .key = "G", .caption = "Guild"},
        WindowShortcut{
            .window = Window::Stable, .action = "ToggleStable", .key = "J", .caption = "Stable"},
        WindowShortcut{
            .window = Window::Talents, .action = "ToggleTalents", .key = "N", .caption = "Talents"},
        WindowShortcut{.window = Window::Lfg,
                       .action = "ToggleLFG",
                       .key = "Ctrl+M",
                       .caption = "Group finder"},
        WindowShortcut{.window = Window::ScoreBoard,
                       .action = "ToggleScoreBoard",
                       .key = "Shift+B",
                       .caption = "Battle scoreboard"},
        WindowShortcut{.window = Window::Craft,
                       .action = "ToggleCraft",
                       .key = "Shift+K",
                       .caption = "Crafting"},
        WindowShortcut{.window = Window::Alchemy,
                       .action = "ToggleAlchemy",
                       .key = "Shift+H",
                       .caption = "Alchemy"},
        WindowShortcut{.window = Window::Calendar,
                       .action = "ToggleCalendar",
                       .key = "H",
                       .caption = "Event calendar"},
        WindowShortcut{.window = Window::Social,
                       .action = "ToggleSocial",
                       .key = "O",
                       .caption = "Friends and ignore list"},
    };
    static constexpr int kHudActionSlots = ServiceWorld::kStockActionBinds;
    [[nodiscard]] static const QString& actionBindName(int slot);
    struct Button {
        Control control = Control::BagClose;
        int index = 0;
        std::optional<std::size_t> objective{};
    };

    void setupCraft(model::Widget& form);
    void setupAlchemy(model::Widget& form);
    [[nodiscard]] bool craftClick(Button button);
    [[nodiscard]] bool alchemyClick(Button button);
    [[nodiscard]] bool craftIngredient(ItemId id);
    [[nodiscard]] bool alchemyIngredient(ItemId id);
    [[nodiscard]] bool openWorkshop(Window which);
    struct ScoreBoardPanel {
        std::vector<model::Widget*> rows{};
        std::size_t offset = 0;
        std::optional<std::size_t> column{};
        bool descending = false;
        bool resultsShown = false;
    };
    ScoreBoardPanel scoreBoard_{};
    void setupScoreBoard(model::Widget& form);
    void updateScoreBoard();
    void updateScoreRows(const FixtureInstancedEvent& battle);
    [[nodiscard]] bool scoreBoardClick(const Button& button);
    [[nodiscard]] bool scoreBoardWheel(const model::Widget* picked, int direction);

    struct BattlePoint {
        model::Widget* root{};
        model::Widget* name{};
        model::Widget* timer{};
        std::size_t index{};
    };
    struct BattleGroundsPanel {
        model::Widget* root{};
        std::vector<BattlePoint> points{};
    };
    BattleGroundsPanel battleGrounds_{};
    void setupBattleGrounds(model::Widget& form);
    void updateBattleGrounds();
    void updateBattlePoint(const BattlePoint& point);
    [[nodiscard]] TooltipRequest battleGroundsTooltip(const Button& button) const;
    [[nodiscard]] bool battleGroundsClick(const Button& button, float vx, float vy);

    [[nodiscard]] bool frameClick(const Button& button, float vx, float vy);
    struct LfgRow {
        model::Widget* header{};
        model::Widget* plate{};
        model::Widget* arena{};
    };
    struct LfgList {
        model::Widget* root{};
        model::Widget* details{};
        std::vector<std::size_t> order{};
        std::vector<LfgRow> rows{};
        std::size_t offset{};
        std::optional<std::size_t> selected{};
    };
    struct LfgPanel {
        model::Widget* votePopup{};
        model::Widget* queueCard{};
        std::optional<std::int64_t> voteDeadline{};
        std::optional<LfgRole> cardRole{};
        std::array<model::Widget*, 2> tabs{};
        std::array<model::Widget*, kLfgRoleNames.size()> buttons{};
        LfgList pve{}, pvp{};
        QueueWorld::Side side = QueueWorld::Side::Pve;
        std::optional<std::size_t> search{};
        std::vector<LfgRole> roles{};
    };
    LfgPanel lfg_{};
    void setupLfg(model::Widget& form);
    void setupLfgQueueCard();
    void updateLfgQueueCard();
    void updateLfgVote();
    void setupLfgList(model::Widget& form, QueueWorld::Side side);
    void updateLfg();
    void updateLfgList(LfgList& list);
    void updateLfgDestination();
    void updateLfgInstance();
    [[nodiscard]] bool lfgClick(const Button& button);
    [[nodiscard]] bool lfgWheel(const model::Widget* picked, int direction);

    enum class CalendarView : std::uint8_t { Day, Month };
    enum class CalendarSort : std::uint8_t { Level, Name, Zone };
    static constexpr std::size_t kCalendarRows = 8;
    static constexpr std::size_t kMonthDays = 31;
    static constexpr std::size_t kCalendarWeeks = 6;
    static constexpr std::size_t kWeekDays = 7;
    struct CalendarRow {
        model::Widget* root = nullptr;
        std::array<model::Widget*, kMonthDays> marks{};
        std::optional<std::size_t> event{};
    };
    struct CalendarPanel {
        model::Widget* details = nullptr;
        model::Widget* field = nullptr;
        std::array<CalendarRow, kCalendarRows> rows{};
        std::array<model::Widget*, kCalendarWeeks * kWeekDays> cells{};
        std::array<model::Widget*, kMonthDays> scale{};
        std::vector<std::size_t> matches{};
        std::vector<QString> zones{};
        std::optional<std::size_t> selected{};
        std::optional<std::size_t> type{};
        std::size_t offset = 0;
        std::size_t schedule = 0;
        std::size_t zone = 0;
        QDate date{};
        QDate today{};
        QString query{};
        CalendarView view = CalendarView::Day;
        CalendarSort sort = CalendarSort::Name;
        bool descending = false;
        bool activeOnly = false;
        bool follow = true;
        bool dirty = true;
    };
    CalendarPanel calendar_{};
    void setupCalendar(model::Widget& form);
    void setupCalendarRows(model::Widget& form, model::Widget& area);
    void updateCalendarRows();
    void updateCalendarDetails();
    void updateCalendarDates();
    [[nodiscard]] bool calendarClick(const Button& button);
    [[nodiscard]] bool calendarWheel(const model::Widget* picked, int direction);
    [[nodiscard]] bool calendarEscape();
    void closeCalendar();

    struct Slot {
        model::Widget* widget = nullptr;
        model::Widget* icon = nullptr;
        model::Widget* count = nullptr;
        std::optional<ItemId> item{};
        int stack = 0;
    };
    struct BookSpell {
        std::size_t index = 0;
    };
    using BookEntry = std::variant<BookSpell, const FixtureAbility*>;
    struct BookRow {
        model::Widget* root = nullptr;
        model::Widget* label = nullptr;
        Slot slot{};
    };
    struct CharacterFolder {
        model::Widget* root = nullptr;
        model::Widget* body = nullptr;
        model::Widget* button = nullptr;
        float headerHeight = 0.0F;
        float bodyHeight = 0.0F;
        FolderState state = FolderState::Collapsed;
    };
    static constexpr std::size_t kBookRows = 12;
    static constexpr auto kBookTabs = static_cast<std::size_t>(BookTab::Count);
    struct ItemDrag {
        ItemContainer container = ItemContainer::Inventory;
        int slot = 0;
        ItemId item{};
        int count = 0;
    };
    struct EquipmentDrag {
        DressSlot slot = DressSlot::Undressable;
        ItemId item{};
    };
    struct SpellDrag {
        int row = 0;
        std::size_t spell = 0;
    };
    struct EmoteDrag {
        int cell = 0;
        std::size_t emote = 0;
    };
    struct StableDrag {
        int cell = 0;
        PanelAction action{};
    };
    struct ActionPress {
        int slot = 0;
        PanelAction action{};
    };
    struct RaidDrag {
        SlotId id{};
        int group = 0;
    };
    using DragSource =
        std::variant<ItemDrag, EquipmentDrag, SpellDrag, StableDrag, EmoteDrag, ActionPress, RaidDrag>;
    struct Drag {
        const model::Widget* widget = nullptr;
        const model::Widget* icon = nullptr;
        DragSource source{ItemDrag{}};
        int build = 0;
        float pressX = 0.0F;
        float pressY = 0.0F;
        bool moved = false;

        [[nodiscard]] bool movedTo(float x, float y) const;
    };
    struct Bar {
        model::Widget* root = nullptr;
        model::Widget* gauge = nullptr;
        model::Widget* label = nullptr;
        float gaugeInset = 0.0F;
        float gaugeWidth = 0.0F;
        std::optional<int> percent{};
    };
    model::Widget* classForm_{};
    model::Widget* casterPlate_{};
    std::vector<model::Widget*> casterSegments_{};
    std::optional<int> lastFaith_{};
    std::int64_t faithFlashUntil_{};
    Bar casterBar_{};
    Bar petHealth_{};
    Bar bloodPool_{};
    CombatText combatText_{};
    void setupCombatText(std::string_view addon, model::Widget& form);
    void updateCombatText();
    void setupDeath(model::Widget& form);
    void updateDeath();
    model::Widget* deathForm_ = nullptr;
    std::uint64_t resurrectionSerial_ = 0;
    model::Widget* procsForm_{};
    void setupProcs(model::Widget& form);
    void updateProcs();
    [[nodiscard]] bool gainedSpell(const FixtureSpell& spell) const;
    void setupPets(std::string_view addon, model::Widget& form);
    void updatePets();
    [[nodiscard]] QString petCommandLabel(int slot) const;
    void updateBarriers();
    void updateWarrior();
    void updatePaladin();
    void updateStalker();
    void setupCasters(std::string_view addon, model::Widget& form);
    void updateCasters();
    void updateCasterCommands(model::Widget* panel, int count);
    void updateCasterPlate();
    void updateEngineer(model::Widget* panel);
    void updatePsionic(model::Widget* panel);
    static void decoration(model::Widget& widget);
    void setupClass(std::string_view addon, model::Widget& form);
    [[nodiscard]] QString classKey(int slot) const;
    [[nodiscard]] const FixtureSpell* classSpell(int slot) const;
    [[nodiscard]] std::optional<int> classForKey(const QString& key) const;
    [[nodiscard]] bool classCommand(int slot);
    void updateClassButton(model::Widget* widget, int slot);
    [[nodiscard]] TooltipRequest classTooltip(int slot) const;
    struct CastBar {
        model::Widget* root = nullptr;
        model::Widget* gauge = nullptr;
        model::Widget* label = nullptr;
        model::Widget* time = nullptr;
        model::Widget* icon = nullptr;
        model::WidgetPlacement fullGauge{};
        QString imageRef{};
        QString name{};
        bool active = false;
    };
    void setupCastBar(CastBar& bar, model::Widget* root, bool avatar);
    void updateCastBar(CastBar& bar, std::optional<SlotId> caster);
    struct Plate {
        model::Widget* root = nullptr;
        model::Widget* name = nullptr;
        model::Widget* level = nullptr;
        model::Widget* combat = nullptr;
        model::Widget* quality = nullptr;
        model::Widget* pvp = nullptr;
        Bar health{};
        Bar mana{};
        Bar rage{};
        bool inCombat = false;
        bool elite = false;
        bool pvpFlag = false;
        bool present = true;
    };
    struct BossMember {
        model::Widget* root = nullptr;
        model::Widget* name = nullptr;
        Bar health{};
        std::optional<SlotId> id{};
    };
    void setupBossPlate(model::Widget& form);
    void updateBossPlate();
    model::Widget* bossPanel_ = nullptr;
    model::Widget* bossContainer_ = nullptr;
    model::Widget* bossTemplate_ = nullptr;
    std::vector<BossMember> bosses_;
    bool bossPresent_ = false;

    struct ReadyMark {
        model::Widget* label = nullptr;
        bool active = false;
    };
    void updateReadyMark(ReadyMark& mark, model::Widget* root, std::optional<SlotId> id);
    void updateReadyCheck();
    void reportReadyResults();
    std::uint64_t readySerial_ = 0;
    bool readyActive_ = false;
    model::Widget* readyTimer_ = nullptr;
    ReadyMark avatarReady_{};
    struct PartyMember {
        Plate plate{};
        model::Widget* crown = nullptr;
        ReadyMark ready{};
        std::optional<SlotId> id{};
        bool leader = false;
    };
    struct MapCanvasStyle {
        model::WidgetPlacement x{};
        model::WidgetPlacement y{};
        std::optional<const model::UITexture*> texture{};
        model::WidgetLayer* addedLayer = nullptr;
    };
    struct MapCanvas {
        model::WidgetLayer* layer = nullptr;
        std::optional<bool> available{};
    };
    struct MaskedMapImage {
        const model::UITexture* source = nullptr;
        const model::UITexture* mask = nullptr;
        int zoom = 1;
        const model::UITexture* image = nullptr;
    };

    enum class BuffView : std::uint8_t { Combined, Positive, Negative };
    struct BuffIcon {
        model::Widget* root = nullptr;
        model::Widget* icon = nullptr;
        model::Widget* count = nullptr;
        model::Widget* countdown = nullptr;
        std::optional<BuffRef> effect{};
    };
    struct BuffList {
        model::Widget* root = nullptr;
        model::Widget* more = nullptr;
        std::vector<int> cells{};
        std::size_t columns = 0;
    };
    struct BuffPlacement {
        std::optional<render::Point> position{};
        bool locked = true;
        bool expanded = false;
    };
    struct BuffPanel {
        model::Widget* root = nullptr;
        model::WidgetPlacement originalX{}, originalY{};
        BuffPlacement placement{};
        std::array<BuffList, 2> lists{}; // positive, negative
        std::size_t subject = 0;
        BuffView view = BuffView::Combined;
        std::optional<bool> visible{};
    };
    static constexpr std::size_t kBuffSubjects = 3; // player, target, target of target
    static constexpr std::size_t kBuffViews = 3;
    std::array<bool, kBuffSubjects> splitBuffs_{};
    std::array<BuffPanel, kBuffSubjects * kBuffViews + 5> buffPanels_{};
    std::vector<BuffIcon> buffIcons_;
    model::Widget* buffs_ = nullptr;
    model::Widget* buffTemplate_ = nullptr;
    model::Widget* buffParty_ = nullptr;
    std::optional<bool> buffPartyVisible_;
    int importantIcon_ = -1;
    void setupBuffs(model::Widget& form);
    void updateBuffs();
    [[nodiscard]] int registerBuffIcon(model::Widget& root);
    void paintBuffIcon(int icon, std::optional<BuffRef> ref, const FixtureBuff* buff);
    void fillBuffList(BuffList& list, const WorldRoster::UnitSlot& unit,
                      std::span<const WorldRoster::BuffSlot* const> effects,
                      const BuffPanel& panel);
    void applyBuffChoice(int panel, PopupChoice choice);
    [[nodiscard]] bool buffClick(Button button, bool right, float x, float y);
    [[nodiscard]] TooltipRequest buffTooltip(Button button) const;
    void setupBag(model::Widget& form);
    enum class SlotGesture : std::uint8_t { Drag, Activate };
    void containerClick(Button button, SlotGesture gesture, float x, float y);
    void setupDeposit(model::Widget& form);
    void setupActionBar(model::Widget& form);
    void addMissingActionSideBars(model::Widget& form);
    void setupMinimap(model::Widget& form);
    [[nodiscard]] Plate setupUnit(model::Widget* root);
    [[nodiscard]] Plate setupCompactUnit(model::Widget* root);
    [[nodiscard]] Bar setupBar(model::Widget* root);
    void updateBar(Bar& bar, int percent, const QString& label);
    void updateUnit(Plate& plate, const struct FixtureUnit* unit);
    void updateParty();
    void updateBag();
    void updateDeposit();
    void updateSlot(Slot& slot, std::optional<ItemId> item);
    void updateActionBar();
    void updateMinimap();
    void attachWindow(std::string_view addon, model::Widget& form);
    void updateWindows();
    [[nodiscard]] bool selectUnit(Button button);
    [[nodiscard]] model::Widget* window(Window which) const;
    void addWindowShortcut(Window which);
    [[nodiscard]] bool toggleWindow(Window which);
    void closeWindow(Window which);
    void noteWindow(Window which);
    [[nodiscard]] bool windowClick(Button button, const model::Widget* picked, float vx);
    [[nodiscard]] bool shown(const model::Widget* widget) const;
    [[nodiscard]] bool live(const model::Widget* widget) const;
    [[nodiscard]] static model::Widget* at(model::Widget* widget,
                                          std::initializer_list<std::string_view> path);
    [[nodiscard]] static model::Widget* find(model::Widget* widget, std::string_view name);
    [[nodiscard]] static QString caption(const char* label);
    [[nodiscard]] model::WidgetTextView* label(model::Widget& parent, std::string name);
    void addElement(model::Widget& container, model::Widget& element);
    void addTextureLayer(model::Widget& widget);
    void setupChatLog(model::Widget& form);
    void updateChatLog();
    void setupWorldMap(model::Widget& form);
    void updateWorldMap();
    [[nodiscard]] bool trackerClick(Button button, const model::Widget* picked);
    void setupMapZones(model::Widget& form, model::Widget* toolbar);
    void updateQuestMarkers(const FixtureZonesMap* map, const FixtureGeoRect* geo,
                            const render::Rect& bounds);
    enum class TrackerView : std::uint8_t { Screen, Map };
    enum class QuestFilter : std::uint8_t { Zone, World, Current };
    struct TrackerRow {
        model::Widget* root = nullptr;
        std::vector<model::Widget*> counters{};
    };
    struct TrackerList {
        model::Widget* root = nullptr;
        model::Widget* list = nullptr;
        model::Widget* content = nullptr;
        model::Widget* rowTemplate = nullptr;
        model::Widget* counterTemplate = nullptr;
        model::Widget* toolbar = nullptr;
        std::vector<TrackerRow> rows{};
    };
    void setupTracker(TrackerView view, model::Widget& form, model::Widget* root);
    void updateTracker(TrackerView view);
    void paintTrackerRow(TrackerList& list, TrackerRow& row, std::size_t quest,
                         TrackerView view, float& top);
    void openQuestJournal(std::size_t quest);
    void openQuestMap(std::size_t quest);
    [[nodiscard]] std::optional<std::size_t> mapForQuest(const FixtureQuest& quest) const;
    void toggleCurrentQuest(std::size_t quest);
    void openQuestPopup(std::size_t quest, float x, float y);
    void showPopupRows(std::span<const std::pair<QString, PopupChoice>> choices, float x, float y);
    void selectTrackerQuest(std::size_t quest, std::optional<std::size_t> objective);
    void setTrackerVariant(model::Widget* widget, int variant);
    struct MemberFrame {
        const model::Widget* root = nullptr;
        SlotId id{};
    };
    [[nodiscard]] std::optional<MemberFrame> memberFrame(const model::Widget* picked) const;
    [[nodiscard]] bool memberClick(const model::Widget* picked, Button button, bool right,
                                   float vx, float vy);
    void setupRaid(model::Widget& form);
    void showRaidDrag(const RaidDrag& source, float x, float y);
    void hideRaidDrag();
    void updateRaid();
    [[nodiscard]] bool optionEnabled(const QString& name, bool fallback) const;
    void setupQuestLog(model::Widget& form);
    void updateQuestLog();
    void setupCharacter(model::Widget& form);
    void setupCharacterStats(model::Widget& form);
    void setupCharacterTitles();
    void setupCharacterLists(std::size_t page);
    struct CharacterEntry;
    void fillCharacterList(model::Widget* list, const char* plateName, const char* folderName,
                           std::span<const CharacterEntry> entries);
    void updateCharacter();
    void chooseCharacterPage(std::size_t page);
    void showCharacterFolder(CharacterFolder& folder, FolderState state);
    [[nodiscard]] bool toggleCurrency();
    [[nodiscard]] bool characterClick(Button button);
    [[nodiscard]] TooltipRequest characterTooltip(Button button) const;
    void setupTalents();
    void updateTalents();
    void talentClick(Button button);
    [[nodiscard]] TooltipRequest talentTooltip(Button button) const;
    void setupEmotions(model::Widget& form);
    void setupEmoteDock(model::Widget& form);
    void updateEmotions();
    [[nodiscard]] TooltipRequest emoteTooltip(std::size_t index, const model::Widget* widget) const;
    void setupStable();
    void updateStable();
    void updateMountPlate();
    void stableClick(Button button);
    [[nodiscard]] std::optional<MountRide> mountRide(PanelAction action) const;
    [[nodiscard]] TooltipRequest mountTooltip(PanelAction action,
                                              const model::Widget* widget) const;
    [[nodiscard]] bool talkToNpc(std::optional<SlotId> id = {});
    void setupLoot(model::Widget& form);
    void updateLoot();
    void lootClick(const Button& button);
    [[nodiscard]] TooltipRequest lootTooltip(const Button& button) const;
    [[nodiscard]] static QColor equipmentColor(ItemQuality quality);
    [[nodiscard]] static QString lootLabel(const FixtureItem& item);
    model::Widget* lootBag_ = nullptr;
    static constexpr int kLootPageSize = 4;
    std::array<Slot, kLootPageSize> lootCells_{};
    int lootPage_ = 0;

    static constexpr std::size_t kRollPanels = 3;
    struct RollPanel {
        model::Widget* root = nullptr;
        model::Widget* name = nullptr;
        model::Widget* bar = nullptr;
        model::Widget* timer = nullptr;
        Slot slot{};
        std::optional<std::size_t> roll{};
        std::optional<SlotId> winner{};
    };
    std::array<RollPanel, kRollPanels> greedPanels_{};
    std::array<RollPanel, kRollPanels> masterPanels_{};
    struct RecipientList {
        model::Widget* root = nullptr;
        std::array<model::Widget*, 6> rows{};
        model::Widget* previous = nullptr;
        model::Widget* next = nullptr;
        std::optional<std::size_t> roll{};
        std::vector<SlotId> candidates{};
        std::size_t page = 0;
    };
    RecipientList recipients_{};
    void updateRecipients();
    void setupRolls(std::string_view addon, model::Widget& form);
    void updateRolls();
    void rollClick(const Button& button);
    [[nodiscard]] TooltipRequest rollTooltip(const Button& button) const;

    static constexpr int kContextSlots = 8;
    struct ContextCell {
        model::Widget* root = nullptr;
        std::optional<std::size_t> index{};
        QString bind{};
        QString image{};
    };
    model::Widget* contextPanel_ = nullptr;
    std::array<ContextCell, kContextSlots> contextCells_{};
    [[nodiscard]] std::optional<int> contextForKey(const QString& key) const;
    [[nodiscard]] bool useContext(int slot);
    void setupContext(model::Widget& form);
    void updateContext();
    void contextActionClick(const Button& button);
    [[nodiscard]] TooltipRequest contextTooltip(const Button& button) const;

    void setupNpc();
    void setupVendor();
    void updateNpc();
    void updateVendor();
    void npcClick(Button button);
    void vendorClick(Button button);
    [[nodiscard]] TooltipRequest vendorTooltip(int cell) const;
    struct NpcPanel {
        std::size_t page = 0;
        std::uint64_t conversation = 0;
        std::size_t cue = 0;
        std::vector<model::Widget*> rows{};
    };
    NpcPanel npcPanel_;
    struct VendorPanel {
        NpcWorld::Shelf shelf = NpcWorld::Shelf::Stock;
        std::size_t page = 0;
        std::uint64_t conversation = 0;
        std::array<Slot, 12> cells{};
    };
    VendorPanel vendor_;

    struct QuantityControls {
        model::Widget* panel = nullptr;
        model::Widget* edit = nullptr;
        model::Widget* accept = nullptr;
        model::Widget* less = nullptr;
        model::Widget* more = nullptr;
        model::Widget* icon = nullptr;
        model::Widget* title = nullptr;
        model::Widget* value = nullptr;
    };
    struct SplitRequest {
        ItemDrag source{};
        int destination = 0;
    };
    struct PurchaseRequest {
        NpcWorld::Shelf shelf{};
        std::size_t entry = 0;
        std::uint64_t conversation = 0;
        ItemId item{};
        int price = 0;
    };
    struct QuantityRequest {
        std::variant<SplitRequest, PurchaseRequest> operation{SplitRequest{}};
        const model::Widget* origin = nullptr;
        int limit = 0;
    };
    QuantityControls splitControls_;
    QuantityControls buyControls_;
    std::optional<QuantityRequest> quantity_;
    void setupQuantity(std::string_view addon, model::Widget& form);
    void openQuantity(QuantityRequest request, int initial, const FixtureItem& item);
    void openPurchase(int cell);
    void dropStack(const ItemDrag& item, ItemContainer to, int destination, int modifiers);
    void stepQuantity(int direction, int modifiers);
    [[nodiscard]] const QuantityControls& quantityControls() const;
    [[nodiscard]] model::Widget* quantityPanel() const;
    [[nodiscard]] bool currentQuantity(const QuantityRequest& request) const;
    [[nodiscard]] int quantityValue() const;
    [[nodiscard]] bool canSubmitQuantity(const QuantityRequest& request, int count) const;

    void setupMail();
    [[nodiscard]] bool auctionWheel(const model::Widget* picked, int delta);
    void setupAuction();
    void updateMail();
    void updateAuction();
    void mailClick(Button button);
    void auctionClick(Button button);
    void auctionDrop(ItemId item);
    void closeAuctionInput();

    struct MailPanel {
        std::optional<std::size_t> selected{};
        std::size_t page{};
        std::vector<std::size_t> rows{};
        std::vector<std::size_t> checked{};
        std::vector<std::size_t> confirmation{};
        std::vector<Slot> attachments{};
        bool returning{};
    };
    MailPanel mail_;
    enum class AuctionTab : std::uint8_t { Search, Bids, Own };
    struct AuctionPanel {
        AuctionTab tab{};
        std::optional<std::uint64_t> session{};
        std::optional<std::size_t> selected{};
        std::optional<ItemId> item{};
        Slot preview{};
        std::vector<std::size_t> rows{};
        std::vector<model::Widget*> fields{};
        std::array<Slot, 8> lines{};
        std::array<std::optional<ItemQuality>, 2> qualities{};
        std::optional<DressSlot> dress{};
        QString itemClass{};
        int sort = -1;
        int duration = 24;
        int wantedPage = 1;
        QString error{};
        int offset{};
        bool descending{};
        bool refresh{};
    };
    AuctionPanel auction_;

    struct TradePanel {
        model::Widget* form = nullptr;
        model::Widget* main = nullptr;
        std::array<Slot, WorldFixture::kExchangeSlots> mine{}, theirs{};
        std::uint64_t serial{};
        std::optional<std::int64_t> money{};
    };
    TradePanel trade_;
    void setupTrade(model::Widget& form);
    void updateTrade();
    void tradeClick(Button button);
    [[nodiscard]] std::optional<std::int64_t> tradeMoney() const;
    void requestAuctionPage(int page);
    void setupGuild(model::Widget& form);
    void updateGuildInfo();
    void updateGuildMembers();
    void editGuild(GuildText field, std::optional<std::size_t> member = {});
    void closeGuildInput();
    void guildClick(Button button);
    void openGuildPopup(std::size_t member, float x, float y);
    void guildChoice(std::size_t member, PopupChoice choice);
    void setupSocial(model::Widget& form);
    void openSocialInput(Control operation);
    void closeSocialInput();
    [[nodiscard]] bool socialClick(Button button);
    void setupSpellbook(model::Widget& form);
    void updateSpellbook();
    [[nodiscard]] bool spellbookClick(Button button);
    [[nodiscard]] const BookEntry* bookEntry(int row) const;
    [[nodiscard]] TooltipRequest bookTooltip(int row) const;
    [[nodiscard]] TooltipRequest spellTooltip(const FixtureSpell& spell,
                                              const model::Widget* anchor) const;
    void setupEscMenu(model::Widget& form);
    void showEscMenu(bool visible);
    void updateEscGears();
    void fadeIn(model::Widget* widget);
    void selectTabs(std::span<model::Widget* const> tabs, std::size_t selected);
    [[nodiscard]] bool contextClick(Button button, float vx, float vy);
    void setupPopup(model::Widget& form);
    void openPopup(bool avatar, float vx, float vy, std::optional<int> buffPanel = {},
                   std::optional<MemberFrame> member = {});
    [[nodiscard]] bool popupTargetCurrent() const;
    void closePopup();
    void executePopup(PopupChoice choice);
    void setupMenuWindow(std::string_view addon, model::Widget& form);
    void openMenuWindow(int index);
    void openMenuDialog(MenuDialog which);
    [[nodiscard]] bool menuClick(Button button);
    void closeMenuWindow();
    void closeInspect();
    [[nodiscard]] bool under(const model::Widget* picked, const model::Widget* root) const;
    [[nodiscard]] QString stockText(std::string_view addon, std::string_view name,
                                    const char* fallback, std::string_view group = "Common") const;
    void setupOptions(model::Widget& form);
    void openOptions(SettingsPage page);
    void chooseOptionsPage(SettingsPage page);
    void updateOptions();
    void finishOptions(Control operation);
    [[nodiscard]] bool ownsHotkeyCapture() const;
    void cancelHotkeyCapture();
    [[nodiscard]] bool optionsClick(Button button, const model::Widget* picked, float vx);
    void selectMapShape(model::Widget* shape);
    [[nodiscard]] const model::UITexture* maskedMapImage(const model::UITexture* art,
                                                         const model::UITexture* mask, int zoom);
    void restoreMapCanvas();
    void updateMapMarkers(const FixtureZonesMap* map, const render::Rect& rect);
    void show(model::Widget* widget, bool value);
    void text(model::Widget* widget, const QString& value);
    void textValue(model::Widget* widget, const QString& value,
                   const QString& tag = QStringLiteral("value"));
    void markup(model::Widget* widget, const QString& value);
    [[nodiscard]] bool rememberText(const model::Widget* widget, const QString& tag,
                                    const QString& value);
    void updateMapClock();
    void action(const model::Widget* widget, Control control, int index = 0,
                std::optional<std::size_t> objective = {});
    [[nodiscard]] std::optional<Button> buttonAt(const model::Widget* picked) const;
    [[nodiscard]] Slot slotWidget(model::Widget& widget);
    [[nodiscard]] model::Widget* panel(model::Widget& parent, std::string name);
    enum class ChildPlacement : std::uint8_t { Child, Element };
    [[nodiscard]] model::Widget* copy(model::Widget& parent, const model::Widget& source,
                                      std::string name,
                                      ChildPlacement placement = ChildPlacement::Child);
    void sort(ItemContainer container);
    void use(ItemId id);
    void beginDrag(const model::Widget* widget, const model::Widget* icon, DragSource source,
                   float x, float y);
    [[nodiscard]] bool sourceIsCurrent(const Drag& drag) const;
    [[nodiscard]] bool canEditActionBar() const;
    [[nodiscard]] const Drag* activeDrag() const;
    void dropOnAction(const Drag& drag, int slot);
    void activateAction(int index);
    void changeActionConfig(int index, float vx);
    [[nodiscard]] std::optional<int> actionForKey(const QString& key) const;
    void applyActionConfig();

    // The run and its resource store outlive their HUD.
    AddonRuntime* run_;
    io::ClientInterface* source_;
    GameTextureResolver resolveTexture_;
    std::unordered_map<const model::Widget*, Button> buttons_;
    std::unordered_map<const model::Widget*, QHash<QString, QString>> textCache_;
    model::Widget* bag_ = nullptr;
    std::array<model::Widget*, 3> bagMoney_{};
    model::Widget* deposit_ = nullptr;
    model::Widget* mapCircle_ = nullptr;
    model::Widget* mapSquare_ = nullptr;
    model::Widget* mapLocation_ = nullptr;
    model::Widget* mapClock_ = nullptr;
    std::optional<std::int64_t> mapClockSecond_;
    model::Widget* mapFace_ = nullptr;
    model::Widget* mapControls_ = nullptr;
    model::Widget* mapMarkerTemplate_ = nullptr;
    const model::UITexture* mapMask_ = nullptr;
    std::optional<MapCanvasStyle> mapCanvasStyle_;
    std::vector<MaskedMapImage> maskedMapImages_;
    std::unordered_map<const model::Widget*, MapCanvas> mapCanvases_;
    std::unordered_map<const model::Widget*, std::vector<model::Widget*>> mapMarkers_;
    std::optional<std::size_t> currentMap_;
    int mapZoom_ = 1;
    bool mapDirty_ = true;
    std::vector<model::Widget*> tabs_;
    std::vector<model::Widget*> bagRows_;
    std::vector<Slot> bagSlots_;
    std::vector<Slot> depositSlots_;
    struct ActionSlot {
        model::Widget* widget = nullptr;
        model::Widget* icon = nullptr;
        model::Widget* shortcut = nullptr;
        model::WidgetTextView* countdown = nullptr;
        model::WidgetPlacement originalX{};
        model::WidgetPlacement originalY{};
        std::string image{};
    };
    std::array<ActionSlot, ActionPanel::kSlots> actionSlots_{};
    CastBar avatarCast_;
    CastBar targetCast_;
    Plate avatar_;
    Plate target_;
    Plate targetOfTarget_;
    std::optional<SlotId> displayedTargetOfTarget_;
    model::Widget* party_ = nullptr;
    std::array<PartyMember, 5> partyMembers_{};
    std::optional<bool> partyPresent_;
    int pocket_ = 0;
    int bagPageSize_ = -1;
    int shownPocket_ = -1;
    int shownTabs_ = -1;
    model::Widget* actionSettings_ = nullptr;
    model::Widget* actionLock_ = nullptr;
    model::Widget* actionBackdrop_ = nullptr;
    std::array<model::Widget*, 5> actionBars_{};
    std::array<std::pair<model::WidgetPlacement, model::WidgetPlacement>, 5> actionBarPlacements_{};
    std::array<model::Widget*, 6> actionConfigLabels_{};
    std::array<model::Widget*, 6> actionConfigInputs_{};
    int actionCount_ = kHudActionSlots;
    int actionOpacity_ = 100;
    int actionSize_ = 100;
    bool actionShowBackground_ = true;
    bool actionHorizontal_ = false;
    bool actionExtra_ = true;
    bool actionBarLocked_ = false;
    std::vector<model::Widget*> visibilityChanges_;
    bool depositWasOpen_ = false;
    std::optional<Drag> drag_;

    std::array<model::Widget*, static_cast<std::size_t>(Window::Count)> windows_{};
    std::vector<Window> openWindows_;
    model::Widget* mountPlate_ = nullptr;
    Bar mountHealth_;
    enum class StableTab : std::uint8_t { Animals, Exo };
    struct StableCell {
        model::Widget* root = nullptr;
        model::Widget* icon = nullptr;
        std::optional<PanelAction> action{};
    };
    static constexpr std::size_t kMountPage = 14;
    static constexpr std::size_t kSkinPage = 9;
    struct StablePanel {
        StableTab tab{};
        std::size_t firstMount = 0;
        std::size_t firstSkin = 0;
        std::optional<std::size_t> selected{};
        std::optional<MountSkinRef> look{};
        std::optional<MountSkinRef> lastWorn{};
        int portions = 1;
        std::vector<StableCell> cells;
    };
    StablePanel stable_;
    struct TalentButton {
        model::Widget* root = nullptr;
        model::Widget* button = nullptr;
        model::Widget* count = nullptr;
        int row = 0;
        int column = 0;
        QString image{};
    };
    struct TalentPanel {
        std::array<model::Widget*, 3> builds{};
        std::array<model::Widget*, 4> fields{};
        std::array<std::vector<TalentButton>, 2> grids{};
        int field = 0; // 0 is the base tree, the other tabs select fields 1..3.
        std::int64_t page = 0;
        std::int64_t lastPage = 0;
    };
    TalentPanel talents_;
    struct EmoteCell {
        model::Widget* root = nullptr;
        model::Widget* icon = nullptr;
        std::size_t emote = 0;
    };
    std::vector<EmoteCell> emotes_;
    struct GuildPanel {
        model::Widget* info = nullptr;
        model::Widget* members = nullptr;
        model::Widget* plate = nullptr;
        model::Widget* dialog = nullptr;
        model::Widget* field = nullptr;
        std::array<model::Widget*, 2> tabs{};
        std::vector<model::Widget*> rows{};
        std::optional<std::uint64_t> revision;
        std::optional<std::size_t> selected, popup, editingMember;
        std::optional<GuildText> editing;
        std::optional<int> sort;
        bool descending = false;
        bool showOffline = true;
        bool roster = false;
    };
    GuildPanel guild_;

    struct SocialPanel {
        static constexpr std::size_t kRows = 15;
        enum class Sort : std::uint8_t { Online, Name, Level, Location, Comment };
        model::Widget* root = nullptr;
        std::array<model::Widget*, kRows> rows{};
        std::array<QString, kRows> names{};
        std::size_t page = 0;
        std::size_t lastPage = 0;
        QString selected{};
        std::optional<Sort> sort{};
        std::optional<std::uint64_t> revision{};
        bool descending = false;
    };
    std::array<SocialPanel, 2> socialPanels_{};
    std::array<model::Widget*, 2> socialTabs_{};
    SocialList socialList_ = SocialList::Friends;
    bool showOffline_ = true;
    model::Widget* socialDialog_ = nullptr;
    model::Widget* socialField_ = nullptr;
    std::optional<QString> socialRemoval_;
    model::Widget* chatInput_ = nullptr;
    model::Widget* chatField_ = nullptr;
    model::Widget* chatLog_ = nullptr;
    model::WidgetTextView* chatText_ = nullptr;
    std::deque<QString> chatLines_;
    model::Widget* worldMapCanvas_ = nullptr;
    model::Widget* worldMapAvatar_ = nullptr;
    model::Widget* worldMapMarkers_ = nullptr;
    model::Widget* worldMapMarkerTemplate_ = nullptr;
    std::vector<model::Widget*> worldMarkers_;
    std::optional<std::size_t> worldMapCurrent_;
    std::optional<std::size_t> worldMapOverride_;
    bool worldMapDirty_ = true;
    model::Widget* raid_ = nullptr;
    model::Widget* raidPlates_ = nullptr;
    model::Widget* raidLine_ = nullptr;
    model::Widget* raidDragPlate_ = nullptr;
    std::optional<bool> raidPresent_;
    struct RaidMember {
        model::Widget* root = nullptr;
        model::Widget* health = nullptr;
        model::Widget* name = nullptr;
        model::Widget* info = nullptr;
        model::Widget* leader = nullptr;
        ReadyMark ready{};
        std::optional<SlotId> id{};
        int percent = -1;
    };
    struct RaidGroup {
        model::Widget* line = nullptr;
        model::Widget* empty = nullptr;
        std::vector<RaidMember> members;
        std::size_t occupied = 0;
        bool active = false;
    };
    std::vector<RaidGroup> raidGroups_;
    TrackerList screenTracker_{}, mapTracker_{};
    QuestFilter questFilter_ = QuestFilter::Zone;
    bool trackerCollapsed_ = false;
    std::set<std::size_t> expandedQuests_;
    std::optional<std::size_t> trackerQuest_, trackerObjective_, popupQuest_;
    model::Widget* zoneMenu_ = nullptr;
    model::Widget* zoneLabel_ = nullptr;
    struct QuestMarker {
        model::Widget* root = nullptr;
        std::string texture{};
    };
    std::array<model::Widget*, 3> questMarkerTemplates_{};
    std::array<std::vector<QuestMarker>, 3> questMarkers_{};
    model::Widget* questForm_ = nullptr;
    model::Widget* questList_ = nullptr;
    model::Widget* questDetails_ = nullptr;
    model::WidgetTextView* questGoal_ = nullptr;
    model::Widget* questName_ = nullptr;
    model::Widget* questEmpty_ = nullptr;
    std::vector<model::Widget*> questRows_;
    std::optional<std::size_t> selectedQuest_;
    std::size_t selectedQuestRow_ = 0;
    std::array<model::Widget*, 5> questTabs_{};
    std::size_t questPage_ = 0;
    model::Widget* questSetCurrent_ = nullptr;
    model::Widget* questUnsetCurrent_ = nullptr;
    model::Widget* questShowMap_ = nullptr;
    model::Widget* characterForm_ = nullptr;
    model::Widget* characterInfo_ = nullptr;
    model::Widget* characterFeatures_ = nullptr;
    model::Widget* characterStats_ = nullptr;
    model::Widget* characterSpecial_ = nullptr;
    model::Widget* titleList_ = nullptr;
    bool characterTitlesReady_ = false;
    std::vector<std::pair<model::Widget*, QString>> titleRows_;
    std::vector<CharacterFolder> characterFolders_;
    std::vector<std::pair<DressSlot, Slot>> equipment_;
    std::array<model::Widget*, 4> characterTabs_{};
    std::array<model::Widget*, 4> characterPages_{};
    std::array<bool, 4> characterListsReady_{};
    std::size_t characterPage_ = 0;
    std::array<model::Widget*, kBookTabs> bookTabs_{};
    std::array<std::vector<BookEntry>, kBookTabs> bookEntries_;
    std::array<BookRow, kBookRows> bookRows_{};
    model::Widget* emptyBook_ = nullptr;
    BookTab bookTab_ = BookTab::Spells;
    std::size_t bookSpread_ = 0;
    model::Widget* escMenu_ = nullptr;
    std::array<model::Widget*, 5> escGears_{};
    bool gearsRunning_ = false;
    model::Widget* popup_ = nullptr;
    model::Widget* popupContainer_ = nullptr;
    model::Widget* popupTemplate_ = nullptr;
    std::vector<model::Widget*> popupRows_;
    std::optional<SlotId> popupTarget_;
    const model::Widget* popupMemberFrame_ = nullptr;
    bool popupAvatar_ = false;
    bool avatarFrameLocked_ = true;
    struct FrameDrag {
        model::Widget* widget = nullptr;
        render::Point offset{};
        std::optional<int> buffPanel{};
    };
    std::optional<FrameDrag> frameDrag_;
    std::optional<int> popupBuffPanel_;
    std::optional<BuffRef> pendingRemoval_;
    std::array<model::Widget*, 2> menuWindows_{};
    model::Widget* menuWindow_ = nullptr;
    model::Widget* addonEntries_ = nullptr;
    model::Widget* addonEntryTemplate_ = nullptr;
    model::Widget* addonHelp_ = nullptr;
    std::vector<model::Widget*> addonRows_;
    model::Widget* dialog_ = nullptr;
    model::Widget* dialogTitle_ = nullptr;
    model::Widget* dialogText_ = nullptr;
    model::Widget* dialogCancel_ = nullptr;
    std::optional<MenuDialog> pendingDialog_;
    model::Widget* inspect_ = nullptr;
    model::Widget* inspectTitle_ = nullptr;
    model::Widget* optionsForm_ = nullptr;
    model::Widget* optionsPanel_ = nullptr;
    model::Widget* optionsList_ = nullptr;
    model::Widget* optionsStatus_ = nullptr;
    std::array<model::Widget*, static_cast<std::size_t>(SettingsPage::Hotkeys) + 1> optionPages_{};
    std::array<model::Widget*, static_cast<std::size_t>(SettingsPage::Hotkeys) + 1> optionTabs_{};
    struct OptionControl {
        model::Widget* button = nullptr;
        model::Widget* value = nullptr;
        model::Widget* knob = nullptr;
        std::size_t option = 0;
    };
    struct HotkeyControl {
        model::Widget* button = nullptr;
        QString section{};
        QString bind{};
        int slot = 0;
    };
    std::vector<OptionControl> optionControls_;
    std::vector<HotkeyControl> hotkeyControls_;
    SettingsPage settingsPage_ = SettingsPage::Interface;
    QString rebindStatus_;
    struct AlchemyPanel {
        model::Widget* field = nullptr;
        static constexpr std::size_t kRows = 7;
        std::array<model::Widget*, kRows> rows{};
        std::array<Slot, kRows> products{};
        std::array<Slot, 5> ingredients{};
        std::array<Slot, 3> results{};
        Slot target{};
        std::vector<std::size_t> order{};
        std::optional<std::size_t> selected{};
        std::size_t offset = 0;
        QString query{};
        QString status{};
        bool byName = false;
        bool descending = false;
        bool autoFill = true;
        bool playing = false;
    };
    AlchemyPanel alchemy_{};
    [[nodiscard]] bool alchemyWheel(const model::Widget* picked, int direction);
    void updateAlchemyRecipes(model::Widget& list);
    void updateAlchemyGame(model::Widget& game);

    std::optional<std::uint64_t> hotkeyCapture_;
    enum class CraftSort : std::uint8_t { Book, Score, Name };
    struct CraftRow {
        model::Widget* root = nullptr;
        Slot result{};
        std::optional<std::size_t> recipe{};
    };
    struct CraftPanel {
        model::Widget* field = nullptr;
        model::Widget* recipes = nullptr;
        model::Widget* game = nullptr;
        model::Widget* status = nullptr;
        std::vector<CraftRow> rows{};
        std::vector<Slot> components{};
        std::vector<model::Widget*> dice{};
        Slot result{};
        std::vector<std::size_t> matches{};
        QString filter{};
        QString message{};
        std::optional<std::size_t> selection{};
        std::size_t offset = 0;
        CraftSort sort = CraftSort::Book;
        bool descending = false;
        bool repeat = false;
    };
    CraftPanel craft_{};
    [[nodiscard]] bool craftWheel(const model::Widget* picked, int direction);
    void setupCraftBook(model::Widget& form, model::Widget& recipes);
    void setupCraftDice(model::Widget& form, model::Widget& game);
    void updateCraftBook();
    void updateCraftDice();
    void fillCraft();
};

} // namespace aoui::emu
