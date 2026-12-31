#pragma once

#include <algorithm>
#include <vector>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

// The corpus, held to its own last answer.
//
// A run report is a function of its inputs (run_report.h says so, and two ctest
// gates hold it to that), which makes a whole corpus of published addons usable
// as an oracle: record what thirty-two real addons did, and any later change
// that alters one of them has to say which and why. Without this the corpus was
// something a person ran by hand and eyeballed, so a regression in an addon
// nobody was thinking about that day went unnoticed until the next milestone.
//
// What this is NOT: a claim that the numbers are RIGHT. They are what this
// build does. A baseline is re-recorded deliberately, in a commit that says
// what moved -- which is the whole value of it being a file.
namespace aoui::emu {

// One field of one addon that no longer answers the way the baseline says.
struct BaselineDiff {
    QString addon;
    QString field;
    QString was;
    QString now;
};

// The two machine-specific roots a report's text can carry: where the corpus
// was unpacked, and where the client's SampleCommon scripts live. Named fields
// rather than two adjacent QStrings, so a call site cannot swap them silently.
struct MaskedRoots {
    QString corpus;
    QString common;
};

namespace detail {

// Absolute paths are a property of the machine, not of the run. The corpus root
// is spelled `<corpus>` and the common-scripts root `<common>`, so a baseline
// recorded here is readable anywhere. The second one is not hypothetical: an
// error raised inside a common script names that script in its message, and a
// fragment of this machine's SampleCommon path sat in the committed baseline.
inline constexpr QLatin1StringView kCorpusPlaceholder{"<corpus>"};
inline constexpr QLatin1StringView kCommonPlaceholder{"<common>"};

inline void hideRoot(QJsonValue& value, const QString& root, QLatin1StringView placeholder) {
    if (value.isString()) {
        QString text = value.toString();
        if (text.contains(root))
            value = QJsonValue(text.replace(root, QString(placeholder)));
        return;
    }
    if (value.isObject()) {
        QJsonObject object = value.toObject();
        for (const QString& key : object.keys()) {
            QJsonValue inner = object.value(key);
            hideRoot(inner, root, placeholder);
            object.insert(key, inner);
        }
        value = object;
        return;
    }
    if (value.isArray()) {
        QJsonArray array = value.toArray();
        for (qsizetype at = 0; at < array.size(); ++at) {
            QJsonValue inner = array.at(at);
            hideRoot(inner, root, placeholder);
            array.replace(at, inner);
        }
        value = array;
    }
}

// A value as one short line, for a difference a person has to read. Arrays and
// objects are compact JSON; anything long is cut, because the point of the line
// is WHICH field moved, and the run itself says the rest.
[[nodiscard]] inline QString oneLine(const QJsonValue& value) {
    constexpr qsizetype kRoom = 160;
    QString text = value.isString()
                       ? value.toString()
                       : QString::fromUtf8(QJsonDocument::fromVariant(value.toVariant())
                                               .toJson(QJsonDocument::Compact));
    if (text.isEmpty() && !value.isString()) // scalars: QJsonDocument only wraps containers
        text = value.toVariant().toString();
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return text.size() <= kRoom ? text : text.left(kRoom) + QStringLiteral("…");
}

} // namespace detail

// Every report with its machine-specific paths spelled `<corpus>` / `<common>`.
[[nodiscard]] inline QJsonArray withoutRoot(const QJsonArray& reports, const MaskedRoots& roots) {
    QJsonValue value{reports};
    if (!roots.corpus.isEmpty())
        detail::hideRoot(value, roots.corpus, detail::kCorpusPlaceholder);
    if (!roots.common.isEmpty())
        detail::hideRoot(value, roots.common, detail::kCommonPlaceholder);
    return value.toArray();
}

// The file: the reports, plus the fields that are known NOT to be a function of
// their inputs and why. Today that is one field of one addon -- ModernUI's
// dndRegistrations wanders because LuaJIT hashes userdata by address -- and
// naming it here is what keeps the rest of the corpus usable as a gate instead
// of the whole thing being written off as flaky.
[[nodiscard]] inline QJsonObject makeBaseline(const QJsonArray& reports, const MaskedRoots& roots,
                                              const QJsonObject& unstable,
                                              const QJsonObject& unstableWhy = {}) {
    return QJsonObject{
        {QStringLiteral("_comment"),
         QStringLiteral("What this build's corpus run answers. Re-record with --write-baseline, "
                        "in a commit that says what moved and why.")},
        {QStringLiteral("_unstable"), unstable},
        // The reason, carried alongside the list rather than in a commit
        // message: re-recording must not be able to drop the argument for why a
        // field is allowed to wander, or the next re-record would have to
        // rediscover it.
        {QStringLiteral("_unstableWhy"), unstableWhy},
        {QStringLiteral("reports"), withoutRoot(reports, roots)}};
}

// The judgement a re-record carries over: which fields wander, and why.
struct UnstableFields {
    QJsonObject fields; // addon -> [field, ...]
    QJsonObject why;    // "addon.field" -> the argument
};

// Where a re-record takes that judgement from: the file it overwrites, and --
// when that one names nothing -- the baseline the same command line pointed
// --baseline at. The second source exists because the first alone lost the
// list once: a baseline recorded to a fresh path and copied over the old file
// arrived with nothing carried, and the gate went red on the one field the list
// was there to excuse.
[[nodiscard]] inline UnstableFields carriedUnstable(const QJsonObject& overwritten,
                                                    const QJsonObject& comparedAgainst) {
    const auto from = [](const QJsonObject& baseline) {
        return UnstableFields{.fields = baseline.value(QStringLiteral("_unstable")).toObject(),
                              .why = baseline.value(QStringLiteral("_unstableWhy")).toObject()};
    };
    if (UnstableFields own = from(overwritten); !own.fields.isEmpty())
        return own;
    return from(comparedAgainst);
}

// The list as "addon.field" names, sorted -- what a re-record prints, so a list
// that came out empty is something a person sees rather than something a later
// red gate has to reveal.
[[nodiscard]] inline QStringList unstableNames(const QJsonObject& unstable) {
    QStringList names;
    for (auto addon = unstable.begin(); addon != unstable.end(); ++addon) {
        const QJsonArray fields = addon.value().toArray();
        for (const auto& field : fields)
            names.push_back(addon.key() + QLatin1Char('.') + field.toString());
    }
    names.sort();
    return names;
}

// What changed. An empty answer is the gate passing.
//
// Addons are matched BY NAME, not by position: a corpus that grew an addon must
// report exactly that, rather than every field of every report after it.
[[nodiscard]] inline std::vector<BaselineDiff> compareToBaseline(const QJsonArray& reports,
                                                                 const MaskedRoots& roots,
                                                                 const QJsonObject& baseline) {
    const QJsonArray now = withoutRoot(reports, roots);
    const QJsonArray then = baseline.value(QStringLiteral("reports")).toArray();
    const QJsonObject unstable = baseline.value(QStringLiteral("_unstable")).toObject();
    std::vector<BaselineDiff> diffs;

    const auto find = [](const QJsonArray& where, const QString& addon) -> QJsonObject {
        for (const auto& entry : where)
            if (entry.toObject().value(QStringLiteral("addon")).toString() == addon)
                return entry.toObject();
        return {};
    };
    const auto names = [](const QJsonArray& where) {
        std::vector<QString> out;
        for (const auto& entry : where)
            out.push_back(entry.toObject().value(QStringLiteral("addon")).toString());
        return out;
    };
    const std::vector<QString> nowNames = names(now);
    const std::vector<QString> thenNames = names(then);

    for (const QString& gone : thenNames)
        if (!std::ranges::contains(nowNames, gone))
            diffs.push_back(BaselineDiff{.addon = gone,
                                         .field = QStringLiteral("(the whole addon)"),
                                         .was = QStringLiteral("in the baseline"),
                                         .now = QStringLiteral("not in the run")});
    for (const QString& fresh : nowNames)
        if (!std::ranges::contains(thenNames, fresh))
            diffs.push_back(BaselineDiff{.addon = fresh,
                                         .field = QStringLiteral("(the whole addon)"),
                                         .was = QStringLiteral("not in the baseline"),
                                         .now = QStringLiteral("in the run")});

    for (const QString& addon : nowNames) {
        const QJsonObject fresh = find(now, addon);
        const QJsonObject old = find(then, addon);
        if (old.isEmpty())
            continue;
        const QJsonArray skip = unstable.value(addon).toArray();
        const auto unstableHere = [&skip](const QString& field) {
            return std::ranges::any_of(
                skip, [&field](const QJsonValue& name) { return name.toString() == field; });
        };
        QStringList fields = fresh.keys();
        for (const QString& field : old.keys())
            if (!fields.contains(field))
                fields.push_back(field);
        fields.sort();
        for (const QString& field : std::as_const(fields)) {
            // Older baselines predate the run settings. Once recorded, the
            // settings participate in comparisons like every other field.
            if (!old.contains(field) && (field == u"luaEncoding" || field == u"spellInputPolicy"))
                continue;
            if (unstableHere(field))
                continue;
            const QJsonValue a = old.value(field);
            const QJsonValue b = fresh.value(field);
            if (a == b)
                continue;
            // One level down for the nested blocks, so "exercise changed" says
            // WHICH of its nine numbers changed.
            if (a.isObject() && b.isObject()) {
                const QJsonObject inner = a.toObject();
                const QJsonObject outer = b.toObject();
                QStringList keys = outer.keys();
                for (const QString& key : inner.keys())
                    if (!keys.contains(key))
                        keys.push_back(key);
                keys.sort();
                for (const QString& key : std::as_const(keys))
                    if (inner.value(key) != outer.value(key))
                        diffs.push_back(BaselineDiff{.addon = addon,
                                                     .field = field + QLatin1Char('.') + key,
                                                     .was = detail::oneLine(inner.value(key)),
                                                     .now = detail::oneLine(outer.value(key))});
                continue;
            }
            diffs.push_back(BaselineDiff{.addon = addon,
                                         .field = field,
                                         .was = detail::oneLine(a),
                                         .now = detail::oneLine(b)});
        }
    }
    return diffs;
}

} // namespace aoui::emu
