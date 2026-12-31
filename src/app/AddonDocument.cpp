#include "app/AddonDocument.h"

#include <cctype>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QTemporaryDir>

#include "app/addon_path.h"
#include "app/game_root.h"
#include "app/path_util.h"
#include "app/widget_ops.h"
#include "base/fs_util.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/registry.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_layer_simple_texture.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

namespace aoui::app {

namespace fs = std::filesystem;

void AddonDocument::copyProperties(const model::Widget& w) {
    m_propClip = std::make_unique<model::Widget>();
    ops::copyWidgetStyle(w, *m_propClip); // detach the Widget-base style
}

namespace {
// The claimed-files key: ASCII-lower-cased UTF-8 of the full path (the names we
// generate are ASCII; the addon directory part just has to be self-consistent).
std::string claimKey(const fs::path& p) {
    std::string key = io::pathToUtf8(p.lexically_normal());
    for (char& c : key)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return key;
}
} // namespace

AddonDocument::AddonDocument(QObject* parent) : QObject(parent) {}
AddonDocument::~AddonDocument() = default;

void AddonDocument::load(const fs::path& location, const fs::path& rootFile) {
    // In-editor objects and the property clipboard point into the graph being
    // replaced (cloneTree child refs, copyWidgetStyle's shared layer refs) --
    // they must not outlive it. The XML widget clipboard survives by design:
    // it re-materializes from text.
    m_owned.clear();
    m_propClip.reset();
    m_claimedFiles.clear();
    if (!inExtractionDir(location))
        m_archiveDir.reset();
    m_project = std::make_unique<io::Project>(location, io::LoadedDocuments::Remember);
    // References into the game's own resources ("/Mods/...") resolve against
    // the configured data root, if there is one; without it they stay
    // unresolved and the loader reports each once.
    m_project->setGameResources(gameResourcesFor(location));
    m_root = m_project->load(rootFile);
}

void AddonDocument::adoptProject(std::unique_ptr<io::Project> project, model::XdbObject* root) {
    m_owned.clear();
    m_propClip.reset();
    m_claimedFiles.clear();
    // A verified edit can reload the same temporary tree. Only release it
    // when the replacement no longer refers to that extraction.
    if (!project || !inExtractionDir(project->location()))
        m_archiveDir.reset();
    m_project = std::move(project);
    m_root = root;
}

void AddonDocument::setInMemoryRoot(model::XdbObject* root) {
    m_project.reset();
    m_archiveDir.reset();
    m_root = root;
}

bool AddonDocument::inExtractionDir(const fs::path& path) const {
    if (!m_archiveDir)
        return false;
    const auto root = io::toPath(m_archiveDir->path());
    std::error_code ec;
    return fs::equivalent(path, root, ec) || withinAddon(path, root);
}

void AddonDocument::adoptArchive(std::unique_ptr<QTemporaryDir> dir) {
    m_archiveDir = std::move(dir);
}

model::XdbObject* AddonDocument::loadInto(const fs::path& file) {
    return m_project ? m_project->load(file) : nullptr;
}

void AddonDocument::own(std::unique_ptr<model::XdbObject> obj) {
    m_owned.push_back(std::move(obj));
}

io::SaveResult AddonDocument::saveTree() {
    if (m_project == nullptr || m_root == nullptr)
        return {};
    return m_project->saveTree(*m_root);
}

std::expected<io::SaveResult, io::SaveAsRefusal> AddonDocument::saveTreeAs(const fs::path& target) {
    if (m_project == nullptr || m_root == nullptr)
        return io::SaveResult{}; // nothing open: nothing to write, and nothing failed
    std::vector<model::XdbObject*> unsaved;
    unsaved.reserve(m_owned.size());
    for (const std::unique_ptr<model::XdbObject>& obj : m_owned)
        unsaved.push_back(obj.get());
    return m_project->saveTreeAs(*m_root, target, unsaved);
}

bool AddonDocument::fileTaken(const fs::path& p) const {
    std::error_code ec;
    return fs::exists(p, ec) || m_claimedFiles.contains(claimKey(p));
}

void AddonDocument::claimFile(const fs::path& p) { m_claimedFiles.insert(claimKey(p)); }

std::expected<model::Widget*, QString> AddonDocument::quickAddWidget(std::string_view tag) {
    if (m_project == nullptr || m_root == nullptr)
        return std::unexpected(tr("Open or create an addon first."));

    std::unique_ptr<model::XdbObject> obj = model::createByTag(tag);
    auto* w = dynamic_cast<model::Widget*>(obj.get());
    if (w == nullptr)
        return std::unexpected(
            tr("%1 is not a widget type.")
                .arg(QString::fromUtf8(tag.data(), static_cast<qsizetype>(tag.size()))));

    // A free "<Base>N" name in the addon's Widgets/ folder, claiming both the
    // widget's file and its layer's in one pass so the pair stays consistent.
    constexpr std::size_t kWidgetPrefixLen = 6; // strlen("Widget"), stripped from the type name
    const std::string tagStr{tag};
    const std::string base =
        tagStr.size() > kWidgetPrefixLen ? tagStr.substr(kWidgetPrefixLen) : tagStr;
    const fs::path widgetsDir = widgetsDirOf(m_root->directory);
    // The "<name>.(<Type>).xdb" spelling is appended rather than chained with
    // `+`: the loop below rebuilds it once per probe.
    const auto xdbFileName = [&tagStr](const std::string& stem) {
        std::string out = stem;
        out += ".(";
        out += tagStr;
        out += ").xdb";
        return out;
    };
    std::string name;
    for (int i = 1;; ++i) {
        name = base + std::to_string(i); // e.g. "Panel1"
        if (!fileTaken(widgetsDir / xdbFileName(name)) &&
            !fileTaken(widgetsDir / (name + "Layer.(WidgetLayerSimpleTexture).xdb")))
            break;
    }
    w->Name = name;
    w->file = xdbFileName(name);
    w->directory = widgetsDir;
    w->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    w->Placement.X.Pos = 20.0f;
    w->Placement.X.Size = 140.0f;
    w->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
    w->Placement.Y.Pos = 20.0f;
    w->Placement.Y.Size = 48.0f;

    // A default semi-transparent grey layer so the new widget is visible/pickable.
    auto layer = std::make_unique<model::WidgetLayerSimpleTexture>();
    layer->Color = "0x80a0a0a0";
    layer->file = name + "Layer.(WidgetLayerSimpleTexture).xdb";
    layer->directory = widgetsDir;
    if (auto* button = dynamic_cast<model::WidgetButton*>(w)) {
        model::WidgetButtonVariant variant;
        variant.StateNormal.LayerMain.target = layer.get();
        button->Variants.push_back(variant);
    } else {
        w->BackLayer.target = layer.get();
    }

    claimFile(widgetsDir / w->file);
    claimFile(widgetsDir / layer->file);
    own(std::move(layer));
    own(std::move(obj));
    return w;
}

model::Widget* AddonDocument::cloneTree(model::Widget& src) {
    if (m_project == nullptr || src.file.empty())
        return nullptr; // no project, or an unsaved in-memory widget
    return cloneTreeFrom(src, m_project->spellingOf(src));
}

model::Widget* AddonDocument::cloneTreeFrom(model::Widget& src,
                                            std::optional<QByteArray> authored) {
    if (m_project == nullptr || src.file.empty())
        return nullptr;
    const QString xml = m_project->objectToXml(src);
    std::unique_ptr<model::XdbObject> obj = m_project->objectFromXml(xml, src.directory);
    auto* w = dynamic_cast<model::Widget*>(obj.get());
    if (w == nullptr)
        return nullptr;
    // "Btn.(WidgetButton).xdb" -> the first free "Btn_copy[N].(WidgetButton).xdb".
    const auto dot = src.file.find('.');
    const std::string stem = dot == std::string::npos ? src.file : src.file.substr(0, dot);
    const std::string rest = dot == std::string::npos ? std::string{} : src.file.substr(dot);
    for (int i = 1;; ++i) {
        // Appended, not chained with `+`: this builds one name per iteration.
        std::string candidate = stem;
        candidate += i == 1 ? "_copy" : "_copy" + std::to_string(i);
        candidate += rest;
        if (!fileTaken(src.directory / candidate)) {
            w->file = std::move(candidate);
            break;
        }
    }
    claimFile(src.directory / w->file);
    for (auto& ref : w->Children) {
        auto* child = dynamic_cast<model::Widget*>(ref.target);
        if (child == nullptr || child->isIngame || child->file.empty())
            continue; // shared / in-game children stay references
        if (model::Widget* childClone = cloneTree(*child)) {
            ref.target = childClone;
            ref.href.clear();
        }
    }
    if (authored.has_value())
        m_project->lendSpelling(*w, std::move(*authored));
    m_owned.push_back(std::move(obj)); // keep alive through saveTree
    return w;
}

model::Widget* AddonDocument::pasteClipboard() {
    const std::unique_ptr<model::XdbObject> obj = materializeClipboard();
    auto* w = dynamic_cast<model::Widget*>(obj.get());
    if (w == nullptr)
        return nullptr;
    w->file = m_clipFile; // the "_copy" name is derived from it
    return cloneTreeFrom(*w, m_clipAuthored);
}

void AddonDocument::copyToClipboard(model::Widget& w) {
    if (m_project == nullptr)
        return;
    m_clipXml = m_project->objectToXml(w);
    m_clipAuthored = m_project->spellingOf(w);
    m_clipDir = w.directory;
    m_clipFile = w.file;
}

std::unique_ptr<model::XdbObject> AddonDocument::materializeClipboard() const {
    if (m_project == nullptr || m_clipXml.isEmpty())
        return nullptr;
    return m_project->objectFromXml(m_clipXml, m_clipDir);
}

} // namespace aoui::app
