#include "app/pak_session.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "base/job.h"
#include "io/game_resources.h"
#include "io/pak_index.h"
#include "io/pak_resources.h"

namespace aoui::app {

namespace {

// The one index this process keeps, and the folder it describes. A weak
// reference would let the browser's index die between two docks asking for it;
// a strong one held here is exactly the "one per process" contract.
//
// The fields live in ONE function-local object rather than four mutable
// namespace-scope variables: they are a single state that must stay consistent
// (a rebuilt index must not leave a fallback pointing at stale offsets), and
// the accessor is the only door to it.
struct Session {
    std::shared_ptr<const io::PakIndex> index;
    std::filesystem::path indexedDir;
    std::mutex guard;
    std::mutex build;
    unsigned generation = 0;
    bool force = false;
};

[[nodiscard]] Session& session() {
    static Session state;
    return state;
}

} // namespace

std::shared_ptr<const io::PakIndex> sharedPakIndex(const std::filesystem::path& packsDir,
                                                   const io::PakIndex::Progress& progress) {
    if (packsDir.empty())
        return nullptr;
    Session& state = session();
    if (auto hit = existingPakIndex(packsDir))
        return hit;
    std::unique_lock build(state.build);
    if (auto hit = existingPakIndex(packsDir))
        return hit;
    std::unique_lock lock(state.guard);
    const auto generation = state.generation;
    const bool force = state.force;
    lock.unlock();
    const auto cache = pakCacheDirFor(packsDir) / "index.bin";
    base::progress(QObject::tr("Reading game resource index…"));
    auto data = force ? std::nullopt : io::PakIndex::load(cache, packsDir);
    if (!data && !base::canceled()) {
        // An optional caller callback can itself request an index. Ordinary
        // GUI jobs report through base::Job and keep a single builder.
        if (progress)
            build.unlock();
        data = io::PakIndex::build(packsDir, progress);
        if (!build.owns_lock())
            build.lock();
        if (!data->empty() && !base::canceled()) {
            base::progress(QObject::tr("Saving game resource index…"));
            static_cast<void>(data->save(cache));
        }
    }
    lock.lock();
    if (generation != state.generation || base::canceled() || !data || data->empty())
        return nullptr;
    state.index = std::make_shared<const io::PakIndex>(std::move(*data));
    state.indexedDir = packsDir;
    state.force = false;
    return state.index;
}

std::shared_ptr<const io::PakIndex> existingPakIndex(const std::filesystem::path& packsDir) {
    Session& state = session();
    const std::scoped_lock lock(state.guard);
    if (packsDir.empty() || !state.index || state.indexedDir != packsDir)
        return nullptr;
    return state.index;
}

std::shared_ptr<const io::ResourceFallback> pakFallbackIn(
    const std::filesystem::path& packsDir) {
    if (packsDir.empty())
        return nullptr;
    const std::shared_ptr<const io::PakIndex> index = sharedPakIndex(packsDir);
    if (!index)
        return nullptr;
    // Each resolver shares the synchronized geometry answers with the browser.
    return std::make_shared<const io::PakResources>(index, pakCacheDirFor(packsDir) / "resources",
                                                    pakTextureDimsFile(packsDir));
}

std::shared_ptr<const io::ResourceFallback> pakFallbackFor(
    const std::filesystem::path& addonDir) {
    if (!QSettings().value(QString::fromLatin1(kUsePaksKey), true).toBool())
        return nullptr;
    const std::optional<std::filesystem::path> packs = packsDirFor(addonDir);
    return packs.has_value() ? pakFallbackIn(*packs) : nullptr;
}

void resetPakIndex() {
    Session& state = session();
    const std::scoped_lock lock(state.guard);
    ++state.generation;
    state.force = true;
    state.index.reset();
    state.indexedDir.clear();
}

} // namespace aoui::app
