#include "emu/input_journal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocale>
#include <QStringList>

#include "emu/combat_script.h"
#include "emu/lua_mode.h"
#include "io/cp1251.h"
#include "io/lua_text.h"
#include "reflect/enum_count.h"

namespace aoui::emu {
namespace {

// The verb's name in the file. The order matches the enum, and the table is the
// only place either spelling lives -- a reader and a writer that disagree would
// replay a click as a wheel.
constexpr std::array kVerbNames{
    "step",     "cursor", "cursor-off", "click",    "press",  "release", "wheel",
    "reaction", "bind",   "event",      "zone",     "target", "combat",  "health",
    "mana",     "rage",   "pvp",        "scenario", "eval",   "type",    "edit-key",
    "chat",     "poke",   "key",        "resize",   "probe", "keystroke", "pointer-cancel",
    "scenario-inline",
};
static_assert(reflect::namesCoverEnum<InputEntry::Verb>(kVerbNames));

[[nodiscard]] QString nameOf(InputEntry::Verb verb) {
    return QString::fromUtf8(kVerbNames.at(static_cast<std::size_t>(verb)));
}

[[nodiscard]] std::optional<InputEntry::Verb> verbFrom(QStringView name) {
    for (std::size_t i = 0; i < kVerbNames.size(); ++i)
        if (name == QLatin1StringView(kVerbNames.at(i)))
            return static_cast<InputEntry::Verb>(i);
    return std::nullopt;
}

[[nodiscard]] QString coordinates(double x, double y) {
    // Rounding can move a pointer across a hit boundary or the drag threshold.
    return QStringLiteral(" %1 %2")
        .arg(x, 0, 'g', QLocale::FloatingPointShortest)
        .arg(y, 0, 'g', QLocale::FloatingPointShortest);
}

[[nodiscard]] bool namesPrimaryTarget(const QJsonObject& unit) {
    return !unit.value(QLatin1StringView("primaryTarget")).toString().isEmpty();
}

[[nodiscard]] bool usesScenarioTargets(const QString& scenario) {
    if (scenario.isEmpty())
        return false;
    const auto steps = QJsonDocument::fromJson(scenario.toUtf8())
                           .object().value(QLatin1StringView("steps")).toArray();
    return std::ranges::any_of(steps, [](const QJsonValue& step) {
        const auto fields = step.toObject();
        const auto verb = fields.value(QLatin1StringView("do")).toString();
        return verb == QLatin1StringView("unit-target") ||
               (verb == QLatin1StringView("spawn") && namesPrimaryTarget(fields));
    });
}

[[nodiscard]] bool usesPrimaryTargets(const QString& fixtureJson) {
    if (fixtureJson.isEmpty())
        return false;
    const auto fixture = QJsonDocument::fromJson(fixtureJson.toUtf8()).object();
    const auto namesTarget = [](const QJsonValue& value) {
        return namesPrimaryTarget(value.toObject());
    };
    const auto hasTarget = [&namesTarget](const QJsonValue& unit) {
        return namesTarget(unit) ||
               std::ranges::any_of(unit.toObject().value(QLatin1StringView("followers")).toArray(),
                                   namesTarget);
    };
    if (hasTarget(fixture.value(QLatin1StringView("target"))) ||
        std::ranges::any_of(fixture.value(QLatin1StringView("avatar")).toObject()
                               .value(QLatin1StringView("followers")).toArray(), namesTarget))
        return true;
    for (const auto* key : {"group", "mobs"})
        if (std::ranges::any_of(fixture.value(QLatin1StringView(key)).toArray(), hasTarget))
            return true;
    const auto raid = fixture.value(QLatin1StringView("raid")).toArray();
    return std::ranges::any_of(raid, [&hasTarget](const QJsonValue& group) {
        return std::ranges::any_of(group.toArray(), hasTarget);
    });
}

[[nodiscard]] bool needsVersion3(const InputEntry& entry) {
    using enum InputEntry::Verb;
    switch (entry.verb) {
    case Cursor: return entry.c == 1 || entry.e != 0;
    case Release: return entry.d == 1 || entry.e != 0;
    case Click:
    case Press: return entry.e != 0;
    case CursorOff: return entry.c == 1;
    case PointerCancel:
    case ScenarioInline: return true;
    default: return false;
    }
}

// Tabs separate a text argument's own parts (a zone name has spaces in it), so
// they cannot survive inside one.
[[nodiscard]] QString escaped(const QString& text) {
    QString out = text;
    out.replace(u'\\', QLatin1StringView("\\\\"));
    out.replace(u'\t', QLatin1StringView("\\t"));
    out.replace(u'\n', QLatin1StringView("\\n"));
    return out;
}

[[nodiscard]] QString unescaped(QStringView text) {
    QString out;
    out.reserve(text.size());
    // A backslash arms the next character rather than indexing ahead to it, so
    // the walk stays a single pass over the view with no place to step off it.
    bool escaping = false;
    for (const QChar ch : text) {
        if (escaping) {
            escaping = false;
            switch (ch.unicode()) {
                case u't': out += u'\t'; break;
                case u'n': out += u'\n'; break;
                default: out += ch; break;
            }
            continue;
        }
        if (ch == u'\\')
            escaping = true;
        else
            out += ch;
    }
    if (escaping)
        out += u'\\'; // a trailing backslash escapes nothing and stands for itself
    return out;
}

// Version 2 added scenarios. Version 3 identifies pointer input and scenario
// steps that older readers would lose.
// Version 4 fixes the Lua byte encoding and input policy for reproducible replay.
constexpr const char* kMagicV4 = "# aoui-emu-journal 4";
constexpr const char* kMagicV3 = "# aoui-emu-journal 3";
constexpr const char* kMagicV2 = "# aoui-emu-journal 2";
constexpr const char* kMagicV1 = "# aoui-emu-journal 1";

} // namespace

InputJournal InputJournal::prefix(std::size_t count) const {
    InputJournal out;
    out.header_ = header_;
    const std::size_t take = std::min(count, entries_.size());
    out.entries_.assign(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(take));
    return out;
}

QByteArray InputJournal::toText() const {
    const bool extended = usesScenarioTargets(header_.scenarioJson) ||
                          usesPrimaryTargets(header_.fixtureJson) ||
                          std::ranges::any_of(entries_, needsVersion3);
    QString out;
    if (header_.luaMode.effective) {
        out += QString::fromUtf8(kMagicV4) + u'\n';
        out += QStringLiteral("lua-encoding %1 %2\n")
                   .arg(encodingName(header_.luaMode.requested),
                        encodingName(header_.luaMode.effective));
        out += QStringLiteral("spell-input-policy %1\n")
                   .arg(spellPolicyName(header_.spellInputPolicy));
    } else {
        out += QString::fromUtf8(extended ? kMagicV3 : kMagicV2) + u'\n';
    }
    out += QStringLiteral("screen") +
           coordinates(static_cast<double>(header_.screenWidth),
                       static_cast<double>(header_.screenHeight)) +
           u'\n';
    if (!header_.commonScriptsDir.isEmpty())
        out += QStringLiteral("common %1\n").arg(escaped(header_.commonScriptsDir));
    if (!header_.fixtureJson.isEmpty())
        out += QStringLiteral("fixture %1\n").arg(escaped(header_.fixtureJson));
    if (!header_.scenarioJson.isEmpty())
        out += QStringLiteral("scenario %1\n").arg(escaped(header_.scenarioJson));
    if (!header_.stockUiFingerprint.isEmpty())
        out += QStringLiteral("stock-ui %1\n").arg(header_.stockUiFingerprint);
    for (const InputEntry& entry : entries_) {
        out += QStringLiteral("%1 %2").arg(entry.atMs).arg(nameOf(entry.verb));
        switch (entry.verb) {
            case InputEntry::Verb::Step:
                out += QStringLiteral(" %1").arg(entry.a);
                break;
            case InputEntry::Verb::Cursor:
                out += coordinates(entry.a, entry.b);
                if (entry.c == 1 || entry.e != 0)
                    out += QStringLiteral(" %1").arg(entry.c);
                if (entry.e != 0)
                    out += QStringLiteral(" %1").arg(entry.e);
                break;
            case InputEntry::Verb::Resize:
                out += coordinates(entry.a, entry.b);
                break;
            case InputEntry::Verb::CursorOff:
                if (entry.c == 1)
                    out += QStringLiteral(" 1");
                break;
            case InputEntry::Verb::PointerCancel:
            case InputEntry::Verb::Scenario: // the fight itself rode in the header
                break;
            case InputEntry::Verb::Click:
            case InputEntry::Verb::Press:
            case InputEntry::Verb::Release:
                out += coordinates(entry.a, entry.b) +
                       QStringLiteral(" %1 %2 %3").arg(entry.c).arg(entry.d).arg(entry.e);
                break;
            case InputEntry::Verb::Wheel:
                out += coordinates(entry.a, entry.b) + QStringLiteral(" %1").arg(entry.c);
                break;
            case InputEntry::Verb::ScenarioInline:
            case InputEntry::Verb::Reaction:
            case InputEntry::Verb::Bind:
            case InputEntry::Verb::Event:
            case InputEntry::Verb::Zone:
            case InputEntry::Verb::Eval:
            case InputEntry::Verb::Probe:
            case InputEntry::Verb::Type:
            case InputEntry::Verb::Chat:
                out += QStringLiteral(" %1").arg(escaped(entry.text));
                break;
            case InputEntry::Verb::Target:
            case InputEntry::Verb::Combat:
            case InputEntry::Verb::Health:
            case InputEntry::Verb::Mana:
            case InputEntry::Verb::Rage:
            case InputEntry::Verb::PvPFlag:
            case InputEntry::Verb::EditKey:
            case InputEntry::Verb::Key:
                out += QStringLiteral(" %1").arg(entry.c);
                break;
            case InputEntry::Verb::KeyStroke:
                out += QStringLiteral(" %1 %2").arg(entry.c).arg(escaped(entry.text));
                break;
            case InputEntry::Verb::Poke:
                // The name last: it is text and may hold spaces.
                out += QStringLiteral(" %1 %2 %3").arg(entry.c).arg(entry.d).arg(escaped(entry.text));
                break;
        }
        out += u'\n';
    }
    return out.toUtf8();
}

std::expected<InputJournal, QString> InputJournal::fromText(const QByteArray& text) {
    if (!text.isValidUtf8())
        return std::unexpected(QStringLiteral("journal contains invalid UTF-8"));
    QString all = QString::fromUtf8(text);
    all.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QStringList lines = all.split(u'\n');
    const QString magic = lines.value(0).trimmed();
    const bool version4 = magic == QLatin1StringView(kMagicV4);
    const bool version3 = version4 || magic == QLatin1StringView(kMagicV3);
    if (magic != QLatin1StringView(kMagicV1) && magic != QLatin1StringView(kMagicV2) &&
        !version3)
        return std::unexpected(QStringLiteral("not an emulator journal (bad first line)"));

    InputJournal journal;
    Header header;
    bool policySeen = false;
    for (qsizetype lineNumber = 1; lineNumber < lines.size(); ++lineNumber) {
        const QString& line = lines.at(lineNumber);
        if (line.trimmed().isEmpty() || line.startsWith(u'#'))
            continue;
        const qsizetype firstSpace = line.indexOf(u' ');
        const QString head = firstSpace < 0 ? line : line.left(firstSpace);
        const QString rest = firstSpace < 0 ? QString() : line.mid(firstSpace + 1);

        if (version4 && head == u"lua-encoding") {
            const QStringList parts = rest.split(u' ', Qt::SkipEmptyParts);
            const auto requested = explicitEncoding(parts.value(0));
            const auto actual = explicitEncoding(parts.value(1));
            if (header.luaMode.effective || parts.size() != 2 || !actual ||
                (!requested && parts.front() != u"auto") || (requested && requested != actual))
                return std::unexpected(QStringLiteral("invalid Lua encoding in journal"));
            header.luaMode = {.requested = requested, .effective = actual};
            continue;
        }
        if (version4 && head == u"spell-input-policy") {
            const auto policy = spellPolicyFromName(rest);
            if (!policy || policySeen)
                return std::unexpected(QStringLiteral("invalid spell input policy in journal"));
            header.spellInputPolicy = *policy;
            policySeen = true;
            continue;
        }
        if (head == QLatin1StringView("screen")) {
            const QStringList parts = rest.split(u' ', Qt::SkipEmptyParts);
            if (parts.size() != 2)
                return std::unexpected(
                    QStringLiteral("line %1: screen wants a width and a height").arg(lineNumber + 1));
            bool widthOk = false;
            bool heightOk = false;
            header.screenWidth = parts.at(0).toFloat(&widthOk);
            header.screenHeight = parts.at(1).toFloat(&heightOk);
            if (!widthOk || !heightOk || !std::isfinite(header.screenWidth) ||
                !std::isfinite(header.screenHeight))
                return std::unexpected(
                    QStringLiteral("line %1: screen wants two finite numbers").arg(lineNumber + 1));
            continue;
        }
        if (head == QLatin1StringView("common")) {
            header.commonScriptsDir = unescaped(rest);
            continue;
        }
        if (head == QLatin1StringView("fixture")) {
            header.fixtureJson = unescaped(rest);
            continue;
        }
        if (head == QLatin1StringView("scenario")) {
            header.scenarioJson = unescaped(rest);
            continue;
        }

        if (head == QLatin1StringView("stock-ui")) {
            if (rest.size() != 64 || !std::ranges::all_of(rest, [](QChar digit) {
                    return (digit >= u'0' && digit <= u'9') || (digit >= u'a' && digit <= u'f');
                }))
                return std::unexpected(QStringLiteral("invalid client UI fingerprint in journal"));
            header.stockUiFingerprint = rest;
            continue;
        }

        // Everything else is an entry, and it starts with a timestamp.
        bool ok = false;
        const std::int64_t atMs = head.toLongLong(&ok);
        if (!ok)
            return std::unexpected(
                QStringLiteral("line %1: expected a time, got '%2'").arg(lineNumber + 1).arg(head));
        if (atMs < 0)
            return std::unexpected(QStringLiteral("line %1: time runs backwards").arg(lineNumber + 1));

        const qsizetype verbEnd = rest.indexOf(u' ');
        const QString verbName = verbEnd < 0 ? rest : rest.left(verbEnd);
        const QString args = verbEnd < 0 ? QString() : rest.mid(verbEnd + 1);
        const std::optional<InputEntry::Verb> verb = verbFrom(verbName);
        if (!verb.has_value())
            return std::unexpected(QStringLiteral("line %1: unknown verb '%2'")
                                       .arg(lineNumber + 1)
                                       .arg(verbName));

        InputEntry entry{.atMs = atMs, .verb = *verb};
        const QStringList parts = args.split(u' ', Qt::SkipEmptyParts);
        // An absent argument is its default, as it always was; one that is
        // PRESENT and not a number is remembered and refused below with the
        // line's number -- `step abc` used to read as a step of nothing.
        bool numbersUnderstood = true;
        const auto number = [&parts, &numbersUnderstood](qsizetype index) {
            if (index >= parts.size())
                return 0.0;
            bool parsed = false;
            const double value = parts.at(index).toDouble(&parsed);
            numbersUnderstood = numbersUnderstood && parsed;
            return value;
        };
        const auto integer = [&parts, &numbersUnderstood](qsizetype index) {
            if (index >= parts.size())
                return 0;
            bool parsed = false;
            const int value = parts.at(index).toInt(&parsed);
            numbersUnderstood = numbersUnderstood && parsed;
            return value;
        };
        switch (*verb) {
            case InputEntry::Verb::Step: entry.a = number(0); break;
            case InputEntry::Verb::Cursor:
                entry.a = number(0);
                entry.b = number(1);
                if (version3) {
                    entry.c = integer(2);
                    entry.e = integer(3);
                }
                break;
            case InputEntry::Verb::Resize:
                entry.a = number(0);
                entry.b = number(1);
                break;
            case InputEntry::Verb::CursorOff:
                if (version3)
                    entry.c = integer(0);
                break;
            case InputEntry::Verb::PointerCancel:
            case InputEntry::Verb::Scenario: break;
            case InputEntry::Verb::ScenarioInline: {
                if (!version3)
                    return std::unexpected(QStringLiteral("line %1: scenario-inline requires version 3")
                                               .arg(lineNumber + 1));
                entry.text = unescaped(args);
                const auto script = CombatScript::fromJson(entry.text.toUtf8());
                if (!script)
                    return std::unexpected(QStringLiteral("line %1: invalid scenario-inline: %2")
                                               .arg(lineNumber + 1).arg(script.error()));
                break;
            }
            case InputEntry::Verb::Click:
            case InputEntry::Verb::Press:
            case InputEntry::Verb::Release:
                entry.a = number(0);
                entry.b = number(1);
                entry.c = integer(2);
                entry.d = integer(3);
                if (*verb == InputEntry::Verb::Release && !version3)
                    entry.d = 0;
                entry.e = integer(4);
                break;
            case InputEntry::Verb::Wheel:
                entry.a = number(0);
                entry.b = number(1);
                entry.c = integer(2);
                break;
            case InputEntry::Verb::Reaction:
            case InputEntry::Verb::Bind:
            case InputEntry::Verb::Event:
            case InputEntry::Verb::Zone:
            case InputEntry::Verb::Eval:
            case InputEntry::Verb::Probe:
            case InputEntry::Verb::Type:
            case InputEntry::Verb::Chat:
                entry.text = unescaped(args);
                break;
            case InputEntry::Verb::Target:
            case InputEntry::Verb::Combat:
            case InputEntry::Verb::Health:
            case InputEntry::Verb::Mana:
            case InputEntry::Verb::Rage:
            case InputEntry::Verb::PvPFlag:
            case InputEntry::Verb::EditKey:
            case InputEntry::Verb::Key:
                entry.c = integer(0);
                break;
            case InputEntry::Verb::KeyStroke: {
                const qsizetype split = args.indexOf(u' ');
                entry.c = integer(0);
                entry.text = split < 0 ? QString{} : unescaped(QStringView(args).sliced(split + 1));
                const auto tab = entry.text.indexOf(u'\t');
                if (tab <= 0 || tab > 64 || entry.c < 0 || entry.c > 1)
                    return std::unexpected(QStringLiteral("line %1: invalid keystroke").arg(lineNumber + 1));
                break;
            }
            case InputEntry::Verb::Poke: {
                // Two numbers, then the rest of the line as the name: split
                // on the first two spaces only, because the name may hold more.
                const qsizetype first = args.indexOf(u' ');
                const qsizetype second = first < 0 ? -1 : args.indexOf(u' ', first + 1);
                if (second < 0)
                    return std::unexpected(QStringLiteral("line %1: poke wants a kind, a unit "
                                                          "and a name")
                                               .arg(lineNumber + 1));
                entry.c = args.left(first).toInt();
                entry.d = args.mid(first + 1, second - first - 1).toInt();
                entry.text = unescaped(QStringView(args).sliced(second + 1));
                break;
            }
        }
        // The numbers of a line are untrusted like the rest of the file, and
        // they are bounded here rather than where they are used: `1e999` reads
        // as an infinity, and a step of 1e300 ms has no integer to become.
        if (!numbersUnderstood)
            return std::unexpected(
                QStringLiteral("line %1: '%2' is not all numbers").arg(lineNumber + 1).arg(args));
        // Persisted mouse codes: left 0, right 1, middle 2.
        constexpr int lastButton = 2;
        if ((*verb == InputEntry::Verb::Click || *verb == InputEntry::Verb::Press ||
             *verb == InputEntry::Verb::Release) &&
            (entry.c < 0 || entry.c > lastButton))
            return std::unexpected(
                QStringLiteral("line %1: invalid mouse button").arg(lineNumber + 1));
        if ((*verb == InputEntry::Verb::Cursor && (entry.c < 0 || entry.c > 1)) ||
            (*verb == InputEntry::Verb::Release && (entry.d < 0 || entry.d > 1)))
            return std::unexpected(
                QStringLiteral("line %1: outside flag must be 0 or 1").arg(lineNumber + 1));
        if (*verb == InputEntry::Verb::CursorOff && (entry.c < 0 || entry.c > 1))
            return std::unexpected(
                QStringLiteral("line %1: invalid cursor-off mode").arg(lineNumber + 1));
        if (!std::isfinite(entry.a) || !std::isfinite(entry.b))
            return std::unexpected(
                QStringLiteral("line %1: a number that is not finite").arg(lineNumber + 1));
        if (*verb == InputEntry::Verb::Step &&
            (entry.a < 0.0 || entry.a > static_cast<double>(kMaxJournalStepMs)))
            return std::unexpected(QStringLiteral("line %1: a step of %2 ms (0 to %3 is a step)")
                                       .arg(lineNumber + 1)
                                       .arg(entry.a)
                                       .arg(kMaxJournalStepMs));
        journal.record(entry);
    }
    if (version4 && (!header.luaMode.effective || !policySeen))
        return std::unexpected(
            QStringLiteral("missing Lua encoding or spell input policy in journal"));
    if (header.luaMode.effective == io::LuaEncoding::Cp1251) {
        for (const InputEntry& entry : journal.entries()) {
            if (entry.verb == InputEntry::Verb::Eval && !io::encodeCp1251(entry.text))
                return std::unexpected(
                    QStringLiteral("journal eval contains characters outside Windows-1251"));
        }
    }
    journal.setHeader(std::move(header));
    return journal;
}

} // namespace aoui::emu
