return {
    [1] = function()
        assert(not avatar.GetTarget())
        local button = mainForm:GetChildChecked("THButton", false)
        assert(button:IsVisible())
        local group = assert(common.GetStateRelatedResourceGroup("Common"))
        local decal = group:GetResource("TargetSelect", ENUM_UIAliasResourceType_DecalTemplate)
        assert(apitype(decal) == "DecalObjectId")
        Higlight(avatar.GetId())
        ClearAllHighlight(avatar.GetId())
    end
}
