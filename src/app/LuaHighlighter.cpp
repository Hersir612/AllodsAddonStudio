#include "app/LuaHighlighter.h"
#include <vector>
#include <utility>
#include <tuple>

#include <QColor>
#include <QGuiApplication>
#include <QPalette>

#include <definition.h>
#include <format.h>
#include <repository.h>
#include <theme.h>

#include "app/script_check.h"
#include "io/api_docs.h"
#include "syntaxhighlighter.h"

// The syntax definitions and color themes live in qrc's compiled into the
// static aoui_syntax lib — force their registration (outside any namespace,
// as Q_INIT_RESOURCE requires). An unnamed namespace is no way out: the macro
// expands to a block-scope `extern` declaration of the generated initializer,
// which would take that namespace's INTERNAL linkage and make the link fail
// looking for a symbol nobody defines (docs/guideline-exceptions.md#17).
// NOLINTNEXTLINE(misc-use-anonymous-namespace)
static void initSyntaxResources() {
    Q_INIT_RESOURCE(theme_data);
    Q_INIT_RESOURCE(aoui_syntax);
}

namespace aoui::app {

namespace {

// The process-wide definition/theme repository ("Repository is expensive,
// create only one" — its own docs). The custom path serves our bundled
// syntax set (:/aoui-syntax/syntax, incl. lua.xml from KDE upstream).
KSyntaxHighlighting::Repository& syntaxRepository() {
    static const bool resourcesReady = (initSyntaxResources(), true);
    Q_UNUSED(resourcesReady)
    static KSyntaxHighlighting::Repository repo;
    static const bool pathReady =
        (repo.addCustomSearchPath(QStringLiteral(":/aoui-syntax")), true);
    Q_UNUSED(pathReady)
    return repo;
}

// Styles inside which the API-identifier overlay must stay silent.
[[nodiscard]] bool isQuietStyle(KSyntaxHighlighting::Theme::TextStyle style) {
    using TS = KSyntaxHighlighting::Theme;
    switch (style) {
        case TS::Char:
        case TS::SpecialChar:
        case TS::String:
        case TS::VerbatimString:
        case TS::SpecialString:
        case TS::Comment:
        case TS::Documentation:
        case TS::Annotation:
        case TS::CommentVar:
        case TS::RegionMarker:
        case TS::Information:
        case TS::Warning:
        case TS::Alert:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool overlapsAny(const std::vector<std::pair<int, int>>& spans, int start,
                               int end) {
    for (const auto& [s, l] : spans)
        if (start < s + l && end > s)
            return true;
    return false;
}

} // namespace

LuaHighlighter::LuaHighlighter(QTextDocument* document)
    : KSyntaxHighlighting::SyntaxHighlighter(document) {
    m_api.setForeground(QColor(78, 201, 176));
    m_unknown.setUnderlineStyle(QTextCharFormat::WaveUnderline);
    m_unknown.setUnderlineColor(QColor(255, 80, 80));
    m_lspError.setUnderlineStyle(QTextCharFormat::WaveUnderline);
    m_lspError.setUnderlineColor(QColor(255, 80, 80));
    m_lspWarning.setUnderlineStyle(QTextCharFormat::WaveUnderline);
    m_lspWarning.setUnderlineColor(QColor(240, 175, 50));
    m_semParameter.setFontItalic(true);
    m_semGlobal.setForeground(QColor(220, 150, 70));
    m_semProperty.setForeground(QColor(70, 170, 160));
    setDefinition(syntaxRepository().definitionForName(QStringLiteral("Lua")));
    updateTheme();
}

void LuaHighlighter::updateTheme() {
    setTheme(syntaxRepository().themeForPalette(QGuiApplication::palette()));
    rehighlight();
}

void LuaHighlighter::setLspRanges(
    QHash<int, std::vector<std::tuple<int, int, int>>> ranges) {
    if (m_lspRanges == ranges)
        return;
    m_lspRanges = std::move(ranges);
    rehighlight();
}

void LuaHighlighter::setUnknownRanges(QHash<int, std::vector<std::pair<int, int>>> ranges) {
    if (m_unknownRanges == ranges)
        return;
    m_unknownRanges = std::move(ranges);
    rehighlight();
}

void LuaHighlighter::setSemanticRanges(
    QHash<int, std::vector<std::tuple<int, int, SemanticStyle>>> ranges) {
    if (m_semanticRanges == ranges)
        return;
    m_semanticRanges = std::move(ranges);
    rehighlight();
}

void LuaHighlighter::applyFormat(int offset, int length,
                                 const KSyntaxHighlighting::Format& format) {
    KSyntaxHighlighting::SyntaxHighlighter::applyFormat(offset, length, format);
    if (isQuietStyle(format.textStyle()))
        m_quiet.emplace_back(offset, length);
}

void LuaHighlighter::highlightBlock(const QString& text) {
    m_quiet.clear();
    // The lexical pass: theme formats, block states, folding regions.
    KSyntaxHighlighting::SyntaxHighlighter::highlightBlock(text);

    // Known Allods API identifiers, outside strings/comments. A Function-kind
    // symbol only counts when actually called (followed by '(') — plain words
    // like "Show" appear in ordinary code too.
    const io::ApiDocs& docs = io::ApiDocs::instance();
    for (qsizetype i = 0; i < text.size();) {
        if (!script::detail::identStart(text.at(i)) ||
            (i > 0 && script::detail::identChar(text.at(i - 1)))) {
            ++i;
            continue;
        }
        qsizetype end = i;
        while (end < text.size() && script::detail::identChar(text.at(end)))
            ++end;
        if (!overlapsAny(m_quiet, static_cast<int>(i), static_cast<int>(end))) {
            const QString ident = text.mid(i, end - i);
            if (const auto* sym = docs.symbol(ident);
                sym != nullptr && (sym->kind != io::ApiSymbolDoc::Kind::Function ||
                                   (end < text.size() && text.at(end) == u'('))) {
                QTextCharFormat fmt = format(static_cast<int>(i));
                fmt.setForeground(m_api.foreground());
                setFormat(static_cast<int>(i), static_cast<int>(end - i), fmt);
            }
        }
        i = end;
    }

    // Semantic-token overlays (only styles the lexer cannot know), drawn
    // before the wave underlines so diagnostics stay on top.
    if (const auto it = m_semanticRanges.constFind(currentBlock().blockNumber());
        it != m_semanticRanges.constEnd())
        for (const auto& [start, len, style] : *it) {
            if (overlapsAny(m_quiet, start, start + len))
                continue; // a token inside a string/comment span is stale
            QTextCharFormat fmt = format(start);
            switch (style) {
            case SemanticStyle::Parameter: fmt.merge(m_semParameter); break;
            case SemanticStyle::GlobalVariable: fmt.merge(m_semGlobal); break;
            case SemanticStyle::Property: fmt.merge(m_semProperty); break;
            }
            setFormat(start, len, fmt);
        }

    // The language server's diagnostics (errors red, the rest amber).
    if (const auto it = m_lspRanges.constFind(currentBlock().blockNumber());
        it != m_lspRanges.constEnd())
        for (const auto& [start, len, severity] : *it) {
            QTextCharFormat fmt = format(start);
            fmt.merge(severity == 1 ? m_lspError : m_lspWarning);
            setFormat(start, len, fmt);
        }
    // Keep mandatory Lua errors red even over an LSP warning.
    if (const auto it = m_unknownRanges.constFind(currentBlock().blockNumber());
        it != m_unknownRanges.constEnd())
        for (const auto& [start, len] : *it) {
            QTextCharFormat fmt = format(start);
            fmt.merge(m_unknown);
            setFormat(start, len, fmt);
        }
}

} // namespace aoui::app
