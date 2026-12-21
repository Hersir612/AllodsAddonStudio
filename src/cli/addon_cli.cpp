#include "cli/modes.h"

// почему NOLINT: `stdout` -- макрос; хостовая карта заголовков clang относит
// его к <stdio.h> и зовёт <cstdio> лишним, а на mingw-полосе без <cstdio> имя
// ничьё (см. docs/guideline-exceptions.md#9).
#include <cstdio> // NOLINT(misc-include-cleaner)
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include "app/PluginService.h"
#include "app/addon_context.h"
#include "app/addon_export.h"
#include "app/issue.h"
#include "app/validator.h"
#include "base/fs_util.h"
#include "cli/common.h"
#include "emu/addon_runtime.h"
#include "io/project.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/widget.h"
#include "plugin/plugin_scan.h"
#include "plugin/plugin_spec.h"
#include "render/canvas_style.h"
#include "render/layout.h"
#include "render/offscreen.h"

namespace aoui::cli {

namespace fs = std::filesystem;

// `--screenshot <addon.xdb|folder> <out.png> [WxH]`: lay the addon's form out
// and render it offscreen — textures, nine-slice, blends and text — without
// opening a window. Needs a GL context (run under Xvfb on displayless hosts).
int screenshotAddon(const QStringList& args, const QString& pathArg, const QString& outPng,
                    const QString& sizeArg) {
    QTextStream out(stdout);
    if (pathArg.isEmpty() || outPng.isEmpty()) {
        out << kScreenshotUsage;
        return 2;
    }
    std::unique_ptr<QTemporaryDir> scratch; // owns an extracted archive, if any
    const std::optional<fs::path> resolved = resolveAddonArg(pathArg, scratch, out);
    if (!resolved.has_value())
        return 2;
    const fs::path& rootFile = *resolved;
    aoui::io::Project project{rootFile.parent_path()};
    project.setGameResources(cliGameResources(args, rootFile.parent_path()));
    aoui::model::XdbObject* root = project.load(rootFile);
    if (root == nullptr) {
        out << "failed to load " << pathArg << "\n";
        return 2;
    }
    const auto* addon = dynamic_cast<aoui::model::UIAddon*>(root);
    const auto* widget = dynamic_cast<aoui::model::Widget*>(root);
    if (widget == nullptr && addon != nullptr)
        widget = dynamic_cast<aoui::model::Widget*>(addon->Form.target);
    if (widget == nullptr) {
        out << "the addon has no form/widget to render\n";
        return 2;
    }
    QSize px(1638, 1024);
    if (const auto sep = static_cast<int>(sizeArg.indexOf(u'x')); sep > 0) {
        const int w = sizeArg.left(sep).toInt();
        const int h = sizeArg.mid(sep + 1).toInt();
        if (w > 0 && h > 0)
            px = QSize(w, h);
    }
    const aoui::render::Layout lay = aoui::render::layoutWidget(
        *widget, static_cast<float>(px.width()), static_cast<float>(px.height()));
    aoui::render::OffscreenRenderer renderer;
    if (!renderer.valid()) {
        out << "no usable offscreen graphics backend (on a displayless host run under Xvfb)\n";
        return 1;
    }
    renderer.setTextContext(aoui::app::contextFromAddon(addon));
    // What the game would draw, so none of the editor's widget outlines.
    const QImage img = renderer.render(lay, px, aoui::render::Wireframe::Hidden);
    if (img.isNull() || !img.save(outPng, "PNG")) {
        out << "render/save failed\n";
        return 1;
    }
    out << "Wrote " << outPng << "  (" << img.width() << "x" << img.height() << ")\n";
    return 0;
}

int exportAddonCli(const QStringList& args) {
    QTextStream out(stdout);
    const auto destination = io::toPath(args.value(3));
    auto profile = app::pack::Profile::Release;
    bool valid = args.size() >= 4;
    QSet<QString> seen;
    for (qsizetype i = 4; i < args.size(); i += 2) {
        const auto& key = args.at(i);
        const auto value = args.value(i + 1);
        if (value.isEmpty() || seen.contains(key))
            valid = false;
        seen.insert(key);
        if (key == u"--profile" && value == u"debug")
            profile = app::pack::Profile::Debug;
        else if (key != u"--game-root" && !(key == u"--profile" && value == u"release"))
            valid = false;
    }
    if (!valid || args.value(2).isEmpty() ||
        (!io::hasExtension(destination, ".zip") && !io::hasExtension(destination, ".pak"))) {
        out << "usage: --export-addon <addon> <out.zip|out.pak> [--profile release|debug] "
               "[--game-root <path>]\n";
        return 2;
    }
    std::unique_ptr<QTemporaryDir> scratch;
    const auto descriptor = resolveAddonArg(args.at(2), scratch, out);
    if (!descriptor)
        return 2;
    const auto root = descriptor->parent_path().empty() ? fs::path(".") : descriptor->parent_path();
    io::Project project(root);
    project.setGameResources(cliGameResources(args, root));
    auto* addon = dynamic_cast<model::UIAddon*>(project.load(*descriptor));
    if (!addon) {
        out << "failed to load " << args.at(2) << "\n";
        return 2;
    }
    const auto plan = app::pack::planAddonExport(addon, root);
    for (const auto& reason : plan.skipped)
        out << "skipped: " << reason << "\n";
    const auto result = app::pack::exportAddonZip(plan, root, destination, profile);
    if (!result) {
        out << result.error() << "\n";
        return 1;
    }
    out << "Exported " << *result << " files to " << args.at(3) << "\n";
    return 0;
}

// `--validate <addon.xdb|folder> [--strict]`: the Tools ▸ Validate Addon checks,
// headless — for the CI pipelines of addon repositories. Prints every finding;
// exit 0 = clean, 1 = errors found (--strict: warnings fail too), 2 = bad input.
// --plugins-check: does this editor SEE the plugins in a folder, and is every
// spec right?
//
// What it does not do is call `setup`, and that is deliberate rather than
// missing: setup exists to add menu items, panels and Problems rows, so running
// it without a window would need a second, stubbed copy of the editor API --
// and a second copy of an API is the thing this milestone spent its design
// avoiding. What is checked here is everything that can be checked without one:
// the file parses, the spec is a table with the fields a spec needs, the id
// matches the folder, and the dependencies resolve into an order.
int pluginsCheckCli(const QString& folderArg) {
    QTextStream out(stdout);
    const QString folder =
        folderArg.isEmpty() ? aoui::app::PluginService::defaultRoot() : folderArg;
    if (folder.isEmpty()) {
        out << "usage: --plugins-check [<plugins folder>]\n";
        return 2;
    }
    out << "plugins in " << folder << "\n";
    const aoui::plugin::ScanResult found = aoui::plugin::scanPlugins(folder);
    for (const aoui::plugin::ScanProblem& problem : found.problems)
        out << "error " << problem.message << "\n";
    for (const aoui::plugin::PluginSpec& spec : found.ordered)
        out << "ok    " << spec.id << " " << spec.version
            << (spec.disabledByDefault ? " (off by default)" : "") << "\n";
    out << found.ordered.size() << " would load, " << found.problems.size() << " problem(s)\n";
    return found.problems.empty() ? 0 : 1;
}

int validateAddonCli(const QStringList& args, const QString& pathArg, bool strict) {
    QTextStream out(stdout);
    if (pathArg.isEmpty()) {
        out << "usage: --validate <AddonDesc.(UIAddon).xdb | addon folder> [--strict]\n";
        return 2;
    }
    std::unique_ptr<QTemporaryDir> scratch; // owns an extracted archive, if any
    const std::optional<fs::path> resolved = resolveAddonArg(pathArg, scratch, out);
    if (!resolved.has_value())
        return 2;
    const fs::path& rootFile = *resolved;
    aoui::io::Project project{rootFile.parent_path()};
    project.setGameResources(cliGameResources(args, rootFile.parent_path()));
    aoui::model::XdbObject* root = project.load(rootFile);
    if (root == nullptr) {
        for (const auto& d : project.diagnostics())
            out << "error [load] " << QString::fromStdString(d.detail) << "\n";
        out << "failed to load " << pathArg << "\n";
        return 2;
    }
    const std::vector<aoui::app::validate::Issue> issues =
        aoui::app::validate::validateAddon(root, project);
    int errors = 0;
    int warnings = 0;
    for (const aoui::app::validate::Issue& is : issues) {
        if (is.severity == aoui::app::validate::Issue::Severity::Error) {
            ++errors;
            out << "error [" << is.category << "] " << is.message << "\n";
        } else {
            ++warnings;
            out << "warn  [" << is.category << "] " << is.message << "\n";
        }
    }
    out << errors << " error(s), " << warnings << " warning(s)\n";
    return errors > 0 || (strict && warnings > 0) ? 1 : 0;
}

} // namespace aoui::cli
