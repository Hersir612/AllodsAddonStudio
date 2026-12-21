#include "io/fsb5.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace aoui::io::fsb5 {

namespace {

// FSB5 frequency enum -> index; 0 means "use FREQUENCY extra-chunk".
[[nodiscard]] constexpr int freqIndex(int rate) {
    switch (rate) {
        case 8000: return 1;  case 11000: return 2;  case 11025: return 3;
        case 16000: return 4; case 22050: return 5;  case 24000: return 6;
        case 32000: return 7; case 44100: return 8;  case 48000: return 9;
        case 96000: return 10;
        default: break; // не перечисление: любой другой рейт идёт FREQUENCY-чанком
    }
    return 0;
}

void pad(std::vector<std::uint8_t>& v, std::size_t align) {
    while (v.size() % align != 0) v.push_back(0);
}

// Index -> rate table for freqFromIndex (the exact inverse of freqIndex).
constexpr std::array<int, 11> kFreqTable = {0,     8000,  11000, 11025, 16000, 22050,
                                            24000, 32000, 44100, 48000, 96000};
[[nodiscard]] constexpr int freqFromIndex(int idx) {
    // The index is four bits out of an untrusted header: an entry the table
    // does not cover reads as "no enum rate" (0), never as a byte past its end.
    if (idx < 1 || std::cmp_greater_equal(idx, kFreqTable.size()))
        return 0;
    return std::span{kFreqTable}.subspan(static_cast<std::size_t>(idx)).front();
}

} // namespace

// ---- writer ----------------------------------------------------------------

std::vector<std::uint8_t> write(const std::vector<Sample>& samples, Mode mode,
                                const std::array<std::uint8_t, 16>& guid) {
    const auto n = static_cast<std::uint32_t>(samples.size());

    // 1) Lay out the data section: each sample padded to a 32-byte boundary.
    std::vector<std::uint32_t> dataOffset;
    dataOffset.reserve(n);
    std::vector<std::uint8_t> data;
    for (const Sample& s : samples) {
        pad(data, 32);
        dataOffset.push_back(static_cast<std::uint32_t>(data.size())); // multiple of 32
        data.insert(data.end(), s.data.begin(), s.data.end());
    }
    pad(data, 32);
    const auto dataSize = static_cast<std::uint32_t>(data.size());

    // 2) Sample headers (8-byte packed field + optional extra chunks: FREQUENCY
    //    for non-enum rates, VORBISDATA for mode 15).
    std::vector<std::uint8_t> headers;
    for (const auto& [s, offset] : std::views::zip(samples, dataOffset)) {
        const int fi = freqIndex(s.sampleRate);
        const bool wantFreq = fi == 0;
        const bool wantVorbis = mode == Mode::Vorbis;
        const std::uint64_t hasChunks = (wantFreq || wantVorbis) ? 1u : 0u;
        const std::uint64_t chanBits = s.channels >= 2 ? 1u : 0u; // 0=mono,1=stereo
        const std::uint64_t off32 = offset / 32u;
        std::uint64_t h = hasChunks;
        h |= (static_cast<std::uint64_t>(fi) & 0xFu) << 1u;
        h |= (chanBits & 0x3u) << 5u;
        h |= (off32 & 0x07FFFFFFu) << 7u;
        h |= static_cast<std::uint64_t>(s.numSamples) << 34u;
        put64(headers, h);
        // Chunk header = size<<1 | type<<25 | more-chunks-follow bit.
        if (wantFreq) {
            const std::uint32_t chunk = (2u << 25u) | (4u << 1u) | (wantVorbis ? 1u : 0u);
            put32(headers, chunk);
            put32(headers, static_cast<std::uint32_t>(s.sampleRate));
        }
        if (wantVorbis) {
            // VORBISDATA (type 11): u32 setup crc32, u32 seek-table byte size,
            // then {u32 granule, u32 offset} entries (layout from mbm.bsb).
            const std::uint32_t seekBytes = static_cast<std::uint32_t>(s.vorbisSeek.size()) * 8u;
            const std::uint32_t chunk = (11u << 25u) | ((8u + seekBytes) << 1u) | 0u;
            put32(headers, chunk);
            put32(headers, s.vorbisCrc32);
            put32(headers, seekBytes);
            for (const VorbisSeek& e : s.vorbisSeek) {
                put32(headers, e.granule);
                put32(headers, e.offset);
            }
        }
    }
    const auto sampleHeadersSize = static_cast<std::uint32_t>(headers.size());

    // 3) Name table: u32 offset[n] + null-terminated names, padded so the whole
    //    pre-data block (60 + headers + names) is 16-byte aligned (mbm convention).
    std::vector<std::uint8_t> names;
    const std::uint32_t offTableSize = n * 4;
    {
        std::vector<std::uint8_t> blob;
        std::vector<std::uint32_t> nameOff;
        nameOff.reserve(n);
        for (const Sample& s : samples) {
            nameOff.push_back(offTableSize + static_cast<std::uint32_t>(blob.size()));
            blob.insert(blob.end(), s.name.begin(), s.name.end());
            blob.push_back(0);
        }
        for (const std::uint32_t off : nameOff) put32(names, off);
        names.insert(names.end(), blob.begin(), blob.end());
    }
    while ((60 + sampleHeadersSize + names.size()) % 16 != 0) names.push_back(0);
    const auto nameTableSize = static_cast<std::uint32_t>(names.size());

    // 4) Assemble.
    std::vector<std::uint8_t> out;
    out.reserve(60 + sampleHeadersSize + nameTableSize + dataSize);
    out.insert(out.end(), {'F', 'S', 'B', '5'});
    put32(out, 1);                    // version
    put32(out, n);                    // numSamples
    put32(out, sampleHeadersSize);
    put32(out, nameTableSize);
    put32(out, dataSize);
    put32(out, static_cast<std::uint32_t>(mode));
    put32(out, 0); put32(out, 0);     // 0x1C: 8 bytes (flags/zero)
    out.insert(out.end(), guid.begin(), guid.end()); // 0x24: 16-byte id
    put32(out, 0); put32(out, 0);     // 0x34: 8-byte dummy  -> header = 60 bytes
    out.insert(out.end(), headers.begin(), headers.end());
    out.insert(out.end(), names.begin(), names.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

// ---- reader (for tests / verification) -------------------------------------

std::expected<Parsed, std::string> read(std::span<const std::uint8_t> buf) {
    const std::size_t size = buf.size();
    if (size < 60 || std::memcmp(buf.data(), "FSB5", 4) != 0)
        return std::unexpected("not an FSB5");
    const std::uint32_t n = get32(buf.subspan(8));
    const std::uint32_t shdr = get32(buf.subspan(12));
    const std::uint32_t ntbl = get32(buf.subspan(16));
    const std::uint32_t dsz = get32(buf.subspan(20));
    Parsed out;
    out.mode = Mode(get32(buf.subspan(24)));
    const std::size_t dataStart = 60 + static_cast<std::size_t>(shdr) + ntbl;
    if (dataStart + dsz > size) return std::unexpected("FSB5 truncated");
    // Each sample header is at least 8 bytes, so a count that can't fit in the
    // header block is bogus (also caps the allocations below).
    if (static_cast<std::uint64_t>(n) * 8 > shdr)
        return std::unexpected("FSB5 sample count too large");

    // sample headers
    std::vector<std::uint32_t> offs(n);
    out.samples.assign(n, {});
    std::size_t o = 60;
    for (auto&& [s, off] : std::views::zip(out.samples, offs)) {
        if (o + 8 > 60 + shdr) return std::unexpected("FSB5 header overrun");
        const std::uint64_t h = get64(buf.subspan(o)); o += 8;
        const int fi = static_cast<int>((h >> 1u) & 0xFu);
        s.channels = static_cast<int>((h >> 5u) & 0x3u) + 1; // 0->1,1->2
        off = static_cast<std::uint32_t>((h >> 7u) & 0x07FFFFFFu) * 32u;
        s.numSamples = static_cast<std::uint32_t>(h >> 34u);
        s.sampleRate = freqFromIndex(fi);
        if ((h & 1u) != 0) { // extra chunks
            while (true) {
                if (o + 4 > 60 + shdr) return std::unexpected("FSB5 chunk overrun");
                const std::uint32_t ch = get32(buf.subspan(o)); o += 4;
                const std::uint32_t csz = (ch >> 1u) & 0xFFFFFFu;
                const std::uint32_t ctype = (ch >> 25u) & 0x7Fu;
                // The payload must fit in the header block before we read it
                // or advance past it.
                if (o + csz > 60 + shdr) return std::unexpected("FSB5 chunk overrun");
                // FREQUENCY: an untrusted u32 rate; ignore one the int field can't hold.
                if (ctype == 2 && csz >= 4) {
                    if (const std::uint32_t rate = get32(buf.subspan(o)); std::in_range<int>(rate))
                        s.sampleRate = static_cast<int>(rate);
                }
                if (ctype == 11 && csz >= 8) { // VORBISDATA: crc32 + seek table
                    s.vorbisCrc32 = get32(buf.subspan(o));
                    const std::uint32_t seekBytes = std::min(get32(buf.subspan(o + 4)), csz - 8);
                    for (std::uint32_t k = 0; k + 8 <= seekBytes; k += 8)
                        s.vorbisSeek.push_back({.granule = get32(buf.subspan(o + 8 + k)),
                                                .offset = get32(buf.subspan(o + 12 + k))});
                }
                o += csz;
                if ((ch & 1u) == 0) break;
            }
        }
    }
    // name table: the offset array and every name must stay inside the table.
    if (static_cast<std::uint64_t>(n) * 4 > ntbl)
        return std::unexpected("FSB5 name table overrun");
    const std::size_t nameStart = 60 + static_cast<std::size_t>(shdr);
    for (auto&& [i, s] : std::views::enumerate(out.samples)) {
        const std::uint32_t noff = get32(buf.subspan(nameStart + static_cast<std::size_t>(i) * 4));
        if (noff >= ntbl) return std::unexpected("FSB5 name offset out of range");
        // Bounded scan: an unterminated name stops at the end of the table.
        const auto name = buf.subspan(nameStart + noff, ntbl - noff);
        s.name.assign(name.begin(), std::ranges::find(name, std::uint8_t{0}));
    }
    // data slices: each [begin, end) range must stay inside the data section.
    // A slice ends where the next one starts, the last at the section's end.
    std::vector<std::uint32_t> ends(offs.size());
    if (!ends.empty()) {
        std::ranges::copy(offs | std::views::drop(1), ends.begin());
        ends.back() = dsz;
    }
    for (auto&& [s, begin, end] : std::views::zip(out.samples, offs, ends)) {
        if (begin > end || end > dsz) return std::unexpected("FSB5 data slice out of range");
        const auto slice = buf.subspan(dataStart + begin, end - begin);
        s.data.assign(slice.begin(), slice.end());
    }
    return out;
}

} // namespace aoui::io::fsb5
