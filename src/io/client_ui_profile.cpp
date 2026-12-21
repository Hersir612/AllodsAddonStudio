#include "io/client_ui_profile.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "base/fs_util.h"
#include "io/client_database.h"
#include "io/texture_loader.h"

namespace aoui::io::client {
namespace {

using Rows = std::span<const Offset>;
using Kind = ClientDatabase::Kind;
using Predicate = std::function_ref<bool(Offset)>;
constexpr Offset kMaxStride = 4096;
constexpr Offset kMaxRows = 262'144;
constexpr Offset kObjectHeader = 40;
constexpr int kAlgorithm = 3;
constexpr ClientUiProfile kReference{};
constexpr Offset kDescriptorBytes = 3 * kWordBytes; // data, length and capacity
constexpr Offset kNamedEntryBytes = kDescriptorBytes + kWordBytes;
constexpr Offset kWidgetTailBytes = kReference.containerBorder - kReference.enabled;
constexpr Offset kFieldBytes = sizeof(quint32);
constexpr int kMaxCursorWidth = 16;
constexpr int kMaxCursorBlinkMs = 60'000;
constexpr Offset kMinBindBytes = 56;
constexpr Offset kMinKeyBytes = 2 * kWordBytes;
constexpr qint64 kMaxProfileBytes = qint64{64} * 1024;

[[nodiscard]] bool widgetType(std::string_view type) {
    return type.starts_with("Widget") && !type.starts_with("WidgetLayer") &&
           type != "WidgetFontAlias" && type != "WidgetCss";
}

[[nodiscard]] bool textureItem(std::string_view type) {
    return type == "UISingleTexture" || type == "UITextureElement";
}

[[nodiscard]] bool identifier(QByteArrayView bytes) {
    return !stringOf(bytes).empty() && !bytes.contains('\0') &&
           std::ranges::all_of(bytes, [](char c) { return static_cast<unsigned char>(c) >= ' '; });
}

[[nodiscard]] bool wideString(QByteArrayView bytes) {
    return !bytes.empty() && bytes.size() <= kMaxIdentifierBytes && bytes.size() % 2 == 0 &&
           read<quint8>(bytes, 0) != 0;
}

// Only populated fields vote. Every occurrence of a candidate must agree,
// including occurrences in derived classes and in repeated array elements.
struct Columns {
    Offset limit;
    std::map<Offset, std::vector<Offset>> fields;
    std::map<Offset, Offset> widths;

    Columns(const ClientDatabase& db, Rows rows, Offset stride = 0)
        : limit(stride != 0 ? stride : kMaxStride) {
        for (const auto row : rows) {
            if (stride == 0)
                limit = std::min(limit, db.extent(row));
            auto it = std::ranges::lower_bound(db.fixes, row, {}, &ClientDatabase::Fix::key);
            for (; it != db.fixes.end() && it->key < row + limit; ++it) {
                const Offset at = it->offset();
                if (it->kind() < Kind::Object) {
                    const auto member = at - row;
                    fields[member].push_back(at);
                    const auto width = it->kind() == Kind::Data ? kDescriptorBytes : kWordBytes;
                    widths[member] = std::max(widths[member], width);
                }
            }
        }
    }

    [[nodiscard]] Rows at(Offset member) const {
        if (const auto it = fields.find(member);
            it != fields.end() && member + widths.at(member) <= limit)
            return it->second;
        return {};
    }
};

enum class Presence : std::uint8_t { Optional, Required };

struct Analysis {
    const ClientDatabase* database;
    Offset textCount;
    const QJsonObject* cached;
    ClientUiProfile p{};
    QJsonObject resolved{};
    QString failure{};

    void fail(QStringView reason, QStringView name) {
        if (failure.isEmpty())
            failure = error(QStringLiteral("%1: %2").arg(reason, name));
    }

    // Cached candidates go through the same bounds and semantic checks, but
    // skip the search. No preference for the old offset breaks a tie.
    void select(QStringView name, Offset& dst, Offset low, Offset high, Offset step,
                Predicate valid, Presence presence = Presence::Required) {
        if (!failure.isEmpty())
            return;
        std::optional<Offset> found;
        if (cached) {
            const Offset value = cached->value(name).toInt(-1);
            if (value >= low && value <= high && (value - low) % step == 0 && valid(value))
                found = value;
            else if (value != -1)
                fail(u"invalid cached field", name);
        } else {
            for (Offset value = low; value <= high; value += step) {
                if (!valid(value))
                    continue;
                if (found) {
                    fail(u"ambiguous UI field", name);
                    return;
                }
                found = value;
            }
        }
        if (!found) {
            if (presence == Presence::Required)
                fail(u"unresolved UI field", name);
            return;
        }
        reportDerived(name, dst, *found);
        dst = *found;
    }

    void column(QStringView name, Offset& dst, const Columns& table, Offset low, Offset end,
                Predicate valid, Presence presence = Presence::Required) {
        select(
            name, dst, low, std::min(end, table.limit) - kWordBytes, kWordBytes,
            [&](Offset member) {
                const auto cells = table.at(member);
                if (cells.empty() || member + table.widths.at(member) > end)
                    return false;
                return std::ranges::all_of(cells, valid);
            },
            presence);
    }

    [[nodiscard]] bool index(Offset at) const {
        const auto value = read<qint64>(database->data, at, -2);
        return value == -1 || (value >= 0 && (textCount == 0 || value < textCount));
    }

    // A TextFileRef ends with a signed string-table index. Search after the
    // preceding string descriptor, excluding its own size and capacity.
    void textIndex(QStringView name, Rows rows, Offset& dst, Offset low, Offset end) {
        const auto& db = *database;
        select(
            name, dst, low, end - kWordBytes, kWordBytes,
            [&](Offset member) {
                bool populated = false;
                for (const auto row : rows) {
                    if (!index(row + member))
                        return false;
                    populated |= read<qint64>(db.data, row + member) > 0;
                }
                return populated;
            },
            Presence::Optional);
        if (dst < low || dst + kWordBytes > end ||
            !std::ranges::all_of(rows, [&](Offset row) { return index(row + dst); }))
            fail(u"invalid text index", name);
    }

    // One data relocation stores the entire length in bytes. Find the
    // fundamental period from both the lengths and the nested relocations.
    [[nodiscard]] std::vector<Offset> array(QStringView name, Rows cells, Offset& stride,
                                            Offset minimum, Predicate anchor) {
        if (cells.empty() || !failure.isEmpty())
            return {};
        const auto& db = *database;
        Offset period = 0;
        for (const auto cell : cells)
            period = std::gcd(period, db.bytes(cell).size());
        std::vector<Offset> rows;
        select(name, stride, minimum, std::min(period, kMaxStride), kWordBytes, [&](Offset size) {
            if (period % size != 0)
                return false;
            std::vector<Offset> trial;
            std::optional<Offset> position;
            for (const auto cell : cells) {
                const auto block = db.bytes(cell);
                if (block.isEmpty() || block.size() / size > kMaxWidgetChildren ||
                    block.size() / size > kMaxRows - std::ssize(trial))
                    return false;
                const Offset start = block.data() - db.data.data();
                for (Offset i = 0; i < block.size(); i += size) {
                    const auto row = start + i;
                    trial.push_back(row);
                    for (Offset j = 0; j < size; j += kWordBytes) {
                        if (!anchor(row + j))
                            continue;
                        if (position && *position != j)
                            return false;
                        position = j;
                    }
                }
            }
            if (!position || trial.empty())
                return false;
            // Empty optional tags are legal. A smaller divisor must
            // not turn a single row into a series of empty records.
            const auto matches =
                std::ranges::count_if(trial, [&](Offset row) { return anchor(row + *position); });
            if (matches * 2 <= std::ssize(trial))
                return false;
            rows = std::move(trial);
            return true;
        });
        return rows;
    }

    void reportDerived(QStringView name, Offset reference, Offset value) {
        if (reference != value)
            qInfo().noquote() << "Stock UI" << name << reference << "->" << value;
        resolved.insert(name.toString(), static_cast<int>(value));
    }

    void widgetPointers(Rows rows, const Columns& table, QStringView label, Offset member,
                        Offset& stride, Offset& pointer);
    void widgets(Rows rows);
    void addons();
    void buttons();
    void controls();
    void layers();
    void textures(const ClientDatabase& source);
    void localized(const ClientDatabase& language);
};

void Analysis::widgetPointers(Rows rows, const Columns& table, QStringView label, Offset member,
                              Offset& stride, Offset& pointer) {
    const auto& db = *database;
    if (member + kDescriptorBytes > table.limit) {
        fail(u"truncated widget array", label);
        return;
    }
    for (const auto row : rows) {
        const auto cell = row + member;
        if (read<qint64>(db.data, cell + kWordBytes) != db.bytes(cell).size())
            fail(u"invalid widget array", label);
    }
    const auto cells = table.at(member);
    if (cells.empty())
        return;
    const auto child = [&](Offset at) { return widgetType(db.type(db.ref(at))); };
    const auto elements =
        array(label.toString() + QStringLiteral("Stride"), cells, stride, kWordBytes, child);
    const Columns fields(db, elements, stride);
    column(label.toString() + QStringLiteral("Pointer"), pointer, fields, 0, stride, child);
    if (!std::ranges::all_of(elements, [&](Offset at) { return child(at + pointer); }))
        fail(u"invalid widget reference", label);
}

void Analysis::widgets(Rows rows) {
    const auto& db = *database;
    if (rows.empty() || std::ssize(rows) > kMaxRows) {
        fail(u"invalid widget count", u"Widget");
        return;
    }
    const Columns table(db, rows);
    const auto axis = [&](Offset at) {
        const auto alignment = read<quint32>(db.data, at + p.align);
        const auto sizing = read<quint32>(db.data, at + p.sizing);
        if (alignment > 4 || sizing > 2)
            return false;
        for (const auto member : {p.highPos, p.maximum, p.minimum, p.pos, p.size}) {
            const auto v = std::bit_cast<float>(read<quint32>(db.data, at + member));
            if (v != 0 && (!std::isnormal(v) || std::abs(v) >= kCoordinateLimit))
                return false;
        }
        return true;
    };
    const auto distance = p.placeY - p.placeX;
    const auto paired = [&](Offset at) {
        // A short identifier's byte length can itself look like an alignment.
        // Neither the string descriptor nor any pointer can overlap an axis.
        for (const auto& [member, cells] : table.fields) {
            if (member >= at + 2 * distance)
                break;
            if (member >= at ||
                (member + kDescriptorBytes > at && !db.bytes(cells.front()).isEmpty()))
                return false;
        }
        for (const auto member : {at, at + distance}) {
            bool evidence = false;
            for (const auto row : rows) {
                const auto start = row + member;
                if (!axis(start))
                    return false;
                evidence |= read<quint32>(db.data, start + p.size) != 0 ||
                            read<quint32>(db.data, start + p.align) != 0 ||
                            read<quint32>(db.data, start + p.pos) != 0;
            }
            if (!evidence)
                return false;
        }
        return true;
    };
    select(u"Widget.placement", p.placeX, kObjectHeader, table.limit - 2 * distance, kWordBytes,
           paired);
    p.placeY = p.placeX + distance;
    const auto baseShift = p.placeX - kReference.placeX;
    const auto layer = [&](Offset at) { return db.type(db.ref(at)).starts_with("WidgetLayer"); };
    const auto text = [&](Offset at) { return identifier(db.bytes(at)); };
    column(u"Widget.name", p.name, table, kObjectHeader, p.placeX, text);
    const auto childArray = [&](Offset at) {
        const auto block = db.bytes(at);
        if (block.empty() || block.size() % kWordBytes != 0)
            return false;
        const Offset start = block.data() - db.data.data();
        for (Offset rel = 0; rel < std::min(block.size(), kMaxStride); rel += kWordBytes)
            if (widgetType(db.type(db.ref(start + rel))))
                return true;
        return false;
    };
    column(u"Widget.children", p.children, table, kObjectHeader, p.name, childArray,
           Presence::Optional);
    p.backLayer = p.children - kWordBytes;
    p.frontLayer = p.name - kWordBytes;
    column(u"Widget.backLayer", p.backLayer, table, kObjectHeader, p.children, layer,
           Presence::Optional);
    column(u"Widget.frontLayer", p.frontLayer, table, p.children + kWordBytes, p.name, layer,
           Presence::Optional);
    if (p.children + kDescriptorBytes > p.name || p.name + kDescriptorBytes > p.placeX ||
        p.placeY + distance > table.limit)
        fail(u"overlapping fields", u"Widget");
    widgetPointers(rows, table, u"Widget.child", p.children, p.childStride, p.childPointer);

    p.sizingWidgets += baseShift;
    p.fade += baseShift;
    p.enabled += baseShift;
    column(u"Widget.sizingWidgets", p.sizingWidgets, table, p.placeY + distance, table.limit,
           childArray, Presence::Optional);
    widgetPointers(rows, table, u"Widget.sizing", p.sizingWidgets, p.sizingStride, p.sizingPointer);
    select(
        u"Widget.fade", p.fade, p.placeY + distance, table.limit - kWordBytes, kWordBytes,
        [&](Offset member) {
            bool populated = false;
            for (const auto row : rows) {
                const auto v = std::bit_cast<float>(read<quint32>(db.data, row + member));
                if (v != 0 && (!std::isnormal(v) || v < 0 || v > 1))
                    return false;
                populated |= v != 0;
            }
            return populated;
        },
        Presence::Optional);
    p.priority = p.fade - (kReference.fade - kReference.priority);
    p.pickMask = p.fade + kWordBytes;
    p.pointing = p.pickMask + kWordBytes;
    // Three consecutive string slots hold pointing, wheel down and wheel up.
    // The mask and the flags bound the group even if some slots are empty.
    column(
        u"Widget.pointing", p.pointing, table, p.fade + kWordBytes, p.pointing + kDescriptorBytes,
        [&](Offset at) { return !stringOf(db.bytes(at)).empty(); }, Presence::Optional);
    constexpr quint64 kBooleanBytes = 0x0101010101010101ULL;
    constexpr quint64 kEnabledOrVisible = 0x0000000100000001ULL;
    select(
        u"Widget.flags", p.enabled, p.pointing + kDescriptorBytes, table.limit - kWordBytes,
        kWordBytes,
        [&](Offset member) {
            bool populated = false;
            for (const auto row : rows) {
                const auto bits = read<quint64>(db.data, row + member);
                if ((bits & ~kBooleanBytes) != 0)
                    return false;
                populated |= (bits & kEnabledOrVisible) != 0;
            }
            return populated;
        },
        Presence::Optional);
    p.visible = p.enabled + kFieldBytes;
    p.textureMask = p.enabled - kWordBytes;
    const auto mask = [&](Offset at) { return db.type(db.ref(at)) == "UISingleTexture"; };
    column(u"Widget.pickMask", p.pickMask, table, p.fade + kWordBytes, p.pointing, mask,
           Presence::Optional);
    column(u"Widget.textureMask", p.textureMask, table, p.pointing + kDescriptorBytes, p.enabled,
           mask, Presence::Optional);
    if (p.visible >= table.limit || p.sizingWidgets < p.placeY + distance ||
        p.priority < p.sizingWidgets + kDescriptorBytes || p.pickMask >= p.pointing ||
        p.textureMask < p.pointing + kDescriptorBytes ||
        p.enabled < p.pointing + kDescriptorBytes ||
        !std::ranges::all_of(
            rows,
            [&](Offset row) {
                return axis(row + p.placeX) && axis(row + p.placeY) &&
                       read<quint8>(db.data, row + p.enabled) <= 1 &&
                       read<quint8>(db.data, row + p.visible) <= 1;
            }))
        fail(u"invalid placement or flags", u"Widget");
}

void Analysis::addons() {
    const auto& db = *database;
    const auto text = [&](Offset at) { return identifier(db.bytes(at)); };
    const auto narrow = [&](Offset at) { return !db.bytes(at).empty() && !text(at); };
    const auto addons = db.instances("UIAddon");
    const Columns table(db, addons);
    column(u"UIAddon.form", p.addonForm, table, kObjectHeader, table.limit,
           [&](Offset at) { return db.type(db.ref(at)) == "WidgetForm"; });
    column(u"UIAddon.name", p.addonName, table, kObjectHeader, table.limit, text);

    std::vector<Offset> groups;
    const auto group = [&](QStringView label, std::string_view type, Offset& member) {
        const auto refers = [&](Offset at) {
            const auto block = db.bytes(at);
            if (block.isEmpty() || block.size() > kMaxStride * kMaxWidgetChildren)
                return false;
            const Offset start = block.data() - db.data.data();
            for (Offset rel = 0; rel < std::min(block.size(), kMaxStride); rel += kWordBytes)
                if (db.type(db.ref(start + rel)) == type)
                    return true;
            return false;
        };
        column(label, member, table, kObjectHeader, table.limit, refers, Presence::Optional);
        if (member + kDescriptorBytes > table.limit) {
            fail(u"truncated resource group", label);
            return;
        }
        if (resolved.contains(label)) {
            const auto cells = table.at(member);
            groups.insert(groups.end(), cells.begin(), cells.end());
        }
    };
    group(u"UIAddon.widgets", "UIRelatedWidgets", p.addonRelatedWidgets);
    group(u"UIAddon.textures", "UIRelatedTextures", p.addonRelatedTextures);
    group(u"UIAddon.texts", "UIRelatedTexts", p.addonRelatedTexts);
    if (!groups.empty()) {
        const auto targets = [&](Offset at) {
            return db.type(db.ref(at)).starts_with("UIRelated");
        };
        const auto entries =
            array(u"UIAddon.groupStride", groups, p.groupStride, kNamedEntryBytes, targets);
        const Columns nested(db, entries, p.groupStride);
        column(u"UIAddon.groupName", p.groupName, nested, 0, nested.limit, text);
        column(u"UIAddon.groupTarget", p.groupTarget, nested, 0, nested.limit, targets);
        for (const auto& [member, type] : {std::pair{p.addonRelatedWidgets, "UIRelatedWidgets"},
                                           {p.addonRelatedTextures, "UIRelatedTextures"},
                                           {p.addonRelatedTexts, "UIRelatedTexts"}}) {
            for (const auto cell : table.at(member))
                for (const auto row : db.records(cell, p.groupStride))
                    if (db.type(db.ref(row + p.groupTarget)) != type)
                        fail(u"inconsistent resource group", QString::fromUtf8(type));
        }
    }
    const auto related = [&](std::string_view type, Offset& member, Offset& stride, Offset& name,
                             Offset& target, Predicate match) {
        const auto instances = db.instances(type);
        if (instances.empty())
            return;
        const QString label = QString::fromUtf8(type);
        const Columns entries(db, instances);
        column(label, member, entries, kObjectHeader, entries.limit, narrow);
        const auto rows = array(label + QStringLiteral(".stride"), entries.at(member), stride,
                                kNamedEntryBytes, text);
        const Columns fields(db, rows, stride);
        column(label + QStringLiteral(".name"), name, fields, 0, stride, text);
        if (type == "UIRelatedTexts") {
            target = stride - kWordBytes;
            textIndex(u"UIRelatedTexts.index", rows, target, name + kDescriptorBytes, stride);
        } else {
            column(label + QStringLiteral(".target"), target, fields, 0, stride, match);
        }
    };
    const auto item = [&](Offset at) { return textureItem(db.type(db.ref(at))); };
    related("UIRelatedWidgets", p.relatedRecords, p.relatedStride, p.relatedName, p.relatedTarget,
            [&](Offset at) { return widgetType(db.type(db.ref(at))); });
    related("UIRelatedTextures", p.textureRecords, p.textureStride, p.textureName, p.textureTarget,
            item);
    related("UIRelatedTexts", p.textRecords, p.relatedTextStride, p.textName, p.relatedTextIndex,
            text);

    if (const auto maps = db.instances("InterfaceMap"); !maps.empty()) {
        const Columns fields(db, maps);
        column(u"InterfaceMap.name", p.mapName, fields, kObjectHeader, fields.limit, text);
        column(u"InterfaceMap.texture", p.mapTexture, fields, kObjectHeader, fields.limit, item);
    }
    if (const auto sections = db.instances("UIBindSection"); !sections.empty()) {
        const Columns fields(db, sections);
        column(u"UIBindSection.name", p.sectionName, fields, kObjectHeader, fields.limit, text);
        column(u"UIBindSection.binds", p.sectionBinds, fields, kObjectHeader, fields.limit, narrow);
        const auto actions =
            array(u"bind.stride", fields.at(p.sectionBinds), p.bindStride, kMinBindBytes, text);
        const Columns binds(db, actions, p.bindStride);
        column(u"bind.name", p.bindSysName, binds, 0, binds.limit, text);
        p.bindNameIndex = p.bindSysName - kWordBytes;
        if (p.bindNameIndex < 0 ||
            !std::ranges::all_of(actions, [&](Offset row) { return index(row + p.bindNameIndex); }))
            fail(u"invalid localized name", u"UIBindSection");
        column(u"bind.keys", p.bindKeys, binds, 0, binds.limit, narrow, Presence::Optional);
        if (p.bindKeys + kDescriptorBytes > binds.limit) {
            fail(u"truncated key array", u"UIBindSection");
            return;
        }
        if (!binds.at(p.bindKeys).empty()) {
            const auto keys =
                array(u"key.stride", binds.at(p.bindKeys), p.stringStride, kMinKeyBytes, text);
            const Columns strings(db, keys, p.stringStride);
            column(u"key.name", p.keyName, strings, 0, strings.limit, text);
        }
    }
}

void Analysis::buttons() {
    const auto& db = *database;
    const Offset derived = p.enabled + kWidgetTailBytes;
    const auto layer = [&](Offset at) { return db.type(db.ref(at)).starts_with("WidgetLayer"); };
    const auto wide = [&](Offset at) { return wideString(db.bytes(at)); };
    const auto block = [&](Offset at) { return !db.bytes(at).empty() && !wide(at); };
    if (const auto buttons = db.instances("WidgetButton"); !buttons.empty()) {
        const Columns fields(db, buttons);
        column(u"WidgetButton.variants", p.buttonVariants, fields, derived, fields.limit, block);
        p.buttonTag = p.buttonVariants - kDescriptorBytes;
        column(u"WidgetButton.tag", p.buttonTag, fields, derived, p.buttonVariants, wide,
               Presence::Optional);
        if (p.buttonTag < derived || p.buttonTag + kDescriptorBytes > p.buttonVariants) {
            fail(u"invalid tag field", u"WidgetButton");
            return;
        }
        const auto cells = fields.at(p.buttonVariants);
        Offset period = 0;
        for (const auto cell : cells)
            period = std::gcd(period, db.bytes(cell).size());
        // A button has five ordered states, each with a text reference
        // immediately preceding the layer. The highlight is separate.
        constexpr std::size_t kStates = 5;
        constexpr auto kLayersWithHighlight = kStates + 1;
        constexpr Offset kStatePairBytes = 2 * kWordBytes; // text index and layer
        constexpr Offset kMinVariantBytes = 320;
        constexpr Offset kTextToFlag = kReference.reactionOnUp - kReference.buttonText;
        std::vector<Offset> variants;
        select(u"button.stride", p.buttonVariantBytes, kMinVariantBytes,
               std::min(kMaxStride, period), kWordBytes, [&](Offset stride) {
                   if (period % stride != 0)
                       return false;
                   std::vector<Offset> trial;
                   for (const auto cell : cells) {
                       const auto rows = db.records(cell, stride);
                       if (rows.empty() || std::ssize(rows) > kMaxRows - std::ssize(trial))
                           return false;
                       trial.insert(trial.end(), rows.begin(), rows.end());
                   }
                   const Columns states(db, trial, stride);
                   std::vector<Offset> layers;
                   for (const auto& [member, refs] : states.fields)
                       if (std::ranges::all_of(refs, layer))
                           layers.push_back(member);
                   if (layers.size() > kLayersWithHighlight || layers.size() < kStates)
                       return false;
                   variants = std::move(trial);
                   return true;
               });
        const Columns states(db, variants, p.buttonVariantBytes);
        std::vector<Offset> layers;
        std::vector<Offset> reactions;
        for (const auto& [member, refs] : states.fields) {
            if (std::ranges::all_of(refs, layer))
                layers.push_back(member);
            if (std::ranges::all_of(refs, [&](Offset at) { return identifier(db.bytes(at)); }))
                reactions.push_back(member);
        }
        if (layers.size() == kLayersWithHighlight) {
            p.buttonHighlightLayer = layers.front();
            layers.erase(layers.begin());
        }
        if (layers.size() != kStates) {
            fail(u"missing button state layers", u"WidgetButton");
            return;
        }
        {
            const auto step = layers.at(1) - layers.front();
            for (std::size_t i = 1; i < layers.size(); ++i)
                if (step < kStatePairBytes || layers.at(i) - layers.at(i - 1) != step)
                    fail(u"inconsistent state stride", u"WidgetButton");
            p.buttonDisabledLayer = layers.front();
            p.buttonHighlightedLayer = layers.at(1);
            p.buttonNormalLayer = layers.at(2);
            p.buttonPushedLayer = layers.at(3);
            p.buttonPushedHighlightedLayer = layers.back();
            p.buttonText = layers.back() + step - kStatePairBytes;
            reportDerived(u"button.firstState", kReference.buttonDisabledLayer, layers.front());
            reportDerived(u"button.stateStride",
                          kReference.buttonHighlightedLayer - kReference.buttonDisabledLayer, step);
        }
        std::erase_if(reactions, [&](Offset at) { return at >= p.buttonDisabledLayer; });
        if (reactions.size() > 2) {
            fail(u"ambiguous reaction fields", u"WidgetButton");
            return;
        }
        if (!reactions.empty()) {
            p.reaction = reactions.front();
            p.rightClick = reactions.size() > 1 ? reactions.at(1) : p.reaction + kDescriptorBytes;
        }
        if (p.buttonHighlightLayer + kWordBytes > p.reaction ||
            p.reaction + kDescriptorBytes > p.rightClick ||
            p.rightClick + kDescriptorBytes >
                p.buttonDisabledLayer - p.buttonStateFormatBeforeLayer ||
            p.buttonText + 2 * kWordBytes > p.buttonVariantBytes) {
            fail(u"overlapping or truncated state fields", u"WidgetButton");
            return;
        }
        textIndex(u"button.text", variants, p.buttonText, layers.back() + kWordBytes,
                  p.buttonVariantBytes - kTextToFlag);
        if (!failure.isEmpty())
            return;
        p.reactionOnUp = p.buttonVariantBytes - kWordBytes;
        select(
            u"button.reactionOnUp", p.reactionOnUp, p.buttonText + kTextToFlag,
            p.buttonVariantBytes - kWordBytes, kWordBytes,
            [&](Offset member) {
                bool enabled = false;
                for (const auto at : variants) {
                    const auto flag = read<quint8>(db.data, at + member);
                    if (flag > 1 || db.fix(at + member))
                        return false;
                    enabled |= flag == 1;
                }
                return enabled;
            },
            Presence::Optional);
        for (const auto at : variants) {
            for (const auto member :
                 {p.buttonDisabledLayer, p.buttonHighlightedLayer, p.buttonNormalLayer,
                  p.buttonPushedLayer, p.buttonPushedHighlightedLayer}) {
                if (member < p.buttonStateFormatBeforeLayer || member >= p.buttonVariantBytes ||
                    !index(at + member - p.buttonStateFormatBeforeLayer))
                    fail(u"invalid state format", u"WidgetButton");
            }
            if (read<quint8>(db.data, at + p.reactionOnUp) > 1)
                fail(u"invalid reaction flag", u"WidgetButton");
            if (!index(at + p.buttonText))
                fail(u"invalid button text", u"WidgetButton");
        }
    }
}

void Analysis::controls() {
    const auto& db = *database;
    const Offset derived = p.enabled + kWidgetTailBytes;
    const auto layer = [&](Offset at) { return db.type(db.ref(at)).starts_with("WidgetLayer"); };
    const auto wide = [&](Offset at) { return wideString(db.bytes(at)); };
    const auto block = [&](Offset at) { return !db.bytes(at).empty() && !wide(at); };
    if (const auto texts = db.instances("WidgetTextView"); !texts.empty()) {
        const Columns fields(db, texts);
        p.textValues += derived - kReference.containerBorder;
        column(u"WidgetTextView.values", p.textValues, fields, derived, fields.limit, block,
               Presence::Optional);
        if (p.textValues + kDescriptorBytes > fields.limit) {
            fail(u"truncated values", u"WidgetTextView");
            return;
        }
        p.textFormat = p.textValues + (kReference.textFormat - kReference.textValues);
        textIndex(u"WidgetTextView.format", texts, p.textFormat, derived + kDescriptorBytes,
                  p.textValues);
        if (!fields.at(p.textValues).empty()) {
            const auto values = array(u"value.stride", fields.at(p.textValues), p.valueStride,
                                      kNamedEntryBytes, wide);
            const Columns tags(db, values, p.valueStride);
            column(u"value.tag", p.valueTag, tags, 0, tags.limit, wide);
            p.valueIndex = p.valueStride - kWordBytes;
            textIndex(u"value.index", values, p.valueIndex, p.valueTag + kDescriptorBytes,
                      p.valueStride);
        }
    }
    std::vector<Offset> scroll;
    for (const auto tag : {"WidgetScrollableContainer", "WidgetTextContainer"})
        scroll.append_range(db.instances(tag));
    if (!scroll.empty()) {
        const Columns fields(db, scroll);
        p.containerBorder = derived;
        column(
            u"container.border", p.containerBorder, fields, derived, fields.limit,
            [&](Offset at) { return db.type(db.ref(at)) == "WidgetPanel"; }, Presence::Optional);
        p.scrollBar = p.containerBorder + (kReference.scrollBar - kReference.containerBorder);
        column(
            u"container.scrollBar", p.scrollBar, fields, derived, fields.limit,
            [&](Offset at) { return db.type(db.ref(at)) == "WidgetGlideScrollBar"; },
            Presence::Optional);
        p.elementsInterval =
            p.containerBorder + (kReference.elementsInterval - kReference.containerBorder);
        p.arrangement = p.scrollBar + kWordBytes;
        if (p.elementsInterval + kFieldBytes > p.scrollBar ||
            p.arrangement + kFieldBytes > fields.limit) {
            fail(u"truncated or overlapping fields", u"WidgetScrollableContainer");
            return;
        }
        for (const auto at : scroll) {
            const auto interval =
                std::bit_cast<float>(read<quint32>(db.data, at + p.elementsInterval));
            if (read<quint32>(db.data, at + p.arrangement) > 3 || !std::isfinite(interval) ||
                std::abs(interval) >= kCoordinateLimit)
                fail(u"invalid arrangement or interval", u"WidgetScrollableContainer");
        }
    }
    for (const auto at : db.instances("WidgetContainer"))
        if (p.containerBorder + kWordBytes > db.extent(at))
            fail(u"truncated border", u"WidgetContainer");
    std::vector<Offset> edits;
    for (const auto tag : {"WidgetEditBase", "WidgetEditBox", "WidgetEditLine"})
        edits.append_range(db.instances(tag));
    if (!edits.empty()) {
        const Columns fields(db, edits);
        column(u"edit.cursor1", p.editCursor1, fields, derived, fields.limit - kWordBytes,
               [&](Offset at) { return layer(at) && layer(at + kWordBytes); });
        p.editCursor2 = p.editCursor1 + kWordBytes;
        // The two integers follow the cursor layers, before the first string.
        // maxSymbolsCount near the end of EditBase can also look like a delay.
        Offset end = fields.limit;
        if (const auto next = fields.fields.upper_bound(p.editCursor2); next != fields.fields.end())
            end = std::min(end, next->first);
        select(u"edit.blinkMs", p.editCursorBlinkMs, p.editCursor2 + kWordBytes, end - kWordBytes,
               kFieldBytes, [&](Offset member) {
                   return std::ranges::all_of(edits, [&](Offset row) {
                       const auto blink = read<qint32>(db.data, row + member);
                       const auto width = read<qint32>(db.data, row + member + kFieldBytes);
                       return blink >= 0 && blink <= kMaxCursorBlinkMs && width > 0 &&
                              width <= kMaxCursorWidth;
                   });
               });
        p.editCursorWidth = p.editCursorBlinkMs + kFieldBytes;
    }
    if (const auto sliders = db.instances("WidgetDiscreteSlider"); !sliders.empty()) {
        const Columns fields(db, sliders);
        column(u"slider.button", p.sliderButton, fields, derived, fields.limit,
               [&](Offset at) { return db.type(db.ref(at)) == "WidgetButton"; });
        // The base ends with the button pointer and the movement direction.
        select(u"slider.steps", p.discreteSliderSteps, p.sliderButton + kWordBytes + kFieldBytes,
               fields.limit - kFieldBytes, kFieldBytes, [&](Offset member) {
                   bool populated = false;
                   for (const auto row : sliders) {
                       const auto count = read<qint32>(db.data, row + member);
                       if (count < 0 || db.fix(row + member - member % kWordBytes))
                           return false;
                       populated |= count > 0;
                   }
                   return populated;
               });
    }
}
void Analysis::layers() {
    const auto& db = *database;
    const auto item = [&](Offset at) { return textureItem(db.type(db.ref(at))); };
    std::vector<Offset> itemRows;
    for (const auto type : {"UISingleTexture", "UITextureElement"})
        itemRows.append_range(db.instances(type));
    if (!itemRows.empty()) {
        const Columns fields(db, itemRows);
        column(u"textureItem.texture", p.textureItemTexture, fields, kObjectHeader, fields.limit,
               [&](Offset at) {
                   const auto f = db.fix(at);
                   return db.type(db.ref(at)) == "UITexture" || (f && f->kind() == Kind::Localized);
               });
    }
    if (const auto simple = db.instances("WidgetLayerSimpleTexture"); !simple.empty()) {
        const Columns fields(db, simple);
        constexpr Offset kScalingOffset = kReference.simpleScaling - kReference.simpleItem;
        column(u"simple.texture", p.simpleItem, fields, kObjectHeader,
               fields.limit - kScalingOffset, item);
        p.simpleScaling = p.simpleItem + kScalingOffset;
        p.layerColor = p.simpleItem + (kReference.layerColor - kReference.simpleItem);
        if (p.simpleScaling >= fields.limit)
            fail(u"truncated layer", u"WidgetLayerSimpleTexture");
    }
    for (const auto& [tag, rows] : db.objects)
        if (tag.starts_with("WidgetLayer"))
            for (const auto at : rows)
                if (p.layerColor + kFieldBytes > db.extent(at))
                    fail(u"truncated layer color", QString::fromUtf8(tag));
    if (const auto tiled = db.instances("WidgetLayerTiledTexture"); !tiled.empty()) {
        const Columns fields(db, tiled);
        constexpr Offset kTileLayoutBytes = kReference.tiledItem - kReference.tiledEdges;
        column(u"tiled.texture", p.tiledItem, fields, kObjectHeader + kTileLayoutBytes,
               fields.limit, item);
        p.tiledEdges = p.tiledItem - kTileLayoutBytes;
        p.layoutX = p.tiledItem - 2 * kFieldBytes;
        p.layoutY = p.tiledItem - kFieldBytes;
        for (const auto at : tiled)
            if (read<quint32>(db.data, at + p.layoutX) > 1 ||
                read<quint32>(db.data, at + p.layoutY) > 1)
                fail(u"invalid tiled layout", u"WidgetLayerTiledTexture");
    }
    if (const auto animated = db.instances("WidgetLayerAnimatedTexture"); !animated.empty()) {
        const Columns fields(db, animated);
        const auto block = [&](Offset at) { return !db.bytes(at).empty(); };
        column(u"animation.atlases", p.atlases, fields, kObjectHeader, fields.limit, block);
        p.delay = p.atlases - kFieldBytes;
        const auto rows = array(u"atlas.stride", fields.at(p.atlases), p.atlasStride,
                                kDescriptorBytes + kWordBytes, item);
        const Columns atlas(db, rows, p.atlasStride);
        column(u"atlas.item", p.atlasItem, atlas, 0, atlas.limit, item);
        column(u"atlas.frames", p.frames, atlas, 0, atlas.limit, block);
        Offset period = 0;
        for (const auto cell : atlas.at(p.frames))
            period = std::gcd(period, db.bytes(cell).size());
        constexpr quint32 kAtlasExtent = 65'536;
        constexpr Offset kMinFrameBytes = kReference.frameHeight + kFieldBytes;
        select(u"frame.stride", p.frameStride, kMinFrameBytes, std::min(period, kMaxStride),
               kFieldBytes, [&](Offset stride) {
                   if (period % stride != 0)
                       return false;
                   for (const auto cell : atlas.at(p.frames)) {
                       const auto frames = db.records(cell, stride);
                       if (frames.empty())
                           return false;
                       for (const auto at : frames) {
                           const auto w = read<quint32>(db.data, at + p.frameWidth);
                           const auto h = read<quint32>(db.data, at + p.frameHeight);
                           if (w == 0 || h == 0 || w > kAtlasExtent || h > kAtlasExtent ||
                               read<quint32>(db.data, at + p.frameX) > kAtlasExtent - w ||
                               read<quint32>(db.data, at + p.frameY) > kAtlasExtent - h)
                               return false;
                       }
                   }
                   return true;
               });
    }
}

void Analysis::textures(const ClientDatabase& source) {
    const auto& db = *database;
    const auto textures = source.instances("UITexture");
    if (textures.empty())
        return;
    Offset limit = kMaxStride;
    for (const auto row : textures)
        limit = std::min(limit, source.extent(row));
    const auto local = &source != &db;
    const auto file = [&](Offset member) {
        return std::ranges::all_of(textures, [&](Offset row) {
            return std::ranges::binary_search(source.files, row + member);
        });
    };
    // Texture dimensions move as a unit. Probe and import the same relative fields.
    constexpr Offset kRealHeight = kReference.textureRealHeight - kReference.textureHeight;
    constexpr Offset kRealWidth = kReference.textureRealWidth - kReference.textureHeight;
    constexpr Offset kFormat = kReference.textureFormat - kReference.textureHeight;
    constexpr Offset kWidth = kReference.textureWidth - kReference.textureHeight;
    constexpr Offset kDimensionsBytes = kWidth + kFieldBytes;
    constexpr Offset kFileRefBytes = 2 * kWordBytes;
    const auto dimensions = [&](Offset member) {
        for (const auto row : textures) {
            const auto at = row + member;
            const auto height = read<qint32>(source.data, at);
            const auto width = read<qint32>(source.data, at + kWidth);
            const auto realHeight = read<qint32>(source.data, at + kRealHeight);
            const auto realWidth = read<qint32>(source.data, at + kRealWidth);
            if (!supportedTextureDimensions(width, height) || realHeight < 0 ||
                realHeight > height || realWidth < 0 || realWidth > width ||
                read<quint32>(source.data, at + kFormat) > 2)
                return false;
        }
        return true;
    };
    if (local && !db.instances("UITexture").empty()) {
        if (p.textureWidth + kFieldBytes > limit || !file(p.texturePak) ||
            !dimensions(p.textureHeight))
            fail(u"inconsistent localized layout", u"UITexture");
        return;
    }
    select(u"UITexture.file", p.texturePak, kObjectHeader, limit - kFileRefBytes, kWordBytes, file);
    p.textureEntry = p.texturePak + kWordBytes;
    select(u"UITexture.dimensions", p.textureHeight, p.textureEntry + kWordBytes,
           limit - kDimensionsBytes, kFieldBytes, dimensions);
    p.textureRealHeight = p.textureHeight + kRealHeight;
    p.textureRealWidth = p.textureHeight + kRealWidth;
    p.textureFormat = p.textureHeight + kFormat;
    p.textureWidth = p.textureHeight + kWidth;
}

void Analysis::localized(const ClientDatabase& language) {
    const auto& db = *database;
    const auto roots = language.instances("LocalizedResources");
    if (roots.size() != 1) {
        fail(u"expected one root", u"LocalizedResources");
        return;
    }
    const auto root = roots.front();
    const Columns table(language, roots);
    column(u"LocalizedResources.objects", p.localizedObjects, table, kObjectHeader, table.limit,
           [&](Offset field) {
               const auto block = language.bytes(field);
               if (block.isEmpty() || block.size() % kWordBytes != 0 ||
                   block.size() / kWordBytes > kMaxRows)
                   return false;
               const Offset start = block.data() - language.data.data();
               for (Offset rel = 0; rel < block.size(); rel += kWordBytes) {
                   const auto fix = language.fix(start + rel);
                   if (!fix || fix->kind() != Kind::Local || language.type(fix->value).empty())
                       return false;
               }
               return true;
           });
    if (p.localizedObjects + kDescriptorBytes > table.limit) {
        fail(u"truncated directory", u"LocalizedResources");
        return;
    }
    const auto count = language.bytes(root + p.localizedObjects).size() / kWordBytes;
    for (const auto fix : db.fixes)
        if (fix.kind() == Kind::Localized && fix.value >= count)
            fail(u"localized index outside root", u"LocalizedResources");
}

[[nodiscard]] QByteArray checksum(const QJsonObject& fields) {
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256)
        .toHex();
}

} // namespace

std::expected<ClientUiProfile, QString> resolveProfile(const ClientDatabase& db,
                                                       const ClientDatabase* language,
                                                       Offset textCount, const fs::path& cache,
                                                       const QString& stamp) {
    std::vector<Offset> widgets;
    for (const auto& [tag, instances] : db.objects) {
        if ((tag.starts_with("UI") || tag.starts_with("Widget") || tag == "InterfaceMap") &&
            std::ssize(instances) > kMaxRows)
            return std::unexpected(error(u"too many client UI records"));
        if (widgetType(tag)) {
            if (std::ssize(instances) > kMaxRows - std::ssize(widgets))
                return std::unexpected(error(u"too many widgets"));
            widgets.append_range(instances);
        }
    }
    if (!language && std::ranges::any_of(db.fixes, [](ClientDatabase::Fix f) {
            return f.kind() == Kind::Localized;
        }))
        return std::unexpected(error(u"missing localized database"));
    const auto analyze = [&](const QJsonObject* cached) {
        Analysis scan{.database = &db, .textCount = textCount, .cached = cached};
        scan.widgets(widgets);
        if (scan.failure.isEmpty())
            scan.addons();
        if (scan.failure.isEmpty())
            scan.buttons();
        if (scan.failure.isEmpty())
            scan.controls();
        if (scan.failure.isEmpty())
            scan.layers();
        if (scan.failure.isEmpty())
            scan.textures(db);
        if (language && scan.failure.isEmpty()) {
            scan.localized(*language);
            scan.textures(*language);
        }
        return scan;
    };
    const auto path = toQString(cache / "profile.json");
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const auto saved = file.size() <= kMaxProfileBytes
                               ? QJsonDocument::fromJson(file.readAll()).object()
                               : QJsonObject{};
        file.close();
        const auto fields = saved.value(u"fields").toObject();
        if (saved.value(u"version").toInt() == kAlgorithm &&
            saved.value(u"schema").toString() == QString::number(db.schema, kHexBase) &&
            saved.value(u"build").toString() == QString::number(db.build, kHexBase) &&
            saved.value(u"fingerprint").toString() == stamp &&
            saved.value(u"checksum").toString().toLatin1() == checksum(fields)) {
            const auto checked = analyze(&fields);
            if (checked.failure.isEmpty() && checked.resolved == fields) {
                qInfo() << "Stock UI validated cached profile";
                return checked.p;
            }
        }
        qWarning() << "Stock UI invalid or stale profile, analyzing again";
    }
    const auto scan = analyze(nullptr);
    if (!scan.failure.isEmpty())
        return std::unexpected(scan.failure);
    const QJsonObject result{
        {QStringLiteral("version"), kAlgorithm},
        {QStringLiteral("schema"), QString::number(db.schema, kHexBase)},
        {QStringLiteral("build"), QString::number(db.build, kHexBase)},
        {QStringLiteral("fingerprint"), stamp},
        {QStringLiteral("fields"), scan.resolved},
        {QStringLiteral("checksum"), QString::fromLatin1(checksum(scan.resolved))}};
    const auto bytes = QJsonDocument(result).toJson();
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
        qWarning() << "Stock UI could not save profile" << out.errorString();
    return scan.p;
}

} // namespace aoui::io::client
