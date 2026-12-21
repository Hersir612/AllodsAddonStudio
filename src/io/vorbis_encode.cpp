#include "io/vorbis_encode.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include <vorbis/codec.h>
#include <ogg/ogg.h>
#include <vorbis/vorbisenc.h>
#include <zconf.h>
#include <zlib.h>

#include "io/fmod_headers.h"
#include "io/le_bytes.h"

namespace aoui::io {

namespace {

constexpr std::size_t kFeedFrames = 1024;    // PCM frames fed per analysis-buffer round
constexpr long kMaxPacketBytes = 0xFFFF;     // u16le framing limit of the FSB5 stream

// RAII bundle for the libvorbis encoder/decoder state machines.
struct VorbisState {
    vorbis_info vi{};
    vorbis_comment vc{};
    vorbis_dsp_state vd{};
    vorbis_block vb{};
    bool dspLive = false;

    VorbisState() {
        vorbis_info_init(&vi);
        vorbis_comment_init(&vc);
    }
    ~VorbisState() {
        if (dspLive) {
            vorbis_block_clear(&vb);
            vorbis_dsp_clear(&vd);
        }
        vorbis_comment_clear(&vc);
        vorbis_info_clear(&vi);
    }
    VorbisState(const VorbisState&) = delete("libvorbis state has no copy, and clearing it twice is undefined");
    VorbisState& operator=(const VorbisState&) = delete("libvorbis state has no copy, and clearing it twice is undefined");
    VorbisState(VorbisState&&) = delete("libvorbis state has no copy, and clearing it twice is undefined");
    VorbisState& operator=(VorbisState&&) = delete("libvorbis state has no copy, and clearing it twice is undefined");

    // Encoder-mode init at an FMOD 1..100 quality. Returns false on bad params.
    [[nodiscard]] bool initEncoder(int channels, int rate, int quality) {
        if (vorbis_encode_init_vbr(&vi, channels, rate, static_cast<float>(quality) / 100.0f) != 0)
            return false;
        vorbis_analysis_init(&vd, &vi);
        vorbis_block_init(&vd, &vb);
        dspLive = true;
        return true;
    }
};

[[nodiscard]] std::uint32_t packetCrc32(const ogg_packet& p) {
    return static_cast<std::uint32_t>(::crc32(0, p.packet, static_cast<uInt>(p.bytes)));
}

// The three Vorbis header packets for a given encoder setup.
struct HeaderSet {
    ogg_packet ident{}, comment{}, setup{};
};

[[nodiscard]] bool headersOut(VorbisState& st, HeaderSet& h) {
    return vorbis_analysis_headerout(&st.vd, &st.vc, &h.ident, &h.comment, &h.setup) == 0;
}

// The identification header FSB5 banks imply but do not store: version 0, the
// sample's channels/rate, zero bitrate fields and the fixed 256/2048 block
// sizes (the layout python-fsb5 and the FMOD runtime both reconstruct).
[[nodiscard]] std::vector<unsigned char> buildIdentPacket(int channels, int rate) {
    oggpack_buffer ob;
    oggpack_writeinit(&ob);
    oggpack_write(&ob, 0x01, 8);
    for (const char c : {'v', 'o', 'r', 'b', 'i', 's'})
        oggpack_write(&ob, static_cast<unsigned long>(c), 8);
    oggpack_write(&ob, 0, 32); // vorbis version
    oggpack_write(&ob, static_cast<unsigned long>(channels), 8);
    oggpack_write(&ob, static_cast<unsigned long>(rate), 32);
    oggpack_write(&ob, 0, 32); // bitrate max / nominal / min: unset
    oggpack_write(&ob, 0, 32);
    oggpack_write(&ob, 0, 32);
    oggpack_write(&ob, 8, 4);  // log2(256)  — short block
    oggpack_write(&ob, 11, 4); // log2(2048) — long block
    oggpack_write(&ob, 1, 1);  // framing bit
    std::vector<unsigned char> bytes(static_cast<std::size_t>(oggpack_bytes(&ob)));
    std::memcpy(bytes.data(), ob.buffer, bytes.size());
    oggpack_writeclear(&ob);
    return bytes;
}

// Feed the decoder the header triple rebuilt around a setup packet from the
// FMOD table: synthesized ident + empty comment + the table setup verbatim.
[[nodiscard]] bool headersInFromFmodTable(VorbisState& dec, QByteArray setup, int channels,
                                          int rate) {
    std::vector<unsigned char> identBytes = buildIdentPacket(channels, rate);
    ogg_packet ident{};
    ident.packet = identBytes.data();
    ident.bytes = static_cast<long>(identBytes.size());
    ident.b_o_s = 1;
    if (vorbis_synthesis_headerin(&dec.vi, &dec.vc, &ident) != 0)
        return false;

    vorbis_comment vc;
    vorbis_comment_init(&vc);
    ogg_packet comment{};
    const bool commentOk = vorbis_commentheader_out(&vc, &comment) == 0 &&
                           vorbis_synthesis_headerin(&dec.vi, &dec.vc, &comment) == 0;
    ogg_packet_clear(&comment); // frees the packet vorbis_commentheader_out mallocs
    vorbis_comment_clear(&vc);
    if (!commentOk)
        return false;

    ogg_packet sp{};
    // Byte view of the QByteArray: char -> unsigned char is the sanctioned
    // aliasing case; headerin only reads the packet (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    sp.packet = reinterpret_cast<unsigned char*>(setup.data());
    sp.bytes = static_cast<long>(setup.size());
    sp.packetno = 2;
    return vorbis_synthesis_headerin(&dec.vi, &dec.vc, &sp) == 0;
}

} // namespace

int nearestVorbisSampleRate(int rate) {
    // The FSB5 frequency-enum list; FMOD's Vorbis header table is generated at
    // these rates (the setup header depends on the exact rate via the lowpass).
    static constexpr std::array<int, 8> kRates = {8000,  11025, 16000, 22050,
                                                  24000, 32000, 44100, 48000};
    int best = kRates.front();
    for (const int r : kRates)
        if (std::abs(r - rate) < std::abs(best - rate)) best = r;
    return best;
}

std::expected<VorbisStream, QString> encodeVorbis(std::span<const std::int16_t> pcm, int rate,
                                                  int channels, int quality) {
    if (channels != 1 && channels != 2)
        return std::unexpected(
            QStringLiteral("vorbis: only mono/stereo supported (got %1 ch)").arg(channels));
    if (quality < 1 || quality > 100)
        return std::unexpected(
            QStringLiteral("vorbis: quality must be 1..100 (got %1)").arg(quality));

    VorbisState st;
    if (!st.initEncoder(channels, rate, quality))
        return std::unexpected(QStringLiteral("vorbis: encoder rejected %1 Hz / %2 ch / quality %3")
                                   .arg(rate).arg(channels).arg(quality));
    HeaderSet h;
    if (!headersOut(st, h))
        return std::unexpected(QStringLiteral("vorbis: header generation failed"));

    VorbisStream out;
    out.setupCrc32 = packetCrc32(h.setup);

    // Packet emitter: u16le-framed stream + granule accounting + seek entries.
    long prevBlock = 0;
    std::uint64_t granule = 0;          // decode position after the current packet
    std::size_t prevOffset = 0;         // byte offset of the previous packet
    auto nextSecond = static_cast<std::uint64_t>(rate);
    bool first = true;
    bool failed = false;
    const auto emitPacket = [&](const ogg_packet& op) {
        if (op.bytes <= 0 || op.bytes > kMaxPacketBytes) { failed = true; return; }
        const std::size_t offset = out.data.size();
        out.data.push_back(static_cast<std::uint8_t>(op.bytes));
        out.data.push_back(static_cast<std::uint8_t>(static_cast<std::uint32_t>(op.bytes) >> 8u));
        // op.bytes was range-checked one line above, so it is the packet's real
        // length -- carried as a span instead of as a second pointer.
        out.data.append_range(std::span{op.packet, static_cast<std::size_t>(op.bytes)});

        ogg_packet scratch = op; // the C API takes a mutable pointer but only reads
        const long bs = vorbis_packet_blocksize(&st.vi, &scratch);
        if (bs <= 0) { failed = true; return; }
        const std::uint64_t before = granule; // position after the *previous* packet
        if (!first) granule += static_cast<std::uint64_t>(prevBlock + bs) / 4;
        // Seek entry per full second: when this packet crosses k*rate, record
        // the previous packet — {position after it, its offset} (mbm's exact rule).
        while (granule >= nextSecond) {
            out.seekTable.push_back({.granule = static_cast<std::uint32_t>(before),
                                     .offset = static_cast<std::uint32_t>(prevOffset)});
            nextSecond += static_cast<std::uint64_t>(rate);
        }
        prevBlock = bs;
        prevOffset = offset;
        first = false;
    };

    // Standard libvorbis analysis loop.
    const std::size_t frames = pcm.size() / static_cast<std::size_t>(channels);
    std::size_t done = 0;
    const auto pump = [&] {
        while (!failed && vorbis_analysis_blockout(&st.vd, &st.vb) == 1) {
            vorbis_analysis(&st.vb, nullptr);
            vorbis_bitrate_addblock(&st.vb);
            ogg_packet op;
            while (!failed && vorbis_bitrate_flushpacket(&st.vd, &op) == 1)
                emitPacket(op);
        }
    };
    while (!failed && done < frames) {
        const std::size_t n = std::min(kFeedFrames, frames - done);
        float* const* buf = vorbis_analysis_buffer(&st.vd, static_cast<int>(n));
        // libvorbis hands back one plane per channel, each n frames long; the
        // two spans are those two counts, which the bare double subscript left
        // to the reader.
        const std::span<float* const> planes{buf, static_cast<std::size_t>(channels)};
        for (const auto [c, plane] : std::views::enumerate(planes))
            for (const auto [i, sample] : std::views::enumerate(std::span{plane, n})) {
                const std::size_t at =
                    (done + static_cast<std::size_t>(i)) * static_cast<std::size_t>(channels) +
                    static_cast<std::size_t>(c);
                sample = static_cast<float>(pcm.subspan(at).front()) / 32768.0f;
            }
        vorbis_analysis_wrote(&st.vd, static_cast<int>(n));
        pump();
        done += n;
    }
    if (!failed) {
        vorbis_analysis_wrote(&st.vd, 0); // end of stream: drain the lapped tail
        pump();
    }
    if (failed)
        return std::unexpected(QStringLiteral("vorbis: packet stream generation failed"));

    // Terminator, as in real banks (the FSB writer additionally 32-pads).
    out.data.push_back(0);
    out.data.push_back(0);
    return out;
}

std::expected<std::vector<std::int16_t>, QString> decodeVorbisStream(
    std::span<const std::uint8_t> data, int rate, int channels, std::uint32_t setupCrc32,
    std::uint32_t numSamples) {
    if (channels != 1 && channels != 2)
        return std::unexpected(
            QStringLiteral("vorbis: only mono/stereo supported (got %1 ch)").arg(channels));

    // Rebuild the headers the way the FMOD runtime does: find the stock
    // libvorbis quality whose setup header carries the stored CRC32.
    VorbisState enc;
    HeaderSet h;
    bool found = false;
    for (int q = 100; q >= 1 && !found; --q) { // game banks sit mid-scale; order is cosmetic
        VorbisState probe;
        if (!probe.initEncoder(channels, rate, q)) continue;
        HeaderSet ph;
        if (!headersOut(probe, ph)) continue;
        if (packetCrc32(ph.setup) == setupCrc32) {
            // Re-init a fresh state to outlive the probe scope.
            if (!enc.initEncoder(channels, rate, q) || !headersOut(enc, h)) break;
            found = true;
        }
    }
    // Decoder-side init from the three rebuilt header packets.
    VorbisState dec;
    if (found) {
        h.ident.b_o_s = 1;
        if (vorbis_synthesis_headerin(&dec.vi, &dec.vc, &h.ident) != 0 ||
            vorbis_synthesis_headerin(&dec.vi, &dec.vc, &h.comment) != 0 ||
            vorbis_synthesis_headerin(&dec.vi, &dec.vc, &h.setup) != 0)
            return std::unexpected(QStringLiteral("vorbis: rebuilt headers rejected by decoder"));
    } else if (std::optional<QByteArray> setup = fmodSetupHeader(setupCrc32)) {
        // The bank was encoded by a different libvorbis build than ours (e.g.
        // an old AOSoundConverter): its setup can't be regenerated, but FMOD's
        // own header table carries it verbatim.
        if (!headersInFromFmodTable(dec, std::move(*setup), channels, rate))
            return std::unexpected(
                QStringLiteral("vorbis: FMOD-table headers rejected by decoder"));
    } else {
        return std::unexpected(
            QStringLiteral("vorbis: no stock libvorbis setup or FMOD-table entry matches "
                           "CRC 0x%1 (%2 Hz / %3 ch)")
                .arg(setupCrc32, 8, 16, QLatin1Char('0')).arg(rate).arg(channels));
    }
    if (vorbis_synthesis_init(&dec.vd, &dec.vi) != 0)
        return std::unexpected(QStringLiteral("vorbis: synthesis init failed"));
    vorbis_block_init(&dec.vd, &dec.vb);
    dec.dspLive = true;

    std::vector<std::int16_t> pcm;
    const std::uint64_t wantFrames = numSamples;
    std::size_t pos = 0;
    while (pos + 2 <= data.size()) {
        // The loop condition is what says these two bytes exist.
        const std::uint32_t psz = le::get16(data.subspan(pos).first<2>());
        pos += 2;
        if (psz == 0) break;
        if (pos + psz > data.size())
            return std::unexpected(QStringLiteral("vorbis: truncated packet stream"));
        ogg_packet op{};
        // The C API wants a mutable pointer; synthesis only reads the packet
        // (см. docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        op.packet = const_cast<unsigned char*>(data.subspan(pos).data());
        op.bytes = static_cast<long>(psz);
        pos += psz;
        // A packet synthesis rejects is skipped, matching the runtime's tolerance.
        if (vorbis_synthesis(&dec.vb, &op) == 0)
            vorbis_synthesis_blockin(&dec.vd, &dec.vb);
        float** out = nullptr;
        int n = 0;
        while ((n = vorbis_synthesis_pcmout(&dec.vd, &out)) > 0) {
            const std::uint64_t have =
                static_cast<std::uint64_t>(pcm.size()) / static_cast<std::uint64_t>(channels);
            const int take = static_cast<int>(
                std::min<std::uint64_t>(static_cast<std::uint64_t>(n), wantFrames - have));
            // One plane per channel, n frames each -- the same pair of counts
            // the encoder side above spells out.
            const std::span<float* const> planes{out, static_cast<std::size_t>(channels)};
            for (int i = 0; i < take; ++i)
                for (float* const plane : planes) {
                    const std::span<const float> samples{plane, static_cast<std::size_t>(n)};
                    const float v = samples.subspan(static_cast<std::size_t>(i)).front() * 32767.0f;
                    pcm.push_back(static_cast<std::int16_t>(std::clamp(v, -32768.0f, 32767.0f)));
                }
            vorbis_synthesis_read(&dec.vd, n);
            if (have + static_cast<std::uint64_t>(take) >= wantFrames)
                return pcm;
        }
    }
    return pcm; // shorter than advertised is tolerated (the caller sees the size)
}

} // namespace aoui::io
