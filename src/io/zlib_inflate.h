#pragma once

// One zlib inflater for every compressed blob the editor reads: pak entries
// (raw DEFLATE, io/pak.cpp), texture `.bin` (raw, io/texture_loader.cpp) and
// the sound banks (zlib-framed, io/sound_container.h). All of them come from
// files of the game or of an addon -- untrusted input -- so every path answers
// with a value, ends its z_stream on every exit, and none can grow past the
// size its caller allows. Header-only because the sound side sits in
// aoui_audio, below aoui_io.

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vector>

#include <QByteArray>
#include <QByteArrayView>

#include "base/contracts.h"
#include <zlib.h>

namespace aoui::io {

static_assert(std::same_as<Bytef, std::uint8_t>,
              "zlib's byte is the unsigned byte the readers hand it");

enum class ZlibFraming : std::uint8_t {
    Raw,  // bare DEFLATE: zip entries, a texture .bin after its 2-byte header
    Zlib, // RFC 1950 header + DEFLATE + adler32: .bsb / .bev
};

enum class InflateError : std::uint8_t {
    CannotStart, // inflateInit2 refused (out of memory)
    Corrupt,     // not a valid stream of the framing asked for (or zlib ran out of memory mid-way)
    Truncated,   // the input ended before the stream did
    TooLarge,    // the output would pass the caller's cap
};

// A byte view of Qt's char storage, as zlib reads it.
[[nodiscard]] inline std::span<const Bytef> zlibBytes(QByteArrayView bytes) {
    // char -> unsigned char over the same storage is the sanctioned byte
    // aliasing (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const Bytef*>(bytes.data()), static_cast<std::size_t>(bytes.size())};
}

// One inflating z_stream, ended where it was made. Input is fed as a span the
// caller keeps alive until it is consumed (hungry() says when); pump() turns
// it into output a buffer at a time. Spans of any length are handed to zlib in
// pieces its 32-bit counters can hold.
class InflateStream final {
public:
    // m_z is declared before m_started, so it exists when this initializer
    // hands it to zlib.
    explicit InflateStream(ZlibFraming framing)
        : m_started(inflateInit2(&m_z, framing == ZlibFraming::Raw ? -MAX_WBITS : MAX_WBITS) ==
                    Z_OK) {}
    ~InflateStream() {
        if (m_started)
            inflateEnd(&m_z);
    }
    InflateStream(const InflateStream&) = delete("zlib's state holds pointers into itself");
    InflateStream& operator=(const InflateStream&) = delete("zlib's state holds pointers into itself");
    InflateStream(InflateStream&&) = delete("zlib's state holds pointers into itself");
    InflateStream& operator=(InflateStream&&) = delete("zlib's state holds pointers into itself");

    [[nodiscard]] bool started() const { return m_started; }
    // Everything fed so far has been taken. That is not the end of the
    // output -- zlib may still hold some -- so pump() on: with nothing left to
    // take, it answers Truncated only if the stream really is cut short.
    [[nodiscard]] bool hungry() const { return m_z.avail_in == 0 && m_pending.empty(); }
    // Only when hungry(): input fed earlier and not yet taken would be lost.
    void feed(std::span<const Bytef> in) AOUI_PRE(hungry()) { m_pending = in; }

    struct Step {
        std::size_t produced = 0; // bytes written to the front of `out`
        bool ended = false;       // the stream is complete
    };
    // Inflate into `out` as far as it and the input fed so far allow.
    [[nodiscard]] std::expected<Step, InflateError> pump(std::span<Bytef> out)
        AOUI_PRE(!out.empty()) {
        if (!m_started)
            return std::unexpected(InflateError::CannotStart);
        constexpr std::size_t kMaxPiece = std::numeric_limits<uInt>::max();
        if (m_z.avail_in == 0 && !m_pending.empty()) {
            const std::size_t piece = std::min(m_pending.size(), kMaxPiece);
            // zlib's API predates ZLIB_CONST: next_in is non-const, and zlib
            // never writes through it (реестр #14).
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            m_z.next_in = const_cast<Bytef*>(m_pending.data());
            m_z.avail_in = static_cast<uInt>(piece); // piece <= kMaxPiece
            m_pending = m_pending.subspan(piece);
        }
        const std::size_t room = std::min(out.size(), kMaxPiece);
        m_z.next_out = out.data();
        m_z.avail_out = static_cast<uInt>(room); // room <= kMaxPiece
        const int ret = inflate(&m_z, Z_NO_FLUSH);
        const std::size_t produced = room - m_z.avail_out;
        switch (ret) {
        case Z_STREAM_END:
            return Step{.produced = produced, .ended = true};
        case Z_OK:
            return Step{.produced = produced, .ended = false};
        case Z_BUF_ERROR: // no progress was possible
            return std::unexpected(hungry() ? InflateError::Truncated : InflateError::Corrupt);
        default:
            return std::unexpected(InflateError::Corrupt);
        }
    }

private:
    z_stream m_z{};       // before m_started: the constructor initializes one from the other
    const bool m_started; // inflateInit2 succeeded, so the destructor owes inflateEnd
    std::span<const Bytef> m_pending; // fed, not yet handed to zlib
};

// Where inflateAll can put what it makes.
template <typename T>
concept ByteSink = std::same_as<T, QByteArray> || std::same_as<T, std::vector<std::uint8_t>>;
static_assert(ByteSink<QByteArray> && ByteSink<std::vector<std::uint8_t>>);
static_assert(!ByteSink<std::vector<char>> && !ByteSink<std::array<Bytef, 4>>,
              "only the two buffers the readers use");

// The whole stream in `in`, refused once it would pass `maxOut` bytes. Data
// after the end of the stream is ignored, as the readers always did.
template <ByteSink Out>
[[nodiscard]] std::expected<Out, InflateError> inflateAll(std::span<const Bytef> in,
                                                          ZlibFraming framing, std::size_t maxOut) {
    InflateStream stream(framing);
    stream.feed(in);
    Out out;
    constexpr std::size_t kChunk = 16384;
    std::array<Bytef, kChunk> buf{};
    while (true) {
        const auto step = stream.pump(buf);
        if (!step)
            return std::unexpected(step.error());
        // out.size() <= maxOut holds: every append below passed this test.
        if (step->produced > maxOut - static_cast<std::size_t>(out.size()))
            return std::unexpected(InflateError::TooLarge);
        const std::span<const Bytef> made = std::span{buf}.first(step->produced);
        if constexpr (std::same_as<Out, QByteArray>) {
            // unsigned char -> char over the same storage (реестр #14).
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
            out.append(reinterpret_cast<const char*>(made.data()),
                       static_cast<qsizetype>(made.size()));
        } else {
            out.insert(out.end(), made.begin(), made.end());
        }
        if (step->ended)
            return out;
    }
}

} // namespace aoui::io
