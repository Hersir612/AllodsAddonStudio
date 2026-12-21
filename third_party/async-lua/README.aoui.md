# lua-async-await

Source: https://github.com/ms-jpq/lua-async-await
License: **MIT** — see [LICENSE](LICENSE) (Copyright (c) 2020 whocares).

Taken from the Qt Creator 20 distribution (`src/plugins/lua/scripts/async.lua`), which
vendors it under its own MIT terms — the same route `third_party/inspect/inspect.lua`
came by. It is NOT Qt Company code and carries none of Qt Creator's GPL.

Eighty lines of thunk/CPS over `coroutine.yield`: `sync`, `wait`, `wait_all`, `wrap`.
Vendored rather than reimplemented because the shape is the one every Lua async binding
in the wild expects, and an editor's plugin author who has met it once should not have to
learn a second one.

## Local modifications

**One line.** Upstream targets Lua 5.4, where the unpacker is `table.unpack`; this
editor's Lua is LuaJIT, i.e. 5.1, where it is the global `unpack` and `table.unpack`
does not exist at all unless LuaJIT is built with its 5.2 compatibility flag. Added
`local unpack = table.unpack or unpack` at the top and used it in `pong`. Found by
running the thing, not by reading it: `a.sync(f)()` died with "attempt to call field
'unpack' (a nil value)" on the first try.

Otherwise the file is upstream's. The editor installs it as a registry module
(`aoui.async`) the way it installs `inspect.lua`, so a plugin reaches it without it ever
entering `_G`.
