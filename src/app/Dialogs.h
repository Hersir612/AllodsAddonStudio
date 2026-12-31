#pragma once

#include <cstdint>
#include <vector>

#include <QDialog>
#include <QString>
#include <QStringList>

#include "io/prototypes.h"

class QCheckBox;
class QLineEdit;
class QListWidget;
class QRadioButton;
class QTextEdit;
class QTreeWidget;

// Forward-declared, NOT included: app/doc_stats.h drags in the full model
// headers, and moc'ing this file with them visible instantiates
// QMetaTypeId<XdbObject*> before PropertyModel.h's Q_DECLARE_METATYPE -- the
// same trap ObjectTreePanel.h documents. The definition is only needed in
// Dialogs.cpp.
namespace aoui::app::stats {
struct DocumentStats;
}

namespace aoui::app {

// "You have unsaved changes": one checked row per thing that would be lost,
// with a Diff beside the ones whose loss can be shown.
//
// It replaces a yes/no question that was wrong twice over. It asked only about
// the widget graph, so a script typed into and not saved went silently over the
// side on close; and "the addon has unsaved changes" does not say WHAT, which
// is the only thing somebody deciding needs to know.
class UnsavedDialog : public QDialog {
    Q_OBJECT

public:
    // One unsaved thing. `diff` is the unified text of what would be lost
    // (io/text_diff.h); an empty one just leaves the row without a Diff button,
    // which is the honest state for the widget graph -- its "before" is a tree
    // of files, not a text.
    struct Item {
        QString id;     // what the caller matches the answer against
        QString title;  // "Scripts/Main.lua"
        QString detail; // "12 line(s) changed"
        QString diff;
    };

    // What the person decided. Discard means "close without writing"; Cancel
    // means "do not close at all", and the caller must honour the difference.
    enum class Answer : std::uint8_t { Save, Discard, Cancel };

    enum class Destination : std::uint8_t { InPlace, PermanentCopy };
    UnsavedDialog(const std::vector<Item>& items, QWidget* parent,
                  Destination destination = Destination::InPlace);

    [[nodiscard]] Answer answer() const { return m_answer; }
    // The ids the person left checked -- what Save should actually write.
    [[nodiscard]] QStringList checkedIds() const;

private:
    QTreeWidget* m_tree = nullptr;
    std::vector<Item> m_items;
    Answer m_answer = Answer::Cancel;
};

// A unified diff, shown. Read-only, monospaced, additions green and removals
// red -- the smallest thing that answers "what exactly would I lose".
class DiffTextDialog : public QDialog {
    Q_OBJECT

public:
    DiffTextDialog(const QString& title, const QString& unified, QWidget* parent);
};

// "What is this document made of": the class histogram, the depth, and the
// names carried by more than one widget. Read-only; the numbers come from
// app/doc_stats.h, which is where they are asked about in a suite.
//
// Duplicate names get their own section because they are the one line here
// that is a DEFECT rather than a fact: the game addresses a widget by name,
// and two widgets sharing one is how an addon ends up moving the wrong thing.
class DocumentStatsDialog : public QDialog {
    Q_OBJECT

public:
    DocumentStatsDialog(const stats::DocumentStats& counted, QWidget* parent);
};

// "Create addon": name + parent folder (with Browse) + an "add empty form"
// option. Mirrors the C# NewAddonDialog, including the Windows registry
// game-path detect that prefills the Addons folder (no-op off Windows).
// Validates on accept.
class NewAddonDialog : public QDialog {
    Q_OBJECT

public:
    explicit NewAddonDialog(QWidget* parent = nullptr);

    [[nodiscard]] QString addonName() const;
    [[nodiscard]] QString location() const; // the chosen parent folder
    [[nodiscard]] bool addEmptyForm() const;

public:
    // QDialog declares accept() public; the override keeps that visibility.
    void accept() override; // validates name + folder before closing

private:
    QLineEdit* m_name = nullptr;
    QLineEdit* m_location = nullptr;
    QCheckBox* m_emptyForm = nullptr;
};

// "Create widget file": pick a widget/resource type, then a starting-point
// variant from the prototype catalog (a blank default or a ready-made template),
// a name, a target folder, and whether to mark it a prototype; writes a real
// <name>.(<Type>).xdb. Mirrors the C# NewWidgetDialog, including the
// Prototypes.json variant picker (icon + description). Validates on accept.
class NewWidgetDialog : public QDialog {
    Q_OBJECT

public:
    explicit NewWidgetDialog(const QString& defaultDir, QWidget* parent = nullptr);

    [[nodiscard]] QString widgetType() const; // the XDB root tag, e.g. "WidgetPanel"
    [[nodiscard]] QString widgetName() const;
    [[nodiscard]] QString location() const;
    [[nodiscard]] bool makePrototype() const;
    // The selected catalog variant (blank default if the type has no templates).
    [[nodiscard]] io::PrototypeVariant selectedVariant() const;

    // Drop the session-remembered location (called when another addon is opened).
    static void forgetLastLocation();

public:
    // QDialog declares accept() public; the override keeps that visibility.
    void accept() override;

private:
    void reloadVariants(); // repopulate the variant list for the selected type
    void showVariantDescription();

    QTreeWidget* m_types = nullptr;
    QListWidget* m_variants = nullptr; // starting-point variants for the chosen type
    QTextEdit* m_desc = nullptr;       // selected variant's description
    QLineEdit* m_name = nullptr;
    QLineEdit* m_location = nullptr;
    QCheckBox* m_prototype = nullptr;

    // Last accepted location, remembered for the session (the C# static
    // lastLocation) so consecutive widgets land in the same folder.
    static QString s_lastLocation;
};

// "Generate AddonDesc": point at an existing addon folder and (re)build its
// AddonDesc.(UIAddon).xdb -- the Form reference, the ScriptFileRefs list (every
// .lua found), and the userAddonInfo block. Script order is either kept from the
// existing AddonDesc (new files appended, gone ones dropped) or rebuilt sorted by
// path. References the Form/scripts by href only, so no widget files are touched.
class GenerateAddonDescDialog : public QDialog {
    Q_OBJECT

public:
    explicit GenerateAddonDescDialog(const QString& initialFolder, QWidget* parent = nullptr);

    [[nodiscard]] QString folder() const;
    [[nodiscard]] QString addonName() const;
    [[nodiscard]] QString author() const;
    [[nodiscard]] QString version() const;
    [[nodiscard]] QString apiVersion() const;          // raw text; empty -> omit
    [[nodiscard]] bool preserveExistingOrder() const;  // sync vs. rebuild sorted

public:
    // QDialog declares accept() public; the override keeps that visibility.
    void accept() override; // validates the folder exists

private:
    QLineEdit* m_folder = nullptr;
    QLineEdit* m_name = nullptr;
    QLineEdit* m_author = nullptr;
    QLineEdit* m_version = nullptr;
    QLineEdit* m_apiVersion = nullptr;
    QRadioButton* m_sync = nullptr;
};

} // namespace aoui::app
