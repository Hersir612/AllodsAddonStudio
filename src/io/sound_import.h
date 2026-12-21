#pragma once

// Top-level "import sounds -> Allods addon sound bank" pipeline. Mirrors
// io/texture_import.h. Decodes wav/mp3/ogg/flac, builds an FSB5 bank (Vorbis,
// MP3 or PCM16) + a native FMOD FEV, wraps them as .bsb/.bev, and writes the
// two sound XDB descriptors. Vorbis is the default: it is the codec the real
// game banks use (proven CRC-compatible with the game's FMOD header table).
// See docs/allods_sound_format.md + allods_fev_generation.md.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <expected>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/ascii_names.h"
#include "io/audio_decode.h"
#include "io/bank_reader.h"
#include "io/fev.h"
#include "io/fsb5.h"
#include "io/mp3_encode.h"
#include "io/sound_container.h"
#include "io/vorbis_encode.h"

namespace aoui::io {

struct SoundImportItem {
    QString audioPath;   // source .wav/.mp3/.ogg/.flac
    QString name;        // logical/event name, e.g. "Alarm" (defaults to file base name)
};

enum class SoundCodec : std::uint8_t { Vorbis, Mp3, Pcm16 };

struct SoundImportOptions {
    QString outDir;                 // addon Sounds/ folder
    QString projectName = "bank";   // FMOD project + bank base name  -> <name>.bsb/.bev/.(FMODProject).xdb
    QString groupName = "Sounds";   // UIRelatedSounds group -> <group>.(UIRelatedSounds).xdb
    SoundCodec codec = SoundCodec::Vorbis; // Vorbis = what real game banks use
    int vorbisQuality = 45;         // 1..100; 45 = the setting real game banks were built with
    int bitrateKbps = 128;          // MP3 only
    bool mono = false;
};

struct SoundImportResult {
    bool ok = false;
    QString error;
    QString bsbPath, bevPath, fmodXdbPath, relatedXdbPath;
    int soundCount = 0;
};

namespace snddetail {

[[nodiscard]] inline bool writeFile(const QString& path, const std::vector<std::uint8_t>& data, QString& err) {
    // byte view over the vector -- writeBytes reads it synchronously within the
    // call; uint8_t -> char is the sanctioned aliasing (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return writeBytes(path, QByteArrayView(reinterpret_cast<const char*>(data.data()),
                                           static_cast<qsizetype>(data.size())),
                      err);
}
// (writeText is io::writeText from fs_util.h -- callers below resolve to it.)
// sanitize an FSB/event sample name (ASCII letters/digits/_). Names become
// resource identifiers the game loads by exact bytes, so non-ASCII must go --
// but a Cyrillic name is TRANSLITERATED first (io/ascii_names.h), so "Взрыв"
// becomes "Vzryv", not "_____"; whatever else remains is folded to '_'.
[[nodiscard]] inline QString sanitize(const QString& s) {
    QString o;
    bool lastFill = false;
    for (QChar c : s) {
        if (c.unicode() < 128 && (c.isLetterOrNumber() || c == u'_')) {
            o += c;
            lastFill = false;
        } else if (const QString tr = names::transliterate(c); !tr.isEmpty()) {
            o += tr;
            lastFill = false;
        } else if (!lastFill && !o.isEmpty()) {
            o += u'_'; // one separator for any run of unusable characters
            lastFill = true;
        }
    }
    while (o.endsWith(u'_')) o.chop(1);
    if (o.isEmpty()) o = QStringLiteral("sound");
    return o;
}

[[nodiscard]] constexpr fsb5::Mode modeOf(SoundCodec codec) noexcept {
    switch (codec) {
        case SoundCodec::Vorbis: return fsb5::Mode::Vorbis;
        case SoundCodec::Mp3: return fsb5::Mode::MPEG;
        case SoundCodec::Pcm16: return fsb5::Mode::PCM16;
    }
    return fsb5::Mode::Vorbis;
}

// The reverse, for a bank read back from disk. A bank holds ONE codec for all
// its samples (the mode lives in the FSB5 header), so whatever is added to an
// existing bank is encoded the way the bank already is.
[[nodiscard]] constexpr SoundCodec codecOf(fsb5::Mode mode) noexcept {
    switch (mode) {
        case fsb5::Mode::Vorbis: return SoundCodec::Vorbis;
        case fsb5::Mode::MPEG: return SoundCodec::Mp3;
        case fsb5::Mode::PCM16: return SoundCodec::Pcm16;
    }
    return SoundCodec::Vorbis;
}

// The event/sample name an item is stored under.
[[nodiscard]] inline QString eventNameOf(const SoundImportItem& it) {
    return sanitize(it.name.isEmpty() ? QFileInfo(it.audioPath).completeBaseName() : it.name);
}

// Decode one source file and encode it as a bank sample in `codec`.
[[nodiscard]] inline std::expected<fsb5::Sample, QString>
encodeSample(const SoundImportItem& it, const SoundImportOptions& opt, SoundCodec codec) {
    auto decoded = decodeAudioFile(it.audioPath);
    if (!decoded) return std::unexpected(decoded.error());
    DecodedAudio audio = std::move(*decoded);
    if (opt.mono) downmixToMono(audio);

    fsb5::Sample s;
    s.name = eventNameOf(it).toStdString(); // event + FSB sample name
    s.channels = audio.channels;
    s.numSamples = static_cast<std::uint32_t>(audio.frames());

    if (codec == SoundCodec::Vorbis) {
        const int target = nearestVorbisSampleRate(audio.sampleRate);
        if (target != audio.sampleRate) resampleLinear(audio, target);
        s.numSamples = static_cast<std::uint32_t>(audio.frames());
        auto enc = encodeVorbis(audio.pcm, audio.sampleRate, audio.channels, opt.vorbisQuality);
        if (!enc) return std::unexpected(enc.error());
        s.sampleRate = audio.sampleRate;
        s.data = std::move(enc->data);
        s.vorbisCrc32 = enc->setupCrc32;
        s.vorbisSeek = std::move(enc->seekTable);
    } else if (codec == SoundCodec::Mp3) {
        const int target = nearestShineSampleRate(audio.sampleRate);
        if (target != audio.sampleRate) resampleLinear(audio, target);
        s.numSamples = static_cast<std::uint32_t>(audio.frames());
        auto enc = encodeMp3(audio.pcm, audio.sampleRate, audio.channels, opt.bitrateKbps);
        if (!enc.ok) return std::unexpected(enc.error);
        s.sampleRate = audio.sampleRate;
        s.data = std::move(enc.data);
    } else {
        s.sampleRate = audio.sampleRate;
        s.data.resize(audio.pcm.size() * sizeof(std::int16_t));
        std::memcpy(s.data.data(), audio.pcm.data(), s.data.size());
    }
    return s;
}

[[nodiscard]] inline fev::Event eventFor(const QString& name) {
    return {.eventName = name.toStdString(),
            .sounddefName = ("/" + name).toStdString(),
            .waveName = (name + ".wav").toStdString()};
}

// The (FMODProject).xdb of a project holding these events, in this order.
[[nodiscard]] inline QString fmodProjectXml(const QString& proj, const QStringList& names) {
    QStringList eventInfos;
    for (const QString& name : names)
        eventInfos << QStringLiteral(
            "\t\t<Item><eventName>/%2/%1</eventName><bankNames><Item>%2.bsb</Item></bankNames></Item>")
            .arg(name, proj);
    return QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<FMODProject>\n"
        "\t<fmodProject href=\"%1.bev\" />\n\t<fmodBanks>\n\t\t<Item href=\"%1.bsb\" />\n\t</fmodBanks>\n"
        "\t<eventsInfo>\n%2\n\t</eventsInfo>\n</FMODProject>\n").arg(proj, eventInfos.join('\n'));
}

// The event names a (FMODProject).xdb lists, as written ("/project/event").
[[nodiscard]] inline QStringList eventsListedIn(const QString& fmodXdbPath) {
    QStringList out;
    QFile file(fmodXdbPath);
    if (!file.open(QIODevice::ReadOnly))
        return out;
    QXmlStreamReader xml(&file);
    while (!xml.atEnd())
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"eventName")
            out << xml.readElementText().trimmed();
    return out;
}

// Whether the project's events are exactly the ones eventFor() would build for
// these samples: one event per sample, named after it, no categories.
[[nodiscard]] inline bool isFlatProject(const QString& fmodXdbPath, const QString& proj,
                                        const std::vector<fsb5::Sample>& samples) {
    QStringList listed = eventsListedIn(fmodXdbPath);
    QStringList flat;
    for (const fsb5::Sample& s : samples)
        flat << QStringLiteral("/%1/%2").arg(proj, QString::fromStdString(s.name));
    listed.sort();
    flat.sort();
    return listed == flat;
}

} // namespace snddetail

// What stands where addSoundsToBank would write `<dir>/<project>.bsb`.
enum class BankState : std::uint8_t {
    Absent,     // nothing: a new bank is created
    Appendable, // a bank this file built (or one of the same flat shape)
    Foreign,    // a bank whose events this file cannot rebuild -- left alone
    Unreadable, // a .bsb that does not parse
};

// addSoundsToBank rewrites the WHOLE event file (.bev) from the bank's sample
// names: there is no FEV reader, only the builder. That is lossless for a bank
// it built itself and destructive for one made in FMOD Designer -- categories
// ("mbm/countdown/1") and event names that differ from the sample's
// ("Spell_on_you" over the sample "spell_on_you") would come back as
// "mbm/1" and "mbm/spell_on_you", and every script and descriptor naming the
// old events would go silent. Such a bank is Foreign; callers add beside it.
[[nodiscard]] inline BankState bankStateOf(const QString& dir, const QString& projectName) {
    const QString proj = snddetail::sanitize(projectName);
    const QDir folder(dir);
    const QString bsb = folder.filePath(proj + ".bsb");
    if (!QFile::exists(bsb))
        return BankState::Absent;
    const auto bank = readBankFile(bsb);
    if (!bank)
        return BankState::Unreadable;
    return snddetail::isFlatProject(folder.filePath(proj + ".(FMODProject).xdb"), proj,
                                    bank->samples)
               ? BankState::Appendable
               : BankState::Foreign;
}

// The game-safe sample/event name the import will actually store for `s` —
// exposed so the UI can show the user the exact renames up front.
[[nodiscard]] inline QString safeSampleName(const QString& s) { return snddetail::sanitize(s); }

[[nodiscard]] inline SoundImportResult importSoundsAsBank(const SoundImportOptions& opt,
                                                          const std::vector<SoundImportItem>& items) {
    using namespace snddetail;
    SoundImportResult res;
    if (items.empty()) { res.error = QStringLiteral("no sounds selected"); return res; }
    QDir().mkpath(opt.outDir);
    const QString proj = sanitize(opt.projectName);

    std::vector<fsb5::Sample> samples;
    std::vector<fev::Event> events;
    QStringList relatedItems, names;

    for (const auto& it : items) {
        auto sample = encodeSample(it, opt, opt.codec);
        if (!sample) { res.error = sample.error(); return res; }
        const QString name = QString::fromStdString(sample->name);
        samples.push_back(std::move(*sample));
        events.push_back(eventFor(name));
        names << name;
        relatedItems << QStringLiteral(
            "\t\t<Item><name>%1</name><resource><project href=\"%2.(FMODProject).xdb\" /><name>%2/%1</name></resource></Item>")
            .arg(name, proj);
    }
    res.soundCount = static_cast<int>(samples.size());

    // A failure after the first successful write would strand earlier outputs
    // (e.g. an orphan .bsb) in the addon; sweep whatever was already written.
    const auto removeOutputs = [&res] {
        for (const QString& path : {res.bsbPath, res.bevPath, res.fmodXdbPath, res.relatedXdbPath})
            if (!path.isEmpty()) QFile::remove(path);
    };

    // 1) FSB5 bank -> .bsb
    const auto fsb = fsb5::write(samples, modeOf(opt.codec));
    const auto bsb = wrapBsb(fsb);
    res.bsbPath = QDir(opt.outDir).filePath(proj + ".bsb");
    if (!writeFile(res.bsbPath, bsb, res.error)) return res;

    // 2) FEV -> .bev  (hash field: see docs; runtime likely ignores it)
    const auto fevData = fev::buildFev(proj.toStdString(), events);
    const auto bev = wrapBev(fevData, 0u);
    res.bevPath = QDir(opt.outDir).filePath(proj + ".bev");
    if (!writeFile(res.bevPath, bev, res.error)) { removeOutputs(); return res; }

    // 3) (FMODProject).xdb
    res.fmodXdbPath = QDir(opt.outDir).filePath(proj + ".(FMODProject).xdb");
    if (!writeText(res.fmodXdbPath, fmodProjectXml(proj, names), res.error)) {
        removeOutputs();
        return res;
    }

    // 4) (UIRelatedSounds).xdb
    res.relatedXdbPath = QDir(opt.outDir).filePath(sanitize(opt.groupName) + ".(UIRelatedSounds).xdb");
    const QString relXml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<UIRelatedSounds>\n\t<Items>\n%1\n\t</Items>\n</UIRelatedSounds>\n")
        .arg(relatedItems.join('\n'));
    if (!writeText(res.relatedXdbPath, relXml, res.error)) { removeOutputs(); return res; }

    res.ok = true;
    return res;
}

// What addSoundsToBank left on disk.
struct SoundBankUpdate {
    QString projectName;  // as stored: the sanitised FMOD project / bank base name
    QString bsbPath, bevPath, fmodXdbPath;
    QStringList added;    // this call's event names, in the order of `items`
    QStringList replaced; // those of them that took the place of a sample of the same name
    QStringList all;      // every event the bank holds now, in bank order
    bool created = false; // there was no bank before
    SoundCodec codec = SoundCodec::Vorbis; // the bank's -- an existing bank keeps its own
};

// Put `items` into the bank `<outDir>/<projectName>.bsb`, creating it if it is
// not there and ADDING to it if it is.
//
// importSoundsAsBank above builds a bank from nothing every time, which makes
// "add one more sound" mean "re-import every sound the addon has, from source
// files nobody kept". Here the existing samples are carried over as the bytes
// they already are -- no decode, no re-encode, so a Vorbis sample keeps the
// setup CRC the game resolves it by -- and only the new files are encoded, in
// the codec the bank already uses (one bank, one codec; `opt.codec` decides
// only for a bank that does not exist yet). A new sample whose name the bank
// already has replaces that sample in place.
//
// The (UIRelatedSounds).xdb is NOT written: that file belongs to the open
// document, which is where the caller registers the new names (app/
// graph_commands.h, RegisterSoundsCommand) -- a second writer of the same file
// would be overwritten by the next Save.
//
// All-or-nothing on disk: the three files are staged beside the old ones and
// swapped in only when every sample has encoded and every file is written, so
// a source file that does not decode leaves the addon's bank exactly as it was.
[[nodiscard]] inline std::expected<SoundBankUpdate, QString>
addSoundsToBank(const SoundImportOptions& opt, const std::vector<SoundImportItem>& items) {
    using namespace snddetail;
    if (items.empty())
        return std::unexpected(QStringLiteral("no sounds selected"));
    SoundBankUpdate out;
    out.projectName = sanitize(opt.projectName);
    const QDir dir(opt.outDir);
    out.bsbPath = dir.filePath(out.projectName + ".bsb");
    out.bevPath = dir.filePath(out.projectName + ".bev");
    out.fmodXdbPath = dir.filePath(out.projectName + ".(FMODProject).xdb");

    std::vector<fsb5::Sample> samples;
    out.codec = opt.codec;
    if (QFile::exists(out.bsbPath)) {
        // An existing bank that cannot be read is not replaced by a new one:
        // that would silently drop every sound the addon already had.
        auto bank = readBankFile(out.bsbPath);
        if (!bank)
            return std::unexpected(
                QStringLiteral("the existing bank %1 cannot be read (%2) — nothing was changed")
                    .arg(out.bsbPath, bank.error()));
        // Nor is one whose events cannot be rebuilt from its samples (see
        // bankStateOf): the .bev written below would rename them.
        if (!isFlatProject(out.fmodXdbPath, out.projectName, bank->samples))
            return std::unexpected(
                QStringLiteral("the existing bank %1 was not built by this editor (its events "
                               "are not one per sample) — nothing was changed")
                    .arg(out.bsbPath));
        out.codec = codecOf(bank->mode);
        samples = std::move(bank->samples);
    } else {
        out.created = true;
    }

    int done = 0;
    for (const SoundImportItem& it : items) {
        if (base::canceled())
            return std::unexpected(QStringLiteral("canceled"));
        base::progress(it.audioPath, done++, static_cast<int>(items.size()));
        auto sample = encodeSample(it, opt, out.codec);
        if (!sample)
            return std::unexpected(
                QStringLiteral("%1: %2").arg(QFileInfo(it.audioPath).fileName(), sample.error()));
        const QString name = QString::fromStdString(sample->name);
        const auto same = std::ranges::find(samples, sample->name, &fsb5::Sample::name);
        if (same != samples.end()) {
            *same = std::move(*sample);
            if (!out.replaced.contains(name)) out.replaced << name;
        } else {
            samples.push_back(std::move(*sample));
        }
        if (!out.added.contains(name)) out.added << name; // two files, one name: the later wins
    }

    std::vector<fev::Event> events;
    events.reserve(samples.size());
    for (const fsb5::Sample& s : samples) {
        const QString name = QString::fromStdString(s.name);
        out.all << name;
        events.push_back(eventFor(name));
    }

    const std::vector<std::uint8_t> bsb = wrapBsb(fsb5::write(samples, modeOf(out.codec)));
    const std::vector<std::uint8_t> bev =
        wrapBev(fev::buildFev(out.projectName.toStdString(), events), 0U);
    const QByteArray xdb = fmodProjectXml(out.projectName, out.all).toUtf8();

    if (!dir.mkpath(QStringLiteral(".")))
        return std::unexpected(QStringLiteral("cannot create %1").arg(opt.outDir));
    // Staged, then committed together: QSaveFile writes beside the target and
    // renames over it, so until the three commits below nothing on disk moved.
    QSaveFile bsbFile(out.bsbPath);
    QSaveFile bevFile(out.bevPath);
    QSaveFile xdbFile(out.fmodXdbPath);
    const auto stage = [](QSaveFile& file, QByteArrayView bytes) -> std::expected<void, QString> {
        if (!file.open(QIODevice::WriteOnly))
            return std::unexpected(
                QStringLiteral("cannot write %1: %2").arg(file.fileName(), file.errorString()));
        if (file.write(bytes.data(), bytes.size()) != bytes.size())
            return std::unexpected(QStringLiteral("short write to %1").arg(file.fileName()));
        return {};
    };
    // Byte views over the vectors: uint8_t -> char is the sanctioned aliasing
    // (см. docs/guideline-exceptions.md#14).
    const auto view = [](const std::vector<std::uint8_t>& data) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        return QByteArrayView(reinterpret_cast<const char*>(data.data()),
                              static_cast<qsizetype>(data.size()));
    };
    for (const auto& staged : {stage(bsbFile, view(bsb)), stage(bevFile, view(bev)),
                               stage(xdbFile, QByteArrayView(xdb))})
        if (!staged)
            return std::unexpected(staged.error()); // the QSaveFiles cancel on destruction
    for (QSaveFile* const file : {&bsbFile, &bevFile, &xdbFile})
        if (!file->commit())
            return std::unexpected(
                QStringLiteral("cannot write %1: %2").arg(file->fileName(), file->errorString()));
    return out;
}

} // namespace aoui::io
