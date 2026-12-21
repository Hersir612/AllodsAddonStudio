// The addon's sounds as the editor sees them (app/addon_sounds.h), the two undo
// commands that change them (app/graph_commands.h) and the Sounds dock that
// lists them (app/SoundPlayer.h) -- on a graph built in memory: no bank, no
// files, no window. What a sound file turns into on disk is test_sound's
// business; that the whole path works in the real window is gui_sounds'.
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QClipboard>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QToolButton>
#include <QUndoStack>
#include <QtTest/QtTest>

#include "app/SoundPlayer.h"
#include "app/addon_sounds.h"
#include "app/graph_commands.h"
#include "model/ref.h"
#include "model/sounds.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_types.h"

using namespace aoui;
using app::SoundPlayer;
using app::sounds::Slot;

namespace {

// An addon with two declared sounds, a two-variant button and a panel.
struct Addon {
    std::vector<std::unique_ptr<model::XdbObject>> keep;
    model::UIAddon* addon = nullptr;
    model::UIRelatedSounds* related = nullptr;
    model::FMODProject* project = nullptr;
    model::WidgetForm* form = nullptr;
    model::WidgetButton* button = nullptr;
    model::WidgetPanel* panel = nullptr;
    model::UIWidgetSound* click = nullptr; // wraps "demo/click"
    model::UIWidgetSound* whoosh = nullptr; // wraps "demo/whoosh"

    template <typename T>
    T* make() {
        auto made = std::make_unique<T>();
        T* const raw = made.get();
        keep.push_back(std::move(made));
        return raw;
    }

    Addon()
        : addon(make<model::UIAddon>()), related(make<model::UIRelatedSounds>()),
          project(make<model::FMODProject>()), form(make<model::WidgetForm>()),
          button(make<model::WidgetButton>()), panel(make<model::WidgetPanel>()),
          click(make<model::UIWidgetSound>()), whoosh(make<model::UIWidgetSound>()) {
        for (const char* const name : {"click", "whoosh"})
            related->Items.push_back(
                {.name = name,
                 .resource = {.name = std::string("demo/") + name,
                              .project = {.target = project, .href = {}}}});
        addon->soundsGroups.push_back(
            {.groupName = "Sounds", .sounds = {.target = related, .href = {}}});
        click->sound.name = "demo/click";
        whoosh->sound.name = "demo/whoosh";
        button->Name = "Go";
        button->Variants.resize(2);
        panel->Name = "Box";
        form->Children.push_back({.target = button, .href = {}});
        form->Children.push_back({.target = panel, .href = {}});
        addon->Form = {.target = form, .href = {}};
    }

    [[nodiscard]] static model::Ref<model::WidgetSoundBase> ref(model::UIWidgetSound* sound) {
        return {.target = sound, .href = {}};
    }
};

std::vector<SoundPlayer::Row> rowsOf(model::UIAddon& addon) {
    std::vector<SoundPlayer::Row> rows;
    for (const app::sounds::Entry& entry : app::sounds::list(addon))
        rows.push_back({.group = entry.group,
                        .name = entry.name,
                        .event = entry.event,
                        .bankPath = {},
                        .uses = entry.uses});
    return rows;
}

SoundPlayer::Selection selectionOf(const model::Widget& widget, const QString& title) {
    SoundPlayer::Selection selection{.title = title,
                                     .widget = true,
                                     .button = dynamic_cast<const model::WidgetButton*>(&widget) !=
                                               nullptr,
                                     .events = {}};
    for (const Slot slot : app::sounds::kSlots)
        selection.events.at(std::to_underlying(slot)) = app::sounds::eventsOf(widget, slot);
    return selection;
}

class TestSoundPanel : public QObject {
    Q_OBJECT

private slots:
    void theAddonsSoundsAreListedWithWhoPlaysThem();
    void aButtonSlotGoesIntoEveryVariant();
    void aButtonWithNoVariantsGetsOneToCarryTheSound();
    void assigningIsOneUndoStep();
    void theRegistryCommandPutsBothListsBack();
    void theLuaSnippetNamesTheGroupAndTheSound();
    void theLuaCallIsOneButtonAway();
    void thePanelListsWhatItIsGiven();
    void thePanelSaysWhatTheSelectionPlays();
    void assignIsOfferedOnlyWhereItApplies();
    void aDroppedAudioFileAsksToBeAdded();
};

void TestSoundPanel::theAddonsSoundsAreListedWithWhoPlaysThem() {
    const Addon a;
    std::vector<app::sounds::Entry> listed = app::sounds::list(*a.addon);
    QCOMPARE(listed.size(), std::size_t{2});
    QCOMPARE(listed.at(0).group, QStringLiteral("Sounds"));
    QCOMPARE(listed.at(0).name, QStringLiteral("click"));
    QCOMPARE(listed.at(0).event, QStringLiteral("demo/click"));
    QCOMPARE(listed.at(0).project, a.project);
    QCOMPARE(listed.at(0).uses, 0);

    // Press on both variants is ONE slot of one widget; show on the panel is another.
    a.button->Variants.at(0).soundPress = Addon::ref(a.click);
    a.button->Variants.at(1).soundPress = Addon::ref(a.click);
    a.panel->soundShow = Addon::ref(a.click);
    a.panel->soundHide = Addon::ref(a.whoosh);
    listed = app::sounds::list(*a.addon);
    QCOMPARE(listed.at(0).uses, 2);
    QCOMPARE(listed.at(1).uses, 1);

    QCOMPARE(app::sounds::eventsOf(*a.button, Slot::Press),
             QStringList{QStringLiteral("demo/click")});
    QVERIFY(app::sounds::eventsOf(*a.button, Slot::Over).isEmpty());
    QCOMPARE(app::sounds::eventsOf(*a.panel, Slot::Hide),
             QStringList{QStringLiteral("demo/whoosh")});
    // A panel has no press: asking is answered with nothing, not with a crash.
    QVERIFY(app::sounds::eventsOf(*a.panel, Slot::Press).isEmpty());
    QVERIFY(!app::sounds::slotApplies(*a.panel, Slot::Press));
    QVERIFY(app::sounds::slotApplies(*a.panel, Slot::Show));
    QVERIFY(app::sounds::slotApplies(*a.button, Slot::Over));
    QCOMPARE(app::sounds::sampleOf(QStringLiteral("demo/click")), QStringLiteral("click"));
}

void TestSoundPanel::aButtonSlotGoesIntoEveryVariant() {
    const Addon a;
    const app::sounds::WidgetSounds before = app::sounds::capture(*a.button);
    const app::sounds::WidgetSounds pressed =
        app::sounds::withSlot(before, Slot::Press, Addon::ref(a.click));
    QCOMPARE(pressed.variants.size(), std::size_t{2});
    for (const model::WidgetButtonVariant& variant : pressed.variants) {
        QCOMPARE(variant.soundPress.target, a.click);
        QVERIFY(variant.soundOver.empty()); // the other slot is not touched
    }
    // Hover is its own slot; clearing press leaves it standing.
    const app::sounds::WidgetSounds both =
        app::sounds::withSlot(pressed, Slot::Over, Addon::ref(a.whoosh));
    const app::sounds::WidgetSounds cleared = app::sounds::withSlot(both, Slot::Press, {});
    for (const model::WidgetButtonVariant& variant : cleared.variants) {
        QVERIFY(variant.soundPress.empty());
        QCOMPARE(variant.soundOver.target, a.whoosh);
    }
    // Show and hide are the widget's own, not the variants'.
    const app::sounds::WidgetSounds shown =
        app::sounds::withSlot(before, Slot::Show, Addon::ref(a.whoosh));
    QCOMPARE(shown.show.target, a.whoosh);
    QVERIFY(shown.hide.empty());
    QVERIFY(shown.variants.at(0).soundPress.empty());
}

void TestSoundPanel::aButtonWithNoVariantsGetsOneToCarryTheSound() {
    const Addon a;
    a.button->Variants.clear();
    const app::sounds::WidgetSounds bare = app::sounds::capture(*a.button);
    // Clearing a slot that was never set must not invent a variant...
    QVERIFY(app::sounds::withSlot(bare, Slot::Press, {}).variants.empty());
    // ...assigning one does, because the sound has nowhere else to live.
    const app::sounds::WidgetSounds pressed =
        app::sounds::withSlot(bare, Slot::Press, Addon::ref(a.click));
    QCOMPARE(pressed.variants.size(), std::size_t{1});
    QCOMPARE(pressed.variants.front().soundPress.target, a.click);
}

void TestSoundPanel::assigningIsOneUndoStep() {
    const Addon a;
    QUndoStack stack;
    int refreshed = 0;
    stack.push(new app::AssignSoundCommand(
        a.button,
        app::sounds::withSlot(app::sounds::capture(*a.button), Slot::Press, Addon::ref(a.click)),
        QStringLiteral("press"), [&refreshed](const model::Widget*) { ++refreshed; }));
    QCOMPARE(stack.count(), 1);
    QCOMPARE(app::sounds::eventsOf(*a.button, Slot::Press),
             QStringList{QStringLiteral("demo/click")});
    stack.undo();
    QVERIFY(app::sounds::eventsOf(*a.button, Slot::Press).isEmpty());
    QCOMPARE(a.button->Variants.size(), std::size_t{2}); // the variants themselves stay
    stack.redo();
    QCOMPARE(a.button->Variants.at(1).soundPress.target, a.click);
    QCOMPARE(refreshed, 3); // the views are told every time
}

void TestSoundPanel::theRegistryCommandPutsBothListsBack() {
    Addon a;
    auto* const second = a.make<model::UIRelatedSounds>();
    QUndoStack stack;
    // A new group with one sound of its own.
    app::SoundRegistryCommand::State after{.groups = a.addon->soundsGroups, .items = {}};
    after.groups.push_back({.groupName = "Alerts", .sounds = {.target = second, .href = {}}});
    after.items.push_back({.name = "beep", .resource = {.name = "demo/beep", .project = {}}});
    stack.push(new app::SoundRegistryCommand(a.addon, second, std::move(after),
                                             QStringLiteral("add"), [] {}));
    QCOMPARE(app::sounds::list(*a.addon).size(), std::size_t{3});
    QCOMPARE(app::sounds::list(*a.addon).back().group, QStringLiteral("Alerts"));
    stack.undo();
    QCOMPARE(a.addon->soundsGroups.size(), std::size_t{1});
    QVERIFY(second->Items.empty());
    QCOMPARE(app::sounds::list(*a.addon).size(), std::size_t{2});
    stack.redo();
    QCOMPARE(second->Items.size(), std::size_t{1});
}

void TestSoundPanel::theLuaSnippetNamesTheGroupAndTheSound() {
    const Addon a;
    const QString lua = app::sounds::luaSnippet(app::sounds::list(*a.addon).front());
    QVERIFY(lua.contains(QStringLiteral("common.GetAddonRelatedSoundGroup(\"Sounds\")")));
    QVERIFY(lua.contains(QStringLiteral("GetSound(\"click\")")));
    QVERIFY(lua.contains(QStringLiteral("common.CreateSound(")));
    QVERIFY(lua.contains(QStringLiteral(":Play()")));
}

// Most addons play sounds from a script: the call is a button on the panel,
// live only while a sound is selected.
void TestSoundPanel::theLuaCallIsOneButtonAway() {
    const Addon a;
    SoundPlayer panel;
    auto* const copy = panel.findChild<QToolButton*>(QStringLiteral("copyLuaCall"));
    QVERIFY(copy != nullptr);
    panel.setSounds(SoundPlayer::Addon::Open, rowsOf(*a.addon));
    QVERIFY(!copy->isEnabled()); // nothing selected yet
    panel.reveal(QStringLiteral("demo/whoosh"));
    QVERIFY(copy->isEnabled());
    QGuiApplication::clipboard()->clear();
    copy->click();
    const QString lua = QGuiApplication::clipboard()->text();
    QVERIFY(lua.contains(QStringLiteral("common.GetAddonRelatedSoundGroup(\"Sounds\")")));
    QVERIFY(lua.contains(QStringLiteral("GetSound(\"whoosh\")")));
    // An emptied list has nothing to copy.
    panel.setSounds(SoundPlayer::Addon::Open, {});
    QVERIFY(!copy->isEnabled());
}

void TestSoundPanel::thePanelListsWhatItIsGiven() {
    const Addon a;
    SoundPlayer panel;
    // Nothing open: nothing listed, and nothing to assign to.
    QVERIFY(panel.listedEvents().isEmpty());
    QVERIFY(!panel.canAssign(Slot::Show));

    panel.setSounds(SoundPlayer::Addon::Open, rowsOf(*a.addon));
    QCOMPARE(panel.listedEvents(),
             (QStringList{QStringLiteral("demo/click"), QStringLiteral("demo/whoosh")}));
    QVERIFY(panel.currentEvent().isEmpty());
    panel.reveal(QStringLiteral("demo/whoosh"));
    QCOMPARE(panel.currentEvent(), QStringLiteral("demo/whoosh"));
    // No bank behind the row: selecting it says so instead of loading a clip.
    QVERIFY(!panel.hasClip());

    // A refill keeps the row the user was on.
    a.panel->soundShow = Addon::ref(a.whoosh);
    panel.setSounds(SoundPlayer::Addon::Open, rowsOf(*a.addon));
    QCOMPARE(panel.currentEvent(), QStringLiteral("demo/whoosh"));
    // ...and a reload onto an addon without that sound simply has no current row.
    panel.setSounds(SoundPlayer::Addon::Open, {});
    QVERIFY(panel.currentEvent().isEmpty());
    QVERIFY(panel.listedEvents().isEmpty());
}

void TestSoundPanel::thePanelSaysWhatTheSelectionPlays() {
    const Addon a;
    SoundPlayer panel;
    panel.setSounds(SoundPlayer::Addon::Open, rowsOf(*a.addon));
    const QString nothing = panel.selectionLine();
    QVERIFY(!nothing.isEmpty()); // a hint, not a blank line

    a.button->Variants.at(0).soundPress = Addon::ref(a.click);
    a.button->Variants.at(1).soundPress = Addon::ref(a.click);
    panel.setSelection(selectionOf(*a.button, QStringLiteral("Go — WidgetButton")));
    const QString line = panel.selectionLine();
    QVERIFY(line.contains(QStringLiteral("Go — WidgetButton")));
    QVERIFY2(line.contains(QStringLiteral("click")), qPrintable(line));
    QVERIFY(line.contains(SoundPlayer::slotLabel(Slot::Press)));
    QVERIFY(line.contains(SoundPlayer::slotLabel(Slot::Over))); // a button: all four slots
    QVERIFY(line.contains(SoundPlayer::slotLabel(Slot::Hide)));

    // A panel has no press or hover, and the line does not pretend it has.
    panel.setSelection(selectionOf(*a.panel, QStringLiteral("Box — WidgetPanel")));
    const QString box = panel.selectionLine();
    QVERIFY(box.contains(SoundPlayer::slotLabel(Slot::Show)));
    QVERIFY(!box.contains(SoundPlayer::slotLabel(Slot::Press)));
    QVERIFY(!box.contains(QStringLiteral("click")));

    // Something that is not a widget at all (a layer, a texture) plays nothing.
    panel.setSelection({.title = QStringLiteral("WidgetLayerSimpleTexture"),
                        .widget = false,
                        .button = false,
                        .events = {}});
    QVERIFY(panel.selectionLine().contains(QStringLiteral("WidgetLayerSimpleTexture")));
    QVERIFY(!panel.canAssign(Slot::Show));

    panel.setSelection({});
    QCOMPARE(panel.selectionLine(), nothing);
}

void TestSoundPanel::assignIsOfferedOnlyWhereItApplies() {
    const Addon a;
    SoundPlayer panel;
    panel.setSounds(SoundPlayer::Addon::Open, rowsOf(*a.addon));
    for (const Slot slot : app::sounds::kSlots)
        QVERIFY(!panel.canAssign(slot)); // nothing selected

    panel.setSelection(selectionOf(*a.panel, QStringLiteral("Box")));
    QVERIFY(panel.canAssign(Slot::Show));
    QVERIFY(panel.canAssign(Slot::Hide));
    QVERIFY(!panel.canAssign(Slot::Press));
    QVERIFY(!panel.canAssign(Slot::Over));

    panel.setSelection(selectionOf(*a.button, QStringLiteral("Go")));
    for (const Slot slot : app::sounds::kSlots)
        QVERIFY(panel.canAssign(slot));
}

void TestSoundPanel::aDroppedAudioFileAsksToBeAdded() {
    SoundPlayer panel;
    const QSignalSpy asked(&panel, &SoundPlayer::addRequested);
    const QStringList dropped{QStringLiteral("/somewhere/Click.WAV"),
                              QStringLiteral("/somewhere/readme.txt"),
                              QStringLiteral("/somewhere/boom.ogg")};

    // With no addon open there is nowhere to add to: the drop is not taken.
    QCOMPARE(panel.offerFiles(dropped), 0);
    QCOMPARE(asked.count(), 0);

    panel.setSounds(SoundPlayer::Addon::Open, {});
    QCOMPARE(panel.offerFiles(dropped), 2);
    QCOMPARE(asked.count(), 1);
    // The audio files only, whatever the case of the suffix.
    QCOMPARE(asked.at(0).at(0).toStringList(),
             (QStringList{QStringLiteral("/somewhere/Click.WAV"),
                          QStringLiteral("/somewhere/boom.ogg")}));
    // Nothing audible among them: nothing is asked for.
    QCOMPARE(panel.offerFiles({QStringLiteral("/somewhere/readme.txt")}), 0);
    QCOMPARE(asked.count(), 1);
}

} // namespace

QTEST_MAIN(TestSoundPanel)
#include "test_sound_panel.moc"
