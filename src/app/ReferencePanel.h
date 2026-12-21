#pragma once

#include <filesystem>
#include <memory>

#include <QWidget>

class QLabel;
class QPushButton;

namespace aoui::io {
class Project;
}
namespace aoui::model {
class XdbObject;
class Widget;
}

namespace aoui::app {

class ObjectTreePanel;

// The Reference dock: a second addon opened read-only beside the one being
// edited — browse its widget tree and copy subtrees (with their texture / text
// / script dependencies) into the open addon. It owns its own io::Project;
// nothing here writes to the reference addon.
class ReferencePanel : public QWidget {
    Q_OBJECT

public:
    explicit ReferencePanel(QWidget* parent = nullptr);
    ~ReferencePanel() override; // out-of-line: unique_ptr member of incomplete type

    // A QWidget with live child pointers: copying/moving is meaningless.
    ReferencePanel(const ReferencePanel&) = delete("widgets are not copyable");
    ReferencePanel& operator=(const ReferencePanel&) = delete("widgets are not copyable");
    ReferencePanel(ReferencePanel&&) = delete("widgets are not copyable");
    ReferencePanel& operator=(ReferencePanel&&) = delete("widgets are not copyable");

signals:
    // The user asked to copy `widget` (owned by the reference graph, rooted at
    // the reference addon folder `refRoot`) into the open addon.
    void copyRequested(model::Widget* widget, const std::filesystem::path& refRoot);

private:
    void openReference();
    void requestCopy();

    std::unique_ptr<io::Project> m_project; // the reference addon's graph, read-only
    model::XdbObject* m_root = nullptr;     // owned by m_project
    model::XdbObject* m_selected = nullptr;

    ObjectTreePanel* m_tree = nullptr;
    QLabel* m_header = nullptr;
    QPushButton* m_copyButton = nullptr;
};

} // namespace aoui::app
