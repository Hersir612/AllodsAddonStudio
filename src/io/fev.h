#pragma once

// Native FMOD Designer 4.44 FEV event-project generator (for the `.bev` payload).
// Reverse-engineered against fmod_designercl.exe (see docs/allods_fev_generation.md).
// Reproduces the tool's output byte-for-byte for 1 event and byte-exact except GUID
// fields + a couple of OBCT/weight cache fields for N events. Header-only.

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "io/fev_templates.h"
#include "io/le_bytes.h"

namespace aoui::io::fev {

using Bytes = std::vector<std::uint8_t>;

struct Event {
    std::string eventName;    // e.g. "Alarm"        -> STRR
    std::string sounddefName; // e.g. "/Alarm"       -> STRR
    std::string waveName;     // e.g. "alarm.wav"    -> inline in LGCY waveform record
};

// LGCY/OBCT byte offsets, from docs/allods_fev_generation.md. Named so the format
// layout is self-documenting rather than sprinkled as literals (Core Guidelines ES.45).
namespace off {
inline constexpr std::size_t kEventSize = 245;
inline constexpr std::size_t kEventIndex = 78;   // u32: event index i
inline constexpr std::size_t kEventLink = 155;   // u32: non-last link = 3+i
inline constexpr std::size_t kEventGuid = 161;   // 16-byte GUID (non-last)
inline constexpr std::size_t kEventTermA = 229;  // u32: last event = N
inline constexpr std::size_t kEventTermB = 233;  // u32: last event = N+2
inline constexpr std::size_t kWaveSndRef = 4;    // TAIL-relative: sorted sounddef rank
inline constexpr std::size_t kWaveLink = 12;     // TAIL-relative: non-last = N+3+pos
inline constexpr std::array<std::size_t, 4> kObctCountN = {72, 88, 112, 144};
inline constexpr std::size_t kObctSumEvt = 224;  // Σ(eventName len)+N
inline constexpr std::size_t kObct232 = 232;     // 7N
inline constexpr std::size_t kObctF248 = 248;    // best-effort 7N (cache field)
inline constexpr std::size_t kObctSumSnd = 264;  // Σ(sounddefName len)+N
} // namespace off

namespace detail {

using le::get32;
using le::put32;
using le::set32;
inline void append(Bytes& v, std::span<const std::uint8_t> bytes) {
    v.insert(v.end(), bytes.begin(), bytes.end());
}
// length-prefixed string field: [u32 (len+1)][bytes\0]
inline void strField(Bytes& v, std::string_view s) {
    put32(v, static_cast<std::uint32_t>(s.size() + 1));
    v.insert(v.end(), s.begin(), s.end());
    v.push_back(0);
}
// deterministic 16-byte GUID from a seed string (any unique value is accepted by
// the runtime, which looks events up by path). Kept stable for reproducible output.
[[nodiscard]] inline std::array<std::uint8_t, 16> guid16(std::string_view seed) {
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : seed) { h ^= static_cast<std::uint8_t>(c); h *= 1099511628211ull; }
    std::array<std::uint8_t, 16> g{};
    for (auto& b : g) {
        b = static_cast<std::uint8_t>(h);
        h = h * 6364136223846793005ull + 1442695040888963407ull;
    }
    return g;
}

} // namespace detail

// STRR: [count][offset[count]][blob]; strings = "", "grp", eventNames..., sounddefNames...
[[nodiscard]] inline Bytes buildStrr(const std::vector<Event>& evts) {
    using namespace detail;
    std::vector<std::string_view> strings;
    strings.reserve(2 + evts.size() * 2);
    strings.emplace_back("");
    strings.emplace_back("grp");
    for (const auto& e : evts) strings.push_back(e.eventName);
    for (const auto& e : evts) strings.push_back(e.sounddefName);

    Bytes blob;
    std::vector<std::uint32_t> offs;
    offs.reserve(strings.size());
    for (const std::string_view s : strings) {
        offs.push_back(static_cast<std::uint32_t>(blob.size()));
        blob.insert(blob.end(), s.begin(), s.end());
        blob.push_back(0);
    }
    Bytes out;
    put32(out, static_cast<std::uint32_t>(strings.size()));
    for (std::uint32_t o : offs) put32(out, o);
    out.insert(out.end(), blob.begin(), blob.end());
    return out;
}

// One LGCY waveform record from the template. `sndRank` = the waveform's sounddef
// index in the alphabetically-sorted sounddef list (FMOD stores waveform->sounddef
// refs by sorted order); `pos` = record order.
[[nodiscard]] inline Bytes buildWaveRecord(std::string_view wav, int sndRank, int pos, int N) {
    using namespace detail;
    const bool last = pos + 1 == N; // the last record ends the chain instead of linking on
    constexpr std::span<const std::uint8_t> T{fevtmpl::WAVE_TMPL};
    const std::uint32_t tmplNameLen = get32(T.subspan(8));
    Bytes rec;
    append(rec, T.first(8));                  // HEAD: 00000000 64000000
    strField(rec, wav);                       // [len][name\0]
    append(rec, T.subspan(12 + tmplNameLen)); // TAIL (fixed 24 bytes)
    // TAIL-relative fields (name length varies, so offsets are computed, not fixed).
    const std::size_t tail = 8 + 4 + wav.size() + 1;
    set32(rec, tail + off::kWaveSndRef, static_cast<std::uint32_t>(sndRank)); // sounddef ref (sorted rank)
    if (!last) // link (last: template's 0)
        set32(rec, tail + off::kWaveLink, static_cast<std::uint32_t>(N + 3 + pos));
    // terminator: last -> 08000000 "comp"; non-last -> 00000000 01000000
    const std::size_t n = rec.size();
    if (last) {
        static constexpr std::array<std::uint8_t, 4> kComp = {'c', 'o', 'm', 'p'};
        set32(rec, n - 8, 8);
        std::ranges::copy(kComp, std::span{rec}.subspan(n - kComp.size(), kComp.size()).begin());
    } else {
        set32(rec, n - 8, 0);
        set32(rec, n - 4, 1);
    }
    return rec;
}

[[nodiscard]] inline Bytes buildLgcy(std::string_view projName, const std::vector<Event>& evts) {
    using namespace detail;
    const auto N = static_cast<std::uint32_t>(evts.size());
    Bytes out;
    put32(out, 24 * N); put32(out, 32 * N);
    strField(out, projName);
    append(out, std::span<const std::uint8_t>{fevtmpl::PREFIX_TAIL});
    for (const auto& [pos, evt] : std::views::enumerate(evts)) {
        const auto i = static_cast<std::uint32_t>(pos);
        const bool last = (i + 1 == N);
        // Non-last events use the "linked" template; the last event uses the
        // distinct terminal template (proj1's single event). Both are 245 bytes.
        const std::span<const std::uint8_t> tmpl{
            last ? fevtmpl::EVENT_TMPL.data() : fevtmpl::EVENT_TMPL_NONLAST.data(),
            off::kEventSize};
        Bytes e(tmpl.begin(), tmpl.end());
        set32(e, off::kEventIndex, i);        // event index (last event: N-1)
        if (!last) {
            set32(e, off::kEventLink, 3 + i);
            const auto g = guid16(std::string(projName) + "/" + evt.eventName);
            std::ranges::copy(g, std::span{e}.subspan(off::kEventGuid, g.size()).begin());
        } else {
            set32(e, off::kEventTermA, N);    // terminal-event counters
            set32(e, off::kEventTermB, N + 2);
        }
        out.insert(out.end(), e.begin(), e.end());
    }
    // rank[i] = position of event i's sounddef name in the sorted sounddef list.
    // `order` is a permutation of evts's own indices: it starts as iota over N =
    // evts.size() and sorting only rearranges those values, so both the
    // comparator and the write-back below address elements that exist.
    std::vector<std::size_t> order(N);
    std::ranges::iota(order, std::size_t{0});
    const auto bySounddef = [&evts](std::size_t a, std::size_t b) {
        // почему это безопасно: a и b — значения перестановки order, т.е. < N;
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        return evts[a].sounddefName < evts[b].sounddefName;
    };
    std::ranges::sort(order, bySounddef);
    std::vector<int> rank(N);
    for (const auto& [r, at] : std::views::enumerate(order))
        // почему это безопасно: at — значение той же перестановки, т.е.
        // < N = rank.size(); см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        rank[at] = static_cast<int>(r);
    for (const auto& [pos, ev] : std::views::enumerate(std::views::zip(evts, rank))) {
        const auto& [evt, evtRank] = ev;
        const auto i = static_cast<std::uint32_t>(pos);
        const Bytes w =
            buildWaveRecord(evt.waveName, evtRank, static_cast<int>(i), static_cast<int>(N));
        out.insert(out.end(), w.begin(), w.end());
    }
    return out;
}

[[nodiscard]] inline Bytes buildObct(const std::vector<Event>& evts) {
    using namespace detail;
    const auto N = static_cast<std::uint32_t>(evts.size());
    Bytes o(std::begin(fevtmpl::OBCT), std::end(fevtmpl::OBCT));
    std::uint32_t sumEvt = 0, sumSnd = 0;
    for (const auto& e : evts) {
        sumEvt += static_cast<std::uint32_t>(e.eventName.size());
        sumSnd += static_cast<std::uint32_t>(e.sounddefName.size());
    }
    for (const std::size_t o160 : off::kObctCountN) set32(o, o160, N);
    set32(o, off::kObctSumEvt, sumEvt + N);   // Σ(eventName len)+N
    set32(o, off::kObct232, 7 * N);
    set32(o, off::kObctF248, 7 * N);          // best-effort (see docs; runtime likely ignores)
    set32(o, off::kObctSumSnd, sumSnd + N);   // Σ(sounddefName len)+N
    return o;
}

// Assemble the full FEV (RIFF/'FEV ') byte stream.
[[nodiscard]] inline Bytes buildFev(std::string_view projName, const std::vector<Event>& evts) {
    using namespace detail;
    const auto chunk = [](std::string_view tag, const Bytes& data) {
        Bytes b(tag.begin(), tag.end());
        put32(b, static_cast<std::uint32_t>(data.size()));
        b.insert(b.end(), data.begin(), data.end());
        if (data.size() % 2) b.push_back(0);
        return b;
    };
    Bytes prop; strField(prop, projName);
    const Bytes fmt(std::begin(fevtmpl::FMT), std::end(fevtmpl::FMT));
    const Bytes eprp(std::begin(fevtmpl::EPRP), std::end(fevtmpl::EPRP));
    const Bytes lang(std::begin(fevtmpl::LANG), std::end(fevtmpl::LANG));

    Bytes body = {'P', 'R', 'O', 'J'};
    for (const auto& c : {chunk("OBCT", buildObct(evts)), chunk("PROP", prop),
                          chunk("LGCY", buildLgcy(projName, evts)), chunk("EPRP", eprp),
                          chunk("STRR", buildStrr(evts)), chunk("LANG", lang)})
        body.insert(body.end(), c.begin(), c.end());

    Bytes inner = {'F', 'E', 'V', ' '};
    const Bytes fmtChunk = chunk("FMT ", fmt);
    inner.insert(inner.end(), fmtChunk.begin(), fmtChunk.end());
    inner.insert(inner.end(), {'L', 'I', 'S', 'T'});
    put32(inner, static_cast<std::uint32_t>(body.size()));
    inner.insert(inner.end(), body.begin(), body.end());

    Bytes out = {'R', 'I', 'F', 'F'};
    put32(out, static_cast<std::uint32_t>(inner.size()));
    out.insert(out.end(), inner.begin(), inner.end());
    return out;
}

} // namespace aoui::io::fev
