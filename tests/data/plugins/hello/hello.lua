-- A plugin that is right in every way the scan can check.
return {
    Id = "hello",
    Name = "Hello",
    Version = "1.0.0",
    Description = "A fixture for --plugins-check.",
    setup = function()
        aoui.action.create("hello", {
            title = "Hello",
            onTrigger = function() aoui.log("hello") end,
        })
    end,
}
