return {
    [0] = function()
        assert(not userMods.GetAvatarConfigSection("contacts"))
        userMods.SetAvatarConfigSection("contacts", {theme = "dark"})
        Contacts.visit(group.GetMembers()[2])
        Contacts.pin("Friend")
    end,
    [1] = function()
        Contacts.visit(group.GetMembers()[2])
        Contacts.visit(group.GetMembers()[1])
        assert(#Contacts.seen == 2 and Contacts.seen[1].visits == 2)
        assert(Contacts.seen[1].id ~= avatar.GetUniqueId())
        assert(Contacts.seen[2].id == avatar.GetUniqueId())
        local saved = userMods.GetAvatarConfigSection("contacts")
        assert(saved.pinned == "Friend" and saved.theme == "dark")
    end
}
