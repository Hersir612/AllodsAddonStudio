#include "app/validator.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include "app/issue.h"
#include "app/path_util.h"
#include "app/script_check.h"
#include "base/ascii.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "emu/screen_geometry.h"
#include "io/ascii_names.h"
#include "io/lua_analysis.h"
#include "io/project.h"
#include "io/script_path.h"
#include "model/ref.h"
#include "model/sounds.h"
#include "model/textures.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_layer.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"
#include "render/addon_context.h"
#include "render/inherit.h"
#include "render/layout.h"
#include "render/scene_build.h"
#include "render/text.h"

namespace aoui::app::validate {

namespace fs = std::filesystem;
namespace names = aoui::io::names;

namespace detail {
namespace {

QString nameOf(const model::Widget& w) {
    return w.Name.empty() ? QStringLiteral("(unnamed)") : QString::fromStdString(w.Name);
}

// The navigation target for a widget-scoped issue ("" when unnamed — an
// unnamed widget cannot be found in the tree by name).
QString targetOf(const model::Widget& w) {
    return QString::fromStdString(w.Name);
}

// exists(dir/name), with a case-insensitive filename fallback (addons are
// Windows-authored; hrefs often disagree in case on a case-sensitive FS).
bool fileExists(const fs::path& dir, const std::string& name) {
    std::error_code ec;
    if (name.empty())
        return false;
    if (fs::exists(dir / name, ec))
        return true;
    if (!fs::is_directory(dir, ec))
        return false;
    std::string want = name;
    for (char& c : want)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::string have = io::pathToUtf8(e.path().filename());
        for (char& c : have)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (have == want)
            return true;
    }
    return false;
}

void checkWidget(const model::Widget& w, std::vector<Issue>& out) {
    // A button needs at least one Variant somewhere in its chain to render/react.
    if (const auto* b = dynamic_cast<const model::WidgetButton*>(&w)) {
        const bool hasVariant = anyInChain(w, [](const model::Widget& p) {
            const auto* bp = dynamic_cast<const model::WidgetButton*>(&p);
            return bp != nullptr && !bp->Variants.empty();
        });
        if (!hasVariant)
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = QStringLiteral("Button"),
                 .message = QObject::tr("Button '%1' has no Variants (no state layers/reactions).")
                                .arg(nameOf(*b)),
                 .target = targetOf(*b)});
    }

    // An edit widget needs cursor + selection layers to work in-game.
    if (dynamic_cast<const model::WidgetEditBase*>(&w) != nullptr) {
        struct Req {
            const char* label;
            model::Ref<model::WidgetLayer> model::WidgetEditBase::*ref;
        };
        static constexpr std::array<Req, 3> kReq{{
            {.label = "Cursor1Layer", .ref = &model::WidgetEditBase::Cursor1Layer},
            {.label = "Cursor2Layer", .ref = &model::WidgetEditBase::Cursor2Layer},
            {.label = "selectionLayer", .ref = &model::WidgetEditBase::selectionLayer},
        }};
        for (const Req& r : kReq) {
            const bool set = anyInChain(w, [&](const model::Widget& p) {
                const auto* e = dynamic_cast<const model::WidgetEditBase*>(&p);
                return e != nullptr && !(e->*r.ref).empty();
            });
            if (!set)
                out.push_back({.severity = Issue::Severity::Warning,
                               .category = QStringLiteral("Edit widget"),
                               .message = QObject::tr("Edit widget '%1' is missing required %2.")
                                              .arg(nameOf(w), QString::fromLatin1(r.label)),
                               .target = targetOf(w)});
        }
    }

    // Duplicate Name among the widget's own (direct) children confuses :GetChild.
    std::unordered_set<std::string> seen;
    for (const auto& ref : w.Children) {
        const auto* c = dynamic_cast<const model::Widget*>(ref.target);
        if (c == nullptr || c->Name.empty())
            continue;
        if (!seen.insert(c->Name).second)
            out.push_back({.severity = Issue::Severity::Warning,
                           .category = QStringLiteral("Duplicate name"),
                           .message = QObject::tr("Widget '%1' has two children named '%2'.")
                                          .arg(nameOf(w), QString::fromStdString(c->Name)),
                           .target = QString::fromStdString(c->Name)});
    }
}

void checkTexture(const model::UITexture& t, std::vector<Issue>& out) {
    if (t.binaryFile.empty()) {
        out.push_back({.severity = Issue::Severity::Warning,
                       .category = QStringLiteral("Texture"),
                       .message = QObject::tr("UITexture in %1 has no binaryFile reference.")
                                      .arg(QString::fromStdString(t.file)),
                       .target = io::toQString(t.fullPath())});
    } else if (!fileExists(t.directory, t.binaryFile)) {
        out.push_back({.severity = Issue::Severity::Error,
                       .category = QStringLiteral("Missing texture"),
                       .message = QObject::tr("Texture binary not found: %1 (referenced by %2).")
                                      .arg(QString::fromStdString(t.binaryFile),
                                           QString::fromStdString(t.file)),
                       .target = io::toQString(t.fullPath())});
    }
}

// Flag a resource file name Allods can't safely load -- anything non-ASCII
// (a Cyrillic texture or "ported sound" name) -- and propose an ASCII rename.
void checkName(const std::string& name, const QString& what, std::vector<Issue>& out) {
    const QString n = QString::fromStdString(name);
    if (n.isEmpty() || !names::hasNonEnglish(n))
        return;
    out.push_back(
        {.severity = Issue::Severity::Error,
         .category = QStringLiteral("Non-English name"),
         .message = QObject::tr("%1 name '%2' contains non-English characters — Allods may fail "
                                "to load it or crash. Rename it to e.g. '%3'.")
                        .arg(what, n, names::toAsciiName(n))});
}

// Resource file names must be ASCII: the texture descriptor, its .bin, and the
// FMOD sound bank/project files.
void checkResourceNames(const model::XdbObject& obj, std::vector<Issue>& out) {
    if (const auto* t = dynamic_cast<const model::UITexture*>(&obj)) {
        checkName(t->file, QObject::tr("Texture"), out);
        checkName(t->binaryFile, QObject::tr("Texture binary"), out);
    }
    if (const auto* p = dynamic_cast<const model::FMODProject*>(&obj)) {
        checkName(p->file, QObject::tr("Sound project"), out);
        checkName(p->fmodProject.href, QObject::tr("Sound bank"), out);
        for (const model::TextRef& b : p->fmodBanks)
            checkName(b.href, QObject::tr("Sound bank"), out);
    }
}

// Lua script checks: every ScriptFileRefs entry must resolve, no duplicates, and
// every .lua on disk should be registered (the game only loads listed scripts).
// If a `luac` is on PATH its `-p` syntax check runs too -- as warnings, because
// the host Lua version may not match the client's.
//
// An entry naming `Foo.lua` is satisfied by a compiled `Foo.luac`, exactly as
// in the client (io::resolveScriptPath). Most published addons ship that way
// and park their sources in a folder the descriptor never lists, so neither
// the compiled substitution nor those sources may be reported as a problem.
void checkScripts(const model::UIAddon& addon, const fs::path& addonRoot,
                  const script::EditedScript& edited, std::vector<Issue>& out) {
    const QString cat = QObject::tr("Scripts");
    std::unordered_set<std::string> listed; // lowercased absolute paths
    const auto lowered = [](const fs::path& p) {
        std::string s = io::pathToUtf8(p.lexically_normal());
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    QString luac = QStandardPaths::findExecutable(QStringLiteral("luac5.1"));
    if (luac.isEmpty())
        luac = QStandardPaths::findExecutable(QStringLiteral("luac"));
    bool checkedBuffer = false;
    const auto checkSyntax = [&](const fs::path& file, const QString& shown) {
        if (luac.isEmpty() || base::canceled())
            return;
        const bool fromBuffer = edited.matches(file);
        if (fromBuffer) {
            if (checkedBuffer)
                return;
            checkedBuffer = true;
        }
        const auto target = io::toQString(file);
        QProcess p;
        p.start(luac, {QStringLiteral("-p"), fromBuffer ? QStringLiteral("-") : target});
        if (fromBuffer) {
            p.write(edited.text.toUtf8());
            p.closeWriteChannel();
        }
        if (!p.waitForFinished(5000) || p.exitStatus() != QProcess::NormalExit) {
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = cat,
                 .message =
                     QObject::tr("Syntax check failed for %1: %2").arg(shown, p.errorString()),
                 .target = target});
        } else if (p.exitCode() != 0) {
            auto err = QString::fromUtf8(p.readAllStandardError()).section(u'\n', 0, 0).trimmed();
            static const QRegularExpression location(QStringLiteral(":(\\d+):"));
            const int line = location.match(err).captured(1).toInt();
            if (fromBuffer)
                err.replace(QStringLiteral("stdin:"), shown + u':');
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = cat,
                 .message = QObject::tr("syntax (per %1): %2").arg(QFileInfo(luac).fileName(), err),
                 .target = target,
                 .line = line});
        }
    };
    std::unordered_set<std::string> compiledStems; // basenames served by bytecode
    int completed = 0;
    for (const model::TextRef& ref : addon.ScriptFileRefs) {
        if (base::canceled())
            return;
        if (base::currentJob())
            base::progress(io::toQString(ref.fullPath().filename()), ++completed,
                           static_cast<int>(addon.ScriptFileRefs.size()));
        if (ref.isIngame)
            continue; // in-game hrefs are not on disk
        const QString shown = QString::fromStdString(ref.href.empty() ? ref.file : ref.href);
        const std::optional<fs::path> resolved = io::resolveScriptPath(ref.fullPath());
        if (!resolved) {
            out.push_back({.severity = Issue::Severity::Error,
                           .category = cat,
                           .message = QObject::tr("script not found: %1").arg(shown),
                           .target = io::toQString(ref.fullPath())});
            continue;
        }
        const bool compiled = io::isCompiledScript(*resolved);
        if (compiled)
            compiledStems.insert(io::lowerAscii(io::pathToUtf8(ref.fullPath().stem())));
        // Duplicates are keyed by the file that actually loads; the declared
        // name is registered too so the unlisted-scan below knows about it.
        const bool firstUse = listed.insert(lowered(*resolved)).second;
        listed.insert(lowered(ref.fullPath()));
        if (!firstUse) {
            out.push_back({.severity = Issue::Severity::Warning,
                           .category = cat,
                           .message = QObject::tr("script listed twice: %1").arg(shown),
                           .target = io::toQString(ref.fullPath())});
        } else if (!compiled) {
            // luac parses source only; a dump would just make it complain.
            checkSyntax(*resolved, shown);
        }
    }
    // The editor also opens unlisted files and source copies shipped next
    // to bytecode. Check the visible edit without adding it to the load list.
    if (!edited.file.empty() && !checkedBuffer)
        checkSyntax(edited.file, io::toQString(edited.file.lexically_relative(addonRoot)));
    // .lua files on disk that AddonDesc never lists -> the game will not run them.
    std::error_code ec;
    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec) || !hasExtension(it->path(), ".lua"))
            continue;
        // A source whose compiled twin IS listed is the addon's own source copy,
        // not a script the author forgot to register.
        if (compiledStems.contains(io::lowerAscii(io::pathToUtf8(it->path().stem()))))
            continue;
        if (!listed.contains(lowered(it->path())))
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = cat,
                 .message = QObject::tr("%1 is not in ScriptFileRefs — the game will not load it")
                                .arg(QString::fromStdString(
                                    io::pathToUtf8(it->path().lexically_relative(addonRoot)))),
                 .target = io::toQString(it->path())});
    }
}

using base::toLower;

// Files under the addon that no loaded object references and no script mentions
// by name -- dead weight shipped by mistake (a texture whose widget was deleted,
// a leftover .bin). Only .xdb descriptors and .bin binaries are scanned. The
// script-mention guard keeps resources that Lua loads at runtime (by name, not
// through the XDB graph) from being flagged -- the common case in real addons.
void checkDeadResources(const std::unordered_set<model::XdbObject*>& reachableObjs,
                        const fs::path& addonRoot, const script::EditedScript& edited,
                        std::vector<Issue>& out) {
    const auto norm = [](const fs::path& p) { return toLower(io::pathToUtf8(p.lexically_normal())); };

    // Every file the loaded graph points at: each object's own .xdb + texture .bins.
    std::unordered_set<std::string> reachable;
    for (const model::XdbObject* o : reachableObjs) {
        if (o == nullptr || o->isIngame)
            continue;
        reachable.insert(norm(o->fullPath()));
        if (const auto* t = dynamic_cast<const model::UITexture*>(o); t != nullptr &&
                                                                      !t->binaryFile.empty())
            reachable.insert(norm(t->directory / io::utf8ToPath(t->binaryFile)));
    }

    // Concatenated lowercase Lua, for the runtime-reference guard (a resource
    // whose base name a script mentions is loaded by name -- not dead).
    std::string luaText;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (it->is_regular_file(ec) && hasExtension(it->path(), ".lua")) {
            if (edited.matches(it->path())) {
                luaText += toLower(edited.text.toUtf8().toStdString());
                continue;
            }
            QFile f(io::toQString(it->path()));
            if (f.open(QIODevice::ReadOnly))
                luaText += toLower(f.readAll().toStdString());
        }
    }

    for (fs::recursive_directory_iterator it(addonRoot, ec), end; it != end && !base::canceled();
         it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        const fs::path& p = it->path();
        if (!hasExtension(p, ".xdb") && !hasExtension(p, ".bin"))
            continue;
        if (reachable.contains(norm(p)))
            continue;
        // Base name = the part before the first dot ("Foo.(UITexture).xdb" -> "foo").
        const std::string stem = toLower(io::pathToUtf8(p.filename()));
        const std::string base = stem.substr(0, stem.find('.'));
        if (!base.empty() && luaText.find(base) != std::string::npos)
            continue; // referenced by a script at runtime
        out.push_back({.severity = Issue::Severity::Warning,
                       .category = QStringLiteral("Unused resource"),
                       .message = QObject::tr("%1 is not referenced by any widget or script")
                                      .arg(QString::fromStdString(
                                          io::pathToUtf8(p.lexically_relative(addonRoot)))),
                       .target = io::toQString(p)});
    }
}

// Keep the small window probe in physical pixels. XDB positions are normally
// virtual units and use the same reference scale as a resized emulator.
void checkLayout(const model::Widget& form, const render::TextContext& context,
                 std::vector<Issue>& out) {
    const emu::ScreenGeometry screen{.realWidth = 1280.0F, .realHeight = 1024.0F};
    const auto vw = screen.fullVirtualWidth();
    const auto vh = screen.fullVirtualHeight();
    render::LayoutOptions options;
    options.pixelScale.pixelsPerUnit = screen.pixelsPerUnit();
    options.visibilityPolicy = render::LayoutOptions::VisibilityPolicy::Honour;
    const auto lay = render::layoutWidget(form, vw, vh, options);
    for (const auto& item : lay.draws.texts()) {
        if (item.widget->isIngame)
            continue;
        const auto text = render::resolveTextFor(*item.widget, context, item.rect, options);
        const auto metrics = render::measureText(text, {double{item.rect.w}, double{item.rect.h}},
                                                 screen.pixelsPerUnit());
        for (const auto& reason :
             {metrics.clippedWidth ? QObject::tr("Text clipped horizontally") : QString{},
              metrics.clippedHeight ? QObject::tr("Insufficient text height") : QString{}})
            if (!reason.isEmpty())
                out.push_back({.severity = Issue::Severity::Warning,
                               .category = QStringLiteral("Text overflow"),
                               .message = reason + QStringLiteral(" — ") + nameOf(*item.widget),
                               .target = targetOf(*item.widget)});
    }
    std::vector<render::Rect> flagged;
    for (const render::Pick& p : lay.picks) {
        const render::Rect& r = p.rect;
        // Widgets a game prototype brings with it are laid out here but are not
        // the addon's to move (see the walk in validateAddon).
        if (r.w <= 0.0f || r.h <= 0.0f || p.widget == &form || p.widget->isIngame)
            continue;
        if (r.x + r.w > 0.0f && r.y + r.h > 0.0f && r.x < vw && r.y < vh)
            continue; // at least partially visible
        const auto containedIn = [&r](const render::Rect& o) {
            return r.x >= o.x && r.y >= o.y && r.x + r.w <= o.x + o.w &&
                   r.y + r.h <= o.y + o.h;
        };
        if (std::ranges::any_of(flagged, containedIn))
            continue;
        flagged.push_back(r);
        out.push_back(
            {.severity = Issue::Severity::Warning,
             .category = QStringLiteral("Off-screen"),
             .message = QObject::tr(
                            "Widget '%1' lies outside the %2×%3 virtual canvas (1280×1024 window).")
                            .arg(nameOf(*p.widget))
                            .arg(static_cast<int>(vw))
                            .arg(static_cast<int>(vh)),
             .target = targetOf(*p.widget)});
    }

    // Buttons whose pick rects overlap: the one drawn first can become
    // unclickable under the other.
    std::vector<const render::Pick*> buttons;
    for (const render::Pick& p : lay.picks)
        if (p.pickable && !p.widget->isIngame &&
            dynamic_cast<const model::WidgetButton*>(p.widget) != nullptr)
            buttons.push_back(&p);
    // Every unordered pair, as the tail of the list seen from each element --
    // subspan is what says the inner walk starts past the outer one.
    const std::span<const render::Pick* const> all{buttons};
    for (std::size_t i = 0; i < all.size(); ++i) {
        const render::Pick& first = *all.subspan(i).front();
        for (const render::Pick* const second : all.subspan(i + 1)) {
            const render::Rect& a = first.rect;
            const render::Rect& b = second->rect;
            const float ix = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
            const float iy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
            if (ix <= 0.0f || iy <= 0.0f)
                continue;
            const float smaller = std::min(a.w * a.h, b.w * b.h);
            if (smaller <= 0.0f || ix * iy < smaller * 0.5f)
                continue; // a slight touch is fine; half-covered is a defect
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = QStringLiteral("Overlapping buttons"),
                 .message = QObject::tr("Buttons '%1' and '%2' overlap by more than half — the one "
                                        "behind may be unclickable.")
                                .arg(nameOf(*first.widget), nameOf(*second->widget)),
                 .target = targetOf(*first.widget)});
        }
    }
}

// Every locale (textsGroups) should define the same string keys: a key missing
// from one locale renders empty for those players — invisible until someone
// switches the client language.
void checkLocales(const model::UIAddon& addon, std::vector<Issue>& out) {
    struct Group {
        QString label;
        const model::UIRelatedTexts* texts;
    };
    std::vector<Group> groups;
    for (const model::UIRelatedTextsGroup& g : addon.textsGroups) {
        const auto* t = dynamic_cast<const model::UIRelatedTexts*>(g.texts.target);
        if (t == nullptr)
            continue;
        QString label = QString::fromStdString(g.groupName);
        if (label.isEmpty())
            label = io::toQString(t->directory.filename()); // e.g. "rus" / "eng"
        groups.push_back({.label = label, .texts = t});
    }
    if (groups.size() < 2)
        return; // a single locale has nothing to diverge from
    const auto keyOf = [](const model::UITextResource& item) {
        return QString::fromStdString(item.name.empty() ? item.resource.file : item.name);
    };
    std::vector<QString> keys; // union, first-seen order (matches the Locales dock)
    QSet<QString> seenKeys;
    for (const Group& g : groups)
        for (const model::UITextResource& item : g.texts->items)
            if (const QString k = keyOf(item); !seenKeys.contains(k)) {
                seenKeys.insert(k);
                keys.push_back(k);
            }
    for (const Group& g : groups) {
        QSet<QString> have;
        for (const model::UITextResource& item : g.texts->items)
            have.insert(keyOf(item));
        QStringList missing;
        for (const QString& k : keys)
            if (!have.contains(k))
                missing << k;
        if (missing.isEmpty())
            continue;
        QString shown = QStringList(missing.mid(0, 5)).join(QStringLiteral(", "));
        if (missing.size() > 5)
            shown += QStringLiteral(", …");
        out.push_back({.severity = Issue::Severity::Warning,
                       .category = QStringLiteral("Locales"),
                       .message = QObject::tr("Locale '%1' is missing %2 string(s): %3")
                                      .arg(g.label)
                                      .arg(missing.size())
                                      .arg(shown)});
    }
}

// The root form is the interactive surface for its children. Stamping a prototype
// button under a MainForm does not touch the form's own flags, so a form left
// invisible or input-transparent renders the new button but never lets it be
// clicked -- exactly the "added a button, it never appeared / did nothing"
// report. These mirror the flags an addon author must set on a MainForm.
void checkForm(const model::Widget& form, std::vector<Issue>& out) {
    const QString cat = QObject::tr("Form");

    // An axis explicitly anchored LOW/HIGH/CENTER with no Size collapses the form
    // to zero there, so its children get no space and vanish in-game -- the exact
    // "added a button, it never appeared" case, where WIDGET_ALIGN_BOTH was
    // meant. Only an EXPLICIT align is flagged (an absent placement is left to the
    // game's default), and a form driven by a sizing widget is exempt.
    const bool sized = !form.Placement.sizingWidget.empty() || !form.Placement.sizingWidgets.empty();
    const auto axisCollapses = [&](const model::WidgetPlacement& a) {
        return a.Align.has_value() && *a.Align != model::WidgetAlign::WIDGET_ALIGN_BOTH && !sized &&
               a.Size.value_or(0.0f) <= 0.0f;
    };
    if (!form.Children.empty() &&
        (axisCollapses(form.Placement.X) || axisCollapses(form.Placement.Y)))
        out.push_back(
            {.severity = Issue::Severity::Error,
             .category = cat,
             .message =
                 QObject::tr(
                     "Form '%1' collapses to zero size (an axis is WIDGET_ALIGN_LOW/HIGH with "
                     "no Size) — its children will not be visible in-game. Use "
                     "WIDGET_ALIGN_BOTH (or set a Size).")
                     .arg(nameOf(form)),
             .target = targetOf(form)});

    if (!render::effectiveFlag(form, &model::Widget::Visible, render::WhenUnset::On))
        out.push_back(
            {.severity = Issue::Severity::Warning,
             .category = cat,
             .message = QObject::tr("Form '%1' has Visible=false — it and its children will not "
                                    "render in-game.")
                            .arg(nameOf(form)),
             .target = targetOf(form)});
    if (!hasInteractiveDescendant(form))
        return; // the input flags below only bite with clickable children
    if (render::effectiveFlag(form, &model::Widget::TransparentInput, render::WhenUnset::Off))
        out.push_back(
            {.severity = Issue::Severity::Warning,
             .category = cat,
             .message = QObject::tr("Form '%1' has TransparentInput=true — clicks pass through it, "
                                    "so its buttons never receive them. Set it to false.")
                            .arg(nameOf(form)),
             .target = targetOf(form)});
    if (!render::effectiveFlag(form, &model::Widget::PickChildrenOnly, render::WhenUnset::Off))
        out.push_back(
            {.severity = Issue::Severity::Warning,
             .category = cat,
             .message =
                 QObject::tr("Form '%1' has interactive children but PickChildrenOnly is not "
                             "true — set it so the child widgets are clickable.")
                     .arg(nameOf(form)),
             .target = targetOf(form)});
}

} // namespace
} // namespace detail

std::vector<Issue> validateAddon(model::XdbObject* root, const io::Project& project,
                                 const fs::path& editedFile, QStringView buffer) {
    std::vector<Issue> out;

    // 1. Fold in the loader's own diagnostics (missing/unknown/mismatched files).
    for (const io::Project::Diagnostic& d : project.diagnostics()) {
        using K = io::Project::Diagnostic::Kind;
        const Issue::Severity sev = io::Project::Diagnostic::isError(d.kind) &&
                                            d.kind != K::TypeMismatch
                                        ? Issue::Severity::Error
                                        : Issue::Severity::Warning;
        QString cat;
        switch (d.kind) {
            case K::MissingFile: cat = QObject::tr("Missing file"); break;
            case K::ParseError: cat = QObject::tr("Parse error"); break;
            case K::UnknownType: cat = QObject::tr("Unknown type"); break;
            case K::TypeMismatch: cat = QObject::tr("Type mismatch"); break;
            case K::SaveError: cat = QObject::tr("Save error"); break;
            case K::IngameUnresolved: cat = QObject::tr("Game resource"); break;
            case K::RepairedMarkup: cat = QObject::tr("Repaired markup"); break;
            case K::BadValue: cat = QObject::tr("Value not understood"); break;
        }
        out.push_back(
            {.severity = sev, .category = cat, .message = QString::fromStdString(d.detail)});
    }

    // 2. Semantic checks over every reachable object (once each).
    std::unordered_set<model::XdbObject*> seen;
    const auto walk = [&](this auto&& self, model::XdbObject* obj) -> void {
        if (obj == nullptr || !seen.insert(obj).second)
            return;
        // The game's own resources are reachable but not the author's to fix:
        // a Russian texture name or a missing .bin inside the client's tree is
        // not a finding about this addon. Walk through them for what hangs
        // below, judge only what the addon owns.
        if (!obj->isIngame) {
            if (const auto* w = dynamic_cast<const model::Widget*>(obj))
                detail::checkWidget(*w, out);
            if (const auto* t = dynamic_cast<const model::UITexture*>(obj))
                detail::checkTexture(*t, out);
            detail::checkResourceNames(*obj, out);
        }
        obj->collectChildren([&](const QString&, model::XdbObject* child) { self(child); });
    };
    walk(root);

    // 3. Script list + dead-resource checks (AddonDesc roots only, where a
    // meaningful addon directory exists to scan).
    if (const auto* addon = dynamic_cast<const model::UIAddon*>(root)) {
        const script::EditedScript edited{.file = editedFile, .text = buffer};
        detail::checkScripts(*addon, root->directory, edited, out);
        for (const auto& file : script::luaFilesUnder(root->directory)) {
            const auto source =
                edited.matches(file) ? buffer.toString() : script::readLuaSource(file);
            if (!source.contains(u"pcall"))
                continue;
            for (const auto& use : io::lua::violations(source, io::lua::policyFor(file, source))) {
                out.push_back(
                    {.severity = Issue::Severity::Error,
                     .category = QStringLiteral("Lua E.1"),
                     .message = QStringLiteral("%1:%2: %3")
                                    .arg(io::toQString(file.lexically_relative(root->directory)))
                                    .arg(use.line)
                                    .arg(io::lua::explanation(use.text)),
                     .target = io::toQString(file),
                     .mandatory = true,
                     .line = use.line});
            }
        }
        // Widget names the scripts look up as literals must exist somewhere:
        // in the XDB graph or assigned at runtime via SetName. Warnings — the
        // checker has no dataflow, and GetChildChecked may target a widget the
        // script builds by other means.
        for (const script::UnknownName& u :
             script::unknownNamesInScripts(root, root->directory, edited)) {
            out.push_back(
                {.severity = Issue::Severity::Warning,
                 .category = QObject::tr("Script widget names"),
                 .message = QObject::tr("%1:%2: %3(\"%4\") — no widget with this name in the addon")
                                .arg(QString::fromStdString(io::pathToUtf8(
                                         u.file.lexically_relative(root->directory))),
                                     QString::number(u.use.line), u.use.function, u.use.name),
                 .target = io::toQString(u.file),
                 .line = u.use.line});
        }
        detail::checkDeadResources(seen, root->directory, edited, out);
        detail::checkLocales(*addon, out);
        if (const auto* form = dynamic_cast<const model::Widget*>(addon->Form.target)) {
            detail::checkForm(*form, out);
            detail::checkLayout(*form, render::contextFromAddon(addon), out);
        }
    }
    return out;
}

} // namespace aoui::app::validate
