#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/fs_util.h"
#include "model/xdb_header.h"
#include "reflect/annotations.h"
#include "model/diff.h"
#include "model/inspect.h"
#include "model/serialize_context.h"

class QXmlStreamWriter;
class QDomElement;

namespace aoui::model {

namespace ar = aoui::reflect;

// Polymorphic base for every XDB resource (Widget, WidgetLayer, UIAddon, ...).
//
// Runtime type identity is what the C# original recovered with
// `this.GetType()` / `Type.GetType(rootTag)`. Here the concrete type provides
// it through these virtuals, which the CRTP helper XdbModel<Self> implements by
// forwarding to the compile-time reflective engine -- so no per-type Read/Write
// is ever hand-written.
class XdbObject {
protected:
    // Copy/move are for derived types only (C.67: no slicing through the base).
    XdbObject(const XdbObject&) = default;
    XdbObject(XdbObject&&) = default;
    XdbObject& operator=(const XdbObject&) = default;
    XdbObject& operator=(XdbObject&&) = default;

public:
    XdbObject() = default;
    virtual ~XdbObject() = default;

    // The "(Header)" sub-object, serialized first (prototype flag + link).
    XdbHeader Header;

    // Where this object lives. Not serialized (drives href math instead): see
    // the C# XdbObject.file/directory/isIngame.
    AOUI_ANNOTATE(ar::SkipProperty{}) std::string file;
    AOUI_ANNOTATE(ar::SkipProperty{}) std::filesystem::path directory;
    // A game resource rather than part of the addon: read-only, never written
    // back, and referenced by the absolute "/Mods/..." name the game knows it
    // by. Where it lives on THIS machine is `directory`/`file` like everything
    // else -- the stored href is what a save emits (see SaveCtx::emitRef), so
    // the two need not agree.
    AOUI_ANNOTATE(ar::SkipProperty{}) bool isIngame = false;

    // `file` is UTF-8; composing through io::utf8ToPath keeps non-ASCII names
    // intact on Windows (fs::path's narrow ctor decodes via the ACP there).
    // An in-game object that was never resolved to a file on disk has no
    // directory and carries the href in `file`, as the C# original does.
    [[nodiscard]] std::filesystem::path fullPath() const {
        return isIngame && directory.empty() ? io::utf8ToPath(file)
                                             : directory / io::utf8ToPath(file);
    }

    // Some resources (textures, FMOD/decal/vis templates) are referenced and
    // displayed but never written back by the editor (C# ShouldSave()).
    [[nodiscard]] virtual bool shouldSave() const { return true; }

    // Root element tag (unqualified concrete type name).
    [[nodiscard]] virtual std::string_view xdbType() const = 0;

    // Is this object's concrete type `typeName`, or derived from it? (Used to
    // filter Ref<T> candidates, where T is type-erased.)
    [[nodiscard]] virtual bool isA(std::string_view typeName) const = 0;

    // Reflective body (de)serialization of the concrete type's members.
    virtual void writeBody(QXmlStreamWriter& writer, ar::xml::SaveCtx* ctx) const = 0;
    virtual void readBody(const QDomElement& element, ar::xml::LoadCtx* ctx) = 0;

    // Reflective UI: a property tree for the inspector and the child-reference
    // edges for the object tree.
    [[nodiscard]] virtual std::vector<std::unique_ptr<ar::PropertyNode>> propertyNodes() = 0;
    virtual void collectChildren(const ar::ChildVisitor& visit) const = 0;

    // Every inline TextRef this object owns (format files, scripts, localized
    // texts) — the file payloads a cross-addon copy must carry along.
    virtual void collectTextRefs(const ar::TextRefVisitor& visit) const = 0;

    // Reflective field-level diff of this object against `other` (which the
    // caller guarantees to be the same concrete type); appends every differing
    // member to `out`. Used by the graph-level addon compare.
    virtual void diffFields(const XdbObject& other, const QString& path,
                            std::vector<ar::FieldDelta>& out) const = 0;

    // Move every filesystem path this object owns (its own directory + inline
    // TextRef directories) from oldRoot to newRoot (Save As graph rebase).
    virtual void rebasePaths(const std::filesystem::path& oldRoot,
                             const std::filesystem::path& newRoot) = 0;
};

} // namespace aoui::model
