#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "io/game_resources.h"
#include "io/project.h"
#include "model/textures.h"

// The game's own pictures, for a run of the emulator.
//
// The client hands an addon icons it does not own -- a spell's, a buff's, an
// item's -- and the emulator's fixture names them by in-game href
// ("/Interface/Icons/Spells/Warrior/WarriorCleave.(UITexture).xdb"). Turning
// that into a picture is exactly what the canvas already does for an addon's
// "/Mods/..." references: GameResources finds the file (loose, or out of the
// client's .pak archives), and a Project reads the descriptor. This keeps one
// such Project for the life of a run, because the pictures it hands out are
// pointed at from the run's Lua values and the canvas's layers until the run
// ends.
namespace aoui::io {

class GameTextureSource {
public:
    explicit GameTextureSource(GameResources resources) : project_{resources.root()} {
        project_.setGameResources(std::move(resources));
    }

    // The pictures handed out point into project_, so the source cannot be
    // copied (two owners) or moved (the run holds pointers into this one).
    GameTextureSource(const GameTextureSource&) = delete("a run points into this source");
    GameTextureSource& operator=(const GameTextureSource&) =
        delete("a run points into this source");
    GameTextureSource(GameTextureSource&&) = delete("a run points into this source");
    GameTextureSource& operator=(GameTextureSource&&) = delete("a run points into this source");
    ~GameTextureSource() = default;

    // The picture `href` names, or null. The href comes from a fixture -- a
    // file the user may have written -- so anything that is not an in-game
    // name, escapes the root, names no file or names something that is not a
    // texture is a plain null, never an error. Each answer, the null ones too,
    // is remembered: a buff bar asks for the same icon every frame.
    [[nodiscard]] const model::UITexture* find(std::string_view href) {
        std::string key{href};
        if (const auto known = cache_.find(key); known != cache_.end())
            return known->second;
        const model::UITexture* const found = lookUp(href);
        cache_.emplace(std::move(key), found);
        return found;
    }

    // What went wrong along the way, in the Project's words -- for a run's log.
    [[nodiscard]] const std::vector<Project::Diagnostic>& diagnostics() const {
        return project_.diagnostics();
    }

private:
    [[nodiscard]] const model::UITexture* lookUp(std::string_view href) {
        if (!href.starts_with('/') || !project_.gameResources().has_value())
            return nullptr;
        const std::expected<fs::path, GameResources::Error> file =
            project_.gameResources()->resolve(href);
        if (!file.has_value())
            return nullptr;
        const model::XdbObject* const object = project_.load(*file, Project::IngameFlag::Yes);
        // The href may name the picture itself or the item that wraps it (a
        // UISingleTexture / UITextureElement, as a layer's textureItem does);
        // the second is followed one step, the way the renderer follows it.
        if (const auto* const texture = dynamic_cast<const model::UITexture*>(object))
            return texture;
        if (const auto* const item = dynamic_cast<const model::UITextureItem*>(object))
            return dynamic_cast<const model::UITexture*>(item->singleTexture.target);
        return nullptr;
    }

    Project project_;
    std::unordered_map<std::string, const model::UITexture*> cache_;
};

} // namespace aoui::io
