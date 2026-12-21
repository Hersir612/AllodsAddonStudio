#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QDomDocument>
#include <QFile>

#include "app/path_util.h"
#include "base/fs_util.h"
#include "io/project.h"
#include "io/save_result.h"
#include "model/text_ref.h"
#include "model/ui_addon.h"
#include "model/value_types.h"
#include "model/serialize_context.h"

// (Re)generate an addon's AddonDesc.(UIAddon).xdb by scanning its folder: the
// Form reference, the ScriptFileRefs list (every .lua found), and the
// userAddonInfo block. Everything is referenced by href only (no widget files
// are read or rewritten -- saveTree never recurses through a null Ref target).
// This is the pure core behind the editor's "Generate AddonDesc" action; the UI
// supplies the inputs and the confirm callback.
namespace aoui::app {

namespace fs = std::filesystem;

struct AddonDescGenInput {
    fs::path folder;
    std::string name;
    std::string author;
    std::string version;
    std::string apiVersion; // raw text; empty -> keep existing, else "-1"
    bool preserveOrder = true; // sync (keep order, append new, drop gone) vs. sorted
};

// What a generated AddonDesc holds. There is one only when the file was written.
struct AddonDescGenerated {
    std::string formHref;
    std::size_t scriptCount = 0;
    std::size_t existingOrderCount = 0;
    std::size_t textsGroups = 0;    // resource-group counts written
    std::size_t texturesGroups = 0;
    std::size_t widgetGroups = 0;
    std::size_t soundsGroups = 0;
    // The AddonDesc that was there kept its author's text -- comments, layout,
    // tags the editor has no field for -- with the generated parts changed in
    // it. False for a new file, and for one that had to be written whole.
    bool keptAuthoredText = false;
};

// Why there is no generated AddonDesc. Either way the file on disk is the one
// that was there.
struct AddonDescGenRefusal {
    enum class Why : std::uint8_t {
        Cancelled,   // the confirm callback declined
        WriteFailed, // the file could not be written
    };
    Why why = Why::Cancelled;
    // WriteFailed: the path, and the reason where there is one beyond "the file
    // system said no". Empty for Cancelled.
    std::string detail;
};

namespace detail {

// Files under `root` (recursive) matching `pred`, as forward-slash paths
// relative to `root`. Permission errors are skipped.
template <std::predicate<const fs::path&> Pred>
[[nodiscard]] std::vector<std::string> collectRelative(const fs::path& root, Pred pred) {
    std::vector<std::string> out;
    std::error_code ec;
    auto it =
        fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    for (; !ec && it != end && !base::canceled(); it.increment(ec))
        if (it->is_regular_file(ec) && pred(it->path()))
            out.push_back(io::pathToUtf8Generic(fs::relative(it->path(), root, ec)));
    return out;
}

[[nodiscard]] inline std::string slashes(std::string s) {
    std::ranges::replace(s, '\\', '/');
    return s;
}

// The bare file part of an href (drop any "#xpointer(...)" fragment), slashed.
[[nodiscard]] inline std::string hrefFile(std::string h) {
    h = slashes(std::move(h));
    if (const auto pos = h.find('#'); pos != std::string::npos)
        h.erase(pos);
    return h;
}

// The root element name of an .xdb -- e.g. "UIRelatedTextures". Reads only the
// head and skips the <?xml?> prolog and any leading comments, so the un-suffixed
// resource files (Textures.xdb, WidgetTemplates.xdb) are classified by content.
[[nodiscard]] inline std::string rootElement(const fs::path& p) {
    QFile f(io::toQString(p));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray h = f.read(2048);
    for (qsizetype i = 0; i < h.size(); ++i) {
        if (h.at(i) != '<')
            continue;
        const char c = i + 1 < h.size() ? h.at(i + 1) : '\0';
        if (c == '?') { // <?xml ... ?>
            while (i < h.size() && h.at(i) != '>') ++i;
        } else if (c == '!') { // <!-- ... -->
            const qsizetype e = h.indexOf("-->", i);
            i = e < 0 ? h.size() : e + 2;
        } else if (std::isalpha(static_cast<unsigned char>(c)) != 0) {
            std::string tag;
            for (qsizetype j = i + 1;
                 j < h.size() &&
                 (std::isalnum(static_cast<unsigned char>(h.at(j))) != 0 || h.at(j) == '_');
                 ++j)
                tag += h.at(j);
            return tag;
        }
    }
    return {};
}

// A resource group: its name plus the href (kept verbatim, so an existing
// "#xpointer(...)" survives a sync).
struct GroupRef {
    std::string groupName;
    std::string href;
};

// The group a resource file names by itself: "MBMSounds" for
// "Sounds/MBMSounds.(UIRelatedSounds).xdb" -- the file name up to the "(Type)"
// part. Empty when there is nothing before it.
[[nodiscard]] inline std::string fileGroupName(const fs::path& file) {
    std::string name = io::pathToUtf8(file.filename());
    if (const auto typed = name.find(".("); typed != std::string::npos)
        name.erase(typed);
    else
        name = io::pathToUtf8(file.stem());
    return name;
}

// Give each found group the name the existing list already has for its file.
inline void keepGroupNames(const std::vector<GroupRef>& existing, std::vector<GroupRef>& found) {
    for (GroupRef& g : found) {
        const auto same = std::ranges::find(existing, hrefFile(g.href),
                                            [](const GroupRef& e) { return hrefFile(e.href); });
        if (same != existing.end() && !same->groupName.empty())
            g.groupName = same->groupName;
    }
}

// Sync a resource-group list like the script list: keep the existing groups
// whose file still exists (in order), append newly-found ones, drop the gone --
// or, when not preserving, just the found set sorted by href.
[[nodiscard]] inline std::vector<GroupRef> syncGroups(const std::vector<GroupRef>& existing,
                                        std::vector<GroupRef> found, bool preserve) {
    if (!preserve || existing.empty()) {
        std::ranges::sort(found,
                          [](const GroupRef& a, const GroupRef& b) { return a.href < b.href; });
        return found;
    }
    std::unordered_set<std::string> foundFiles;
    for (const GroupRef& g : found)
        foundFiles.insert(hrefFile(g.href));
    std::unordered_set<std::string> used;
    std::vector<GroupRef> out;
    for (const GroupRef& e : existing) {
        const std::string ff = hrefFile(e.href);
        if (foundFiles.count(ff) != 0 && used.insert(ff).second)
            out.push_back(e);
    }
    for (const GroupRef& g : found)
        if (used.insert(hrefFile(g.href)).second)
            out.push_back(g);
    return out;
}

} // namespace detail

[[nodiscard]] inline std::expected<AddonDescGenerated, AddonDescGenRefusal> generateAddonDescFile(
    const AddonDescGenInput& in,
    const std::function<bool(std::size_t existingOrderCount)>& confirmReplace = {},
    const std::function<io::SaveResult(io::Project&, model::UIAddon&)>& save = {}) {
    AddonDescGenerated res;
    const fs::path descPath = in.folder / "AddonDesc.(UIAddon).xdb";
    std::error_code ec;

    // The Form: any *.(WidgetForm).xdb, preferring a "MainForm", then the
    // shallowest, then alphabetical.
    std::vector<std::string> forms = detail::collectRelative(in.folder, [](const fs::path& p) {
        return hasExtension(p, ".xdb") &&
               io::pathToUtf8(p.filename()).find("(WidgetForm)") != std::string::npos;
    });
    std::ranges::sort(forms, [](const std::string& a, const std::string& b) {
        const auto da = std::count(a.begin(), a.end(), '/'), db = std::count(b.begin(), b.end(), '/');
        return da != db ? da < db : a < b;
    });
    std::string formHref;
    for (const std::string& f : forms)
        if (io::pathToUtf8(io::utf8ToPath(f).filename()).starts_with("MainForm")) {
            formHref = f;
            break;
        }
    if (formHref.empty() && !forms.empty())
        formHref = forms.front();

    // All Lua scripts, sorted by path.
    std::vector<std::string> found =
        detail::collectRelative(in.folder, [](const fs::path& p) { return hasExtension(p, ".lua"); });
    std::ranges::sort(found);

    // Read the existing AddonDesc for the script order, userAddonInfo, the groups,
    // and a Form fallback -- parse the XML directly, no need to load the widget tree.
    std::vector<std::string> existingOrder;
    std::string exAuthor, exVersion, exApi, exForm;
    std::vector<detail::GroupRef> exTexts, exTextures, exWidgets, exSounds;
    // The descriptor starts as the one that is there: what the generator does
    // not generate -- the localized name and description, the build stamp,
    // the style sheets -- is the author's and stays. References are read as
    // hrefs and followed nowhere, so writing it back writes this file alone.
    model::UIAddon addon;
    bool startedFromFile = false;
    if (fs::exists(descPath, ec)) {
        QFile f(io::toQString(descPath));
        if (f.open(QIODevice::ReadOnly)) {
            QDomDocument doc;
            if (doc.setContent(&f)) {
                const QDomElement r = doc.documentElement();
                if (r.tagName().toStdString() == addon.xdbType()) {
                    reflect::xml::LoadCtx hrefsOnly;
                    hrefsOnly.referrerDir = in.folder;
                    addon.readBody(r, &hrefsOnly);
                    startedFromFile = true;
                }
                const QDomElement sfr = r.firstChildElement(QStringLiteral("ScriptFileRefs"));
                for (QDomElement i = sfr.firstChildElement(QStringLiteral("Item")); !i.isNull();
                     i = i.nextSiblingElement(QStringLiteral("Item")))
                    existingOrder.push_back(
                        detail::slashes(i.attribute(QStringLiteral("href")).toStdString()));
                const QDomElement uai = r.firstChildElement(QStringLiteral("userAddonInfo"));
                exAuthor = uai.firstChildElement(QStringLiteral("author")).text().toStdString();
                exVersion = uai.firstChildElement(QStringLiteral("version")).text().toStdString();
                exApi = uai.firstChildElement(QStringLiteral("apiVersion")).text().toStdString();
                exForm = detail::slashes(r.firstChildElement(QStringLiteral("Form"))
                                             .attribute(QStringLiteral("href"))
                                             .toStdString());
                // <Xgroups><Item><groupName>..</groupName><Yref href=".."/></Item>..
                const auto readGroups = [&](const char* section, const char* refTag,
                                            std::vector<detail::GroupRef>& out) {
                    const QDomElement g = r.firstChildElement(QString::fromLatin1(section));
                    for (QDomElement i = g.firstChildElement(QStringLiteral("Item")); !i.isNull();
                         i = i.nextSiblingElement(QStringLiteral("Item")))
                        out.push_back({.groupName = i.firstChildElement(QStringLiteral("groupName"))
                                                        .text()
                                                        .toStdString(),
                                       .href = i.firstChildElement(QString::fromLatin1(refTag))
                                                   .attribute(QStringLiteral("href"))
                                                   .toStdString()});
                };
                readGroups("textsGroups", "texts", exTexts);
                readGroups("texturesGroups", "textures", exTextures);
                readGroups("widgetGroups", "widgets", exWidgets);
                readGroups("soundsGroups", "sounds", exSounds);
            }
        }
    }
    res.existingOrderCount = existingOrder.size();
    if (formHref.empty())
        formHref = exForm;

    // Rebuilding from scratch discards a hand-tuned order -- let the UI confirm.
    if (!in.preserveOrder && !existingOrder.empty() && confirmReplace &&
        !confirmReplace(existingOrder.size()))
        return std::unexpected(
            AddonDescGenRefusal{.why = AddonDescGenRefusal::Why::Cancelled, .detail = {}});

    // Final script list: keep existing order (drop gone, append new) or sorted.
    std::vector<std::string> finalScripts;
    if (in.preserveOrder && !existingOrder.empty()) {
        const std::unordered_set<std::string> foundSet(found.begin(), found.end());
        std::unordered_set<std::string> used;
        for (const std::string& href : existingOrder)
            if (foundSet.count(href) != 0 && used.insert(href).second)
                finalScripts.push_back(href);
        for (const std::string& s : found)
            if (used.count(s) == 0)
                finalScripts.push_back(s);
    } else {
        finalScripts = found;
    }

    // Build with href-only references (target == nullptr): saveTree writes only
    // the AddonDesc and never recurses into the Form's widget files.
    addon.file = "AddonDesc.(UIAddon).xdb";
    addon.directory = in.folder;
    addon.Name = in.name;
    addon.AutoStart = true;
    addon.userAddonInfo.author = in.author.empty() ? exAuthor : in.author;
    addon.userAddonInfo.version = in.version.empty() ? exVersion : in.version;
    const std::string apiStr = in.apiVersion.empty() ? exApi : in.apiVersion;
    int api = -1; // unparsable / out-of-range text keeps the default
    // from_chars wants a [first, last) pair — to_address spells the end out of
    // the iterator instead of walking a pointer to it.
    std::from_chars(std::to_address(apiStr.begin()), std::to_address(apiStr.end()), api);
    // A descriptor that says nothing about the API version, asked nothing
    // about it, goes on saying nothing; a new one gets the default spelled out.
    if (!apiStr.empty() || !startedFromFile)
        addon.userAddonInfo.apiVersion = api;
    if (!formHref.empty())
        addon.Form.href = formHref;
    addon.ScriptFileRefs.clear();
    for (const std::string& s : finalScripts) {
        model::TextRef tr;
        const fs::path rel = io::utf8ToPath(s);
        tr.directory = in.folder / rel.parent_path();
        tr.file = io::pathToUtf8(rel.filename());
        addon.ScriptFileRefs.push_back(tr);
    }

    // Resource groups: classify every .xdb by its root element and bundle each
    // UIRelated* resource file into a group (groupName = its parent folder),
    // synced with the existing groups like the scripts. Referenced by href only,
    // so the resource files themselves are never rewritten.
    std::vector<detail::GroupRef> fTexts, fTextures, fWidgets, fSounds;
    for (const std::string& rel : detail::collectRelative(
             in.folder, [](const fs::path& p) { return hasExtension(p, ".xdb"); })) {
        if (base::canceled())
            break;
        base::progress(QString::fromStdString(rel));
        const std::string root = detail::rootElement(in.folder / io::utf8ToPath(rel));
        if (root != "UIRelatedTexts" && root != "UIRelatedTextures" &&
            root != "UIRelatedWidgets" && root != "UIRelatedSounds")
            continue;
        const fs::path rp = io::utf8ToPath(rel);
        std::string gname = io::pathToUtf8(rp.parent_path().filename());
        if (gname.empty())
            gname = io::pathToUtf8(rp.stem());
        // A sound group is named after its FILE, not its folder. Scripts ask
        // for the group by name (common.GetAddonRelatedSoundGroup), the sound
        // import names the file after the group the user typed, and every
        // addon keeps its sounds in a folder called Sounds/ -- so the folder
        // rule turned "MBMSounds.(UIRelatedSounds).xdb" into a group called
        // "Sounds" that no script was asking for. The folder stays the answer
        // only for a file whose own name says nothing.
        if (root == "UIRelatedSounds")
            if (const std::string own = detail::fileGroupName(rp); !own.empty())
                gname = own;
        const detail::GroupRef g{.groupName = gname, .href = rel};
        if (root == "UIRelatedTexts") fTexts.push_back(g);
        else if (root == "UIRelatedTextures") fTextures.push_back(g);
        else if (root == "UIRelatedWidgets") fWidgets.push_back(g);
        else fSounds.push_back(g);
    }
    const auto txt = detail::syncGroups(exTexts, fTexts, in.preserveOrder);
    const auto tex = detail::syncGroups(exTextures, fTextures, in.preserveOrder);
    const auto wid = detail::syncGroups(exWidgets, fWidgets, in.preserveOrder);
    // A sound group already in the AddonDesc keeps the name it has there, even
    // when the list is being rebuilt from scratch: the order of the groups is
    // the generator's to redo, the names are what the addon's scripts call.
    detail::keepGroupNames(exSounds, fSounds);
    const auto snd = detail::syncGroups(exSounds, fSounds, in.preserveOrder);
    addon.textsGroups.clear();
    addon.texturesGroups.clear();
    addon.widgetGroups.clear();
    addon.soundsGroups.clear();
    for (const detail::GroupRef& g : txt) {
        model::UIRelatedTextsGroup x;
        x.groupName = g.groupName;
        x.texts.href = g.href;
        addon.textsGroups.push_back(x);
    }
    for (const detail::GroupRef& g : tex) {
        model::UIRelatedTexturesGroup x;
        x.groupName = g.groupName;
        x.textures.href = g.href;
        addon.texturesGroups.push_back(x);
    }
    for (const detail::GroupRef& g : wid) {
        model::UIRelatedWidgetsGroup x;
        x.groupName = g.groupName;
        x.widgets.href = g.href;
        addon.widgetGroups.push_back(x);
    }
    for (const detail::GroupRef& g : snd) {
        model::UIRelatedSoundsGroup x;
        x.groupName = g.groupName;
        x.sounds.href = g.href;
        addon.soundsGroups.push_back(x);
    }

    // A project that remembers, so that the descriptor that is there keeps
    // its author's text and gets the generated parts changed in it; a new one
    // is simply written. This throwaway project loaded nothing, so the pass
    // has nothing to compare with and judges the file by reading it.
    io::Project project{in.folder, io::LoadedDocuments::Remember};
    io::SaveResult saved = save ? save(project, addon) : project.saveTree(addon);
    if (!saved.ok())
        return std::unexpected(AddonDescGenRefusal{.why = AddonDescGenRefusal::Why::WriteFailed,
                                                   .detail = std::move(saved.firstError)});
    res.keptAuthoredText = saved.rewritten == 0 && (saved.patched > 0 || saved.unchanged > 0);

    res.formHref = formHref;
    res.scriptCount = finalScripts.size();
    res.textsGroups = txt.size();
    res.texturesGroups = tex.size();
    res.widgetGroups = wid.size();
    res.soundsGroups = snd.size();
    return res;
}

} // namespace aoui::app
