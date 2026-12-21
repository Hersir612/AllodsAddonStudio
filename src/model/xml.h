#pragma once

#include <QDomElement>
#include <QString>
#include <QXmlStreamWriter>

#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "base/fs_util.h"
#include "model/ref.h"
#include "model/text_ref.h"
#include "model/xdb_object.h"
#include "reflect/enum_names.h"
#include "reflect/meta.h"
#include "reflect/scalar_text.h"
#include "model/serialize_context.h"
#include "reflect/traits.h"

// The generic XDB (de)serializer -- the C++26 reflection equivalent of the C#
// XdbObject.Read/Write. A single pair of function templates walks any annotated
// aggregate's members with for_each_member and dispatches on the member type at
// compile time; there is no hand-written per-type code. A nullable SaveCtx/
// LoadCtx threads the href object graph through (null == verbatim round-trip).
namespace aoui::reflect::xml {

#if defined(__cpp_impl_reflection)
namespace meta = std::meta;
#endif
// (without reflection, `meta::info` below resolves to the parse-only stand-in
// aoui::reflect::meta from reflect/meta.h)

// qstr / scalarText / parseScalar live in reflect/scalar_text.h (shared with
// the inspector) and are visible here via the enclosing aoui::reflect namespace.

// ---- forward decls (mutual recursion through nested aggregates) ------------

template <typename T> void writeAggregate(QXmlStreamWriter& w, const T& obj, SaveCtx* ctx);
template <typename T> void readAggregate(const QDomElement& el, T& obj, LoadCtx* ctx);
template <typename T> [[nodiscard]] bool hasAnyValue(const T& obj);

// ---- write ----------------------------------------------------------------

template <typename V>
void writeRefElement(QXmlStreamWriter& w, const QString& name, const V& ref, SaveCtx* ctx) {
    if (ref.empty())
        return;
    QString href;
    if (ctx && ctx->emitRef && ref.target != nullptr)
        href = QString::fromStdString(ctx->emitRef(ctx->referrerDir, *ref.target, ref.href));
    else
        href = QString::fromStdString(ref.href);
    w.writeStartElement(name);
    w.writeAttribute(QStringLiteral("href"), href);
    w.writeEndElement();
}

template <typename V>
void writeNamedValue(QXmlStreamWriter& w, const QString& name, const V& value, SaveCtx* ctx) {
    if constexpr (ScalarLike<V>) {
        if constexpr (std::is_same_v<V, std::string>) {
            if (!value.empty())
                w.writeTextElement(name, scalarText(value));
        } else {
            w.writeTextElement(name, scalarText(value));
        }
    } else if constexpr (is_specialization_v<V, model::Ref>) {
        writeRefElement(w, name, value, ctx);
    } else if constexpr (std::is_same_v<V, model::TextRef>) {
        if (!value.empty()) {
            QString href;
            if (ctx && !value.isIngame && !value.directory.empty()) {
                // Non-throwing relative(): on error fall back to the stored href.
                std::error_code ec;
                const std::filesystem::path rel =
                    std::filesystem::relative(value.fullPath(), ctx->referrerDir, ec);
                href = ec ? QString::fromStdString(value.href)
                          : QString::fromStdString(io::pathToUtf8Generic(rel));
            } else {
                // An in-game ref is written under the game's own name, which is
                // exactly what `href` holds -- so the resolver is free to point
                // file/directory at wherever the resource was found on this
                // machine. `file` is the fallback for a TextRef assembled in
                // memory, which has no stored href.
                href = QString::fromStdString(value.href.empty() ? value.file : value.href);
            }
            w.writeStartElement(name);
            w.writeAttribute(QStringLiteral("href"), href);
            w.writeEndElement();
        }
    } else { // nested aggregate
        if (hasAnyValue(value)) {
            w.writeStartElement(name);
            writeAggregate(w, value, ctx);
            w.writeEndElement();
        }
    }
}

template <typename T>
void writeAggregate(QXmlStreamWriter& w, const T& obj, SaveCtx* ctx) {
    // Pass 1: XmlAttr members become attributes (must precede any child).
    reflect::for_each_member(obj, [&]<meta::info Mem>(const auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>() && has_annotation<XmlAttr, Mem>()) {
            const QString name = qstr(member_name<Mem>());
            if constexpr (is_specialization_v<V, std::optional>) {
                if (value.has_value())
                    w.writeAttribute(name, scalarText(*value));
            } else {
                w.writeAttribute(name, scalarText(value));
            }
        }
    });

    // Pass 2: everything else as child elements.
    reflect::for_each_member(obj, [&]<meta::info Mem>(const auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>() && !has_annotation<XmlAttr, Mem>()) {
            const QString name = qstr(member_name<Mem>());
            if constexpr (has_annotation<FileRef, Mem>() && std::is_same_v<V, std::string>) {
                if (!value.empty()) {
                    w.writeStartElement(name);
                    w.writeAttribute(QStringLiteral("href"), QString::fromStdString(value));
                    w.writeEndElement();
                }
            } else if constexpr (is_specialization_v<V, std::optional>) {
                if (value.has_value())
                    writeNamedValue(w, name, *value, ctx);
            } else if constexpr (is_specialization_v<V, std::vector>) {
                if (!value.empty()) {
                    w.writeStartElement(name);
                    for (const auto& item : value)
                        writeNamedValue(w, QStringLiteral("Item"), item, ctx);
                    w.writeEndElement();
                }
            } else {
                writeNamedValue(w, name, value, ctx);
            }
        }
    });
}

// True if any serialized member holds a value (the NotNullObject gate: empty
// nested aggregates are not written).
template <typename T>
[[nodiscard]] bool hasAnyValue(const T& obj) {
    bool any = false;
    reflect::for_each_member(obj, [&]<meta::info Mem>(const auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>()) {
            if (!any) {
                if constexpr (is_specialization_v<V, std::optional>)
                    any = value.has_value();
                else if constexpr (is_specialization_v<V, std::vector>)
                    any = !value.empty();
                else if constexpr (is_specialization_v<V, model::Ref>)
                    any = !value.empty();
                else if constexpr (std::is_same_v<V, model::TextRef>)
                    any = !value.empty();
                else if constexpr (std::is_same_v<V, std::string>)
                    any = !value.empty();
                else if constexpr (std::is_class_v<V>)
                    any = hasAnyValue(value);
                else
                    any = true;
            }
        }
    });
    return any;
}

// ---- read -----------------------------------------------------------------

// The target type T of a Ref<T> (for the load-time type-mismatch check).
template <typename>
struct ref_target;
template <typename U>
struct ref_target<model::Ref<U>> {
    using type = U;
};

template <typename V>
void readRef(const QDomElement& el, V& ref, LoadCtx* ctx) {
    ref.href = clearHref(el.attribute(QStringLiteral("href")).toStdString());
    if (ctx == nullptr || !ctx->resolveRef || ref.href.empty())
        return;
    ref.target = ctx->resolveRef(ctx->referrerDir, ref.href); // type-erased XdbObject*
    // Validate the resolved object is the type this Ref expects.
    if (ref.target != nullptr && ctx->onTypeMismatch) {
        constexpr std::string_view expected = type_identifier<typename ref_target<V>::type>();
        if (!ref.target->isA(expected))
            ctx->onTypeMismatch(ref.href, expected, *ref.target);
    }
}

// A scalar whose text is not a value of its type. An EMPTY text is not
// reported: `<Priority />` is how a file says "nothing here", and the default
// is the honest reading of it.
inline void reportBadValue(const LoadCtx* ctx, const QString& field, const QString& text) {
    if (ctx != nullptr && ctx->onBadValue && !text.trimmed().isEmpty())
        ctx->onBadValue(field, text);
}

template <typename V>
void readNamedValue(const QDomElement& el, V& out, LoadCtx* ctx) {
    if constexpr (ScalarLike<V>) {
        if (!parseScalar(out, el.text()))
            reportBadValue(ctx, el.tagName(), el.text());
    } else if constexpr (is_specialization_v<V, model::Ref>) {
        readRef(el, out, ctx);
    } else if constexpr (std::is_same_v<V, model::TextRef>) {
        out.href = clearHref(el.attribute(QStringLiteral("href")).toStdString());
        out.isIngame = !out.href.empty() && out.href.front() == '/';
        if (out.isIngame) {
            out.file = out.href;
        } else if (ctx && !out.href.empty()) {
            const std::filesystem::path full =
                (ctx->referrerDir / io::utf8ToPath(out.href)).lexically_normal();
            out.directory = full.parent_path();
            out.file = io::pathToUtf8(full.filename());
        } else if (!out.href.empty()) {
            out.file = io::pathToUtf8(io::utf8ToPath(out.href).filename());
        }
    } else { // nested aggregate
        readAggregate(el, out, ctx);
    }
}

template <typename T>
void readAggregate(const QDomElement& el, T& obj, LoadCtx* ctx) {
    reflect::for_each_member(obj, [&]<meta::info Mem>(auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (!has_annotation<SkipProperty, Mem>()) {
            const QString name = qstr(member_name<Mem>());
            if constexpr (has_annotation<FileRef, Mem>() && std::is_same_v<V, std::string>) {
                const QDomElement child = el.firstChildElement(name);
                if (!child.isNull())
                    value = clearHref(child.attribute(QStringLiteral("href")).toStdString());
            } else if constexpr (has_annotation<XmlAttr, Mem>()) {
                if (el.hasAttribute(name)) {
                    if constexpr (is_specialization_v<V, std::optional>) {
                        typename V::value_type tmp{};
                        // The attribute is PRESENT, so the optional is engaged
                        // either way -- with the default when the text is not
                        // a value (what this reader has always done, and what
                        // the next save then writes back).
                        const bool understood = parseScalar(tmp, el.attribute(name));
                        value = tmp;
                        if (!understood)
                            reportBadValue(ctx, name, el.attribute(name));
                    } else if (!parseScalar(value, el.attribute(name))) {
                        reportBadValue(ctx, name, el.attribute(name));
                    }
                }
            } else {
                const QDomElement child = el.firstChildElement(name);
                if (!child.isNull()) {
                    if constexpr (is_specialization_v<V, std::optional>) {
                        typename V::value_type tmp{};
                        readNamedValue(child, tmp, ctx);
                        value = std::move(tmp);
                    } else if constexpr (is_specialization_v<V, std::vector>) {
                        using U = typename V::value_type;
                        value.clear();
                        for (QDomElement item = child.firstChildElement(QStringLiteral("Item"));
                             !item.isNull(); item = item.nextSiblingElement(QStringLiteral("Item"))) {
                            U u{};
                            readNamedValue(item, u, ctx);
                            value.push_back(std::move(u));
                        }
                    } else {
                        readNamedValue(child, value, ctx);
                    }
                }
            }
        }
    });
}

// ---- path rebasing (Save As) ----------------------------------------------

// Move a directory that lives under `oldRoot` to the same relative spot under
// `newRoot`; paths outside oldRoot (or empty) are left untouched.
[[nodiscard]] inline std::filesystem::path rebaseDir(const std::filesystem::path& p,
                                                     const std::filesystem::path& oldRoot,
                                                     const std::filesystem::path& newRoot) {
    if (p.empty())
        return p;
    std::error_code ec;
    const std::filesystem::path rel = std::filesystem::relative(p, oldRoot, ec);
    if (ec || rel.empty())
        return p;
    const std::string s = io::pathToUtf8Generic(rel);
    if (s == ".." || s.starts_with("../"))
        return p; // outside oldRoot -- not ours to move
    return (newRoot / rel).lexically_normal();
}

// Reflectively rebase every filesystem path an object owns (its own directory
// and the directory of every inline TextRef) from oldRoot to newRoot. The
// XdbObject graph is walked one object at a time (each rebases its own
// directory); Refs point at other objects that are rebased on their own.
template <typename T>
void rebaseAggregate(T& obj, const std::filesystem::path& oldRoot,
                     const std::filesystem::path& newRoot) {
    for_each_member(obj, [&]<meta::info Mem>(auto& value) {
        using V = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<V, std::filesystem::path>) {
            value = rebaseDir(value, oldRoot, newRoot);
        } else if constexpr (std::is_same_v<V, model::TextRef>) {
            if (!value.isIngame)
                value.directory = rebaseDir(value.directory, oldRoot, newRoot);
        } else if constexpr (ScalarLike<V> || is_specialization_v<V, model::Ref>) {
            // scalars / strings / enums and Ref targets carry no path to rebase
        } else if constexpr (is_specialization_v<V, std::optional>) {
            using U = typename V::value_type;
            if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string>)
                if (value.has_value())
                    rebaseAggregate(*value, oldRoot, newRoot);
        } else if constexpr (is_specialization_v<V, std::vector>) {
            using U = typename V::value_type;
            if constexpr (std::is_same_v<U, model::TextRef>) {
                for (auto& e : value)
                    if (!e.isIngame)
                        e.directory = rebaseDir(e.directory, oldRoot, newRoot);
            } else if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string> &&
                                 !is_specialization_v<U, model::Ref>) {
                for (auto& e : value)
                    rebaseAggregate(e, oldRoot, newRoot);
            }
        } else if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string>) {
            rebaseAggregate(value, oldRoot, newRoot); // nested value aggregate (may hold TextRefs)
        }
    });
}

// ---- document level -------------------------------------------------------

// A document as text, and what the text could not carry.
//
// XML 1.0 has no spelling for most control characters, for U+FFFE/U+FFFF or
// for half a surrogate pair, and QXmlStreamWriter does not refuse such a
// string: it DROPS the character and goes on. The text still parses, so
// nothing downstream can tell that it is no longer what the model holds --
// except the writer itself, which says so since Qt 6.10. `loss` is that
// message; empty means the text is the model, character for character.
struct WrittenDocument {
    QString xml{};
    QString loss{};
};

[[nodiscard]] inline WrittenDocument writeDocumentChecked(const model::XdbObject& obj,
                                                          SaveCtx* ctx = nullptr) {
    QString body;
    QString loss;
    {
        QXmlStreamWriter w(&body);
        w.setAutoFormatting(true);
        w.setAutoFormattingIndent(-1); // one tab per level (negative == tabs)
        w.writeStartElement(qstr(obj.xdbType()));
        obj.writeBody(w, ctx);
        w.writeEndElement();
        if (w.hasError())
            loss = w.errorString();
    }
    // Match the original .NET XmlWriter empty-element spelling: "<X .../>"
    // carries a space before the slash. (A self-closing tag is the only place
    // "/>" occurs in our output.)
    body.replace(QStringLiteral("/>"), QStringLiteral(" />"));
    return {.xml = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n") + body +
                   QLatin1Char('\n'),
            .loss = std::move(loss)};
}

// The text alone, for the callers whose document never leaves the process (a
// snapshot, a diff, a clone): whatever it lost, both sides of them lost alike.
[[nodiscard]] inline QString writeDocument(const model::XdbObject& obj, SaveCtx* ctx = nullptr) {
    return writeDocumentChecked(obj, ctx).xml;
}

} // namespace aoui::reflect::xml

// Injects the three XdbObject overrides into a concrete model type, binding the
// runtime vtable slot to the compile-time reflection of *this exact type*
// (the CRTP-with-inheritance slicing trap is why this is per-type, not a base).
#define AOUI_XDB(Self)                                                                              \
    std::string_view xdbType() const override { return ::aoui::reflect::type_identifier<Self>(); } \
    bool isA(std::string_view typeName) const override {                                            \
        return ::aoui::reflect::type_is_a<Self>(typeName);                                          \
    }                                                                                              \
    void writeBody(QXmlStreamWriter& w, ::aoui::reflect::xml::SaveCtx* ctx) const override {        \
        ::aoui::reflect::xml::writeAggregate(w, static_cast<const Self&>(*this), ctx);              \
    }                                                                                              \
    void readBody(const QDomElement& e, ::aoui::reflect::xml::LoadCtx* ctx) override {              \
        ::aoui::reflect::xml::readAggregate(e, static_cast<Self&>(*this), ctx);                     \
    }                                                                                              \
    std::vector<std::unique_ptr<::aoui::reflect::PropertyNode>> propertyNodes() override {          \
        return ::aoui::reflect::buildProperties(static_cast<Self&>(*this));                         \
    }                                                                                              \
    void collectChildren(const ::aoui::reflect::ChildVisitor& visit) const override {               \
        ::aoui::reflect::collectChildRefs(static_cast<const Self&>(*this), visit);                  \
    }                                                                                              \
    void collectTextRefs(const ::aoui::reflect::TextRefVisitor& visit) const override {            \
        ::aoui::reflect::collectTextRefs(static_cast<const Self&>(*this), visit);                   \
    }                                                                                              \
    void diffFields(const ::aoui::model::XdbObject& other, const QString& path,                      \
                    std::vector<::aoui::reflect::FieldDelta>& out) const override {                  \
        if (const auto* o = dynamic_cast<const Self*>(&other))                                       \
            ::aoui::reflect::diffAggregate(static_cast<const Self&>(*this), *o, path, out);          \
    }                                                                                              \
    void rebasePaths(const std::filesystem::path& oldRoot, const std::filesystem::path& newRoot)    \
        override {                                                                                  \
        ::aoui::reflect::xml::rebaseAggregate(static_cast<Self&>(*this), oldRoot, newRoot);         \
    }
