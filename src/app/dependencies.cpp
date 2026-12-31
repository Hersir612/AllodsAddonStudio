#include "app/dependencies.h"

#include <algorithm>
#include <array>
#include <cmath>
// MinGW needs <cstdio> for stdout. The host include map treats the macro as
// provided by <stdio.h> instead (docs/guideline-exceptions.md#9).
#include <cstdio> // NOLINT(misc-include-cleaner)
#include <exception>
#include <functional>
#include <optional>
#include <utility>

#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTextStream>
#include <QUrl>

#include "app/file_batch.h"
#include "app/forge_source.h"
#include "app/manifest.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/xml_cst.h"
#include "io/xml_patch.h"

namespace aoui::app::deps {
namespace {
using Object = QJsonObject;
using Array = QJsonArray;
constexpr auto descriptor = "AddonDesc.(UIAddon).xdb";
constexpr auto forge = "forge.json";
constexpr auto lockFile = "Packages/packages.json";
constexpr auto backup = ".aas/forge-undo.json";
constexpr auto scripts = "ScriptFileRefs";
constexpr auto common = "/Mods/SampleCommon/";
constexpr auto styles = "styleSheets";
constexpr std::array groups{"textsGroups", "soundsGroups", "texturesGroups", "widgetGroups"};
constexpr qsizetype maxBytes = qsizetype{128} * 1024 * 1024;
constexpr int maxPackages = 128;
constexpr int maxDepth = 32;
constexpr int maxFiles = 10000;
constexpr int defaultPriority = 10;

[[nodiscard]] QString digest(const QByteArray& data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
[[nodiscard]] bool safe(const QString& path) {
    if (!validRegistryPath(path) || path.isEmpty() || path.contains(':') || path.contains('\\') ||
        path.contains(QChar::Null))
        return false;
    for (const auto& part : path.split('/'))
        if (part.isEmpty() || part.startsWith('.') || part.endsWith('.') || part.endsWith(' '))
            return false;
    return true;
}
[[nodiscard]] bool allowed(const QString& root, const QString& path) {
    if (path != backup && !safe(path))
        return false;
    QString current = root;
    for (const auto& part : path.split('/')) {
        current += "/" + part;
        if (QFileInfo(current).isSymLink())
            return false;
    }
    return true;
}
[[nodiscard]] Object object(const Object& obj, const QString& key) {
    return obj.value(key).toObject();
}
[[nodiscard]] QString text(const Object& obj, const QString& key) {
    return obj.value(key).toString();
}
[[nodiscard]] QStringList list(const Object& obj, const QString& key) {
    QStringList result;
    for (const auto& value : obj.value(key).toArray())
        result << value.toString();
    return result;
}
[[nodiscard]] QString scriptKey(const Object& obj) {
    return obj.contains(scripts) ? scripts : "files";
}
[[nodiscard]] QStringList ordered(const Object& obj, const QByteArray& raw) {
    const auto key = scriptKey(obj);
    auto keys = object(obj, key).keys();
    auto saved = list(obj, "aasOrder");
    if (!saved.empty() && QSet<QString>(saved.begin(), saved.end()).size() == keys.size() &&
        saved.size() == keys.size() &&
        std::ranges::all_of(keys, [&](const QString& name) { return saved.contains(name); }))
        return saved;
    // QJsonObject sorts its keys. Capture author order for equal priorities.
    const auto name = QByteArray("\"") + key.toUtf8() + "\"";
    const auto section = raw.indexOf(name);
    if (section >= 0) {
        const auto pos = [&](const QString& k) {
            const auto quoted = QJsonDocument(Array{k}).toJson(QJsonDocument::Compact).sliced(1);
            return raw.indexOf(quoted.chopped(1), section + name.size());
        };
        std::ranges::stable_sort(keys, {}, pos);
    }
    return keys;
}
[[nodiscard]] QByteArray encode(const Object& obj, const QStringList& order) {
    Object other = obj;
    const auto key = scriptKey(obj);
    const auto refs = other.take(key).toObject();
    auto data = QJsonDocument(other).toJson();
    data.truncate(data.lastIndexOf('}'));
    QByteArrayList pairs;
    for (const auto& name : order) {
        const auto field =
            QJsonDocument(Object{{name, refs.value(name)}}).toJson(QJsonDocument::Compact);
        pairs << field.sliced(1, field.size() - 2);
    }
    return data.trimmed() + ",\n    \"" + key.toUtf8() + "\": {\n        " +
           pairs.join(",\n        ") + "\n    }\n}\n";
}
[[nodiscard]] QString prefix(const Object& pkg) {
    const QString id = text(pkg, "tag");
    return "Packages/" + id.section('/', 0, 0) + "/" +
           (text(pkg, "name").isEmpty() ? id.section('/', 1) : text(pkg, "name")) + "/";
}
[[nodiscard]] QString pathFor(QString path, const QString& base = {}) {
    path = path.trimmed().replace('\\', '/');
    if (path.startsWith("Mods/SampleCommon/"))
        path.prepend('/');
    if (path.startsWith(common))
        return safe(path.mid(1)) ? path : QString{};
    return safe(path) ? base + path : QString{};
}
// A stylesheet or group href can carry an XDB fragment. Only its file
// component is a path in an archive or on disk. Keep the fragment verbatim
// for the descriptor, even when adding a package prefix.
[[nodiscard]] QString hrefFor(const QString& href, const QString& base) {
    const auto file = href.section('#', 0, 0);
    const auto path = pathFor(file, base);
    return path.isEmpty() ? QString{} : path + href.mid(file.size());
}
[[nodiscard]] QStringList resources(const Object& pkg) {
    QStringList files = list(object(pkg, "execute"), "unpack") + object(pkg, scriptKey(pkg)).keys();
    for (const auto& sheet : list(pkg, styles))
        files << sheet.section('#', 0, 0);
    for (const auto* group : groups)
        for (const auto& value : object(pkg, group))
            files << value.toString().section('#', 0, 0);
    QStringList out;
    for (const auto& name : files) {
        const auto file = pathFor(name);
        if (!file.startsWith(common))
            out << file;
    }
    out.removeDuplicates();
    return out;
}
[[nodiscard]] QDomElement ensure(QDomElement parent, const QString& name) {
    auto node = parent.firstChildElement(name);
    if (node.isNull())
        node = parent.appendChild(parent.ownerDocument().createElement(name)).toElement();
    return node;
}
[[nodiscard]] QStringList hrefs(const QDomElement& parent) {
    QStringList result;
    for (auto i = parent.firstChildElement("Item"); !i.isNull(); i = i.nextSiblingElement("Item"))
        result << i.attribute("href").replace('\\', '/');
    return result;
}
[[nodiscard]] QString groupField(QString key) {
    key.chop(6);
    return key == "widget" ? "widgets" : key;
}
[[nodiscard]] Object readGroup(const QDomElement& parent, const QString& key) {
    Object values;
    for (auto item = parent.firstChildElement("Item"); !item.isNull();
         item = item.nextSiblingElement("Item"))
        values.insert(item.firstChildElement("groupName").text(),
                      item.firstChildElement(groupField(key)).attribute("href"));
    return values;
}
[[nodiscard]] double priority(const QString& path, double value) {
    static const QStringList builtins = {"CoreScripts/AddonBaseUserMods.lua",
                                         "CoreScripts/AddonBase.lua",
                                         "CoreScripts/ClassesImplementation.lua",
                                         "CoreScripts/WidgetCoreUserMods.lua",
                                         "CoreScripts/AdvancedHandlersUserMods.lua",
                                         "CoreScripts/WidgetBaseClasses.lua",
                                         "SampleAddonBase.lua",
                                         "Scripts/CommonUtilityUserMods.lua",
                                         "Scripts/EscapeSequencePlugInUserMods.lua",
                                         "Scripts/WidgetDynamicList.lua",
                                         "Scripts/WidgetFactory.lua"};
    if (path.startsWith(common)) {
        const auto i = builtins.indexOf(path.mid(QString(common).size()));
        if (i >= 0)
            return 100.0 - static_cast<double>(i) / 100.0;
    }
    return value;
}
struct Layout {
    QStringList order{};
    QMap<QString, double> weights{};
    QStringList sheets{};
    QMap<QString, Object> maps{};
    bool useCommon = false;
    void collect(const Object& pkg, const QStringList& names, const QString& base) {
        const auto refs = object(pkg, scriptKey(pkg));
        for (const auto& name : names) {
            const auto path = pathFor(name, base);
            if (!weights.contains(path))
                order << path;
            bool ok = false;
            const auto n = refs.value(name).toVariant().toDouble(&ok);
            weights.insert(path, priority(path, ok && std::isfinite(n) ? n : defaultPriority));
        }
        for (const auto& sheet : list(pkg, styles))
            sheets << hrefFor(sheet, base);
        sheets.removeDuplicates();
        for (const auto* key : groups) {
            const auto group = object(pkg, key);
            for (auto it = group.begin(); it != group.end(); ++it)
                maps[key].insert(it.key(), hrefFor(it.value().toString(), base));
        }
        useCommon = useCommon || object(pkg, "require").value("useCommonScripts").toBool();
    }
    void sort() {
        if (useCommon) {
            const auto builtin = [](const QString& name) { return name.startsWith(common); };
            order.removeIf(builtin);
            sheets.removeIf(builtin);
            for (auto& map : maps)
                for (const auto& key : map.keys())
                    if (builtin(text(map, key)))
                        map.remove(key);
        }
        std::ranges::stable_sort(order, std::greater{},
                                 [this](const QString& name) { return weights.value(name); });
    }
};

struct Planner {
    Plan* plan;
    base::Job* job;
    QString op, id, tag, host;
    AccessMode mode = AccessMode::Network;
    Object manifest, lock, requests, sources;
    QMap<QString, Object> old, resolved;
    QSet<QString> active;
    QStringList names, sequence;
    QMap<QString, QByteArray> payloads;
    qsizetype total = 0;
    QDomDocument xml;
    QByteArray raw, xmlBytes, lockBytes;
    Layout layout;
    Planner(Plan& target, base::Job& task) : plan(&target), job(&task) {}
    void fail(const QString& reason) {
        if (plan->errors.size() < 50)
            plan->errors << reason;
    }
    [[nodiscard]] std::optional<QByteArray> read(const QString& name) {
        if (!allowed(plan->root, name)) {
            fail("Unsafe path " + name);
            return {};
        }
        QFile file(plan->root + "/" + name);
        if (!file.exists())
            return {};
        if (!file.open(QIODevice::ReadOnly) ||
            file.size() > (name == backup ? 2 * maxBytes : maxBytes)) {
            fail("Cannot read " + name);
            return {};
        }
        auto data = file.readAll();
        if (file.error() != QFile::NoError)
            fail("Cannot read " + name);
        return data;
    }
    [[nodiscard]] std::optional<QByteArray> input(const QString& path) {
        const auto data = read(path);
        plan->inputs.insert(path, data);
        return data;
    }
    void change(const QString& path, const std::optional<QByteArray>& after) {
        const auto before = read(path);
        if (before != after)
            plan->files.insert(path, {.before = before, .after = after});
    }
    void init();
    void visit(const Source& source, QString version);
    void download(const Source& source, const QString& version, const QString& sha, Object& pkg);
    void run(const QStringList& args);
    void syncXml();
    void finish();
    void rollback();
};
void Planner::init() {
    if (read(forge))
        return fail("forge.json already exists");
    const auto root = xml.documentElement();
    const auto info = root.firstChildElement("userAddonInfo");
    const auto refs = hrefs(root.firstChildElement(scripts));
    Object scriptMap;
    for (const auto& name : refs)
        scriptMap.insert(name, defaultPriority);
    Object data{{"name", root.firstChildElement("Name").text()},
                {"version", "v2"},
                {"type", "Addon"},
                {"userAddonInfo", Object{{"author", info.firstChildElement("author").text()},
                                         {"version", info.firstChildElement("version").text()}}},
                {"require", Object{{"useCommonScripts",
                                    info.firstChildElement("useCommonScripts").text() == "true"}}},
                {scripts, scriptMap},
                {styles, Array::fromStringList(hrefs(root.firstChildElement(styles)))}};
    for (const auto* key : groups) {
        const auto group = readGroup(root.firstChildElement(key), key);
        if (!group.empty())
            data.insert(key, group);
    }
    if (refs.size() != scriptMap.size())
        return fail("Duplicate ScriptFileRefs");
    change(forge, encode(data, refs));
}
void Planner::download(const Source& source, const QString& version, const QString& sha,
                       Object& pkg) {
    const auto archive = source.archive(sha, mode, *job);
    if (!archive)
        return fail(archive.error());
    QString base;
    for (const auto& entry : archive->entries()) {
        const auto path = QString::fromStdString(entry.name);
        if (path.count('/') == 1 && path.endsWith("/forge.json")) {
            if (!base.isEmpty())
                return fail("Ambiguous forge.json");
            base = path.chopped(QString(forge).size());
        }
    }
    const auto* meta = archive->find((base + forge).toStdString());
    if (!meta || base.isEmpty())
        return fail("Missing forge.json in " + source.project);
    const auto bytes = archive->read(*meta);
    if (!bytes)
        return fail(bytes.error());
    Object remote = QJsonDocument::fromJson(*bytes).object();
    if (text(remote, "type") != "Library" || !validName(text(remote, "name")) ||
        (remote.contains("require") && !remote.value("require").isObject()))
        return fail("Expected a Forge library: " + source.project);
    remote.insert("tag", source.project);
    remote.insert("source", source.host);
    remote.insert("version", version);
    remote.insert("sha", sha);
    remote.remove("aasOrder");
    remote.insert("aasOrder", Array::fromStringList(ordered(remote, *bytes)));
    Object hashes;
    for (const auto& path : resources(remote)) {
        if (job->canceled())
            return;
        if (!safe(path))
            return fail("Invalid package path " + path);
        const auto* file = archive->find((base + path).toStdString());
        if (!file)
            return fail("Missing " + path + " in " + source.project);
        const auto data = archive->read(*file);
        if (!data)
            return fail(data.error());
        total += data->size();
        if (total > maxBytes || payloads.size() >= maxFiles)
            return fail("Dependency set too large");
        const auto destination = prefix(remote) + path;
        if (payloads.contains(destination))
            return fail("Conflicting file " + destination);
        const auto hash = digest(*data);
        const auto previous = text(object(pkg, "aasHashes"), path);
        if (text(pkg, "sha") == sha && !previous.isEmpty() && previous != hash)
            return fail("Archive content differs from locked revision: " + destination);
        hashes.insert(path, hash);
        payloads.insert(destination, *data);
    }
    remote.insert("aasHashes", hashes);
    for (auto it = remote.begin(); it != remote.end(); ++it)
        pkg.insert(it.key(), it.value());
}
void Planner::visit(const Source& source, QString version) {
    if (job->canceled() || !plan->errors.empty())
        return;
    const auto& name = source.project;
    if (!source.valid() || (!version.isEmpty() && !validName(version)))
        return fail("Invalid requirement " + name);
    if (active.contains(name))
        return fail("Dependency cycle at " + name);
    if (active.size() >= maxDepth || sequence.size() >= maxPackages)
        return fail("Dependency graph too large");
    if (resolved.contains(name)) {
        const auto seen = resolved.value(name);
        if (text(seen, "source") != source.host || text(seen, "version") != version)
            fail("Conflicting requirement " + name);
        return;
    }
    active.insert(name);
    job->report("Resolving " + name);
    Object pkg = old.value(name);
    const auto previous = text(pkg, "sha");
    const auto server = pkg.value("source").toString(github);
    const bool direct = active.size() == 1;
    const bool update = direct && op == "update" && (id.isEmpty() || id == name);
    if (update || version.isEmpty()) {
        if (mode == AccessMode::Local || op == "check")
            return fail("Expected locked version for " + name);
        if (!tag.isEmpty() && name == id)
            version = tag;
        else if (version != "main") {
            const auto latest = source.latest(*job);
            if (!latest)
                return fail(latest.error());
            version = *latest;
        }
    }
    const bool pinned =
        text(pkg, "version") == version && server == source.host && validRevision(previous);
    QString sha = previous;
    if (!pinned || update || (op == "add" && name == id)) {
        if (op == "check" || mode == AccessMode::Local || op == "restore")
            return fail("Missing or stale revision: " + name);
        const auto rev = source.resolve(version, *job);
        if (!rev)
            return fail(rev.error());
        sha = *rev;
        if (!previous.isEmpty() && previous != sha) {
            plan->preview += name + " " + previous + " → " + sha + "\n";
            if (pinned)
                plan->report.insert("movedTag", true);
        }
    }
    if (op != "check") {
        // Preserve user extension keys but never carry old lists into a new revision.
        for (const auto* key :
             {"ScriptFileRefs", "files", "require", "execute", "styleSheets", "aas"})
            pkg.remove(key);
        for (const auto* key : groups)
            pkg.remove(key);
        download(source, version, sha, pkg);
        if (!plan->errors.empty() || job->canceled())
            return;
    } else {
        pkg.insert("source", source.host);
        if (!validName(text(pkg, "name")))
            return fail("Invalid locked library name " + name);
    }
    if (direct)
        requests.insert(name, version);
    const auto requiresMap = object(pkg, "require");
    const auto nested = object(object(pkg, "aas"), "sources");
    for (auto it = requiresMap.begin(); it != requiresMap.end(); ++it) {
        if (it.key() == "api" || it.key() == "useCommonScripts")
            continue;
        if (!it.value().isString() || it.value().toString().isEmpty())
            return fail("Invalid version " + it.key());
        visit({.host = nested.value(it.key()).toString(github), .project = it.key()},
              it.value().toString());
    }
    active.remove(name);
    resolved.insert(name, pkg);
    sequence << name;
    plan->preview += source.host + "/" + name + " " + version + " " + sha + "\n";
}

void Planner::syncXml() {
    auto root = xml.documentElement();
    QStringList differences;
    const auto current = hrefs(root.firstChildElement(scripts));
    const auto writeItems = [&](const QString& section, const QStringList& paths) {
        if (hrefs(root.firstChildElement(section)) == paths)
            return;
        differences << section;
        auto node = ensure(root, section);
        while (!node.firstChildElement("Item").isNull())
            node.removeChild(node.firstChildElement("Item"));
        for (const auto& path : paths) {
            auto item = xml.createElement("Item");
            item.setAttribute("href", path);
            node.appendChild(item);
        }
    };
    writeItems(scripts, layout.order);
    // Forge manages declared resources. Preserve hand-written styles, groups
    // and addon scripts absent from legacy manifests.
    auto sheets = hrefs(root.firstChildElement(styles));
    for (auto it = old.begin(); it != old.end(); ++it)
        for (const auto& sheet : list(it.value(), styles))
            sheets.removeAll(hrefFor(sheet, prefix(it.value())));
    sheets.append(layout.sheets);
    sheets.removeDuplicates();
    writeItems(styles, sheets);
    for (const auto* key : groups) {
        auto node = root.firstChildElement(key);
        auto items = readGroup(node, key);
        const auto original = items;
        for (const auto& pkg : std::as_const(old)) {
            const auto owned = object(pkg, key);
            for (auto it = owned.begin(); it != owned.end(); ++it)
                if (text(items, it.key()) == hrefFor(it.value().toString(), prefix(pkg)))
                    items.remove(it.key());
        }
        const auto wanted = layout.maps.value(key);
        for (auto it = wanted.begin(); it != wanted.end(); ++it)
            items.insert(it.key(), it.value());
        if (original == items)
            continue;
        differences << key;
        node = ensure(root, key);
        while (!node.firstChildElement("Item").isNull())
            node.removeChild(node.firstChildElement("Item"));
        for (auto it = items.begin(); it != items.end(); ++it) {
            const auto entry = xml.createElement("Item");
            ensure(entry, "groupName").appendChild(xml.createTextNode(it.key()));
            ensure(entry, groupField(key)).setAttribute("href", it.value().toString());
            node.appendChild(entry);
        }
    }
    auto info = root.firstChildElement("userAddonInfo");
    auto fields = object(manifest, "userAddonInfo");
    if (layout.useCommon || !info.firstChildElement("useCommonScripts").isNull())
        fields.insert("useCommonScripts", layout.useCommon ? "true" : "false");
    for (const auto* field : {"author", "version", "useCommonScripts"}) {
        const auto value = text(fields, field);
        if (value.isEmpty() || info.firstChildElement(field).text() == value)
            continue;
        differences << field;
        info = ensure(root, "userAddonInfo");
        auto element = ensure(info, field);
        while (!element.firstChild().isNull())
            element.removeChild(element.firstChild());
        element.appendChild(xml.createTextNode(value));
    }
    if (differences.empty())
        return;
    plan->preview += "XDB " + differences.join(", ") + "\n" + current.join("\n") + "\n→\n" +
                     layout.order.join("\n") + "\n";
    if (op == "check")
        return fail("AddonDesc mismatch: " + differences.join(", "));
    // QDomDocument emits UTF-8 bytes but keeps the original declaration.
    if (io::xmlcst::encodingOf(xmlBytes) == io::xmlcst::Encoding::Other) {
        auto declaration = xml.firstChild().toProcessingInstruction();
        if (declaration.target() == "xml")
            declaration.setData(R"(version="1.0" encoding="UTF-8")");
    }
    const auto target = xml.toByteArray(4);
    const auto kept =
        io::keepSpelling(xmlBytes, target, [](const QByteArray& data) -> std::optional<QByteArray> {
            QDomDocument doc;
            if (!doc.setContent(data))
                return {};
            return doc.toByteArray(4);
        });
    change(descriptor, kept ? kept->text : target);
}
void Planner::finish() {
    Array packages;
    QMap<QString, QString> prior;
    QSet<QString> priorScripts;
    for (const auto& pkg : std::as_const(old)) {
        if (!validName(text(pkg, "name")))
            return fail("Invalid package name");
        for (const auto& script : object(pkg, scriptKey(pkg)).keys())
            priorScripts.insert(pathFor(script, prefix(pkg)));
        for (const auto& local : resources(pkg)) {
            if (!safe(local))
                return fail("Invalid package path " + local);
            prior.insert(prefix(pkg) + local, text(object(pkg, "aasHashes"), local));
        }
    }
    QSet<QString> folders;
    for (const auto& name : std::as_const(sequence)) {
        const auto pkg = resolved.value(name);
        const auto dest = prefix(pkg);
        if (folders.contains(dest.toCaseFolded()))
            return fail("Conflicting package name " + dest);
        folders.insert(dest.toCaseFolded());
        packages.append(pkg);
        layout.collect(pkg, ordered(pkg, lockBytes), dest);
        if (op == "check") {
            for (const auto& path : resources(pkg)) {
                const auto data = read(dest + path);
                if (!data)
                    fail("Missing " + dest + path);
                else if (const auto hash = prior.value(dest + path);
                         !hash.isEmpty() && hash != digest(*data))
                    fail("Modified " + dest + path);
            }
        }
    }
    layout.collect(manifest, names, {});
    layout.sort();
    for (const auto* entry : {"LibStub/LibStub.lua", "oUF-Allods.lua"}) {
        const auto count = std::ranges::count_if(layout.order, [entry](const QString& path) {
            return path == entry || path.endsWith("/" + QString(entry), Qt::CaseInsensitive);
        });
        if (count > 1)
            fail("Multiple copies of " + QString(entry) + " in ScriptFileRefs");
    }
    plan->report.insert("packages", packages);
    plan->report.insert("scripts", Array::fromStringList(layout.order));
    for (const auto& local : resources(manifest)) {
        if (op != "check" && prior.contains(local) && !payloads.contains(local))
            fail("Cannot remove file still declared by the addon: " + local);
        if (!allowed(plan->root, local) || !QFileInfo(plan->root + "/" + local).isFile())
            fail("Missing or invalid file " + local);
    }
    for (const auto& path : hrefs(xml.documentElement().firstChildElement(scripts))) {
        if (!layout.order.contains(path) && !priorScripts.contains(path) &&
            !(layout.useCommon && path.startsWith(common)))
            fail("Unmanaged script in XDB: " + path + " (declare it in forge.json first)");
    }
    if (op == "check" && old.size() != resolved.size())
        fail("Unused packages in lock");
    if (!plan->errors.empty())
        return;
    syncXml();
    if (op == "check")
        return;
    QSet<QString> targets;
    for (auto it = payloads.cbegin(); it != payloads.cend(); ++it) {
        if (targets.contains(it.key().toCaseFolded()))
            return fail("Conflicting path " + it.key());
        targets.insert(it.key().toCaseFolded());
        change(it.key(), it.value());
    }
    for (auto it = prior.cbegin(); it != prior.cend(); ++it)
        if (!payloads.contains(it.key()))
            change(it.key(), std::nullopt);
    for (auto it = plan->files.cbegin(); it != plan->files.cend(); ++it) {
        if (it.key() == descriptor || !it.value().before)
            continue;
        if (!prior.contains(it.key()) || prior.value(it.key()) != digest(*it.value().before))
            fail("Local change or unverified file: " + it.key() +
                 ". Back up and move it before replacing.");
    }
    // Preserve the original JSON bytes unless the direct dependencies changed.
    if (requests != object(manifest, "require") ||
        sources != object(object(manifest, "aas"), "sources")) {
        manifest.insert("require", requests);
        auto aas = object(manifest, "aas");
        if (!sources.isEmpty() || aas.contains("sources"))
            aas.insert("sources", sources);
        if (!aas.isEmpty())
            manifest.insert("aas", aas);
        change(forge, encode(manifest, names));
    }
    lock.insert("version", "v2");
    lock.insert("packages", packages);
    change(lockFile, QJsonDocument(lock).toJson());
}

void Planner::rollback() {
    const auto saved = QJsonDocument::fromJson(input(backup).value_or(QByteArray{})).object();
    if (saved.isEmpty())
        return fail("No previous dependency operation");
    for (auto it = saved.begin(); it != saved.end(); ++it) {
        const auto name = it.key();
        const auto entry = it.value().toObject();
        if (name != descriptor && name != forge && !name.startsWith("Packages/"))
            return fail("Invalid undo path");
        const auto current = read(name);
        if (!entry.contains("after") || !entry.contains("before") ||
            (current ? digest(*current) : QString{}) != text(entry, "after"))
            return fail("File changed since installation: " + name);
        std::optional<QByteArray> before;
        if (!entry.value("before").isNull()) {
            const auto decoded = QByteArray::fromBase64Encoding(
                text(entry, "before").toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded)
                return fail("Invalid undo entry " + name);
            before = decoded.decoded;
        }
        plan->files.insert(name, {.before = current, .after = before});
    }
}
void Planner::run(const QStringList& args) {
    op = args.value(0);
    plan->root = QFileInfo(args.value(1)).canonicalFilePath();
    static const QStringList commands = {"init",   "check",  "add",     "install",
                                         "update", "remove", "restore", "rollback"};
    if (!commands.contains(op) || args.value(1).isEmpty() || plan->root.isEmpty() ||
        !QFileInfo(plan->root).isDir())
        return fail("Expected --deps <command> <addon directory>");
    for (qsizetype i = 2; i < args.size(); ++i) {
        const auto& arg = args.at(i);
        if (arg == "--offline")
            mode = AccessMode::Local;
        else if (arg == "--dry-run" || arg == "--json" || arg == "--accept-retag")
            continue;
        else if (arg == "--tag" && i + 1 < args.size())
            tag = args.at(++i);
        else if (arg == "--source" && i + 1 < args.size())
            host = args.at(++i);
        else if (!arg.startsWith('-') && id.isEmpty())
            id = arg;
        else
            return fail("Unknown argument " + arg);
    }
    if (id.startsWith("https://")) {
        const auto url = QUrl(id);
        id = url.path().mid(1);
        host = url.host();
        if (id.endsWith(".git"))
            id.chop(4);
    }
    if ((op == "add" || op == "remove") && id.isEmpty())
        return fail("Expected owner/repo");
    if (!id.isEmpty() && op != "add" && op != "remove" && op != "update")
        return fail("Unexpected package");
    if (!tag.isEmpty() && (id.isEmpty() || (op != "add" && op != "update") || !validName(tag)))
        return fail("Unexpected tag");
    if (!host.isEmpty() && host != github && host != gitlab)
        return fail("Unknown host " + host);
    if (op == "rollback")
        return rollback();
    xmlBytes = input(descriptor).value_or(QByteArray{});
    if (xmlBytes.contains("<!DOCTYPE") || !xml.setContent(xmlBytes) ||
        xml.documentElement().tagName() != "UIAddon")
        return fail("Cannot parse " + QString(descriptor));
    if (op == "init")
        return init();
    raw = input(forge).value_or(QByteArray{});
    manifest = QJsonDocument::fromJson(raw).object();
    if (text(manifest, "type") != "Addon" || !manifest.value(scriptKey(manifest)).isObject() ||
        (manifest.contains("require") && !manifest.value("require").isObject()))
        return fail("Expected an Addon forge.json with ScriptFileRefs or files");
    names = ordered(manifest, raw);
    requests = object(manifest, "require");
    sources = object(object(manifest, "aas"), "sources");
    if (const auto bytes = input(lockFile)) {
        lockBytes = *bytes;
        lock = QJsonDocument::fromJson(lockBytes).object();
        if (!lock.value("packages").isArray())
            return fail("Invalid Packages/packages.json");
        for (const auto& item : lock.value("packages").toArray()) {
            const auto pkg = item.toObject();
            const auto name = text(pkg, "tag");
            if (!Source{.host = github, .project = name}.valid() || old.contains(name))
                return fail("Invalid or duplicate lock entry " + name);
            old.insert(name, pkg);
        }
    }
    if (op == "add") {
        if (requests.contains(id))
            return fail("Dependency already declared: " + id);
        requests.insert(id, tag);
        if (!host.isEmpty())
            sources.insert(id, host);
    }
    if (op == "remove") {
        if (!requests.contains(id) || !Source{.host = github, .project = id}.valid())
            return fail("Unknown dependency " + id);
        requests.remove(id);
        sources.remove(id);
    }
    if (op == "update" && !id.isEmpty() && !requests.contains(id))
        return fail("Unknown dependency " + id);
    auto keys = requests.keys();
    keys.removeAll("api");
    keys.removeAll("useCommonScripts");
    const auto existing = lock.value("packages").toArray();
    QStringList namesInLock;
    for (const auto& item : existing)
        namesInLock << text(item.toObject(), "tag");
    std::ranges::stable_sort(keys, {}, [&](const QString& name) {
        return namesInLock.contains(name) ? namesInLock.indexOf(name) : namesInLock.size();
    });
    for (const auto& name : std::as_const(keys)) {
        const auto version = text(requests, name);
        if (version.isEmpty() && !(op == "add" && name == id))
            return fail("Expected tag for " + name);
        visit({.host = sources.value(name).toString(github), .project = name}, version);
    }
    if (!job->canceled() && plan->errors.empty())
        finish();
}
} // namespace
Plan prepare(const QStringList& arguments, base::Job& job) {
    Plan plan;
    Planner planner(plan, job);
    planner.run(arguments);
    plan.report.insert("files", Array::fromStringList(plan.files.keys()));
    for (auto it = plan.files.cbegin(); it != plan.files.cend(); ++it)
        plan.preview += (!it.value().before  ? QStringLiteral("+ ")
                         : !it.value().after ? QStringLiteral("- ")
                                             : QStringLiteral("~ ")) +
                        it.key() + "\n";
    plan.report.insert("preview", plan.preview);
    return plan;
}

void apply(const Plan& plan, base::Job& job) {
    if (!plan.errors.empty() || plan.files.empty() || job.canceled())
        return;
    // A user may leave the preview open while editing a manifest on disk.
    // Check inputs even when the operation does not rewrite those files.
    for (auto it = plan.inputs.cbegin(); it != plan.inputs.cend(); ++it) {
        QFile file(plan.root + "/" + it.key());
        if (!allowed(plan.root, it.key()) || file.exists() != it.value().has_value() ||
            (it.value() && (!file.open(QIODevice::ReadOnly) || file.size() != it.value()->size() ||
                            file.readAll() != *it.value() || file.error() != QFile::NoError))) {
            job.error() = "Project changed. Refresh the preview: " + it.key();
            return;
        }
    }
    FileBatch batch(job);
    Object undo;
    qsizetype size = 0;
    for (auto it = plan.files.cbegin(); it != plan.files.cend(); ++it) {
        const auto& change = it.value();
        const auto path = io::toPath(plan.root + "/" + it.key());
        if (!allowed(plan.root, it.key())) {
            job.error() = "Unsafe target " + it.key();
            return;
        }
        if (change.before)
            size += change.before->size();
        if (size > maxBytes) {
            job.error() = "Backup too large";
            return;
        }
        undo.insert(it.key(), Object{{"before", change.before ? QJsonValue(QString::fromLatin1(
                                                                    change.before->toBase64()))
                                                              : QJsonValue(QJsonValue::Null)},
                                     {"after", change.after ? digest(*change.after) : QString{}}});
        if (change.after) {
            const auto result = change.before ? batch.replace(path, *change.before, *change.after)
                                              : batch.create(path, *change.after);
            if (!result) {
                job.error() = result.error();
                return;
            }
        } else if (change.before)
            batch.remove(path, *change.before);
    }
    if (!allowed(plan.root, backup)) {
        job.error() = "Invalid undo location";
        return;
    }
    const auto result = batch.write(io::toPath(plan.root + "/" + backup),
                                    QJsonDocument(undo).toJson(QJsonDocument::Compact));
    if (!result) {
        job.error() = result.error();
        return;
    }
    batch.commit();
}
QStringList validate(const QString& folder) {
    QFile file(QDir(folder).filePath(forge));
    if (!file.exists())
        return {};
    // A library may ship an example UIAddon alongside its library manifest.
    if (file.open(QIODevice::ReadOnly) && file.size() <= maxBytes &&
        text(QJsonDocument::fromJson(file.readAll()).object(), "type") == "Library")
        return {};
    base::Job job;
    return prepare({"check", folder}, job).errors;
}
int command(const QStringList& arguments) {
    base::Job job;
    Plan plan;
    try {
        plan = prepare(arguments, job);
        if (!arguments.contains("--dry-run")) {
            if (plan.report.value("movedTag").toBool() && !arguments.contains("--accept-retag"))
                plan.errors << "Tag has moved. Review --dry-run before --accept-retag.";
            apply(plan, job);
        }
    } catch (const std::exception& e) {
        job.error() = QString::fromUtf8(e.what());
    }
    if (!job.error().isEmpty())
        plan.errors << job.error();
    plan.report.insert("errors", Array::fromStringList(plan.errors));
    plan.report.insert("ok", plan.errors.empty());
    QTextStream out(stdout);
    if (arguments.contains("--json"))
        out << QJsonDocument(plan.report).toJson();
    else
        out << plan.preview << (plan.errors.empty() ? "OK" : plan.errors.join('\n')) << "\n";
    return plan.errors.empty() ? 0 : 1;
}
} // namespace aoui::app::deps
