#pragma once

// Which geometry a pak texture is read at.
//
// A .bin inside a .pak has no descriptor, so its width, height and format are
// recovered by io::probeTextureGeometry -- right about seven times in
// eight, and with the truth in its top three answers almost always. The eighth
// case is a person looking at a picture and picking the one that is not
// scrambled, and that answer has to survive: this is where it is kept.
//
// One file per packs folder rather than a sidecar per texture, because there
// are 13 839 texture entries and they live inside archives that have no place
// to put a sidecar. The `from` field separates a human's answer from the
// probe's own, so a future scoring change may silently re-probe what it
// guessed and must never overwrite what somebody chose.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include <QString>

namespace aoui::io {

struct TextureDims {
    int width = 0;
    int height = 0;
    QString type; // "DXT1" / "DXT5"
    enum class From : std::uint8_t { Probe, User } from = From::Probe;

    [[nodiscard]] bool valid() const { return width > 0 && height > 0 && !type.isEmpty(); }
};

class TextureDimsCache {
public:
    explicit TextureDimsCache(const std::filesystem::path& file);
    [[nodiscard]] std::optional<TextureDims> get(std::string_view virtualPath) const;
    void put(std::string_view virtualPath, const TextureDims& dims);
    void save();

private:
    // The browser and concurrent resource resolvers share one set of answers
    // for the lifetime of each open cache file.
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace aoui::io
