#pragma once

#include <memory>

#include <QImage>
#include <QWidget>

#include "app/TextureCanvas.h"

class QLabel;
class QPushButton;

namespace aoui::io {
class Project;
}
namespace aoui::model {
class XdbObject;
class UITexture;
}

namespace aoui::app {

// A dock that decodes and shows the texture of the currently selected object.
// Accepts a UITexture directly, a UITextureItem/UISingleTexture, a texture
// layer (Simple/Tiled), or a Widget (via its Back/Front layer) -- resolving the
// same chain the renderer uses -- and paints the decoded image over a
// transparency checkerboard so alpha is visible.
class TexturePreview : public QWidget {
    Q_OBJECT

public:
    explicit TexturePreview(QWidget* parent = nullptr);
    ~TexturePreview() override; // = default in the .cpp, where io::Project is complete

    // A QWidget with live child pointers: copying/moving is meaningless.
    TexturePreview(const TexturePreview&) = delete("widgets are not copyable");
    TexturePreview& operator=(const TexturePreview&) = delete("widgets are not copyable");
    TexturePreview(TexturePreview&&) = delete("widgets are not copyable");
    TexturePreview& operator=(TexturePreview&&) = delete("widgets are not copyable");

    // Show the texture reachable from `obj`; clears the view if there is none.
    void showObject(model::XdbObject* obj);

    // Load a texture descriptor straight from disk — any point of the chain
    // works (.(UITexture) / .(UISingleTexture) / a texture layer .xdb) — and
    // show it. Lets the user preview textures no widget references yet, e.g.
    // one just imported. Returns false if nothing displayable was found.
    [[nodiscard]] bool showFile(const QString& xdbPath);

    // Resolve any selectable object to the concrete UITexture it displays
    // (UITexture / UITextureItem / texture layer / Widget via its Back/Front
    // layer), mirroring the renderer's chain. Exposed for testing.
    [[nodiscard]] static const model::UITexture* resolveTexture(const model::XdbObject* obj);

private:
    void saveAsPng(); // export the decoded image (the reverse of Import Texture)
    void chooseFile();

    unsigned m_generation = 0;
    QLabel* m_info = nullptr;
    TextureCanvas* m_canvas = nullptr;
    QPushButton* m_open = nullptr;
    QPushButton* m_save = nullptr;
    QImage m_image;          // the currently shown decoded texture
    QString m_suggestedName; // texture base name for the save dialog
    QString m_lastDir;       // where the Open dialog starts
    // Keeps the object graph of a file opened via showFile alive while shown.
    std::unique_ptr<io::Project> m_ownedProject;
};

} // namespace aoui::app
