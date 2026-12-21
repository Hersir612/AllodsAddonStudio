#include "emu/world_document.h"

#include <expected>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include "emu/host_world.h"
#include "emu/world_fixture.h"
#include "emu/world_roster.h"

namespace aoui::emu {

namespace {

// The keys this edit owns, in the file's own spelling. Named once so the write
// and the "what is missing" report cannot disagree about where a knob lives.
constexpr QLatin1StringView kZone{"zone"};
constexpr QLatin1StringView kZoneName{"name"};
constexpr QLatin1StringView kZoneSubName{"subZone"};
constexpr QLatin1StringView kAvatar{"avatar"};
constexpr QLatin1StringView kHealth{"health"};
constexpr QLatin1StringView kMana{"mana"};
constexpr QLatin1StringView kRage{"rage"};
constexpr QLatin1StringView kPvpFlag{"pvpFlag"};
constexpr QLatin1StringView kInCombat{"inCombat"};
constexpr QLatin1StringView kRaid{"raid"};

[[nodiscard]] QString key(QLatin1StringView view) {
    return QString::fromLatin1(view.data(), view.size());
}

// A sub-object of `parent`, created empty if the document did not carry one:
// a fixture that never named a zone still has one at run time, and saving it
// should write what is there rather than refuse.
[[nodiscard]] QJsonObject childOf(const QJsonObject& parent, QLatin1StringView name) {
    return parent.value(key(name)).toObject();
}

} // namespace

std::expected<QByteArray, QString> withLiveKnobs(const QByteArray& document,
                                                 const WorldHost& world) {
    QJsonParseError error{};
    const QJsonDocument parsed = QJsonDocument::fromJson(document, &error);
    if (error.error != QJsonParseError::NoError)
        return std::unexpected(error.errorString());
    if (!parsed.isObject())
        return std::unexpected(QStringLiteral("a world file is a JSON object"));

    QJsonObject root = parsed.object();
    const WorldFixture& settings = world.settings();

    QJsonObject zone = childOf(root, kZone);
    zone.insert(key(kZoneName), settings.zoneName);
    zone.insert(key(kZoneSubName), settings.subZoneName);
    root.insert(key(kZone), zone);

    // The avatar comes from the ROSTER, never from settings: the roster's
    // constructor moves the fixture's avatar into itself, so settings().avatar
    // is an empty shell and every value read from it would save a zero.
    const FixtureUnit& avatar = world.avatar();
    QJsonObject avatarJson = childOf(root, kAvatar);
    avatarJson.insert(key(kHealth), avatar.health);
    avatarJson.insert(key(kMana), avatar.mana);
    avatarJson.insert(key(kRage), avatar.rage);
    avatarJson.insert(key(kPvpFlag), avatar.pvpFlag);
    avatarJson.insert(key(kInCombat), avatar.inCombat);
    root.insert(key(kAvatar), avatarJson);

    // Indented, because a fixture is a file people read and edit by hand: the
    // shipped one carries its own documentation in _comment keys, and those
    // survive this edit precisely because the document is not regenerated.
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QString unsavedByWorldEdit(const QByteArray& document, const WorldHost& world) {
    const QJsonObject root = QJsonDocument::fromJson(document).object();
    const bool documentHasRaid = root.contains(key(kRaid));
    const bool worldHasRaid = world.roster().raidGroupCount().has_value();
    if (documentHasRaid == worldHasRaid)
        return {};
    // Turning a party into a raid fabricates groups and members that no
    // document named; writing them back would mean serializing units, which is
    // the very thing this edit exists to avoid. Said, not silently dropped.
    return worldHasRaid
               ? QStringLiteral("the raid this run was put into is not written back — the file "
                                "keeps the party it describes")
               : QStringLiteral("this run is not in a raid, but the file describes one — the "
                                "file keeps it");
}

} // namespace aoui::emu
