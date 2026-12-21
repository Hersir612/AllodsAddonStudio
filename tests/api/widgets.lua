-- case widget.tree default widgets/Widget widgets/Form widgets/Panel functions/WidgetGetName functions/WidgetSetName functions/WidgetGetId functions/WidgetGetParent functions/WidgetGetNamedChildren functions/WidgetGetChildChecked functions/WidgetGetChildUnchecked functions/WidgetGetAddonName functions/WidgetGetAddonType functions/WidgetGetDebugInfo
local p = mainForm:GetChildChecked("Panel", false)
assert(mainForm:GetParent() == nil and p:GetParent() == mainForm)
local id = p:GetId()
assert(type(id) == "number" and id ~= mainForm:GetId())
assert(type(p:GetAddonName()) == "string" and p:GetAddonName() == mainForm:GetAddonName())
assert(p:GetAddonType() == ENUM_ADDON_TYPE_USER and type(p:GetAddonType()) == "number")
p:SetName("Parent")
assert(p:GetName() == "Parent" and p:GetId() == id and p:GetDebugInfo():find("Parent", 1, true))
assert(mainForm:GetChildUnchecked("Panel", false) == nil)
assert(not pcall(mainForm.GetChildChecked, mainForm, "Panel", false))
local child = mainForm:GetChildChecked("Button", false)
p:AddChild(child)
assert(p:GetNamedChildren()[1] == child and child:GetParent() == p)
assert(mainForm:GetChildUnchecked("Button", false) == nil)
assert(mainForm:GetChildChecked("Button", true) == child)
assert(mainForm:GetChildUnchecked("Button", true) == child)
for _, widget in ipairs(mainForm:GetNamedChildren()) do assert(widget ~= child) end

-- case widget.lifetime default functions/WidgetCreateChildByDesc functions/WidgetGetWidgetDesc functions/WidgetAddChild functions/WidgetDestroyWidget functions/WidgetIsValid functions/FormGetFactoryCache widgets/FactoryCache
local p = mainForm:GetChildChecked("Panel", false)
local cache = mainForm:GetFactoryCache()
local desc = p:GetWidgetDesc()
assert(not pcall(mainForm.GetWidgetDesc, mainForm))
local copy = cache:CreateChildByDesc(desc)
assert(copy:GetId() ~= p:GetId() and copy:GetName() == p:GetName())
p:AddChild(copy)
assert(copy:GetParent() == p and copy:IsValid())
assert(not pcall(copy.AddChild, copy, mainForm))
assert(not pcall(mainForm.DestroyWidget, mainForm))
local child = copy:CreateChildByDesc(desc)
local id = child:GetId()
copy:DestroyWidget()
assert(not copy:IsValid() and not child:IsValid() and p:IsValid())
assert(p:CreateChildByDesc(desc):GetId() ~= id)

-- case widget.visibility default functions/WidgetShow functions/WidgetIsVisible functions/WidgetIsVisibleEx functions/WidgetEnable functions/WidgetIsEnabled functions/WidgetIsEnabledEx functions/WidgetIsContentLoaded
local p, b = mainForm:GetChildChecked("Panel", false), mainForm:GetChildChecked("Button", false)
p:AddChild(b)
assert(b:IsVisibleEx() and b:IsEnabledEx())
p:Show(false)
assert(b:IsVisible() and not b:IsVisibleEx() and p:IsContentLoaded())
p:Enable(false)
assert(b:IsEnabled() and not b:IsEnabledEx())
p:Show(true)
assert(b:IsVisibleEx() and not b:IsEnabledEx())
p:Enable(true)
assert(b:IsEnabledEx())

-- case widget.input default functions/WidgetSetFocus functions/WidgetIsFocused functions/WidgetSetPickChildrenOnly functions/WidgetGetPickChildrenOnly functions/WidgetSetPriority functions/WidgetGetPriority functions/WidgetSetTabOrder functions/WidgetGetTabOrder functions/WidgetSetTransparentInput functions/WidgetGetTransparentInput functions/WidgetSetClipContent functions/WidgetIsClipContent
local a, b = mainForm:GetChildChecked("EditLine", false), mainForm:GetChildChecked("EditBox", false)
a:SetFocus(true)
assert(a:IsFocused() and not b:IsFocused())
b:SetFocus(true)
assert(not a:IsFocused() and b:IsFocused())
b:SetFocus(false)
assert(not b:IsFocused())
a:SetTabOrder(5)
a:SetPriority(11)
assert(a:GetTabOrder() == 5 and a:GetPriority() == 11)
for _, flag in ipairs{true, false} do
    a:SetPickChildrenOnly(flag)
    a:SetTransparentInput(flag)
    a:SetClipContent(flag)
    assert(a:GetPickChildrenOnly() == flag and a:GetTransparentInput() == flag and a:IsClipContent() == flag)
end

-- case widget.placement default widgets/PlacementLua widgets/PlacementXY functions/WidgetSetPlacementPlain functions/WidgetGetPlacementPlain functions/WidgetSetSmartPlacementPlain functions/WidgetGetSmartPlacementPlain functions/WidgetReposition functions/WidgetGetRealRect functions/WidgetGetActiveChildrenRects
local p, b = mainForm:GetChildChecked("Panel", false), mainForm:GetChildChecked("Button", false)
p:AddChild(b)
p:SetPlacementPlain{posX=11, posY=12, sizeX=100, sizeY=90}
p:SetPlacementPlain{sizeX=80}
local plain = p:GetPlacementPlain()
assert(plain.posX == 11 and plain.posY == 12 and plain.sizeX == 80 and plain.sizeY == 90)
local smart = p:SetSmartPlacementPlain{sizeY=70}
assert(smart.sizeY == 70 and p:GetSmartPlacementPlain().sizeX == 80)
b:SetPlacementPlain({posX=3, posY=4, sizeX=15, sizeY=10}, true)
b:Reposition(true)
local r = b:GetRealRect()
assert(r.x2 - r.x1 == r.x and r.y2 - r.y1 == r.y and r.x > 0 and r.y > 0)
local rects = p:GetActiveChildrenRects(ENUM_ADDON_TYPE_PROTECTED)
assert(#rects == 1 and rects[1].x1 == r.x1 and rects[1].y2 == r.y2)
assert(#p:GetActiveChildrenRects(p:GetAddonType()) == 0)
b:Show(false)
assert(#p:GetActiveChildrenRects(ENUM_ADDON_TYPE_PROTECTED) == 0)

-- case widget.layers default functions/WidgetHasBackground functions/WidgetHasForeground functions/WidgetGetBackgroundTexture functions/WidgetGetForegroundTexture functions/WidgetSetFade functions/WidgetGetFade
local p = mainForm:GetChildChecked("Panel", false)
assert(not p:HasBackground() and not p:HasForeground())
assert(p:GetBackgroundTexture() == nil and p:GetForegroundTexture() == nil)
local b = mainForm:GetChildChecked("Button", false)
p:AddChild(b)
b:SetFade(0.75)
p:SetFade(0.25)
assert(p:GetFade() == 0.25 and b:GetFade() == 0.75)

-- case widget.dnd default functions/WidgetDNDRegister functions/WidgetDNDRegisterGeneric functions/WidgetDNDEnable functions/WidgetDNDUnregister functions/WidgetDNDGetState enums/WidgetDNDState
local p = mainForm:GetChildChecked("Panel", false)
assert(p:DNDGetState() == DND_STATE_NOT_REGISTERED)
p:DNDRegister(11, true)
assert(p:DNDGetState() == DND_STATE_READY)
p:DNDEnable(false)
assert(p:DNDGetState() ~= DND_STATE_NOT_REGISTERED)
p:DNDEnable(true)
assert(p:DNDGetState() == DND_STATE_READY)
p:DNDUnregister()
assert(p:DNDGetState() == DND_STATE_NOT_REGISTERED)
local first = p:DNDRegisterGeneric(false)
p:DNDUnregister()
assert(type(first) == "number" and first ~= p:DNDRegisterGeneric(false))

-- case widget.slider default widgets/DiscreteSlider functions/DiscreteSliderGetStepsCount functions/DiscreteSliderSetStepsCount functions/DiscreteSliderGetPos functions/DiscreteSliderSetPos
local s = mainForm:GetChildChecked("DiscreteSlider", false)
s:SetStepsCount(10)
s:SetPos(4)
assert(s:GetStepsCount() == 10 and s:GetPos() == 4)
s:SetPos(0)
assert(s:GetPos() == 0)

-- case widget.line default widgets/EditLine widgets/EditBase functions/EditLineSetMaxSize functions/EditLineSetText functions/EditLineGetText functions/EditLineGetString functions/EditLineSetCursorPos functions/EditLineGetCursorPos functions/EditLineGetPosObjectCount functions/EditLineInsertTextAtCursorPos functions/EditLineDeleteCharAtCursorPos functions/EditLineBackspaceCharAtCursorPos functions/EditLineSetGlobalClasses functions/EditLineSetSelectionClass functions/EditLineGetInitialSelectionClass functions/EditLineGetInitialGlobalClass
local line, w = mainForm:GetChildChecked("EditLine", false), userMods.ToWString
line:SetMaxSize(20)
assert(line:GetMaxSize() == 20)
line:SetText(w("acd"))
line:SetCursorPos(1)
line:InsertTextAtCursorPos(w("b"))
assert(line:GetString() == "abcd" and line:GetPosObjectCount() == 4 and line:GetCursorPos() == 2)
line:DeleteCharAtCursorPos()
assert(line:GetText() == w("abd") and line:GetCursorPos() == 2)
line:BackspaceCharAtCursorPos()
assert(line:GetText() == w("ad") and line:GetCursorPos() == 1)
line:SetCursorPos(0)
line:BackspaceCharAtCursorPos()
assert(line:GetString() == "ad")
local a, b = line:GetInitialGlobalClass(), line:GetInitialSelectionClass()
line:SetGlobalClasses{"Red", w("Big")}
line:SetSelectionClass(w("Selected"))
assert(line:GetInitialGlobalClass() == a and line:GetInitialSelectionClass() == b)

-- case widget.box default widgets/EditBox functions/EditBoxSetMaxSize functions/EditBoxShowScrollbar functions/EditBoxIsOverflow
local box = mainForm:GetChildChecked("EditBox", false)
box:SetMaxSize(100)
assert(box:GetMaxSize() == 100 and not box:IsOverflow())
box:ShowScrollbar(true)
box:ShowScrollbar(false)
assert(not box:IsOverflow())

-- case widget.style default widgets/TextStyle functions/TextViewGetTextStyle functions/TextViewSetTextStyle functions/ButtonGetTextStyle functions/ButtonSetTextStyle
for _, name in ipairs{"Button", "TextView"} do
    local v = mainForm:GetChildChecked(name, false)
    local original = v:GetTextStyle()
    assert(type(original.Align) == "number" and type(original.blendEffect) == "number")
    v:SetTextStyle{multiline=true, lineSpacing=1.5, wrapText=true, ellipsis=false}
    v:SetTextStyle{ellipsis=true}
    local style = v:GetTextStyle()
    assert(style.Align == original.Align and style.lineSpacing == 1.5)
    assert(style.multiline and style.wrapText and style.ellipsis)
    assert(not pcall(v.SetTextStyle, v, {multiline="x"}))
end

-- case widget.caption default widgets/Button widgets/TextView functions/ButtonSetTextValues functions/ButtonSetVal functions/ButtonSetClassVal functions/ButtonSetTextAttributes functions/ButtonGetValuedText functions/ButtonGetWString functions/ButtonClearValues functions/TextViewSetTextValues functions/TextViewSetVal functions/TextViewSetClassVal functions/TextViewSetTextAttributes functions/TextViewGetValuedText functions/TextViewGetWString functions/TextViewClearValues
local w = userMods.ToWString
for _, name in ipairs{"Button", "TextView"} do
    local v = mainForm:GetChildChecked(name, false)
    v:SetTextValues{format='<html><rs name="style"><r name="a"/></rs>!</html>', a=w("first")}
    assert(v:GetValuedText():ToWString() == w("first!"))
    v:SetVal("a", w("next"))
    assert(v:GetWString() == w("next!"))
    v:SetClassVal(w("style"), w("blue"))
    v:SetTextAttributes(true, w("a"), {[w("fontsize")]="15"})
    local html = userMods.FromValuedText(v:GetValuedText())
    assert(html:find('class="blue"', 1, true) and html:find('fontsize="15"', 1, true))
    v:ClearValues()
    assert(v:GetValuedText():ToWString() == w("!"))
end

-- case widget.text default functions/TextViewSetFormat functions/TextViewGetDefaultTag functions/TextViewSetValuedText functions/TextViewGetTextRect
local v, w = mainForm:GetChildChecked("TextView", false), userMods.ToWString
v:SetFormat('<html>old</html>')
assert(v:GetWString() == w("old"))
local vt = common.CreateValuedText{format='<html><r name="x"/></html>', x=w("copied")}
v:SetValuedText(vt)
vt:ClearValues()
assert(v:GetWString() == w("copied"))
local x,y,width,height = v:GetTextRect()
assert(type(x) == "number" and type(y) == "number" and type(width) == "number" and type(height) == "number")
assert(v:GetDefaultTag() == w(""))

-- case widget.variant default functions/ButtonGetVariant functions/ButtonGetVariantCount functions/ButtonSetVariant
local b = mainForm:GetChildChecked("Button", false)
local count, current = b:GetVariantCount(), b:GetVariant()
assert(type(current) == "number" and count >= 0)
assert(not pcall(b.SetVariant, b, count))
assert(b:GetVariant() == current)

-- case widget.rows default widgets/ScrollableContainer functions/ScrollableContainerAt functions/ScrollableContainerGetElementCount functions/ScrollableContainerGetElementLimit functions/ScrollableContainerPushFront functions/ScrollableContainerPushBack functions/ScrollableContainerInsert functions/ScrollableContainerIsContain functions/ScrollableContainerMoveElement functions/ScrollableContainerSwapElements functions/ScrollableContainerRemove functions/ScrollableContainerRemoveAt functions/ScrollableContainerRemoveItems functions/ScrollableContainerPopBack functions/ScrollableContainerPopFront
local c = mainForm:GetChildChecked("ScrollableContainer", false)
local a, b, d = mainForm:GetChildChecked("Panel", false), mainForm:GetChildChecked("Button", false), mainForm:GetChildChecked("TextView", false)
assert(c:GetElementLimit() == 0 and c:GetElementCount() == 0 and c:At(1) == nil)
assert(not pcall(c.PushBack, c, mainForm))
c:PushBack(b)
c:PushFront(a)
c:Insert(2, d)
assert(c:GetElementCount() == 3 and c:At(1) == a and c:At(2) == d and c:At(3) == b)
assert(c:IsContain(b) and not pcall(c.PushBack, c, b))
c:MoveElement(1, 3)
assert(c:At(1) == d and c:At(2) == b and c:At(3) == a)
c:SwapElements(1, 3)
assert(c:RemoveAt(2) == b and not c:IsContain(b) and b:GetParent() == mainForm)
assert(c:PopBack() == d and c:PopFront() == a and c:PopFront() == nil)
c:PushBack(a)
c:PushBack(b)
c:Remove(a)
assert(not c:IsContain(a) and not pcall(c.Remove, c, a) and c:At(1) == b)
c:RemoveItems()
assert(c:GetElementCount() == 0 and b:IsValid())

-- case widget.scroll default functions/ScrollableContainerGetContainerOffset functions/ScrollableContainerSetContainerOffset functions/ScrollableContainerGetMaxContainerOffset functions/ScrollableContainerEnsureVisible functions/ScrollableContainerForceReposition functions/ScrollableContainerIsSliderMax functions/ScrollableContainerIsSliderMin functions/TextContainerGetContainerOffset functions/TextContainerSetContainerOffset functions/TextContainerGetMaxContainerOffset functions/TextContainerForceReposition functions/TextContainerIsSliderMax functions/TextContainerIsSliderMin
for _, name in ipairs{"ScrollableContainer", "TextContainer"} do
    local c = mainForm:GetChildChecked(name, false)
    c:SetPlacementPlain{sizeX=200, sizeY=200}
    c:SetContainerOffset(0)
    c:ForceReposition()
    assert(c:GetContainerOffset() == 0 and c:GetMaxContainerOffset() == 0)
    assert(c:IsSliderMin() and c:IsSliderMax())
end
local c, p = mainForm:GetChildChecked("ScrollableContainer", false), mainForm:GetChildChecked("Panel", false)
p:SetPlacementPlain{sizeX=20, sizeY=20}
c:PushBack(p)
c:EnsureVisible(p)
assert(c:GetContainerOffset() == 0)

-- case widget.lines default widgets/TextContainer functions/TextContainerPushFrontText functions/TextContainerPushBackText functions/TextContainerPushFrontRawText functions/TextContainerPushBackRawText functions/TextContainerPushFrontValuedText functions/TextContainerPushBackValuedText functions/TextContainerInsertText functions/TextContainerGetElementCount functions/TextContainerGetElementLimit functions/TextContainerPopBack functions/TextContainerPopFront functions/TextContainerRemoveAt functions/TextContainerRemoveItems
local c, w = mainForm:GetChildChecked("TextContainer", false), userMods.ToWString
local vt = common.CreateValuedText{format='<html>line</html>'}
assert(c:GetElementLimit() >= 0 and c:GetElementCount() == 0)
c:PushFrontText(w("a"))
c:PushBackText(vt)
c:PushBackRawText(w("b"))
c:PushFrontRawText(w("c"))
c:PushFrontValuedText(vt)
c:PushBackValuedText(vt)
c:InsertText(2, w("d"))
assert(c:GetElementCount() == 7)
c:PopBack()
c:PopFront()
c:RemoveAt(2)
assert(c:GetElementCount() == 4)
c:RemoveItems()
assert(c:GetElementCount() == 0)

-- case widget.projection default functions/ObjectSetControl3DForProjected functions/Control3DAddWidget3D functions/Control3DIsAddedAsWidget3D functions/Control3DRemoveWidget3D functions/Control3DRemoveAllWidget3D functions/Control3DSetWidget3DVisibleUnattached
local c, p = mainForm:GetChildChecked("Control3D", false), mainForm:GetChildChecked("Panel", false)
assert(not pcall(object.SetControl3DForProjected, p))
object.SetControl3DForProjected(c)
local function add(widget)
    c:AddWidget3D(widget, {sizeX=1, sizeY=1}, object.GetPos(avatar.GetId()), true, false, 100, WIDGET_3D_BIND_POINT_HIGH, 0.5, 1.5)
end
assert(not c:IsAddedAsWidget3D(p))
add(p)
assert(c:IsAddedAsWidget3D(p) and not pcall(add, mainForm))
c:SetWidget3DVisibleUnattached(p, false)
c:RemoveWidget3D(p)
assert(not c:IsAddedAsWidget3D(p))
assert(not pcall(c.SetWidget3DVisibleUnattached, c, p, true))
local b = mainForm:GetChildChecked("Button", false)
add(p)
add(b)
c:RemoveAllWidget3D()
assert(not c:IsAddedAsWidget3D(p) and not c:IsAddedAsWidget3D(b))

-- case widget.effects default widgets/sEffectsTypes widgets/sEffectsPlayEffectTemplate widgets/sEffectsFinishEffectTemplate functions/WidgetHasActiveEffects functions/WidgetPlayFadeEffect functions/WidgetFinishFadeEffect functions/WidgetPlayMoveEffect functions/WidgetFinishMoveEffect functions/WidgetPlayResizeEffect functions/WidgetFinishResizeEffect
local p = mainForm:GetChildChecked("Panel", false)
assert(not p:HasActiveEffects())
p:PlayFadeEffect(1, 0.5, 500)
assert(p:HasActiveEffects(ET_FADE) and not p:HasActiveEffects(ET_MOVE))
p:PlayMoveEffect(nil, {posX=11}, 400)
p:PlayResizeEffect(nil, {sizeX=75}, 300)
assert(p:HasActiveEffects(ET_MOVE) and p:HasActiveEffects(ET_RESIZE))
p:FinishFadeEffect(true)
assert(p:GetFade() == 0.5 and p:HasActiveEffects(nil) and not p:HasActiveEffects(ET_FADE))
p:FinishMoveEffect(true)
assert(p:GetPlacementPlain().posX == 11 and p:HasActiveEffects(ET_RESIZE))
p:FinishResizeEffect(true)
assert(p:GetPlacementPlain().sizeX == 75 and not p:HasActiveEffects())

-- case widget.rotation default functions/WidgetGetRotation functions/WidgetRotate functions/WidgetRotateWithChildren functions/WidgetPlayRotationEffect functions/WidgetPlayRotationWithChildrenEffect functions/WidgetFinishRotationEffect functions/WidgetPlayRotationEffectSequence functions/WidgetPlayRotationWithChildrenEffectSequence
local p = mainForm:GetChildChecked("Panel", false)
p:Rotate(0.25)
assert(p:GetRotation() == 0.25)
p:RotateWithChildren(0.5)
assert(p:GetRotation() == 0.5)
p:PlayRotationEffect(nil, 1, 500)
assert(p:HasActiveEffects(ET_TEXTURE_ROTATION))
p:FinishRotationEffect(true)
assert(p:GetRotation() == 1)
p:PlayRotationWithChildrenEffect(nil, 1.5, 500)
p:FinishRotationEffect(true)
assert(p:GetRotation() == 1.5)
p:PlayRotationEffectSequence{{1, 2, 200}}
p:FinishRotationEffect(true)
assert(p:GetRotation() == 2)
p:PlayRotationWithChildrenEffectSequence{{2, 0, 100}}
p:FinishRotationEffect(true)
assert(p:GetRotation() == 0)

-- case widget.scale default functions/TextViewGetTextScale functions/TextViewSetTextScale functions/TextViewPlayTextScaleEffect functions/TextViewFinishTextScaleEffect functions/TextViewPlayTextScaleEffectSequence
local t = mainForm:GetChildChecked("TextView", false)
t:SetTextScale(1.5)
assert(t:GetTextScale() == 1.5)
t:PlayTextScaleEffect(nil, 2, 500)
assert(t:HasActiveEffects(ET_TEXT_SCALE))
t:FinishTextScaleEffect(true)
assert(t:GetTextScale() == 2 and not t:HasActiveEffects())
t:PlayTextScaleEffectSequence{{2, 1.5, 50}, {1.5, 1, 50}}
t:FinishTextScaleEffect(true)
assert(t:GetTextScale() == 1)

-- case widget.sequence default widgets/sEffectsPlayEffectSequenceTemplate functions/WidgetPlayMoveEffectSequence functions/WidgetPlayResizeEffectSequence functions/WidgetPlayFadeEffectSequence functions/WidgetPlayEffectSequencePack functions/WidgetFinishAllEffects
local p = mainForm:GetChildChecked("Panel", false)
p:PlayMoveEffectSequence{{nil, {posX=12}, 300}}
p:PlayResizeEffectSequence{{nil, {sizeY=56}, 300}}
p:PlayFadeEffectSequence{{1, 0, 500}, {0, 0.5, 500}}
p:FinishAllEffects(true)
local pos = p:GetPlacementPlain()
assert(not p:HasActiveEffects() and pos.posX == 12 and pos.sizeY == 56 and p:GetFade() == 0.5)
p:PlayEffectSequencePack{[ET_FADE]={{0.5, 1, 250}}, [ET_MOVE]={{nil, {posX=19}, 250}}}
p:FinishAllEffects(true)
assert(p:GetFade() == 1 and p:GetPlacementPlain().posX == 19)

-- case widget.remaining default+step functions/WidgetGetActiveEffectRemainingMs functions/WidgetPlayFadeEffectSequence
local p = mainForm:GetChildChecked("Panel", false)
p:PlayFadeEffectSequence{{1, 0, 100}, {0, 1, 400}}
p:PlayMoveEffect(nil, {posX=11}, 300)
assert(p:GetActiveEffectRemainingMs(ET_FADE) == 100)
assert(p:GetActiveEffectRemainingMs(ET_MOVE) == 300)
assert(p:GetActiveEffectRemainingMs(ET_RESIZE) == 0)
p:FinishMoveEffect(true)
assert(p:GetActiveEffectRemainingMs(ET_MOVE) == 0)
Global("AouiAfterStep", function()
    assert(p:GetActiveEffectRemainingMs(ET_FADE) == 99)
end)

-- case widget.show-notifications default functions/WidgetSetOnShowNotification events/WidgetShowChanged
local parent = mainForm:GetChildChecked("Panel", false)
local child = mainForm:GetChildChecked("Button", false)
parent:AddChild(child)
local seen = {}
common.RegisterEventHandler(function(p)
    assert(p.widget == child and p.addonName == child:GetAddonName())
    seen[#seen + 1] = p.widget:IsVisibleEx()
end, "EVENT_WIDGET_SHOW_CHANGED")
child:SetOnShowNotification(true)
child:SetOnShowNotification(true)
child:SetOnShowNotification(false)
parent:Show(false)
assert(#seen == 1 and seen[1] == false)
child:Show(false)
child:Show(true)
assert(#seen == 1)
parent:Show(true)
parent:Show(true)
assert(#seen == 2 and seen[2] == true)
child:Show(false)
assert(#seen == 3 and seen[3] == false)
child:SetOnShowNotification(false)
child:Show(true)
assert(#seen == 3)

-- case widget.core default widgets/ControlDescription types/CoreScriptWidgetCore functions/FormGetWidgetCoreTree functions/FormCreateWidgetByDesc
local panel = mainForm:GetChildChecked("Panel", false)
local cache = {}
local function index(t, key) return getmetatable(t)[key] end
local tree = mainForm:GetWidgetCoreTree(index, cache)
assert(tree.widget == mainForm and tree.id == mainForm:GetInstanceId())
assert(tree.wtPanel.widget == panel and tree.wtPanel.id == panel:GetInstanceId())
assert(cache[tree.id] == tree and cache[panel:GetInstanceId()] == tree.wtPanel)
assert(mainForm.GetWidgetCoreTree(panel, index, cache) == tree.wtPanel)
local copy = mainForm:CreateWidgetByDesc(panel:GetWidgetDesc())
assert(copy:GetParent() == mainForm and copy:GetInstanceId() ~= panel:GetInstanceId())
copy:SetName("NewPanel")
assert(mainForm:GetWidgetCoreTree(index, cache) == tree and not tree.wtNewPanel)
local fresh = mainForm:GetWidgetCoreTree(index, {})
assert(fresh.wtNewPanel.widget == copy)
