-- case valued.empty default functions/CommonIsValidText functions/CommonIsEmptyValuedText functions/ValuedTextIsEmpty functions/ValuedTextSetPlainText functions/ValuedTextHasObjects
local w = userMods.ToWString
local vt = common.CreateValuedText()
vt:SetFormat("<html><h1/></html>")
assert(vt:IsEmpty() and common.IsEmptyValuedText(vt) and not common.IsValidText(vt))
assert(not common.IsValidText(w("")) and not common.IsValidText("raw") and common.IsValidText(w("x")))
assert(common.IsValidText(common.CreateValuedObject(vt, {})))
vt:SetPlainText(w("<o/> & <r/>"))
assert(vt:ToWString() == w("<o/> & <r/>") and not vt:HasObjects())
assert(common.IsValidText(vt) and not common.IsEmptyValuedText(vt))
vt:SetFormat("<html><o/></html>")
assert(vt:HasObjects())

-- case valued.table default types/TypeValuedText functions/CommonCreateValuedText functions/ValuedTextSetTextValues functions/ValuedTextCreateCopy functions/ValuedTextClearValues functions/ValuedTextToWString functions/ValuedTextSetVal functions/ValuedTextSetFormat
local w = userMods.ToWString
local base = common.CreateValuedText{format=w('<html><r name="x"/>:<r name="y"/></html>'), x=w("original"), y=7}
assert(base:ToWString() == w("original:7"))
local vt = common.CreateValuedText{format=base, x={format='<html><r name="n"/></html>', n=12}}
assert(vt:ToWString() == w("12:"))
vt:SetTextValues{format=false, x=false, y=2.5}
assert(vt:ToWString() == w("12:2.5"))
local copy = vt:CreateCopy()
copy:ClearValues()
assert(copy:ToWString() == w(":") and vt:ToWString() == w("12:2.5"))
copy:SetFormat('<html><r name="line"/></html>')
copy:SetVal(w("line"), vt)
assert(copy:ToWString() == vt:ToWString())
assert(common.CreateValuedText{format="<bad & data"}:ToWString() == w("<bad & data"))

-- case valued.html default functions/UserModsFromValuedText functions/ValuedTextSetClassVal functions/ValuedTextSetTagAttributes
local w, html = userMods.ToWString, userMods.FromValuedText
local vt = common.CreateValuedText{format='<html><rs name="color"><r name="x"/></rs></html>', color="red", x=w("a&b")}
assert(html(vt):find('class="red"', 1, true))
assert(html(vt):find('<r name="x">a&amp;b</r>', 1, true))
assert(html(vt) == html(vt, true) and not html(vt):find("\n") and html(vt, false):find("\n"))
vt:SetClassVal(w("color"), w("blue"))
vt:SetTagAttributes(true, w("x"), {[w("fontsize")]="15"})
assert(html(vt):find('class="blue"', 1, true) and html(vt):find('fontsize="15"', 1, true))
vt:SetTagAttributes(true, w("x"), {[w("fontsize")]=false})
assert(not html(vt):find("fontsize"))
assert(not pcall(vt.SetTagAttributes, vt, true, w("x"), {[w("color")]=true}))
assert(not pcall(vt.SetTagAttributes, vt, true, w("x"), {color="red"}))
assert(not pcall(vt.SetTagAttributes, vt, true, "x", {[w("color")]="red"}))

-- case valued.object default functions/ValuedObjectGetText functions/ValuedObjectGetImage functions/ValuedObjectGetId functions/ValuedObjectGetType functions/ValuedObjectGetShardName functions/ItemLibGetValuedObject
local w = userMods.ToWString
local id = containerLib.GetItem(ITEM_CONT_INVENTORY, 3)
local object = itemLib.GetValuedObject(id)
assert(object:GetType() == VAL_OBJ_TYPE_ITEM and object:GetId() == id)
assert(object:GetText() == itemLib.GetName(id) and apitype(object:GetImage()) == "TextureId")
assert(object:GetShardName() == nil)
local player = unit.GetPlayerValuedObject(w("Name"), w("Shard"), avatar.GetUniqueId())
assert(player:GetShardName() == w("Shard"))
local vt = common.CreateValuedText{format='<html><r name="item"/></html>', item=object}
assert(vt:ToWString() == object:GetText())
local custom = common.CreateValuedObject(vt, {x=42})
assert(custom:GetType() == VAL_OBJ_TYPE_TABLE and custom:GetId().x == 42)
assert(custom:GetText() == object:GetText())
