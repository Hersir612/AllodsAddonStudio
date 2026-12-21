#pragma once

// The client's .pak archives as a resource layer for in-game hrefs.
//
// An addon may name a resource that belongs to the game -- "/Interface/Common/
// Buttons/Unislot/Transparent.(UITextureElement).xdb". Most such names point
// into data/Mods, which is loose on disk and already resolves; the ones under
// /Interface do not exist as files anywhere, because the client keeps that
// half of its interface inside .pak archives.
//
// So this layer materialises them: the entry's bytes become a real file in a
// per-user cache folder, and -- since paks carry no descriptors at all -- a
// texture additionally gets the .(UITexture).xdb and wrapper the loader
// expects, reconstructed around the geometry io::probeTextureGeometry
// recovers. From there everything downstream is ordinary: Project::loadIngame
// reads a file, the renderer opens a file, the emulator sees a normal object.
//
// What it CANNOT do: resolve a stock descriptor that is not a texture. Paks
// hold zero .xdb files, so "/Interface/.../Something.(WidgetButton).xdb" has
// no source here -- those live in the serialized object database inside
// BaseLocall_x64.pak, which is a separate problem entirely.

#include <filesystem>
#include <memory>
#include <optional>

#include "io/game_resources.h"
#include "io/pak_index.h"
#include "io/texture_dims.h"

namespace aoui::io {

class PakResources final : public ResourceFallback {
public:
    // `index` is the shared index over one packs folder; `cacheDir` is where
    // materialised files land and must be writable and per-user; `dimsFile` is
    // the shared record of which geometry each texture is read at -- the same
    // file the browser writes, so a correction made there is what the canvas
    // then draws. Defaults to one inside the cache when no one else shares it.
    PakResources(std::shared_ptr<const PakIndex> index, fs::path cacheDir,
                 const fs::path& dimsFile = {});

    [[nodiscard]] std::optional<fs::path> materialize(const fs::path& rel) const override;

private:
    // The entry's bytes as a file under cacheDir, reusing what is already
    // there. Nothing if the index has no such entry or it cannot be read.
    [[nodiscard]] std::optional<fs::path> materializeEntry(const std::string& virtualPath) const;

    // The .(UITexture).xdb (and, for a wrapper type, its wrapper) for a
    // texture entry whose descriptor the resource compiler stripped.
    [[nodiscard]] std::optional<fs::path> synthesizeDescriptor(const fs::path& rel) const;

    std::shared_ptr<const PakIndex> index_;
    fs::path cacheDir_;
    // Written through on every synthesis, so a geometry a person corrected in
    // the browser is the one the canvas draws.
    mutable TextureDimsCache dims_;
};

} // namespace aoui::io
