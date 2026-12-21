#include "app/StartPage.h"

#include <memory>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QVBoxLayout>

namespace aoui::app {

namespace {

constexpr int kPageMargin = 32;
constexpr int kBlockSpacing = 14;
constexpr int kRowSpacing = 4;
constexpr int kColumnWidth = 560; // a readable measure; the page centres it
constexpr qreal kTitleScale = 1.6;

} // namespace

StartPage::StartPage(QWidget* parent)
    : QWidget(parent), m_recentBox(new QVBoxLayout), m_recentHeader(new QLabel(tr("Recent"), this)) {
    auto* column = new QWidget(this);
    column->setMaximumWidth(kColumnWidth);
    auto* box = new QVBoxLayout(column);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(kBlockSpacing);

    auto* title = new QLabel(tr("No addon is open"), column);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * kTitleScale);
    titleFont.setBold(true);
    title->setFont(titleFont);
    box->addWidget(title);

    auto* lead = new QLabel(
        tr("An addon is a folder with an AddonDesc.(UIAddon).xdb file in it. Open one, or "
           "create a new one — its widgets appear in the Tree on the left and on the canvas "
           "here."),
        column);
    lead->setWordWrap(true);
    box->addWidget(lead);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(kBlockSpacing);
    auto* open = new QPushButton(tr("Open Addon…"), column);
    open->setDefault(true);
    auto* create = new QPushButton(tr("New Addon…"), column);
    buttons->addWidget(open);
    buttons->addWidget(create);
    buttons->addStretch(1);
    box->addLayout(buttons);
    connect(open, &QPushButton::clicked, this, &StartPage::openAddonRequested);
    connect(create, &QPushButton::clicked, this, &StartPage::newAddonRequested);

    QFont headerFont = m_recentHeader->font();
    headerFont.setBold(true);
    m_recentHeader->setFont(headerFont);
    box->addWidget(m_recentHeader);
    m_recentBox->setSpacing(kRowSpacing);
    box->addLayout(m_recentBox);

    auto* stepsHeader = new QLabel(tr("Once an addon is open"), column);
    stepsHeader->setFont(headerFont);
    box->addWidget(stepsHeader);
    auto* steps = new QLabel(
        tr("<ol style=\"margin-left: -20px\">"
           "<li><b>Tree</b> (left) — every widget of the addon. Click one to select it; "
           "right-click for what can be done with it.</li>"
           "<li><b>Canvas</b> (here) — the same widgets as they look in the game. Click "
           "selects, drag moves, right-drag pans, Ctrl+wheel zooms.</li>"
           "<li><b>Properties</b> (right) — the fields of the selected widget. Double-click "
           "a value to change it.</li>"
           "<li><b>Sounds</b> (bottom) — the addon's sounds: add audio files and assign "
           "them to the selected widget.</li>"
           "<li><b>Emulator ▸ Run Addon</b> (F5) runs the addon's scripts right on the "
           "canvas.</li>"
           "</ol>"
           "Ctrl+K finds any widget, file or command by name."),
        column);
    steps->setWordWrap(true);
    steps->setTextFormat(Qt::RichText);
    box->addWidget(steps);
    box->addStretch(1);

    auto* page = new QHBoxLayout(this);
    page->setContentsMargins(kPageMargin, kPageMargin, kPageMargin, kPageMargin);
    page->addStretch(1);
    page->addWidget(column, 0, Qt::AlignTop);
    page->addStretch(1);

    setRecentFiles({});
}

void StartPage::setRecentFiles(const QStringList& files) {
    // takeAt() hands the item over, so it is owned here until the end of the
    // turn; the row widget under it is a child of this page and goes with a
    // deferred delete, as a button may well be the one whose click got us here.
    while (const std::unique_ptr<QLayoutItem> item{m_recentBox->takeAt(0)})
        if (QWidget* const row = item->widget())
            row->deleteLater();
    m_recentHeader->setVisible(!files.isEmpty());
    for (const QString& file : files) {
        const QFileInfo info(file);
        auto* row = new QPushButton(
            info.dir().dirName() + QStringLiteral("/") + info.fileName(), this);
        row->setFlat(true);
        row->setStyleSheet(QStringLiteral("text-align: left; padding: 2px 4px;"));
        row->setCursor(Qt::PointingHandCursor);
        if (info.exists()) {
            row->setToolTip(file);
            connect(row, &QPushButton::clicked, this, [this, file] { emit recentFileRequested(file); });
        } else {
            row->setEnabled(false);
            row->setToolTip(tr("%1 — no longer there").arg(file));
        }
        m_recentBox->addWidget(row);
    }
}

} // namespace aoui::app
