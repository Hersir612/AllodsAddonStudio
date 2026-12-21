#pragma once

#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

#include <QHash>
#include <QTextCharFormat>

#include <syntaxhighlighter.h>

namespace aoui::app {

// Lua syntax highlighting for the script editor. The lexical layer —
// keywords, strings, comments, numbers AND the folding regions — comes from
// KSyntaxHighlighting (MIT) with a palette-matched theme; on top of it this
// class colors known Allods API identifiers and wave-underlines the
// widget-name literals the cross-checker flagged.
class LuaHighlighter : public KSyntaxHighlighting::SyntaxHighlighter {
    Q_OBJECT

public:
    explicit LuaHighlighter(QTextDocument* document);

    // Unknown widget-name ranges, per block number: [(start, length)].
    // Replaces the previous set and rehighlights.
    void setUnknownRanges(QHash<int, std::vector<std::pair<int, int>>> ranges);

    // LSP diagnostic ranges, per block number: [(start, length, severity)]
    // (severity 1 = error, else warning). Same replace-and-rehighlight deal.
    void setLspRanges(QHash<int, std::vector<std::tuple<int, int, int>>> ranges);

    // Semantic-token overlays, per block number. Only the styles the lexical
    // layer cannot know are drawn: Parameter (italic), GlobalVariable
    // (accent color), Property (teal).
    enum class SemanticStyle : std::uint8_t { Parameter, GlobalVariable, Property };
    void setSemanticRanges(
        QHash<int, std::vector<std::tuple<int, int, SemanticStyle>>> ranges);

    // Re-pick the syntax theme for the current application palette (the
    // View ▸ Dark theme toggle swaps palettes at runtime).
    void updateTheme();

protected:
    void highlightBlock(const QString& text) override;
    void applyFormat(int offset, int length,
                     const KSyntaxHighlighting::Format& format) override;

private:
    QTextCharFormat m_api;
    QTextCharFormat m_unknown;
    QHash<int, std::vector<std::pair<int, int>>> m_unknownRanges;
    QHash<int, std::vector<std::tuple<int, int, int>>> m_lspRanges;
    QHash<int, std::vector<std::tuple<int, int, SemanticStyle>>> m_semanticRanges;
    QTextCharFormat m_lspError;
    QTextCharFormat m_lspWarning;
    QTextCharFormat m_semParameter;
    QTextCharFormat m_semGlobal;
    QTextCharFormat m_semProperty;
    // String/comment spans of the line currently being highlighted, recorded
    // by applyFormat — the API-identifier overlay must not fire inside them.
    std::vector<std::pair<int, int>> m_quiet;
};

} // namespace aoui::app
