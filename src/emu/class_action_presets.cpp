#include "emu/class_action_presets.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <span>
#include <utility>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "emu/api_stubs.h"

namespace aoui::emu {
namespace {
using namespace Qt::StringLiterals;

struct Spell {
    QLatin1StringView sysName;
    QStringView name;
    QLatin1StringView icon;
};

// Names from aosim bc48a5534569, cross-checked against the class talent
// tables in client 630. The icon is the one referenced by that class's spell.
constexpr std::array kClasses{
    DemoClass{.sysName = "WARRIOR"_L1, .label = u"Воин"},
    DemoClass{.sysName = "PALADIN"_L1, .label = u"Храмовник"},
    DemoClass{.sysName = "MAGE"_L1, .label = u"Волшебник"},
    DemoClass{.sysName = "BARD"_L1, .label = u"Бард"},
    DemoClass{.sysName = "DRUID"_L1, .label = u"Язычник"},
    DemoClass{.sysName = "PRIEST"_L1, .label = u"Жрец"},
    DemoClass{.sysName = "NECROMANCER"_L1, .label = u"Некромант"},
    DemoClass{.sysName = "ENGINEER"_L1, .label = u"Инженер"},
    DemoClass{.sysName = "STALKER"_L1, .label = u"Разведчик"},
    DemoClass{.sysName = "PSIONIC"_L1, .label = u"Мистик"},
    DemoClass{.sysName = "WARLOCK"_L1, .label = u"Демонолог"},
};
constexpr std::array<std::array<Spell, 3>, kClasses.size()> kSpells{{
    {{{.sysName = "WarriorDeadlyLunge"_L1, .name = u"Смертельный выпад",
       .icon = "Spells/Warrior/WarriorFlurryOfBlows"_L1},
      {.sysName = "WarriorRend"_L1, .name = u"Рассечение",
       .icon = "Spells/Warrior/WarriorRend"_L1},
      {.sysName = "WarriorQuickLunge"_L1, .name = u"Быстрый выпад",
       .icon = "Spells/Warrior/WarriorCleave"_L1}}},
    {{{.sysName = "PaladinVowOfPurity"_L1, .name = u"Обет Чистоты",
       .icon = "Spells/Paladin/Canon_Purity"_L1},
      {.sysName = "PaladinExecution"_L1, .name = u"Казнь",
       .icon = "Spells/Paladin/HolyStrikeUpgrade"_L1},
      {.sysName = "PaladinJudgmentDay"_L1, .name = u"Судный день",
       .icon = "Spells/Paladin/JudgmentDay"_L1}}},
    {{{.sysName = "MageIceFlow"_L1, .name = u"Ледяной поток",
       .icon = "Equipment/Ships/VisorAbilitiesDiversionShot"_L1},
      {.sysName = "MageElectricShock"_L1, .name = u"Электрошок",
       .icon = "Spells/Mage/ShockingGrasp"_L1},
      {.sysName = "MageConflagrate"_L1, .name = u"Испытание огнём",
       .icon = "Spells/Mage/MageConflagrate"_L1}}},
    {{{.sysName = "BardSolo"_L1, .name = u"Соло",
       .icon = "Spells/Bard/VampireChord"_L1},
      {.sysName = "BardDancingSword"_L1, .name = u"Танцующий клинок",
       .icon = "Spells/Bard/DancingSword"_L1},
      {.sysName = "BardSoloSword"_L1, .name = u"Солирующий клинок",
       .icon = "Spells/Bard/ExtraAttackOnDancingSwordUpgrade"_L1}}},
    {{{.sysName = "DruidCompanion"_L1, .name = u"Верный помощник",
       .icon = "Spells/Druid/DruidCallOfTheWild"_L1},
      {.sysName = "DruidPoisonSpine"_L1, .name = u"Ядовитый шип",
       .icon = "Mounts/SpellsMounts/BattleMountZemHook"_L1},
      {.sysName = "DruidEmeraldFlare"_L1, .name = u"Изумрудный всполох",
       .icon = "Misc/Buffs/LineUniversalGreen"_L1}}},
    {{{.sysName = "PriestCleansingFire"_L1, .name = u"Очистительный огонь",
       .icon = "Spells/Priest/PriestCleansingFire"_L1},
      {.sysName = "PriestHolyOrb"_L1, .name = u"Частица Света",
       .icon = "Spells/Priest/Holy_Orb"_L1},
      {.sysName = "PriestChainSmite"_L1, .name = u"Цепной Свет",
       .icon = "Spells/Priest/ChainSmite"_L1}}},
    {{{.sysName = "NecromancerDeathBreath"_L1, .name = u"Дыхание смерти",
       .icon = "Spells/Necromancer/NecromancerPtomain.chn"_L1},
      {.sysName = "NecromancerLifetap"_L1, .name = u"Вампиризм",
       .icon = "Spells/Necromancer/NecromancerLifetap"_L1},
      {.sysName = "NecromancerBloodpact"_L1, .name = u"Поток крови",
       .icon = "Spells/Necromancer/NecromancerBloodpact"_L1}}},
    {{{.sysName = "EngineerPurge"_L1, .name = u"Продувка реактора",
       .icon = "Spells/Mage/Harmony"_L1},
      {.sysName = "EngineerAcidShot"_L1, .name = u"Кислотный залп",
       .icon = "Equipment/Ships/Shot/AcidShot02"_L1},
      {.sysName = "EngineerGrapeshot"_L1, .name = u"Картечь",
       .icon = "Equipment/Ships/Shot/FireShot01"_L1}}},
    {{{.sysName = "StalkerAttempt"_L1, .name = u"Покушение",
       .icon = "Spells/Stalker/Attempt"_L1},
      {.sysName = "StalkerPreciseShot"_L1, .name = u"Точный выстрел",
       .icon = "Spells/Stalker/ShotOnAWhim"_L1},
      {.sysName = "StalkerOnslaught"_L1, .name = u"Коварный удар",
       .icon = "Spells/Stalker/Onslaught"_L1}}},
    {{{.sysName = "PsionicTorment"_L1, .name = u"Истязание",
       .icon = "Spells/Psionic/PowerofSuggestion"_L1},
      {.sysName = "PsionicSearedMind"_L1, .name = u"Опаление",
       .icon = "Spells/Psionic/SearedMind"_L1},
      {.sysName = "PsionicMindStab"_L1, .name = u"Психическая атака",
       .icon = "Spells/Psionic/PsionicMindStab"_L1}}},
    {{{.sysName = "WarlockTormentorBlades"_L1, .name = u"Лезвия мучителя",
       .icon = "Spells/Demonologist/TormentorBlades"_L1},
      {.sysName = "WarlockLastRite"_L1, .name = u"Последний ритуал",
       .icon = "Spells/Necromancer/SealOfDeath"_L1},
      {.sysName = "WarlockDemonOnslaught"_L1, .name = u"Натиск демона",
       .icon = "Spells/Demonologist/DemonOnslaught"_L1}}},
}};

constexpr auto kPreset = "classActionPreset"_L1;
constexpr auto kAvatar = "avatar"_L1;
constexpr auto kClass = "className"_L1;
constexpr auto kActions = "actions"_L1;
constexpr auto kSlot = "slot"_L1;
constexpr auto kSysName = "sysName"_L1;

[[nodiscard]] QJsonObject mechanicsFor(const QString& name) {
    static const auto classes = [] {
        ensureEmuResources();
        QFile file(QStringLiteral(":/emu/class_mechanics.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()
                                              : QJsonObject{};
    }();
    return classes.value(name).toObject();
}

void classVariables(QJsonObject& root, const QJsonObject& preset, bool demo) {
    auto sheet = root.value("sheet"_L1).toObject();
    auto variables = sheet.value("variables"_L1).toArray();
    const auto mechanics = root.value("classMechanics"_L1).toObject();
    for (const auto row : preset.value("variables"_L1).toArray()) {
        auto variable = row.toObject();
        const auto alias = variable.value(kSysName).toString();
        variable.insert("hasRelatedSpell"_L1, true);
        variable.insert("name"_L1, alias);
        if (!demo) {
            variable.insert("value"_L1, 0);
            if (alias == u"WarriorCombatAdvantage")
                variable.insert("value"_L1, root.value("warriorCombatAdvantage"_L1).toInt());
            if (alias == u"BloodPool") {
                variable.insert("value"_L1, mechanics.value("bloodPool"_L1).toInt());
                variable.insert("maxValue"_L1, mechanics.value("bloodPoolMax"_L1).toInt(10));
            }
        }
        qsizetype i = 0;
        while (i < variables.size() && variables.at(i).toObject().value(kSysName) != alias)
            ++i;
        const auto explicitRow = i < variables.size() ? variables.at(i).toObject() : QJsonObject{};
        for (const auto [key, value] : explicitRow.asKeyValueRange())
            variable.insert(key.toString(), value);
        const auto low = variable.value("minValue"_L1).toInt();
        const auto high = variable.value("maxValue"_L1).toInt();
        if (low <= high)
            variable.insert("value"_L1, std::clamp(variable.value("value"_L1).toInt(), low, high));
        if (i < variables.size())
            variables.replace(i, variable);
        else
            variables.append(variable);
    }
    sheet.insert("variables"_L1, variables);
    root.insert("sheet"_L1, sheet);
}

void demoMechanics(QJsonObject& root, const QString& name, const QJsonObject& preset) {
    auto avatar = root.value(kAvatar).toObject();
    auto pet = root.value("pet"_L1).toObject();
    auto mechanics = root.value("classMechanics"_L1).toObject();
    if (name != u"DRUID" && name != u"NECROMANCER") {
        avatar.remove("followers"_L1);
        pet.remove("spells"_L1);
        pet.remove("activeSpell"_L1);
    }
    avatar.remove("characterForm"_L1);
    avatar.remove("buffs"_L1);
    if (name != u"WARRIOR") {
        root.remove("warriorCombatAdvantage"_L1);
        root.remove("warriorDamagePool"_L1);
        root.remove("warriorDamagePoolLimit"_L1);
    }
    pet.remove("engineerCommands"_L1);
    pet.insert("druidCommandPoints"_L1, name == u"DRUID" ? 5 : 0);
    pet.insert("druidCommandPointsMax"_L1, name == u"DRUID" ? 10 : 0);
    mechanics.remove("bloodPool"_L1);
    mechanics.remove("bloodPoolMax"_L1);
    mechanics.remove("barriers"_L1);
    mechanics.remove("stalkerDamagePoolMs"_L1);
    if (name == u"STALKER") {
        mechanics.insert("barriers"_L1, preset.value("barriers"_L1));
        mechanics.insert("stalkerDamagePoolMs"_L1, 12000);
    } else {
        mechanics.remove("arrows"_L1);
    }
    if (name == u"PALADIN")
        root.insert("paladinBarriers"_L1, preset.value("paladinBarriers"_L1));
    if (name != u"PSIONIC") {
        root.remove("psionicContacts"_L1);
        root.remove("psionicOrders"_L1);
        root.remove("hasPsionicChannel"_L1);
    }
    auto spells = root.value("spells"_L1).toArray();
    QJsonArray commands;
    for (const auto spell : preset.value("commands"_L1).toArray()) {
        commands.append(spell.toObject().value(kSysName));
        spells.append(spell);
    }
    if (name == u"ENGINEER")
        pet.insert("engineerCommands"_L1, commands);
    if (name == u"PSIONIC")
        root.insert("psionicOrders"_L1, commands);
    if (name == u"WARLOCK") {
        avatar.insert("characterForm"_L1, QStringLiteral("HumanForm"));
        mechanics.insert("formSpells"_L1, commands);
    }
    root.insert("globalCooldownRemainingMs"_L1, 0);
    root.insert("spells"_L1, spells);
    root.insert(kAvatar, avatar);
    root.insert("pet"_L1, pet);
    root.insert("classMechanics"_L1, mechanics);
    auto sheet = root.value("sheet"_L1).toObject();
    sheet.remove("variables"_L1);
    root.insert("sheet"_L1, sheet);
    classVariables(root, preset, true);
}

[[nodiscard]] auto findClass(QStringView name) {
    return std::ranges::find_if(kClasses, [name](const DemoClass& entry) {
        return entry.sysName == name;
    });
}
} // namespace

std::span<const DemoClass> demoClasses() { return kClasses; }

void expandClassActionPreset(QJsonObject& root) {
    const auto name = root.value(kAvatar).toObject().value(kClass).toString();
    const auto klass = findClass(name);
    if (klass == kClasses.end())
        return;
    const auto preset = mechanicsFor(name);
    classVariables(root, preset, false);
    if (!root.value(kPreset).toBool())
        return;
    const auto effects = preset.value("effects"_L1).toArray();
    const auto index = static_cast<std::size_t>(klass - kClasses.begin());
    QJsonArray actions = root.value(kActions).toArray();
    QJsonArray spells = root.value("spells"_L1).toArray();
    std::array<bool, 3> occupied{};
    const auto mark = [&occupied](const QJsonArray& rows) {
        for (const auto& value : rows) {
            const int slot = value.toObject().value(kSlot).toInt(-1);
            if (slot >= 0 && std::cmp_less(slot, occupied.size()))
                occupied.at(static_cast<std::size_t>(slot)) = true;
        }
    };
    mark(actions);
    const int active = root.value("builds"_L1).toObject().value("active"_L1).toInt();
    for (const auto& panel : root.value("actionPanels"_L1).toArray()) {
        const auto row = panel.toObject();
        if (row.value("build"_L1).toInt(-1) == active) {
            mark(row.value(kActions).toArray());
            break;
        }
    }
    for (const auto& [slot, spell] : std::views::enumerate(kSpells.at(index))) {
        if (occupied.at(static_cast<std::size_t>(slot)))
            continue;
        auto sysName = QStringLiteral("Demo_%1").arg(spell.sysName);
        const auto existing = std::find_if(spells.constBegin(), spells.constEnd(), [&](const QJsonValue& value) {
            const auto one = value.toObject();
            return one.value(kSysName).toString() == sysName ||
                   (!one.value(kSysName).toString().isEmpty() &&
                    !one.value("imageRef"_L1).toString().isEmpty() &&
                    one.value("name"_L1).toString() == spell.name);
        });
        const auto position = std::distance(spells.constBegin(), existing);
        const bool generated = existing == spells.constEnd();
        if (generated) {
            spells.append(QJsonObject{{QString(kSysName), sysName},
                {QStringLiteral("name"), spell.name.toString()},
                {QStringLiteral("image"), sysName + u"Icon"},
                {QStringLiteral("imageRef"), QStringLiteral("/Interface/Icons/%1.(UITexture).xdb").arg(spell.icon)},
                {QStringLiteral("targetType"), QStringLiteral("SPELL_TYPE_CURRENT_TARGET")},
                {QStringLiteral("range"), 40}, {QStringLiteral("rank"), 1}});
        } else {
            sysName = (*existing).toObject().value(kSysName).toString();
        }
        const auto effect = effects.at(slot).toObject();
        auto definition = spells.at(position).toObject();
        if (generated) {
            definition.insert("classVariable"_L1, effect.value("classVariable"_L1));
            definition.insert("classDelta"_L1, effect.value("classDelta"_L1));
            definition.insert("needsTarget"_L1, definition.value("needsTarget"_L1).toBool(true));
            spells.replace(position, definition);
        }
        actions.append(QJsonObject{{QString(kSlot), static_cast<int>(slot)}, {QString(kSysName), sysName},
                                   {QStringLiteral("type"), QStringLiteral("ACTION_TYPE_SPELL")}});
    }
    root.insert(kActions, actions);
    root.insert("spells"_L1, spells);
    root.remove(kPreset);
}

QByteArray expandClassActionDocument(const QByteArray& json) {
    const auto document = QJsonDocument::fromJson(json);
    auto root = document.object();
    if (!root.value(kPreset).toBool())
        return json;
    expandClassActionPreset(root);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray demoClassWorld(QStringView sysName) {
    const auto klass = findClass(sysName);
    if (klass == kClasses.end())
        return {};
    ensureEmuResources();
    QFile file(QStringLiteral(":/emu/world_default.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    auto root = QJsonDocument::fromJson(file.readAll()).object();
    auto avatar = root.value(kAvatar).toObject();
    avatar.insert(kClass, QString(klass->sysName));
    avatar.insert("classLabel"_L1, klass->label.toString());
    avatar.insert("classId"_L1, QString(klass->sysName));
    root.insert(kAvatar, avatar);
    if (klass->sysName == "WARRIOR"_L1) {
        QJsonArray spells = root.value("spells"_L1).toArray();
        for (qsizetype i = 0; i < spells.size(); ++i) {
            auto spell = spells.at(i).toObject();
            if (spell.value(kSysName).toString() != u"Spell_Cleave")
                continue;
            spell.insert("imageRef"_L1, QStringLiteral("/Interface/Icons/Spells/Warrior/WarriorRend.(UITexture).xdb"));
            const auto effect = mechanicsFor(QString(klass->sysName))
                                    .value("effects"_L1)
                                    .toArray()
                                    .at(1)
                                    .toObject();
            spell.insert("classVariable"_L1, effect.value("classVariable"_L1));
            spell.insert("classDelta"_L1, effect.value("classDelta"_L1));
            spell.insert("needsTarget"_L1, true);
            spells.replace(i, spell);
            break;
        }
        root.insert("spells"_L1, spells);
    }
    QJsonArray actions;
    for (const auto& value : root.value(kActions).toArray()) {
        const auto row = value.toObject();
        const int slot = row.value(kSlot).toInt(-1);
        if (slot >= 3 || row.value("type"_L1).toString() != u"ACTION_TYPE_SPELL")
            actions.append(row);
    }
    root.insert(kActions, actions);
    const auto name = QString(klass->sysName);
    const auto preset = mechanicsFor(name);
    demoMechanics(root, name, preset);
    root.insert(kPreset, true);
    expandClassActionPreset(root);
    avatar = root.value(kAvatar).toObject();
    const auto first = QStringLiteral("Demo_%1").arg(
        kSpells.at(static_cast<std::size_t>(klass - kClasses.begin())).front().sysName);
    const QJsonObject proc{{"sysName"_L1, u"DemoProc_"_s + name},
                           {"name"_L1, u"Усиление"_s},
                           {"groups"_L1, QJsonArray{preset.value("proc"_L1)}},
                           {"gainSpells"_L1, QJsonArray{first}},
                           {"durationMs"_L1, 15000},
                           {"needVisualize"_L1, false}};
    avatar.insert("buffs"_L1, QJsonArray{proc});
    root.insert(kAvatar, avatar);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

} // namespace aoui::emu
