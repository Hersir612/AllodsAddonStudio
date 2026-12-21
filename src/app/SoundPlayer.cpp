#include "app/SoundPlayer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QSlider>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include "app/addon_sounds.h"
#include "app/tasks.h"
#include "base/job.h"
#include "io/audio_decode.h"
#include "io/audio_player.h"
#include "io/bank_reader.h"
#include "io/fsb5.h"
#include "model/sounds.h"
#include "model/ui_related.h"

namespace aoui::app {

namespace {

// The source formats the importer decodes (io/audio_decode.h).
constexpr std::array<QLatin1StringView, 4> kAudioSuffixes{
    QLatin1StringView("wav"), QLatin1StringView("mp3"), QLatin1StringView("ogg"),
    QLatin1StringView("flac")};

constexpr int kNameColumn = 0;
constexpr int kEventColumn = 1;
constexpr int kUsesColumn = 2;
constexpr int kRowRole = Qt::UserRole + 1; // index into m_rows; group rows carry none
constexpr int kPanelMargin = 6;
constexpr int kListMinimumHeight = 60;

// QSlider works in int; clip frame counts that exceed it instead of truncating.
int clampedFrames(qint64 frames) {
    return static_cast<int>(std::min<qint64>(frames, std::numeric_limits<int>::max()));
}

// The FMOD project a tree selection references, plus the sample name that
// selection pins (empty = no preference, offer the whole bank).
struct BankSelection {
    const model::FMODProject* project = nullptr;
    QString sample;
};

BankSelection resolveBank(const model::XdbObject* obj) {
    if (obj == nullptr)
        return {};
    if (const auto* project = dynamic_cast<const model::FMODProject*>(obj))
        return {.project = project, .sample = {}};
    if (const auto* sound = dynamic_cast<const model::UIWidgetSound*>(obj)) {
        const auto* project = dynamic_cast<const model::FMODProject*>(sound->sound.project.target);
        // Sound2D.name is "project/sample"; the bank's name table stores the tail.
        return {.project = project,
                .sample = sounds::sampleOf(QString::fromStdString(sound->sound.name))};
    }
    if (const auto* related = dynamic_cast<const model::UIRelatedSounds*>(obj))
        for (const auto& item : related->Items)
            if (const auto* project =
                    dynamic_cast<const model::FMODProject*>(item.resource.project.target))
                return {.project = project, .sample = {}};
    return {};
}

bool isAudioFile(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return std::ranges::any_of(kAudioSuffixes,
                               [&suffix](QLatin1StringView known) { return suffix == known; });
}

QStringList localFilesOf(const QMimeData* mime) {
    QStringList out;
    if (mime == nullptr || !mime->hasUrls())
        return out;
    for (const QUrl& url : mime->urls())
        if (url.isLocalFile())
            out << url.toLocalFile();
    return out;
}

} // namespace

QString SoundPlayer::slotLabel(sounds::Slot slot) {
    switch (slot) {
    case sounds::Slot::Press:
        return tr("on press");
    case sounds::Slot::Over:
        return tr("on hover");
    case sounds::Slot::Show:
        return tr("on show");
    case sounds::Slot::Hide:
        return tr("on hide");
    }
    return {};
}

SoundPlayer::SoundPlayer(QWidget* parent)
    : QWidget(parent), m_player(new io::AudioPlayer(this)), m_context(new QLabel(this)),
      m_empty(new QLabel(this)), m_list(new QTreeWidget(this)), m_add(new QToolButton(this)),
      m_assign(new QToolButton(this)), m_copyLua(new QToolButton(this)),
      m_name(new QLabel(this)), m_samples(new QComboBox(this)),
      m_open(new QToolButton(this)), m_play(new QToolButton(this)), m_stop(new QToolButton(this)),
      m_seek(new QSlider(Qt::Horizontal, this)),
      m_clock(new QLabel(QStringLiteral("0:00 / 0:00"), this)) {
    setAcceptDrops(true);

    m_context->setWordWrap(true);
    m_context->setTextFormat(Qt::RichText);

    m_add->setText(tr("Add Sounds…"));
    m_add->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_add->setIcon(style()->standardIcon(QStyle::SP_FileDialogNewFolder));
    m_add->setToolTip(tr("Add audio files (wav, mp3, ogg, flac) to the addon's sound bank.\n"
                         "They can also be dropped onto this panel."));

    m_assign->setText(tr("Assign to Widget"));
    m_assign->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_assign->setPopupMode(QToolButton::InstantPopup);
    auto* assignMenu = new QMenu(m_assign);
    m_assign->setMenu(assignMenu);
    connect(assignMenu, &QMenu::aboutToShow, this,
            [this, assignMenu] { fillAssignMenu(assignMenu); });

    // Most addons play their sounds from a script, not from a widget: the call
    // is one click away, not a context-menu find.
    m_copyLua->setObjectName(QStringLiteral("copyLuaCall"));
    m_copyLua->setText(tr("Copy Lua Call"));
    m_copyLua->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(m_copyLua, &QToolButton::clicked, this, [this] {
        if (const Row* const row = rowOf(m_list->currentItem()); row != nullptr)
            copyLuaCall(*row);
    });

    m_list->setColumnCount(3);
    m_list->setHeaderLabels({tr("Sound"), tr("Event"), tr("On Widgets")});
    m_list->setRootIsDecorated(true);
    m_list->setUniformRowHeights(true);
    m_list->setMinimumHeight(kListMinimumHeight);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(kNameColumn, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(kEventColumn, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(kUsesColumn, QHeaderView::ResizeToContents);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, &SoundPlayer::showListMenu);
    connect(m_list, &QTreeWidget::currentItemChanged, this,
            [this](const QTreeWidgetItem* current) {
                loadRow(current, Autoplay::No);
                updateActions();
            });
    // Double click and Enter/Space: hear it.
    connect(m_list, &QTreeWidget::itemActivated, this,
            [this](const QTreeWidgetItem* item) { loadRow(item, Autoplay::Yes); });

    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setEnabled(false); // the palette's disabled text: a note, not content

    m_name->setWordWrap(true);
    m_name->setText(tr("No sound loaded."));

    m_samples->setEnabled(false);
    m_samples->setToolTip(tr("Samples of the sound bank selected in the tree"));
    m_samples->setVisible(false); // only a bank picked in the tree fills it

    m_open->setText(tr("Play a File…"));
    m_open->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_open->setToolTip(tr("Listen to an audio file from disk without adding it to the addon"));
    m_play->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    m_play->setToolTip(tr("Play / pause (double-click a sound in the list to play it)"));
    m_play->setEnabled(false);
    m_stop->setIcon(style()->standardIcon(QStyle::SP_MediaStop));
    m_stop->setToolTip(tr("Stop"));
    m_stop->setEnabled(false);
    m_seek->setEnabled(false);

    auto* actions = new QHBoxLayout;
    actions->addWidget(m_add);
    actions->addWidget(m_assign);
    actions->addWidget(m_copyLua);
    actions->addSpacing(kPanelMargin);
    actions->addWidget(m_play);
    actions->addWidget(m_stop);
    actions->addWidget(m_seek, 1);
    actions->addWidget(m_clock);
    actions->addWidget(m_samples);
    actions->addWidget(m_open);

    auto* col = new QVBoxLayout(this);
    col->setContentsMargins(kPanelMargin, kPanelMargin, kPanelMargin, kPanelMargin);
    col->addWidget(m_context);
    col->addLayout(actions);
    col->addWidget(m_list, 1);
    col->addWidget(m_empty, 1);
    col->addWidget(m_name);

    connect(m_add, &QToolButton::clicked, this, &SoundPlayer::chooseFilesToAdd);
    connect(m_open, &QToolButton::clicked, this, &SoundPlayer::chooseFile);
    connect(m_play, &QToolButton::clicked, this, &SoundPlayer::togglePlay);
    connect(m_stop, &QToolButton::clicked, m_player, &io::AudioPlayer::stop);
    connect(m_samples, &QComboBox::activated, this, &SoundPlayer::sampleChosen);

    connect(m_seek, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_seek, &QSlider::sliderReleased, this, [this] {
        m_player->seekFrames(m_seek->value());
        m_seeking = false;
    });

    connect(m_player, &io::AudioPlayer::stateChanged, this, &SoundPlayer::refreshTransport);
    connect(m_player, &io::AudioPlayer::positionChanged, this, &SoundPlayer::refreshClock);
    connect(m_player, &io::AudioPlayer::finished, this, [this] {
        m_seek->setValue(0);
        refreshTransport();
    });

    setSounds(Addon::None, {});
    setSelection({});
}

void SoundPlayer::setSounds(Addon addon, std::vector<Row> rows) {
    const QString keep = currentEvent();
    m_addon = addon;
    m_rows = std::move(rows);

    // Filled with the signals off: clearing and refilling would otherwise walk
    // currentItemChanged through every row and decode each one on the way.
    QTreeWidgetItem* again = nullptr;
    {
        const QSignalBlocker quiet(m_list);
        m_list->clear();
        QTreeWidgetItem* group = nullptr;
        for (const auto& [at, row] : std::views::enumerate(m_rows)) {
            const auto i = static_cast<std::size_t>(at);
            if (group == nullptr || group->text(kNameColumn) != row.group) {
                group = new QTreeWidgetItem(m_list, {row.group});
                group->setToolTip(kNameColumn,
                                  tr("Sound group — common.GetAddonRelatedSoundGroup(\"%1\")")
                                      .arg(row.group));
                QFont font = group->font(kNameColumn);
                font.setItalic(true);
                group->setFont(kNameColumn, font);
                group->setExpanded(true);
            }
            auto* item = new QTreeWidgetItem(
                group, {row.name, row.event,
                        // Scripts are not counted here, so "0" must not read
                        // as "nobody plays this".
                        row.uses > 0 ? tr("%n widget slot(s)", "", row.uses)
                                     : QStringLiteral("—")});
            item->setData(kNameColumn, kRowRole, static_cast<int>(i));
            if (row.bankPath.isEmpty())
                item->setToolTip(kNameColumn,
                                 tr("No addon-local .bsb bank behind this sound — it cannot be "
                                    "played here."));
            if (row.event == keep)
                again = item;
        }
        m_list->expandAll();
        if (again != nullptr)
            m_list->setCurrentItem(again);
    }

    const bool any = !m_rows.empty();
    m_list->setVisible(any);
    m_empty->setVisible(!any);
    m_empty->setText(
        addon == Addon::None
            ? tr("No addon is open.")
            : tr("This addon has no sounds yet.\n\n«Add Sounds…» — or drop wav, mp3, ogg or flac "
                 "files here. They are converted into the addon's sound bank and listed in "
                 "AddonDesc; then select a widget and use «Assign to Widget»."));
    updateHighlights();
    updateActions();
}

void SoundPlayer::setSelection(const Selection& selection) {
    m_selection = selection;
    if (selection.title.isEmpty()) {
        m_context->setText(tr("Select a widget in the Tree to see and set the sounds it plays."));
    } else if (!selection.widget) {
        m_context->setText(
            tr("<b>%1</b> is not a widget — only widgets play sounds.")
                .arg(selection.title.toHtmlEscaped()));
    } else {
        QStringList parts;
        for (const sounds::Slot slot : sounds::kSlots) {
            if (sounds::isButtonSlot(slot) && !selection.button)
                continue;
            const QStringList& events = selection.events.at(std::to_underlying(slot));
            QStringList names;
            for (const QString& event : events)
                names << sounds::sampleOf(event);
            parts << QStringLiteral("%1 — %2")
                         .arg(slotLabel(slot),
                              names.isEmpty()
                                  ? tr("(none)")
                                  : QStringLiteral("<b>%1</b>")
                                        .arg(names.join(QStringLiteral(", ")).toHtmlEscaped()));
        }
        m_context->setText(QStringLiteral("<b>%1</b>: %2")
                               .arg(selection.title.toHtmlEscaped(),
                                    parts.join(QStringLiteral(" · "))));
    }
    updateHighlights();
    updateActions();
}

void SoundPlayer::reveal(const QString& event) {
    for (QTreeWidgetItemIterator it(m_list); *it != nullptr; ++it)
        if (const Row* const row = rowOf(*it); row != nullptr && row->event == event) {
            m_list->setCurrentItem(*it);
            m_list->scrollToItem(*it);
            // And once more with the final geometry: a list refilled or first
            // shown in this turn of the event loop has it only after it.
            QMetaObject::invokeMethod(this, &SoundPlayer::bringCurrentRowIntoView,
                                      Qt::QueuedConnection);
            return;
        }
}

void SoundPlayer::bringCurrentRowIntoView() {
    if (const QTreeWidgetItem* const item = m_list->currentItem(); item != nullptr)
        m_list->scrollToItem(item);
}

const SoundPlayer::Row* SoundPlayer::rowOf(const QTreeWidgetItem* item) const {
    if (item == nullptr)
        return nullptr;
    const QVariant index = item->data(kNameColumn, kRowRole);
    if (!index.isValid())
        return nullptr; // a group row
    const auto at = static_cast<std::size_t>(index.toInt());
    // A list row may have outlived setSounds as a dangling one: an index past
    // the rows is no row, and the span says so without a subscript.
    return at < m_rows.size() ? std::span{m_rows}.subspan(at).data() : nullptr;
}

QStringList SoundPlayer::listedEvents() const {
    QStringList out;
    for (const Row& row : m_rows)
        out << row.event;
    return out;
}

QString SoundPlayer::selectionLine() const { return m_context->text(); }

QString SoundPlayer::currentEvent() const {
    const Row* const row = rowOf(m_list->currentItem());
    return row != nullptr ? row->event : QString();
}

bool SoundPlayer::hasClip() const { return m_player->hasClip(); }

bool SoundPlayer::canAssign(sounds::Slot slot) const {
    return m_selection.widget && (!sounds::isButtonSlot(slot) || m_selection.button);
}

void SoundPlayer::updateActions() {
    m_add->setEnabled(m_addon == Addon::Open);
    m_add->setToolTip(
        m_addon == Addon::Open
            ? tr("Add audio files (wav, mp3, ogg, flac) to the addon's sound bank.\n"
                 "They can also be dropped onto this panel.")
            : tr("Open an addon first — sounds are added to an addon."));
    // The menu itself says what is missing; the button only needs something to
    // assign to or something to clear.
    m_assign->setEnabled(m_selection.widget);
    m_assign->setToolTip(m_selection.widget
                             ? tr("Make the widget selected in the Tree play the sound selected "
                                  "in this list")
                             : tr("Select a widget in the Tree first"));
    const bool picked = rowOf(m_list->currentItem()) != nullptr;
    m_copyLua->setEnabled(picked);
    m_copyLua->setToolTip(picked ? tr("Copy the Lua lines that play the selected sound from a "
                                      "script — paste them into the addon's code")
                                 : tr("Select a sound in the list first"));
}

void SoundPlayer::copyLuaCall(const Row& row) {
    QApplication::clipboard()->setText(
        sounds::luaSnippet({.group = row.group, .name = row.name, .event = row.event}));
    m_name->setText(tr("The Lua call for “%1” is in the clipboard.").arg(row.name));
}

void SoundPlayer::updateHighlights() {
    QStringList played;
    for (const QStringList& events : m_selection.events)
        played += events;
    for (QTreeWidgetItemIterator it(m_list); *it != nullptr; ++it) {
        const Row* const row = rowOf(*it);
        if (row == nullptr)
            continue;
        QFont font = (*it)->font(kNameColumn);
        font.setBold(played.contains(row->event));
        (*it)->setFont(kNameColumn, font);
    }
}

void SoundPlayer::fillAssignMenu(QMenu* menu) {
    menu->clear();
    const QString event = currentEvent();
    const QString sample = sounds::sampleOf(event);
    if (event.isEmpty())
        menu->addSection(tr("Select a sound in the list to assign it"));
    else
        menu->addSection(tr("%1 plays «%2»").arg(m_selection.title, sample));
    for (const sounds::Slot slot : sounds::kSlots) {
        QAction* const action = menu->addAction(slotLabel(slot));
        const bool applies = canAssign(slot);
        action->setEnabled(applies && !event.isEmpty());
        if (!applies && sounds::isButtonSlot(slot))
            action->setText(tr("%1 (buttons only)").arg(slotLabel(slot)));
        connect(action, &QAction::triggered, this,
                [this, slot, event] { emit assignRequested(slot, event); });
    }
    menu->addSeparator();
    QMenu* const clear = menu->addMenu(tr("Remove the sound"));
    bool anything = false;
    for (const sounds::Slot slot : sounds::kSlots) {
        const QStringList& events = m_selection.events.at(std::to_underlying(slot));
        if (!canAssign(slot) || events.isEmpty())
            continue;
        anything = true;
        QStringList names;
        for (const QString& set : events)
            names << sounds::sampleOf(set);
        const QAction* const action = clear->addAction(
            QStringLiteral("%1 — %2").arg(slotLabel(slot), names.join(QStringLiteral(", "))));
        connect(action, &QAction::triggered, this,
                [this, slot] { emit assignRequested(slot, {}); });
    }
    clear->setEnabled(anything);
}

void SoundPlayer::showListMenu(const QPoint& pos) {
    QTreeWidgetItem* const item = m_list->itemAt(pos);
    const Row* const row = rowOf(item);
    if (row == nullptr)
        return;
    m_list->setCurrentItem(item);
    const Row picked = *row; // by value: an action may refill the list under the menu
    QMenu menu;
    menu.addAction(tr("Play"), this, [this, item] { loadRow(item, Autoplay::Yes); })
        ->setEnabled(!picked.bankPath.isEmpty());
    QMenu* const assign = menu.addMenu(tr("Assign to the Selected Widget"));
    fillAssignMenu(assign);
    assign->setEnabled(m_selection.widget);
    menu.addSeparator();
    menu.addAction(tr("Copy the Lua Call"), this, [this, picked] { copyLuaCall(picked); });
    menu.addAction(tr("Show Where It Is Used"), this,
                   [this, picked] { emit usagesRequested(picked.event); });
    menu.addSeparator();
    menu.addAction(tr("Remove from the Group"), this,
                   [this, picked] { emit removeRequested(picked.group, picked.name); });
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}

int SoundPlayer::offerFiles(const QStringList& paths) {
    if (m_addon != Addon::Open)
        return 0; // nowhere to add to
    QStringList audio;
    for (const QString& path : paths)
        if (isAudioFile(path))
            audio << path;
    if (!audio.isEmpty())
        emit addRequested(audio);
    return static_cast<int>(audio.size());
}

void SoundPlayer::dragEnterEvent(QDragEnterEvent* event) {
    if (m_addon == Addon::Open &&
        std::ranges::any_of(localFilesOf(event->mimeData()), isAudioFile))
        event->acceptProposedAction();
}

void SoundPlayer::dropEvent(QDropEvent* event) {
    if (offerFiles(localFilesOf(event->mimeData())) > 0)
        event->acceptProposedAction();
}

void SoundPlayer::chooseFilesToAdd() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Add sounds to the addon"), m_path,
        tr("Audio (*.wav *.mp3 *.ogg *.flac);;All files (*)"));
    if (!files.isEmpty())
        emit addRequested(files);
}

void SoundPlayer::chooseFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a sound file"), m_path,
        tr("Audio (*.wav *.mp3 *.ogg *.flac);;All files (*)"));
    if (!path.isEmpty())
        openFile(path);
}

void SoundPlayer::openFile(const QString& path) {
    m_path = path;
    clearBank(); // the picker belongs to a tree selection, not an external file
    const QString base = QFileInfo(path).fileName();

    const auto result = std::make_shared<std::expected<io::DecodedAudio, QString>>();
    schedule(this,
             {.title = tr("Decoding audio…"),
              .work = [result, path](base::Job&) { *result = io::decodeAudioFile(path); },
              .ready =
                  [this, result, base, request = ++m_request] {
                      if (m_request != request)
                          return;
                      auto& decoded = *result;
                      if (!decoded) {
                          m_name->setText(tr("%1 — cannot decode: %2").arg(base, decoded.error()));
                          m_play->setEnabled(false);
                          m_stop->setEnabled(false);
                          m_seek->setEnabled(false);
                          return;
                      }
                      if (!m_player->load(decoded->pcm, decoded->sampleRate, decoded->channels)) {
                          m_name->setText(tr("%1 — no usable audio output device.").arg(base));
                          m_play->setEnabled(false);
                          return;
                      }
                      presentClip(base);
                  },
              .key = QStringLiteral("sound")});
}

void SoundPlayer::loadBank(const QString& bankPath, std::function<void()> ready) {
    if (bankPath == m_bankPath && m_bank) {
        ready();
        return;
    }
    const auto result = std::make_shared<std::expected<io::fsb5::Parsed, QString>>();
    schedule(this,
             {.title = tr("Reading sound bank…"),
              .work = [result, bankPath](base::Job&) { *result = io::readBankFile(bankPath); },
              .ready =
                  [this, result, bankPath, ready = std::move(ready), request = ++m_request] {
                      if (request != m_request)
                          return;
                      auto& bank = *result;
                      if (!bank) {
                          clearBank();
                          m_name->setText(tr("%1 — cannot read bank: %2")
                                              .arg(QFileInfo(bankPath).fileName(), bank.error()));
                          return;
                      }
                      m_bank = std::make_shared<io::fsb5::Parsed>(std::move(*bank));
                      m_bankPath = bankPath;
                      m_samples->clear();
                      for (const auto& sample : m_bank->samples)
                          m_samples->addItem(QString::fromStdString(sample.name));
                      m_samples->setEnabled(m_samples->count() > 0);
                      ready();
                  },
              .key = QStringLiteral("sound")});
}

void SoundPlayer::loadRow(const QTreeWidgetItem* item, Autoplay autoplay) {
    const Row* const row = rowOf(item);
    if (row == nullptr)
        return;
    m_samples->setVisible(false); // the list is the picker now
    ++m_request;
    if (row->bankPath.isEmpty()) {
        m_player->stop();
        m_name->setText(tr("%1 — no addon-local .bsb bank to play.").arg(row->name));
        m_play->setEnabled(false);
        return;
    }
    // A bank that was just added to is a new file under an old name.
    if (row->bankPath == m_bankPath && m_bank &&
        m_samples->findText(sounds::sampleOf(row->event), Qt::MatchFixedString) < 0)
        clearBank();
    loadBank(row->bankPath, [this, selected = *row, autoplay] {
        const int index =
            m_samples->findText(sounds::sampleOf(selected.event), Qt::MatchFixedString);
        if (index < 0) {
            m_name->setText(tr("%1 — the bank %2 has no sample of that name.")
                                .arg(selected.name, QFileInfo(selected.bankPath).fileName()));
            m_play->setEnabled(false);
            return;
        }
        m_samples->setCurrentIndex(index);
        decodeSample(index, autoplay);
    });
}

void SoundPlayer::showObject(model::XdbObject* obj) {
    const BankSelection sel = resolveBank(obj);
    if (sel.project == nullptr)
        return; // not a sound selection: keep whatever clip is loaded

    const QString bankPath = sounds::bankFile(*sel.project);
    if (bankPath.isEmpty()) {
        clearBank();
        m_name->setText(tr("%1 — no addon-local .bsb bank to play.")
                            .arg(QString::fromStdString(sel.project->file)));
        return;
    }
    loadBank(bankPath, [this, bankPath, sample = sel.sample] {
        m_samples->setVisible(true); // a bank picked in the tree: every sample of it
        if (m_samples->count() == 0) {
            m_name->setText(
                tr("%1 — the bank holds no samples.").arg(QFileInfo(bankPath).fileName()));
            return;
        }
        int index = sample.isEmpty() ? -1 : m_samples->findText(sample, Qt::MatchFixedString);
        if (index < 0)
            index = std::max(0, m_samples->currentIndex());
        m_samples->setCurrentIndex(index);
        sampleChosen(index);
    });
}

void SoundPlayer::sampleChosen(int index) {
    decodeSample(index, Autoplay::No);
}

void SoundPlayer::decodeSample(int index, Autoplay autoplay) {
    if (!m_bank || index < 0 || static_cast<std::size_t>(index) >= m_bank->samples.size())
        return;
    const QString label = QStringLiteral("%1 — %2").arg(QFileInfo(m_bankPath).fileName(),
                                                        m_samples->itemText(index));
    const auto result = std::make_shared<std::expected<io::DecodedAudio, QString>>();
    schedule(this,
             {.title = tr("Decoding audio…"),
              .work =
                  [result, bank = m_bank, index](base::Job&) {
                      *result = io::decodeBankSample(*bank, static_cast<std::size_t>(index));
                  },
              .ready =
                  [this, result, label, autoplay, request = ++m_request] {
                      if (request != m_request)
                          return;
                      auto& decoded = *result;
                      if (!decoded) {
                          m_name->setText(tr("%1 — cannot decode: %2").arg(label, decoded.error()));
                          m_play->setEnabled(false);
                          m_stop->setEnabled(false);
                          m_seek->setEnabled(false);
                          return;
                      }
                      if (!m_player->load(decoded->pcm, decoded->sampleRate, decoded->channels)) {
                          m_name->setText(tr("%1 — no usable audio output device.").arg(label));
                          m_play->setEnabled(false);
                          return;
                      }
                      presentClip(label);
                      if (autoplay == Autoplay::Yes)
                          m_player->play();
                  },
              .key = QStringLiteral("sound")});
}

void SoundPlayer::presentClip(const QString& label) {
    const qint64 total = m_player->totalFrames();
    const int rate = m_player->sampleRate();
    m_name->setText(QStringLiteral("%1 — %2").arg(label, mmss(rate > 0 ? total / rate : 0)));
    m_seek->setRange(0, clampedFrames(total));
    m_seek->setValue(0);
    m_seek->setEnabled(true);
    m_play->setEnabled(true);
    m_stop->setEnabled(true);
    refreshClock();
}

void SoundPlayer::clearBank() {
    ++m_request;
    m_bank.reset();
    m_bankPath.clear();
    m_samples->clear();
    m_samples->setEnabled(false);
}

void SoundPlayer::togglePlay() {
    if (m_player->isPlaying())
        m_player->pause();
    else
        m_player->play();
}

void SoundPlayer::refreshTransport() {
    const bool playing = m_player->isPlaying();
    m_play->setIcon(style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
    m_stop->setEnabled(m_player->hasClip());
}

void SoundPlayer::refreshClock() {
    const int rate = m_player->sampleRate();
    if (!m_seeking)
        m_seek->setValue(clampedFrames(m_player->positionFrames()));
    const qint64 pos = rate > 0 ? m_player->positionFrames() / rate : 0;
    const qint64 total = rate > 0 ? m_player->totalFrames() / rate : 0;
    m_clock->setText(QStringLiteral("%1 / %2").arg(mmss(pos), mmss(total)));
}

QString SoundPlayer::mmss(qint64 seconds) {
    return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

} // namespace aoui::app
