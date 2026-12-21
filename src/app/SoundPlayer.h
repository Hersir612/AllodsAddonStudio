#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QWidget>

#include "io/fsb5.h"

class QComboBox;
class QLabel;
class QMenu;
class QSlider;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace aoui::io {
class AudioPlayer;
}
namespace aoui::model {
class XdbObject;
}
namespace aoui::app::sounds {
// Opaque here on purpose: the full definition (app/addon_sounds.h) pulls the
// reflected model headers in, and moc reads this header.
enum class Slot : std::uint8_t;
} // namespace aoui::app::sounds

namespace aoui::app {

// The Sounds dock: every sound the open addon declares, with the three things
// one does to a sound within reach of the list -- add more, hear one, and make
// the selected widget play it.
//
// It used to be a transport and nothing else: a player that showed something
// only after a sound node had been found and clicked in the tree, with the
// import in the Edit menu, the registration in the File menu and the binding
// to a widget nowhere at all. "How is this tab related to the tree" had no
// answer because there was none. Now there are two, and both are on screen:
// the list is the addon's (it does not depend on the selection), and the line
// above it says what the SELECTED widget plays and when.
//
// The panel holds values only -- names, events, bank paths -- never a pointer
// into the graph: it outlives every reload and every emulator run, and the
// window refills it (setSounds / setSelection) whenever the graph or the
// selection changes. It edits nothing itself; its buttons emit, the window
// (which owns the undo stack and the document) acts.
class SoundPlayer : public QWidget {
    Q_OBJECT

public:
    // One declared sound, as a row.
    struct Row {
        QString group;    // the Lua group (UIAddon.soundsGroups[].groupName)
        QString name;     // the Lua name within it
        QString event;    // "project/event" -- what a widget sound points at
        QString bankPath; // the addon-local .bsb holding it; empty if there is none
        int uses = 0;     // widget slots that play it
    };

    // What the tree's selection plays, slot by slot (indexed by sounds::Slot).
    static constexpr std::size_t kSlotCount = 4;
    struct Selection {
        QString title;       // "DemoButton — WidgetButton"; empty = nothing selected
        bool widget = false; // a widget (anything else cannot play a sound)
        bool button = false; // a button: press and hover apply as well
        std::array<QStringList, kSlotCount> events{};
    };

    enum class Addon : std::uint8_t { None, Open };

    explicit SoundPlayer(QWidget* parent = nullptr);

    // The addon's declared sounds; `Addon::None` while nothing is open. Keeps
    // the current row (by event) across a refill.
    void setSounds(Addon addon, std::vector<Row> rows);
    // What the selected object plays -- the line above the list, the bold rows,
    // and which of the Assign actions are available.
    void setSelection(const Selection& selection);
    // Make this sound the current row and load it (after an import: the thing
    // just added is the thing in front of the user).
    void reveal(const QString& event);

    // Ask for these files to be added to the addon: the audio ones among them
    // (wav, mp3, ogg, flac -- by suffix, any case), and only while an addon is
    // open. Returns how many were taken; a drop onto the panel ends up here.
    [[nodiscard]] int offerFiles(const QStringList& paths);

    // Load (but do not start) an external sound file; shows an error in the
    // status line on failure.
    void openFile(const QString& path);

    // Tree-selection entry point for SOUND objects: an FMOD project, a widget
    // sound or a related-sounds group loads its .bsb bank and offers every
    // sample. Anything else leaves the player untouched, so a loaded clip
    // survives browsing the rest of the tree.
    void showObject(model::XdbObject* obj);

    // The words for "when", as they read after "plays": in the menus, in the
    // line above the list and in the window's log lines.
    [[nodiscard]] static QString slotLabel(sounds::Slot slot);

    // Read-back for the suites.
    [[nodiscard]] QStringList listedEvents() const;
    [[nodiscard]] QString selectionLine() const;
    [[nodiscard]] QString currentEvent() const;
    [[nodiscard]] bool canAssign(sounds::Slot slot) const;
    [[nodiscard]] bool hasClip() const;

signals:
    // Audio files to add to the addon (the button's dialog, or a drop).
    void addRequested(const QStringList& files);
    // Point the selected widget's `slot` at `event`; an empty event clears it.
    void assignRequested(aoui::app::sounds::Slot slot, const QString& event);
    // Take a sound out of its group (the bank keeps the sample).
    void removeRequested(const QString& group, const QString& name);
    // Select the widgets that play it.
    void usagesRequested(const QString& event);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private slots:
    void chooseFile();
    void chooseFilesToAdd();
    void togglePlay();
    void sampleChosen(int index);

private:
    void refreshTransport();
    void refreshClock();
    // Set up the label/slider/transport for the clip just loaded into the player.
    void presentClip(const QString& label);
    void clearBank();
    void loadBank(const QString& bankPath, std::function<void()> ready);
    // Load the current row's sample; `Autoplay::Yes` starts it.
    enum class Autoplay : std::uint8_t { No, Yes };
    void decodeSample(int index, Autoplay autoplay);
    void loadRow(const QTreeWidgetItem* item, Autoplay autoplay);
    [[nodiscard]] const Row* rowOf(const QTreeWidgetItem* item) const;
    void fillAssignMenu(QMenu* menu);
    void updateActions();   // which buttons make sense right now
    void updateHighlights(); // bold = played by the selection
    void showListMenu(const QPoint& pos);
    [[nodiscard]] static QString mmss(qint64 seconds);
    void copyLuaCall(const Row& row);
    void bringCurrentRowIntoView();

    io::AudioPlayer* m_player = nullptr;
    QString m_path;          // currently loaded file (for the label / fallback)
    bool m_seeking = false;  // guard: slider move vs programmatic update

    // The addon bank behind the sample picker (kept parsed; samples decode lazily).
    QString m_bankPath;
    std::shared_ptr<const io::fsb5::Parsed> m_bank;
    unsigned m_request = 0;

    Addon m_addon = Addon::None;
    std::vector<Row> m_rows;
    Selection m_selection;

    QLabel* m_context = nullptr;  // what the selection plays
    QLabel* m_empty = nullptr;    // shown instead of the list while it has no rows
    QTreeWidget* m_list = nullptr;
    QToolButton* m_add = nullptr;
    QToolButton* m_assign = nullptr;
    QToolButton* m_copyLua = nullptr; // the way a SCRIPT plays the selected sound
    QLabel* m_name = nullptr;     // the loaded clip, or why nothing is loaded
    QComboBox* m_samples = nullptr;
    QToolButton* m_open = nullptr;
    QToolButton* m_play = nullptr;
    QToolButton* m_stop = nullptr;
    QSlider* m_seek = nullptr;
    QLabel* m_clock = nullptr;
};

} // namespace aoui::app
