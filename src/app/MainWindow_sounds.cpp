// MainWindow: the addon's sounds -- adding audio files to the bank and to
// AddonDesc in one step, assigning a declared sound to the selected widget,
// and keeping the Sounds panel in step with the graph and the selection.
// Split from MainWindow_insert.cpp, where the old import chain lived; all
// members are private to MainWindow.

#include <algorithm>
#include <concepts>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <DockManager.h>

#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QUndoStack>

#include "app/AddonDocument.h"
#include "app/EmulatorSession.h"
#include "app/MainWindow.h"
#include "app/ObjectTreePanel.h"
#include "app/PropertyModel.h"
#include "app/RenderView.h"
#include "app/SoundPlayer.h"
#include "app/addon_sounds.h"
#include "app/fading_indicator.h"
#include "app/file_batch.h"
#include "app/graph_commands.h"
#include "app/path_util.h"
#include "app/tasks.h"
#include "base/fs_util.h"
#include "base/job.h"
#include "io/project.h"
#include "io/project_snapshot.h"
#include "io/sound_import.h"
#include "model/ref.h"
#include "model/registry.h"
#include "model/sounds.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"
#include "model/widget_types.h"

namespace aoui::app {

namespace fs = std::filesystem;

namespace {

// The group a first import creates, and the folder it lands in. One word for
// both on purpose: Generate AddonDesc names a group after the folder its
// (UIRelatedSounds).xdb sits in, so a group and a folder that agree read the
// same whichever of the two wrote the AddonDesc.
constexpr QLatin1StringView kDefaultGroup("Sounds");
constexpr QLatin1StringView kFallbackProject("sounds");
// "<addon>2.bsb" is the first name tried when "<addon>.bsb" is taken by a bank
// that cannot be added to.
constexpr int kFirstBankSuffix = 2;

QString typeNameOf(const model::XdbObject& obj) {
    const auto type = obj.xdbType();
    return QString::fromUtf8(type.data(), static_cast<qsizetype>(type.size()));
}

QString widgetLabel(const model::Widget& widget) {
    return widget.Name.empty() ? QString::fromStdString(widget.file)
                               : QString::fromStdString(widget.Name);
}

template <std::derived_from<model::XdbObject> Target>
[[nodiscard]] model::Ref<Target> refTo(const fs::path& referrerDir, model::XdbObject& target) {
    return {.target = &target,
            .href = io::Project::gameReadyRelative(referrerDir, target.fullPath())};
}

// Where the next sounds go: the group and the bank the addon already has, or
// the defaults for an addon that has neither.
struct SoundTarget {
    QString group;                             // Lua group name
    model::UIRelatedSounds* related = nullptr; // its item list; null = to be created
    fs::path dir;                              // the bank's folder
    QString project;                           // the bank / FMOD project base name
    QStringList leftAlone;                     // banks of the addon that cannot be added to
};

SoundTarget soundTargetOf(model::UIAddon& addon) {
    const std::vector<sounds::Entry> declared = sounds::list(addon);
    // A sound of the addon's own with a bank behind it: more of the same go
    // into that bank and that group -- unless the bank's name is not one the
    // importer would write (then appending "to it" would quietly start a
    // second bank beside it; a new one under the default name is honest).
    // Nor a bank made outside the editor: adding to it would rebuild its event
    // file and rename the events it has (io::bankStateOf). Those sounds stay
    // as they are; the new ones go into a bank of the editor's own beside it,
    // in the same Lua group.
    QStringList rejected; // one bank read per bank, not per sound
    for (const sounds::Entry& entry : declared) {
        if (entry.project == nullptr)
            continue;
        const QString bank = sounds::bankFile(*entry.project);
        if (bank.isEmpty() || rejected.contains(bank))
            continue;
        const QFileInfo info(bank);
        const QString base = info.completeBaseName();
        if (io::safeSampleName(base) != base ||
            io::bankStateOf(info.absolutePath(), base) != io::BankState::Appendable) {
            rejected << bank;
            continue;
        }
        return {.group = entry.group,
                .related = entry.related,
                .dir = io::toPath(info.absolutePath()),
                .project = base,
                .leftAlone = {}};
    }
    SoundTarget out{.group = QString(kDefaultGroup),
                    .related = nullptr,
                    .dir = soundsDirOf(addon.directory),
                    .project = addon.Name.empty()
                                   ? QString(kFallbackProject)
                                   : io::safeSampleName(QString::fromStdString(addon.Name)),
                    .leftAlone = {}};
    // The default name may be taken by a bank that cannot be added to.
    for (const QString& bank : std::as_const(rejected))
        out.leftAlone << QFileInfo(bank).fileName();
    const QString wanted = out.project;
    const auto usable = [&out] {
        const io::BankState state = io::bankStateOf(io::toQString(out.dir), out.project);
        return state == io::BankState::Absent || state == io::BankState::Appendable;
    };
    for (int n = kFirstBankSuffix; !usable(); ++n)
        out.project = wanted + QString::number(n);
    // A group that exists but has no playable bank yet still is the group.
    if (!addon.soundsGroups.empty()) {
        const model::UIRelatedSoundsGroup& first = addon.soundsGroups.front();
        if (auto* const related = dynamic_cast<model::UIRelatedSounds*>(first.sounds.target)) {
            out.group = QString::fromStdString(first.groupName);
            out.related = related;
        }
    }
    return out;
}

model::UIRelatedSounds* ensureGroup(AddonDocument& document, const SoundTarget& target) {
    // The group's item list: the one the addon has, the file an older import
    // left beside the bank without registering it, or a new object that the
    // next Save writes (never written here -- see io::addSoundsToBank).
    model::UIRelatedSounds* related = target.related;
    if (related == nullptr) {
        const std::string fileName =
            (io::safeSampleName(target.group) + QStringLiteral(".(UIRelatedSounds).xdb"))
                .toStdString();
        const fs::path path = target.dir / fileName;
        std::error_code probe;
        if (fs::exists(path, probe)) {
            related = dynamic_cast<model::UIRelatedSounds*>(document.loadInto(path));
        } else {
            std::unique_ptr<model::XdbObject> made = model::createByTag("UIRelatedSounds");
            related = dynamic_cast<model::UIRelatedSounds*>(made.get());
            if (related != nullptr) {
                made->file = fileName;
                made->directory = target.dir;
                document.claimFile(path);
                document.own(std::move(made));
            }
        }
    }
    return related;
}

void importBank(const io::ProjectSnapshot& snapshot, const std::vector<io::SoundImportItem>& items,
                SoundTarget& target, io::SoundBankUpdate& update, base::Job& job) {
    target = soundTargetOf(dynamic_cast<model::UIAddon&>(*snapshot.root()));
    io::SoundImportOptions options;
    options.projectName = target.project;
    options.groupName = target.group;
    FileBatch batch(job);
    const auto dir = batch.folder(target.dir);
    for (const auto* suffix : {".bsb", ".bev", ".(FMODProject).xdb"}) {
        const auto name = io::toPath(target.project + QString::fromLatin1(suffix));
        if (fs::exists(target.dir / name))
            fs::copy_file(target.dir / name, dir / name);
    }
    options.outDir = io::toQString(dir);
    auto result = io::addSoundsToBank(options, items);
    if (!result) {
        job.error() = MainWindow::tr("Adding sounds failed: %1").arg(result.error());
        return;
    }
    update = std::move(*result);
    for (auto* file : {&update.bsbPath, &update.bevPath, &update.fmodXdbPath})
        *file = io::toQString(target.dir / io::toPath(*file).filename());
    batch.includeTree(dir, target.dir);
    batch.commit();
}

} // namespace

void MainWindow::refreshSoundPanel() {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr) {
        m_soundPlayer->setSounds(SoundPlayer::Addon::None, {});
        return;
    }
    std::vector<SoundPlayer::Row> rows;
    for (const sounds::Entry& entry : sounds::list(*addon))
        rows.push_back({.group = entry.group,
                        .name = entry.name,
                        .event = entry.event,
                        .bankPath =
                            entry.project != nullptr ? sounds::bankFile(*entry.project) : QString(),
                        .uses = entry.uses});
    m_soundPlayer->setSounds(m_doc->isOpen() ? SoundPlayer::Addon::Open : SoundPlayer::Addon::None,
                             std::move(rows));
}

void MainWindow::showSelectionSounds(const model::XdbObject* selected) {
    SoundPlayer::Selection selection;
    if (selected != nullptr) {
        const auto* const widget = dynamic_cast<const model::Widget*>(selected);
        const QString type = typeNameOf(*selected);
        selection.title = widget != nullptr && !widget->Name.empty()
                              ? QStringLiteral("%1 — %2").arg(widgetLabel(*widget), type)
                              : type;
        if (widget != nullptr) {
            selection.widget = true;
            selection.button = dynamic_cast<const model::WidgetButton*>(widget) != nullptr;
            for (const sounds::Slot slot : sounds::kSlots)
                selection.events.at(std::to_underlying(slot)) = sounds::eventsOf(*widget, slot);
        }
    }
    m_soundPlayer->setSelection(selection);
}

// "Sound ▸" in a widget's right-click menu: the same assignment the Sounds
// panel makes, from where the hand already is. One submenu per moment the
// widget can play at, each listing the addon's sounds with the current one
// ticked.
void MainWindow::addSoundMenu(QMenu& menu, const model::Widget& widget) {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr)
        return;
    QMenu* const sound = menu.addMenu(tr("Sound"));
    const std::vector<sounds::Entry> declared = sounds::list(*addon);
    for (const sounds::Slot slot : sounds::kSlots) {
        if (!sounds::slotApplies(widget, slot))
            continue;
        const QStringList playing = sounds::eventsOf(widget, slot);
        QStringList names;
        for (const QString& event : playing)
            names << sounds::sampleOf(event);
        const QString when = SoundPlayer::slotLabel(slot);
        QMenu* const at = sound->addMenu(
            names.isEmpty() ? when
                            : QStringLiteral("%1 — %2").arg(when, names.join(QStringLiteral(", "))));
        for (const sounds::Entry& entry : declared) {
            QAction* const pick =
                at->addAction(entry.name, this, [this, slot, event = entry.event] {
                    assignSound(slot, event);
                });
            pick->setCheckable(true);
            pick->setChecked(playing.contains(entry.event));
        }
        if (declared.empty())
            at->addAction(tr("The addon has no sounds yet"))->setEnabled(false);
        at->addSeparator();
        at->addAction(tr("(none)"), this, [this, slot] { assignSound(slot, {}); })
            ->setEnabled(!playing.isEmpty());
    }
    sound->addSeparator();
    sound->addAction(tr("Add Sounds to the Addon…"), this, &MainWindow::importSounds);
}

void MainWindow::importSounds() {
    if (dynamic_cast<model::UIAddon*>(m_doc->root()) == nullptr || !m_doc->isOpen()) {
        hint(tr("Open an addon first — sounds are added to an addon."));
        return;
    }
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Add sounds to the addon"), io::toQString(m_doc->root()->directory),
        tr("Audio (*.wav *.mp3 *.ogg *.flac);;All files (*)"));
    if (!files.isEmpty())
        addSoundsToAddon(files);
}

void MainWindow::addSoundsToAddon(const QStringList& files) {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr || !m_doc->isOpen()) {
        hint(tr("Open an addon first — sounds are added to an addon."));
        return;
    }
    if (files.isEmpty() || !requireEditable(addon))
        return;

    const auto snapshot = std::make_shared<io::ProjectSnapshot>(*m_doc->project(), *addon);
    const auto destination = std::make_shared<SoundTarget>();

    // The game loads a sound by the exact bytes of its name, and only ASCII
    // ones: "Взрыв.wav" becomes the event "Vzryv". Nobody is asked -- the
    // rename is said in the log, where the name can be copied from.
    std::vector<io::SoundImportItem> items;
    QStringList renames;
    for (const QString& file : files) {
        const QString base = QFileInfo(file).completeBaseName();
        const QString safe = io::safeSampleName(base);
        if (safe != base)
            renames << QStringLiteral("%1 → %2").arg(base, safe);
        items.push_back({.audioPath = file, .name = safe});
    }

    const auto update = std::make_shared<io::SoundBankUpdate>();
    schedule(
        this,
        {.title = tr("Add sounds to the addon"),
         .work = [snapshot, items, destination, update](
                     base::Job& job) { importBank(*snapshot, items, *destination, *update, job); },
         .ready =
             [this, snapshot, destination, addon, update, renames] {
                 auto target = *destination;
                 if (target.related) {
                     target.related = nullptr;
                     for (const auto& group : addon->soundsGroups)
                         if (snapshot->copyOf(group.sounds.target) == destination->related) {
                             target.related =
                                 dynamic_cast<model::UIRelatedSounds*>(group.sounds.target);
                             break;
                         }
                 }
                 suppressWatch();
                 // The FMOD project the items point at. Never saved by the model (it is a
                 // reference-only type), so the importer wrote it and it is loaded from
                 // disk; one that was already in the graph is the SAME object again, with
                 // the event list it was loaded with -- brought up to date here.
                 auto* const project = dynamic_cast<model::FMODProject*>(
                     m_doc->loadInto(io::toPath(update->fmodXdbPath)));
                 if (project == nullptr) {
                     hint(tr("The sound bank was written, but %1 could not be loaded back.")
                              .arg(QFileInfo(update->fmodXdbPath).fileName()),
                          LogLevel::Error);
                     return;
                 }
                 project->eventsInfo.clear();
                 const std::string bankName =
                     (update->projectName + QStringLiteral(".bsb")).toStdString();
                 for (const QString& event : update->all)
                     project->eventsInfo.push_back(
                         {.eventName = QStringLiteral("/%1/%2")
                                           .arg(update->projectName, event)
                                           .toStdString(),
                          .bankNames = {bankName}});

                 model::UIRelatedSounds* related = ensureGroup(*m_doc, target);
                 if (related == nullptr) {
                     hint(tr("The sound bank was written, but the sound group could not be "
                             "created."),
                          LogLevel::Error);
                     return;
                 }

                 SoundRegistryCommand::State after{.groups = addon->soundsGroups,
                                                   .items = related->Items};
                 for (const QString& name : update->added) {
                     const std::string stored = name.toStdString();
                     if (std::ranges::contains(after.items, stored, &model::UISoundResource::name))
                         continue; // a re-import of the same name: the item already points at it
                     after.items.push_back({.name = stored,
                                            .resource = {.name = QStringLiteral("%1/%2")
                                                                     .arg(update->projectName, name)
                                                                     .toStdString(),
                                                         .project = refTo<model::FMODProject>(
                                                             related->directory, *project)}});
                 }
                 const bool listed = std::ranges::any_of(
                     after.groups, [related](const model::UIRelatedSoundsGroup& group) {
                         return group.sounds.target == related;
                     });
                 if (!listed)
                     after.groups.push_back(
                         {.groupName = target.group.toStdString(),
                          .sounds = refTo<model::UIRelatedSounds>(addon->directory, *related)});

                 m_propModel->undoStack()->push(new SoundRegistryCommand(
                     addon, related, std::move(after),
                     tr("add %n sound(s)", "", static_cast<int>(update->added.size())), [this] {
                         // Keep the selection: the list changed, the widget under edit did not.
                         model::XdbObject* const selected = m_treePanel->currentObject();
                         const QSignalBlocker block(m_treePanel);
                         refreshViews();
                         m_treePanel->select(selected);
                     }));

                 for (const QString& rename : std::as_const(renames))
                     log(tr("Sound renamed for the game (ASCII names only): %1").arg(rename));
                 if (!update->replaced.isEmpty())
                     log(tr("Replaced in the bank: %1")
                             .arg(update->replaced.join(QStringLiteral(", "))));
                 if (update->created && !target.leftAlone.isEmpty())
                     log(tr("%1 was not made by this editor, so it is left exactly as it is; the "
                            "new sounds "
                            "went into a bank of their own, %2, in the same group.")
                             .arg(target.leftAlone.join(QStringLiteral(", ")),
                                  QFileInfo(update->bsbPath).fileName()));
                 log(tr("Added %1 sound(s) to group “%2” (bank %3, %4 in all). AddonDesc lists the "
                        "group — "
                        "save (Ctrl+S) to write it. To play one from a script: Sounds ▸ Copy Lua "
                        "Call. To "
                        "make a widget play one: select the widget, then Sounds ▸ Assign to "
                        "Widget.")
                         .arg(update->added.size())
                         .arg(target.group, QFileInfo(update->bsbPath).fileName())
                         .arg(update->all.size()));
                 showDock(m_soundDock);
                 if (!update->added.isEmpty())
                     m_soundPlayer->reveal(QStringLiteral("%1/%2").arg(update->projectName,
                                                                       update->added.constFirst()));
                 fading::showText(
                     m_dockManager,
                     tr("%n sound(s) added", "", static_cast<int>(update->added.size())),
                     QStringLiteral("hint"));
             },
         .access = Access::Document});
}

// The UIWidgetSound file that wraps `event`, so a widget can point at it. One
// per event: found among the ones this session made, among the ones the graph
// already references, on disk -- or made now, to be written by the next Save.
model::UIWidgetSound* MainWindow::ensureWidgetSound(const QString& event,
                                                    model::FMODProject* project) {
    if (model::UIWidgetSound* const made = m_widgetSounds.value(event, nullptr))
        return made;
    model::UIWidgetSound* found = nullptr;
    const std::string stored = event.toStdString();
    const auto note = [&](const model::Ref<model::WidgetSoundBase>& ref) {
        auto* const sound = dynamic_cast<model::UIWidgetSound*>(ref.target);
        if (found == nullptr && sound != nullptr && !sound->isIngame &&
            sound->sound.name == stored)
            found = sound;
    };
    sounds::forEachWidget(m_doc->root(), [&note](const model::Widget& widget) {
        note(widget.soundShow);
        note(widget.soundHide);
        if (const auto* const button = dynamic_cast<const model::WidgetButton*>(&widget))
            for (const model::WidgetButtonVariant& variant : button->Variants) {
                note(variant.soundPress);
                note(variant.soundOver);
            }
    });
    if (found != nullptr) {
        m_widgetSounds.insert(event, found);
        return found;
    }

    const fs::path dir =
        project != nullptr ? project->directory : soundsDirOf(m_doc->root()->directory);
    const std::string base = sounds::sampleOf(event).toStdString();
    // The plain name first; a numbered one only when that file is somebody
    // else's (another event that happens to share the sample name).
    for (int nth = 1;; ++nth) {
        const std::string fileName =
            (nth == 1 ? base : base + std::to_string(nth)) + ".(UIWidgetSound).xdb";
        const fs::path path = dir / fileName;
        std::error_code probe;
        if (fs::exists(path, probe)) {
            auto* const onDisk = dynamic_cast<model::UIWidgetSound*>(m_doc->loadInto(path));
            if (onDisk != nullptr && onDisk->sound.name == stored) {
                m_widgetSounds.insert(event, onDisk);
                return onDisk;
            }
            continue;
        }
        if (m_doc->fileTaken(path))
            continue;
        std::unique_ptr<model::XdbObject> made = model::createByTag("UIWidgetSound");
        auto* const sound = dynamic_cast<model::UIWidgetSound*>(made.get());
        if (sound == nullptr)
            return nullptr;
        made->file = fileName;
        made->directory = dir;
        sound->sound.name = stored;
        if (project != nullptr)
            sound->sound.project = refTo<model::FMODProject>(dir, *project);
        m_doc->claimFile(path);
        m_doc->own(std::move(made));
        m_widgetSounds.insert(event, sound);
        return sound;
    }
}

std::vector<model::XdbObject*> MainWindow::unreferencedCandidates(const QString& refType) {
    std::vector<model::XdbObject*> out;
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr || !m_doc->isOpen() || refType != QLatin1StringView("WidgetSoundBase"))
        return out;
    // Nothing is made while a run owns the graph: the document is not to grow
    // objects behind an emulator that is showing a copy of it.
    if (m_emuSession != nullptr && m_emuSession->active())
        return out;
    for (const sounds::Entry& entry : sounds::list(*addon))
        if (model::UIWidgetSound* const sound = ensureWidgetSound(entry.event, entry.project))
            out.push_back(sound);
    return out;
}

void MainWindow::assignSound(sounds::Slot slot, const QString& event) {
    auto* const widget = dynamic_cast<model::Widget*>(m_treePanel->currentObject());
    if (widget == nullptr) {
        hint(tr("Select a widget in the Tree first — the sound is assigned to the selected "
                "widget."));
        return;
    }
    if (!requireEditable(widget))
        return;
    const QString when = SoundPlayer::slotLabel(slot);
    if (!sounds::slotApplies(*widget, slot)) {
        hint(tr("Only a button plays a sound %1 — %2 is a %3. «on show» and «on hide» work for "
                "any widget.")
                 .arg(when, widgetLabel(*widget), typeNameOf(*widget)));
        return;
    }

    model::Ref<model::WidgetSoundBase> sound{};
    if (!event.isEmpty()) {
        model::FMODProject* project = nullptr;
        if (auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root()))
            for (const sounds::Entry& entry : sounds::list(*addon))
                if (entry.event == event) {
                    project = entry.project;
                    break;
                }
        model::UIWidgetSound* const wrapped = ensureWidgetSound(event, project);
        if (wrapped == nullptr) {
            hint(tr("Could not create the widget sound for “%1”.").arg(event), LogLevel::Error);
            return;
        }
        sound = refTo<model::WidgetSoundBase>(widget->directory, *wrapped);
    }

    const sounds::WidgetSounds before = sounds::capture(*widget);
    sounds::WidgetSounds after = sounds::withSlot(before, slot, sound);
    const bool addedVariant = after.variants.size() != before.variants.size();
    const QString sample = sounds::sampleOf(event);
    m_propModel->undoStack()->push(new AssignSoundCommand(
        widget, std::move(after),
        event.isEmpty() ? tr("remove the sound %1").arg(when)
                        : tr("sound “%1” %2").arg(sample, when),
        graphCommandRefresh()));
    if (event.isEmpty()) {
        log(tr("%1 no longer plays a sound %2.").arg(widgetLabel(*widget), when));
        return;
    }
    log(tr("%1 plays “%2” %3.%4")
            .arg(widgetLabel(*widget), sample, when,
                 addedVariant ? tr(" The button had no variants; one was added to carry the "
                                   "sound.")
                              : QString()));
    fading::showText(m_dockManager, tr("%1: “%2” %3").arg(widgetLabel(*widget), sample, when),
                     QStringLiteral("hint"));
}

void MainWindow::removeSoundFromGroup(const QString& group, const QString& name) {
    auto* const addon = dynamic_cast<model::UIAddon*>(m_doc->root());
    if (addon == nullptr || !requireEditable(addon))
        return;
    const std::vector<sounds::Entry> declared = sounds::list(*addon);
    const auto entry = std::ranges::find_if(declared, [&](const sounds::Entry& candidate) {
        return candidate.group == group && candidate.name == name;
    });
    if (entry == declared.end() || entry->related == nullptr)
        return;

    // Widgets that play it keep doing so -- their UIWidgetSound points at the
    // bank, not at the group. What goes away is the name Lua asks the group
    // for, and that is worth one question when something is using the sound.
    if (entry->uses > 0 && !qEnvironmentVariableIsSet("AOUI_SELFTEST")) {
        QStringList users;
        sounds::forEachWidget(addon, [&](const model::Widget& widget) {
            for (const sounds::Slot slot : sounds::kSlots)
                if (sounds::eventsOf(widget, slot).contains(entry->event))
                    users << QStringLiteral("%1 (%2)").arg(widgetLabel(widget),
                                                         SoundPlayer::slotLabel(slot));
        });
        const auto answer = QMessageBox::question(
            this, tr("Remove from the group"),
            tr("“%1” is played by:\n\n%2\n\nThese widgets keep playing it (the sample stays in "
               "the bank), but scripts will no longer find it in group “%3”. Remove it from the "
               "group?")
                .arg(name, users.join(QLatin1Char('\n')), group),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
    }

    SoundRegistryCommand::State after{.groups = addon->soundsGroups,
                                      .items = entry->related->Items};
    std::erase_if(after.items, [stored = name.toStdString()](const model::UISoundResource& item) {
        return item.name == stored;
    });
    m_propModel->undoStack()->push(new SoundRegistryCommand(
        addon, entry->related, std::move(after), tr("remove sound “%1” from its group").arg(name),
        [this] {
            model::XdbObject* const selected = m_treePanel->currentObject();
            const QSignalBlocker block(m_treePanel);
            refreshViews();
            m_treePanel->select(selected);
        }));
    log(tr("“%1” removed from group “%2”. The sample stays in the bank; Undo brings the entry "
           "back.")
            .arg(name, group));
}

void MainWindow::showSoundUsages(const QString& event) {
    model::Widget* first = nullptr;
    int found = 0;
    const QString sample = sounds::sampleOf(event);
    sounds::forEachWidget(m_doc->root(), [&](model::Widget& widget) {
        for (const sounds::Slot slot : sounds::kSlots) {
            if (!sounds::eventsOf(widget, slot).contains(event))
                continue;
            ++found;
            if (first == nullptr)
                first = &widget;
            log(tr("“%1” — %2, %3").arg(sample, widgetLabel(widget), SoundPlayer::slotLabel(slot)));
        }
    });
    if (first == nullptr) {
        hint(tr("“%1” is not assigned to any widget. A script may still play it — Edit ▸ Find in "
                "Files finds the name in the scripts.")
                 .arg(sample));
        return;
    }
    m_treePanel->select(first);
    if (found > 1)
        hint(tr("“%1” is played in %2 places — the first is selected, all are listed in Output.")
                 .arg(sample)
                 .arg(found));
}

} // namespace aoui::app
