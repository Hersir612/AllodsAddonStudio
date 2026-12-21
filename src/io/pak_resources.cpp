#include "io/pak_resources.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "base/fs_util.h"
#include "io/pak.h"
#include "io/pak_index.h"
#include "io/texture_dims.h"
#include "io/texture_import.h"
#include "io/texture_probe.h"

namespace aoui::io {

namespace {

// Readers can be opening the same resource in another panel. Publish a
// complete replacement only after every byte has been written.
[[nodiscard]] bool publish(const fs::path& path, const QByteArray& bytes) {
    QSaveFile out(toQString(path));
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
}

[[nodiscard]] QString keyFor(std::string_view path) {
    return QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size()));
}

// The descriptor types a texture can be asked for by name. UISingleTexture and
// UITextureElement are both UITextureItem wrappers around the same UITexture,
// so one shape of synthesis serves all three.
constexpr std::array kTextureDescriptorTags{"UITexture", "UISingleTexture", "UITextureElement"};

// "Foo.(UISingleTexture).xdb" -> {"Foo", "UISingleTexture"}; nothing when the
// name is not one of the descriptor spellings above.
[[nodiscard]] std::optional<std::pair<std::string, std::string>> splitDescriptor(
    const fs::path& rel) {
    const std::string name = pathToUtf8(rel.filename());
    if (!name.ends_with(".xdb"))
        return std::nullopt;
    const std::size_t open = name.find(".(");
    const std::size_t close = name.find(").xdb", open == std::string::npos ? 0 : open);
    if (open == std::string::npos || close == std::string::npos)
        return std::nullopt;
    const std::string tag = name.substr(open + 2, close - open - 2);
    for (const char* known : kTextureDescriptorTags)
        if (tag == known)
            return std::pair{name.substr(0, open), tag};
    return std::nullopt;
}

} // namespace

struct TextureDimsCache::State {
    explicit State(fs::path path) : file{std::move(path)} {}

    fs::path file;
    std::once_flag load;
    std::mutex guard;
    std::mutex writer;
    QJsonObject root;
    bool dirty = false;
};

TextureDimsCache::TextureDimsCache(const fs::path& file) {
    struct Registry {
        std::mutex guard;
        std::map<fs::path, std::weak_ptr<State>> caches;
    };
    static Registry registry;
    const auto key = file.lexically_normal();
    {
        const std::scoped_lock lock(registry.guard);
        std::erase_if(registry.caches, [](const auto& entry) { return entry.second.expired(); });
        auto& existing = registry.caches[key];
        state_ = existing.lock();
        if (!state_) {
            state_ = std::make_shared<State>(key);
            existing = state_;
        }
    }
    std::call_once(state_->load, [this] {
        QFile input(toQString(state_->file));
        if (input.open(QIODevice::ReadOnly))
            state_->root = QJsonDocument::fromJson(input.readAll()).object();
    });
}

std::optional<TextureDims> TextureDimsCache::get(std::string_view virtualPath) const {
    const std::scoped_lock lock(state_->guard);
    const auto o = state_->root.value(keyFor(virtualPath)).toObject();
    TextureDims d{.width = o.value(QStringLiteral("w")).toInt(),
                  .height = o.value(QStringLiteral("h")).toInt(),
                  .type = o.value(QStringLiteral("type")).toString(),
                  .from = o.value(QStringLiteral("from")).toString() == QLatin1String("user")
                              ? TextureDims::From::User
                              : TextureDims::From::Probe};
    return d.valid() ? std::optional{d} : std::nullopt;
}

void TextureDimsCache::put(std::string_view virtualPath, const TextureDims& dims) {
    if (!dims.valid())
        return;
    const auto key = keyFor(virtualPath);
    const std::scoped_lock lock(state_->guard);
    // A user may have picked a geometry while a worker was probing the image.
    if (dims.from == TextureDims::From::Probe &&
        state_->root.value(key).toObject().value(QStringLiteral("from")).toString() ==
            QLatin1String("user"))
        return;
    state_->root.insert(key,
                        QJsonObject{{QStringLiteral("w"), dims.width},
                                    {QStringLiteral("h"), dims.height},
                                    {QStringLiteral("type"), dims.type},
                                    {QStringLiteral("from"), dims.from == TextureDims::From::User
                                                                 ? QStringLiteral("user")
                                                                 : QStringLiteral("probe")}});
    state_->dirty = true;
}

// Write through. A cache miss or write failure never interrupts the import.
void TextureDimsCache::save() {
    // Serialize publishers, but a reader or a new answer can proceed during disk I/O.
    const std::scoped_lock writer(state_->writer);
    std::unique_lock lock(state_->guard);
    if (!state_->dirty)
        return;
    const auto snapshot = state_->root;
    lock.unlock();
    std::error_code ec;
    fs::create_directories(state_->file.parent_path(), ec);
    if (publish(state_->file, QJsonDocument(snapshot).toJson(QJsonDocument::Indented))) {
        lock.lock();
        if (snapshot == state_->root)
            state_->dirty = false;
    }
}

PakResources::PakResources(std::shared_ptr<const PakIndex> index, fs::path cacheDir,
                           const fs::path& dimsFile)
    : index_{std::move(index)}, cacheDir_{std::move(cacheDir)},
      dims_{dimsFile.empty() ? cacheDir_ / "texture-dims.json" : dimsFile} {}

std::optional<fs::path> PakResources::materialize(const fs::path& rel) const {
    if (index_ == nullptr || rel.empty())
        return std::nullopt;
    if (const std::optional<fs::path> direct = materializeEntry(pathToUtf8Generic(rel)))
        return direct;
    return synthesizeDescriptor(rel);
}

std::optional<fs::path> PakResources::materializeEntry(const std::string& virtualPath) const {
    const PakIndex::Entry* entry = index_->find(virtualPath);
    if (entry == nullptr)
        return std::nullopt;
    // The name as the pak spells it, not as the href did: the cache mirrors
    // the archive so two hrefs differing only in case share one file.
    const std::string_view stored = index_->nameOf(*entry);
    if (!isSafeEntryName(stored))
        return std::nullopt;
    // Not const: it is what both `return`s below hand back, and const would
    // copy the path instead of moving it.
    fs::path out = cacheDir_ / utf8ToPath(stored);

    std::error_code ec;
    if (fs::exists(out, ec) && fs::file_size(out, ec) == entry->uncompressedSize)
        return out; // already extracted by an earlier resolve

    const auto pak = PakArchive::open(index_->pakOf(*entry).path);
    if (!pak)
        return std::nullopt;
    const PakArchive::Entry* found = pak->find(stored);
    if (found == nullptr)
        return std::nullopt;
    if (!pak->extractTo(*found, out))
        return std::nullopt;
    return out;
}

std::optional<fs::path> PakResources::synthesizeDescriptor(const fs::path& rel) const {
    const std::optional<std::pair<std::string, std::string>> split = splitDescriptor(rel);
    if (!split.has_value())
        return std::nullopt;
    const auto& [stem, tag] = *split;

    // The block data the descriptor would have pointed at.
    const fs::path dir = rel.parent_path();
    const std::string binPath = pathToUtf8Generic(dir / utf8ToPath(stem + ".(UITexture).bin"));
    const std::optional<fs::path> bin = materializeEntry(binPath);
    if (!bin.has_value())
        return std::nullopt;

    // Its geometry: what somebody chose in the browser if they chose, else
    // what the probe reads out of the pixels.
    const PakIndex::Entry* entry = index_->find(binPath);
    const std::string key{index_->nameOf(*entry)};
    std::optional<TextureDims> geometry = dims_.get(key);
    if (!geometry.has_value()) {
        QFile f(toQString(*bin));
        if (!f.open(QIODevice::ReadOnly))
            return std::nullopt;
        const std::vector<io::TextureGuess> guesses =
            io::probeTextureGeometry(f.readAll());
        if (guesses.empty())
            return std::nullopt;
        geometry = TextureDims{.width = guesses.front().width,
                               .height = guesses.front().height,
                               .type = guesses.front().type,
                               .from = TextureDims::From::Probe};
        dims_.put(key, *geometry);
        dims_.save();
        // A manual answer wins even when it arrived between get() and put().
        geometry = dims_.get(key);
        if (!geometry)
            return std::nullopt;
    }

    const QString binName = QString::fromStdString(stem + ".(UITexture).bin");
    const QString texName = QString::fromStdString(stem + ".(UITexture).xdb");
    // Not const: one of the two paths this function returns, and const would
    // copy it into the optional instead of moving.
    fs::path texPath = bin->parent_path() / utf8ToPath(texName.toStdString());

    std::error_code ec;
    const auto binSize = static_cast<qsizetype>(fs::file_size(*bin, ec));
    // realWidth/realHeight are the padded size: a pak records no crop, and
    // inventing one would silently trim art the game does draw.
    if (!publish(texPath, uiTextureXml(UITextureDesc{.type = geometry->type,
                                                     .storW = geometry->width,
                                                     .storH = geometry->height,
                                                     .realW = geometry->width,
                                                     .realH = geometry->height,
                                                     .mips = 1,
                                                     .binarySize = binSize,
                                                     .binaryName = binName,
                                                     .sourceName = QString()})
                              .toUtf8()))
        return std::nullopt;
    if (tag == "UITexture")
        return texPath;

    // Not const, for the same reason texPath is not: it is returned.
    fs::path wrapperPath = bin->parent_path() / utf8ToPath(stem + ".(" + tag + ").xdb");
    const QString wrapper = uiSingleTextureXml(texName, QString());
    // The wrapper's element name has to match the type the href asked for.
    QString body = wrapper;
    if (tag != "UISingleTexture")
        body.replace(QLatin1String("UISingleTexture"), QString::fromStdString(tag));
    if (!publish(wrapperPath, body.toUtf8()))
        return std::nullopt;
    return wrapperPath;
}

} // namespace aoui::io
