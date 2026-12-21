#pragma once

#include <filesystem>
#include <system_error>
#include <vector>

#include <QString>

#include "io/project.h"
#include "model/ui_addon.h"
#include "model/ui_related.h"
#include "model/widget_font_alias.h"
#include "model/widget_types.h"
#include "render/font_alias_loader.h"
#include "render/game_stylesheet.h"
#include "render/stylesheet.h"
#include "render/text.h"

namespace aoui::render {

namespace fs = std::filesystem;

// Gather an addon's CSS stylesheets and localized strings (textsGroups) into
// the context the renderer uses to resolve text widgets. Shared by the canvas,
// the offscreen exports and the --screenshot CLI, so they all draw text alike.
[[nodiscard]] inline render::TextContext
contextFromAddon(const model::UIAddon* addon, const render::StyleSheet* activeCss = nullptr) {
    render::TextContext ctx;
    if (addon == nullptr)
        return ctx;

    if (activeCss != nullptr) {
        ctx.styles = *activeCss;
    } else {
        std::vector<const model::WidgetCss*> css;
        for (const auto& ref : addon->styleSheets)
            if (const auto* c = dynamic_cast<const model::WidgetCss*>(ref.target))
                css.push_back(c);
        ctx.styles = render::buildStyleSheet(css, render::gameStyleSheet());
    }

    for (const auto& group : addon->textsGroups)
        if (const auto* texts = dynamic_cast<const model::UIRelatedTexts*>(group.texts.target))
            for (const auto& item : texts->items)
                ctx.strings.insert(QString::fromStdString(item.name),
                                   render::readTextFile(item.resource.fullPath()).trimmed());

    // Font aliases: the builtin standard table, overridden by a FontAlias.xdb if
    // the addon ships one (e.g. in a Fonts/ subdir) -- otherwise the builtin
    // covers the standard game aliases.
    for (const fs::path& candidate :
         {addon->directory / "Fonts" / "FontAlias.(WidgetFontAlias).xdb",
          addon->directory / "FontAlias.(WidgetFontAlias).xdb"}) {
        std::error_code ec;
        if (!fs::exists(candidate, ec))
            continue;
        io::Project fontProject{candidate.parent_path()};
        if (const auto* fa = dynamic_cast<model::WidgetFontAlias*>(fontProject.load(candidate))) {
            ctx.fonts = render::buildFontTable(*fa);
            break;
        }
    }
    return ctx;
}

} // namespace aoui::render
