Global("Contacts", {seen = {}})
function Contacts.visit(member)
    for _, entry in ipairs(Contacts.seen) do
        if entry.id == member.uniqueId then
            entry.visits = entry.visits + 1
            return
        end
    end
    table.insert(Contacts.seen, {id = member.uniqueId, visits = 1})
end
function Contacts.pin(name)
    local settings = userMods.GetAvatarConfigSection("contacts") or {}
    settings.pinned = name
    userMods.SetAvatarConfigSection("contacts", settings)
end
