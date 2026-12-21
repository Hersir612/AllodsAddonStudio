#pragma once

#include <cstdint>

#include <QString>

#include "io/texture_source.h"

// Convert a JPEG / PNG / PSD image into an Allods texture: a DXT-compressed `.bin`
// (zlib stream with the 8-byte [0, dataSize] mip header) plus its
// `(UITexture).xdb` descriptor. The content is placed top-left in a power-of-two
// storage canvas (edge-clamped padding); realWidth/realHeight keep the source
// size. DXT5 when the image has alpha, DXT1 otherwise (overridable).
namespace aoui::io {

struct TextureImportResult {
    bool ok = false;
    QString error;
    QString xdbPath;
    QString binPath;
    int realW = 0, realH = 0, storW = 0, storH = 0;
    int mips = 1;
    QString type;
};

// What to generate around the raw UITexture so the result is directly usable
// on a widget: the UISingleTexture wrapper plus a texture layer of this kind.
enum class TextureLayerKind : std::uint8_t { None, Simple, Tiled };

struct TextureChainResult {
    TextureImportResult texture;  // ok/error of the whole import live here
    QString singleXdbPath;        // .(UISingleTexture).xdb
    QString layerXdbPath;         // .(WidgetLayerSimpleTexture|WidgetLayerTiledTexture).xdb
};

// The descriptor text a texture asset carries. Factored out of the image
// importer because there is now a second producer -- a stock texture lifted
// out of a client .pak, whose descriptor is reconstructed rather than
// authored. Both must emit byte-identical XML, so both go through here.
struct UITextureDesc {
    QString type;      // "DXT1" / "DXT3" / "DXT5"
    int storW = 0;     // power-of-two storage size
    int storH = 0;
    int realW = 0;     // the image inside it; equal to storW/storH when the
    int realH = 0;     // padding cannot be known (a pak carries no descriptor)
    int mips = 1;
    qsizetype binarySize = 0;
    QString binaryName; // "<name>.(UITexture).bin"
    QString sourceName; // the image it came from, or empty
};

[[nodiscard]] QString uiTextureXml(const UITextureDesc& d);

// The item wrapper layers reference. Game files carry the explicit #xpointer
// suffix on the inner UITexture href, so this does too.
[[nodiscard]] QString uiSingleTextureXml(const QString& textureXdbName,
                                         const QString& sourceName);

// The layer descriptor a widget points its Back/FrontLayer at, and the file
// name suffix it is written under. Factored out of the image importer for the
// same reason uiTextureXml was: a stock texture dragged out of a client pak
// needs the identical descriptor, and two producers of one file format is one
// too many.
[[nodiscard]] QString textureLayerSuffix(TextureLayerKind layer);
[[nodiscard]] QString textureLayerXml(TextureLayerKind layer, const QString& singleXdbName,
                                      int width, int height);

[[nodiscard]] TextureImportResult importImageAsTexture(const QString& imagePath,
                                                       const QString& outXdbPath,
                                                       const QString& forceType = {},
                                                       Mipmaps mipmaps = Mipmaps::None);

// Import an image as the COMPLETE descriptor chain a widget consumes:
//   <name>.(UITexture).xdb + .bin           (importImageAsTexture above)
//   <name>.(UISingleTexture).xdb            (wraps the UITexture)
//   <name>.(WidgetLayerSimpleTexture).xdb   (or Tiled -- per `layer`; the layer
//                                            is what Back/FrontLayer points at)
// The descriptors mirror how real game addons wire their textures.
[[nodiscard]] TextureChainResult importImageAsTextureChain(
    const QString& imagePath, const QString& outXdbPath, TextureLayerKind layer,
    const QString& forceType = {}, Mipmaps mipmaps = Mipmaps::None);

} // namespace aoui::io
