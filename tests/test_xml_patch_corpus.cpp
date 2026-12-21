// The save that keeps the author's text, against every XDB of the addon
// corpus: thousands of files nobody wrote with this code in mind -- CRLF and
// LF, tabs and spaces, several fields on a line, commented-out fields, tags
// the model has no field for.
//
// First nothing is written: each file is read, its object is changed in memory the
// ways an editor changes one (a value, an Item gone, two Items swapped), and
// the text a save would write is checked against what it promises:
//   - the file's own text comes back when nothing changed;
//   - a changed object keeps the author's text, never the rewrite;
//   - no comment is lost;
//   - a value changed on one line of the serializer's text changes one line
//     of the file, or adds one.
// Then the same promise is held to a real save, on a copy of each addon (the
// corpus itself is never written to).
// The corpus is a directory of the developer's machine, named by CMake
// (AOUI_EMU_CORPUS_DIR); without it the suite is skipped, not passed.

#include <algorithm>
#include <any>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QFile>
#include <QIODevice>
#include <QList>
#include <QString>
#include <QTemporaryDir>

#include "base/fs_util.h"
#include "io/project.h"
#include "io/save_result.h"
#include "io/xml_cst.h"
#include "io/xml_patch.h"
#include "model/xdb_object.h"
#include "model/inspect.h"

using namespace aoui;
namespace fs = std::filesystem;

namespace {

// ctest's "skipped" (SKIP_RETURN_CODE in CMakeLists.txt).
constexpr int kSkipped = 77;

struct Tally {
    int files = 0;
    int notParsed = 0;      // xmlcst refuses the file
    int notLoaded = 0;      // the loader does
    int readingDiffers = 0; // read as a text != read as a file
    int unchangedTouched = 0;
    int changes = 0; // changed objects asked to keep their text
    int kept = 0;
    int listsRespelled = 0;
    int commentsLost = 0;
    int oneLineBroken = 0; // a one-line change that changed more of the file
    int revertFailed = 0;
    int damagedPlans = 0;    // plans with one splice left out, tried on the check
    int damagedAccepted = 0; // ...and taken for the target: the check is blind
    // The same through a real save, on a copy of each addon.
    int savedChanged = 0;   // objects changed and saved
    int savedPatched = 0;   // ...whose file kept its author's text
    int savedRepaired = 0;  // ...written whole because the file needed repair to be read
    int savedRewritten = 0; // ...written whole for any other reason
    int savedErrors = 0;
    int bystandersTouched = 0; // files of unchanged objects that a save changed
    int savedCommentsLost = 0;
    std::map<std::string_view, int> refusals;
    std::vector<std::string> examples;

    void example(std::string_view what, const fs::path& file) {
        constexpr std::size_t kMaxExamples = 40;
        if (examples.size() < kMaxExamples)
            examples.push_back(std::string{what} + ": " + io::pathToUtf8(file));
    }
};

std::string_view nameOf(const io::NotKept& refusal) {
    switch (refusal.why) {
    case io::KeepRefusal::BaseNotRead:
        return "base not read";
    case io::KeepRefusal::Unverified:
        return "unverified";
    case io::KeepRefusal::NoPlan:
        break;
    }
    switch (refusal.plan.value_or(io::PatchRefusal::Conflict)) {
    case io::PatchRefusal::Encoding:
        return "no plan: encoding";
    case io::PatchRefusal::BaseNotXml:
        return "no plan: base not xml";
    case io::PatchRefusal::TargetNotXml:
        return "no plan: target not xml";
    case io::PatchRefusal::RootDiffers:
        return "no plan: root differs";
    case io::PatchRefusal::Conflict:
        break;
    }
    return "no plan: conflict";
}

QByteArray bytesOf(const fs::path& path) {
    QFile file{io::toQString(path)};
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QList<QByteArray> linesOf(const QByteArray& text) {
    return text.split('\n');
}

// How many lines of two texts with the same number of lines differ; -1 when
// the number of lines is not the same.
qsizetype differingLines(const QByteArray& left, const QByteArray& right) {
    const QList<QByteArray> l = linesOf(left);
    const QList<QByteArray> r = linesOf(right);
    if (l.size() != r.size())
        return -1;
    qsizetype differing = 0;
    for (qsizetype i = 0; i < l.size(); ++i)
        if (l.at(i) != r.at(i))
            ++differing;
    return differing;
}

enum class Comments : std::uint8_t { MustStay, MayGo };

// Whether `longer` is `shorter` with exactly one line put in.
bool oneLineAdded(const QByteArray& shorter, const QByteArray& longer) {
    const QList<QByteArray> s = linesOf(shorter);
    const QList<QByteArray> l = linesOf(longer);
    if (l.size() != s.size() + 1)
        return false;
    qsizetype same = 0;
    while (same < s.size() && s.at(same) == l.at(same))
        ++same;
    return s.sliced(same) == l.sliced(same + 1);
}

using Nodes = std::vector<std::unique_ptr<reflect::PropertyNode>>;

void collect(const Nodes& nodes, std::vector<reflect::PropertyNode*>& leaves,
             std::vector<reflect::PropertyNode*>& vectors) {
    for (const std::unique_ptr<reflect::PropertyNode>& node : nodes) {
        // Not a colour, nor into one: its setters repack the string in one
        // spelling (an empty one becomes white), and there is no way back to
        // the text the file had.
        if (node->color)
            continue;
        if (node->editable && node->setter && !node->refSet)
            leaves.push_back(node.get());
        if (node->vectorRemove && node->vectorSnapshot && node->vectorRestore &&
            !node->children.empty())
            vectors.push_back(node.get());
        collect(node->children, leaves, vectors);
    }
}

// A value the leaf does not hold now.
QString otherValue(const reflect::PropertyNode& leaf) {
    for (const QString& choice : leaf.enumValues)
        if (choice != leaf.value)
            return choice;
    bool isNumber = false;
    const double number = leaf.value.toDouble(&isNumber);
    if (isNumber)
        return QString::number(static_cast<int>(number) + 1);
    return leaf.value + QStringLiteral("x");
}

class Oracle {
public:
    [[nodiscard]] const Tally& tally() const { return tally_; }

    void addon(const fs::path& root) {
        io::Project project{root};
        std::error_code ec;
        for (fs::recursive_directory_iterator it{root,
                                                 fs::directory_options::follow_directory_symlink |
                                                     fs::directory_options::skip_permission_denied,
                                                 ec},
             end;
             !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == ".xdb" && it->is_regular_file(ec))
                file(project, it->path());
        }
    }

    // The promise kept by an actual save: a copy of the addon's XDBs, one
    // value changed in every object that has one, everything saved -- and then
    // the files are looked at. Each changed object's file kept its author's
    // text, no other file changed by a byte, no comment went.
    void addonSaved(const fs::path& root) {
        const QTemporaryDir copy;
        if (!copy.isValid())
            return;
        const fs::path work = io::toPath(copy.path());
        std::error_code ec;
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator it{root,
                                                 fs::directory_options::follow_directory_symlink |
                                                     fs::directory_options::skip_permission_denied,
                                                 ec},
             end;
             !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".xdb" || !it->is_regular_file(ec))
                continue;
            const fs::path rel = fs::relative(it->path(), root, ec);
            fs::create_directories((work / rel).parent_path(), ec);
            if (fs::copy_file(it->path(), work / rel, ec))
                files.push_back(work / rel);
        }

        io::Project project{work, io::LoadedDocuments::Remember};
        std::map<fs::path, QByteArray> before;
        std::vector<model::XdbObject*> changed;
        std::map<fs::path, bool> wasChanged;
        for (const fs::path& path : files) {
            before.emplace(path, bytesOf(path));
            model::XdbObject* const object = project.load(path);
            // Two names of one file (they differ in case only) are one object.
            // ...and an object a save never writes is not part of the promise.
            if (object == nullptr || !object->shouldSave() ||
                std::ranges::contains(changed, object))
                continue;
            const QByteArray asLoaded = project.objectToXml(*object).toUtf8();
            const Nodes nodes = object->propertyNodes();
            std::vector<reflect::PropertyNode*> leaves;
            std::vector<reflect::PropertyNode*> vectors;
            collect(nodes, leaves, vectors);
            if (leaves.empty() || !leaves.front()->setter(otherValue(*leaves.front())))
                continue;
            if (project.objectToXml(*object).toUtf8() == asLoaded)
                continue;
            changed.push_back(object);
            wasChanged[object->fullPath()] = true;
        }
        for (model::XdbObject* const object : changed) {
            const io::SaveResult saved = project.saveTree(*object);
            tally_.savedErrors += saved.errors;
            tally_.savedPatched += saved.patched;
            for (const io::RespelledFile& file : saved.respelled) {
                if (file.why == io::WhyRespelled::NotRead) {
                    ++tally_.savedRepaired;
                } else {
                    ++tally_.savedRewritten;
                    tally_.example("saved whole", io::utf8ToPath(file.path));
                }
            }
        }
        tally_.savedChanged += static_cast<int>(changed.size());
        for (const auto& [path, was] : before) {
            const QByteArray now = bytesOf(path);
            if (!wasChanged.contains(path)) {
                if (now != was) {
                    ++tally_.bystandersTouched;
                    tally_.example("bystander touched", path);
                }
            } else if (io::xmlcst::parse(was).has_value() &&
                       now.count("<!--") != was.count("<!--")) {
                ++tally_.savedCommentsLost;
                tally_.example("comment lost by a save", path);
            }
        }
    }

private:
    void file(io::Project& project, const fs::path& path) {
        ++tally_.files;
        QFile onDisk{io::toQString(path)};
        if (!onDisk.open(QIODevice::ReadOnly))
            return;
        const QByteArray base = onDisk.readAll();
        if (!io::xmlcst::parse(base).has_value()) {
            ++tally_.notParsed;
            tally_.example("not parsed", path);
        }
        model::XdbObject* const object = project.load(path);
        if (object == nullptr) {
            ++tally_.notLoaded;
            return;
        }
        const fs::path directory = object->directory;
        const auto reading = [&project, &directory](const QByteArray& xml) {
            const std::unique_ptr<model::XdbObject> read =
                project.objectFromXml(QString::fromUtf8(xml), directory);
            return read ? std::optional<QByteArray>{project.objectToXml(*read).toUtf8()}
                        : std::nullopt;
        };
        const QByteArray asLoaded = project.objectToXml(*object).toUtf8();
        const std::optional<QByteArray> asRead = reading(base);
        if (!asRead.has_value() || *asRead != asLoaded) {
            // A file the loader read only after repairing its markup is the
            // one honest way here; any other is a reader that disagrees with
            // itself, and the save would then never keep that file's text.
            ++tally_.readingDiffers;
            tally_.example("reading differs", path);
            return;
        }
        const std::expected<io::Kept, io::NotKept> untouched =
            io::keepSpelling(base, asLoaded, reading);
        if (!untouched.has_value() || untouched->text != base) {
            ++tally_.unchangedTouched;
            tally_.example("unchanged but touched", path);
            return;
        }
        mutate(*object, path, base, asLoaded, reading);
    }

    void mutate(model::XdbObject& object, const fs::path& path, const QByteArray& base,
                const QByteArray& asLoaded, io::Reading reading) {
        // One mutation per fresh property tree: a vector edit moves what the
        // tree's closures point at.
        constexpr std::size_t kScalarEdits = 3;
        for (std::size_t edit = 0; edit < kScalarEdits + 2; ++edit) {
            const Nodes nodes = object.propertyNodes();
            std::vector<reflect::PropertyNode*> leaves;
            std::vector<reflect::PropertyNode*> vectors;
            collect(nodes, leaves, vectors);
            std::function<void()> revert;
            // An Item taken out takes the comments inside it along, honestly.
            const Comments comments = edit == kScalarEdits ? Comments::MayGo : Comments::MustStay;
            if (edit < kScalarEdits) {
                if (leaves.empty())
                    continue;
                // The first, the middle and the last editable value.
                reflect::PropertyNode& leaf =
                    *leaves.at(edit * (leaves.size() - 1) / (kScalarEdits - 1));
                const QString old = leaf.optionalLike && leaf.empty ? QString{} : leaf.value;
                if (!leaf.setter(otherValue(leaf)))
                    continue;
                revert = [&leaf, old] { static_cast<void>(leaf.setter(old)); };
            } else {
                const bool swap = edit == kScalarEdits + 1;
                reflect::PropertyNode* list = nullptr;
                for (reflect::PropertyNode* const candidate : vectors)
                    if (candidate->children.size() >= (swap ? 2U : 1U) &&
                        (!swap || candidate->vectorSwap))
                        list = candidate;
                if (list == nullptr)
                    continue;
                const std::any before = list->vectorSnapshot();
                if (swap)
                    list->vectorSwap(0, static_cast<int>(list->children.size()) - 1);
                else
                    list->vectorRemove(static_cast<int>(list->children.size()) / 2);
                revert = [list, before] { list->vectorRestore(before); };
            }
            const QByteArray target = io::Project{object.directory}.objectToXml(object).toUtf8();
            if (target != asLoaded)
                judge(path, base, asLoaded, target, comments, reading);
            revert();
            if (io::Project{object.directory}.objectToXml(object).toUtf8() != asLoaded) {
                ++tally_.revertFailed;
                tally_.example("revert failed", path);
                return; // the object is no longer the file's: leave it be
            }
        }
    }

    void judge(const fs::path& path, const QByteArray& base, const QByteArray& asLoaded,
               const QByteArray& target, Comments comments, io::Reading reading) {
        ++tally_.changes;
        const std::expected<io::Kept, io::NotKept> kept = io::keepSpelling(base, target, reading);
        if (!kept.has_value()) {
            ++tally_.refusals[nameOf(kept.error())];
            tally_.example(nameOf(kept.error()), path);
            return;
        }
        ++tally_.kept;
        if (tally_.kept % kControlEvery == 0)
            control(path, base, asLoaded, target, reading);
        tally_.listsRespelled += kept->listsRespelled;
        if (comments == Comments::MustStay && kept->text.count("<!--") != base.count("<!--")) {
            ++tally_.commentsLost;
            tally_.example("comment lost", path);
        }
        // One line of the file changes -- or one comes in, for a value the
        // file left out because it was the default.
        if (differingLines(asLoaded, target) == 1 && differingLines(base, kept->text) != 1 &&
            !oneLineAdded(base, kept->text)) {
            ++tally_.oneLineBroken;
            tally_.example("one-line change spread", path);
        }
    }

    // The mutation control of the check itself: a plan with any one of its
    // splices left out is a wrong file, and reading it back has to say so.
    void control(const fs::path& path, const QByteArray& base, const QByteArray& asLoaded,
                 const QByteArray& target, io::Reading reading) {
        const std::expected<io::PatchPlan, io::PatchRefusal> plan =
            io::planPatch(base, asLoaded, target);
        if (!plan.has_value())
            return;
        for (std::size_t left = 0; left < plan->splices.size(); ++left) {
            std::vector<io::Splice> damaged = plan->splices;
            damaged.erase(damaged.begin() + static_cast<std::ptrdiff_t>(left));
            ++tally_.damagedPlans;
            if (io::readsLike(io::applySplices(base, damaged), target, reading)) {
                ++tally_.damagedAccepted;
                tally_.example("damaged plan accepted", path);
            }
        }
    }

    static constexpr int kControlEvery = 7;

    Tally tally_;
};

} // namespace

int main() {
    const QByteArray corpus = qgetenv("AOUI_EMU_CORPUS");
    std::error_code ec;
    if (corpus.isEmpty() || !fs::is_directory(io::utf8ToPath(corpus.toStdString()), ec)) {
        std::println("SKIP: set AOUI_EMU_CORPUS to a directory of addons");
        return kSkipped;
    }
    Oracle oracle;
    for (const fs::directory_entry& entry :
         fs::directory_iterator{io::utf8ToPath(corpus.toStdString()), ec}) {
        // The corpus is a directory of links to addons kept elsewhere.
        const fs::path root = fs::canonical(entry.path(), ec);
        if (!ec && fs::is_directory(root, ec)) {
            oracle.addon(root);
            oracle.addonSaved(root);
        }
    }

    const Tally& tally = oracle.tally();
    std::println("files {}  not parsed {}  not loaded {}  reading differs {}", tally.files,
                 tally.notParsed, tally.notLoaded, tally.readingDiffers);
    std::println("unchanged but touched {}", tally.unchangedTouched);
    std::println("changes {}  kept {}  lists respelled {}  comments lost {}  one-line spread {}  "
                 "revert failed {}",
                 tally.changes, tally.kept, tally.listsRespelled, tally.commentsLost,
                 tally.oneLineBroken, tally.revertFailed);
    std::println("damaged plans {}  accepted {}", tally.damagedPlans, tally.damagedAccepted);
    std::println("saved: changed {}  patched {}  whole after repair {}  whole otherwise {}  "
                 "errors {}  bystanders touched {}  comments lost {}",
                 tally.savedChanged, tally.savedPatched, tally.savedRepaired, tally.savedRewritten,
                 tally.savedErrors, tally.bystandersTouched, tally.savedCommentsLost);
    for (const auto& [why, count] : tally.refusals)
        std::println("refused ({}): {}", why, count);
    for (const std::string& example : tally.examples)
        std::println("  {}", example);

    // Everything the save promises, with no allowance: a number above zero
    // here is a file whose author's text a save would have lost.
    const bool sound = tally.files > 0 && tally.changes > 0 && tally.unchangedTouched == 0 &&
                       tally.commentsLost == 0 && tally.oneLineBroken == 0 &&
                       tally.listsRespelled == 0 && tally.revertFailed == 0 &&
                       tally.damagedPlans > 0 && tally.damagedAccepted == 0 &&
                       tally.kept == tally.changes && tally.savedChanged > 0 &&
                       // A file left out of the judging is one the parser
                       // refuses too -- broken markup -- and no other.
                       tally.readingDiffers + tally.notLoaded <= tally.notParsed &&
                       tally.savedPatched + tally.savedRepaired == tally.savedChanged &&
                       tally.savedRewritten == 0 && tally.savedErrors == 0 &&
                       tally.bystandersTouched == 0 && tally.savedCommentsLost == 0;
    return sound ? EXIT_SUCCESS : EXIT_FAILURE;
}
