-- %NAME% — an Allods Addon Studio plugin.
--
-- This file must do nothing but return a table: it is read once, in a Lua state
-- with no editor API at all, so that a spec which tries to work fails loudly
-- instead of half-working. Everything the plugin does happens in `setup`.
--
-- The stubs beside this file teach lua-language-server what `aoui` is, so
-- completion and hover work with no further setup.
return {
    Id = "%NAME%",
    Name = "%NAME%",
    Version = "1.0.0",
    Description = "A new plugin.",

    -- Connected BEFORE setup runs, so nothing is missed. An unknown hook name
    -- is refused outright rather than silently never firing.
    hooks = {
        editor = {
            addonOpened = function(path)
                aoui.log("opened " .. path)
            end,
        },
    },

    setup = function()
        aoui.action.create("hello", {
            title = "%NAME%: say hello",
            onTrigger = function()
                aoui.log("hello from %NAME%")
            end,
        })
    end,
}
