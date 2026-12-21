#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include "app/BreakpointDialog.h"
#include "app/EmulatorPanel.h"
#include "app/EmulatorSession.h"
#include "app/OutputPane.h"
#include "base/fs_util.h"
#include "base/narrow_number.h"
#include "emu/addon_runtime.h"
#include "emu/combat_director.h"
#include "emu/combat_script.h"
#include "emu/class_action_presets.h"
#include "emu/dnd.h"
#include "emu/host_common.h"
#include "emu/host_world.h"
#include "emu/input_journal.h"
#include "emu/sandbox_layout.h"
#include "emu/screen_geometry.h"
#include "emu/world_document.h"
#include "emu/world_fixture.h"
#include "emu/world_items.h"
#include "emu/world_progress.h"
#include "emu/world_roster.h"
#include "io/archive_extract.h"
#include "io/cur.h"

// EmulatorPanel, the world rows: the zone, the target, the pools, the fixture,
// the set of addons, the fight and drag-and-drop -- what the run is told about
// the world, and what it tells back.

namespace aoui::app {

void EmulatorPanel::buildWorldRow(QVBoxLayout& column) {
    // The world knobs. Each one changes the fixture AND sends the event the
    // client sends, because an addon reacts to the event, not to the change.
    auto* worldRow = new QHBoxLayout;
    worldRow->addWidget(new QLabel(tr("Zone:"), this));
    m_zone->setToolTip(tr("Zone name reported by cartographer.GetCurrentZoneInfo"));
    connect(m_zone, &QLineEdit::returnPressed, this, &EmulatorPanel::applyZone);
    worldRow->addWidget(m_zone, 1);
    m_subZone->setPlaceholderText(tr("sub-zone"));
    connect(m_subZone, &QLineEdit::returnPressed, this, &EmulatorPanel::applyZone);
    worldRow->addWidget(m_subZone, 1);
    auto* const move = new QPushButton(tr("Move"), this);
    move->setToolTip(tr("Announce the zone change to the addon"));
    connect(move, &QPushButton::clicked, this, &EmulatorPanel::applyZone);
    worldRow->addWidget(move);
    // The game window. The choice is the window the next run starts in ("Auto"
    // is the one the monitor gives); choosing while a run is on is also the
    // player resizing the window, which the addon hears as
    // EVENT_POS_CONVERTER_CHANGED -- and the one way to see a layout at a
    // resolution or an aspect nobody on the team plays at.
    //
    // Item data: an empty QSize is "Auto", a null QVariant is "Other…", any
    // other size is that size.
    worldRow->addWidget(new QLabel(tr("Window:"), this));
    m_window->setObjectName(QStringLiteral("emuWindowSize"));
    m_window->addItem(tr("Auto"), QSize());
    for (const QSize size : EmulatorSession::kWindowPresets)
        m_window->addItem(windowSizeLabel(size), size);
    m_window->addItem(tr("Other…"), QVariant());
    m_window->setToolTip(tr("The game window a run starts in (Auto: the monitor's, 1920×1080 "
                            "at most and 1366×768 at least). Chosen during a run, it also "
                            "resizes the window: the virtual screen follows the client's rule, "
                            "and the addon hears EVENT_POS_CONVERTER_CHANGED"));
    connect(m_window, &QComboBox::activated, this, [this](int index) {
        if (m_session == nullptr)
            return;
        const QVariant item = m_window->itemData(index);
        std::optional<QSize> chosen;
        if (item.isNull()) {
            chosen = askGameWindow(this, m_session->resolvedStartWindow());
            if (!chosen.has_value()) {
                refreshWindowChoice(); // cancelled: back to what it was
                return;
            }
        } else if (!item.toSize().isEmpty()) {
            chosen = item.toSize();
        }
        m_session->chooseStartWindow(chosen);
        refreshWindowChoice();
    });
    worldRow->addWidget(m_window);
    column.addLayout(worldRow);
}

void EmulatorPanel::buildTargetRow(QVBoxLayout& column) {
    auto* targetRow = new QHBoxLayout;
    targetRow->addWidget(new QLabel(tr("Target:"), this));
    connect(m_target, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_updatingWorld)
            applyTarget(index);
    });
    m_target->setObjectName(QStringLiteral("emuTarget"));
    targetRow->addWidget(m_target, 1);
    auto* const invite = new QPushButton(tr("Trade invite"), this);
    invite->setObjectName(QStringLiteral("emuTradeInvite"));
    invite->setToolTip(tr("Receive a trade invitation from the selected friendly player"));
    connect(invite, &QPushButton::clicked, this, [this] {
        const auto* world = inputWorld();
        const auto id = selectedUnit();
        if (world != nullptr && id && world->canReceiveExchange(*id))
            poke(emu::InputEntry::PokeKind::ExchangeInvite, tr("Trade invite"));
    });
    targetRow->addWidget(invite);
    m_combat = new QCheckBox(tr("In combat"), this);
    connect(m_combat, &QCheckBox::toggled, this, [this](bool fighting) {
        // The Qt signal's bool stops here; everything below speaks the domain's
        // own state.
        if (!m_updatingWorld)
            applyCombat(fighting ? emu::WorldHost::CombatState::Fighting
                                 : emu::WorldHost::CombatState::Idle);
    });
    targetRow->addWidget(m_combat);
    // The documented default is that everything clips; honouring it re-cuts
    // every addon at once, so it is asked for rather than assumed.
    m_clipLikeGame = new QCheckBox(tr("Clip like the game"), this);
    m_clipLikeGame->setToolTip(
        tr("Cut every widget's content to its bounds, as the engine does by default — "
           "not only where the addon says clipContent"));
    connect(m_clipLikeGame, &QCheckBox::toggled, this, [this](bool likeTheGame) {
        if (m_session != nullptr)
            m_session->setClipFidelity(likeTheGame
                                           ? EmulatorSession::ClipFidelity::AsTheGameDoes
                                           : EmulatorSession::ClipFidelity::AsDeclared);
    });
    targetRow->addWidget(m_clipLikeGame);
    // A run hides what the addon hides, because that is what the player sees.
    // This tick is the way back out: an addon whose window did not appear is a
    // common thing to debug, and "it is there, just not shown" is an answer the
    // canvas can only give if it is asked to draw the hidden ones.
    m_showHidden = new QCheckBox(tr("Show hidden"), this);
    m_showHidden->setToolTip(
        tr("Draw the windows the addon has not shown (Visible=false), which a run leaves "
           "off screen as the game does — the editor's canvas always shows them"));
    connect(m_showHidden, &QCheckBox::toggled, this, [this](bool showEverything) {
        if (m_session != nullptr)
            m_session->setVisibilityFidelity(
                showEverything ? EmulatorSession::VisibilityFidelity::ShowEverything
                               : EmulatorSession::VisibilityFidelity::AsTheGameDoes);
    });
    targetRow->addWidget(m_showHidden);
    column.addLayout(targetRow);
}

void EmulatorPanel::buildPoolRow(QVBoxLayout& column) {
    // The avatar's pools. Editing the fixture file and restarting answers
    // "does the bar draw"; a slider answers "does it MOVE", which is the
    // question a health bar exists for -- and each change sends the event the
    // client sends, so an addon that only redraws on the event still keeps up.
    auto* poolRow = new QHBoxLayout;
    const auto addPool = [this, poolRow](const QString& label, QSlider*& slider,
                                         const QString& tip) {
        poolRow->addWidget(new QLabel(label, this));
        slider = new QSlider(Qt::Horizontal, this);
        slider->setRange(0, 100);
        slider->setValue(100);
        slider->setToolTip(tip);
        connect(slider, &QSlider::valueChanged, this, [this](int) {
            if (!m_updatingWorld)
                applyPools();
        });
        poolRow->addWidget(slider, 1);
    };
    addPool(tr("HP:"), m_health, tr("The avatar's health, as a percentage of its maximum"));
    addPool(tr("MP:"), m_mana, tr("The avatar's mana, as a percentage of its maximum"));
    addPool(tr("Rage:"), m_rage, tr("Rage, 0 to 100 as the client reports it"));
    m_pvpFlag = new QCheckBox(tr("PvP"), this);
    connect(m_pvpFlag, &QCheckBox::toggled, this, [this](bool) {
        if (!m_updatingWorld)
            applyPools();
    });
    poolRow->addWidget(m_pvpFlag);
    column.addLayout(poolRow);
}

void EmulatorPanel::buildFixtureRow(QVBoxLayout& column) {
    // Which world the next run starts in. The setting in Options is a default
    // somebody configures once; this is the choice they make now, and it is the
    // one the raid fight needs -- "the raid boss expects the raid fixture" was
    // a tooltip asking people to go and edit a preference between two runs.
    auto* fixtureRow = new QHBoxLayout;
    fixtureRow->addWidget(new QLabel(tr("World:"), this));
    m_fixture->addItem(tr("(from Options)"), QString());
    m_fixture->addItem(tr("Default world"), QStringLiteral(":/emu/world_default.json"));
    m_fixture->addItem(tr("Yar"), QStringLiteral(":/emu/world_yar.json"));
    m_fixture->addItem(tr("Raid"), QStringLiteral(":/emu/world_raid.json"));
    m_fixture->addItem(tr("Workshop"), QStringLiteral(":/emu/world_workshop.json"));
    m_fixture->addItem(tr("Purgatory"), QStringLiteral(":/emu/world_purgatory.json"));
    for (const auto& klass : emu::demoClasses())
        m_fixture->addItem(klass.label.toString(), QStringLiteral("class:") + klass.sysName);
    m_fixture->addItem(tr("From a file…"), QStringLiteral("?"));
    m_fixture->setObjectName(QStringLiteral("emuFixture"));
    m_fixture->setToolTip(tr("The world the NEXT run starts in. A run already under way keeps "
                             "the world it was born in"));
    connect(m_fixture, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!m_updatingWorld)
            chooseFixture();
    });
    // Only a user selection pairs a world and a scenario. Restoring settings
    // must keep the saved fight, including a custom script or no fight at all.
    connect(m_fixture, &QComboBox::activated, this, [this](int) {
        const auto yar = QStringLiteral(":/emu/scenario_yar.json");
        const auto purgatory = QStringLiteral(":/emu/scenario_purgatory.json");
        const auto world = m_fixture->currentData().toString();
        const auto fight = m_scenario->currentData().toString();
        if (world == u":/emu/world_yar.json")
            m_scenario->setCurrentIndex(m_scenario->findData(yar));
        else if (world == u":/emu/world_purgatory.json")
            m_scenario->setCurrentIndex(m_scenario->findData(purgatory));
        else if (fight == yar || fight == purgatory)
            m_scenario->setCurrentIndex(0);
    });
    fixtureRow->addWidget(m_fixture, 1);
    // The knobs above this row change the LIVE world, and until now that was
    // all they did: a zone typed in, a bar dragged, a flag ticked, and nothing
    // to show for it on the next run. This writes them back into the file the
    // run came from.
    m_member->setObjectName(QStringLiteral("emuMember"));
    m_member->setToolTip(tr("Which addon of the set the canvas and the docks are showing. "
                            "One world, one clock — but each addon still lays out its own "
                            "widgets, so they are looked at one at a time"));
    connect(m_member, &QComboBox::currentIndexChanged, this, [this](int at) {
        if (!m_updatingWorld && m_session != nullptr && at >= 0)
            m_session->showMember(static_cast<std::size_t>(at));
    });
    m_chooseTogether = new QPushButton(tr("Addons…"), this);
    m_chooseTogether->setObjectName(QStringLiteral("emuChooseTogether"));
    m_chooseTogether->setToolTip(tr("Run other addons in the same world, as a player has "
                                    "several installed — that is the only way an addon that "
                                    "talks to another one can be run at all"));
    connect(m_chooseTogether, &QPushButton::clicked, this, [this] { chooseTogether(); });

    m_saveWorld = new QPushButton(tr("Save World…"), this);
    m_saveWorld->setObjectName(QStringLiteral("emuSaveWorld"));
    m_saveWorld->setToolTip(tr("Write the zone and the avatar's pools, PvP flag and combat "
                               "state back into a copy of the world file this run started "
                               "from — everything else in the file is left exactly as it was"));
    connect(m_saveWorld, &QPushButton::clicked, this, [this] { saveWorld(); });
    fixtureRow->addWidget(m_saveWorld);
    column.addLayout(fixtureRow);
}

void EmulatorPanel::buildTogetherRow(QVBoxLayout& column) {
    auto* togetherRow = new QHBoxLayout;
    togetherRow->addWidget(new QLabel(tr("Together:"), this));
    togetherRow->addWidget(m_member, 1);
    togetherRow->addWidget(m_chooseTogether);
    column.addLayout(togetherRow);
}

void EmulatorPanel::buildFightRow(QVBoxLayout& column) {
    // A written fight. The knobs above answer "does the bar move"; a fight
    // answers "does the addon DO its job" -- a meter counts, a boss mod arms,
    // a battle text prints -- and it is the one situation that costs an evening
    // to arrange in the game and a click here.
    auto* fightRow = new QHBoxLayout;
    fightRow->addWidget(new QLabel(tr("Fight:"), this));
    m_scenario->addItem(tr("(none)"), QString());
    m_scenario->addItem(tr("Training dummy"), QStringLiteral(":/emu/scenario_dummy.json"));
    m_scenario->addItem(tr("Yar battle"), QStringLiteral(":/emu/scenario_yar.json"));
    m_scenario->addItem(tr("Raid boss"), QStringLiteral(":/emu/scenario_raidboss.json"));
    m_scenario->addItem(tr("Purgatory"), QStringLiteral(":/emu/scenario_purgatory.json"));
    m_scenario->addItem(tr("From a file…"), QStringLiteral("?"));
    m_scenario->setToolTip(tr("The raid boss fight expects the raid fixture beside it "
                              "(resources/emu/world_raid.json): a step naming somebody who "
                              "is not there is skipped"));
    connect(m_scenario, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!m_updatingWorld)
            chooseScenario();
    });
    fightRow->addWidget(m_scenario, 1);
    m_playFight = new QPushButton(tr("Play"), this);
    m_playFight->setToolTip(tr("Start the chosen fight from the run's current moment"));
    connect(m_playFight, &QPushButton::clicked, this, [this] {
        // A refusal needs no word here: the button is enabled only with a run,
        // "no fight" plays nothing, and a file that did not parse was already
        // reported by chooseScenario when it was picked.
        static_cast<void>(playChosenScenario());
    });
    fightRow->addWidget(m_playFight);
    fightRow->addWidget(m_fightPosition);

    // The manual half: one hit, one heal, one effect, on whoever is selected
    // above. What a person reaches for when a fight is too much ceremony.
    const auto addPoke = [this, fightRow](const QString& label, const QString& tip,
                                          void (EmulatorPanel::*slot)()) {
        auto* const button = new QPushButton(label, this);
        button->setToolTip(tip);
        connect(button, &QPushButton::clicked, this, [this, slot] { (this->*slot)(); });
        fightRow->addWidget(button);
    };
    addPoke(tr("Hit"), tr("Damage the selected creature for a tenth of its maximum health"),
            &EmulatorPanel::pokeDamage);
    addPoke(tr("Heal"), tr("Heal the selected creature for a tenth of its maximum health"),
            &EmulatorPanel::pokeHeal);
    addPoke(tr("Buff"), tr("Hang a test effect on the selected creature, or take it off again"),
            &EmulatorPanel::pokeBuff);
    addPoke(tr("Stack"),
            tr("Put the test effect on again with one stack more — the addon hears "
               "EVENT_OBJECT_BUFF_CHANGED"),
            &EmulatorPanel::pokeStack);
    m_raid = new QCheckBox(tr("Raid"), this);
    m_raid->setToolTip(tr("Turn the party into a raid, and back — as raid.Create does"));
    connect(m_raid, &QCheckBox::toggled, this, [this](bool asRaid) {
        if (!m_updatingWorld)
            applyRaid(asRaid ? Party::Raid : Party::Group);
    });
    fightRow->addWidget(m_raid);
    column.addLayout(fightRow);
}

void EmulatorPanel::buildDndRow(QVBoxLayout& column) {
    // Drag and drop. A window an addon forgot to register simply cannot be
    // moved, in the game, with nothing said anywhere -- so the run says it
    // here: how many widgets are registered, and a way out of a drag that a
    // handler left hanging.
    auto* dndRow = new QHBoxLayout;
    m_dndSummary->setToolTip(
        tr("Widgets the running addon registered for dragging, and what it is dragging now"));
    dndRow->addWidget(m_dndSummary, 1);
    m_cancelDrag = new QPushButton(tr("Cancel Drag"), this);
    m_cancelDrag->setToolTip(
        tr("Break off the drag in progress — what the client does when the interface "
           "switches modes (DNDCancelDrag)"));
    connect(m_cancelDrag, &QPushButton::clicked, this, &EmulatorPanel::cancelDrag);
    dndRow->addWidget(m_cancelDrag);
    column.addLayout(dndRow);

    // What the character in the fixture owns and has learned. An addon that
    // reads a bag or a talent grid draws nothing at all when they are empty,
    // and "nothing at all" looks exactly like a broken addon -- so the run
    // says what it handed over.
    m_ownedSummary->setToolTip(
        tr("What the fixture's character carries, wears and has learned — what a bag "
           "list or a build manager reads"));
    column.addWidget(m_ownedSummary);
}

void EmulatorPanel::refreshWindowChoice() {
    if (m_session == nullptr || m_window == nullptr)
        return;
    const QSignalBlocker quiet(m_window); // an answer, not a new choice
    const QSize automatic = m_session->autoStartWindow();
    m_window->setItemText(0, tr("Auto (%1)").arg(windowSizeLabel(automatic)));
    const QSize resolved = m_session->resolvedStartWindow();
    std::optional<QSize> shown = m_session->startWindow();
    // A run shows the window it is in -- which is where a resize (from the
    // console, MCP, a replayed journal) left it, not necessarily the choice.
    // "Auto" stays shown for as long as the run is still in the Auto window.
    if (const emu::AddonRuntime* const run = m_session->active() ? m_session->runtime() : nullptr;
        run != nullptr) {
        const emu::ScreenGeometry& screen = run->layout().geometry();
        const QSize real(base::saturateToInteger<int>(static_cast<double>(screen.realWidth)),
                         base::saturateToInteger<int>(static_cast<double>(screen.realHeight)));
        if (shown.has_value() || real != resolved)
            shown = real;
    }
    if (!shown.has_value()) {
        m_window->setCurrentIndex(0);
        return;
    }
    int at = m_window->findData(*shown);
    if (at < 0) {
        // A size typed in, or one a resize came from elsewhere with: it joins
        // the list, just above "Other…".
        at = m_window->count() - 1;
        m_window->insertItem(at, windowSizeLabel(*shown), *shown);
    }
    m_window->setCurrentIndex(at);
}

QString windowSizeLabel(QSize size) {
    return QStringLiteral("%1×%2").arg(size.width()).arg(size.height());
}

std::optional<QSize> askGameWindow(QWidget* parent, QSize initial) {
    // The card's own range for an interface reference size is [800:3840] x
    // [600:2160]; a real window may be bigger than that (an 8K monitor), never
    // smaller than the smallest window the client opens.
    constexpr QSize kSmallest(800, 600);
    constexpr QSize kLargest(7680, 4320);
    QDialog dialog(parent);
    dialog.setWindowTitle(EmulatorPanel::tr("Game Window"));
    auto* const layout = new QVBoxLayout(&dialog);
    auto* const row = new QHBoxLayout;
    auto* const width = new QSpinBox(&dialog);
    width->setObjectName(QStringLiteral("gameWindowWidth"));
    width->setRange(kSmallest.width(), kLargest.width());
    width->setValue(initial.width());
    auto* const height = new QSpinBox(&dialog);
    height->setObjectName(QStringLiteral("gameWindowHeight"));
    height->setRange(kSmallest.height(), kLargest.height());
    height->setValue(initial.height());
    row->addWidget(width);
    row->addWidget(new QLabel(QStringLiteral("×"), &dialog));
    row->addWidget(height);
    layout->addLayout(row);
    auto* const buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return QSize(width->value(), height->value());
}

// One handler for all four: they share a run lookup, and a player who drags two
// sliders in a row expects the same behaviour from each.
void EmulatorPanel::applyPools() {
    emu::WorldHost* const world = inputWorld();
    if (world == nullptr)
        return;
    const emu::FixtureUnit& avatar = world->avatar();
    // The sliders are percentages; the world stores absolute pools, because
    // that is what the client reports and what an addon divides for itself.
    world->setHealth(avatar.maxHealth * m_health->value() / 100);
    constexpr int kFullPercent = 100;
    world->setMana(static_cast<int>(std::int64_t{avatar.maxMana} * m_mana->value() / kFullPercent));
    world->setRage(m_rage->value());
    world->setPvPFlag(m_pvpFlag->isChecked() ? emu::WorldHost::PvPFlag::On
                                             : emu::WorldHost::PvPFlag::Off);
}

// Reading the fight when it is CHOSEN rather than when it is played: a file
// that has gone missing should say so while the person is still looking at the
// picker.
void EmulatorPanel::chooseScenario() {
    m_scenarioJson.clear();
    QString path = m_scenario->currentData().toString();
    if (path == QStringLiteral("?")) {
        path = QFileDialog::getOpenFileName(this, tr("Open a fight"), QString(),
                                            tr("Fights (*.json)"));
        if (path.isEmpty()) {
            m_updatingWorld = true;
            m_scenario->setCurrentIndex(0);
            m_updatingWorld = false;
            return;
        }
    }
    if (path.isEmpty()) {
        m_scenarioPath.clear();
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Emulator"), tr("Cannot read %1").arg(path));
        return;
    }
    const QByteArray json = file.readAll();
    const auto parsed = emu::CombatScript::fromJson(json);
    if (!parsed.has_value()) {
        QMessageBox::warning(this, tr("Emulator"), tr("%1: %2").arg(path, parsed.error()));
        return;
    }
    m_scenarioJson = QString::fromUtf8(json);
    // The RESOLVED path, not the combo's data: a fight picked from disk answers
    // "?" there, and "?" is not something a later session can reopen.
    m_scenarioPath = std::move(path);
}

// The world file the combo names, checked when it is chosen rather than when
// somebody presses Run: a file that cannot be read is worth saying so about
// while the person is still looking at the chooser.
void EmulatorPanel::chooseFixture() {
    QString path = m_fixture->currentData().toString();
    if (path == QStringLiteral("?")) {
        path = QFileDialog::getOpenFileName(this, tr("Open a world"), QString(),
                                            tr("Worlds (*.json)"));
        if (path.isEmpty()) {
            m_updatingWorld = true;
            m_fixture->setCurrentIndex(0);
            m_updatingWorld = false;
            return;
        }
        const int at = m_fixture->findData(path);
        m_updatingWorld = true;
        if (at < 0) {
            m_fixture->insertItem(m_fixture->count() - 1, QFileInfo(path).fileName(), path);
            m_fixture->setCurrentIndex(m_fixture->findData(path));
        } else {
            m_fixture->setCurrentIndex(at);
        }
        m_updatingWorld = false;
    }
    if (!path.isEmpty() && !path.startsWith(u"class:")) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("Emulator"), tr("Cannot read %1").arg(path));
            return;
        }
        if (const auto parsed = emu::WorldFixture::fromJson(file.readAll()); !parsed) {
            QMessageBox::warning(this, tr("Emulator"), tr("%1: %2").arg(path, parsed.error()));
            return;
        }
    }
    if (m_session != nullptr) {
        m_session->setFixturePath(path);
        if (m_session->active())
            m_session->note(tr("(the world takes effect on the next Run)"));
    }
}

// Save the world as it stands, by editing the document it came from.
void EmulatorPanel::saveWorld() {
    const emu::WorldHost* const world = worldHost();
    if (world == nullptr || m_session == nullptr) {
        QMessageBox::information(this, tr("Emulator"),
                                 tr("Nothing is running — a world to save is a world a run "
                                    "is in."));
        return;
    }
    const QByteArray document = m_session->worldDocument();
    if (document.isEmpty()) {
        QMessageBox::warning(this, tr("Emulator"),
                             tr("This run has no world file behind it to edit."));
        return;
    }
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Save the world"), QString(), tr("Worlds (*.json)"));
    if (path.isEmpty())
        return;
    const auto edited = emu::withLiveKnobs(document, *world);
    if (!edited) {
        QMessageBox::warning(this, tr("Emulator"), edited.error());
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Emulator"), tr("Cannot write %1").arg(path));
        return;
    }
    file.write(*edited);
    m_session->note(tr("world saved: %1").arg(path));
    // What the edit could not carry is said, not silently dropped.
    if (const QString missing = emu::unsavedByWorldEdit(document, *world); !missing.isEmpty())
        m_session->note(missing);
}

// Choose the addons to run in the same world. A folder of addon folders is
// how a corpus is kept and how a game keeps its Mods directory, so that is what
// is asked for; every descriptor under it becomes a row to tick.
void EmulatorPanel::chooseTogether() {
    const QString start = QSettings().value(QStringLiteral("emu/togetherDir")).toString();
    const QString dir = QFileDialog::getExistingDirectory(this, tr("A folder of addons"), start);
    if (dir.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("emu/togetherDir"), dir);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Run together"));
    auto* column = new QVBoxLayout(&dialog);
    column->addWidget(new QLabel(tr("These run in one world with the open addon:"), &dialog));
    auto* list = new QListWidget(&dialog);
    column->addWidget(list, 1);
    for (const QFileInfo& entry :
         QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const std::optional<std::filesystem::path> descriptor =
            io::findAddonDesc(io::toPath(entry.absoluteFilePath()));
        if (!descriptor.has_value())
            continue;
        auto* const row = new QListWidgetItem(entry.fileName(), list);
        const QString path = io::toQString(*descriptor);
        row->setData(Qt::UserRole, path);
        row->setCheckState(m_peers.contains(path) ? Qt::Checked : Qt::Unchecked);
    }
    if (list->count() == 0)
        column->addWidget(new QLabel(tr("No addon descriptors under that folder."), &dialog));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    column->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QStringList chosen;
    for (int at = 0; at < list->count(); ++at)
        if (list->item(at)->checkState() == Qt::Checked)
            chosen << list->item(at)->data(Qt::UserRole).toString();
    setPeers(std::move(chosen));
    if (m_session != nullptr && m_session->active())
        m_session->note(tr("(the set takes effect on the next Run)"));
}

void EmulatorPanel::setPeers(QStringList peers) {
    m_peers = std::move(peers);
    refreshMembers();
}

// The member list follows the run: with nothing running it says what the next
// Run will hold, and during one it names the members the set actually made.
void EmulatorPanel::refreshMembers() {
    const bool wasUpdating = m_updatingWorld;
    m_updatingWorld = true;
    m_member->clear();
    if (m_session != nullptr && m_session->isSet()) {
        for (std::size_t at = 0; at < m_session->memberCount(); ++at)
            m_member->addItem(m_session->memberName(at));
        m_member->setCurrentIndex(static_cast<int>(m_session->shownMember()));
        m_member->setEnabled(m_member->count() > 1);
    } else {
        m_member->addItem(m_peers.isEmpty()
                              ? tr("(this addon alone)")
                              : tr("%1 more on the next Run").arg(m_peers.size()));
        m_member->setEnabled(false);
    }
    m_updatingWorld = wasUpdating;
}

QString EmulatorPanel::fixturePath() const {
    return m_session != nullptr ? m_session->fixturePath() : QString();
}

void EmulatorPanel::setFixturePath(const QString& path) {
    int at = m_fixture->findData(path);
    if (at < 0 && !path.isEmpty()) {
        m_fixture->insertItem(m_fixture->count() - 1, QFileInfo(path).fileName(), path);
        at = m_fixture->findData(path);
    }
    if (at < 0)
        return;
    m_fixture->setCurrentIndex(at);
    chooseFixture();
}

QString EmulatorPanel::scenarioPath() const {
    return m_scenarioPath;
}

// Restore a fight chosen in an earlier session. A path the built-in list does
// not carry becomes an item of its own -- the file may be gone by now, and
// chooseScenario says so the same way it would have said it then.
void EmulatorPanel::setScenarioPath(const QString& path) {
    if (path.isEmpty())
        return;
    int at = m_scenario->findData(path);
    if (at < 0) {
        m_scenario->insertItem(m_scenario->count() - 1, QFileInfo(path).fileName(), path);
        at = m_scenario->findData(path);
    }
    if (at < 0)
        return;
    m_scenario->setCurrentIndex(at);
    chooseScenario();
}

bool EmulatorPanel::playChosenScenario() {
    if (m_session == nullptr || !m_session->active() || m_scenarioJson.isEmpty())
        return false;
    const auto parsed = emu::CombatScript::fromJson(m_scenarioJson.toUtf8());
    // Through the session, which knows whether a SET owns the fight.
    return parsed.has_value() && m_session->playScenario(*parsed, m_scenarioJson);
}

std::optional<emu::SlotId> EmulatorPanel::selectedUnit() const {
    emu::WorldHost* const world = worldHost();
    if (world == nullptr)
        return std::nullopt;
    const int index = m_target->currentData().toInt();
    return index < 0 ? world->roster().avatarId()
                     : world->roster().at(static_cast<std::size_t>(index));
}

// What each button does lives in the run (AddonRuntime::poke), which journals
// it; the dock only says on whom, and what the thing is called.
void EmulatorPanel::poke(emu::InputEntry::PokeKind kind, const QString& label) {
    emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->inputRuntime() : nullptr;
    const std::optional<emu::SlotId> unit = selectedUnit();
    if (runtime == nullptr || !unit.has_value())
        return;
    runtime->poke(kind, *unit, label);
}

void EmulatorPanel::pokeDamage() {
    poke(emu::InputEntry::PokeKind::Hit, tr("Test hit"));
}

void EmulatorPanel::pokeHeal() {
    poke(emu::InputEntry::PokeKind::Heal, tr("Test heal"));
}

// The same button takes the effect off again: two buttons for one two-state
// thing would be a row wider and a decision longer.
void EmulatorPanel::pokeBuff() {
    poke(emu::InputEntry::PokeKind::Buff, tr("Test effect"));
}

void EmulatorPanel::pokeStack() {
    poke(emu::InputEntry::PokeKind::Stack, tr("Test effect"));
}

void EmulatorPanel::applyRaid(Party party) {
    if (emu::WorldHost* const world = inputWorld(); world != nullptr) {
        if (party == Party::Raid)
            world->createRaid();
        else
            world->disbandRaid();
        refreshWorld();
    }
}

// The run's world, or null when nothing is running.
emu::WorldHost* EmulatorPanel::worldHost() const {
    const emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->runtime() : nullptr;
    return runtime != nullptr ? runtime->world() : nullptr;
}

emu::WorldHost* EmulatorPanel::inputWorld() const {
    return m_session != nullptr && m_session->busy() ? nullptr : worldHost();
}

void EmulatorPanel::refreshWorld() {
    const emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->runtime() : nullptr;
    emu::WorldHost* const world = runtime != nullptr ? runtime->world() : nullptr;

    // Setting the widgets fires their signals; the guard keeps that from
    // looping back into the run as a player action.
    m_updatingWorld = true;
    m_target->clear();
    const bool live = world != nullptr;
    for (QWidget* const knob : std::initializer_list<QWidget*>{m_zone, m_subZone, m_target,
                                                               m_combat, m_health, m_mana,
                                                               m_rage, m_pvpFlag, m_playFight,
                                                               m_raid})
        knob->setEnabled(live);
    if (live) {
        const emu::WorldFixture& settings = world->settings();
        const emu::FixtureUnit& avatar = world->avatar();
        m_zone->setText(settings.zoneName);
        m_subZone->setText(settings.subZoneName);
        m_target->addItem(tr("(nothing)"), -1);
        const std::vector<const emu::WorldRoster::UnitSlot*> units = world->units();
        // The slot's position is the id the combo carries, so it comes out of
        // the walk instead of being counted next to it.
        for (const auto& [i, slot] : std::views::enumerate(units))
            m_target->addItem(slot->unit.name, static_cast<int>(i));
        const std::optional<std::size_t> targeted = world->targetIndex();
        m_target->setCurrentIndex(
            targeted.has_value() ? m_target->findData(static_cast<int>(*targeted)) : 0);
        m_combat->setChecked(avatar.inCombat);
        m_health->setValue(avatar.healthPercent());
        m_mana->setValue(avatar.manaPercent());
        m_rage->setValue(avatar.rage);
        m_pvpFlag->setChecked(avatar.pvpFlag);
        m_raid->setChecked(world->roster().raidGroupCount().has_value());
    } else {
        m_zone->clear();
        m_subZone->clear();
        m_combat->setChecked(false);
    }
    m_updatingWorld = false;
    refreshDnd();
}

void EmulatorPanel::applyZone() {
    if (emu::WorldHost* const world = inputWorld(); world != nullptr)
        world->setZone(m_zone->text(), m_subZone->text());
}

void EmulatorPanel::applyTarget(int index) {
    emu::WorldHost* const world = inputWorld();
    if (world == nullptr || index < 0)
        return;
    const int unit = m_target->itemData(index).toInt();
    world->setTarget(unit < 0 ? std::nullopt
                              : std::optional<std::size_t>(static_cast<std::size_t>(unit)));
}

void EmulatorPanel::applyCombat(emu::WorldHost::CombatState state) {
    if (emu::WorldHost* const world = inputWorld(); world != nullptr)
        world->setCombat(state);
}

void EmulatorPanel::cancelDrag() {
    if (m_session != nullptr)
        m_session->cancelPointerGesture();
    refreshDnd();
}

void EmulatorPanel::refreshDnd() {
    const emu::AddonRuntime* const runtime =
        m_session != nullptr && m_session->active() ? m_session->runtime() : nullptr;
    if (runtime == nullptr) {
        m_dndSummary->clear();
        m_ownedSummary->clear();
        m_cancelDrag->setEnabled(false);
        return;
    }
    const emu::DndHost& dnd = runtime->dnd();
    const bool dragging = dnd.dragging();
    m_cancelDrag->setEnabled(dragging);
    // Zero is the interesting number, not a boring one: an addon that vendors
    // LibDnD and registers nothing never got as far as DnD.Init.
    QString dragText = dragging ? tr("Drag: %n widget(s) registered, one being dragged",
                                     nullptr, dnd.registrationCount())
                                : tr("Drag: %n widget(s) registered", nullptr,
                                     dnd.registrationCount());
    // The cursor a drag asks for rides beside it: common.SetCursor is mostly a
    // drag library's call, and the name says which of the client's pointers the
    // canvas is wearing (app/run_cursor.h) -- or standing in for.
    if (const QString cursor = emu::cursorAlias(runtime->vm());
        !cursor.isEmpty() && !io::isDefaultCursor(cursor))
        dragText += tr(" · cursor “%1”").arg(cursor);
    m_dndSummary->setText(dragText);

    const emu::WorldHost* const world = runtime->world();
    if (world == nullptr) {
        m_ownedSummary->clear();
        return;
    }
    const emu::ItemWorld& items = world->items();
    const auto inBag = items.contentsOf(emu::ItemContainer::Inventory).size();
    int worn = 0;
    for (int at = 0; at < static_cast<int>(emu::DressSlot::Undressable); ++at)
        worn += items.worn(emu::ItemContainer::Equipment,
                           static_cast<emu::DressSlot>(at)).has_value() ? 1 : 0;
    const emu::TalentWorld& talents = world->talents();
    m_ownedSummary->setText(
        tr("Bag: %1 of %2 · worn: %3 · talents: %4×%5 and %6×%7×%8, %9 spent")
            .arg(inBag)
            .arg(items.sizeOf(emu::ItemContainer::Inventory))
            .arg(worn)
            .arg(talents.base().layers)
            .arg(talents.base().lines)
            .arg(talents.fields().fields)
            .arg(talents.fields().rows)
            .arg(talents.fields().columns)
            .arg(talents.spentPoints()));
}

} // namespace aoui::app
