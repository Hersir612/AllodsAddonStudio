#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <functional>
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QString>
#include <QStringList>
#include <QTextStream>

#include "cli/common.h"
#include "cli/modes.h"
#include "emu/api_conformance.h"
#include "emu/api_coverage.h"
#include "emu/api_names_gen.h"
#include "emu/api_stubs.h"
#include "emu/esc_sequence.h"
#include "emu/lint_std.h"
#include "io/api_docs.h"
#include "io/luacats_stubs.h"

namespace aoui::cli {

namespace {

constexpr std::array kCoverageFlags{FlagSpec{.name = QLatin1StringView("--api-coverage")},
                                    FlagSpec{.name = QLatin1StringView("--json")},
                                    FlagSpec{.name = QLatin1StringView("--floor")},
                                    FlagSpec{.name = QLatin1StringView("--shapes")},
                                    FlagSpec{.name = QLatin1StringView("--constant"),
                                             .value = FlagValue::Optional},
                                    FlagSpec{.name = QLatin1StringView("--placeholders"),
                                             .value = FlagValue::Optional},
                                    FlagSpec{.name = QLatin1StringView("--missing"), .value = FlagValue::Optional}};

constexpr std::array kLintStdFlags{FlagSpec{.name = QLatin1StringView("--lint-std")}};

constexpr std::array kApiNamesFlags{FlagSpec{.name = QLatin1StringView("--api-names")}};

constexpr std::array kApiStubsFlags{FlagSpec{.name = QLatin1StringView("--api-stubs")},
                                    FlagSpec{.name = QLatin1StringView("--report")}};

} // namespace

using namespace Qt::StringLiterals;

int apiConformanceCli(const QStringList& args) {
    constexpr std::array flags{
        FlagSpec{.name = QLatin1StringView("--api-conformance")},
        FlagSpec{.name = QLatin1StringView("--json")},
        FlagSpec{.name = QLatin1StringView("--card"), .value = FlagValue::Required},
        FlagSpec{.name = QLatin1StringView("--subsystem"), .value = FlagValue::Required}};
    QTextStream out(stdout);
    if (!refuseUnknownFlags(args, flags, out))
        return 2;
    const auto filters = repeatedOption(args, QStringLiteral("--subsystem"));
    const auto selected = repeatedOption(args, QStringLiteral("--card"));
    emu::ensureEmuResources();
    QFile file(QStringLiteral(":/emu/api_conformance.json"));
    if (!file.open(QIODevice::ReadOnly))
        return 2;
    const auto bytes = file.readAll();
    const auto registry = QJsonDocument::fromJson(bytes).object();
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const auto cases = registry.value("cases"_L1).toObject();
    const auto cards = registry.value("cards"_L1).toArray();
    const auto coverage = emu::measureCoverage();
    if (!coverage || cards.empty() || cases.empty())
        return 2;
    QHash<QString, QString> bindings;
    for (const auto* entries : {&coverage->functions, &coverage->methods})
        for (const auto& entry : *entries)
            bindings.insert(entry.qualified, entry.state == emu::ApiState::Real
                                                 ? QStringLiteral("real")
                                             : entry.state == emu::ApiState::Placeholder
                                                 ? QStringLiteral("placeholder")
                                                 : QStringLiteral("stub"));

    QJsonArray rows;
    QJsonObject totals;
    QHash<QString, QString> results;
    QJsonObject checks;
    for (const auto& value : cards) {
        auto row = value.toObject();
        if (!filters.empty() && !filters.contains(row.value("subsystem"_L1).toString()) &&
            !filters.contains(row.value("path"_L1).toString().section(u'/', 0, 0)))
            continue;
        const QString symbol = row.value("symbol"_L1).toString();
        if (!selected.empty() && !selected.contains(symbol) &&
            !selected.contains(row.value("path"_L1).toString()))
            continue;
        if (bindings.contains(symbol))
            row.insert("binding"_L1, bindings.value(symbol));
        QJsonArray errors;
        auto tests = row.value("tests"_L1).toArray();
        const auto delivery = row.value("delivery"_L1).toString();
        if (!delivery.isEmpty())
            tests.append(delivery);
        for (const auto& test : tests) {
            const QString key = test.toString();
            if (!results.contains(key)) {
                const auto spec = cases.value(key).toObject();
                const auto source = spec.value("lua"_L1).toString().toUtf8();
                if (source.isEmpty())
                    return 2;
                const auto checked = emu::checkApiContract(source, key, spec);
                results.insert(key, checked ? QString{} : checked.error());
                auto detail = spec;
                detail.remove("lua"_L1);
                detail.insert("passed"_L1, checked.has_value());
                checks.insert(key, detail);
            }
            if (key == delivery)
                row.insert("deliveryPassed"_L1, results.value(key).isEmpty());
            if (!results.value(key).isEmpty())
                errors.append(key + QStringLiteral(": ") + results.value(key));
        }
        QString status = row.value("status"_L1).toString();
        if (!errors.empty()) {
            status = QStringLiteral("failed");
            row.insert("errors"_L1, errors);
        } else if (!tests.empty() && status == u"pending") {
            status = QStringLiteral("passed");
        }
        row.insert("status"_L1, status);
        totals.insert(status, totals.value(status).toInt() + 1);
        rows.append(row);
    }
    if (rows.empty())
        return 2;
    const QJsonObject report{{"registrySha256"_L1, QString::fromLatin1(digest)},
                             {"revision"_L1, registry.value("revision"_L1)},
                             {"errata"_L1, registry.value("errata"_L1)},
                             {"cases"_L1, checks},
                             {"cards"_L1, rows},
                             {"totals"_L1, totals},
                             {"checks"_L1, results.size()}};
    if (args.contains(QStringLiteral("--json"))) {
        out << QJsonDocument(report).toJson();
    } else {
        for (const auto& value : rows) {
            const auto row = value.toObject();
            if (!selected.empty()) {
                out << row.value("path"_L1).toString() << " " << row.value("status"_L1).toString()
                    << " " << row.value("reason"_L1).toString() << "\n";
            }
            for (const auto& error : row.value("errors"_L1).toArray())
                out << row.value("path"_L1).toString() << " " << error.toString() << "\n";
        }
        out << registry.value("revision"_L1).toString() << "  " << rows.size() << " cards, "
            << results.size() << " checks\n"
            << QJsonDocument(totals).toJson(QJsonDocument::Compact) << "\n";
    }
    return totals.value("failed"_L1).toInt() == 0 ? 0 : 1;
}

// --api-coverage: how much of the documented API this build really answers.
//
// A command of its own rather than a field of a run report, because it measures
// the EMULATOR, not an addon: it installs the whole environment over a synthetic
// graph and reads back what stands behind every documented name. --floor prints
// the answer as the ratchet table tests/test_emu_coverage.cpp includes.
int apiCoverageCli(const QStringList& args) {
    QTextStream out(stdout);
    if (!refuseUnknownFlags(args, kCoverageFlags, out))
        return 2;
    const bool json = args.contains(QStringLiteral("--json"));
    const bool floor = args.contains(QStringLiteral("--floor"));

    // --constant first, because it measures something else entirely and would
    // otherwise pay for a full coverage walk it never reads. With --floor it
    // prints the ratchet table tests/test_emu_coverage.cpp includes.
    if (const qsizetype at = args.indexOf(QStringLiteral("--constant")); at >= 0) {
        const QString prefix =
            at + 1 < args.size() && !args.at(at + 1).startsWith(QLatin1Char('-'))
                ? args.at(at + 1)
                : QString();
        const std::expected<aoui::emu::ConstantAudit, QString> audit = aoui::emu::auditConstants();
        if (!audit.has_value()) {
            out << "could not audit: " << audit.error() << "\n";
            return 2;
        }
        if (!audit->twoSubjects) {
            out << "the probe world holds no second creature to ask about: nothing was measured\n";
            return 2;
        }
        if (!audit->worldHeldStill) {
            out << "the world moved while it was being asked: something called was a writer, and "
                   "the answers before it and after it are about different worlds\n";
            return 2;
        }
        if (floor) {
            out << "// Generated by --api-coverage --constant --floor. "
                   "See test_emu_coverage.cpp.\n";
            for (const aoui::emu::ConstantFinding& finding : audit->findings)
                out << "QStringLiteral(\"" << finding.qualified << "\"),\n";
            return 0;
        }
        int shown = 0;
        for (const aoui::emu::ConstantFinding& finding : audit->findings) {
            if (!prefix.isEmpty() && !finding.qualified.startsWith(prefix))
                continue;
            ++shown;
            out << finding.qualified << " answers " << finding.answer
                << " across the sampled objects\n";
        }
        out << "-- " << shown << " of " << audit->checked << " functions asked about "
            << audit->subjects << " objects returned a constant non-nil answer ("
            << audit->notProbed << " could not be asked)\n";
        return 0;
    }

    const std::expected<aoui::emu::ApiCoverage, QString> coverage = aoui::emu::measureCoverage();
    if (!coverage.has_value()) {
        out << "could not measure: " << coverage.error() << "\n";
        return 2;
    }
    using aoui::emu::ApiState;
    const std::map<QString, aoui::emu::ApiTally> libraries = coverage->byLibrary();

    if (floor) {
        out << "// Generated by --api-coverage --floor. See test_emu_coverage.cpp.\n";
        for (const auto& [library, row] : libraries)
            out << "{QStringLiteral(\"" << library << "\"), " << row.real << "},\n";
        return 0;
    }
    if (args.contains(QStringLiteral("--shapes"))) {
        const std::expected<aoui::emu::ShapeAudit, QString> audit = aoui::emu::auditShapes();
        if (!audit.has_value()) {
            out << "could not audit: " << audit.error() << "\n";
            return 2;
        }
        for (const aoui::emu::ShapeFinding& finding : audit->findings)
            out << finding.qualified << " does not answer: " << finding.missing.join(", ")
                << "\n";
        out << "-- " << audit->findings.size() << " of " << audit->checked
            << " checked functions drop a documented field (" << audit->skipped
            << " need an argument or answer nil, " << audit->notReal
            << " are not implemented yet)\n";
        return 0;
    }
    // --placeholders [prefix]: the OTHER work list. Once nothing is left on the
    // wall, "what is not modelled yet" stops being the stub count and becomes
    // this one -- every name that is installed but deliberately answers nothing.
    if (const qsizetype at = args.indexOf(QStringLiteral("--placeholders")); at >= 0) {
        const QString prefix =
            at + 1 < args.size() && !args.at(at + 1).startsWith(QLatin1Char('-'))
                ? args.at(at + 1)
                : QString();
        int shown = 0;
        for (const aoui::emu::ApiEntry& entry : coverage->functions) {
            if (entry.state != ApiState::Placeholder)
                continue;
            if (!prefix.isEmpty() && !entry.qualified.startsWith(prefix))
                continue;
            out << entry.qualified << "\n";
            ++shown;
        }
        out << "-- " << shown << " installed but deliberately empty\n";
        return 0;
    }
    // --missing [prefix]: the work list. Every documented name still answered by
    // the wall, optionally narrowed to one library or one widget class, so a
    // phase can see exactly what it has left rather than diffing two tables.
    if (const qsizetype at = args.indexOf(QStringLiteral("--missing")); at >= 0) {
        const QString prefix =
            at + 1 < args.size() && !args.at(at + 1).startsWith(QLatin1Char('-'))
                ? args.at(at + 1)
                : QString();
        int shown = 0;
        for (const std::vector<aoui::emu::ApiEntry>* list :
             {&coverage->functions, &coverage->methods})
            for (const aoui::emu::ApiEntry& entry : *list) {
                if (entry.state != ApiState::Stub)
                    continue;
                if (!prefix.isEmpty() && !entry.qualified.startsWith(prefix))
                    continue;
                out << entry.qualified << "\n";
                ++shown;
            }
        out << "-- " << shown << " still answered by the wall\n";
        return 0;
    }
    if (json) {
        out << QString::fromUtf8(
            QJsonDocument(coverage->toJson()).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << QStringLiteral("%1 %2 %3 %4 %5\n")
               .arg(QStringLiteral("library"), -24)
               .arg(QStringLiteral("real"), 6)
               .arg(QStringLiteral("empty"), 6)
               .arg(QStringLiteral("stub"), 6)
               .arg(QStringLiteral("documented"), 11);
    for (const auto& [library, row] : libraries)
        out << QStringLiteral("%1 %2 %3 %4 %5\n")
                   .arg(library, -24)
                   .arg(row.real, 6)
                   .arg(row.placeholder, 6)
                   .arg(row.stub, 6)
                   .arg(row.documented(), 11);

    const int real = coverage->count(ApiState::Real);
    const int documented = static_cast<int>(coverage->functions.size());
    const int undocumented = aoui::emu::ApiNames::builtin().undocumentedFunctions;
    out << "\nfunctions: " << real << " real, " << coverage->count(ApiState::Placeholder)
        << " empty by design, " << coverage->count(ApiState::Stub) << " stubbed, of "
        << documented << " ("
        << QString::number(documented > 0 ? 100.0 * real / documented : 0.0, 'f', 1) << "%)\n";
    // Said out loud rather than folded into the total: the milestone's target is
    // the documented surface, and a denominator that grew silently would make
    // progress against it unreadable.
    if (undocumented > 0)
        out << "           (" << documented - undocumented << " documented + " << undocumented
            << " undocumented-but-real, see resources/emu/api_names_extra.txt)\n";
    out << "methods:   " << coverage->methodCount(ApiState::Real) << " real, "
        << coverage->methodCount(ApiState::Stub) << " stubbed, of "
        << coverage->methods.size() << " measured\n";
    if (!coverage->unmeasuredClasses.empty())
        out << "not measured (no instance to ask): " << coverage->unmeasuredClasses.join(", ")
            << "\n";
    return 0;
}

// --api-names [<out.txt>]: the emulator's API name list (emu/api_names_gen.h),
// the file resources/emu/api_names.txt is. Regenerated by hand when the docs
// change, and held to the committed file by test_lint_std.
int apiNamesCli(const QStringList& args) {
    QTextStream out(stdout);
    if (!refuseUnknownFlags(args, kApiNamesFlags, out))
        return 2;
    const aoui::io::ApiDocs& docs = aoui::io::ApiDocs::instance();
    if (!docs.loaded()) {
        out << "the embedded API docs did not load: there is nothing to list\n";
        return 2;
    }
    return writeGenerated(out, args.value(2), aoui::emu::renderApiNames(docs.symbols()));
}

// --lint-std [<out.lua>]: the client's global surface as a luacheck std.
//
// A command of its own for the same reason as --api-coverage: it describes the
// EMULATOR's environment, not an addon -- plus the enum constants its API list
// misses (emu/lint_std.h). Without a path the std goes to stdout; with one it
// replaces that file whole or not at all, so a run that fails halfway cannot
// leave the lint gate reading half a list.
int lintStdCli(const QStringList& args) {
    QTextStream out(stdout);
    if (!refuseUnknownFlags(args, kLintStdFlags, out))
        return 2;
    const std::expected<aoui::emu::GlobalSurface, QString> surface = aoui::emu::readGlobalSurface();
    if (!surface.has_value()) {
        out << "could not read the surface: " << surface.error() << "\n";
        return 2;
    }
    // Refused rather than written without them: a std missing the documented
    // constants would turn every use of one into a lint failure in every addon.
    const aoui::io::ApiDocs& docs = aoui::io::ApiDocs::instance();
    if (!docs.loaded()) {
        out << "the embedded API docs did not load: the enum constants cannot be listed\n";
        return 2;
    }
    const std::vector<std::string> constants = aoui::emu::documentedEnumConstants(docs.symbols());
    return writeGenerated(out, args.value(2), aoui::emu::renderLuacheckStd(*surface, constants));
}

namespace {

// What --api-stubs --report prints: the numbers a regenerated stub library is
// judged by, the parameters it leaves untyped, and the card spellings it
// could not read.
void printStubReport(QTextStream& out, const aoui::io::StubReport& report) {
    constexpr std::size_t kShownSpellings = 25;
    out << "functions: " << report.libraryFunctions << " in libraries, " << report.methods
        << " methods, " << report.globals << " global, " << report.runtimeOnly
        << " answered by the client with no card\n"
        << "parameters: " << report.parameters << ", " << report.untypedParameters.size()
        << " of them untyped (any)\n";
    for (const QString& parameter : report.untypedParameters)
        out << "  " << parameter << "\n";
    out << "arity from the title (no declaration, or one that lost documented parameters): "
        << report.arityFromTitle << "\n"
        << "result classes: " << report.resultClasses << ", record types: " << report.recordTypes
        << ", events: " << report.events << ", text enums: " << report.textEnums
        << ", constants: " << report.constants << "\n";
    if (!report.droppedCards.isEmpty())
        out << "left out (not a member the client answers): " << report.droppedCards.join(", ")
            << "\n";
    if (!report.unreadCards.isEmpty())
        out << "unread cards: " << report.unreadCards.join(", ") << "\n";
    std::vector<std::pair<QString, int>> spellings(report.unreadTypes.begin(),
                                                   report.unreadTypes.end());
    std::ranges::stable_sort(spellings, std::ranges::greater{}, &std::pair<QString, int>::second);
    out << "type spellings read as unknown: " << spellings.size() << "\n";
    for (const auto& [spelling, count] : spellings | std::views::take(kShownSpellings))
        out << "  " << count << "  " << spelling << "\n";
}

} // namespace

// --api-stubs [<out.lua>] [--report]: the API as LuaCATS stubs.
//
// The editor embeds the result as resources/apidocs/allods_api.lua and the
// addons' lint gate vendors it. Cards come from the embedded docs; what the
// running client answers comes from the emulator, so that a card about a
// handler (common.OnEvent) is left out and a real function no card documents
// still has a stub. Written whole or not at all, like --lint-std.
int apiStubsCli(const QStringList& args) {
    QTextStream out(stdout);
    if (!refuseUnknownFlags(args, kApiStubsFlags, out))
        return 2;
    const aoui::io::ApiDocs& docs = aoui::io::ApiDocs::instance();
    if (!docs.loaded()) {
        out << "the embedded API docs did not load\n";
        return 2;
    }
    const std::expected<aoui::emu::GlobalSurface, QString> surface = aoui::emu::readGlobalSurface();
    if (!surface.has_value()) {
        out << "could not read the surface: " << surface.error() << "\n";
        return 2;
    }

    aoui::io::StubSources sources;
    sources.cards = docs.symbols();
    for (const aoui::emu::GlobalSurface::Library& library : surface->libraries) {
        QStringList members;
        for (const std::string& member : library.members)
            members.append(QString::fromStdString(member));
        sources.runtimeLibraries.emplace_back(QString::fromStdString(library.name),
                                              std::move(members));
    }
    for (const std::string& constant : aoui::emu::ApiNames::builtin().constants)
        sources.constants.append(QString::fromStdString(constant));
    for (const std::string& constant : aoui::emu::documentedEnumConstants(docs.symbols()))
        sources.constants.append(QString::fromStdString(constant));
    for (const std::string& event : aoui::emu::ApiNames::builtin().events)
        sources.events.append(QString::fromStdString(event));
    for (const std::string_view event : aoui::emu::kEscSequenceEvents)
        sources.events.append(QString::fromUtf8(event));
    sources.widgetPages = docs.pagesByFile();
    const aoui::io::Stubs stubs = aoui::io::renderLuaCatsStubs(sources);

    QString path;
    for (qsizetype at = 2; at < args.size(); ++at)
        if (!args.at(at).startsWith(QLatin1String("--"))) {
            path = args.at(at);
            break;
        }
    if (const int written = writeGenerated(out, path, stubs.text); written != 0)
        return written;
    if (args.contains(QStringLiteral("--report"))) {
        // On stderr: with no path, stdout is the stub file itself.
        QTextStream err(stderr);
        printStubReport(err, stubs.report);
    }
    return 0;
}

} // namespace aoui::cli
