#include "render/text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QXmlStreamReader>

#include "io/text_file.h"
#include "model/value_types.h"
#include "model/widget_enums.h"
#include "model/widget_types.h"
#include "render/button_state.h"
#include "render/container_arrange.h"
#include "render/font_alias.h"
#include "render/game_stylesheet.h"
#include "render/inherit.h"
#include "render/text_line.h"

namespace aoui::render {

QString readTextFile(const std::filesystem::path& path) {
    // A BOM-less UTF-8 caption can also decode as valid but unrelated
    // UTF-16 code units. Use the same BOM detection as the text editor.
    return io::readTextFile(path).text;
}

QColor parseTextColor(QStringView hex) {
    if (hex.size() != 10 || !hex.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        return {255, 255, 255};
    bool ok = false;
    const uint v = hex.mid(2).toUInt(&ok, 16);
    if (!ok)
        return {255, 255, 255};
    return {static_cast<int>((v >> 16u) & 0xffu), static_cast<int>((v >> 8u) & 0xffu),
            static_cast<int>(v & 0xffu), static_cast<int>((v >> 24u) & 0xffu)};
}

Qt::Alignment parseAlignX(QStringView a) {
    if (a == u"center") return Qt::AlignHCenter;
    if (a == u"right")  return Qt::AlignRight;
    if (a == u"justify") return Qt::AlignJustify;
    return Qt::AlignLeft;
}

// An unknown word keeps what the widget already said rather than guessing.
Qt::Alignment parseAlignY(QStringView a, Qt::Alignment fallback) {
    if (a == u"top")
        return Qt::AlignTop;
    if (a == u"middle")
        return Qt::AlignVCenter;
    if (a == u"bottom")
        return Qt::AlignBottom;
    return fallback;
}

Qt::Alignment mapAlignY(const std::optional<model::WidgetTextStyleAlign>& a) {
    using A = model::WidgetTextStyleAlign;
    switch (a.value_or(A::ALIGNY_DEFAULT)) {
        case A::ALIGNY_MIDDLE: return Qt::AlignVCenter;
        case A::ALIGNY_BOTTOM: return Qt::AlignBottom;
        default:               return Qt::AlignTop;
    }
}

namespace detail {

QString placeholderValue(const model::WidgetTextView& tv, QStringView name,
                         const TextContext& ctx) {
    if (ctx.runtimeValue)
        if (const std::optional<QString> live = ctx.runtimeValue(tv, name))
            return *live;
    const model::WidgetTextView* defaultTagOwner = nullptr;
    for (const auto* p : prototypeChain(tv)) {
        const auto* view = dynamic_cast<const model::WidgetTextView*>(p);
        if (view == nullptr)
            continue;
        if (defaultTagOwner == nullptr && !view->DefaultTag.empty())
            defaultTagOwner = view;
        for (const auto& v : view->TextValues)
            if (name == QString::fromStdString(v.Tag))
                return readTextFile(v.TagValueFileRef.fullPath()).trimmed();
    }
    if (const auto it = ctx.strings.constFind(name.toString()); it != ctx.strings.constEnd())
        return it.value();
    if (defaultTagOwner != nullptr)
        return ctx.caption(QString::fromStdString(defaultTagOwner->DefaultTag));
    return {};
}

void applyStyleValue(TextStyle& s, QStringView key, QStringView value,
                     const FontAliasTable& fonts) {
    if (key == u"fontname") {
        const ResolvedFont f = fonts.resolve(value); // alias -> chain + bold/italic
        s.families = f.families;
        s.bold = f.bold;
        s.italic = f.italic;
    } else if (key == u"fontsize") {
        bool ok = false;
        const int px = value.toInt(&ok);
        if (ok && px > 0)
            s.pixelSize = px;
    } else if (key == u"color") {
        s.color = parseTextColor(value);
    } else if (key == u"alignx") {
        s.alignX = parseAlignX(value);
    } else if (key == u"aligny") {
        // The format's own vertical alignment, the sibling of alignx, and it
        // overrides the widget's TextStyle.Align the way alignx needs none to:
        // TetraMeter's rows declare no Align and say aligny="middle" here.
        s.alignY = parseAlignY(value, s.alignY);
    } else if (key == u"outline") {
        s.outline = std::max(0, value.toInt());
    } else if (key == u"shadow") {
        s.shadow = value.toInt() != 0;
    } else if (key == u"bold") {
        s.bold = value.toInt() != 0;
    } else if (key == u"italic") {
        s.italic = value.toInt() != 0;
    }
}

void applyInlineAttrs(TextStyle& s, const QXmlStreamAttributes& attrs,
                      const FontAliasTable& fonts) {
    for (const QXmlStreamAttribute& a : attrs)
        applyStyleValue(s, a.name(), a.value(), fonts);
}

void applyClassProps(TextStyle& s, const QHash<QString, QString>& props,
                     const FontAliasTable& fonts) {
    for (auto it = props.constBegin(); it != props.constEnd(); ++it)
        applyStyleValue(s, it.key(), it.value(), fonts);
}

} // namespace detail

namespace {

// White space as markup means it: the characters an author lays a format file
// out with. A no-break space is text, not layout, and is kept.
[[nodiscard]] constexpr bool isMarkupSpace(QChar ch) {
    return ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n';
}

void applyClipping(TextStyle& out, const model::WidgetTextStyle& style) {
    out.showClippedSymbol = style.showClippedSymbol.value_or(out.showClippedSymbol);
    out.showClippedLine = style.showClippedLine.value_or(out.showClippedLine);
    out.ellipsis = style.ellipsis.value_or(out.ellipsis);
}

} // namespace

ResolvedText resolveFormatMarkup(const QString& xml, const Substitute& substitute,
                                 const model::WidgetTextStyle& textStyle, const TextContext& ctx,
                                 const ClassLookup& classFor) {
    ResolvedText rt;
    applyClipping(rt.style, textStyle);
    rt.style.wrap = textStyle.multiline.value_or(false) && textStyle.wrapText.value_or(true);
    if (textStyle.lineSpacing && std::isfinite(*textStyle.lineSpacing) &&
        *textStyle.lineSpacing > 0.0F)
        rt.style.lineSpacing = *textStyle.lineSpacing;
    rt.style.alignY = mapAlignY(textStyle.Align);
    if (xml.isEmpty())
        return rt;

    // Every text starts from the game's `default` class (a context that knows
    // the game's sheet has it; a bare one changes nothing).
    detail::applyClassProps(rt.style, ctx.styles.properties(kDefaultTextClass), ctx.fonts);

    QXmlStreamReader xr(xml);
    QString out;
    enum class Element : std::uint8_t { Other, Value, Styled };
    std::vector<Element> elements;
    // True while `out` ends in white space that came from the MARKUP (or in a
    // <br/>): the next piece of markup must not add another.
    bool markupSpaceLast = true;
    // The styles of the <rs> spans the reader is inside, innermost last. Each
    // starts from the one around it, so a nested span keeps what it does not
    // set; the outermost starts from the root's.
    std::vector<TextStyle> open;
    std::vector<TextSpan> spans;
    // The first classed span's whole style: what the block's alignment,
    // wrapping, outline and shadow come from when spans differ (see below).
    std::optional<TextStyle> firstSpan;
    const auto append = [&out, &open, &spans](QStringView piece) {
        if (piece.isEmpty())
            return;
        if (!open.empty())
            spans.push_back(
                TextSpan{.start = out.size(), .length = piece.size(), .style = open.back()});
        out += piece;
    };
    // The markup's own characters. A format file is laid out for its author --
    // one tag a line, indented -- and the game reads that as HTML does: any
    // run of spaces, tabs and line ends is ONE space, and none at all at the
    // start of a line. Only <br/> breaks a line. (UniverseMeter's row is
    // `<r name="Index"/>. ` + CR LF + tabs + `<r name="Name"/>`, and the game
    // shows "1. Name" on one line.) What a placeholder substitutes is data and
    // is left exactly as it is.
    const auto appendMarkup = [&append, &markupSpaceLast](QStringView piece) {
        QString collapsed;
        collapsed.reserve(piece.size());
        for (const QChar ch : piece) {
            if (isMarkupSpace(ch)) {
                if (!markupSpaceLast)
                    collapsed += u' ';
                markupSpaceLast = true;
            } else {
                collapsed += ch;
                markupSpaceLast = false;
            }
        }
        append(collapsed);
    };
    const auto appendBreak = [&out, &spans, &append, &markupSpaceLast] {
        // The space the markup left before the break belongs to no line: it
        // would shift a centred or right-aligned one by half its width.
        if (markupSpaceLast && out.endsWith(u' ')) {
            if (!spans.empty() && spans.back().start + spans.back().length == out.size())
                --spans.back().length;
            out.chop(1);
        }
        append(u"\n");
        markupSpaceLast = true;
    };
    while (!xr.atEnd()) {
        switch (xr.readNext()) {
        case QXmlStreamReader::StartElement: {
            const auto name = xr.name();
            const auto attrs = xr.attributes();
            elements.push_back(Element::Other);
            if (elements.size() == 1) {
                detail::applyClassProps(rt.style, ctx.styles.properties(name), ctx.fonts);
                detail::applyClassProps(rt.style, ctx.styles.properties(attrs.value(u"class")),
                                        ctx.fonts);
                detail::applyInlineAttrs(rt.style, attrs, ctx.fonts);
            } else if (name == u"r") {
                elements.back() = Element::Value;
                const QString value = substitute(attrs.value(u"name"));
                append(value);
                if (!value.isEmpty())
                    markupSpaceLast = false;
            } else if (name == u"br") {
                appendBreak();
            } else if (name == u"rs" || name == u"span" || name == u"log" || name == u"html" ||
                       ctx.styles.contains(name)) {
                elements.back() = Element::Styled;
                TextStyle style = open.empty() ? rt.style : open.back();
                if (name != u"rs")
                    detail::applyClassProps(style, ctx.styles.properties(name), ctx.fonts);
                QString klass = attrs.value(u"class").toString();
                if (name == u"rs" && classFor) {
                    const auto key = attrs.value(u"name");
                    if (const auto live = classFor(key.isEmpty() ? QStringView{klass} : key))
                        klass = *live;
                }
                if (!klass.isEmpty())
                    detail::applyClassProps(style, ctx.styles.properties(klass), ctx.fonts);
                detail::applyInlineAttrs(style, attrs, ctx.fonts);
                if (!klass.isEmpty() && !firstSpan)
                    firstSpan = style;
                open.push_back(std::move(style));
            }
            break;
        }
            case QXmlStreamReader::EndElement:
                if (!elements.empty()) {
                    if (elements.back() == Element::Styled)
                        open.pop_back();
                    elements.pop_back();
                }
                break;
            case QXmlStreamReader::Characters:
                // Expanded ValuedText keeps the substituted data inside <r>.
                // Preserve repeated spaces, newlines and escaped literal markup.
                if (!elements.empty() && elements.back() == Element::Value) {
                    append(xr.text());
                    markupSpaceLast = false;
                } else {
                    appendMarkup(xr.text());
                }
                break;
            default:
                break;
        }
    }
    // Trimmed as it always was (QString::trimmed's notion of space), and the
    // spans move with the characters they cover.
    qsizetype lead = 0;
    while (lead < out.size() && out.at(lead).isSpace())
        ++lead;
    qsizetype end = out.size();
    while (end > lead && out.at(end - 1).isSpace())
        --end;
    rt.text = out.sliced(lead, end - lead);
    rt.valid = !rt.text.isEmpty();
    for (TextSpan& span : spans) {
        const qsizetype from = std::clamp<qsizetype>(span.start - lead, 0, rt.text.size());
        const qsizetype to =
            std::clamp<qsizetype>(span.start + span.length - lead, 0, rt.text.size());
        span.start = from;
        span.length = to - from;
    }
    // A span that covers nothing, or restyles nothing, is no span.
    std::erase_if(spans, [&rt](const TextSpan& span) {
        return span.length == 0 || span.style == rt.style;
    });
    if (spans.empty())
        return rt;

    // One style for every character -- the common case, a single <rs> round
    // the whole text -- is simply the widget's style, drawn exactly as a
    // single-style text always was.
    const bool alike = std::ranges::all_of(
        spans, [&spans](const TextSpan& span) { return span.style == spans.front().style; });
    qsizetype covered = 0;
    for (const TextSpan& span : spans)
        covered += span.length;
    if (alike && covered == rt.text.size()) {
        rt.style = spans.front().style;
        return rt;
    }
    // Styles that differ along the text (TargetInfoLine.txt colours each of
    // its three numbers): every span keeps its characters' look, and what
    // belongs to the block -- alignment, wrapping, outline, shadow -- comes,
    // as the whole style used to, from the first classed span.
    const TextStyle& block = firstSpan.value_or(spans.front().style);
    rt.style.alignX = block.alignX;
    rt.style.alignY = block.alignY;
    rt.style.wrap = block.wrap;
    rt.style.outline = block.outline;
    rt.style.shadow = block.shadow;
    rt.spans = std::move(spans);
    return rt;
}

ResolvedText resolveFormat(const model::TextRef& format, const Substitute& substitute,
                           const model::WidgetTextStyle& textStyle, const TextContext& ctx,
                           const ClassLookup& classFor) {
    if (format.empty())
        return resolveFormatMarkup(QString(), substitute, textStyle, ctx, classFor);
    return resolveFormatMarkup(readTextFile(format.fullPath()), substitute, textStyle, ctx,
                               classFor);
}

const model::TextRef& textViewFormat(const model::WidgetTextView& tv) {
    for (const auto* p : prototypeChain(tv))
        if (const auto* view = dynamic_cast<const model::WidgetTextView*>(p);
            view != nullptr && !view->FormatFileRef.empty())
            return view->FormatFileRef;
    return tv.FormatFileRef;
}

ResolvedText resolveText(const model::WidgetTextView& tv, const TextContext& ctx,
                         const model::WidgetTextStyle* overrides) {
    // `auto`, not `Substitute`: that alias is a function_ref, and binding one to
    // a temporary lambda would leave it dangling the moment this line ends.
    const auto substitute = [&tv, &ctx](QStringView name) {
        return detail::placeholderValue(tv, name, ctx);
    };
    const ClassLookup classFor = [&tv, &ctx](QStringView name) -> std::optional<QString> {
        // SetClassVal stores under "rs:<name>", which is where the binding
        // puts it; no run, no override, and the file's own class stands.
        if (!ctx.runtimeValue)
            return std::nullopt;
        return ctx.runtimeValue(tv, QStringLiteral("rs:") + name.toString());
    };
    // A format the run replaced wins over the widget's own file: SetFormat is
    // the addon saying "draw this instead", and nothing else can answer for it.
    const auto style = effectiveTextStyle(tv, overrides);
    if (ctx.runtimeFormat)
        if (const std::optional<QString> markup = ctx.runtimeFormat(tv))
            return resolveFormatMarkup(*markup, substitute, style, ctx, classFor);
    return resolveFormat(textViewFormat(tv), substitute, style, ctx, classFor);
}

ResolvedText resolveEditText(const model::WidgetEditBase& edit, const TextContext& ctx) {
    ResolvedText rt;
    if (!ctx.runtimeValue)
        return rt;
    // Stored under the empty tag: an edit box has no tag of its own, and no
    // real tag can be empty, so the two can never collide.
    const std::optional<QString> live = ctx.runtimeValue(edit, QStringView{});
    if (!live.has_value())
        return rt;
    rt.text = *live;
    applyClipping(rt.style, edit.TextStyle);
    rt.style.wrap = edit.TextStyle.wrapText.value_or(false);
    rt.style.alignY = mapAlignY(edit.TextStyle.Align);
    rt.valid = !rt.text.isEmpty();
    return rt;
}

ButtonCaption buttonCaption(const model::WidgetButton& button, ButtonStateSel state, int variant) {
    ButtonCaption caption;
    const model::WidgetButtonVariant* selected = nullptr;
    for (const auto* p : prototypeChain(button)) {
        const auto* source = dynamic_cast<const model::WidgetButton*>(p);
        if (source == nullptr)
            continue;
        if (caption.tag.isEmpty())
            caption.tag = QString::fromStdString(source->TextTag);
        // An instance can override just Reaction. Resolve the format through
        // the prototype chain independently of the local variant and its text.
        if (const auto* local = buttonVariantAt(*source, variant)) {
            if (!selected)
                selected = local;
            if (caption.format.empty()) {
                const auto& format = buttonStateOf(*local, state).FormatFileRef;
                caption.format = format.empty() ? local->StateNormal.FormatFileRef : format;
            }
        }
        if (!caption.format.empty() && !caption.tag.isEmpty())
            break;
    }
    if (selected != nullptr) {
        // Some XDBs (including ModernUI) point both fields at the same
        // template. The template is not a literal value for its own tag.
        const auto& value = selected->TextFileRef;
        if (!value.empty()) {
            const auto path = value.fullPath().lexically_normal();
            if (path != caption.format.fullPath().lexically_normal() &&
                path != selected->StateNormal.FormatFileRef.fullPath().lexically_normal())
                caption.value = value;
        }
    }
    return caption;
}

ResolvedText resolveButtonText(const model::WidgetButton& button, const TextContext& ctx,
                               ButtonStateSel state, int variant,
                               const model::WidgetTextStyle* overrides) {
    const auto caption = buttonCaption(button, state, variant);
    const auto substitute = [&](QStringView name) {
        // TextTag names exactly one placeholder; additional tags stay independent.
        if (ctx.runtimeValue) {
            if (const std::optional<QString> live = ctx.runtimeValue(button, name))
                return *live;
        }
        if (!caption.value.empty() && name == caption.tag)
            return readTextFile(caption.value.fullPath()).trimmed();
        return name == caption.tag ? ctx.caption(name) : ctx.strings.value(name.toString());
    };
    const auto style = effectiveTextStyle(button, overrides);
    if (ctx.runtimeFormat)
        if (const auto live = ctx.runtimeFormat(button))
            return resolveFormatMarkup(*live, substitute, style, ctx);
    return resolveFormat(caption.format, substitute, style, ctx);
}

namespace {

[[nodiscard]] ResolvedText resolveLine(const TextLine& line, const QString& format, QStringView tag,
                                       const model::WidgetTextStyle& style,
                                       const TextContext& ctx) {
    // WStrings use the container's format once per row. ValuedText already
    // contains all its substitutions, including any nested markup.
    const auto& xml = line.markup ? *line.markup : format;
    if (xml.isEmpty()) {
        ResolvedText plain;
        plain.text = line.text;
        plain.valid = !plain.text.isEmpty();
        plain.style.wrap = true;
        detail::applyClassProps(plain.style, ctx.styles.properties(kDefaultTextClass), ctx.fonts);
        return plain;
    }
    return resolveFormatMarkup(
        xml,
        [&](QStringView key) {
            if (line.markup)
                return QString{};
            return tag.isEmpty() || key == tag ? line.text : ctx.caption(key);
        },
        style, ctx);
}

} // namespace

ResolvedText resolveContainerText(const model::WidgetTextContainer& c, const TextContext& ctx) {
    const model::TextRef* file = &c.formatFileRef;
    QString tag;
    for (const auto* widget : prototypeChain(c)) {
        const auto* container = dynamic_cast<const model::WidgetTextContainer*>(widget);
        if (!container)
            continue;
        if (file->empty() && !container->formatFileRef.empty())
            file = &container->formatFileRef;
        if (tag.isEmpty())
            tag = QString::fromStdString(container->defaultTag);
    }
    model::WidgetTextStyle style;
    style.multiline = true;
    style.wrapText = true;
    if (ctx.runtimeLines) {
        const auto lines = ctx.runtimeLines(c);
        ResolvedText block;
        if (lines.empty())
            return block;
        block.rows.reserve(lines.size());
        block.rowInterval = effectiveElementsInterval(c);
        if (growthOf(effectiveArrangement(c)).axis == GrowthAxis::Vertical)
            block.rowExtent = fixedExtent(c);
        QString format;
        if (!file->empty() &&
            std::ranges::any_of(lines, [](const auto& line) { return !line.markup; }))
            format = readTextFile(file->fullPath());
        for (const auto& line : lines) {
            auto row = resolveLine(line, format, tag, style, ctx);
            if (!block.rows.empty())
                block.text += u'\n';
            block.text += row.text;
            block.valid |= row.valid;
            block.rows.push_back(std::move(row));
        }
        return block;
    }
    if (const auto size = fixedExtent(c);
        size && growthOf(effectiveArrangement(c)).axis == GrowthAxis::Vertical)
        style.lineSpacing = *size + effectiveElementsInterval(c);
    return resolveFormat(
        *file,
        [&ctx, &c, tag](QStringView name) {
            // The lines a run pushed are the container's whole content.
            if (ctx.runtimeValue)
                if (const std::optional<QString> live = ctx.runtimeValue(c, name))
                    return *live;
            return ctx.caption(tag.isEmpty() ? name.toString() : tag);
        },
        style, ctx);
}

} // namespace aoui::render
