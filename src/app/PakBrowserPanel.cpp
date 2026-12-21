#include "app/PakBrowserPanel.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <inplace_vector>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDrag>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/TextureCanvas.h"
#include "app/file_batch.h"
#include "app/pak_session.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"
#include "io/pak_index.h"
#include "io/texture_dims.h"
#include "io/texture_loader.h"
#include "io/texture_probe.h"

namespace aoui::app {

namespace {

namespace fs = std::filesystem;

// Roles on a tree item. A folder carries the prefix it stands for; a leaf
// carries the entry's full virtual path. Both are what the index is keyed by,
// so no item ever holds a pointer into a table that a rebuild would move.
constexpr int kPathRole = Qt::UserRole;
constexpr int kIsFolderRole = Qt::UserRole + 1;
constexpr int kFilledRole = Qt::UserRole + 2;

// Search results are a flat list, and a needle like "b" matches everything --
// so the list is capped and says so.
constexpr int kMaxSearchRows = 2000;
// How long after the last keystroke the search runs. Long enough that typing
// a word does not scan 365 000 names once per letter.
constexpr std::chrono::milliseconds kSearchDebounce{200};
// How many recovered geometries the picker offers.
constexpr std::size_t kOfferedGuesses = 3;
constexpr int kThumbnailSize = 72;
// The preview never shrinks below this, whatever the dock column allows.
constexpr int kPreviewMinHeight = 150;

// The tree, with one thing added: a texture whose geometry the person has
// already settled on can be dragged out of here onto the canvas. The payload
// is built by the panel -- only it knows which guess is chosen -- so this
// subclass exists to hand the gesture over, not to decide anything.
class PakTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

    std::function<void()> onStartDrag;

protected:
    void startDrag(Qt::DropActions) override {
        if (onStartDrag)
            onStartDrag();
    }
};

[[nodiscard]] QString humanSize(std::uint64_t bytes) {
    constexpr std::uint64_t kKilo = 1024;
    if (bytes < kKilo)
        return PakBrowserPanel::tr("%1 B").arg(bytes);
    if (bytes < kKilo * kKilo)
        return PakBrowserPanel::tr("%1 KB").arg(static_cast<double>(bytes) / kKilo, 0, 'f', 1);
    return PakBrowserPanel::tr("%1 MB").arg(static_cast<double>(bytes) / (kKilo * kKilo), 0, 'f',
                                            1);
}

[[nodiscard]] bool isTextureEntry(QStringView path) {
    return path.endsWith(QLatin1String(".(UITexture).bin"), Qt::CaseInsensitive);
}

// The kind filter's buckets, by the only thing the index knows: the name.
enum class Kind : std::uint8_t { Any, Textures, Scripts, Sounds, Video, Other };

[[nodiscard]] bool matchesKind(QStringView path, Kind kind) {
    const auto endsWithAny = [&](std::initializer_list<QLatin1String> exts) {
        return std::ranges::any_of(exts, [&](QLatin1String ext) {
            return path.endsWith(ext, Qt::CaseInsensitive);
        });
    };
    switch (kind) {
    case Kind::Any:
        return true;
    case Kind::Textures:
        return endsWithAny({QLatin1String(".bin")});
    case Kind::Scripts:
        return endsWithAny({QLatin1String(".luac"), QLatin1String(".lua"),
                            QLatin1String(".luac.x64"), QLatin1String(".luac.x86")});
    case Kind::Sounds:
        return endsWithAny({QLatin1String(".bsb"), QLatin1String(".fsb"), QLatin1String(".bev"),
                            QLatin1String(".fev")});
    case Kind::Video:
        return endsWithAny({QLatin1String(".ogv")});
    case Kind::Other:
        return !endsWithAny({QLatin1String(".bin"), QLatin1String(".luac"),
                             QLatin1String(".lua"), QLatin1String(".bsb"),
                             QLatin1String(".fsb"), QLatin1String(".bev"),
                             QLatin1String(".ogv")});
    }
    return true;
}

} // namespace

PakBrowserPanel::~PakBrowserPanel() {
    if (!m_dims)
        return;
    try {
        m_dims->save();
    } catch (const std::exception&) {
        // Nothing sensible to do from a destructor: the dims cache is
        // rebuildable (one re-probe), and letting the throw out of here would
        // terminate the editor over it. Drop the cache and go quietly.
        m_dims.reset();
    }
}

PakBrowserPanel::PakBrowserPanel(QWidget* parent)
    : QWidget(parent), m_search(new QLineEdit(this)), m_kind(new QComboBox(this)),
      m_guessRow(new QHBoxLayout), m_guessButtons(new QButtonGroup(this)),
      m_searchDebounce(new QTimer(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_where = new QLabel(tr("The game's .pak archives are not configured yet."), this);
    m_where->setWordWrap(true);
    m_where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_where);

    auto* controls = new QHBoxLayout;
    m_search->setPlaceholderText(tr("Search every pak…"));
    m_search->setClearButtonEnabled(true);
    controls->addWidget(m_search, 1);
    m_kind->addItem(tr("All"), static_cast<int>(Kind::Any));
    m_kind->addItem(tr("Textures"), static_cast<int>(Kind::Textures));
    m_kind->addItem(tr("Scripts"), static_cast<int>(Kind::Scripts));
    m_kind->addItem(tr("Sounds"), static_cast<int>(Kind::Sounds));
    m_kind->addItem(tr("Video"), static_cast<int>(Kind::Video));
    m_kind->addItem(tr("Other"), static_cast<int>(Kind::Other));
    controls->addWidget(m_kind);
    m_rebuild = new QPushButton(tr("Reload"), this);
    m_rebuild->setToolTip(tr("Re-read every pak's directory"));
    controls->addWidget(m_rebuild);
    layout->addLayout(controls);

    auto* split = new QSplitter(Qt::Vertical, this);
    auto* const tree = new PakTree(split);
    tree->setDragEnabled(true);
    tree->onStartDrag = [this] { startEntryDrag(); };
    m_tree = tree;
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("Name"), tr("Size"), tr("Pak")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->setUniformRowHeights(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    split->addWidget(m_tree);

    auto* bottom = new QWidget(split);
    auto* bottomLayout = new QVBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(4);
    m_canvas = new TextureCanvas(bottom);
    bottomLayout->addWidget(m_canvas, 1);
    m_guessRow->setSpacing(4);
    bottomLayout->addLayout(m_guessRow);
    m_status = new QLabel(tr("Nothing selected."), bottom);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bottomLayout->addWidget(m_status);
    // A floor, because this dock lives in a short right-hand column: without
    // it a splitter distributing by size hint gives the tree everything and
    // the preview nothing, which is half the panel gone.
    bottom->setMinimumHeight(kPreviewMinHeight);
    split->addWidget(bottom);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    // Explicit, and not collapsible: left to size hints the tree takes the
    // whole dock and the preview -- the half of this panel that answers "what
    // does this resource look like" -- ends up zero pixels tall.
    split->setChildrenCollapsible(false);
    split->setSizes({320, 240}); // pixels, not ratios
    layout->addWidget(split, 1);

    m_guessButtons->setExclusive(true);
    m_custom = new QPushButton(tr("Custom…"), this);
    m_custom->setToolTip(tr("Type the width, height and format by hand"));
    m_custom->setVisible(false);
    m_guessRow->addWidget(m_custom);
    m_guessRow->addStretch(1);

    m_searchDebounce->setSingleShot(true);
    m_searchDebounce->setInterval(kSearchDebounce);

    connect(m_search, &QLineEdit::textChanged, this, [this] { m_searchDebounce->start(); });
    connect(m_searchDebounce, &QTimer::timeout, this, &PakBrowserPanel::runSearch);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &PakBrowserPanel::runSearch);
    connect(m_rebuild, &QPushButton::clicked, this, &PakBrowserPanel::rebuildIndex);
    connect(m_tree, &QTreeWidget::itemExpanded, this, &PakBrowserPanel::expandItem);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this,
            &PakBrowserPanel::selectionChanged);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
            &PakBrowserPanel::showContextMenu);
    connect(m_custom, &QPushButton::clicked, this, &PakBrowserPanel::chooseGeometryByHand);
    // Once, here: the button group outlives every selection, and Qt cannot
    // deduplicate a lambda connection, so wiring this per selection would fire
    // the handler once per texture ever looked at.
    connect(m_guessButtons, &QButtonGroup::idClicked, this,
            [this](int id) { applyGuess(static_cast<std::size_t>(id)); });
}

void PakBrowserPanel::setAddonDir(const fs::path& dir) {
    if (m_addonDir == dir)
        return;
    m_addonDir = dir;
    // The packs folder may be derived from where the addon sits, so a new
    // addon can point at a different client. Drop the view; the next
    // loadIndex() picks the new one up.
    if (m_index && packsDirFor(m_addonDir).value_or(fs::path{}) != m_packsDir)
        m_index.reset();
}

void PakBrowserPanel::setAddonWritable(bool writable) { m_addonWritable = writable; }

void PakBrowserPanel::rebuildIndex() {
    resetPakIndex();
    m_index.reset();
    loadIndex();
}

void PakBrowserPanel::loadIndex() {
    const std::optional<fs::path> packs = packsDirFor(m_addonDir);
    // Already showing this shelf: there is nothing to load, and going on would
    // re-list the root over whatever the person had searched for. The dock
    // calls this every time it becomes visible -- switching to another tab in
    // the same area and back is enough -- so without this their results, and
    // the preview they were looking at, vanish on return. rebuildIndex() and
    // a changed packs folder both clear m_index first, so neither is affected.
    if (m_index && packs.has_value() && *packs == m_packsDir)
        return;
    if (!packs.has_value()) {
        m_where->setText(tr("No game root is set, so there are no paks to browse. "
                            "Point Settings ▸ Game data at the client's data folder."));
        m_tree->clear();
        clearPreview(tr("Nothing selected."));
        return;
    }
    if (loading_ == *packs)
        return;
    loading_ = *packs;
    const auto loaded = std::make_shared<std::shared_ptr<const io::PakIndex>>();
    schedule(this, {.title = tr("Indexing game paks"),
                    .work = [loaded, dir = *packs](base::Job&) { *loaded = sharedPakIndex(dir); },
                    .ready =
                        [this, loaded, dir = *packs] {
                            loading_.clear();
                            if (packsDirFor(m_addonDir) != dir)
                                return;
                            m_packsDir = dir;
                            m_index = std::move(*loaded);
                            m_dims =
                                std::make_unique<io::TextureDimsCache>(pakTextureDimsFile(dir));
                            showIndex();
                            if (m_index && !pendingSearch_.isEmpty())
                                revealFirstMatch(std::exchange(pendingSearch_, {}));
                        },
                    .aborted =
                        [this, dir = *packs] {
                            if (loading_ == dir)
                                loading_.clear();
                        },
                    .key = QStringLiteral("index")});
}

void PakBrowserPanel::showIndex() {
    if (!m_index || m_index->empty()) {
        m_where->setText(tr("No .pak archives under %1.").arg(io::toQString(m_packsDir)));
        m_tree->clear();
        clearPreview(tr("Nothing selected."));
        return;
    }
    m_where->setText(tr("%1 — %2 paks, %3 entries")
                         .arg(io::toQString(m_packsDir))
                         .arg(m_index->paks().size())
                         .arg(m_index->entries().size()));
    for (const QString& skipped : m_index->skipped())
        emit failed(skipped);
    populateRoot();
}

void PakBrowserPanel::revealFirstMatch(const QString& needle) {
    if (!m_index) {
        pendingSearch_ = needle;
        loadIndex();
        return;
    }
    m_search->setText(needle);
    m_searchDebounce->stop();
    searchIndex(true);
}

void PakBrowserPanel::populateRoot() {
    m_tree->clear();
    if (!m_index)
        return;
    addChildren(nullptr, QString());
}

// The children of one virtual folder, from the contiguous slice of the index's
// name order that shares its prefix. Folders are found by walking that slice
// and skipping over each folder's whole run, so a directory with 45 000
// entries under it still costs one pass and not one item per entry.
void PakBrowserPanel::addChildren(QTreeWidgetItem* parent, const QString& prefix) {
    const QByteArray prefixUtf8 = prefix.toUtf8();
    const auto [begin, end] = m_index->folderRange(
        std::string_view{prefixUtf8.constData(), static_cast<std::size_t>(prefixUtf8.size())});
    const std::span<const std::uint32_t> order = m_index->order();

    std::size_t at = begin;
    while (at < end) {
        // `at` is inside the slice folderRange cut out of order(), and the
        // index's own accessor is what turns that value into an entry.
        const io::PakIndex::Entry& entry = m_index->entryAt(order.subspan(at).front());
        const std::string_view name = m_index->nameOf(entry);
        const QString full = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
        const qsizetype slash = full.indexOf(u'/', prefix.size());
        if (slash < 0) {
            auto* item = parent != nullptr ? new QTreeWidgetItem(parent)
                                           : new QTreeWidgetItem(m_tree);
            item->setText(0, full.mid(prefix.size()));
            item->setText(1, humanSize(entry.uncompressedSize));
            item->setText(2, io::toQString(m_index->pakOf(entry).path.filename()));
            item->setData(0, kPathRole, full);
            item->setData(0, kIsFolderRole, false);
            ++at;
            continue;
        }
        // A folder: emit one item, then jump past everything beneath it.
        const QString folder = full.first(slash + 1);
        auto* item =
            parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
        item->setText(0, folder.mid(prefix.size()));
        item->setData(0, kPathRole, folder);
        item->setData(0, kIsFolderRole, true);
        item->setData(0, kFilledRole, false);
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        const QByteArray folderUtf8 = folder.toUtf8();
        const auto [_, folderEnd] = m_index->folderRange(
            std::string_view{folderUtf8.constData(), static_cast<std::size_t>(folderUtf8.size())});
        at = std::max(folderEnd, at + 1); // never fail to advance
    }
}

void PakBrowserPanel::expandItem(QTreeWidgetItem* item) {
    if (item == nullptr || !item->data(0, kIsFolderRole).toBool() ||
        item->data(0, kFilledRole).toBool())
        return;
    item->setData(0, kFilledRole, true);
    addChildren(item, item->data(0, kPathRole).toString());
}

// Searching replaces the tree with a flat result list: at this scale a
// filtered tree would have to materialise every ancestor of every hit, and
// what the user wants from a search is the list anyway.
void PakBrowserPanel::runSearch() {
    searchIndex(false);
}

void PakBrowserPanel::searchIndex(bool selectFirst) {
    if (!m_index)
        return;
    const QString needle = m_search->text().trimmed();
    const auto kind = Kind(m_kind->currentData().toInt());
    if (needle.isEmpty() && kind == Kind::Any) {
        populateRoot();
        return;
    }

    m_tree->clear();
    const QByteArray needleUtf8 = needle.toUtf8();
    const auto result = std::make_shared<std::vector<io::PakIndex::Hit>>();
    schedule(this,
             {.title = tr("Searching game paks…"),
              .work =
                  [index = m_index, result, needle, needleUtf8](base::Job&) {
                      auto& hits = *result;
                      if (needle.isEmpty()) {
                          // A kind filter with no needle: scan the whole order, capped.
                          for (const std::uint32_t i : index->order()) {
                              const io::PakIndex::Entry& e = index->entryAt(i);
                              hits.push_back(io::PakIndex::Hit{.entry = &e, .inNamePart = true});
                              if (hits.size() >= static_cast<std::size_t>(kMaxSearchRows) * 8)
                                  break; // the kind filter below thins this; keep the scan bounded
                          }
                      } else {
                          hits = index->search(
                              std::string_view{needleUtf8.constData(),
                                               static_cast<std::size_t>(needleUtf8.size())},
                              static_cast<std::size_t>(kMaxSearchRows) * 4);
                      }
                  },
              .ready =
                  [this, index = m_index, result, kind, selectFirst, needle] {
                      if (index != m_index || needle != m_search->text().trimmed() ||
                          kind != Kind(m_kind->currentData().toInt()))
                          return;
                      m_tree->clear();
                      int shown = 0;
                      for (const io::PakIndex::Hit& hit : *result) {
                          const std::string_view name = m_index->nameOf(*hit.entry);
                          const QString full =
                              QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
                          if (!matchesKind(full, kind))
                              continue;
                          if (shown >= kMaxSearchRows)
                              break;
                          auto* item = new QTreeWidgetItem(m_tree);
                          item->setText(0, full);
                          item->setText(1, humanSize(hit.entry->uncompressedSize));
                          item->setText(2,
                                        io::toQString(m_index->pakOf(*hit.entry).path.filename()));
                          item->setData(0, kPathRole, full);
                          item->setData(0, kIsFolderRole, false);
                          ++shown;
                      }
                      if (shown >= kMaxSearchRows) {
                          auto* more = new QTreeWidgetItem(m_tree);
                          more->setText(0, tr("… more matches not shown — narrow the search"));
                          more->setDisabled(true);
                      }
                      if (shown == 0) {
                          auto* none = new QTreeWidgetItem(m_tree);
                          none->setText(0, tr("No matches."));
                          none->setDisabled(true);
                      } else if (selectFirst) {
                          m_tree->setCurrentItem(m_tree->topLevelItem(0));
                      }
                  },
              .key = QStringLiteral("pakSearch")});
}

PakBrowserPanel::Selected PakBrowserPanel::selection() const {
    const QList<QTreeWidgetItem*> picked = m_tree->selectedItems();
    if (!m_index || picked.isEmpty() || picked.front()->data(0, kIsFolderRole).toBool())
        return {};
    const QString path = picked.front()->data(0, kPathRole).toString();
    if (path.isEmpty())
        return {};
    const QByteArray utf8 = path.toUtf8();
    return Selected{.entry = m_index->find(
                        std::string_view{utf8.constData(), static_cast<std::size_t>(utf8.size())}),
                    .virtualPath = path};
}

std::optional<QByteArray> PakBrowserPanel::bytesOf(const std::shared_ptr<const io::PakIndex>& index,
                                                   const io::PakIndex::Entry& entry,
                                                   QString& error) {
    const auto pak = io::PakArchive::open(index->pakOf(entry).path);
    if (!pak) {
        error = pak.error();
        return std::nullopt;
    }
    const auto* found = pak->find(index->nameOf(entry));
    if (found == nullptr) {
        error = tr("%1 is no longer in %2 — reload the index.")
                    .arg(QString::fromStdString(std::string{index->nameOf(entry)}),
                         io::toQString(index->pakOf(entry).path.filename()));
        return std::nullopt;
    }
    const auto bytes = pak->read(*found);
    if (!bytes) {
        error = bytes.error();
        return std::nullopt;
    }
    return *bytes;
}

void PakBrowserPanel::selectionChanged() {
    const Selected picked = selection();
    if (picked.entry == nullptr) {
        clearPreview(tr("Nothing selected."));
        return;
    }
    const auto index = m_index;
    const auto bytes = std::make_shared<QByteArray>();
    const auto guesses = std::make_shared<std::vector<io::TextureGuess>>();
    clearPreview(tr("Loading…"));
    schedule(
        this,
        {.title = tr("Loading…"),
         .work =
             [picked, bytes, guesses, index](base::Job& job) {
                 auto payload = bytesOf(index, *picked.entry, job.error());
                 if (!payload)
                     return;
                 *bytes = std::move(*payload);
                 if (isTextureEntry(picked.virtualPath))
                     *guesses = io::probeTextureGeometry(*bytes);
             },
         .ready =
             [this, picked, bytes, guesses, index] {
                 if (m_index != index || selection().entry != picked.entry)
                     return;
                 m_bytes = *bytes;
                 m_virtualPath = picked.virtualPath;
                 if (isTextureEntry(picked.virtualPath)) {
                     m_guesses = std::move(*guesses);
                     showTexture(*bytes, picked.virtualPath);
                     return;
                 }
                 m_guesses.clear();
                 m_image = QImage();
                 m_canvas->setImage(m_image);
                 for (QAbstractButton* b : m_guessButtons->buttons()) {
                     m_guessButtons->removeButton(b);
                     b->deleteLater();
                 }
                 m_custom->setVisible(false);
                 const QString extra =
                     picked.virtualPath.endsWith(QLatin1String(".luac"), Qt::CaseInsensitive)
                         ? tr(" — one of the client's own engine scripts: the emulator reads the "
                              "bytecode format, but these call native client APIs it does not "
                              "model.")
                         : QString();
                 setStatus(tr("%1 — %2, from %3%4")
                               .arg(picked.virtualPath, humanSize(picked.entry->uncompressedSize),
                                    io::toQString(m_index->pakOf(*picked.entry).path.filename()),
                                    extra));
             },
         .aborted =
             [this, picked, index] {
                 if (m_index == index && selection().entry == picked.entry)
                     clearPreview(tr("Nothing selected."));
             },
         .key = QStringLiteral("preview")});
}

// A pak texture has no descriptor, so the geometry is recovered and the
// runners-up are offered as thumbnails. A choice already made wins outright.
void PakBrowserPanel::showTexture(const QByteArray& bytes, const QString& virtualPath) {
    for (QAbstractButton* b : m_guessButtons->buttons()) {
        m_guessButtons->removeButton(b);
        b->deleteLater();
    }

    m_chosen = 0;
    if (m_guesses.empty()) {
        m_image = QImage();
        m_canvas->setImage(m_image);
        m_custom->setVisible(false);
        setStatus(tr("%1 — %2 bytes, but nothing in it reads as a single-mip DXT texture.")
                      .arg(virtualPath)
                      .arg(bytes.size()));
        return;
    }

    const QByteArray pathUtf8 = virtualPath.toUtf8();
    const std::string_view key{pathUtf8.constData(), static_cast<std::size_t>(pathUtf8.size())};
    if (const std::optional<io::TextureDims> remembered = m_dims ? m_dims->get(key)
                                                                 : std::nullopt) {
        // Put the remembered answer at the front, so the picker's first
        // thumbnail is what is actually on the canvas.
        const auto same = std::ranges::find_if(m_guesses, [&](const io::TextureGuess& g) {
            return g.width == remembered->width && g.height == remembered->height &&
                   g.type == remembered->type;
        });
        if (same != m_guesses.end())
            std::rotate(m_guesses.begin(), same, same + 1);
        else
            m_guesses.insert(m_guesses.begin(), io::TextureGuess{.width = remembered->width,
                                                                 .height = remembered->height,
                                                                 .type = remembered->type});
    }

    const auto icons = std::make_shared<std::inplace_vector<QImage, kOfferedGuesses>>();
    const auto index = m_index;
    schedule(this,
             {.title = tr("Loading…"),
              .work =
                  [icons, guesses = m_guesses, bytes](base::Job& job) {
                      const auto offered =
                          guesses | std::views::take(static_cast<std::ptrdiff_t>(kOfferedGuesses));
                      for (const auto& g : offered) {
                          if (job.canceled())
                              return;
                          job.report(g.type, static_cast<int>(icons->size()),
                                     static_cast<int>(offered.size()));
                          const auto img =
                              io::decodeAllodsTexture(bytes, g.width, g.height, 0, 0, g.type);
                          icons->push_back(img ? img->scaled(kThumbnailSize, kThumbnailSize,
                                                             Qt::KeepAspectRatio,
                                                             Qt::SmoothTransformation)
                                               : QImage{});
                      }
                  },
              .ready =
                  [this, index, virtualPath, icons] {
                      if (m_index != index || m_virtualPath != virtualPath ||
                          m_guesses.size() < icons->size())
                          return;
                      for (const auto& [i, thumbnail] :
                           std::views::enumerate(std::views::zip(*icons, m_guesses))) {
                          const auto& [icon, g] = thumbnail;
                          auto* button = new QToolButton(this);
                          button->setCheckable(true);
                          button->setChecked(i == 0);
                          button->setIconSize(QSize(kThumbnailSize, kThumbnailSize));
                          if (!icon.isNull())
                              button->setIcon(QIcon(QPixmap::fromImage(icon)));
                          button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
                          button->setText(tr("%1×%2 %3").arg(g.width).arg(g.height).arg(g.type));
                          m_guessButtons->addButton(button, static_cast<int>(i));
                          m_guessRow->insertWidget(static_cast<int>(i), button);
                      }
                      m_custom->setVisible(true);
                      applyGuess(0);
                  },
              .key = QStringLiteral("thumbnails")});
}

void PakBrowserPanel::applyGuess(std::size_t which) {
    if (which >= m_guesses.size())
        return;
    const auto g = std::span{m_guesses}.subspan(which).front();
    const auto image = std::make_shared<QImage>();
    schedule(
        this,
        {.title = tr("Loading…"),
         .work =
             [image, g, bytes = m_bytes](base::Job&) {
                 *image = io::decodeAllodsTexture(bytes, g.width, g.height, 0, 0, g.type)
                              .value_or(QImage{});
             },
         .ready =
             [this, which, g, image, index = m_index, path = m_virtualPath] {
                 if (m_index != index || m_virtualPath != path || which >= m_guesses.size())
                     return;
                 m_chosen = which;
                 m_image = *image;
                 m_canvas->setImage(m_image);
                 if (m_dims) {
                     // Remember what is on screen. A thumbnail click is a person's answer;
                     // simply looking at the top guess is only the probe's.
                     m_dims->put(m_virtualPath.toUtf8().constData(),
                                 io::TextureDims{.width = g.width,
                                                 .height = g.height,
                                                 .type = g.type,
                                                 .from = which == 0 ? io::TextureDims::From::Probe
                                                                    : io::TextureDims::From::User});
                     m_dims->save();
                 }
                 setStatus(tr("%1 — %2×%3 %4, %5 in %6. Size and format are recovered, not read: "
                              "the paks carry no descriptors, so padding to the next power of two "
                              "cannot be trimmed back.")
                               .arg(m_virtualPath)
                               .arg(g.width)
                               .arg(g.height)
                               .arg(g.type, humanSize(static_cast<std::uint64_t>(m_bytes.size())),
                                    io::toQString(m_packsDir.filename())));
             },
         .key = QStringLiteral("geometry")});
}

void PakBrowserPanel::chooseGeometryByHand() {
    // m_chosen is written only by applyGuess(), which refuses an out-of-range
    // value -- the second half of the test states that where it is used.
    if (m_guesses.empty() || m_chosen >= m_guesses.size())
        return;
    const io::TextureGuess& current = std::span{m_guesses}.subspan(m_chosen).front();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Texture geometry"));
    auto* form = new QFormLayout(&dialog);
    auto* width = new QSpinBox(&dialog);
    auto* height = new QSpinBox(&dialog);
    for (QSpinBox* box : {width, height}) {
        box->setRange(4, 8192);
        box->setSingleStep(4);
    }
    width->setValue(current.width);
    height->setValue(current.height);
    auto* type = new QComboBox(&dialog);
    type->addItems({QStringLiteral("DXT1"), QStringLiteral("DXT5"), QStringLiteral("DXT3")});
    type->setCurrentText(current.type);
    form->addRow(tr("Width"), width);
    form->addRow(tr("Height"), height);
    form->addRow(tr("Format"), type);
    auto* buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const io::TextureGuess chosen{
        .width = width->value(), .height = height->value(), .type = type->currentText()};
    const auto valid = std::make_shared<bool>(false);
    schedule(this, {.title = tr("Loading…"),
                    .work =
                        [valid, chosen, bytes = m_bytes](base::Job&) {
                            *valid = io::decodeAllodsTexture(bytes, chosen.width, chosen.height, 0,
                                                             0, chosen.type)
                                         .has_value();
                        },
                    .ready =
                        [this, valid, chosen, index = m_index, path = m_virtualPath] {
                            if (m_index != index || m_virtualPath != path)
                                return;
                            if (!*valid) {
                                emit failed(tr("%1×%2 %3 does not fit %4 bytes of block data.")
                                                .arg(chosen.width)
                                                .arg(chosen.height)
                                                .arg(chosen.type)
                                                .arg(m_bytes.size()));
                                return;
                            }
                            m_guesses.insert(m_guesses.begin(), chosen);
                            if (m_dims) {
                                m_dims->put(m_virtualPath.toUtf8().constData(),
                                            io::TextureDims{.width = chosen.width,
                                                            .height = chosen.height,
                                                            .type = chosen.type,
                                                            .from = io::TextureDims::From::User});
                                m_dims->save();
                            }
                            showTexture(m_bytes, m_virtualPath);
                        },
                    .key = QStringLiteral("geometry")});
}

void PakBrowserPanel::showContextMenu(const QPoint& at) {
    const Selected picked = selection();
    if (picked.entry == nullptr)
        return;
    QMenu menu(this);
    const bool texture = !m_image.isNull();
    QAction* intoAddon = texture ? menu.addAction(tr("Extract into the addon…")) : nullptr;
    if (intoAddon != nullptr)
        intoAddon->setEnabled(m_addonWritable);
    const QAction* png = texture ? menu.addAction(tr("Save as PNG…")) : nullptr;
    const QAction* raw = menu.addAction(tr("Save the raw file…"));
    menu.addSeparator();
    const QAction* copyHref = menu.addAction(tr("Copy the in-game href"));
    const QAction* copyPath = menu.addAction(tr("Copy the path inside the pak"));

    const QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(at));
    if (chosen == nullptr)
        return;
    if (chosen == intoAddon)
        extractIntoAddon();
    else if (chosen == png)
        savePng();
    else if (chosen == raw)
        saveRaw();
    else if (chosen == copyHref)
        QApplication::clipboard()->setText(QLatin1Char('/') + picked.virtualPath);
    else if (chosen == copyPath)
        QApplication::clipboard()->setText(picked.virtualPath);
}

void PakBrowserPanel::savePng() {
    if (m_image.isNull())
        return;
    QString stem = m_virtualPath.section(u'/', -1);
    stem = stem.left(stem.indexOf(QLatin1String(".(")));
    const QString file = QFileDialog::getSaveFileName(
        this, tr("Save texture as PNG"), stem + QStringLiteral(".png"),
        tr("PNG image (*.png)"));
    if (file.isEmpty())
        return;
    schedule(this,
             {.title = tr("Save texture as PNG"),
              .work =
                  [file, image = m_image](base::Job& job) {
                      FileBatch batch(job);
                      if (!image.save(io::toQString(batch.stage(io::toPath(file))), "PNG")) {
                          job.error() = tr("Cannot write %1").arg(file);
                          return;
                      }
                      batch.commit();
                  },
              .ready =
                  [this, file, size = m_image.size()] {
                      emit logged(
                          tr("Saved %1 (%2×%3).").arg(file).arg(size.width()).arg(size.height()));
                  },
              .access = Access::Document});
}

void PakBrowserPanel::saveRaw() {
    const Selected picked = selection();
    if (picked.entry == nullptr)
        return;
    const QString file = QFileDialog::getSaveFileName(this, tr("Save the raw file"),
                                                      m_virtualPath.section(u'/', -1));
    if (file.isEmpty())
        return;
    // Streamed, not buffered: this is the door the multi-hundred-megabyte
    // videos in Video.pak go out of.
    schedule(this,
             {.title = tr("Save the raw file"),
              .work =
                  [file, index = m_index, picked](base::Job& job) {
                      const auto pak = io::PakArchive::open(index->pakOf(*picked.entry).path);
                      if (!pak) {
                          job.error() = pak.error();
                          return;
                      }
                      const auto* entry = pak->find(index->nameOf(*picked.entry));
                      if (entry == nullptr) {
                          job.error() = tr("%1 is no longer in its pak — reload the index.")
                                            .arg(picked.virtualPath);
                          return;
                      }
                      FileBatch batch(job);
                      if (const auto res = pak->extractTo(*entry, batch.stage(io::toPath(file)));
                          !res) {
                          job.error() = res.error();
                          return;
                      }
                      batch.commit();
                  },
              .ready =
                  [this, file, size = picked.entry->uncompressedSize] {
                      emit logged(tr("Saved %1 (%2).").arg(file, humanSize(size)));
                  },
              .access = Access::Document});
}

QByteArray PakBrowserPanel::dragPayload() const {
    // Only what is previewed can be dragged, and only when its geometry is
    // settled: the drop has to write a descriptor, and a descriptor with a
    // guessed size that nobody looked at is exactly what this dock exists to
    // stop happening.
    const QTreeWidgetItem* const item = m_tree->currentItem();
    if (item == nullptr || m_virtualPath.isEmpty() || m_guesses.empty() ||
        m_chosen >= m_guesses.size())
        return {};
    if (item->data(0, kPathRole).toString() != m_virtualPath)
        return {};
    // The line above is the bound.
    const io::TextureGuess& g = std::span{m_guesses}.subspan(m_chosen).front();
    return QStringLiteral("%1\n%2\n%3\n%4")
        .arg(m_virtualPath, g.type)
        .arg(g.width)
        .arg(g.height)
        .toUtf8();
}

void PakBrowserPanel::startEntryDrag() {
    const QByteArray payload = dragPayload();
    if (payload.isEmpty())
        return;
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kPakEntryMime), payload);
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    if (!m_image.isNull()) {
        // The picture itself as the cursor: what is about to land is what you
        // are looking at, which a generic drag icon cannot say.
        constexpr int kThumbSide = 64;
        const QPixmap thumb = QPixmap::fromImage(
            m_image.scaled(kThumbSide, kThumbSide, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        drag->setPixmap(thumb);
        drag->setHotSpot(QPoint(thumb.width() / 2, thumb.height() / 2));
    }
    static_cast<void>(drag->exec(Qt::CopyAction));
}

void PakBrowserPanel::extractIntoAddon() {
    if (m_guesses.empty() || m_chosen >= m_guesses.size())
        return;
    // The line above is the bound.
    const io::TextureGuess& g = std::span{m_guesses}.subspan(m_chosen).front();
    emit insertRequested(m_virtualPath, io::TextureDims{.width = g.width,
                                                        .height = g.height,
                                                        .type = g.type,
                                                        .from = io::TextureDims::From::User});
}

void PakBrowserPanel::clearPreview(const QString& why) {
    m_bytes.clear();
    m_virtualPath.clear();
    m_guesses.clear();
    m_image = QImage();
    m_canvas->setImage(m_image);
    for (QAbstractButton* b : m_guessButtons->buttons()) {
        m_guessButtons->removeButton(b);
        b->deleteLater();
    }
    m_custom->setVisible(false);
    setStatus(why);
}

void PakBrowserPanel::setStatus(const QString& text) { m_status->setText(text); }

QImage PakBrowserPanel::previewImage() const { return m_image; }

QString PakBrowserPanel::statusText() const { return m_status->text(); }

} // namespace aoui::app
