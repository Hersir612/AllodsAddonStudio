#pragma once

#include <optional>
#include <string>

#include <QDomElement>
#include <QXmlStreamWriter>

#include "model/fwd.h"
#include "model/ref.h"
#include "model/xdb_object.h"
#include "reflect/annotations.h"
#include "model/xml.h"

namespace aoui::model {

namespace ar = aoui::reflect;

// A raw DDS/DXT texture binary descriptor. Saved as its own .xdb; the binary it
// points at lives beside it and is preserved in place on an in-place save.
// `binaryFile` is a FileRef -- read/written as an href attribute, not text.
//
// The whole field set is modelled, not just what the editor draws with: these
// descriptors are written by the game's own tools, and a save that kept only
// the six fields the renderer needs would quietly delete the rest -- the source
// image the texture was built from, its checksum, the mip and pool settings.
// Member order is output order (the serializer walks members in declaration
// order), so it follows the order the game's tools emit.
class UITexture : public XdbObject {
public:
    AOUI_XDB(UITexture)

    std::optional<int> mipSW;
    std::optional<int> mipsNumber;
    std::optional<bool> generateMipChain;
    std::string type;
    std::optional<int> width;
    std::optional<int> height;
    std::optional<int> realWidth;
    std::optional<int> realHeight;
    std::optional<bool> disableLODControl;
    std::optional<bool> alphaTex;
    std::optional<int> binaryFileSize;
    AOUI_ANNOTATE(ar::FileRef{}) std::string binaryFile;
    std::optional<int> binaryFileSize2;
    AOUI_ANNOTATE(ar::FileRef{}) std::string binaryFile2;
    AOUI_ANNOTATE(ar::FileRef{}) std::string sourceFile;
    // A signed 32-bit CRC of the source image, as the tools write it.
    std::optional<int> sourceFileCRC;
    std::optional<bool> wrap;
    AOUI_ANNOTATE(ar::FileRef{}) std::string inheritedSourceFile;
    std::optional<bool> atlasPart;
    std::string pool;
};

// A texture item wrapping a single UITexture; saved as its own .xdb. Like
// UITexture it keeps the provenance fields the game's tools write (the source
// image and its checksum) so a save does not throw them away; member order is
// the order those tools emit.
class UITextureItem : public XdbObject {
public:
    AOUI_XDB(UITextureItem)

    Ref<UITextureElement> textureElement;
    Ref<UITexture> singleTexture;
    std::optional<int> permanentCache;
    AOUI_ANNOTATE(ar::FileRef{}) std::string sourceFile;
    std::optional<int> sourceFileCRC;
};

class UISingleTexture : public UITextureItem {
public:
    AOUI_XDB(UISingleTexture)
};

class UITextureElement : public UITextureItem {
public:
    AOUI_XDB(UITextureElement)
};

} // namespace aoui::model
