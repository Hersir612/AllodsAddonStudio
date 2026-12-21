#include "app/OutputPane.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QStringList>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTime>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidgetAction>

#include "app/history_completer.h"
#include "app/output_filter.h"
#include "app/output_links.h"
#include "app/settings_util.h"

namespace aoui::app {

namespace {

using output::Category;
using output::Filter;
using output::FilterSpec;
using output::Level;

// Leaves under the pane's settings group (key() prefixes the group).
constexpr QLatin1StringView kDefaultGroup("output");
constexpr QLatin1StringView kZoomLeaf("zoom");
constexpr QLatin1StringView kWrapLeaf("wrap");
constexpr QLatin1StringView kMaxLinesLeaf("maxLines");
constexpr QLatin1StringView kRegexLeaf("filterRegex");
constexpr QLatin1StringView kCaseLeaf("filterCase");
constexpr QLatin1StringView kInvertLeaf("filterInvert");
constexpr QLatin1StringView kBeforeLeaf("filterBefore");
constexpr QLatin1StringView kAfterLeaf("filterAfter");
constexpr QLatin1StringView kHiddenCategoriesLeaf("hiddenCategories");
constexpr QLatin1StringView kHistoryLeaf("filterHistory");

constexpr int kMaxLinesDefault = 10000;
constexpr int kContextMax = 20;
constexpr int kZoomMin = -6;
constexpr int kZoomMax = 20;
constexpr int kZoomStep = 1;

// The colours the log has always used for its two louder levels.
constexpr auto kWarningColour = "#e65100";
constexpr auto kErrorColour = "#c62828";

// Settings spell categories out in Latin, whatever the UI language.
[[nodiscard]] QString categoryKey(Category category) {
    switch (category) {
        case Category::Editor:
            return QStringLiteral("editor");
        case Category::Emulator:
            return QStringLiteral("emulator");
        case Category::Addon:
            return QStringLiteral("addon");
        case Category::Tools:
            return QStringLiteral("tools");
        case Category::Plugins:
            return QStringLiteral("plugins");
        }
    return QStringLiteral("editor");
}

[[nodiscard]] QString categoryTitle(Category category) {
    switch (category) {
        case Category::Editor:
            return OutputPane::tr("Editor");
        case Category::Emulator:
            return OutputPane::tr("Emulator");
        case Category::Addon:
            return OutputPane::tr("Addon messages");
        case Category::Tools:
            return OutputPane::tr("External tools");
        case Category::Plugins:
            return OutputPane::tr("Plugins");
        }
    return {};
}

// An anchor's href carries the link itself: `<line>|<absolute path>`. Blocks
// beyond the size limit are dropped by the document, and a side table of
// links would only grow.
[[nodiscard]] QString encodeHref(const output::LinkSpec& link) {
    return QString::number(link.line) + QLatin1Char('|') + link.file;
}

[[nodiscard]] std::optional<std::pair<QString, int>> decodeHref(const QString& href) {
    const qsizetype bar = href.indexOf(QLatin1Char('|'));
    if (bar <= 0)
        return std::nullopt;
    bool numeric = false;
    const int line = href.first(bar).toInt(&numeric);
    if (!numeric)
        return std::nullopt;
    return std::make_pair(href.sliced(bar + 1), line);
}

} // namespace

// The text view: read-only, links under the mouse, Ctrl+wheel zoom. The pane
// hears about clicks and zoom through callbacks -- the view has nothing of
// its own to say that would need a signal.
class OutputPane::View : public QPlainTextEdit {
public:
    using LinkHandler = std::function<void(const QString& file, int line)>;
    using ZoomHandler = std::function<void(int steps)>;

    View(LinkHandler onLink, ZoomHandler onZoom, QWidget* parent)
        : QPlainTextEdit(parent), m_onLink(std::move(onLink)), m_onZoom(std::move(onZoom)) {
        setReadOnly(true);
        setUndoRedoEnabled(false);
        viewport()->setMouseTracking(true);
    }

    // What a click on `href` does, shared with the pane's keyboard path.
    void follow(const QString& href) const {
        if (const auto decoded = decodeHref(href))
            m_onLink(decoded->first, decoded->second);
    }

protected:
    void mouseMoveEvent(QMouseEvent* e) override {
        QPlainTextEdit::mouseMoveEvent(e);
        viewport()->setCursor(anchorAt(e->pos()).isEmpty() ? Qt::IBeamCursor
                                                           : Qt::PointingHandCursor);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        // A release that ends a drag is a selection, not a click.
        const bool click = e->button() == Qt::LeftButton && !textCursor().hasSelection();
        QPlainTextEdit::mouseReleaseEvent(e);
        if (click)
            follow(anchorAt(e->pos()));
    }

    void wheelEvent(QWheelEvent* e) override {
        if ((e->modifiers() & Qt::ControlModifier) != 0) {
            m_onZoom(e->angleDelta().y() > 0 ? kZoomStep : -kZoomStep);
            e->accept();
            return;
        }
        QPlainTextEdit::wheelEvent(e);
    }

private:
    LinkHandler m_onLink;
    ZoomHandler m_onZoom;
};

OutputPane::OutputPane(QWidget* parent) : OutputPane(kDefaultGroup, parent) {}

OutputPane::OutputPane(QLatin1StringView settingsGroup, QWidget* parent)
    : QWidget(parent),
      m_view(new View([this](const QString& file, int line) { emit linkActivated(file, line); },
                      [this](int steps) { zoomBy(steps); }, this)),
      m_filterEdit(new QLineEdit(this)), m_optionsBtn(new QToolButton(this)),
      m_categoriesBtn(new QToolButton(this)), m_discardedLabel(new QLabel(this)),
      m_settingsGroup(settingsGroup) {
    const QSettings settings;
    m_maxLines = std::max(1, settings.value(key(kMaxLinesLeaf), kMaxLinesDefault).toInt());
    m_view->setMaximumBlockCount(m_maxLines);
    m_zoom = std::clamp(settings.value(key(kZoomLeaf), 0).toInt(), kZoomMin, kZoomMax);
    if (m_zoom > 0)
        m_view->zoomIn(m_zoom);
    else if (m_zoom < 0)
        m_view->zoomOut(-m_zoom);
    m_view->setLineWrapMode(settings.value(key(kWrapLeaf), false).toBool()
                                ? QPlainTextEdit::WidgetWidth
                                : QPlainTextEdit::NoWrap);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QWidget::customContextMenuRequested, this, &OutputPane::showContextMenu);

    m_spec.regex = settings.value(key(kRegexLeaf), false).toBool();
    m_spec.caseSensitive = settings.value(key(kCaseLeaf), false).toBool();
    m_spec.inverted = settings.value(key(kInvertLeaf), false).toBool();
    m_spec.before = std::clamp(settings.value(key(kBeforeLeaf), 0).toInt(), 0, kContextMax);
    m_spec.after = std::clamp(settings.value(key(kAfterLeaf), 0).toInt(), 0, kContextMax);
    const QStringList hidden = settings.value(key(kHiddenCategoriesLeaf)).toStringList();
    for (int i = 0; i < output::kCategoryCount; ++i) {
        const auto category = static_cast<Category>(i);
        if (hidden.contains(categoryKey(category)))
            m_spec.categories &= ~output::categoryBit(category);
    }

    buildToolbar();

    m_discardedLabel->hide();
    m_discardedLabel->setStyleSheet(QStringLiteral("color: palette(mid); padding: 0 2px;"));

    auto* zoomIn = new QShortcut(QKeySequence::ZoomIn, this);
    zoomIn->setContext(Qt::WidgetWithChildrenShortcut);
    connect(zoomIn, &QShortcut::activated, this, [this] { zoomBy(kZoomStep); });
    auto* zoomInEquals = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Equal), this);
    zoomInEquals->setContext(Qt::WidgetWithChildrenShortcut);
    connect(zoomInEquals, &QShortcut::activated, this, [this] { zoomBy(kZoomStep); });
    auto* zoomOut = new QShortcut(QKeySequence::ZoomOut, this);
    zoomOut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(zoomOut, &QShortcut::activated, this, [this] { zoomBy(-kZoomStep); });
    auto* zoomReset = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_0), this);
    zoomReset->setContext(Qt::WidgetWithChildrenShortcut);
    connect(zoomReset, &QShortcut::activated, this, [this] { zoomBy(-m_zoom); });

    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(2);
    m_sources = new QComboBox(this);
    m_sources->setObjectName("outputSources");
    m_sources->setToolTip(tr("Filter by addon"));
    m_sources->addItem(tr("All addons"));
    m_sources->hide();
    connect(m_sources, &QComboBox::currentIndexChanged, this, [this] { refilter(); });
    toolbar->addWidget(m_sources);
    toolbar->addWidget(m_filterEdit, 1);
    toolbar->addWidget(m_optionsBtn);
    toolbar->addWidget(m_categoriesBtn);

    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(2, 2, 2, 2);
    box->setSpacing(2);
    box->addLayout(toolbar);
    box->addWidget(m_view, 1);
    box->addWidget(m_discardedLabel);

    recompile();
}

QString OutputPane::key(QLatin1StringView leaf) const {
    return m_settingsGroup + u'/' + leaf;
}

void OutputPane::buildToolbar() {
    m_filterEdit->setPlaceholderText(tr("Filter output…"));
    m_filterEdit->setClearButtonEnabled(true);
    attachHistory(*m_filterEdit, key(kHistoryLeaf));
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (m_syncingToolbar)
            return;
        m_spec.pattern = text;
        recompile();
        refilter();
    });

    // The options popup: how the pattern is read, and how much of the
    // neighbourhood a match shows.
    m_optionsBtn->setText(tr("Options"));
    m_optionsBtn->setToolTip(tr("How the filter reads its pattern, and how many lines of "
                                "context to show around each match"));
    m_optionsBtn->setPopupMode(QToolButton::InstantPopup);
    auto* options = new QMenu(m_optionsBtn);
    m_optionsBtn->setMenu(options);
    const auto flag = [this, options](const QString& title, bool FilterSpec::*field) {
        QAction* action = options->addAction(title);
        action->setCheckable(true);
        action->setChecked(m_spec.*field);
        connect(action, &QAction::toggled, this, [this, field](bool on) {
            if (m_syncingToolbar)
                return;
            m_spec.*field = on;
            saveFilterSettings();
            recompile();
            refilter();
        });
        return action;
    };
    m_actRegex = flag(tr("Regular expression"), &FilterSpec::regex);
    m_actCase = flag(tr("Case sensitive"), &FilterSpec::caseSensitive);
    m_actInvert = flag(tr("Show non-matching lines"), &FilterSpec::inverted);
    options->addSeparator();
    const auto context = [this, options](const QString& title, int FilterSpec::*field) {
        auto* host = new QWidget(options);
        auto* row = new QHBoxLayout(host);
        row->setContentsMargins(8, 2, 8, 2);
        auto* spin = new QSpinBox(host);
        spin->setRange(0, kContextMax);
        spin->setValue(m_spec.*field);
        row->addWidget(new QLabel(title, host), 1);
        row->addWidget(spin);
        auto* action = new QWidgetAction(options);
        action->setDefaultWidget(host);
        options->addAction(action);
        connect(spin, &QSpinBox::valueChanged, this, [this, field](int value) {
            if (m_syncingToolbar)
                return;
            m_spec.*field = value;
            saveFilterSettings();
            refilter();
        });
        return spin;
    };
    m_before = context(tr("Lines before a match"), &FilterSpec::before);
    m_after = context(tr("Lines after a match"), &FilterSpec::after);

    // The categories popup: which voices are heard.
    m_categoriesBtn->setText(tr("Categories"));
    m_categoriesBtn->setToolTip(tr("Which voices the log shows: the editor, the emulator, the "
                                   "addon, external tools"));
    m_categoriesBtn->setPopupMode(QToolButton::InstantPopup);
    auto* categories = new QMenu(m_categoriesBtn);
    m_categoriesBtn->setMenu(categories);
    for (int i = 0; i < output::kCategoryCount; ++i) {
        const auto category = static_cast<Category>(i);
        QAction* action = categories->addAction(categoryTitle(category));
        action->setCheckable(true);
        action->setChecked((m_spec.categories & output::categoryBit(category)) != 0U);
        connect(action, &QAction::toggled, this, [this, category](bool on) {
            if (m_syncingToolbar)
                return;
            if (on)
                m_spec.categories |= output::categoryBit(category);
            else
                m_spec.categories &= ~output::categoryBit(category);
            saveFilterSettings();
            recompile();
            refilter();
        });
        m_categoryActions.at(static_cast<std::size_t>(i)) = action;
    }
    categories->addSeparator();
    const auto setAll = [this](bool on) {
        FilterSpec spec = m_spec;
        spec.categories = on ? output::kAllCategories : 0U;
        setFilterSpec(spec);
    };
    categories->addAction(tr("All"), this, [setAll] { setAll(true); });
    categories->addAction(tr("None"), this, [setAll] { setAll(false); });
}

void OutputPane::setLinkResolver(output::LinkResolver resolver) { m_resolver = std::move(resolver); }

void OutputPane::setFileNameHint(const QString& baseName) { m_fileNameHint = baseName; }

void OutputPane::setMaxLines(int lines) {
    m_maxLines = std::max(1, lines);
    m_view->setMaximumBlockCount(m_maxLines);
}

int OutputPane::lineCount() const { return m_view->document()->blockCount(); }

int OutputPane::visibleLineCount() const {
    int visible = 0;
    for (QTextBlock block = m_view->document()->firstBlock(); block.isValid(); block = block.next())
        if (block.isVisible())
            ++visible;
    return visible;
}

QString OutputPane::plainText() const { return m_view->toPlainText(); }

QPlainTextEdit* OutputPane::view() const { return m_view; }

bool OutputPane::acceptsSource(const QTextBlock& block) const {
    return m_sources->currentIndex() <= 0 ||
           block.blockFormat().property(QTextFormat::UserProperty).toString() ==
               m_sources->currentData().toString();
}

void OutputPane::append(const OutputLine& line, const QString& source) {
    if (!source.isEmpty() && m_sources->findData(source) < 0) {
        m_sources->addItem(source, source);
        m_sources->show();
    }
    QTextDocument* const doc = m_view->document();
    QScrollBar* const bar = m_view->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum();
    const int firstNewBlock = doc->isEmpty() ? 0 : doc->blockCount();

    const int state = output::packState({.level = line.level, .category = line.category});
    QTextCharFormat base;
    if (line.level == Level::Error)
        base.setForeground(QColor(QString::fromLatin1(kErrorColour)));
    else if (line.level == Level::Warning)
        base.setForeground(QColor(QString::fromLatin1(kWarningColour)));
    QTextCharFormat linkFormat = base;
    linkFormat.setAnchor(true);
    linkFormat.setFontUnderline(true);
    linkFormat.setForeground(palette().link());

    QTextCursor cursor(doc);
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    const QStringList parts = line.text.split(QLatin1Char('\n'));
    for (qsizetype p = 0; p < parts.size(); ++p) {
        if (!doc->isEmpty()) {
            // The document drops its first block for this one once it is full.
            if (doc->blockCount() >= m_maxLines)
                ++m_discarded;
            cursor.insertBlock();
        }
        QTextBlockFormat format;
        if (!source.isEmpty())
            format.setProperty(QTextFormat::UserProperty, source);
        cursor.setBlockFormat(format);
        const QString& part = parts.at(p);
        if (p == 0)
            cursor.insertText(QTime::currentTime().toString(QStringLiteral("[hh:mm:ss] ")), base);
        qsizetype pos = 0;
        if (m_resolver) {
            for (const output::LinkSpec& link : output::findLinks(part, m_resolver)) {
                cursor.insertText(part.mid(pos, link.start - pos), base);
                QTextCharFormat here = linkFormat;
                here.setAnchorHref(encodeHref(link));
                cursor.insertText(part.mid(link.start, link.length), here);
                pos = link.start + link.length;
            }
        }
        cursor.insertText(part.mid(pos), base);
        cursor.block().setUserState(state);
    }
    cursor.endEditBlock();

    // Blocks the limit pushed out shift the numbering; count from the end instead.
    const int appended = static_cast<int>(parts.size());
    showNewBlocks(std::max(0, std::min(firstNewBlock, doc->blockCount() - appended)));
    updateDiscardedLabel();
    if (atBottom)
        bar->setValue(bar->maximum());
}

void OutputPane::grayOutOldContent() {
    QTextCursor cursor(m_view->document());
    cursor.select(QTextCursor::Document);
    QTextCharFormat dim;
    dim.setForeground(palette().color(QPalette::Disabled, QPalette::Text));
    cursor.mergeCharFormat(dim);
}

void OutputPane::clear() {
    m_view->clear();
    m_sources->setCurrentIndex(0);
    while (m_sources->count() > 1)
        m_sources->removeItem(m_sources->count() - 1);
    m_sources->hide();
    m_discarded = 0;
    updateDiscardedLabel();
}

void OutputPane::setFilterSpec(const FilterSpec& spec) {
    m_spec = spec;
    m_spec.before = std::clamp(m_spec.before, 0, kContextMax);
    m_spec.after = std::clamp(m_spec.after, 0, kContextMax);
    m_syncingToolbar = true;
    m_filterEdit->setText(m_spec.pattern);
    m_actRegex->setChecked(m_spec.regex);
    m_actCase->setChecked(m_spec.caseSensitive);
    m_actInvert->setChecked(m_spec.inverted);
    m_before->setValue(m_spec.before);
    m_after->setValue(m_spec.after);
    for (int i = 0; i < output::kCategoryCount; ++i)
        m_categoryActions.at(static_cast<std::size_t>(i))
            ->setChecked((m_spec.categories & output::categoryBit(static_cast<Category>(i))) != 0U);
    m_syncingToolbar = false;
    saveFilterSettings();
    recompile();
    refilter();
}

void OutputPane::recompile() {
    std::expected<Filter, QString> compiled = Filter::compile(m_spec);
    if (compiled) {
        m_filter = std::move(*compiled);
        m_filterError.reset();
        m_filterEdit->setStyleSheet({});
        m_filterEdit->setToolTip({});
        return;
    }
    // A pattern that cannot be read filters nothing -- the field says why,
    // and the categories still apply.
    m_filterError = compiled.error();
    FilterSpec fallback = m_spec;
    fallback.pattern.clear();
    fallback.regex = false;
    m_filter = Filter::compile(fallback).value_or(Filter{});
    m_filterEdit->setStyleSheet(QStringLiteral("QLineEdit { background: #5a2323; }"));
    m_filterEdit->setToolTip(tr("Not a valid regular expression: %1").arg(*m_filterError));
}

void OutputPane::refilter() {
    const QTextDocument* const doc = m_view->document();
    const bool passThrough = !m_filter || m_filter->isPassThrough();
    std::vector<QString> texts;
    std::vector<int> states;
    if (!passThrough) {
        texts.reserve(static_cast<std::size_t>(doc->blockCount()));
        states.reserve(static_cast<std::size_t>(doc->blockCount()));
        for (QTextBlock block = doc->firstBlock(); block.isValid(); block = block.next()) {
            texts.push_back(block.text());
            states.push_back(block.userState());
        }
    }
    const std::vector<bool> visible =
        passThrough ? std::vector<bool>() : output::visibleLines(*m_filter, texts, states);
    std::size_t i = 0;
    for (QTextBlock block = doc->firstBlock(); block.isValid(); block = block.next(), ++i)
        block.setVisible(acceptsSource(block) &&
                         (passThrough || (i < visible.size() && visible.at(i))));
    applyVisibility();
}

void OutputPane::showNewBlocks(int firstBlockNumber) {
    if (!m_filter || (m_filter->isPassThrough() && m_sources->currentIndex() == 0))
        return;
    const FilterSpec& spec = m_filter->spec();
    if (spec.before > 0 || spec.after > 0) {
        // Context reaches back into lines already placed; only a full pass
        // knows which of them a new match reveals.
        refilter();
        return;
    }
    const QTextDocument* const doc = m_view->document();
    for (QTextBlock block = doc->findBlockByNumber(firstBlockNumber); block.isValid();
         block = block.next())
        block.setVisible(acceptsSource(block) && m_filter->passes(block.text(), block.userState()));
    applyVisibility();
}

void OutputPane::applyVisibility() {
    // Block visibility is a layout property; the view learns of it the way
    // the old filter told it -- everything is dirty, repaint.
    QTextDocument* const doc = m_view->document();
    doc->markContentsDirty(0, doc->characterCount());
    m_view->viewport()->update();
}

void OutputPane::activateLinkAt(int blockNumber, int column) {
    const QTextBlock block = m_view->document()->findBlockByNumber(blockNumber);
    if (!block.isValid())
        return;
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const int start = fragment.position() - block.position();
        if (column >= start && column < start + fragment.length() &&
            fragment.charFormat().isAnchor()) {
            m_view->follow(fragment.charFormat().anchorHref());
            return;
        }
    }
}

void OutputPane::zoomBy(int steps) {
    const int target = std::clamp(m_zoom + steps, kZoomMin, kZoomMax);
    const int delta = target - m_zoom;
    if (delta > 0)
        m_view->zoomIn(delta);
    else if (delta < 0)
        m_view->zoomOut(-delta);
    m_zoom = target;
    QSettings settings;
    setValueWithDefault(settings, key(kZoomLeaf), m_zoom, 0);
}

void OutputPane::showContextMenu(const QPoint& pos) {
    const std::unique_ptr<QMenu> menu{m_view->createStandardContextMenu(pos)};
    menu->addSeparator();
    menu->addAction(tr("Clear"), this, [this] { clear(); });
    QAction* wrap = menu->addAction(tr("Wrap lines"));
    wrap->setCheckable(true);
    wrap->setChecked(m_view->lineWrapMode() != QPlainTextEdit::NoWrap);
    connect(wrap, &QAction::toggled, this, [this](bool on) {
        m_view->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
        QSettings settings;
        setValueWithDefault(settings, key(kWrapLeaf), on, false);
    });
    menu->addAction(tr("Save As…"), this, &OutputPane::saveAs);
    menu->addSeparator();
    menu->addAction(tr("Zoom In"), this, [this] { zoomBy(kZoomStep); });
    menu->addAction(tr("Zoom Out"), this, [this] { zoomBy(-kZoomStep); });
    menu->addAction(tr("Reset Zoom"), this, [this] { zoomBy(-m_zoom); });
    menu->exec(m_view->viewport()->mapToGlobal(pos));
}

void OutputPane::saveAs() {
    const QString suggested =
        QDir::home().filePath((m_fileNameHint.isEmpty() ? QStringLiteral("aas-output")
                                                        : QStringLiteral("aas-output-") +
                                                              m_fileNameHint) +
                              QStringLiteral(".txt"));
    const QString target = QFileDialog::getSaveFileName(this, tr("Save Output"), suggested,
                                                        tr("Text files (*.txt);;All files (*)"));
    if (target.isEmpty())
        return;
    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    file.write(m_view->toPlainText().toUtf8());
}

void OutputPane::saveFilterSettings() const {
    QSettings settings;
    setValueWithDefault(settings, key(kRegexLeaf), m_spec.regex, false);
    setValueWithDefault(settings, key(kCaseLeaf), m_spec.caseSensitive, false);
    setValueWithDefault(settings, key(kInvertLeaf), m_spec.inverted, false);
    setValueWithDefault(settings, key(kBeforeLeaf), m_spec.before, 0);
    setValueWithDefault(settings, key(kAfterLeaf), m_spec.after, 0);
    QStringList hidden;
    for (int i = 0; i < output::kCategoryCount; ++i) {
        const auto category = static_cast<Category>(i);
        if ((m_spec.categories & output::categoryBit(category)) == 0U)
            hidden.append(categoryKey(category));
    }
    setValueWithDefault(settings, key(kHiddenCategoriesLeaf), hidden, QStringList{});
}

void OutputPane::updateDiscardedLabel() {
    if (m_discarded <= 0) {
        m_discardedLabel->hide();
        return;
    }
    m_discardedLabel->setText(
        tr("%n earlier line(s) discarded — the log keeps the last %1.", "", m_discarded)
            .arg(m_maxLines));
    m_discardedLabel->show();
}

} // namespace aoui::app
