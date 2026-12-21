#pragma once

// Read an Allods `.bsb` sound bank back into playable audio: unwrap the zlib
// container (io/sound_container.h), parse the FSB5 inside (io/fsb5.h) and
// decode any sample to interleaved PCM16 — the exact reverse of
// io/sound_import.h, covering the three codecs banks carry:
//   PCM16  — copied through;
//   MPEG   — an MP3 frame stream, decoded by minimp3 (io/audio_decode.h);
//   Vorbis — framed packets, decoded by decodeVorbisStream (io/vorbis_encode.h),
//            which rebuilds the stripped headers from the stored setup CRC32.
// This is what lets the Sound dock audition sounds that live INSIDE an addon
// (its .bsb) rather than only external .wav/.mp3 files.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <utility>
#include <vector>

#include <QFile>
#include <QString>

#include "io/audio_decode.h"
#include "io/fsb5.h"
#include "io/sound_container.h"
#include "io/vorbis_encode.h"

namespace aoui::io {

// Parse `.bsb` bytes: zlib stream wrapping [u32 fsbSize] + raw FSB5.
[[nodiscard]] inline std::expected<fsb5::Parsed, QString>
readBankBytes(std::span<const std::uint8_t> bsb) {
    const auto payload = zlibInflate(bsb);
    if (!payload)
        return std::unexpected(QStringLiteral("not a zlib stream (expected a .bsb)"));
    if (payload->size() < 4)
        return std::unexpected(QStringLiteral(".bsb payload truncated"));
    const std::span<const std::uint8_t> p{*payload};
    const std::uint32_t fsbSize = le::get32(p);
    if (fsbSize > p.size() - 4)
        return std::unexpected(QStringLiteral(".bsb size header exceeds the payload"));
    auto parsed = fsb5::read(p.subspan(4, fsbSize));
    if (!parsed)
        return std::unexpected(QString::fromStdString(parsed.error()));
    return std::move(*parsed);
}

[[nodiscard]] inline std::expected<fsb5::Parsed, QString> readBankFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return std::unexpected(QStringLiteral("cannot open %1: %2").arg(path, f.errorString()));
    const QByteArray raw = f.readAll();
    // Byte view of the QByteArray: char -> uint8_t is the sanctioned aliasing
    // case (both are byte types), same pattern the other io readers use
    // (см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return readBankBytes({reinterpret_cast<const std::uint8_t*>(raw.constData()),
                          static_cast<std::size_t>(raw.size())});
}

// Decode one sample of a parsed bank to interleaved PCM16.
[[nodiscard]] inline std::expected<DecodedAudio, QString>
decodeBankSample(const fsb5::Parsed& bank, std::size_t index) {
    if (index >= bank.samples.size())
        return std::unexpected(QStringLiteral("sample index out of range"));
    // почему это безопасно: строкой выше index отвергнут значением, если он не
    // меньше размера; `.at()` тут запрещён — исключение из разбора банка стало
    // бы способом уронить редактор чужим файлом
    // (см. docs/guideline-exceptions.md#13).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    const fsb5::Sample& s = bank.samples[index];
    // A header without a frequency enum nor a FREQUENCY chunk parses as 0.
    const int rate = s.sampleRate > 0 ? s.sampleRate : 44100;

    switch (bank.mode) {
        case fsb5::Mode::PCM16: {
            DecodedAudio a;
            a.sampleRate = rate;
            a.channels = s.channels;
            // The bank pads each sample's data to a 32-byte boundary; the real
            // length is numSamples frames (fall back to the padded size when a
            // header carries no frame count).
            std::size_t n = s.data.size() / sizeof(std::int16_t);
            if (s.numSamples > 0)
                n = std::min<std::size_t>(n, static_cast<std::size_t>(s.numSamples) *
                                                 static_cast<std::size_t>(s.channels));
            a.pcm.resize(n);
            std::memcpy(a.pcm.data(), s.data.data(), n * sizeof(std::int16_t));
            return a;
        }
        case fsb5::Mode::MPEG:
            return decodeAudioBuffer(s.data, QStringLiteral("mp3"));
        case fsb5::Mode::Vorbis: {
            auto pcm = decodeVorbisStream(s.data, rate, s.channels, s.vorbisCrc32, s.numSamples);
            if (!pcm)
                return std::unexpected(pcm.error());
            DecodedAudio a;
            a.pcm = std::move(*pcm);
            a.sampleRate = rate;
            a.channels = s.channels;
            return a;
        }
    }
    return std::unexpected(
        QStringLiteral("unsupported FSB5 codec mode %1").arg(std::to_underlying(bank.mode)));
}

} // namespace aoui::io
