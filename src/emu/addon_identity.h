#pragma once

#include <filesystem>
#include <system_error>

#include <QString>

#include "base/fs_util.h"
#include "model/ui_addon.h"

// Which name the client knows a user addon by.
//
// common.GetAddonSysName: «Является действительным именем аддона используемым
// клиентом во всех связанных функциях событиях. Для системных аддонов
// задается в ресурсе аддона, для пользовательских вычисляется как
// "UserAddon/" + FOLDER_NAME.» So the name in the descriptor is NOT it --
// common.GetAddonName warns as much: «Это имя НЕ является действительным с
// точки зрения клиента». Every place a run hands an addon's identity to the
// client's machinery speaks this name -- GetAddonInfo, the Esc manager's
// CLOSE, another addon's GetAddonMainForm -- and so do ADDON_NAME («системное
// имя аддона») and widget:GetAddonName. The last two are held to it by the
// CoreScripts themselves: AddonBase.lua declares ADDON_NAME from
// common.GetAddonSysName(), and WidgetCore refuses to wrap a widget whose
// GetAddonName differs from ADDON_NAME ("Foreign widget ... wrapping is
// prohibited"), which in the client every addon's own widget passes. Only
// common.GetAddonName keeps the descriptor's name.
namespace aoui::emu {

// "UserAddon/" + the folder the descriptor sits in. A graph built in memory has
// no folder, and then the descriptor's name is the only one there is.
[[nodiscard]] inline QString userAddonSysName(const model::UIAddon& addon) {
    QString name;
    if (!addon.directory.empty()) {
        // The folder's name, not the spelling's: "." (`--emulate .` from inside
        // the addon) or "Mods/ModernUI/.." name a folder only once made whole,
        // and "…/ModernUI/" names it in the parent's filename, not its own.
        std::error_code ec;
        const std::filesystem::path whole =
            std::filesystem::absolute(addon.directory, ec).lexically_normal();
        const std::filesystem::path folder = whole.has_filename() ? whole : whole.parent_path();
        if (!ec)
            name = io::toQString(folder.filename());
    }
    return QStringLiteral("UserAddon/") +
           (name.isEmpty() ? QString::fromStdString(addon.Name) : name);
}

} // namespace aoui::emu
