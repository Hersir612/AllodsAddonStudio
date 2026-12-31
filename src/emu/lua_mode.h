#pragma once

#include <optional>

#include <QString>
#include <QStringView>

#include "emu/spell_input.h"
#include "io/lua_text.h"

namespace aoui::emu {

// A replay carries the original choice as well as what Auto resolved to.
// No source bytes are changed by either option.
struct LuaMode {
    std::optional<io::LuaEncoding> requested{};
    std::optional<io::LuaEncoding> effective{};
    bool operator==(const LuaMode&) const = default;
};

[[nodiscard]] inline QString encodingName(std::optional<io::LuaEncoding> encoding) {
    if (!encoding)
        return QStringLiteral("auto");
    return *encoding == io::LuaEncoding::Utf8 ? QStringLiteral("utf8") : QStringLiteral("cp1251");
}

[[nodiscard]] inline std::optional<io::LuaEncoding> explicitEncoding(QStringView name) {
    if (name == u"utf8")
        return io::LuaEncoding::Utf8;
    if (name == u"cp1251")
        return io::LuaEncoding::Cp1251;
    return std::nullopt;
}

[[nodiscard]] inline QString spellPolicyName(SpellInputPolicy policy) {
    return policy == SpellInputPolicy::Strict ? QStringLiteral("strict") : QStringLiteral("compatible");
}

[[nodiscard]] inline std::optional<SpellInputPolicy> spellPolicyFromName(QStringView name) {
    if (name == u"strict")
        return SpellInputPolicy::Strict;
    if (name == u"compatible")
        return SpellInputPolicy::Compatible;
    return std::nullopt;
}

} // namespace aoui::emu
