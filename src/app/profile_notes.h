#pragma once

// What somebody wrote down about a row of the profile, as text QSettings can
// keep between two runs of the editor.
//
// Its own header, and free of widgets, for the reason breakpoint_store.h is:
// "does a stored note come back as the note that was stored" is a question
// about the text, and answering it should not need a window.
//
// A note is keyed by what the row IS -- this function of this script, this API
// member, this handler -- and never by where it sat: the profile is rebuilt on
// every run and the rows move as the costs change, so a note tied to a row
// number would end up on somebody else's function the next time round.
//
// The chunk goes into the key as the run named it (an absolute path), unlike
// breakpoint_store.h which stores its chunk relative to the addon root. There
// is nothing to gain here by doing otherwise: the whole set already lives under
// a settings key hashed from the addon's location, so a copy of the addon
// somewhere else reads its own set anyway -- and the panel that writes these
// does not know the addon root, while the window that does keys by it.

#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

namespace aoui::app {

// Sorted, so two saves of one set are the same bytes: a config diff should show
// the notes that changed and nothing else.
using ProfileNotes = QMap<QString, QString>;

namespace detail {

// The keys of the stored object, named once: a typo in a writer that a reader
// repeats round-trips perfectly and loses the data anyway.
inline constexpr auto kWhatKey = "what";
inline constexpr auto kNoteKey = "note";

} // namespace detail

// The identity of each kind of row. The prefixes keep the three apart: an API
// member and a script both answer to a bare name, and a note about `GetPlayer`
// is not a note about a file called `GetPlayer`.
[[nodiscard]] inline QString profileNoteKeyForFunction(const QString& chunk, int line) {
    return QStringLiteral("fn:%1:%2").arg(chunk).arg(line);
}

[[nodiscard]] inline QString profileNoteKeyForApi(const QString& member) {
    return QStringLiteral("api:") + member;
}

[[nodiscard]] inline QString profileNoteKeyForSeam(const QString& kind, const QString& subject) {
    return QStringLiteral("seam:%1:%2").arg(kind, subject);
}

// The set as QSettings keeps it: one compact JSON object per note, for the
// reason the breakpoints are stored that way -- a QVariantMap becomes an
// unreadable base64 @Variant blob in the INI file, and parallel lists rot the
// day a third field appears.
[[nodiscard]] inline QStringList profileNotesToSettings(const ProfileNotes& notes) {
    QStringList out;
    out.reserve(static_cast<qsizetype>(notes.size()));
    for (auto note = notes.cbegin(); note != notes.cend(); ++note) {
        if (note.key().isEmpty() || note.value().isEmpty())
            continue; // an empty note is no note; it is how one is cleared
        QJsonObject object;
        object.insert(QLatin1String(detail::kWhatKey), note.key());
        object.insert(QLatin1String(detail::kNoteKey), note.value());
        out.append(QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    }
    return out;
}

// The set back. Anything unreadable is skipped rather than guessed at: a
// settings file somebody edited by hand must not put a note on a function
// nobody meant.
[[nodiscard]] inline ProfileNotes profileNotesFromSettings(const QStringList& stored) {
    ProfileNotes out;
    for (const QString& text : stored) {
        const QJsonObject object = QJsonDocument::fromJson(text.toUtf8()).object();
        const QString what = object.value(QLatin1String(detail::kWhatKey)).toString();
        const QString note = object.value(QLatin1String(detail::kNoteKey)).toString();
        if (what.isEmpty() || note.isEmpty())
            continue;
        out.insert(what, note);
    }
    return out;
}

} // namespace aoui::app
