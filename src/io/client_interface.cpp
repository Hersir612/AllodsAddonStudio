#include "io/client_interface.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QKeySequence>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QThread>
#include <QtEndian>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/client_database.h"
#include "io/client_preparation.h"
#include "io/client_ui_profile.h"
#include "io/game_resources.h"
#include "io/pak.h"
#include "io/texture_loader.h"
#include "io/zlib_inflate.h"
#include "model/registry.h"
#include "model/text_ref.h"
#include "model/textures.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_enums.h"
#include "model/widget_layer.h"
#include "model/widget_layer_animated.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_layer_tiled.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

namespace aoui::io {
namespace {

using namespace client;
constexpr int kMaxObjectDepth = 96;
constexpr int kHexDigitsPerByte = 2;
constexpr int kSchemaDigits = kHexDigitsPerByte * sizeof(quint64);
constexpr int kStampDigits = kHexDigitsPerByte * sizeof(quint32);
constexpr qsizetype kMaxIndexedAddonsOrMaps = 4096;
constexpr qsizetype kMaxInterfacePakEntries = 65'536;
constexpr qsizetype kMaxLocalizedCharacters = 32'768;
constexpr std::size_t kMaxFormInstances = 16'384;
constexpr std::size_t kMaxTemplateInstances = 64;
// State prelude order. Bard and priest are part of Plates.
constexpr auto kClassAddons = std::to_array<std::string_view>(
    {"StalkerCartridgeBelt2", "ClassAddonWarlock", "ClassAddonNecromancer", "ClassAddonDruid",
     "ClassAddonEngineer", "ClassAddonWarrior", "ClassAddonPaladin", "ClassAddonPsionic",
     "ClassAddonMage"});
constexpr auto kStockForms = std::to_array<std::string_view>({"ContextBag",
                                                              "ContextDepositeBox",
                                                              "ContextActionbar",
                                                              "ActionbarControls",
                                                              "Minimap",
                                                              "Plates",
                                                              "ProcsVisualization",
                                                              "ContextDamageVisualization",
                                                              "ScrollingCombatText",
                                                              "Death",
                                                              "Raid",
                                                              "ChatInput",
                                                              "ChatLog",
                                                              "Map",
                                                              "EscMenu",
                                                              "Options",
                                                              "QuestLog",
                                                              "ContextCharacter2",
                                                              "Spellbook",
                                                              "Buffs",
                                                              "Castbar",
                                                              "QuestTracker",
                                                              "BossPlate",
                                                              "ContextSocial",
                                                              "ContextGuild",
                                                              "ContextStable",
                                                              "ContextTalents",
                                                              "ContextEmotions",
                                                              "NpcTalk",
                                                              "ContextVendorTrade",
                                                              "MailBox",
                                                              "ContextAuction",
                                                              "ContextLootBag",
                                                              "RollGreedNeed",
                                                              "LootMaster",
                                                              "ContextActions",
                                                              "ContextPlayerTrade",
                                                              "ContextDragNDrop",
                                                              "ContextSplitstack",
                                                              "LFG",
                                                              "EventCalendar",
                                                              "MatchMakingScoreBoard",
                                                              "CraftV22",
                                                              "AlchemyV2",
                                                              "BattleGrounds"});

// Count occurrences, including shared descendants. Instantiation gives every
// occurrence separate widget storage. Layers and textures stay shared.
[[nodiscard]] bool widgetTreeFits(const model::Widget& root, std::size_t remaining) {
    const auto visit = [&remaining](this auto const& self, const model::Widget& widget, int depth) -> bool {
        if (depth >= kMaxObjectDepth || remaining == 0)
            return false;
        --remaining;
        const auto inspect = [&](const model::XdbObject* object) {
            const auto* child = dynamic_cast<const model::Widget*>(object);
            return child == nullptr || self(*child, depth + 1);
        };
        for (const auto& child : widget.Children)
            if (!inspect(child.target))
                return false;
        if (const auto* box = dynamic_cast<const model::WidgetContainer*>(&widget);
            box != nullptr && !inspect(box->border.target))
            return false;
        if (const auto* scroll = dynamic_cast<const model::WidgetScrollableContainer*>(&widget);
            scroll != nullptr && !inspect(scroll->scrollBar.target))
            return false;
        return true;
    };
    return visit(root, 0);
}

[[nodiscard]] std::expected<PakArchive, QString> clientPak(const fs::path& packs,
                                                           std::string_view name) {
    auto pak = PakArchive::open(resolveCaseInsensitive(packs / utf8ToPath(name)));
    if (!pak && name == "BaseLocall.pak")
        pak = PakArchive::open(packs / "BaseLocall_x64.pak");
    return pak;
}

[[nodiscard]] bool saveFile(const fs::path& path, QByteArrayView data) {
    QSaveFile file(toQString(path));
    return file.open(QIODevice::WriteOnly) && file.write(data.data(), data.size()) == data.size() &&
           file.commit();
}

// A cheap check for changes while a parsed store is still alive. Reopening
// a store on disk always verifies the full unpacked bytes against the digest
// written at extraction time, including databases that still parse successfully.
struct FileState {
    fs::file_time_type modified;
    std::uintmax_t size;
    bool operator==(const FileState&) const = default;
};

[[nodiscard]] FileState fileState(const fs::path& path) {
    std::error_code ec;
    return {.modified = fs::last_write_time(path, ec), .size = fs::file_size(path, ec)};
}

[[nodiscard]] bool verifiedDatabase(const fs::path& path, const QString& expected) {
    QFile manifest(toQString(path) + QStringLiteral(".sha256"));
    QFile file(toQString(path));
    if (!manifest.open(QIODevice::ReadOnly) || !file.open(QIODevice::ReadOnly) ||
        file.size() > kMaxDatabaseBytes)
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    constexpr qint64 kChunkBytes = 1024LL * 1024;
    while (!file.atEnd()) {
        if (base::canceled())
            return false;
        const auto block = file.read(kChunkBytes);
        if (block.isEmpty())
            return false;
        hash.addData(block);
        base::progress(file.fileName(), static_cast<int>(file.pos()),
                       static_cast<int>(file.size()));
    }
    return manifest.read(256) == expected.toUtf8() + hash.result().toHex();
}

} // namespace

struct ClientInterface::Data : ClientDatabase {
    ClientUiProfile profile;
    Offset localizedRoot{};
    // A localized relocation indexes the language database's root array.
    // It has its own offsets, types and pack numbering.
    std::unique_ptr<Data> language;
    fs::path cacheDir;
    fs::path packsDir;
    QString stamp;
    QString journalStamp;
    std::map<fs::path, FileState> watched;
    [[nodiscard]] std::expected<void, QString> validateTextures(QCryptographicHash& key);
    std::map<std::string, Offset, std::less<>> addons;
    std::map<std::string, Offset, std::less<>> maps;
    std::map<std::string, Offset, std::less<>> actionBinds;
    std::unordered_map<Offset, std::unique_ptr<model::XdbObject>> descriptors;
    std::map<Offset, PakArchive> archives;
    std::unordered_map<Offset, Offset> iconOffsets;
    Offset interfacePak = -1;
    QByteArray texts;
    Offset textCount = 0;
    Offset textPool = 0;

    [[nodiscard]] std::expected<void, QString> index();
    [[nodiscard]] bool readTexts(const PakArchive& archive, const PakArchive::Entry& entry);
    [[nodiscard]] model::TextRef textAt(Offset index) const;
    [[nodiscard]] QByteArrayView localizedBytes(Offset index) const;
    [[nodiscard]] QString localizedText(Offset index, int depth = 0) const;
    [[nodiscard]] model::WidgetPlacement axis(Offset at) const;
    [[nodiscard]] model::XdbObject* object(Offset at, int depth = 0);
    void widget(model::Widget& out, Offset at, int depth);
    void layer(model::WidgetLayer& out, Offset at, int depth);
    void texture(model::UITexture& out, Offset at);
};

std::expected<void, QString> ClientInterface::Data::index() {
    const auto addonOffsets = instances("UIAddon");
    const auto mapOffsets = instances("InterfaceMap");
    const auto bindSections = instances("UIBindSection");
    if (std::ssize(addonOffsets) > kMaxIndexedAddonsOrMaps ||
        std::ssize(mapOffsets) > kMaxIndexedAddonsOrMaps ||
        std::ssize(bindSections) > kMaxWidgetChildren)
        return std::unexpected(error(u"too many client interface records"));
    if (const auto pack = std::ranges::find(packs, std::string_view("Interface.Mini.pak"));
        pack != packs.end()) {
        interfacePak = pack - packs.begin();
        for (const Offset offset : instances("UITexture")) {
            if (read<qint64>(data, offset + profile.texturePak, -1) != interfacePak)
                continue;
            const auto entry = read<qint64>(data, offset + profile.textureEntry, -1);
            if (entry >= 0 && entry < kMaxInterfacePakEntries)
                iconOffsets.try_emplace(static_cast<Offset>(entry), offset);
        }
    }
    for (const Offset at : addonOffsets) {
        const auto name = string(at + profile.addonName);
        if (!name.empty() && type(ref(at + profile.addonForm)) == "WidgetForm") {
            if (name == "Main" &&
                string(ref(at + profile.addonForm) + profile.name) != "MainAddonMainForm")
                continue; // the other Main records describe different game states
            addons.emplace(name, at);
        }
    }
    for (const Offset at : mapOffsets)
        maps.emplace(string(at + profile.mapName), at);
    for (const Offset section : bindSections) {
        const auto sectionName = stringOf(bytes(section + profile.sectionName));
        if (sectionName != "mission_actions" && sectionName != "mission_class_actions")
            continue;
        for (const Offset bind : records(section + profile.sectionBinds, profile.bindStride)) {
            const auto name = stringOf(bytes(bind + profile.bindSysName));
            const std::string_view prefix = sectionName == "mission_class_actions" ? "class_action_"
                                            : name.starts_with("context_")         ? "context_"
                                                                                   : "action_";
            constexpr std::size_t digits = 2;
            const auto isDigit = [](char key) { return key >= '0' && key <= '9'; };
            if (name.size() == prefix.size() + digits && name.starts_with(prefix) &&
                std::ranges::all_of(name.substr(prefix.size()), isDigit))
                actionBinds.try_emplace(std::string(name), bind);
        }
    }
    return {};
}

bool ClientInterface::Data::readTexts(const PakArchive& archive, const PakArchive::Entry& entry) {
    const auto compressed = archive.read(entry);
    if (!compressed)
        return false;
    constexpr std::size_t kMaxTextsBytes = std::size_t{192} * 1024 * 1024;
    auto catalog =
        inflateAll<QByteArray>(zlibBytes(*compressed), ZlibFraming::Zlib, kMaxTextsBytes);
    constexpr qsizetype kTextHeader = 16;
    constexpr qsizetype kPoolHeader = 12;
    if (!catalog || catalog->size() < kTextHeader + kPoolHeader ||
        read<quint32>(*catalog, 0) != build)
        return false;
    const auto words = read<qint64>(*catalog, 8);
    if (words < 0 || words % 2 != 0 || words > (catalog->size() - kTextHeader - kPoolHeader) / 8)
        return false;
    const Offset tail = kTextHeader + words * 8;
    if (read<qint32>(*catalog, tail) != 1 ||
        read<qint64>(*catalog, tail + 4) != catalog->size() - tail - kPoolHeader)
        return false;
    textPool = tail + kPoolHeader;
    textCount = words / 2;
    texts = std::move(*catalog);
    return true;
}

QByteArrayView ClientInterface::Data::localizedBytes(Offset index) const {
    if (index < 0 || index >= textCount)
        return {};
    const Offset slot = 16 + index * 16;
    const auto chars = read<qint64>(texts, slot);
    const auto offset = read<qint64>(texts, slot + 8);
    if (chars <= 0 || chars > kMaxLocalizedCharacters || offset < 0 || offset > texts.size() - textPool ||
        chars > (texts.size() - textPool - offset) / 2)
        return {};
    return QByteArrayView(texts).sliced(textPool + offset, chars * 2);
}

QString ClientInterface::Data::localizedText(Offset index, int depth) const {
    constexpr int kMaxTextReferenceDepth = 4;
    const auto bytes = localizedBytes(index);
    if (depth >= kMaxTextReferenceDepth || bytes.isEmpty())
        return {};
    QStringDecoder decode(QStringConverter::Utf16LE);
    QString result = decode(bytes);
    if (!result.contains(u"<t"))
        return result;
    static const QRegularExpression link{
        QStringLiteral(R"re(<t\s+href\s*=\s*["']([0-9a-fA-F]{16})["']\s*/>)re")};
    auto matches = link.globalMatch(result);
    QString expanded;
    qsizetype start = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QByteArray id = QByteArray::fromHex(match.capturedView(1).toLatin1());
        expanded += QStringView(result).sliced(start, match.capturedStart() - start);
        const auto target = qFromLittleEndian<qint64>(id.constData());
        if (target != index)
            expanded += localizedText(target, depth + 1);
        if (expanded.size() > kMaxLocalizedCharacters)
            return result;
        start = match.capturedEnd();
    }
    expanded += QStringView(result).sliced(start);
    return expanded;
}

model::TextRef ClientInterface::Data::textAt(Offset index) const {
    if (localizedBytes(index).isEmpty())
        return {};
    const std::string filename = "text-v2-" + std::to_string(index) + ".txt";
    const fs::path path = cacheDir / filename;
    if (!QFile::exists(toQString(path))) {
        QStringEncoder encode(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
        const QByteArray content = encode(localizedText(index));
        if (!saveFile(path, content))
            return {};
    }
    return {.directory = cacheDir, .file = filename, .href = filename};
}

model::WidgetPlacement ClientInterface::Data::axis(Offset at) const {
    using enum model::WidgetAlign;
    using enum model::WidgetSizing;
    constexpr auto alignments =
        std::to_array({WIDGET_ALIGN_LOW, WIDGET_ALIGN_HIGH, WIDGET_ALIGN_CENTER, WIDGET_ALIGN_BOTH,
                       WIDGET_ALIGN_LOW_ABS});
    const auto alignment = read<qint32>(data, at + profile.align);
    const auto scalar = [this, at](Offset fieldOffset) {
        const auto value = std::bit_cast<float>(read<quint32>(data, at + fieldOffset));
        return std::isfinite(value) && std::abs(value) < kCoordinateLimit ? value : 0.0F;
    };
    model::WidgetPlacement out{.Align = WIDGET_ALIGN_LOW,
                               .Sizing = WIDGET_SIZING_DEFAULT,
                               .Pos = scalar(profile.pos),
                               .HighPos = scalar(profile.highPos),
                               .Size = scalar(profile.size)};
    if (alignment >= 0 && std::cmp_less(alignment, alignments.size()))
        out.Align = alignments.at(static_cast<std::size_t>(alignment));
    if (const auto sizing = read<qint32>(data, at + profile.sizing); sizing == 2)
        out.Sizing = WIDGET_SIZING_CHILDREN;
    else if (sizing == 1)
        out.Sizing = WIDGET_SIZING_INTERNAL;
    if (const float min = scalar(profile.minimum); min > 0)
        out.MinSize = min;
    if (const float max = scalar(profile.maximum); max > 0)
        out.MaxSize = max;
    return out;
}

model::XdbObject* ClientInterface::Data::object(Offset at, int depth) {
    if (at == 0 || depth >= kMaxObjectDepth)
        return nullptr;
    if (const auto known = descriptors.find(at); known != descriptors.end())
        return known->second.get();
    const auto tag = type(at);
    if (!tag.starts_with("Widget") && tag != "UITexture" && tag != "UISingleTexture" &&
        tag != "UITextureElement")
        return nullptr;
    auto made = model::createByTag(tag);
    if (made == nullptr)
        return nullptr;
    auto* const raw = made.get();
    raw->isIngame = true;
    raw->directory = cacheDir;
    descriptors.emplace(at, std::move(made));
    if (auto* control = dynamic_cast<model::Widget*>(raw))
        widget(*control, at, depth + 1);
    if (auto* paint = dynamic_cast<model::WidgetLayer*>(raw))
        layer(*paint, at, depth + 1);
    if (auto* item = dynamic_cast<model::UITextureItem*>(raw)) {
        const Offset link = at + profile.textureItemTexture;
        if (const auto f = fix(link); language && f && f->kind() == Kind::Localized) {
            const auto localized =
                language->bytes(language->localizedRoot + profile.localizedObjects);
            if (f->value >= 0 && f->value < localized.size() / kWordBytes) {
                const Offset start = localized.data() - language->data.data();
                const Offset address = language->ref(start + kWordBytes * f->value);
                if (language->type(address) == "UITexture")
                    item->singleTexture.target = language->object(address, depth + 1);
            }
        } else {
            item->singleTexture.target = object(ref(link), depth + 1);
        }
    }
    if (auto* picture = dynamic_cast<model::UITexture*>(raw))
        texture(*picture, at);
    return raw;
}

void ClientInterface::Data::widget(model::Widget& out, Offset at, int depth) {
    const auto linked = [this, at, depth](Offset member) {
        return object(ref(at + member), depth);
    };
    out.Name = string(at + profile.name);
    out.Placement.X = axis(at + profile.placeX);
    out.Placement.Y = axis(at + profile.placeY);
    out.Priority = read<qint32>(data, at + profile.priority);
    out.Visible = read<quint8>(data, at + profile.visible) != 0;
    out.Enabled = read<quint8>(data, at + profile.enabled) != 0;
    const auto fade = std::bit_cast<float>(read<quint32>(data, at + profile.fade));
    if (std::isfinite(fade) && fade >= 0.0F && fade <= 1.0F)
        out.fade = fade;
    out.BackLayer.target = dynamic_cast<model::WidgetLayer*>(linked(profile.backLayer));
    out.FrontLayer.target = dynamic_cast<model::WidgetLayer*>(linked(profile.frontLayer));
    out.pickMask.target = dynamic_cast<model::UISingleTexture*>(linked(profile.pickMask));
    out.textureMask.target = dynamic_cast<model::UISingleTexture*>(linked(profile.textureMask));
    out.reactionOnPointing = string(at + profile.pointing);
    for (const Offset field : records(at + profile.children, profile.childStride)) {
        if (auto* child =
                dynamic_cast<model::Widget*>(object(ref(field + profile.childPointer), depth));
            child != nullptr)
            out.Children.push_back({.target = child, .href = {}});
    }
    for (const Offset field : records(at + profile.sizingWidgets, profile.sizingStride)) {
        if (auto* child =
                dynamic_cast<model::Widget*>(object(ref(field + profile.sizingPointer), depth));
            child && child != &out)
            out.Placement.sizingWidgets.push_back({.target = child, .href = {}});
    }
    if (auto* button = dynamic_cast<model::WidgetButton*>(&out)) {
        for (const Offset variant :
             records(at + profile.buttonVariants, profile.buttonVariantBytes)) {
            const auto state = [this, variant, depth](Offset member) {
                return model::WidgetButtonState{
                    .LayerMain = {.target = object(ref(variant + member), depth), .href = {}},
                    .FormatFileRef = textAt(read<qint64>(
                        data, variant + member - profile.buttonStateFormatBeforeLayer, -1))};
            };
            model::WidgetButtonVariant& face = button->Variants.emplace_back();
            face.Reaction = string(variant + profile.reaction);
            face.ReactionRightClick = string(variant + profile.rightClick);
            face.LayerHighlight.target = object(ref(variant + profile.buttonHighlightLayer), depth);
            face.StateDisabled = state(profile.buttonDisabledLayer);
            face.StateHighlighted = state(profile.buttonHighlightedLayer);
            face.StateNormal = state(profile.buttonNormalLayer);
            face.StatePushed = state(profile.buttonPushedLayer);
            face.StatePushedHighlighted = state(profile.buttonPushedHighlightedLayer);
            face.TextFileRef = textAt(read<qint64>(data, variant + profile.buttonText, -1));
            face.ReactionOnUp = read<quint8>(data, variant + profile.reactionOnUp) != 0;
        }
        const auto textTag = bytes(at + profile.buttonTag);
        if (!textTag.isEmpty() && textTag.size() <= kMaxIdentifierBytes && textTag.size() % 2 == 0) {
            QStringDecoder decode(QStringConverter::Utf16LE);
            button->TextTag = QString(decode(textTag)).toStdString();
        }
    }
    if (auto* text = dynamic_cast<model::WidgetTextView*>(&out)) {
        text->FormatFileRef = textAt(read<qint64>(data, at + profile.textFormat, -1));
        for (const Offset value : records(at + profile.textValues, profile.valueStride)) {
            const auto key = bytes(value + profile.valueTag);
            if (key.isEmpty() || key.size() > kMaxIdentifierBytes || key.size() % 2 != 0)
                continue;
            QStringDecoder decode(QStringConverter::Utf16LE);
            text->TextValues.push_back(
                {.Tag = QString(decode(key)).toStdString(),
                 .TagValueFileRef = textAt(read<qint64>(data, value + profile.valueIndex, -1))});
        }
    }
    if (auto* edit = dynamic_cast<model::WidgetEditBase*>(&out)) {
        edit->Cursor1Layer.target = dynamic_cast<model::WidgetLayer*>(linked(profile.editCursor1));
        edit->Cursor2Layer.target = dynamic_cast<model::WidgetLayer*>(linked(profile.editCursor2));
        edit->CursorWidth = read<qint32>(data, at + profile.editCursorWidth);
        edit->CursorChangeTimeMs = read<qint32>(data, at + profile.editCursorBlinkMs);
    }
    if (auto* slider = dynamic_cast<model::WidgetDiscreteSlider*>(&out)) {
        slider->sliderButton.target =
            dynamic_cast<model::WidgetButton*>(linked(profile.sliderButton));
        slider->stepsCount = std::max(0, read<qint32>(data, at + profile.discreteSliderSteps));
    }
    if (auto* container = dynamic_cast<model::WidgetContainer*>(&out))
        container->border.target =
            dynamic_cast<model::WidgetPanel*>(linked(profile.containerBorder));
    const auto scrolling = [&](auto& scroll) {
        scroll.scrollBar.target =
            dynamic_cast<model::WidgetGlideScrollBar*>(linked(profile.scrollBar));
        const auto arrangement = read<qint32>(data, at + profile.arrangement);
        if (arrangement >= 0 &&
            std::cmp_less_equal(
                arrangement,
                std::to_underlying(model::WidgetsArrangement::WIDGETS_ARRANGEMENT_R2L)))
            scroll.widgetsArrangement = static_cast<model::WidgetsArrangement>(arrangement);
        const auto interval =
            std::bit_cast<float>(read<quint32>(data, at + profile.elementsInterval));
        if (std::isfinite(interval) && std::abs(interval) < kCoordinateLimit)
            scroll.elementsInterval = static_cast<int>(std::round(interval));
        scroll.clipContent = true;
    };
    if (auto* scroll = dynamic_cast<model::WidgetScrollableContainer*>(&out))
        scrolling(*scroll);
    if (auto* text = dynamic_cast<model::WidgetTextContainer*>(&out))
        scrolling(*text);
}

void ClientInterface::Data::layer(model::WidgetLayer& out, Offset at, int depth) {
    const auto color = read<quint32>(data, at + profile.layerColor);
    out.Color = QStringLiteral("0x%1").arg(color, 8, 16, QLatin1Char('0')).toStdString();
    // The client packs each texture atlas with a list of source rectangles.
    // The renderer advances by TextureFrame and draws its first rectangle.
    if (auto* animation = dynamic_cast<model::WidgetLayerAnimatedTexture*>(&out)) {
        animation->delayMs = read<qint32>(data, at + profile.delay);
        for (const auto atlas : records(at + profile.atlases, profile.atlasStride)) {
            auto* item =
                dynamic_cast<model::UITextureItem*>(object(ref(atlas + profile.atlasItem), depth));
            if (!item)
                continue;
            for (const auto frame : records(atlas + profile.frames, profile.frameStride)) {
                if (std::ssize(animation->frames) >= kMaxWidgetChildren)
                    return;
                const auto x = read<qint32>(data, frame + profile.frameX);
                const auto y = read<qint32>(data, frame + profile.frameY);
                const auto width = read<qint32>(data, frame + profile.frameWidth);
                const auto height = read<qint32>(data, frame + profile.frameHeight);
                if (x < 0 || y < 0 || width <= 0 || height <= 0 || x > 65'536 - width ||
                    y > 65'536 - height)
                    continue;
                animation->frames.push_back(
                    {.textureItem = {.target = item, .href = {}},
                     .rects = {{.offsetX = x, .offsetY = y, .sizeX = width, .sizeY = height}}});
            }
        }
    }
    if (auto* single = dynamic_cast<model::WidgetLayerSimpleTexture*>(&out)) {
        single->textureItem.target = object(ref(at + profile.simpleItem), depth);
        single->Scaling = read<quint8>(data, at + profile.simpleScaling) != 0;
    }
    if (auto* tiled = dynamic_cast<model::WidgetLayerTiledTexture*>(&out)) {
        tiled->textureItem.target = object(ref(at + profile.tiledItem), depth);
        const auto edge = [this, at](Offset index) {
            return read<qint32>(data, at + profile.tiledEdges + index * 4);
        };
        // The compiled fields are ordered by name, starting with BottomY.
        tiled->Layout = {.LeftX = edge(1),
                         .MiddleX = edge(2),
                         .RightX = edge(4),
                         .TopY = edge(5),
                         .MiddleY = edge(3),
                         .BottomY = edge(0)};
        if (read<qint32>(data, at + profile.layoutX) != 0)
            tiled->layoutTypeX =
                model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED;
        if (read<qint32>(data, at + profile.layoutY) != 0)
            tiled->layoutTypeY =
                model::WidgetLayerTiledLayoutType::WIDGET_LAYER_TILED_LAYOUT_TYPE_SCALED;
    }
}

std::expected<void, QString> ClientInterface::Data::validateTextures(QCryptographicHash& key) {
    for (const auto row : instances("UITexture")) {
        if (base::canceled())
            return std::unexpected(QObject::tr("Canceled"));
        const auto pack = read<qint64>(data, row + profile.texturePak, -1);
        const auto index = read<qint64>(data, row + profile.textureEntry, -1);
        // parse() verified the pack index and the profile located this file
        // reference in the file table. Each database numbers packs separately.
        const auto& name = packs.at(static_cast<std::size_t>(pack));
        const auto problem = [&](const QString& why) {
            return std::unexpected(error(QStringLiteral("UITexture at %1, %2 entry %3: %4")
                                             .arg(row)
                                             .arg(QString::fromStdString(name))
                                             .arg(index)
                                             .arg(why)));
        };
        auto archive = archives.find(pack);
        if (archive == archives.end()) {
            auto opened = clientPak(packsDir, name);
            if (!opened)
                return problem(opened.error());
            archive = archives.emplace(pack, std::move(*opened)).first;
        }
        const auto entries = archive->second.entries();
        if (index < 0 || std::cmp_greater_equal(index, entries.size()))
            return problem(QStringLiteral("index outside archive"));
        const auto& asset = entries.subspan(static_cast<std::size_t>(index)).front();
        if (!asset.name.ends_with(".(UITexture).bin") || !isSafeEntryName(asset.name) ||
            asset.uncompressedSize == 0 || asset.uncompressedSize > PakArchive::kMaxInMemoryEntry)
            return problem(QStringLiteral("invalid texture file '%1'")
                               .arg(QString::fromStdString(asset.name)));
        if (pack != interfacePak) {
            key.addData(QByteArray::fromStdString(name) + '\0');
            key.addData(QByteArray::fromStdString(asset.name) + '\0');
            key.addData(QByteArray::number(asset.crc32) + '/' +
                        QByteArray::number(asset.uncompressedSize) + '\n');
        }
    }
    return {};
}

void ClientInterface::Data::texture(model::UITexture& out, Offset at) {
    const auto width = read<qint32>(data, at + profile.textureWidth);
    const auto height = read<qint32>(data, at + profile.textureHeight);
    if (!supportedTextureDimensions(width, height))
        return;
    const auto pak = read<qint64>(data, at + profile.texturePak, -1);
    const auto entry = read<qint64>(data, at + profile.textureEntry, -1);
    if (pak < 0 || entry < 0 || std::cmp_greater_equal(pak, packs.size()))
        return;
    const auto archive = archives.find(pak);
    if (archive == archives.end() ||
        std::cmp_greater_equal(entry, archive->second.entries().size()))
        return;
    const auto& asset = archive->second.entries().subspan(static_cast<std::size_t>(entry)).front();
    const auto format = read<qint32>(data, at + profile.textureFormat, -1);
    constexpr auto formats = std::to_array<std::string_view>({"DXT1", "DXT3", "DXT5"});
    if (format < 0 || std::cmp_greater_equal(format, formats.size()))
        return;
    const std::string filename = std::to_string(pak) + '-' + std::to_string(entry) + '-' +
                                 std::to_string(asset.crc32) + ".bin";
    const fs::path binary = cacheDir / filename;
    if (!QFile::exists(toQString(binary))) {
        const auto payload = archive->second.read(asset);
        if (!payload || !saveFile(binary, *payload)) {
            qWarning().noquote() << "Stock UI texture" << QString::fromStdString(asset.name)
                                 << (payload ? QStringLiteral("cannot cache texture")
                                             : payload.error());
            return;
        }
    }
    out.directory = cacheDir;
    out.file = asset.name + ".xdb";
    out.binaryFile = filename;
    out.type = formats.at(static_cast<std::size_t>(format));
    out.width = width;
    out.height = height;
    out.realWidth = read<qint32>(data, at + profile.textureRealWidth);
    out.realHeight = read<qint32>(data, at + profile.textureRealHeight);
}

ClientInterface::ClientInterface(std::unique_ptr<Data> data) : data_(std::move(data)) {}
ClientInterface::~ClientInterface() = default;

std::span<const std::string_view> ClientInterface::gameplayForms() {
    return kStockForms;
}
const QString& ClientInterface::journalFingerprint() const {
    return data_->journalStamp;
}
const QString& ClientInterface::fingerprint() const {
    return data_->stamp;
}

namespace {
auto& prepared() {
    static thread_local const ClientInterface::PreparedScope* scope = nullptr;
    return scope;
}
auto& recentStore() {
    static thread_local std::shared_ptr<ClientInterface> recent;
    return recent;
}
} // namespace

ClientInterface::PreparedScope::PreparedScope(fs::path path, Result store)
    : root_(std::move(path)), result_(std::move(store)),
      previous_(std::exchange(prepared(), this)) {
    if (result_)
        recentStore() = *result_;
}
ClientInterface::PreparedScope::~PreparedScope() {
    prepared() = previous_;
}

PrepareClient prepareClientForCurrentThread() {
    return [target = QThread::currentThread(), previous = recentStore()](const fs::path& root) {
        const QScopedValueRollback scope(recentStore(), previous);
        return ClientInterface::prepare(root, target);
    };
}

ClientInterface::Result ClientInterface::prepare(const fs::path& root, QThread* target) {
    const auto previous = recentStore();
    auto store = open(root);
    if (!store)
        return store;
    if (*store == previous)
        return store;
    recentStore().reset();
    const auto forms = gameplayForms();
    for (const auto& [done, name] : std::views::enumerate(forms)) {
        if (base::canceled())
            return std::unexpected(QObject::tr("Canceled"));
        base::progress(QString::fromUtf8(name), static_cast<int>(done),
                       static_cast<int>(forms.size()));
        // Missing optional forms are diagnosed by the runtime when selected.
        static_cast<void>((*store)->form(name));
    }
    auto& data = (*store)->data_;
    for (auto* db : {data.get(), data->language.get()})
        if (db && !db->file.moveToThread(target))
            return std::unexpected(error(u"cannot transfer client database to the UI thread"));
    return store;
}

ClientInterface::Result ClientInterface::open(const fs::path& root) {
    if (const auto* scope = prepared(); scope && scope->root_ == root)
        return scope->result_;
    if (root.empty())
        return std::unexpected(error(u"no client root is configured"));
    const auto packs = GameResources::packsIn(root);
    if (!packs)
        return std::unexpected(error(u"client Packs directory was not found"));
    auto basePak = clientPak(*packs, "BaseLocall.pak");
    if (!basePak)
        return std::unexpected(basePak.error());
    const auto* main = basePak->find("Bin/pack.bin");
    if (main == nullptr)
        return std::unexpected(error(u"BaseLocall.pak has no Bin/pack.bin"));
    const auto* language = basePak->find("Bin/pack.rus.bin");
    auto textsPak = clientPak(*packs, "Texts.pak");
    const auto* rus = textsPak ? textsPak->find("Bin/pack.rus.loc") : nullptr;
    auto interfacePak = clientPak(*packs, "Interface.Mini.pak");
    if (!interfacePak)
        return std::unexpected(interfacePak.error());

    QCryptographicHash key(QCryptographicHash::Sha256);
    const auto addEntry = [&key](const PakArchive::Entry& entry) {
        key.addData(QByteArray::number(entry.crc32));
        key.addData(QByteArrayView("/"));
        key.addData(QByteArray::number(entry.uncompressedSize));
        key.addData(QByteArrayView("\n"));
    };
    addEntry(*main);
    if (language != nullptr)
        addEntry(*language);
    if (rus != nullptr)
        addEntry(*rus);
    for (const auto& entry : interfacePak->entries())
        addEntry(entry);
    const QString stamp = QString::fromLatin1(key.result().toHex());

    // Lazy descriptor materialization is confined to the calling thread.
    // A replacement resource store leaves running emulators' leases valid.
    auto& recent = recentStore();
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    const fs::path cache = toPath(dir) / "stock-interface" / toPath(stamp);
    if (recent && recent->fingerprint() == stamp && recent->data_->packsDir == *packs &&
        recent->data_->cacheDir == cache &&
        std::ranges::all_of(recent->data_->watched, [](const auto& saved) {
            return fileState(saved.first) == saved.second;
        }))
        return recent;
    if (dir.isEmpty() || !QDir().mkpath(toQString(cache)))
        return std::unexpected(error(u"cannot create the client interface cache"));
    const auto readDatabase =
        [&](const PakArchive::Entry& entry,
            const fs::path& dataPath) -> std::expected<std::unique_ptr<Data>, QString> {
        const auto identity = stamp + QString::fromStdString(entry.name) + u'/';
        const auto load = [&]() -> std::expected<std::unique_ptr<Data>, QString> {
            auto data = std::make_unique<Data>();
            data->cacheDir = cache;
            data->packsDir = *packs;
            data->stamp = stamp;
            data->file.setFileName(toQString(dataPath));
            if (const auto parsed = data->parse(); !parsed)
                return std::unexpected(parsed.error());
            return data;
        };
        if (verifiedDatabase(dataPath, identity)) {
            auto parsed = load();
            if (parsed)
                return parsed;
        }
        if (base::canceled())
            return std::unexpected(QObject::tr("Canceled"));
        const auto unpack = inflateDatabase(*basePak, entry, dataPath);
        if (!unpack)
            return std::unexpected(unpack.error());
        const auto manifest = toPath(toQString(dataPath) + QStringLiteral(".sha256"));
        if (!saveFile(manifest, identity.toUtf8() + *unpack))
            qWarning() << "Stock UI could not cache digest for" << toQString(dataPath);
        return load();
    };
    auto parsed = readDatabase(*main, cache / "pack.bin");
    if (!parsed)
        return std::unexpected(parsed.error());
    auto data = std::move(*parsed);
    qInfo().noquote() << QStringLiteral("Stock UI schema 0x%1 build 0x%2")
                             .arg(data->schema, kSchemaDigits, kHexBase, QLatin1Char('0'))
                             .arg(data->build, kStampDigits, kHexBase, QLatin1Char('0'));
    if (language != nullptr) {
        auto localized = readDatabase(*language, cache / "pack.rus.bin");
        if (!localized)
            return std::unexpected(localized.error());
        data->language = std::move(*localized);
        if (data->language->build != data->build || data->language->schema != data->schema)
            return std::unexpected(error(u"localized database schema or build mismatch"));
    }
    if (rus != nullptr && !data->readTexts(*textsPak, *rus))
        return std::unexpected(error(u"invalid string table or build mismatch"));
    base::progress(QObject::tr("Indexing client interface…"));
    const auto profile = resolveProfile(*data, data->language.get(), data->textCount, cache, stamp);
    if (!profile)
        return std::unexpected(profile.error());
    data->profile = *profile;
    if (data->language) {
        data->language->profile = *profile;
        data->language->localizedRoot = data->language->instances("LocalizedResources").front();
    }
    if (const auto indexed = data->index(); !indexed)
        return std::unexpected(indexed.error());
    if (data->interfacePak >= 0)
        data->archives.emplace(data->interfacePak, std::move(*interfacePak));
    const auto watch = [&](const fs::path& path) { data->watched.emplace(path, fileState(path)); };
    watch(cache / "profile.json");
    base::progress(QObject::tr("Checking client textures…"));
    for (auto* source : {data.get(), data->language.get()}) {
        if (!source)
            continue;
        watch(toPath(source->file.fileName()));
        watch(toPath(source->file.fileName() + QStringLiteral(".sha256")));
        if (auto checked = source->validateTextures(key); !checked)
            return std::unexpected(checked.error());
        for (const auto& [id, archive] : source->archives)
            watch(archive.path());
    }
    data->journalStamp = QString::fromLatin1(key.result().toHex());
    // Private constructor under the factory's owner (docs/guideline-exceptions.md#3).
    recent = std::unique_ptr<ClientInterface>{new ClientInterface(std::move(data))};
    return recent;
}

model::Widget* ClientInterface::form(std::string_view name, QString* failure) {
    const auto at = data_->addons.find(name);
    if (at == data_->addons.end()) {
        if (failure)
            *failure = QStringLiteral(" (no UIAddon pointing to a WidgetForm)");
        return nullptr;
    }
    auto* widget = dynamic_cast<model::Widget*>(
        data_->object(data_->ref(at->second + data_->profile.addonForm)));
    if (widget && widgetTreeFits(*widget, kMaxFormInstances))
        return widget;
    if (failure)
        *failure = widget ? QStringLiteral(" (cycle or widget tree limit exceeded)")
                          : QStringLiteral(" (cannot create root widget)");
    return nullptr;
}

model::Widget* ClientInterface::relatedWidget(std::string_view addon, std::string_view name) {
    const auto at = data_->addons.find(addon);
    if (at == data_->addons.end())
        return nullptr;
    for (const Offset group : data_->records(at->second + data_->profile.addonRelatedWidgets,
                                             data_->profile.groupStride)) {
        const Offset widgets = data_->ref(group + data_->profile.groupTarget);
        if (data_->type(widgets) != "UIRelatedWidgets")
            continue;
        for (const Offset row : data_->records(widgets + data_->profile.relatedRecords,
                                               data_->profile.relatedStride)) {
            if (data_->string(row + data_->profile.relatedName) != name)
                continue;
            auto* widget = dynamic_cast<model::Widget*>(
                data_->object(data_->ref(row + data_->profile.relatedTarget)));
            return widget != nullptr && widgetTreeFits(*widget, kMaxTemplateInstances) ? widget : nullptr;
        }
    }
    return nullptr;
}

std::span<const std::string_view> ClientInterface::classAddons() {
    return kClassAddons;
}

std::string_view ClientInterface::classAddon(QStringView name) {
    if (name == u"STALKER")
        return kClassAddons.front();
    for (const auto addon : kClassAddons)
        if (addon.starts_with("ClassAddon") &&
            name.compare(QString::fromLatin1(addon.substr(10)), Qt::CaseInsensitive) == 0)
            return addon;
    return {};
}

const model::UITexture* ClientInterface::relatedTexture(std::string_view addon,
                                                        std::string_view name,
                                                        std::string_view group) {
    const auto found = data_->addons.find(addon);
    if (found == data_->addons.end())
        return nullptr;
    for (const auto entry : data_->records(found->second + data_->profile.addonRelatedTextures,
                                           data_->profile.groupStride)) {
        if (!group.empty() && group != data_->string(entry + data_->profile.groupName))
            continue;
        const auto textures = data_->ref(entry + data_->profile.groupTarget);
        if (data_->type(textures) != "UIRelatedTextures")
            continue;
        for (const auto row : data_->records(textures + data_->profile.textureRecords,
                                             data_->profile.textureStride)) {
            if (data_->string(row + data_->profile.textureName) != name)
                continue;
            const auto* item = dynamic_cast<const model::UITextureItem*>(
                data_->object(data_->ref(row + data_->profile.textureTarget)));
            const auto* texture =
                item ? dynamic_cast<const model::UITexture*>(item->singleTexture.target) : nullptr;
            if (texture && !texture->binaryFile.empty())
                return texture;
        }
    }
    return nullptr;
}

std::optional<ClientInterface::ActionBinding> ClientInterface::classBinding(int slot) const {
    if (slot < 0 || slot >= 8)
        return std::nullopt;
    return missionBinding(std::format("class_action_{:02}", slot + 1));
}

QString ClientInterface::relatedText(std::string_view addon, std::string_view group,
                                      std::string_view name) const {
    const auto found = data_->addons.find(addon);
    if (found == data_->addons.end())
        return {};
    for (const Offset entry : data_->records(found->second + data_->profile.addonRelatedTexts,
                                             data_->profile.groupStride)) {
        if (data_->string(entry + data_->profile.groupName) != group)
            continue;
        const Offset texts = data_->ref(entry + data_->profile.groupTarget);
        if (data_->type(texts) != "UIRelatedTexts")
            continue;
        for (const Offset row :
             data_->records(texts + data_->profile.textRecords, data_->profile.relatedTextStride)) {
            if (data_->string(row + data_->profile.textName) == name)
                return data_->localizedText(
                    read<qint64>(data_->data, row + data_->profile.relatedTextIndex, -1));
        }
    }
    return {};
}

std::optional<ClientInterface::ActionBinding> ClientInterface::actionBinding(int slot) const {
    if (slot < 0)
        return std::nullopt;
    return missionBinding(std::format("action_{:02}", std::int64_t{slot} + 1));
}

std::optional<ClientInterface::ActionBinding> ClientInterface::contextBinding(int slot) const {
    if (slot < 0)
        return std::nullopt;
    return missionBinding(std::format("context_{:02}", std::int64_t{slot} + 1));
}

std::optional<ClientInterface::ActionBinding>
ClientInterface::missionBinding(std::string_view name) const {
    const auto found = data_->actionBinds.find(name);
    if (found == data_->actionBinds.end())
        return std::nullopt;

    ActionBinding binding;
    const Offset at = found->second;
    binding.name =
        data_->localizedText(read<qint64>(data_->data, at + data_->profile.bindNameIndex, -1));
    for (const Offset key :
         data_->records(at + data_->profile.bindKeys, data_->profile.stringStride)) {
        const auto encoded = data_->bytes(key + data_->profile.keyName);
        if (encoded.isEmpty() || encoded.size() > kMaxIdentifierBytes)
            continue;
        const auto sequence = QKeySequence::fromString(QString::fromUtf8(encoded),
                                                       QKeySequence::PortableText);
        if (sequence.count() == 1) {
            const auto shortcut = sequence.toString(QKeySequence::PortableText);
            if (!shortcut.isEmpty() && !binding.keys.contains(shortcut))
                binding.keys.push_back(shortcut);
        }
    }
    return binding;
}

const model::UITexture* ClientInterface::iconTexture(std::string_view href) {
    if ((!href.starts_with("/Interface/Icons/") &&
         !href.starts_with("/Interface/Ingame/ContextPlates/Common/NecromancerBloodPool/") &&
         !href.starts_with("/Interface/Ingame/Map/MapEngine/Markers/")) ||
        !href.ends_with(".(UITexture).xdb"))
        return nullptr;
    href.remove_prefix(1);
    href.remove_suffix(4);
    const auto archive = data_->archives.find(data_->interfacePak);
    if (archive == data_->archives.end())
        return nullptr;
    const auto* entry = archive->second.find(std::string(href) + ".bin");
    if (entry == nullptr)
        return nullptr;
    const auto offset = data_->iconOffsets.find(entry - archive->second.entries().data());
    if (offset == data_->iconOffsets.end())
        return nullptr;
    const auto* texture = dynamic_cast<const model::UITexture*>(data_->object(offset->second));
    return texture == nullptr || texture->binaryFile.empty() ? nullptr : texture;
}

const model::UITexture* ClientInterface::mapTexture(std::string_view name) {
    const auto at = data_->maps.find(name);
    if (at == data_->maps.end())
        return nullptr;
    const auto* item = dynamic_cast<const model::UITextureItem*>(
        data_->object(data_->ref(at->second + data_->profile.mapTexture)));
    if (item == nullptr)
        return nullptr;
    const auto* picture = dynamic_cast<const model::UITexture*>(item->singleTexture.target);
    return picture != nullptr && !picture->binaryFile.empty() ? picture : nullptr;
}

} // namespace aoui::io
