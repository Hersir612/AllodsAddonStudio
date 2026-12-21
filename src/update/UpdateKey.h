#pragma once

#include <array>

// Ed25519 public key (raw 32 bytes) that update packages are verified against --
// the trust anchor baked into the binary. The matching private key is never in
// the repo (generated with `--gen-update-key`, stored under ~/.config/aoui-signing).
// Regenerate both together if the key is ever rotated.
namespace aoui::update {

inline constexpr std::array<unsigned char, 32> kUpdatePublicKey = {
    0x1f, 0xff, 0x76, 0x94, 0x21, 0x33, 0xa8, 0x23,
    0x3f, 0x8d, 0xcd, 0x30, 0xd3, 0x3e, 0x42, 0x79,
    0xcb, 0xd8, 0xa0, 0x1e, 0xeb, 0x25, 0x2a, 0x79,
    0x5f, 0x3c, 0x51, 0x4f, 0x74, 0xd6, 0x05, 0xf1
};

} // namespace aoui::update
