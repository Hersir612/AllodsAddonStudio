# LuaJIT (vendored)

Upstream: https://github.com/LuaJIT/LuaJIT, branch `v2.1`,
commit `1ee778a4e37122d8ca7d5733c590a47dafd6b15c` (2026-08-19).
License: MIT (see `COPYRIGHT`).

Unmodified except for two vendoring conveniences:

* `doc/` and `etc/` are not copied (documentation and packaging metadata).
* `.relver` holds the upstream commit timestamp (`1787165859`). Upstream fills
  that file from `git` during a build; the vendored tree carries no `.git`, so
  pinning it keeps the reported rolling-release version stable and silences the
  build-time warning.

## Why LuaJIT and not Lua 5.1

The game runs a modified LuaJIT 2.1, and a large share of published addons ship
compiled rather than as source — Universe and UniverseMeter contain only
`.luac`. Those dumps are stock LuaJIT bytecode with a single changed byte:
`BCDUMP_VERSION` is `0xa1` instead of `2`, which is LuaJIT's documented
convention for a private format (see `src/lj_bcdump.h`). All 86 dumps of the
published addons load once that byte is rewritten in the caller's buffer, so
`src/emu/lua_vm.cpp` rewrites it there and never touches the files. Vanilla Lua
5.1 cannot read the dump format at all.

Client-era dumps carry version `1` (LuaJIT 2.0, no FR2 flag) and genuinely
cannot be loaded by 2.1; the loader refuses them by name instead of rewriting
their version byte.

## Building

Driven through LuaJIT's own Makefile from `CMakeLists.txt`: the tree is copied
into the build directory and built there, so this directory stays pristine. The
dumps set the FR2 flag, which requires a 64-bit (GC64) VM — the x64 default.
