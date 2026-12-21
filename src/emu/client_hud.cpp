#include "emu/client_hud.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QObject>
#include <QPainter>
#include <QString>
#include <QStringView>
#include <QTimeZone>

#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/global_constants.h"
#include "emu/graph_snapshot.h"
#include "emu/host_world.h"
#include "emu/host_world_parts.h"
#include "emu/indexing.h"
#include "emu/layer_colors.h"
#include "emu/text_values.h"
#include "emu/texture_ids.h"
#include "emu/widget_registry.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_map.h"
#include "emu/world_roster.h"
#include "emu/world_services.h"
#include "io/client_interface.h"
#include "model/textures.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "render/layout.h"
#include "render/text.h"
#include "render/texture_image.h"

namespace aoui::emu {
namespace {
using model::Widget;
using enum model::WidgetAlign;
using enum ItemContainer;

constexpr int kColumns = 6;
constexpr int kSlotsPerPlate = 12;
constexpr int kMaxDepositPlates = 40;
constexpr float kDepositPlateHeight = 128.0F;
constexpr int kActionsPerBar = 12;
constexpr int kFirstSideAction = 2 * kActionsPerBar;
constexpr int kActionSideBars = 2;
constexpr float kActionSlotSpacing = 1.0F;
constexpr float kSideBarInset = 4.0F;
constexpr int kActionCountdownPriority = 15;
constexpr float kMapMarkerRadius = 6.0F;
constexpr float kDragDistance = 4.0F;
static_assert(kFirstSideAction + kActionSideBars * kActionsPerBar <= ActionPanel::kSlots);

[[nodiscard]] Widget* child(Widget* parent, std::string_view name) {
    if (parent == nullptr)
        return nullptr;
    const auto children = WidgetRegistry::childrenOf(*parent);
    const auto found = std::ranges::find_if(
        children, [name](const Widget* widget) { return widget->Name == name; });
    return found == children.end() ? nullptr : *found;
}

[[nodiscard]] Widget* descendant(Widget* root, std::string_view name) {
    if (root == nullptr)
        return nullptr;
    if (auto* found = child(root, name))
        return found;
    for (auto* widget : WidgetRegistry::childrenOf(*root))
        if (auto* found = descendant(widget, name))
            return found;
    return nullptr;
}

[[nodiscard]] std::string numbered(std::string_view name, int number) {
    return std::format("{}{:02}", name, number + 1);
}

void stretch(Widget& widget, float inset = 0.0F) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_BOTH, .Pos = inset, .HighPos = inset};
    widget.Placement.Y = widget.Placement.X;
}

void positioned(Widget& widget, float x, float y, float width, float height) {
    widget.Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = x, .Size = width};
    widget.Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Pos = y, .Size = height};
}

[[nodiscard]] int barPercent(int value, int limit) {
    return limit > 0 ? static_cast<int>(std::clamp(100LL * value / limit, 0LL, 100LL)) : -1;
}

[[nodiscard]] const model::UITexture* mapMask(const Widget* viewport) {
    if (viewport == nullptr)
        return nullptr;
    return render::itemTexture(
        dynamic_cast<const model::UITextureItem*>(viewport->textureMask.target));
}

void fitTextWidth(Widget& widget, const QString& name, QStringView valueTag) {
    auto& axis = widget.Placement.X;
    const auto* view = dynamic_cast<const model::WidgetTextView*>(&widget);
    if (view == nullptr || qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr)
        return;
    render::TextContext context;
    context.runtimeValue = [&name, valueTag](const Widget&, QStringView tag) -> std::optional<QString> {
        return tag == valueTag ? std::optional{name} : std::nullopt;
    };
    const auto label = render::resolveText(*view, context);
    if (!label.valid)
        return;
    QFont font;
    if (!label.style.families.isEmpty())
        font.setFamilies(label.style.families);
    font.setPixelSize(label.style.pixelSize);
    font.setBold(label.style.bold);
    font.setItalic(label.style.italic);
    const double advance = QFontMetricsF(font).horizontalAdvance(label.text);
    // At fit-to-window zoom the rasterizer rounds the scaled font to whole pixels.
    const auto width =
        static_cast<float>(std::ceil(advance + label.style.pixelSize + 2.0 * label.style.outline));
    axis.Size =
        std::max(axis.MinSize.value_or(0.0F), std::min(axis.MaxSize.value_or(width), width));
    axis.Sizing = model::WidgetSizing::WIDGET_SIZING_DEFAULT;
}

void targetPet(WorldHost& world) {
    if (const auto* pet = world.roster().activePetOf(world.roster().avatarId()))
        world.setTargetSlot(pet->id, WorldHost::TargetInput::AlreadyRecorded);
}

void targetContact(WorldHost& world) {
    for (const auto& contact : world.settings().psionicContacts)
        if (const auto id = world.roster().uniqueUnitNamed(contact.subject)) {
            world.setTargetSlot(id, WorldHost::TargetInput::AlreadyRecorded);
            return;
        }
}

} // namespace

ClientHud::ClientHud(AddonRuntime& runtime, io::ClientInterface& source,
                     GameTextureResolver texture)
    : run_(&runtime), source_(&source), resolveTexture_(std::move(texture)) {}

void ClientHud::attach(std::string_view addon, Widget& form) {
    // Keep timed offers above the raid frames (5500), below windows the
    // player opens over them, including the inventory (6100).
    constexpr int kLootLayer = 5800;
    if (addon == "ContextLootBag" || addon == "RollGreedNeed" || addon == "LootMaster")
        form.Priority = kLootLayer + (addon == "LootMaster" ? 2 : addon == "RollGreedNeed" ? 1 : 0);
    if (addon == "Death")
        setupDeath(form);
    else if (addon == "ContextDamageVisualization" || addon == "ScrollingCombatText")
        setupCombatText(addon, form);
    else if (addon == "ProcsVisualization")
        setupProcs(form);
    else if (std::ranges::contains(io::ClientInterface::classAddons(), addon))
        setupClass(addon, form);
    else if (addon == "ContextLootBag")
        setupLoot(form);
    else if (addon == "ContextPlayerTrade")
        setupTrade(form);
    else if (addon == "ContextDragNDrop" || addon == "ContextSplitstack")
        setupQuantity(addon, form);
    else if (addon == "RollGreedNeed" || addon == "LootMaster")
        setupRolls(addon, form);
    else if (addon == "ContextActions")
        setupContext(form);
    else if (addon == "ContextBag")
        setupBag(form);
    else if (addon == "ContextDepositeBox")
        setupDeposit(form);
    else if (addon == "ContextActionbar")
        setupActionBar(form);
    else if (addon == "ActionbarControls") {
        actionLock_ = child(&form, "Locked");
        if (actionLock_ != nullptr)
            run_->binding().registry().setVariant(*actionLock_, actionBarLocked_ ? 1 : 0);
        action(actionLock_, Control::ActionLock);
        action(child(&form, "Settings"), Control::ActionSettings);
    } else if (addon == "Minimap")
        setupMinimap(form);
    else if (addon == "BossPlate")
        setupBossPlate(form);
    else if (addon == "Castbar")
        setupCastBar(avatarCast_, child(&form, "MainPanel"), true);
    else if (addon == "QuestTracker")
        setupTracker(TrackerView::Screen, form, child(&form, "MainPanel"));
    else if (addon == "Buffs")
        setupBuffs(form);
    else if (addon == "Plates") {
        avatarReady_ = {};
        avatar_ = setupUnit(child(&form, "Avatar"));
        target_ = setupUnit(child(&form, "Target"));
        setupCasters(addon, form);
        setupPets(addon, form);
        setupCastBar(targetCast_, child(target_.root, "Castbar"), false);
        action(at(avatar_.root, {"Frame", "Portrait"}), Control::Portrait, 0);
        action(at(target_.root, {"Frame", "Portrait"}), Control::Portrait, 1);
        if (avatar_.rage.gauge != nullptr)
            run_->binding().colours().set(*avatar_.rage.gauge, LayerColors::Layer::Background,
                                          QColor(255, 128, 32), {});
        target_.present = !run_->world()->targetSlot().has_value(); // force the first update
        mountPlate_ = child(&form, "Mount");
        mountHealth_ = setupBar(at(mountPlate_, {"Bar", "Health"}));
        if (mountHealth_.gauge)
            run_->binding().colours().set(*mountHealth_.gauge, LayerColors::Layer::Background,
                                          QColor(128, 255, 32), {});
        if (mountHealth_.label)
            mountHealth_.label->Placement.X = {
                .Align = WIDGET_ALIGN_BOTH, .Pos = 3.0F, .HighPos = 3.0F};
        if (auto* hungry = child(mountPlate_, "Hungry"))
            hungry->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 63.0F, .Size = 120.0F};
        updateMountPlate();
        targetOfTarget_ = setupCompactUnit(child(&form, "TargetsTarget"));
        displayedTargetOfTarget_.reset();
        action(targetOfTarget_.root, Control::TargetOfTarget);
        party_ = child(&form, "Party");
        if (party_ != nullptr)
            party_->PickChildrenOnly = true;
        partyPresent_.reset();
        for (auto&& [i, member] : std::views::enumerate(partyMembers_)) {
            auto* const root = child(party_, std::format("Member{:02}", i + 1));
            member = {.plate = setupCompactUnit(root), .crown = child(root, "Crown")};
            action(root, Control::PartyMember, static_cast<int>(i));
        }
    } else
        attachWindow(addon, form);
}

Widget* ClientHud::panel(Widget& parent, std::string name) {
    auto made = std::make_unique<model::WidgetPanel>();
    auto* const widget = made.get();
    widget->Name = std::move(name);
    widget->PickChildrenOnly = true;
    auto& bind = run_->binding();
    bind.snapshot()->adopt(std::move(made));
    static_cast<void>(bind.registry().reparent(*widget, parent));
    bind.registerClientWidgets(*widget, bind.clientOwner(parent));
    return widget;
}

Widget* ClientHud::copy(Widget& parent, const Widget& source, std::string name,
                        ChildPlacement placement) {
    auto& bind = run_->binding();
    auto* const widget = bind.snapshot()->instantiate(source).root;
    if (widget == nullptr)
        return nullptr;
    widget->Name = std::move(name);
    auto& registry = bind.registry();
    registry.index(*widget);
    const bool attached = placement == ChildPlacement::Element
                              ? registry.pushElement(parent, *widget, ElementEnd::Back)
                              : registry.reparent(*widget, parent);
    if (!attached)
        return nullptr;
    bind.registerClientWidgets(*widget, bind.clientOwner(parent));
    return widget;
}

void ClientHud::show(Widget* widget, bool value) {
    const auto& binding = run_->binding();
    if (widget == nullptr || !binding.registry().alive(*widget) ||
        widget->Visible.value_or(true) == value)
        return;
    widget->Visible = value;
    binding.registry().touch();
    if (!value)
        cancelDragFrom(*widget);
    if (binding.notifiesShow(*widget))
        visibilityChanges_.push_back(widget);
}

void ClientHud::flushVisibility() {
    const auto due = std::exchange(visibilityChanges_, {});
    const auto& binding = run_->binding();
    for (auto* widget : due)
        if (binding.registry().alive(*widget))
            binding.noteShown(*widget);
}

bool ClientHud::rememberText(const Widget* widget, const QString& tag, const QString& value) {
    if (widget == nullptr || !run_->binding().registry().alive(*widget))
        return false;
    auto& values = textCache_[widget];
    const auto old = values.constFind(tag);
    if (old != values.cend() && *old == value)
        return false;
    values.insert(tag, value);
    return true;
}

void ClientHud::text(Widget* widget, const QString& value) {
    QString escaped = value.toHtmlEscaped();
    escaped.replace(u'\n', QStringLiteral("<br/>"));
    markup(widget, QStringLiteral("<html><body>%1</body></html>").arg(escaped));
}

void ClientHud::markup(Widget* widget, const QString& value) {
    if (!rememberText(widget, QString{}, value))
        return;
    const auto& binding = run_->binding();
    binding.formats().set(*widget, value);
    binding.registry().touch();
}

void ClientHud::textValue(Widget* widget, const QString& value, const QString& tag) {
    if (!rememberText(widget, tag, value))
        return;
    const auto& binding = run_->binding();
    binding.textValues().set(*widget, tag, value);
    binding.registry().touch();
}

void ClientHud::action(const Widget* widget, Control control, int index,
                       std::optional<std::size_t> objective) {
    if (widget != nullptr)
        buttons_.insert_or_assign(widget, Button{.control = control, .index = index, .objective = objective});
}

ClientHud::Slot ClientHud::slotWidget(Widget& widget) {
    // Use the client's slot frame and add a transparent input overlay for its
    // item picture. The item changes independently from the frame's styling.
    auto* const frame = child(&widget, "Frame");
    auto* icon = child(frame, "Icon");
    if (icon == nullptr) {
        icon = panel(widget, "");
        stretch(*icon, 3.0F);
        icon->Priority = 5;
    }
    auto* count = child(frame, "Count");
    if (count == nullptr) {
        auto value = std::make_unique<model::WidgetTextView>();
        count = value.get();
        count->TransparentInput = true;
        count->Priority = 6;
        count->Placement.X = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 3.0F, .Size = 22.0F};
        count->Placement.Y = {.Align = WIDGET_ALIGN_HIGH, .HighPos = 1.0F, .Size = 15.0F};
        auto& bind = run_->binding();
        bind.snapshot()->adopt(std::move(value));
        static_cast<void>(bind.registry().reparent(*count, widget));
        bind.registerClientWidgets(*count, bind.clientOwner(widget));
    }
    const auto& binding = run_->binding();
    if (icon->BackLayer.empty()) {
        auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
        layer->Color = "0xffffffff";
        layer->Scaling = true;
        icon->BackLayer.target = binding.snapshot()->adopt(std::move(layer));
    }
    show(icon, false);
    return {.widget = &widget, .icon = icon, .count = count};
}

void ClientHud::setupBag(Widget& form) {
    addWindowShortcut(Window::Bag);
    bag_ = child(&form, "Bag");
    bagRows_.clear();
    bagSlots_.clear();
    tabs_.clear();
    bagPageSize_ = -1;
    shownPocket_ = -1;
    shownTabs_ = -1;
    pocket_ = 0;
    if (bag_ == nullptr)
        return;
    show(bag_, false);
    show(child(bag_, "Sorting"), false);
    action(child(bag_, "Close"), Control::BagClose);
    action(child(child(bag_, "Buttons"), "Sort"), Control::BagSort);
    auto* money = child(bag_, "Money");
    bagMoney_ = {child(money, "gold"), child(money, "silver"), child(money, "copper")};
    auto* area = child(bag_, "Area");
    for (int line = 0; auto* row = child(area, numbered("SlotLine", line)); ++line) {
        bagRows_.push_back(row);
        for (int col = 0; col < kColumns; ++col) {
            auto* slot = child(row, numbered("Item", col));
            const int index = static_cast<int>(bagSlots_.size());
            bagSlots_.push_back(slot == nullptr ? Slot{} : slotWidget(*slot));
            action(slot, Control::BagSlot, index);
        }
    }
    auto* tabs = child(bag_, "Tabs");
    for (int index = 0; auto* tab = child(tabs, numbered("Tab", index)); ++index) {
        tabs_.push_back(tab);
        action(tab, Control::BagTab, index);
    }
}

void ClientHud::setupDeposit(Widget& form) {
    deposit_ = child(&form, "MainPanel");
    depositSlots_.clear();
    depositWasOpen_ = false;
    auto* box = dynamic_cast<model::WidgetScrollableContainer*>(child(deposit_, "Container"));
    if (box == nullptr)
        return;
    if (auto* close = child(deposit_, "Close")) {
        action(close, Control::DepositClose);
        close->Name = "ButtonClose";
    }
    if (auto* sorting = child(deposit_, "SortSettings")) {
        sorting->Name = "Sorting";
        show(sorting, false);
    }
    for (auto* option : WidgetRegistry::childrenOf(*deposit_))
        if (option->Name.empty() && dynamic_cast<model::WidgetTextView*>(option) != nullptr)
            option->Name = "HeaderText";
    action(child(deposit_, "GoldenCorner"), Control::DepositClose);
    action(child(child(deposit_, "SortPanel"), "Sort"), Control::DepositSort);
    box->Name = "DepositeBoxContainer";
    // The data-only descriptor is sized before the native client fills it.
    box->Placement.Y.Size = 384.0F;
    form.Placement.X = deposit_->Placement.X;
    form.Placement.Y = deposit_->Placement.Y;
    form.Placement.Y.Sizing = model::WidgetSizing::WIDGET_SIZING_DEFAULT;
    form.Placement.Y.Size = 537.0F;
    stretch(*deposit_);
    auto* border = dynamic_cast<Widget*>(box->border.target);
    if (border == nullptr)
        border = panel(*box, "__Border");
    else
        border->Name = "__Border";
    auto content = std::make_unique<model::WidgetScrollableContainer>();
    auto* const scroll = content.get();
    scroll->Name = "__Content";
    scroll->clipContent = true;
    scroll->widgetsArrangement = model::WidgetsArrangement::WIDGETS_ARRANGEMENT_T2B;
    stretch(*scroll);
    auto& binding = run_->binding();
    auto& registry = binding.registry();
    binding.snapshot()->adopt(std::move(content));
    static_cast<void>(registry.reparent(*scroll, *border));
    binding.registerClientWidgets(*scroll, binding.clientOwner(*border));
    auto* const inner = panel(*scroll, "DepositeBoxContentInner");
    const auto* const plateSource =
        source_->relatedWidget("ContextDepositeBox", "DepositeBoxPlate");
    const auto* const slotSource = source_->relatedWidget("ContextDepositeBox", "DepositeBoxSlot");
    if (plateSource == nullptr || slotSource == nullptr)
        return;
    auto* plateTemplate = dynamic_cast<Widget*>(binding.snapshot()->ownClone(*plateSource));
    auto* slotTemplate = dynamic_cast<Widget*>(binding.snapshot()->ownClone(*slotSource));
    if (plateTemplate == nullptr || slotTemplate == nullptr)
        return;
    const int size = run_->world()->items().sizeOf(Deposite);
    const int occupiedPlates = size / kSlotsPerPlate + (size % kSlotsPerPlate != 0 ? 1 : 0);
    const int plates = std::clamp(occupiedPlates, 1, kMaxDepositPlates);
    positioned(*inner, 0.0F, 0.0F, 275.0F, static_cast<float>(plates) * kDepositPlateHeight);
    static_cast<void>(registry.pushElement(*scroll, *inner, ElementEnd::Back));
    for (int p = 0; p < plates; ++p) {
        auto* const plate = copy(*inner, *plateTemplate, numbered("SlotsPlate", p));
        if (plate == nullptr)
            break;
        plate->Placement.Y.Pos = static_cast<float>(p) * kDepositPlateHeight;
        for (int i = 0; i < kSlotsPerPlate; ++i) {
            auto* const slot = copy(*plate, *slotTemplate, numbered("Slot", i));
            if (slot == nullptr)
                break;
            const int row = i / kColumns;
            positioned(*slot, 8.0F + static_cast<float>(i % kColumns) * 44.0F,
                       16.0F + static_cast<float>(row) * 49.0F, 40.0F, 40.0F);
            action(slot, Control::DepositSlot, static_cast<int>(depositSlots_.size()));
            depositSlots_.push_back(slotWidget(*slot));
        }
    }
    show(deposit_, false);
}

void ClientHud::addMissingActionSideBars(Widget& form) {
    const auto* const prototype = child(child(&form, "ActionBar"), "Action01");
    if (prototype == nullptr)
        return;
    const float width = prototype->Placement.X.Size.value_or(0.0F);
    const float height = prototype->Placement.Y.Size.value_or(0.0F);
    if (width <= 0.0F || height <= 0.0F)
        return;

    // The client builds the side bars at runtime. Use the imported action
    // widget for each slot, including its text, art and reactions.
    const float step = height + kActionSlotSpacing;
    for (int column = 0; column < kActionSideBars; ++column) {
        std::string name = numbered("AddSide", column);
        if (child(&form, name) != nullptr)
            continue;
        auto* const side = panel(form, std::move(name));
        side->Priority = prototype->Priority;
        side->Placement.X = {.Align = WIDGET_ALIGN_HIGH,
                             .HighPos = kSideBarInset +
                                        static_cast<float>(column) * (width + kActionSlotSpacing),
                             .Size = width};
        side->Placement.Y = {.Align = WIDGET_ALIGN_CENTER,
                             .Size =
                                 step * static_cast<float>(kActionsPerBar) - kActionSlotSpacing};
        for (int row = 0; row < kActionsPerBar; ++row) {
            const int index = kFirstSideAction + column * kActionsPerBar + row;
            if (auto* const slot = copy(*side, *prototype, numbered("Action", index)))
                positioned(*slot, 0.0F, static_cast<float>(row) * step, width, height);
        }
    }
}

void ClientHud::setupActionBar(Widget& form) {
    static_assert(kHudActionSlots == kFirstSideAction + kActionSideBars * kActionsPerBar);
    actionSlots_ = {};
    actionSettings_ = child(&form, "Config");
    show(actionSettings_, false);
    action(at(actionSettings_, {"Cross"}), Control::ActionClose);
    // The compiled form also contains an unplaced custom bar prototype and
    // both backplates. Only the backplate for the active layout is drawn.
    show(child(&form, "Custom01"), false);
    const bool extended = child(&form, "AddLeft") != nullptr && child(&form, "AddRight") != nullptr;
    actionBackdrop_ = child(&form, "ActionBarBack");
    show(child(actionBackdrop_, "Mono"), !extended);
    show(child(actionBackdrop_, "Extended"), extended);
    addMissingActionSideBars(form);

    const auto& binding = run_->binding();
    actionBars_ = {child(&form, "ActionBar"), child(&form, "AddLeft"), child(&form, "AddRight"),
                   child(&form, "AddSide01"), child(&form, "AddSide02")};
    for (const auto& [i, bar] : std::views::enumerate(actionBars_))
        if (bar != nullptr)
            actionBarPlacements_.at(static_cast<std::size_t>(i)) = {bar->Placement.X, bar->Placement.Y};
    constexpr std::array configRows{"Show", "Size", "Opacity", "Count", "Line", "Active"};
    constexpr std::array labelNames{"LabelShow", "LabelSize", "LabelOpacity", "LabelCount",
                                    "LabelLine", "LabelActive"};
    for (const auto& [at, name] : std::views::enumerate(configRows)) {
        const auto i = static_cast<std::size_t>(at);
        auto* const row = child(child(actionSettings_, "Content"), name);
        const bool checkbox = i == 0 || i == 5;
        auto* const input = child(row, checkbox ? "Checkbox" : "Slider");
        actionConfigInputs_.at(i) = input;
        actionConfigLabels_.at(i) = child(row, "Value");
        textValue(child(row, "Label"), stockText("ContextActionbar", labelNames.at(i), name));
        action(input, Control::ActionConfig, static_cast<int>(i));
    }
    action(at(actionSettings_, {"Content", "Default"}), Control::ActionDefaults);
    textValue(at(actionSettings_, {"Header", "Label"}),
              stockText("ContextActionbar", "MsgSettingsHeader", "Action bar settings"),
              QStringLiteral("label"));
    for (auto&& [index, entry] : std::views::enumerate(actionSlots_)) {
        const auto i = static_cast<int>(index);
        auto* const slot = descendant(&form, numbered("Action", i));
        if (slot == nullptr)
            continue;
        if (i < kHudActionSlots) {
            const auto imported = source_->actionBinding(i);
            const QString number = QString::number(i + 1);
            constexpr int kFallbackKeys = 3;
            QStringList keys;
            if (imported)
                keys = imported->keys;
            else if (i < kFallbackKeys)
                keys.push_back(number);
            run_->world()->services().addStockActionBind(
                i, caption("Interface"),
                FixtureBind{.sysName = actionBindName(i),
                            .name = imported && !imported->name.isEmpty()
                                        ? imported->name : caption("Action slot %1").arg(number),
                            .keys = std::move(keys)});
        }
        auto* const frame = child(slot, "Frame");
        for (const auto* name :
             {"ProcsReady", "Flare", "ProcFlare", "Link", "TopLeftIcon", "StatIcon"})
            show(child(slot, name), false);
        for (const auto* name : {"Cooldown", "Duration", "Prepared", "Countdown"})
            show(child(frame, name), false);
        // The text in the compiled slot is a design-time example. Only a
        // live binding or stack counter can give these fields a real value.
        auto* const shortcut = child(slot, "Shortcut");
        show(shortcut, false);
        show(child(frame, "Count"), false);
        auto* icon = child(frame, "Icon");
        if (icon == nullptr) {
            icon = panel(*slot, "");
            stretch(*icon, 3.0F);
            icon->Priority = 5;
        }
        if (icon->BackLayer.empty()) {
            auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
            layer->Color = "0xffffffff";
            layer->Scaling = true;
            icon->BackLayer.target = binding.snapshot()->adopt(std::move(layer));
        }
        show(icon, false);

        auto* countdown = dynamic_cast<model::WidgetTextView*>(child(frame, "Countdown"));
        if (countdown == nullptr)
            countdown = label(frame != nullptr ? *frame : *slot, "__CooldownCountdown");
        stretch(*countdown);
        countdown->fade = 1.0F;
        countdown->Priority = kActionCountdownPriority;
        countdown->TransparentInput = true;
        show(countdown, false);
        entry = {.widget = slot, .icon = icon, .shortcut = shortcut, .countdown = countdown,
                 .originalX = slot->Placement.X, .originalY = slot->Placement.Y};
        action(slot, Control::Action, i);
    }
    applyActionConfig();
}

void ClientHud::applyActionConfig() {
    auto& registry = run_->binding().registry();
    show(actionBackdrop_, actionShowBackground_);
    const float scale = static_cast<float>(actionSize_) / 100.0F;
    const auto setSize = [scale](model::WidgetPlacement& axis) {
        if (axis.Size)
            axis.Size = *axis.Size * scale;
        if (axis.Pos)
            axis.Pos = *axis.Pos * scale;
    };
    for (const auto& [i, bar] : std::views::enumerate(actionBars_)) {
        if (!live(bar))
            continue;
        const auto& [x, y] = actionBarPlacements_.at(static_cast<std::size_t>(i));
        bar->Placement.X = x;
        bar->Placement.Y = y;
        if (i >= 3) {
            show(bar, actionExtra_);
            bar->fade = static_cast<float>(actionOpacity_) / 100.0F;
            if (actionHorizontal_)
                std::swap(bar->Placement.X.Size, bar->Placement.Y.Size);
        }
        if (bar->Placement.X.Size)
            bar->Placement.X.Size = *bar->Placement.X.Size * scale;
        if (bar->Placement.Y.Size)
            bar->Placement.Y.Size = *bar->Placement.Y.Size * scale;
    }
    for (const auto& [i, entry] : std::views::enumerate(actionSlots_)) {
        auto* const slot = entry.widget;
        if (!live(slot) || i >= kHudActionSlots)
            continue;
        show(slot, i < actionCount_);
        slot->Placement.X = entry.originalX;
        slot->Placement.Y = entry.originalY;
        if (i >= kFirstSideAction && actionHorizontal_) {
            std::swap(slot->Placement.X.Pos, slot->Placement.Y.Pos);
            slot->Placement.X.Align = WIDGET_ALIGN_LOW;
        }
        setSize(slot->Placement.X);
        setSize(slot->Placement.Y);
        if (i < kFirstSideAction)
            slot->fade = static_cast<float>(actionOpacity_) / 100.0F;
    }
    const std::array values{actionShowBackground_ ? 1 : 0, actionSize_, actionOpacity_,
                            actionCount_, actionHorizontal_ ? 2 : 1, actionExtra_ ? 1 : 0};
    const std::array positions{0.0F, static_cast<float>(actionSize_ - 60) / 60.0F,
        static_cast<float>(actionOpacity_ - 20) / 80.0F,
        static_cast<float>(actionCount_ - 12) / 36.0F, actionHorizontal_ ? 1.0F : 0.0F, 0.0F};
    for (const auto& [i, input] : std::views::enumerate(actionConfigInputs_)) {
        const auto at = static_cast<std::size_t>(i);
        if (live(input)) {
            if (i == 0 || i == 5)
                registry.setVariant(*input, values.at(at));
            else
                registry.setSliderPos(*input, positions.at(at));
        }
        textValue(actionConfigLabels_.at(at), QString::number(values.at(at)));
    }
    registry.touch();
}

void ClientHud::changeActionConfig(int index, float vx) {
    if (index == 0) {
        actionShowBackground_ = !actionShowBackground_;
    } else if (index == 5) {
        actionExtra_ = !actionExtra_;
    } else {
        const auto* const input = actionConfigInputs_.at(static_cast<std::size_t>(index));
        if (!live(input))
            return;
        const auto rect = run_->layout().rectOf(*input);
        if (!rect || rect->w <= 0.0F)
            return;
        const float fraction = std::clamp((vx - rect->x) / rect->w, 0.0F, 1.0F);
        switch (index) {
        case 1: actionSize_ = 60 + static_cast<int>(std::lround(60.0F * fraction)); break;
        case 2: actionOpacity_ = 20 + static_cast<int>(std::lround(80.0F * fraction)); break;
        case 3: actionCount_ = 12 + static_cast<int>(std::lround(36.0F * fraction)); break;
        case 4: actionHorizontal_ = fraction >= 0.5F; break;
        default: break;
        }
    }
    applyActionConfig();
}

void ClientHud::setupMinimap(Widget& form) {
    mapCircle_ = child(&form, "Circle");
    mapSquare_ = child(&form, "Square");
    auto* const title = child(&form, "Title");
    mapLocation_ = child(title, "Location");
    show(child(title, "Timer"), false);
    show(child(title, "ChannelPlate"), false);
    mapMarkerTemplate_ = child(&form, "MarkCheckpoint");
    mapCanvases_.clear();
    mapMarkers_.clear();
    for (auto* const shape : {mapCircle_, mapSquare_}) {
        show(child(shape, "Controls"), true);
        action(descendant(shape, "BtnZoomIn"), Control::ZoomIn);
        action(descendant(shape, "BtnZoomOut"), Control::ZoomOut);
        action(descendant(shape, "BtnMode"), Control::MinimapShape);
        action(descendant(shape, "BtnShowMap"), Control::WindowToggle,
               static_cast<int>(Window::Map));
        auto* const viewport = child(shape, "Map");
        if (viewport == nullptr)
            continue;
        viewport->clipContent = true;
        if (auto* const engine = child(viewport, "MapEngine"))
            stretch(*engine);
        if (const auto* layer =
                dynamic_cast<const model::WidgetLayerSimpleTexture*>(viewport->BackLayer.target)) {
            const auto* art = render::itemTexture(
                dynamic_cast<const model::UITextureItem*>(layer->textureItem.target));
            const auto* masked = maskedMapImage(art, mapMask(viewport), 1);
            if (masked == nullptr && art != nullptr)
                viewport->BackLayer = {};
            else if (masked != art)
                run_->binding().textures().set(*viewport, masked);
        }
    }
    action(child(title, "BtnMinimap"), Control::MinimapShape);
    selectMapShape(mapCircle_);
}

void ClientHud::selectMapShape(Widget* shape) {
    restoreMapCanvas();
    auto* const viewport = child(shape, "Map");
    mapControls_ = child(viewport, "MapEngine");
    mapFace_ = child(mapControls_, "Canvas");
    mapClock_ = child(child(shape, "Clock"), "Timer");
    mapClockSecond_.reset();
    mapMask_ = mapMask(viewport);
    mapDirty_ = true;
}

const model::UITexture* ClientHud::maskedMapImage(const model::UITexture* art,
                                                  const model::UITexture* clipMask, int zoom) {
    if (art == nullptr || clipMask == nullptr)
        return art;
    const auto found = std::ranges::find_if(maskedMapImages_, [&](const MaskedMapImage& entry) {
        return entry.source == art && entry.mask == clipMask && entry.zoom == zoom;
    });
    if (found != maskedMapImages_.end())
        return found->image;
    const auto source = render::loadTextureImage(*art);
    const auto mask = render::loadTextureImage(*clipMask);
    if (!source || !mask || source->isNull() || mask->isNull())
        return nullptr;

    // Sample the map around its centre. The viewport mask is applied after
    // zooming, so neither its outline nor its transparent corners move.
    QImage image(mask->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const double width = static_cast<double>(source->width()) / zoom;
    const double height = static_cast<double>(source->height()) / zoom;
    const QRectF sample((source->width() - width) / 2.0, (source->height() - height) / 2.0, width,
                        height);
    painter.drawImage(QRectF(image.rect()), *source, sample);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(0, 0, *mask);
    painter.end();

    auto result = std::make_unique<render::ImageTexture>(std::move(image));
    const auto* texture = result.get();
    run_->binding().snapshot()->adopt(std::move(result));
    maskedMapImages_.push_back({.source = art, .mask = clipMask, .zoom = zoom, .image = texture});
    return texture;
}

void ClientHud::setupCastBar(CastBar& bar, Widget* root, bool avatar) {
    bar = {.root = root,
           .gauge = child(root, avatar ? "CastProgress" : "Gauge"),
           .label = child(root, avatar ? "CastName" : "Label"),
           .icon = child(root, "Icon")};
    // Build 630 has no icon on the avatar bar. Give it a texture panel
    // inside the left cap, keeping the native progress geometry intact.
    if (avatar && root != nullptr && !bar.icon) {
        constexpr float kIconSize = 24.0F;
        bar.icon = panel(*root, "Icon");
        bar.icon->Placement.X = {.Align = WIDGET_ALIGN_LOW, .Pos = 12.0F, .Size = kIconSize};
        bar.icon->Placement.Y = {.Align = WIDGET_ALIGN_CENTER, .Size = kIconSize};
        bar.icon->Priority = 10;
        addTextureLayer(*bar.icon);
    }
    bar.time = avatar ? child(bar.label, "CastTime") : nullptr;
    if (bar.gauge != nullptr)
        bar.fullGauge = bar.gauge->Placement.X;
    // The target label and remaining time use internal text sizes in the client.
    // Give them the height of their parent and keep the imported alignment and formats.
    if (auto* const label = avatar ? bar.time : bar.label) {
        label->Placement.Y = {.Align = WIDGET_ALIGN_BOTH};
        if (!avatar)
            label->Placement.X = {.Align = WIDGET_ALIGN_BOTH};
    }
    show(bar.icon, false);
    show(root, false);
    const auto& world = *run_->world();
    updateCastBar(bar, avatar ? std::optional{world.roster().avatarId()} : world.targetSlot());
}

void ClientHud::updateCastBar(CastBar& bar, std::optional<SlotId> caster) {
    if (!live(bar.root))
        return;
    const auto& world = *run_->world();
    const auto* cast = caster ? world.castAction(*caster) : nullptr;
    if (bar.active != (cast != nullptr)) {
        bar.active = cast != nullptr;
        show(bar.root, bar.active);
    }
    if (cast == nullptr)
        return;

    const bool avatar = &bar == &avatarCast_;
    if (bar.name != cast->name) {
        bar.name = cast->name;
        textValue(bar.label, cast->name,
                  avatar ? QStringLiteral("cast_name") : QStringLiteral("value"));
        if (avatar && live(bar.label))
            fitTextWidth(*bar.label, cast->name, u"cast_name");
    }
    constexpr double kMsPerSecond = 1000.0;
    const auto elapsed = world.castProgressMs(*cast);
    const auto remaining = cast->durationMs - elapsed;
    const auto time = QString::number(static_cast<double>(remaining) / kMsPerSecond, 'f', 1);
    textValue(avatar ? bar.time : bar.label, time,
              avatar ? QStringLiteral("cast_time") : QStringLiteral("timer"));
    if (live(bar.icon) && bar.imageRef != cast->imageRef) {
        bar.imageRef = cast->imageRef;
        const auto* icon = !bar.imageRef.isEmpty() && resolveTexture_
                               ? resolveTexture_(bar.imageRef.toStdString())
                               : nullptr;
        run_->binding().textures().set(*bar.icon, icon);
        show(bar.icon, icon != nullptr);
        run_->binding().registry().touch();
    }
    if (!live(bar.gauge))
        return;
    const auto fraction =
        static_cast<float>(static_cast<double>(elapsed) / static_cast<double>(cast->durationMs));
    auto& axis = bar.gauge->Placement.X;
    const bool stretched = bar.fullGauge.Align == WIDGET_ALIGN_BOTH;
    float extent = bar.fullGauge.Size.value_or(0.0F) * fraction;
    if (stretched) {
        const auto rect = run_->layout().rectOf(*bar.root);
        if (!rect)
            return;
        const float inset = bar.fullGauge.HighPos.value_or(0.0F);
        const float width = std::max(0.0F, rect->w - inset - bar.fullGauge.Pos.value_or(0.0F));
        extent = inset + width * (1.0F - fraction);
    }
    auto& field = stretched ? axis.HighPos : axis.Size;
    if (field != extent) {
        field = extent;
        run_->binding().registry().touch();
    }
}

ClientHud::Plate ClientHud::setupUnit(Widget* root) {
    auto* const bars = child(root, "Bars");
    auto* const frame = child(root, "Frame");
    auto* const portrait = child(frame, "Portrait");
    // The portrait's decorative frame is drawn above its button and lets
    // input through to the portrait in the client.
    for (auto* decoration : {child(frame, "FrameFront"), child(frame, "UnitQuality")})
        if (decoration != nullptr)
            decoration->TransparentInput = true;
    auto* const level = child(root, "Level");
    auto* const label = child(root, "LabelFrame");
    for (const auto* name :
         {"HaloExpBar", "HaloSign", "PriestVars", "NecromancerPool", "Crown", "Absorb"})
        show(child(root, name), false);
    show(child(bars, "WarlockRage"), false);
    show(child(level, "Soul"), false);
    show(child(label, "ClassIcon"), false);
    show(child(portrait, "Splash"), false);
    show(child(portrait, "Label"), false);
    const auto clear = [this](Widget* widget) {
        show(widget, false);
        return widget;
    };
    const auto health = setupBar(child(bars, "Health"));
    if (health.gauge != nullptr)
        run_->binding().colours().set(*health.gauge, LayerColors::Layer::Background,
                                      QColor(128, 255, 32), {});
    return {.root = root,
            .name = child(label, "Label"),
            .level = child(child(level, "Avatar"), "Label"),
            .combat = clear(child(portrait, "Combat")),
            .quality = clear(child(frame, "UnitQuality")),
            .pvp = clear(child(root, "PvPFlag")),
            .health = health,
            .mana = setupBar(child(bars, "Mana")),
            .rage = setupBar(child(bars, "Rage"))};
}

ClientHud::Plate ClientHud::setupCompactUnit(Widget* root) {
    auto plate = setupUnit(root);
    plate.level = at(root, {"Level", "Label"});
    show(at(root, {"Level", "Flare"}), false);
    show(child(root, "Offline"), false);
    show(child(root, "PetBar"), false);
    show(root, false);
    plate.present = false;
    return plate;
}

ClientHud::Bar ClientHud::setupBar(Widget* root) {
    auto* const gauge = child(root, "Gauge");
    for (const auto* name : {"AntiHeal", "Slice", "Growth", "Glare", "Invulnerable"})
        show(child(root, name), false);
    show(gauge, true);
    return {.root = root,
            .gauge = gauge,
            .label = child(root, "Text"),
            .gaugeInset = gauge == nullptr ? 0.0F : gauge->Placement.X.HighPos.value_or(0.0F)};
}

void ClientHud::updateBar(Bar& bar, int percent, const QString& label) {
    const auto& registry = run_->binding().registry();
    if (bar.root == nullptr || !registry.alive(*bar.root))
        return;
    const auto previous = std::exchange(bar.percent, percent);
    if (!previous || (*previous < 0) != (percent < 0))
        show(bar.root, percent >= 0);
    textValue(bar.label, label);
    if (!live(bar.gauge) || percent < 0 || (bar.gaugeWidth > 0.0F && previous == percent))
        return;
    // Compact frames can be hidden when attached. Measure once they enter layout.
    if (bar.gaugeWidth <= 0.0F)
        bar.gaugeWidth = run_->layout().rectOf(*bar.gauge).value_or(render::Rect{}).w;
    if (bar.gaugeWidth <= 0.0F)
        return;
    const float fraction = static_cast<float>(percent) / 100.0F;
    auto& placement = bar.gauge->Placement.X;
    if (placement.Align == WIDGET_ALIGN_BOTH)
        placement.HighPos = bar.gaugeInset + bar.gaugeWidth * (1.0F - fraction);
    else
        placement.Size = bar.gaugeWidth * fraction;
    run_->binding().registry().touch();
}

void ClientHud::setupBossPlate(Widget& form) {
    bossPanel_ = child(&form, "BossPanel");
    bossTemplate_ = child(&form, "BossItem");
    bossContainer_ = child(bossPanel_, "BossContainer");
    bosses_.clear();
    bossPresent_ = false;
    show(bossPanel_, false);
    show(bossTemplate_, false);
    if (!bossPanel_ || !bossContainer_)
        return;
    bossPanel_->PickChildrenOnly = true;
    bossContainer_->PickChildrenOnly = true;
    // Two unnamed decorations cover the full list in the client template.
    for (auto* decoration : WidgetRegistry::childrenOf(*bossContainer_))
        if (decoration->Name.empty())
            decoration->TransparentInput = true;
    // The imported DND covers the whole panel. Reserve its top strip for
    // dragging so the rows below remain direct click targets.
    constexpr float kGripHeight = 14.0F;
    bossContainer_->Placement.Y.Pos = kGripHeight;
    if (auto* grip = child(bossPanel_, "DND")) {
        grip->Placement.Y = {.Align = WIDGET_ALIGN_LOW, .Size = kGripHeight};
        grip->PickChildrenOnly = false;
        grip->TransparentInput = false;
        auto* dots = label(*grip, "Grip");
        stretch(*dots);
        markup(dots,
               QStringLiteral("<body alignx='center' color='0xffdfc494' shadow='1'>• • •</body>"));
        show(grip, true);
        action(grip, Control::BossMove);
    }
}

void ClientHud::updateBossPlate() {
    if (!live(bossPanel_) || !live(bossContainer_) || !live(bossTemplate_))
        return;
    const auto& roster = run_->world()->roster();
    const auto eligible = [](const WorldRoster::UnitSlot* slot) {
        return slot && slot->role == Role::Mob && !slot->unit.player && slot->unit.bossPlate &&
               slot->unit.inCombat && !slot->unit.dead && slot->unit.health > 0;
    };
    for (auto& row : bosses_) {
        if (row.id && !eligible(roster.find(*row.id))) {
            row.id.reset();
            show(row.root, false);
        }
    }
    const auto height = bossTemplate_->Placement.Y.Size.value_or(35.0F);
    float top = 0.0F;
    for (const auto* slot : roster.withRole(Role::Mob)) {
        if (!eligible(slot))
            continue;
        auto row = std::ranges::find(bosses_, slot->id, &BossMember::id);
        if (row == bosses_.end())
            row = std::ranges::find(bosses_, std::optional<SlotId>{}, &BossMember::id);
        if (row == bosses_.end()) {
            bosses_.emplace_back();
            row = std::prev(bosses_.end());
        }
        if (!live(row->root)) {
            const auto index = std::distance(bosses_.begin(), row);
            auto* root =
                copy(*bossContainer_, *bossTemplate_, std::format("BossItem{:02}", index + 1));
            if (!root)
                break;
            *row = {
                .root = root, .name = child(root, "Name"), .health = setupBar(child(root, "Bar"))};
            row->health.label = child(root, "Health");
            if (row->health.label)
                row->health.label->Placement.X = {
                    .Align = WIDGET_ALIGN_HIGH, .HighPos = 22.0F, .Size = 48.0F};
            action(root, Control::BossMember, static_cast<int>(index));
        }
        if (!row->id) {
            row->id = slot->id;
            show(row->root, true);
        }
        if (!std::exchange(bossPresent_, true))
            show(bossPanel_, true);
        if (row->root->Placement.Y.Pos != top) {
            row->root->Placement.Y.Pos = top;
            run_->binding().registry().touch();
        }
        top += height;
        textValue(row->name, slot->unit.name, QStringLiteral("name"));
        const int percent = std::max(0, barPercent(slot->unit.health, slot->unit.maxHealth));
        updateBar(row->health, percent, QString::number(percent));
    }
    if (top == 0.0F) {
        if (std::exchange(bossPresent_, false))
            show(bossPanel_, false);
        return;
    }
    const float size = top + bossContainer_->Placement.Y.Pos.value_or(0.0F);
    if (bossPanel_->Placement.Y.Size != size) {
        bossPanel_->Placement.Y.Size = size;
        run_->binding().registry().touch();
    }
}

void ClientHud::updateUnit(Plate& plate, const FixtureUnit* unit) {
    if (plate.root == nullptr || !run_->binding().registry().alive(*plate.root))
        return;
    if (plate.present != (unit != nullptr)) {
        plate.present = unit != nullptr;
        show(plate.root, plate.present);
    }
    if (unit == nullptr)
        return;
    const auto notify = [this](Widget* widget, bool& previous, bool current) {
        if (current != std::exchange(previous, current))
            show(widget, current);
    };
    notify(plate.combat, plate.inCombat, unit->inCombat);
    notify(plate.quality, plate.elite,
           !unit->player && unit->quality != UnitQuality::Common &&
               unit->quality != UnitQuality::Critter);
    notify(plate.pvp, plate.pvpFlag, unit->pvpFlag);
    textValue(plate.name, unit->name);
    textValue(plate.level, QString::number(unit->level));
    const int health = unit->dead ? 0 : barPercent(unit->health, unit->maxHealth);
    const int manaLimit = unit->manaType == ManaType::None ? 0 : unit->maxMana;
    const int mana = std::clamp(unit->mana, 0, std::max(0, manaLimit));
    const int rage =
        unit->className == QStringLiteral("WARRIOR") ? std::clamp(unit->rage, 0, kMaxRage) : -1;
    updateBar(plate.health, health, QString::number(health) + u'%');
    updateBar(plate.mana, barPercent(mana, manaLimit), QString::number(mana));
    updateBar(plate.rage, rage, QString::number(rage));
}

void ClientHud::updateSlot(Slot& slot, std::optional<ItemId> item) {
    if (slot.widget == nullptr || !run_->binding().registry().alive(*slot.widget))
        return;
    const auto* existing = item ? run_->world()->items().find(*item) : nullptr;
    const int count = existing == nullptr ? 0 : existing->count;
    if (slot.item == item && slot.stack == count)
        return;
    if (drag_ && drag_->widget == slot.widget)
        cancelDrag();
    slot.item = item;
    slot.stack = count;
    const auto* icon = existing != nullptr && resolveTexture_ && !existing->imageRef.isEmpty()
                           ? resolveTexture_(existing->imageRef.toStdString())
                           : nullptr;
    run_->binding().textures().set(*slot.icon, icon);
    show(slot.icon, icon != nullptr);
    text(slot.count, count > 1 ? QString::number(count) : QString{});
}

void ClientHud::updateBag() {
    if (bag_ == nullptr || !run_->binding().registry().alive(*bag_))
        return;
    const auto& items = run_->world()->items();
    const int size = items.sizeOf(Inventory);
    const int pages = inventoryPocketCount(size);
    pocket_ = std::clamp(pocket_, 0, std::max(0, pages - 1));
    const int start = pocket_ * kInventoryPocketSize;
    const int pageSize = std::clamp(size - start, 0, kInventoryPocketSize);
    if (bagPageSize_ != pageSize) {
        bagPageSize_ = pageSize;
        for (const auto& [at, row] : std::views::enumerate(bagRows_))
            show(row, at * kColumns < pageSize);
        for (const auto& [at, slot] : std::views::enumerate(bagSlots_))
            show(slot.widget, at < pageSize);
    }
    if (shownPocket_ != pocket_ || shownTabs_ != pages) {
        shownPocket_ = pocket_;
        shownTabs_ = pages;
        for (const auto& [at, tab] : std::views::enumerate(tabs_)) {
            run_->binding().registry().setVariant(*tab, at == pocket_ ? 1 : 0);
            show(tab, at < pages);
        }
    }
    for (int i = 0; i < pageSize && std::cmp_less(i, bagSlots_.size()); ++i)
        updateSlot(bagSlots_.at(static_cast<std::size_t>(i)), items.at(Inventory, start + i));
    const auto money = run_->world()->settings().money;
    text(bagMoney_.at(0), QString::number(money / 10000));
    text(bagMoney_.at(1), QString::number(money / 100 % 100));
    text(bagMoney_.at(2), QString::number(money % 100));
}

void ClientHud::updateDeposit() {
    if (deposit_ == nullptr || !run_->binding().registry().alive(*deposit_))
        return;
    auto& world = *run_->world();
    const bool interacting = world.containerInteracting(Deposite);
    if (depositWasOpen_ != interacting) {
        depositWasOpen_ = interacting;
        show(deposit_, interacting);
        if (interacting)
            noteWindow(Window::Deposit);
    }
    const bool accessible = world.containerOpen(Deposite);
    if (interacting || accessible)
        for (const auto& [at, slot] : std::views::enumerate(depositSlots_))
            updateSlot(slot, accessible ? world.items().at(Deposite, static_cast<int>(at))
                                        : std::nullopt);
}

const QString& ClientHud::actionBindName(int slot) {
    static const auto names = [] {
        std::array<QString, kHudActionSlots> result;
        for (auto&& [i, name] : std::views::enumerate(result))
            name = QStringLiteral("ActionSlot%1").arg(i + 1);
        return result;
    }();
    return names.at(static_cast<std::size_t>(slot));
}

void ClientHud::updateActionBar() {
    auto& world = *run_->world();
    for (auto&& [i, entry] : std::views::enumerate(actionSlots_)) {
        if (!live(entry.widget))
            continue;
        if (i < kHudActionSlots) {
            const auto* key = world.services().bind(QStringLiteral("Interface"),
                                                    actionBindName(static_cast<int>(i)));
            const QString shortcut = key == nullptr ? QString{} : key->keys.value(0);
            textValue(entry.shortcut, shortcut);
            show(entry.shortcut, !shortcut.isEmpty());
        }
        const auto* action = world.activePanel().action(static_cast<int>(i));
        const auto& spells = world.settings().spells;
        std::string image;
        std::int64_t remaining = 0;
        bool gained = false;
        if (action != nullptr && action->type == ActionType::Spell && action->index < spells.size()) {
            const auto& spell = spells.at(action->index);
            gained = gainedSpell(spell);
            image = spell.imageRef.toStdString();
            remaining = world.spellCooldownRemaining(spell);
            if (!spell.ignoreGlobalCooldown)
                remaining = std::max(remaining, world.globalCooldownRemaining());
        }
        show(child(entry.widget, "ProcsReady"), gained);
        if (remaining > 0) {
            constexpr std::int64_t kMsPerSecond = 1000;
            const auto seconds = 1 + (remaining - 1) / kMsPerSecond;
            markup(entry.countdown, QStringLiteral("<body alignx=\"center\" aligny=\"middle\" fontsize=\"24\""
                                              " color=\"0xffffffff\" outline=\"1\" bold=\"1\">%1</body>")
                                  .arg(seconds));
        }
        show(entry.countdown, remaining > 0);
        if (!live(entry.icon))
            continue;
        if (action != nullptr && action->type == ActionType::Item &&
            std::in_range<std::uint32_t>(action->index))
            if (const auto* item = world.items().find(static_cast<ItemId>(action->index)))
                image = item->imageRef.toStdString();
        if (action)
            if (const auto ride = mountRide(*action))
                image = world.mounts().image(*ride).toStdString();
        if (action && action->type == ActionType::Emote)
            if (const auto* emote = atOrNull(world.services().emotes(), action->index))
                image = emote->imageRef.toStdString();
        if (image == entry.image)
            continue;
        entry.image = std::move(image);
        const auto* icon = resolveTexture_ && !entry.image.empty() ? resolveTexture_(entry.image) : nullptr;
        run_->binding().textures().set(*entry.icon, icon);
        show(entry.icon, icon != nullptr);
        run_->binding().registry().touch();
    }
}

std::optional<int> ClientHud::actionForKey(const QString& key) const {
    for (const auto& [i, entry] : std::views::enumerate(actionSlots_) | std::views::take(kHudActionSlots)) {
        const auto* bind = run_->world()->services().bind(QStringLiteral("Interface"),
                                                          actionBindName(static_cast<int>(i)));
        if (bind != nullptr && bind->keys.contains(key, Qt::CaseInsensitive) && shown(entry.widget))
            return static_cast<int>(i);
    }
    return std::nullopt;
}

void ClientHud::activateAction(int index) {
    auto& world = *run_->world();
    const auto* action = world.activePanel().action(index);
    if (action == nullptr)
        return;
    if (action->type == ActionType::Item && std::in_range<std::uint32_t>(action->index)) {
        use(static_cast<ItemId>(action->index));
        return;
    }
    if (action->type == ActionType::Emote) {
        addChatLine(world.playEmote(action->index));
        updateEmotions();
        return;
    }
    if (const auto ride = mountRide(*action)) {
        if (world.mounts().active() == ride->mount && world.mounts().activeSkin() == ride->look)
            world.dismount();
        else
            world.summon(*ride);
        updateCasts();
    } else if (action->type == ActionType::Spell && world.startCasting(action->index)) {
        updateCasts();
    }
}

TooltipRequest ClientHud::tooltipAt(const Widget* picked) const {
    if (!acceptsPointer(picked) || activeDrag())
        return {};
    const auto button = buttonAt(picked);
    if (!button)
        return {};
    if (button->control == Control::BuffSlot || button->control == Control::BuffMove ||
        button->control == Control::BuffExpand)
        return buffTooltip(*button);
    if (button->control == Control::ClassAction)
        return classTooltip(button->index);
    if (button->control == Control::BattleGrounds)
        return battleGroundsTooltip(*button);
    if (button->control == Control::Loot)
        return lootTooltip(*button);
    if (button->control == Control::Roll)
        return rollTooltip(*button);
    if (button->control == Control::Context)
        return contextTooltip(*button);
    if (button->control == Control::VendorCell)
        return vendorTooltip(button->index);
    if (button->control == Control::BagSlot || button->control == Control::DepositSlot) {
        const auto& cells = button->control == Control::BagSlot ? bagSlots_ : depositSlots_;
        const auto* cell = atOrNull(cells, button->index);
        const auto* item = cell && cell->item ? run_->world()->items().find(*cell->item) : nullptr;
        if (item && item->count > 1 && shown(cell->widget) && live(splitControls_.panel))
            return {.active = true,
                    .name = item->name,
                    .description = caption("Alt+drag to split this stack"),
                    .rect = run_->layout().rectOf(*cell->widget)};
    }
    if (button->control == Control::SpellbookEntry)
        return bookTooltip(button->index);
    if (button->control == Control::CharacterItem || button->control == Control::CharacterVeteran)
        return characterTooltip(*button);
    if (button->control == Control::TalentCell || button->control == Control::TalentField)
        return talentTooltip(*button);
    if (button->control == Control::EmoteCell) {
        const auto* cell = atOrNull(emotes_, button->index);
        return cell ? emoteTooltip(cell->emote, cell->root) : TooltipRequest{};
    }
    if (button->control == Control::StableCell) {
        const auto* cell = atOrNull(stable_.cells, button->index);
        return cell && cell->action ? mountTooltip(*cell->action, cell->root) : TooltipRequest{};
    }
    if (button->control != Control::Action)
        return {};
    auto& world = *run_->world();
    const auto* action = world.activePanel().action(button->index);
    if (action && action->type == ActionType::Emote)
        return emoteTooltip(action->index, picked);
    if (action && mountRide(*action))
        return mountTooltip(*action, picked);
    if (action == nullptr || action->type != ActionType::Spell ||
        action->index >= world.settings().spells.size())
        return {};
    const auto* slot = atOrNull(actionSlots_, button->index);
    return spellTooltip(world.settings().spells.at(action->index), slot == nullptr ? nullptr : slot->widget);
}

void ClientHud::updateMinimap() {
    if (mapControls_ == nullptr || mapFace_ == nullptr ||
        !run_->binding().registry().alive(*mapFace_))
        return;
    const auto& world = *run_->world();
    const auto current = world.maps().current();
    const auto* map = current ? world.maps().map(*current) : nullptr;
    const auto& location = world.settings().zoneName;
    if (rememberText(mapLocation_, {}, location)) {
        const auto& binding = run_->binding();
        binding.textValues().set(*mapLocation_, QStringLiteral("value"), location);
        fitTextWidth(*mapLocation_, location, u"value");
        binding.registry().touch();
    }
    updateMapClock();
    if (!mapDirty_ && current == currentMap_)
        return;
    currentMap_ = current;
    mapDirty_ = false;
    const auto* art =
        map && resolveTexture_ && !map->texture.empty() ? resolveTexture_(map->texture) : nullptr;
    if (art == nullptr && map != nullptr)
        art = source_->mapTexture(map->sysName.toStdString());
    const auto rect = run_->layout().rectOf(*mapControls_).value_or(render::Rect{});
    const auto* clipMask = mapMask_ != nullptr ? mapMask_ : mapMask(mapFace_);
    const auto* picture = maskedMapImage(art, clipMask, mapZoom_);
    auto& canvas = mapCanvases_[mapFace_];
    const bool available = picture != nullptr;
    if (std::exchange(canvas.available, available).value_or(true) != available)
        show(mapFace_, available);
    if (art == nullptr) {
        restoreMapCanvas();
    } else {
        const auto& binding = run_->binding();
        if (!mapCanvasStyle_)
            mapCanvasStyle_ = MapCanvasStyle{.x = mapFace_->Placement.X,
                                             .y = mapFace_->Placement.Y,
                                             .texture = binding.textures().value(*mapFace_)};
        if (mapFace_->BackLayer.empty()) {
            auto*& layer = canvas.layer;
            if (layer == nullptr) {
                auto added = std::make_unique<model::WidgetLayerSimpleTexture>();
                added->Color = "0xffffffff";
                added->Scaling = true;
                layer = added.get();
                binding.snapshot()->adopt(std::move(added));
            }
            mapCanvasStyle_->addedLayer = layer;
            mapFace_->BackLayer.target = layer;
        }
        binding.textures().set(*mapFace_, picture);
        const float expansion = picture == art ? static_cast<float>(mapZoom_ - 1) * 0.5F : 0.0F;
        stretch(*mapFace_);
        mapFace_->Placement.X.Pos = -rect.w * expansion;
        mapFace_->Placement.X.HighPos = -rect.w * expansion;
        mapFace_->Placement.Y.Pos = -rect.h * expansion;
        mapFace_->Placement.Y.HighPos = -rect.h * expansion;
        binding.registry().touch();
    }
    updateMapMarkers(map, rect);
}

void ClientHud::updateMapClock() {
    const auto& binding = run_->binding();
    const auto& world = *run_->world();
    if (mapClock_ == nullptr || !binding.registry().alive(*mapClock_))
        return;
    const auto timestamp = base::addSaturating(world.settings().epochMs, world.nowMs());
    const auto second =
        std::chrono::floor<std::chrono::seconds>(std::chrono::milliseconds{timestamp}).count();
    if (mapClockSecond_ == second)
        return;
    mapClockSecond_ = second;
    const QTime time = QDateTime::fromMSecsSinceEpoch(timestamp, QTimeZone::UTC).time();
    binding.textValues().set(*mapClock_, QStringLiteral("hours"),
                             time.toString(QStringLiteral("HH")));
    binding.textValues().set(*mapClock_, QStringLiteral("minutes"),
                             time.toString(QStringLiteral("mm")));
    binding.textValues().set(*mapClock_, QStringLiteral("seconds"),
                             time.toString(QStringLiteral("ss")));
    binding.registry().touch();
}

void ClientHud::restoreMapCanvas() {
    const auto style = std::exchange(mapCanvasStyle_, std::nullopt);
    const auto& binding = run_->binding();
    if (!style || mapFace_ == nullptr || !binding.registry().alive(*mapFace_))
        return;
    mapFace_->Placement.X = style->x;
    mapFace_->Placement.Y = style->y;
    if (style->addedLayer != nullptr && style->addedLayer == mapFace_->BackLayer.target)
        mapFace_->BackLayer.target = nullptr;
    if (style->texture)
        binding.textures().set(*mapFace_, *style->texture);
    else
        binding.textures().reset(*mapFace_);
    binding.registry().touch();
}

void ClientHud::updateMapMarkers(const FixtureZonesMap* map, const render::Rect& rect) {
    // Each shape keeps its own widgets. Reuse them across map changes, zoom
    // and shape switches, and only allocate for visible entries.
    auto& markers = mapMarkers_[mapControls_];
    const auto& registry = run_->binding().registry();
    std::size_t visible = 0;
    if (map && map->geo && map->geo->width > 0 && map->geo->height > 0 && mapMarkerTemplate_ &&
        rect.w > 0.0F && rect.h > 0.0F) {
        for (const auto& entry : map->markerObjects) {
            const double x = 0.5 + (((entry.posX - map->geo->x) / map->geo->width) - 0.5) * mapZoom_;
            const double y = 0.5 - (((entry.posY - map->geo->y) / map->geo->height) - 0.5) * mapZoom_;
            if (!(0 <= x && x <= 1 && 0 <= y && y <= 1))
                continue;
            if (mapMask_ != nullptr &&
                std::hypot(std::abs(x - 0.5) + static_cast<double>(kMapMarkerRadius / rect.w),
                           std::abs(y - 0.5) + static_cast<double>(kMapMarkerRadius / rect.h)) >
                    0.5)
                continue;
            const auto* definition = run_->world()->maps().markerNamed(entry.marker);
            const auto* icon = definition != nullptr && resolveTexture_
                                   ? resolveTexture_(definition->icon)
                                   : nullptr;
            if (icon == nullptr)
                continue;
            if (visible == markers.size())
                markers.push_back(nullptr);
            auto*& marker = markers.at(visible);
            if (marker == nullptr || !registry.alive(*marker))
                marker = copy(*mapControls_, *mapMarkerTemplate_, "");
            if (marker == nullptr)
                break;
            run_->binding().textures().set(*marker, icon);
            positioned(*marker, static_cast<float>(x) * rect.w - kMapMarkerRadius,
                       static_cast<float>(y) * rect.h - kMapMarkerRadius, 2 * kMapMarkerRadius,
                       2 * kMapMarkerRadius);
            marker->PickChildrenOnly = true;
            show(marker, true);
            ++visible;
        }
    }
    for (auto* marker : std::span{markers}.subspan(visible))
        show(marker, false);
    run_->binding().registry().touch();
}

void ClientHud::updateCasts() {
    const auto& world = *run_->world();
    updateReadyCheck();
    updateDeath();
    updateCombatText();
    updateMountPlate();
    updateBarriers();
    updateCasters();
    updatePets();
    updateProcs();
    updateStable();
    updateActionBar();
    updateCastBar(avatarCast_, world.roster().avatarId());
    updateCastBar(targetCast_, world.targetSlot());
    flushVisibility();
}

void ClientHud::update() {
    updateLoot();
    updateRolls();
    updateContext();
    updateBag();
    updateDeposit();
    updateMinimap();
    const auto& world = *run_->world();
    updateUnit(avatar_, &world.avatar());
    const auto target = world.targetSlot();
    const auto* unit = target ? world.roster().find(*target) : nullptr;
    updateUnit(target_, unit == nullptr ? nullptr : &unit->unit);
    displayedTargetOfTarget_ = world.targetOfTargetSlot();
    const auto* nextUnit = displayedTargetOfTarget_
                               ? world.roster().find(*displayedTargetOfTarget_)
                               : nullptr;
    updateUnit(targetOfTarget_, nextUnit == nullptr ? nullptr : &nextUnit->unit);
    updateBossPlate();
    updateParty();
    updateBuffs();
    updateWindows();
    updateQuantity();
    updateTrade();
    if (drag_ && !sourceIsCurrent(*drag_))
        cancelDrag();
    updateCasts();
}

std::optional<ClientHud::Button> ClientHud::buttonAt(const Widget* picked) const {
    for (const auto* at = picked; at != nullptr;) {
        if (const auto button = buttons_.find(at); button != buttons_.end())
            return button->second;
        const auto* record = run_->binding().registry().find(*at);
        at = record == nullptr ? nullptr : record->parent;
    }
    return std::nullopt;
}

bool ClientHud::bind(std::string_view name) {
    if (name.starts_with("class_action_0") && name.size() == 15 &&
        name.back() >= '1' && name.back() <= '8')
        return classCommand(name.back() - '1');
    if (name == "ToggleBag" && bag_ != nullptr && run_->binding().registry().alive(*bag_)) {
        show(bag_, !bag_->Visible.value_or(true));
        if (shown(bag_))
            noteWindow(Window::Bag);
        updateBag();
        flushVisibility();
        return true;
    }
    if (name == "ToggleDeposit" && deposit_ != nullptr &&
        run_->binding().registry().alive(*deposit_)) {
        auto& world = *run_->world();
        const bool changed = world.toggleDepositInteraction();
        update();
        return changed;
    }
    if (live(contextPanel_) && (name == "Interact" || name.starts_with("context_"))) {
        const auto bindName =
            name == "Interact" ? QStringLiteral("context_01") : QString::fromLatin1(name);
        for (const auto& [slot, cell] : std::views::enumerate(contextCells_))
            if (cell.bind == bindName && cell.index)
                return useContext(static_cast<int>(slot));
    }
    if ((name == "Interact" || name == "context_01") && live(window(Window::Npc)))
        return talkToNpc();
    if (name == "ToggleMap")
        return toggleWindow(Window::Map);
    if (name == "ToggleQuestLog")
        return toggleWindow(Window::QuestLog);
    if (name == "ToggleCharacter")
        return toggleWindow(Window::Character);
    if (name == "ToggleCurrency")
        return toggleCurrency();
    if (name == "ToggleTalents")
        return toggleWindow(Window::Talents);
    if (name == "ToggleStable")
        return toggleWindow(Window::Stable);
    if (name == "ToggleCraft")
        return toggleWindow(Window::Craft);
    if (name == "ToggleAlchemy")
        return toggleWindow(Window::Alchemy);
    if (name == "ToggleLFG" || name == "toggle_lfg")
        return toggleWindow(Window::Lfg);
    if (name == "ToggleScoreBoard" || name == "toggle_scoreboard")
        return toggleWindow(Window::ScoreBoard);
    if (name == "ToggleCalendar" || name == "toggle_calendar")
        return toggleWindow(Window::Calendar);
    if (name == "ToggleGuild")
        return toggleWindow(Window::Guild);
    if (name == "ToggleSocial")
        return toggleWindow(Window::Social);
    if (name == "ToggleSpellbook")
        return toggleWindow(Window::Spellbook);
    return false;
}

bool ClientHud::key(const QString& text) {
    if (const auto slot = classForKey(text))
        return classCommand(*slot);
    if (const auto slot = contextForKey(text))
        return useContext(*slot);
    for (const auto& shortcut : kWindowShortcuts) {
        const auto* binding =
            run_->world()->services().bind(QStringLiteral("Interface"), QString::fromLatin1(shortcut.action));
        if (binding != nullptr && binding->keys.contains(text, Qt::CaseInsensitive) &&
            live(window(shortcut.window)))
            return bind(shortcut.action);
    }
    if (const auto slot = actionForKey(text)) {
        activateAction(*slot);
        return true;
    }
    return false;
}

bool ClientHud::hasKey(const QString& key) const {
    const auto& services = run_->world()->services();
    if (services.waitingRebind() || classForKey(key) || contextForKey(key))
        return true;
    for (const auto& shortcut : kWindowShortcuts) {
        const auto* binding = services.bind(QStringLiteral("Interface"), QString::fromLatin1(shortcut.action));
        if (live(window(shortcut.window)) && binding != nullptr &&
            binding->keys.contains(key, Qt::CaseInsensitive))
            return true;
    }
    return actionForKey(key).has_value() || (key == u"/" && canOpenChat());
}

void ClientHud::use(ItemId id) {
    auto& world = *run_->world();
    const auto placement = world.items().placementOf(id);
    if (!placement || !world.containerOpen(placement->container))
        return;
    const auto* item = world.items().find(id);
    if (!item || !item->enabled)
        return;
    if (placement->container == Inventory && world.workshop()) {
        const auto& settings = world.settings();
        if (item->sysName == settings.craftTool || item->sysName == settings.alchemyTool) {
            const auto which =
                item->sysName == settings.craftTool ? Window::Craft : Window::Alchemy;
            if (!shown(window(which)))
                static_cast<void>(
                    toggleWindow(which)); // An unavailable profession leaves the bag alone.
            return;
        }
        if (shown(window(Window::Craft))) {
            if (craftIngredient(id))
                update();
            return; // A rejected material is never consumed as a normal item.
        }
        if (shown(window(Window::Alchemy))) {
            if (alchemyIngredient(id))
                update();
            return;
        }
    }
    if (item->dressSlot) {
        world.equipItem(id, *item->dressSlot);
    } else {
        world.requestItemUse(id, 1);
    }
    update();
}

void ClientHud::sort(ItemContainer container) {
    auto& world = *run_->world();
    if (container == Deposite && !world.containerOpen(container))
        return;
    auto& items = world.items();
    const int first = container == Inventory ? pocket_ * kInventoryPocketSize : 0;
    const int size = container == Inventory ? bagPageSize_ : items.sizeOf(container);
    if (size <= 0)
        return;
    const auto& contents = items.contentsOf(container);
    std::vector<std::pair<int, const FixtureItem*>> occupied;
    for (const auto& [slot, id] : std::ranges::subrange(contents.lower_bound(first),
                                                        contents.lower_bound(first + size)))
        if (const auto* item = items.find(id))
            occupied.emplace_back(slot, item);
    std::ranges::stable_sort(occupied, [](const auto& a, const auto& b) {
        return a.second->name < b.second->name;
    });
    std::map<int, int> moves;
    for (const auto& [index, slot] : std::views::enumerate(occupied))
        moves.emplace(first + static_cast<int>(index), slot.first);
    if (items.arrange(container, moves, Packing::AsGiven))
        world.announceItems(container == Inventory ? "EVENT_INVENTORY_CHANGED"
                                                   : "EVENT_DEPOSITE_BOX_CHANGED");
    update();
}

bool ClientHud::memberClick(const Widget* picked, Button button, bool right, float vx, float vy) {
    auto& world = *run_->world();
    const auto frame = memberFrame(picked);
    if (!frame || !world.roster().exists(frame->id))
        return false;
    const bool self = frame->id == world.roster().avatarId();
    if (right) {
        openPopup(self, vx, vy, {}, frame);
    } else if (!self && button.control == Control::RaidMember &&
               world.canCommand(WorldHost::Party::Raid)) {
        beginDrag(frame->root, nullptr, RaidDrag{.id = frame->id, .group = button.index}, vx, vy);
    } else {
        world.setTargetSlot(frame->id, WorldHost::TargetInput::AlreadyRecorded);
        update();
    }
    return true;
}

void ClientHud::containerClick(Button button, SlotGesture gesture, float x, float y) {
    auto& world = *run_->world();
    const auto container = button.control == Control::BagSlot ? Inventory : Deposite;
    if (!world.containerOpen(container))
        return;
    const int slot = button.index + (container == Inventory ? pocket_ * kInventoryPocketSize : 0);
    const auto id = world.items().at(container, slot);
    const auto* row = atOrNull(container == Inventory ? bagSlots_ : depositSlots_, button.index);
    const auto* item = id ? world.items().find(*id) : nullptr;
    // A peer VM can replace or consume a stack between painting and pressing.
    if (!row || row->item != id || !item || item->count != row->stack) {
        update();
        return;
    }
    if (gesture == SlotGesture::Drag) {
        beginDrag(row->widget, row->icon,
                  ItemDrag{.container = container, .slot = slot, .item = *id, .count = row->stack},
                  x, y);
    } else if (container == Inventory && shown(window(Window::Vendor))) {
        if (world.sellToVendor(slot))
            update();
    } else if (container == Inventory && shown(window(Window::Auction))) {
        auctionDrop(*id);
    } else {
        use(*id);
    }
}

bool ClientHud::frameClick(const Button& button, float vx, float vy) {
    const bool movingBoss = button.control == Control::BossMove;
    if (!movingBoss && (button.index != 0 || avatarFrameLocked_))
        return menuClick(button);
    auto* frame = movingBoss ? bossPanel_ : avatar_.root;
    if (shown(frame))
        if (const auto rect = run_->layout().rectOf(*frame))
            frameDrag_ =
                FrameDrag{.widget = frame, .offset = {.x = vx - rect->x, .y = vy - rect->y}};
    return true;
}

bool ClientHud::click(const Widget* picked, bool right, float vx, float vy, int modifiers) {
    const auto button = buttonAt(picked);
    if (!button)
        return false;
    auto& world = *run_->world();
    if (button->control == Control::BuffSlot || button->control == Control::BuffMove ||
        button->control == Control::BuffExpand)
        return buffClick(*button, right, vx, vy);
    if (button->control == Control::RaidMember || button->control == Control::PartyMember)
        return memberClick(picked, *button, right, vx, vy);
    if (button->control == Control::VendorCell &&
        modifiers == static_cast<int>(KeyboardFlag::Shift)) {
        // The shifted left click is the client's item link, never a purchase.
        if (right)
            openPurchase(button->index);
        return true;
    }
    if (right && button->control != Control::BagSlot && button->control != Control::DepositSlot)
        return contextClick(*button, vx, vy);
    switch (button->control) {
    case Control::ClassAction:
        return classCommand(button->index);
    case Control::PetPortrait:
        targetPet(world);
        break;
    case Control::PsiTarget:
        targetContact(world);
        break;
    case Control::QuantityStep:
        stepQuantity(button->index, modifiers);
        break;
    case Control::BossMove:
    case Control::Portrait:
        return frameClick(*button, vx, vy);
    case Control::BattleGrounds:
        return battleGroundsClick(*button, vx, vy);
    case Control::BagTab:
        if (pocket_ != button->index) {
            if (live(bag_))
                cancelDragFrom(*bag_);
            pocket_ = button->index;
            updateBag();
            if (const auto* tab = atOrNull(tabs_, pocket_))
                fadeIn(*tab);
        }
        break;
    case Control::BagSort:
        sort(Inventory);
        break;
    case Control::DepositSort:
        sort(Deposite);
        break;
    case Control::BagSlot:
    case Control::DepositSlot:
        containerClick(*button, right ? SlotGesture::Activate : SlotGesture::Drag, vx, vy);
        break;
    case Control::CharacterItem: {
        const auto* entry = atOrNull(equipment_, button->index);
        if (entry == nullptr)
            return false;
        const auto& [dress, slot] = *entry;
        if (const auto id = world.items().worn(Equipment, dress))
            beginDrag(slot.widget, slot.icon, EquipmentDrag{.slot = dress, .item = *id}, vx, vy);
        break;
    }
    case Control::EmoteCell: {
        const auto* cell = atOrNull(emotes_, button->index);
        if (!cell || right)
            return false;
        beginDrag(cell->root, cell->icon, EmoteDrag{.cell = button->index, .emote = cell->emote},
                  vx, vy);
        break;
    }
    case Control::StableCell: {
        const auto* cell = atOrNull(stable_.cells, button->index);
        if (!cell || !cell->action)
            return false;
        if (!mountRide(*cell->action)) {
            stableClick(*button);
            break;
        }
        beginDrag(cell->root, cell->icon,
                  StableDrag{.cell = button->index, .action = *cell->action}, vx, vy);
        break;
    }
    case Control::SpellbookEntry: {
        const auto* spell = std::get_if<BookSpell>(bookEntry(button->index));
        if (spell == nullptr)
            return false;
        const auto& row = bookRows_.at(static_cast<std::size_t>(button->index));
        beginDrag(row.root, row.slot.icon,
                  SpellDrag{.row = button->index, .spell = spell->index}, vx, vy);
        break;
    }
    case Control::Action: {
        const auto* slot = atOrNull(actionSlots_, button->index);
        const auto* action = world.activePanel().action(button->index);
        if (slot != nullptr && action != nullptr) {
            beginDrag(slot->widget, slot->icon,
                      ActionPress{.slot = button->index, .action = *action}, vx, vy);
        }
        break;
    }
    case Control::ActionSettings:
        if (live(actionSettings_))
            show(actionSettings_, !actionSettings_->Visible.value_or(true));
        break;
    case Control::ActionClose:
        show(actionSettings_, false);
        break;
    case Control::ActionConfig:
        changeActionConfig(button->index, vx);
        break;
    case Control::ActionDefaults:
        actionCount_ = kHudActionSlots;
        actionOpacity_ = 100;
        actionSize_ = 100;
        actionShowBackground_ = true;
        actionHorizontal_ = false;
        actionExtra_ = true;
        applyActionConfig();
        break;
    case Control::ActionLock:
        if (live(actionLock_)) {
            actionBarLocked_ = !actionBarLocked_;
            auto& registry = run_->binding().registry();
            registry.setVariant(*actionLock_, actionBarLocked_ ? 1 : 0);
        }
        break;
    case Control::ZoomIn:
    case Control::ZoomOut:
        mapZoom_ = std::clamp(mapZoom_ + (button->control == Control::ZoomIn ? 1 : -1), 1, 5);
        mapDirty_ = true;
        updateMinimap();
        break;
    case Control::MinimapShape:
        if (mapCircle_ && mapSquare_) {
            const bool circle = mapCircle_->Visible.value_or(true);
            show(mapCircle_, !circle);
            show(mapSquare_, circle);
            selectMapShape(circle ? mapSquare_ : mapCircle_);
            updateMinimap();
        }
        break;
    default:
        return windowClick(*button, picked, vx);
    }
    flushVisibility();
    return true;
}

bool ClientHud::Drag::movedTo(float x, float y) const {
    return std::abs(x - pressX) + std::abs(y - pressY) >= kDragDistance;
}

void ClientHud::beginDrag(const Widget* widget, const Widget* icon, DragSource source,
                          float x, float y) {
    drag_ = Drag{.widget = widget,
                 .icon = icon,
                 .source = source,
                 .build = run_->world()->activeBuildIndex(),
                 .pressX = x,
                 .pressY = y};
}

void ClientHud::cancelDrag() {
    frameDrag_.reset();
    const auto drag = std::exchange(drag_, std::nullopt);
    if (drag && std::holds_alternative<RaidDrag>(drag->source))
        hideRaidDrag();
}

void ClientHud::cancelDragFrom(const Widget& ancestor) {
    if (drag_ && under(drag_->widget, &ancestor))
        cancelDrag();
    if (frameDrag_ && under(frameDrag_->widget, &ancestor))
        frameDrag_.reset();
}

bool ClientHud::sourceIsCurrent(const Drag& drag) const {
    if (!shown(drag.widget))
        return false;
    auto& world = *run_->world();
    if (const auto* item = std::get_if<ItemDrag>(&drag.source)) {
        const auto* current = world.items().find(item->item);
        const auto& cells = item->container == Inventory ? bagSlots_ : depositSlots_;
        const auto cell = std::ranges::find(cells, drag.widget, &Slot::widget);
        return current != nullptr && cell != cells.end() && cell->item == item->item &&
               current->count == item->count && world.containerOpen(item->container) &&
               world.items().at(item->container, item->slot) == item->item;
    }
    if (const auto* item = std::get_if<EquipmentDrag>(&drag.source))
        return world.items().worn(Equipment, item->slot) == item->item;
    if (const auto* raider = std::get_if<RaidDrag>(&drag.source)) {
        const auto frame = memberFrame(drag.widget);
        const auto* slot = world.roster().find(raider->id);
        return frame && frame->id == raider->id && slot != nullptr &&
               slot->raidGroup == raider->group &&
               world.canCommand(WorldHost::Party::Raid);
    }
    if (world.activeBuildIndex() != drag.build)
        return false;
    if (const auto* press = std::get_if<ActionPress>(&drag.source)) {
        const auto* current = world.activePanel().action(press->slot);
        return current != nullptr && *current == press->action;
    }
    if (const auto* emote = std::get_if<EmoteDrag>(&drag.source)) {
        const auto* cell = atOrNull(emotes_, emote->cell);
        return cell != nullptr && cell->root == drag.widget && cell->emote == emote->emote;
    }
    if (const auto* mount = std::get_if<StableDrag>(&drag.source)) {
        const auto* cell = atOrNull(stable_.cells, mount->cell);
        return cell != nullptr && cell->root == drag.widget && cell->action == mount->action &&
               mountRide(mount->action).has_value();
    }
    const auto& spell = std::get<SpellDrag>(drag.source);
    const auto* entry = std::get_if<BookSpell>(bookEntry(spell.row));
    return entry != nullptr && entry->index == spell.spell;
}

bool ClientHud::canEditActionBar() const {
    return !actionBarLocked_ && !run_->world()->avatar().inCombat;
}

const ClientHud::Drag* ClientHud::activeDrag() const {
    if (!drag_ || !drag_->moved || !sourceIsCurrent(*drag_))
        return nullptr;
    const bool editsActionBar = std::holds_alternative<SpellDrag>(drag_->source) ||
                                std::holds_alternative<StableDrag>(drag_->source) ||
                                std::holds_alternative<EmoteDrag>(drag_->source) ||
                                std::holds_alternative<ActionPress>(drag_->source);
    if (editsActionBar && !canEditActionBar())
        return nullptr;
    return &*drag_;
}

std::optional<render::RunHooks::DragPreview> ClientHud::dragPreview(float x, float y) const {
    const auto* drag = activeDrag();
    if (drag == nullptr || !shown(drag->icon))
        return std::nullopt;
    const auto* texture = run_->binding().textures().value(*drag->icon).value_or(nullptr);
    const auto bounds = run_->layout().rectOf(*drag->icon);
    if (texture == nullptr || !bounds || bounds->w <= 0.0F || bounds->h <= 0.0F)
        return std::nullopt;
    return render::RunHooks::DragPreview{
        .texture = texture,
        .bounds = {.x = x - bounds->w / 2.0F, .y = y - bounds->h / 2.0F,
                   .w = bounds->w, .h = bounds->h}};
}

void ClientHud::dropOnAction(const Drag& drag, int slot) {
    auto& world = *run_->world();
    if (world.activeBuildIndex() != drag.build)
        return;
    auto& panel = world.activePanel();

    const auto* press = std::get_if<ActionPress>(&drag.source);
    if (press != nullptr && !drag.moved && press->slot == slot) {
        activateAction(slot);
        return;
    }
    if (!drag.moved || !canEditActionBar())
        return;

    bool changed = false;
    if (press != nullptr) {
        changed = panel.swapActions(press->slot, slot);
    } else if (const auto* mount = std::get_if<StableDrag>(&drag.source)) {
        changed = panel.bindAction(slot, mount->action);
    } else if (const auto* emote = std::get_if<EmoteDrag>(&drag.source)) {
        changed =
            panel.bindAction(slot, PanelAction{.type = ActionType::Emote, .index = emote->emote});
    } else if (const auto* spell = std::get_if<SpellDrag>(&drag.source)) {
        changed =
            panel.bindAction(slot, PanelAction{.type = ActionType::Spell, .index = spell->spell});
    } else if (const auto* item = std::get_if<ItemDrag>(&drag.source);
               item != nullptr && item->container == Inventory) {
        const auto* record = world.items().find(item->item);
        if (record != nullptr && (record->kinds.usable || record->dressSlot))
            changed = panel.bindAction(
                slot, PanelAction{.type = ActionType::Item, .index = index(item->item)});
    }
    if (changed) {
        updateActionBar();
        world.fireEvent("EVENT_ACTION_PANEL_CHANGED");
        flushVisibility();
    }
}

void ClientHud::drop(const Widget* picked, float vx, float vy, int modifiers) {
    if (frameDrag_) {
        frameDrag_.reset();
        return;
    }
    auto drag = std::exchange(drag_, std::nullopt);
    if (!drag)
        return;
    const auto* raider = std::get_if<RaidDrag>(&drag->source);
    const auto target = buttonAt(picked);
    if (raider)
        hideRaidDrag();
    if (!sourceIsCurrent(*drag) || !acceptsPointer(picked))
        return;
    drag->moved = drag->moved || drag->movedTo(vx, vy);

    auto& world = *run_->world();
    const auto* item = std::get_if<ItemDrag>(&drag->source);
    if (item && item->container == Inventory && drag->moved) {
        if (target && target->control == Control::TradeSlot && shown(trade_.main) &&
            world.exchange() && trade_.serial == world.exchange()->serial) {
            world.addExchangeItem(target->index, item->item);
            update();
            return;
        }
        if (shown(window(Window::Vendor)) && under(picked, window(Window::Vendor))) {
            if (world.sellToVendor(item->slot))
                update();
            return;
        }
        if (target && target->control == Control::AuctionItem && shown(window(Window::Auction))) {
            auctionDrop(item->item);
            return;
        }
    }
    if (!target)
        return;
    if (raider) {
        if (target->control == Control::RaidMember) {
            const auto frame = memberFrame(picked);
            if (frame && drag->moved)
                world.swapRaidMembers(raider->id, frame->id);
            else if (frame && frame->id == raider->id)
                world.setTargetSlot(frame->id, WorldHost::TargetInput::AlreadyRecorded);
        } else if (target->control == Control::RaidEmpty && drag->moved) {
            world.moveRaidMember(raider->id, target->index);
        }
        update();
        return;
    }
    if (const auto* emote = std::get_if<EmoteDrag>(&drag->source);
        emote && !drag->moved && target->control == Control::EmoteCell &&
        target->index == emote->cell) {
        addChatLine(world.playEmote(emote->emote));
        update();
        return;
    }
    if (const auto* mount = std::get_if<StableDrag>(&drag->source);
        mount && !drag->moved && target->control == Control::StableCell &&
        target->index == mount->cell) {
        stableClick(*target);
        return;
    }
    if (target->control == Control::Action) {
        dropOnAction(*drag, target->index);
        return;
    }
    if (!drag->moved)
        return;
    if (target->control == Control::CharacterItem) {
        const auto* entry = atOrNull(equipment_, target->index);
        if (item != nullptr && item->container == Inventory && entry != nullptr) {
            world.equipItem(item->item, entry->first);
            update();
        }
        return;
    }
    if (target->control != Control::BagSlot && target->control != Control::DepositSlot)
        return;
    const ItemContainer container = target->control == Control::BagSlot ? Inventory : Deposite;
    const int slot = target->index + (container == Inventory ? pocket_ * kInventoryPocketSize : 0);
    if (item != nullptr)
        dropStack(*item, container, slot, modifiers);
    else if (const auto* worn = std::get_if<EquipmentDrag>(&drag->source);
             worn != nullptr && container == Inventory && world.unequipItemToSlot(worn->item, slot))
        update();
}

} // namespace aoui::emu
