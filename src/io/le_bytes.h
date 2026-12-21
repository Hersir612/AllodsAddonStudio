#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "base/contracts.h"

// Little-endian byte readers/writers shared by the FMOD-family builders and
// parsers (fev.h, fsb5.h, bank_reader.h). One spelling of "append/stamp/take an
// integer LE" — the builders once carried their own byte-identical copies.
namespace aoui::io::le {

// The reads themselves, over a window whose WIDTH is part of its type: nothing
// to promise and nothing to check, so these are total and noexcept. Every other
// little-endian read in the tree ends here -- the dynamic-span forms below, the
// pak reader's offsets, the DXT block decoder -- instead of being written out
// again beside each of them.
[[nodiscard]] constexpr std::uint16_t get16(std::span<const std::uint8_t, 2> v) noexcept {
    return static_cast<std::uint16_t>(static_cast<unsigned>(v.front()) |
                                      (static_cast<unsigned>(v.back()) << 8u));
}
[[nodiscard]] constexpr std::uint32_t get32(std::span<const std::uint8_t, 4> v) noexcept {
    return static_cast<std::uint32_t>(get16(v.first<2>())) |
           (static_cast<std::uint32_t>(get16(v.last<2>())) << 16u);
}
[[nodiscard]] constexpr std::uint64_t get64(std::span<const std::uint8_t, 8> v) noexcept {
    return static_cast<std::uint64_t>(get32(v.first<4>())) |
           (static_cast<std::uint64_t>(get32(v.last<4>())) << 32u);
}
// The same fields stored most-significant byte first (a PSD header).
[[nodiscard]] constexpr std::uint16_t get16be(std::span<const std::uint8_t, 2> v) noexcept {
    return std::byteswap(get16(v));
}
[[nodiscard]] constexpr std::uint32_t get32be(std::span<const std::uint8_t, 4> v) noexcept {
    return std::byteswap(get32(v));
}

// Reads take the bytes that REMAIN, not a bare pointer: a caller that has
// already checked its buffer against the field hands that proof along instead
// of dropping it. The length itself is the caller's obligation (a builder's own
// arithmetic, or a parse that refused a short buffer first), hence a contract
// rather than a runtime refusal.
//
// These are constexpr and ARE constant-evaluated (fev.h reads its template
// through them), and GCC 16 cannot evaluate a contract during constant
// evaluation at all -- neither `pre(...)` on the declaration nor
// `contract_assert` in the body: both are rejected with "contract condition is
// not constant". So the check guards the RUNTIME path only, which loses
// nothing: a compile-time read past the end is a hard error by itself.
// Release hid this for a while, because its evaluation semantic is `ignore`
// and an ignored predicate is not analysed -- a contract can be broken and
// silent until a dev build compiles it.
[[nodiscard]] constexpr std::uint32_t get32(std::span<const std::uint8_t> v) {
    if !consteval {
        AOUI_EXPECTS(v.size() >= 4);
    }
    return get32(v.first<4>());
}
[[nodiscard]] constexpr std::uint16_t get16(std::span<const std::uint8_t> v) {
    if !consteval {
        AOUI_EXPECTS(v.size() >= 2);
    }
    return get16(v.first<2>());
}
[[nodiscard]] constexpr std::uint64_t get64(std::span<const std::uint8_t> v) {
    if !consteval {
        AOUI_EXPECTS(v.size() >= 8);
    }
    return get64(v.first<8>());
}

namespace detail {
inline constexpr std::array<std::uint8_t, 4> kOrderProbe{0x78, 0x56, 0x34, 0x12};
inline constexpr std::span<const std::uint8_t, 4> kProbe32{kOrderProbe};
} // namespace detail
static_assert(get16(detail::kProbe32.first<2>()) == 0x5678);
static_assert(get32(detail::kProbe32) == 0x12345678U);
static_assert(get16be(detail::kProbe32.first<2>()) == 0x7856);
static_assert(get32be(detail::kProbe32) == 0x78563412U);

// Reads for a parse whose offsets come out of the file itself -- a game file,
// untrusted -- where running out of bytes is an answer, not a broken promise:
// the field at `at`, or nothing when the bytes end first. The check here IS
// the length the reads above take on trust.
[[nodiscard]] constexpr std::optional<std::uint16_t> tryGet16(std::span<const std::uint8_t> v,
                                                              std::size_t at) {
    if (at > v.size() || v.size() - at < 2)
        return std::nullopt;
    return get16(v.subspan(at));
}
[[nodiscard]] constexpr std::optional<std::uint32_t> tryGet32(std::span<const std::uint8_t> v,
                                                              std::size_t at) {
    if (at > v.size() || v.size() - at < 4)
        return std::nullopt;
    return get32(v.subspan(at));
}

inline void put16(std::vector<std::uint8_t>& v, std::uint16_t x) {
    v.push_back(static_cast<std::uint8_t>(x));
    v.push_back(static_cast<std::uint8_t>(x >> 8u));
}
inline void put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x));
    v.push_back(static_cast<std::uint8_t>(x >> 8u));
    v.push_back(static_cast<std::uint8_t>(x >> 16u));
    v.push_back(static_cast<std::uint8_t>(x >> 24u));
}
inline void put64(std::vector<std::uint8_t>& v, std::uint64_t x) {
    for (unsigned i = 0; i < 8u; ++i)
        v.push_back(static_cast<std::uint8_t>(x >> (8u * i)));
}
// Stamps in place, for headers whose fields are known only after the payload.
// The offset is the builder's own arithmetic — an editor invariant, hence a
// contract rather than a runtime refusal.
inline void set32(std::span<std::uint8_t> v, std::size_t off, std::uint32_t x)
    AOUI_PRE(off + 4 <= v.size()) {
    const std::array<std::uint8_t, 4> field{
        static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(x >> 8u),
        static_cast<std::uint8_t>(x >> 16u), static_cast<std::uint8_t>(x >> 24u)};
    std::ranges::copy(field, v.subspan(off, field.size()).begin());
}

} // namespace aoui::io::le
