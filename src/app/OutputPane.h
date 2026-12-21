#pragma once

#include <array>
#include <optional>

#include <QLatin1StringView>
#include <QString>
#include <QWidget>

#include "app/output_filter.h"
#include "app/output_links.h"

class QAction;
class QLabel;
class QLineEdit;
class QComboBox;
class QTextBlock;
class QPlainTextEdit;
class QSpinBox;
class QToolButton;

namespace aoui::app {

// One line for the Output dock: what was said, how loud, and by whom.
struct OutputLine {
    QString text;
    output::Level level = output::Level::Info;
    output::Category category = output::Category::Editor;
};

// The "Output" dock: the editor's log as a filterable, linkable, bounded
// text view (Qt Creator's output pane, sized to this editor).
//
// - Every `path:line` in a line is a link (output_links.h); a click lands in
//   the file through linkActivated, the same router the Problems dock uses.
// - The filter field takes a substring or a regular expression, with or
//   without case, straight or inverted, and shows N lines of context around
//   each match; the categories menu switches whole voices off (the editor,
//   the emulator, the addon, external tools). Every line carries its level
//   and category in its block state, so none of this parses prose.
// - The document is bounded: past `output/maxLines` the oldest lines go, and
//   a label says how many went rather than letting them vanish quietly.
// - grayOutOldContent() dims everything before a new run, so the new run's
//   lines are the ones that read as current.
// - Its settings (zoom, wrap, the filter, the hidden categories) live under
//   one QSettings group, "output" by default; a second pane elsewhere names
//   its own group so the two do not overwrite each other's filter.
class OutputPane : public QWidget {
    Q_OBJECT

public:
    explicit OutputPane(QWidget* parent = nullptr);
    OutputPane(QLatin1StringView settingsGroup, QWidget* parent);

    void append(const OutputLine& line, const QString& source = {});
    void grayOutOldContent();
    void clear();

    // How a path candidate becomes a link. Without one, nothing links.
    void setLinkResolver(output::LinkResolver resolver);
    // The base name Save As… proposes (the addon's, when one is open).
    void setFileNameHint(const QString& baseName);

    // The filter, programmatically; the toolbar follows.
    void setFilterSpec(const output::FilterSpec& spec);
    [[nodiscard]] const output::FilterSpec& filterSpec() const { return m_spec; }
    // Why the current pattern was refused, when it was (a bad regular expression).
    [[nodiscard]] const std::optional<QString>& filterError() const { return m_filterError; }

    void setMaxLines(int lines);
    [[nodiscard]] int discardedLines() const { return m_discarded; }
    [[nodiscard]] int lineCount() const;
    [[nodiscard]] int visibleLineCount() const;
    [[nodiscard]] QString plainText() const;
    [[nodiscard]] QPlainTextEdit* view() const;

    // Fires as a click on a link would (tests, and the keyboard some day).
    void activateLinkAt(int blockNumber, int column);

    void zoomBy(int steps); // font size steps; persisted

signals:
    void linkActivated(const QString& file, int line);

private:
    class View;

    void recompile();                       // m_spec -> m_filter (+ the field's error look)
    void refilter();                        // every block against the filter
    void showNewBlocks(int firstBlockNumber); // just the appended ones (no context)
    void applyVisibility();
    void buildToolbar();
    void showContextMenu(const QPoint& pos);
    void saveAs();
    void saveFilterSettings() const;
    void updateDiscardedLabel();
    [[nodiscard]] QString key(QLatin1StringView leaf) const; // "<group>/<leaf>" in QSettings

    [[nodiscard]] bool acceptsSource(const QTextBlock& block) const;
    QComboBox* m_sources = nullptr;
    View* m_view = nullptr;
    QLineEdit* m_filterEdit = nullptr;
    QToolButton* m_optionsBtn = nullptr;
    QToolButton* m_categoriesBtn = nullptr;
    QLabel* m_discardedLabel = nullptr;
    QAction* m_actRegex = nullptr;
    QAction* m_actCase = nullptr;
    QAction* m_actInvert = nullptr;
    QAction* m_actWrap = nullptr;
    QSpinBox* m_before = nullptr;
    QSpinBox* m_after = nullptr;
    std::array<QAction*, output::kCategoryCount> m_categoryActions = {};

    output::LinkResolver m_resolver;
    output::FilterSpec m_spec;
    std::optional<output::Filter> m_filter; // compiled from m_spec, or a pass-through when refused
    std::optional<QString> m_filterError;
    QString m_fileNameHint;
    QString m_settingsGroup;
    int m_maxLines = 0;
    int m_discarded = 0;
    int m_zoom = 0;
    bool m_syncingToolbar = false; // setFilterSpec drives the widgets; their signals must not drive back
};

} // namespace aoui::app
