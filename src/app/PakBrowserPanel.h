#pragma once

// Browsing the client's own resources.
//
// The game ships its interface in .pak archives -- 711 of them, 365 thousand
// entries, and every stock texture the editor has ever had to be told about by
// hand. This dock is the other half of that: find a resource, look at it,
// and put it in the addon.
//
// Two things shape the implementation. First, scale: 365 thousand tree items
// is minutes of construction and hundreds of megabytes, so the tree holds only
// what is expanded and folders are contiguous slices of io::PakIndex::order().
// Second, the paks carry no descriptors, so a texture's geometry is recovered
// rather than read -- and because that recovery is right about seven times in
// eight, the panel shows its runners-up as thumbnails and lets a person pick.

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <QImage>
#include <QString>
#include <QWidget>

#include "io/pak_index.h"
#include "io/texture_dims.h"
#include "io/texture_probe.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QButtonGroup;
class QHBoxLayout;

namespace aoui::app {

// The mime type a drag out of this dock carries: UTF-8
// "<virtualPath>\n<type>\n<width>\n<height>" -- the entry, and the geometry the
// person settled on for it. The canvas accepts it and asks the window to lift
// the texture into the addon and put a widget wearing it at the drop point.
//
// A second mime rather than the palette's: a prototype names a template in the
// catalog, this names a file in a client archive, and a drop has to tell them
// apart before it decides what to write.
inline constexpr const char* kPakEntryMime = "application/x-aoui-pakentry";

class TextureCanvas;

class PakBrowserPanel : public QWidget {
    Q_OBJECT

public:
    explicit PakBrowserPanel(QWidget* parent = nullptr);
    ~PakBrowserPanel() override;

    // A QWidget with live child pointers: copying/moving is meaningless.
    PakBrowserPanel(const PakBrowserPanel&) = delete("widgets are not copyable");
    PakBrowserPanel& operator=(const PakBrowserPanel&) = delete("widgets are not copyable");
    PakBrowserPanel(PakBrowserPanel&&) = delete("widgets are not copyable");
    PakBrowserPanel& operator=(PakBrowserPanel&&) = delete("widgets are not copyable");

    // Where to look for the client, when the packs folder is being derived
    // from an open addon rather than from the setting.
    void setAddonDir(const std::filesystem::path& dir);
    // Whether "Extract into the addon" has somewhere to go.
    void setAddonWritable(bool writable);

public slots:
    // Load (or reload) the index. Safe to call when nothing is configured --
    // it just reports that. Never called from the constructor: booting the
    // window must not read 711 archives.
    void loadIndex();
    void rebuildIndex();

    // Type `needle` into the search box and select the first hit. Exists for
    // the AOUI_PAKSEARCH hook -- documentation screenshots of a particular
    // resource, and the headless check that the preview path really decodes.
    void revealFirstMatch(const QString& needle);

    // What a drag out of this dock carries, or empty when the selection is not
    // something the canvas could wear (see kPakEntryMime). Public because the
    // gesture cannot be tested through QDrag -- exec() runs its own event loop
    // and waits for a mouse that a headless suite does not have.
    [[nodiscard]] QByteArray dragPayload() const;

public:
    // What the canvas is showing, null when the selection is not a texture.
    // Exposed for testing, like TexturePreview::resolveTexture.
    [[nodiscard]] QImage previewImage() const;
    // The status line under it -- the same, and the one place the recovered
    // geometry is stated in words.
    [[nodiscard]] QString statusText() const;

signals:
    // Write this entry into the open addon as a texture asset.
    void insertRequested(const QString& virtualPath, const io::TextureDims& dims);
    void logged(const QString& message);
    void failed(const QString& message);

private:
    struct Selected {
        const io::PakIndex::Entry* entry = nullptr;
        QString virtualPath;
    };

    void populateRoot();
    void expandItem(QTreeWidgetItem* item);
    void addChildren(QTreeWidgetItem* parent, const QString& prefix);
    void runSearch();
    void searchIndex(bool selectFirst);
    void selectionChanged();
    void showContextMenu(const QPoint& at);
    void applyGuess(std::size_t which);
    void chooseGeometryByHand();
    void savePng();
    void saveRaw();
    void extractIntoAddon();
    // Carries the previewed entry (and the geometry chosen for it) out of the
    // dock as a drag the canvas understands.
    void startEntryDrag();

    [[nodiscard]] Selected selection() const;
    [[nodiscard]] static std::optional<QByteArray>
    bytesOf(const std::shared_ptr<const io::PakIndex>& index, const io::PakIndex::Entry& entry,
            QString& error);
    void showTexture(const QByteArray& bytes, const QString& virtualPath);
    void clearPreview(const QString& why);
    void setStatus(const QString& text);

    void showIndex();
    QString pendingSearch_;
    std::filesystem::path loading_;
    std::shared_ptr<const io::PakIndex> m_index;
    std::filesystem::path m_packsDir;
    std::filesystem::path m_addonDir;
    std::unique_ptr<io::TextureDimsCache> m_dims;
    bool m_addonWritable = false;

    // The current texture selection: the ranked readings and which one is on
    // screen, so the thumbnails and the save actions agree with the canvas.
    std::vector<io::TextureGuess> m_guesses;
    std::size_t m_chosen = 0;
    QByteArray m_bytes;      // raw entry bytes of the current selection
    QImage m_image;          // decoded, when the selection is a texture
    QString m_virtualPath;

    QLabel* m_where = nullptr;
    QLineEdit* m_search = nullptr;
    QComboBox* m_kind = nullptr;
    QPushButton* m_rebuild = nullptr;
    QTreeWidget* m_tree = nullptr;
    TextureCanvas* m_canvas = nullptr;
    QLabel* m_status = nullptr;
    QHBoxLayout* m_guessRow = nullptr;
    QButtonGroup* m_guessButtons = nullptr;
    QPushButton* m_custom = nullptr;
    QTimer* m_searchDebounce = nullptr;
};

} // namespace aoui::app
