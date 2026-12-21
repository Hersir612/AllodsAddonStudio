#pragma once

#include <algorithm>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <QColor>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QString>
#include <QStringConverter>
#include <QStringList>
#include <QXmlStreamReader>
#include <Qt>

#include "base/fs_util.h"
#include "model/widget_types.h"
#include "render/button_state.h"
#include "render/font_alias.h"
#include "render/inherit.h" // buttonVariantAt: which variant a caption comes from
#include "render/stylesheet.h"
#include "render/text_line.h"

// Text resolution for text widgets. The original editor does not render text at
// all; this reproduces the game's data flow as far as a faithful preview needs:
// a format file (UTF-16LE XHTML) supplies the template, `<r name="TAG"/>`
// placeholders are substituted from the widget's tagged values (or DefaultTag),
// and the root element's inline attributes (class/color/fontname/fontsize/...)
// give the style, with `fontname` resolved through the font-alias table.
namespace aoui::render {

struct TextStyle {
    QStringList families;                 // fallback chain; empty => Qt default
    int pixelSize = 16;
    QColor color = QColor(255, 255, 255); // baked into the glyphs
    Qt::Alignment alignX = Qt::AlignLeft;
    Qt::Alignment alignY = Qt::AlignTop;
    bool wrap = false;
    bool showClippedSymbol = false;
    bool showClippedLine = true;
    bool ellipsis = true;
    float lineSpacing = 0.0F; // virtual pixels between lines; zero = font metrics
    int outline = 0;       // outline width in virtual px (0 = none)
    bool shadow = false;   // drop shadow
    bool bold = false;
    bool italic = false;

    [[nodiscard]] bool operator==(const TextStyle&) const = default;
};

// A run of the text drawn in a style of its own: an <rs class> span. What a
// span carries is the CHARACTER part of its class -- font, size, colour, bold,
// italic; alignment and wrapping belong to the whole block, and outline and
// shadow are drawn for the whole text from the widget's style.
struct TextSpan {
    qsizetype start = 0;
    qsizetype length = 0;
    TextStyle style{};
};

struct ResolvedText {
    QString text;
    TextStyle style;
    // The <rs class> spans that do not simply restyle everything. Empty for
    // the common case -- no span, or one span (or several alike) wrapping the
    // whole text, which is folded into `style` -- and then the text is drawn
    // exactly as a single-style text always was.
    std::vector<TextSpan> spans{};
    bool valid = false;
    // A runtime text container lays out one independent text block per element.
    // Its joined text remains available to inspectors and accessibility tools.
    std::vector<ResolvedText> rows{};
    float rowInterval = 0.0F;
    std::optional<float> rowExtent{};
};

struct TextMetrics {
    QRectF visible;
    bool clippedWidth = false;
    bool clippedHeight = false;
    qreal fullHeight = 0; // pixels, including lines outside the box
};

[[nodiscard]] TextMetrics measureText(const ResolvedText& text, QSizeF units, float scale);

// Shared glyph texture for the canvas and offscreen capture; scale converts
// virtual widget pixels (font, effects, line spacing) to device pixels.
[[nodiscard]] QImage rasterizeTextImage(const ResolvedText& text, int wPx, int hPx, float scale);

// Everything text resolution needs from the addon: the CSS classes and the
// localized strings (textsGroups), keyed by name.
struct TextContext {
    StyleSheet styles;
    QHash<QString, QString> strings;             // localized name -> string
    FontAliasTable fonts = FontAliasTable::builtin(); // fontname -> family chain
    // What a running addon has written into this widget (SetVal, PushBackText).
    // Asked before anything the descriptor says, so a preview shows the text
    // the script put there. Empty in the editor; the emulator sets it, and its
    // captured state must outlive the context.
    std::function<std::optional<QString>(const model::Widget&, QStringView)> runtimeValue;
    // The markup a running addon put on this widget with TextViewSafe::
    // SetFormat -- inline, not a file. Asked before FormatFileRef, for the same
    // reason runtimeValue is asked before the descriptor. Empty in the editor.
    std::function<std::optional<QString>(const model::Widget&)> runtimeFormat;

    // Borrows the current rows for the duration of a resolveContainerText call.
    std::function<std::span<const TextLine>(const model::Widget&)> runtimeLines;

    // A localized string by name, falling back to the key itself as a literal.
    [[nodiscard]] QString string(QStringView key) const {
        const auto it = strings.constFind(key.toString());
        return it != strings.constEnd() ? it.value() : key.toString();
    }

    // The caption a button or a text container shows for a tag nothing has
    // given a value. While editing, that is the tag itself -- it tells the
    // author which value belongs there. In a run it is nothing: the game draws
    // no text for a value no script has set, and a stray "button_label" on a
    // button is a thing the player never sees.
    [[nodiscard]] QString caption(QStringView key) const {
        if (!runtimeValue)
            return string(key);
        const auto it = strings.constFind(key.toString());
        return it != strings.constEnd() ? it.value() : QString{};
    }
};

// Read a UTF-16 (BOM-tagged) text file into a QString; empty on failure.
[[nodiscard]] QString readTextFile(const std::filesystem::path& path);

// "0xAARRGGBB" -> QColor (opaque white on a malformed value).
QColor parseTextColor(QStringView hex);

Qt::Alignment parseAlignX(QStringView a);

// A format's aligny ("top" / "middle" / "bottom"); `fallback` on anything else.
[[nodiscard]] Qt::Alignment parseAlignY(QStringView a, Qt::Alignment fallback);

Qt::Alignment mapAlignY(const std::optional<model::WidgetTextStyleAlign>& a);

namespace detail {

// The value substituted for `<r name="N"/>` on a text view: the widget-local
// tagged value's file content first, then the addon's localized string by name,
// then DefaultTag (resolved as a localized key, else literal).
[[nodiscard]] QString placeholderValue(const model::WidgetTextView& tv, QStringView name,
                         const TextContext& ctx);

void applyStyleValue(TextStyle& s, QStringView key, QStringView value,
                     const FontAliasTable& fonts);

void applyInlineAttrs(TextStyle& s, const QXmlStreamAttributes& attrs,
                      const FontAliasTable& fonts);

// Apply a stylesheet class's properties (looked up by the element's `class`).
void applyClassProps(TextStyle& s, const QHash<QString, QString>& props,
                     const FontAliasTable& fonts);

} // namespace detail

// Substitution for a `<r name="..."/>` placeholder. Non-owning: every caller
// passes a lambda that only needs to live for the resolveFormat call.
using Substitute = std::function_ref<QString(QStringView name)>;

// Resolve a format file into display text + style: read the UTF-16 XHTML, apply
// the root element's `class` (from the stylesheet) then its inline attributes,
// and substitute each placeholder. The widget's TextStyle supplies wrap/valign.
// Which CSS class a named <rs> span shows. A run rebinds these with
// SetClassVal( name, class ) -- ModernUI colours a stat value by class rather
// than by writing a colour into the text -- and the format file's own class
// attribute is the answer when no run has said otherwise.
using ClassLookup = std::function<std::optional<QString>(QStringView)>;

// The markup itself, already read. Split out of resolveFormat because a format
// does not always come from a file: TextViewSafe:SetFormat hands a running
// addon's markup straight to the widget, and it has to go through the same
// parser as the file would, or the two would drift.
ResolvedText resolveFormatMarkup(const QString& xml, const Substitute& substitute,
                                 const model::WidgetTextStyle& textStyle, const TextContext& ctx,
                                 const ClassLookup& classFor = {});

// A format that lives in a file. The editor's only case, and the run's default.
ResolvedText resolveFormat(const model::TextRef& format, const Substitute& substitute,
                           const model::WidgetTextStyle& textStyle, const TextContext& ctx,
                           const ClassLookup& classFor = {});

[[nodiscard]] const model::TextRef& textViewFormat(const model::WidgetTextView& tv);
ResolvedText resolveText(const model::WidgetTextView& tv, const TextContext& ctx = {},
                         const model::WidgetTextStyle* overrides = nullptr);

// What an edit box shows. Its content is not a format file with placeholders --
// it is whatever has been typed into it, which for the emulator means whatever
// a script wrote with SetText. Nothing else can answer for it, so an edit box
// with no run behind it draws nothing, exactly as the editor showed it before.
ResolvedText resolveEditText(const model::WidgetEditBase& edit, const TextContext& ctx = {});

// A button's caption for the previewed state; its single placeholder is filled
// from the button's TextTag (resolved as a localized key, else literal). The
// chosen state's FormatFileRef wins, falling back to StateNormal's.
ResolvedText resolveButtonText(const model::WidgetButton& button, const TextContext& ctx = {},
                               ButtonStateSel state = ButtonStateSel::Normal, int variant = 0,
                               const model::WidgetTextStyle* overrides = nullptr);
struct ButtonCaption {
    model::TextRef format{};
    QString tag{};
    model::TextRef value{};
};
[[nodiscard]] ButtonCaption buttonCaption(const model::WidgetButton& button, ButtonStateSel state,
                                          int variant);

// A scrollable text container's content; its placeholder is filled from
// defaultTag (localized key, else literal). Multiline + wrap by nature.
ResolvedText resolveContainerText(const model::WidgetTextContainer& c,
                                  const TextContext& ctx = {});

} // namespace aoui::render
