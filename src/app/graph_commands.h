#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QUndoCommand>

#include "app/addon_sounds.h"
#include "model/ref.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/value_types.h"
#include "model/widget.h"

namespace aoui::app {

// Structural undo for the widget graph ("the in-memory graph is the truth,
// the disk is written on Ctrl+S"). Commands snapshot the parent's whole
// Children vector (the ReparentCommand pattern) and restore it on undo; the
// child object itself stays owned by the Project / the document, so a detached
// widget can always be re-attached. The `refresh` callback rebuilds the views
// and moves the selection WITHOUT clearing the undo stack these commands live
// on (QSignalBlocker on the tree + PropertyModel::switchObject).
//
// Pointer safety: the graph-replacing paths (loadProject / openInMemoryRoot)
// explicitly clear the stack via setObject before the old graph dies, so a
// command never outlives the graph it points into. Selection changes go
// through switchObject and KEEP the stack (undo history survives them).

// Delete Widget: drop the parent's ref to `child`; undo restores the exact
// Children order. The child's files (if any) stay on disk — same as today;
// addon export already skips unreferenced files.
class DetachWidgetCommand : public QUndoCommand {
    Q_DECLARE_TR_FUNCTIONS(aoui::app::DetachWidgetCommand)

public:
    DetachWidgetCommand(model::Widget* child, model::Widget* parent,
                        std::function<void(model::Widget* select)> refresh)
        : m_child(child), m_parent(parent), m_before(parent->Children),
          m_refresh(std::move(refresh)) {
        setText(tr("delete widget"));
    }
    void redo() override {
        std::erase_if(m_parent->Children,
                      [this](const model::Ref<model::Widget>& r) { return r.target == m_child; });
        m_refresh(m_parent);
    }
    void undo() override {
        m_parent->Children = m_before;
        m_refresh(m_child);
    }

private:
    model::Widget* m_child;
    model::Widget* m_parent;
    std::vector<model::Ref<model::Widget>> m_before; // parent's Children at capture
    std::function<void(model::Widget*)> m_refresh;
};

// Add Widget / paste / prototype insert: append the parent's ref to `child`.
// The child (an in-editor object the document owns) already carries its
// file/directory — the next Ctrl+S that reaches it writes the files; undo
// before that leaves no trace on disk.
class AttachWidgetCommand : public QUndoCommand {
    Q_DECLARE_TR_FUNCTIONS(aoui::app::AttachWidgetCommand)

public:
    AttachWidgetCommand(model::Widget* child, model::Widget* parent,
                        std::function<void(model::Widget* select)> refresh)
        : m_child(child), m_parent(parent), m_before(parent->Children),
          m_refresh(std::move(refresh)) {
        setText(tr("add widget"));
    }
    void redo() override {
        m_parent->Children.push_back(model::Ref<model::Widget>{.target = m_child, .href = {}});
        m_refresh(m_child);
    }
    void undo() override {
        m_parent->Children = m_before;
        m_refresh(m_parent);
    }

private:
    model::Widget* m_child;
    model::Widget* m_parent;
    std::vector<model::Ref<model::Widget>> m_before; // parent's Children at capture
    std::function<void(model::Widget*)> m_refresh;
};

// The addon's list of declared sounds, before and after: the group entries in
// UIAddon.soundsGroups and the items of the one UIRelatedSounds an edit touched.
// Adding sounds and taking one out of a group are both this command with
// different snapshots.
//
// What it does NOT undo is the bank: the .bsb is written when the sounds are
// added and stays (the same rule as a texture dropped on the canvas -- assets
// hit the disk at once, only the graph is on the stack). A sample the addon no
// longer declares is dead weight in a file, not a broken reference.
class SoundRegistryCommand : public QUndoCommand {
    Q_DECLARE_TR_FUNCTIONS(aoui::app::SoundRegistryCommand)

public:
    struct State {
        std::vector<model::UIRelatedSoundsGroup> groups{}; // UIAddon.soundsGroups
        std::vector<model::UISoundResource> items{};       // the UIRelatedSounds' Items
    };

    SoundRegistryCommand(model::UIAddon* addon, model::UIRelatedSounds* related, State after,
                         const QString& text, std::function<void()> refresh)
        : m_addon(addon), m_related(related),
          m_before{.groups = addon->soundsGroups, .items = related->Items},
          m_after(std::move(after)), m_refresh(std::move(refresh)) {
        setText(text);
    }
    void redo() override { put(m_after); }
    void undo() override { put(m_before); }

private:
    void put(const State& state) {
        m_addon->soundsGroups = state.groups;
        m_related->Items = state.items;
        m_refresh();
    }

    model::UIAddon* m_addon;
    model::UIRelatedSounds* m_related;
    State m_before;
    State m_after;
    std::function<void()> m_refresh;
};

// One widget's sounds, before and after -- as values, not as pointers into the
// button's Variants: undoing some other command replaces that vector, and a
// pointer into the old one would write into freed memory on the next redo.
class AssignSoundCommand : public QUndoCommand {
    Q_DECLARE_TR_FUNCTIONS(aoui::app::AssignSoundCommand)

public:
    AssignSoundCommand(model::Widget* widget, sounds::WidgetSounds after, const QString& text,
                       std::function<void(model::Widget* select)> refresh)
        : m_widget(widget), m_before(sounds::capture(*widget)), m_after(std::move(after)),
          m_refresh(std::move(refresh)) {
        setText(text);
    }
    void redo() override {
        sounds::apply(*m_widget, m_after);
        m_refresh(m_widget);
    }
    void undo() override {
        sounds::apply(*m_widget, m_before);
        m_refresh(m_widget);
    }

private:
    model::Widget* m_widget;
    sounds::WidgetSounds m_before;
    sounds::WidgetSounds m_after;
    std::function<void(model::Widget*)> m_refresh;
};

} // namespace aoui::app
