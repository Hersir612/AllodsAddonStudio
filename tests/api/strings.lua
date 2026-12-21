-- case strings.identity default types/TypeWString functions/UserModsToWString functions/UserModsFromWString functions/CommonIsWString
local w = userMods.ToWString
local a, b = w("abc"), w("xyz")
assert(type(a) == "userdata" and apitype(a) == "WString")
assert(common.IsWString(a) and not common.IsWString("abc"))
assert(#a == 3 and #w("") == 0 and #w("Я") == 1)
assert(a == w("abc") and a ~= "abc" and a < b and b >= a)
assert(userMods.FromWString(a .. b) == "abcxyz")
assert("a" .. b == w("axyz") and a .. "b" == w("abcb"))
assert(not pcall(function() return a .. 2 end))
assert(not pcall(function() return a < "abc" end))

-- case strings.operations default functions/WStringIsEmpty functions/WStringToAbbr functions/WStringToLower functions/WStringToUpper
local w = userMods.ToWString
assert(w(""):IsEmpty() and not w(" "):IsEmpty())
assert(w("Long title with multiple words"):ToAbbr() == w("Ltwmw"))
assert(w("Астрал"):ToLower() == w("астрал"))
assert(w("Астрал"):ToUpper() == w("АСТРАЛ"))

-- case strings.compare default functions/WStringCompare functions/WStringIsContain
local w = userMods.ToWString
local a = w("Test string")
assert(a:Compare(w("test string")) < 0 and a:Compare(w("test string"), true) == 0)
assert(a:Compare(w("Abc")) > 0 and a:Compare(a) == 0)
assert(a:IsContain("est") and not a:IsContain(w("TEST")) and a:IsContain(w("TEST"), true))
for _,f in ipairs({a.Compare, a.IsContain}) do
    assert(f(a, {}) == nil and select("#", f(a, {})) == 1)
end

-- case strings.integer default functions/WStringToInt
local w = userMods.ToWString
assert(w("-19"):ToInt() == -19 and w("0"):ToInt() == 0)
assert(w("!"):ToInt() == nil and select("#", w("!"):ToInt()) == 1)

-- case strings.truncate default functions/WStringTruncate
local w = userMods.ToWString
local s = w("abcdefgh")
assert(s:Truncate(5) == w("ab...") and s:Truncate(5, nil) == w("ab..."))
assert(s:Truncate(8) == s and s:Truncate(5, 0) == w("abcde"))
assert(w(" A\t BCDE"):Truncate(6, 2) == w("A.."))
assert(w(" A\t BCDE"):Truncate(6, 2, false) == w(" A\t .."))

-- case values.types default functions/IsIndexableUdata functions/Apitype functions/CommonIsValuedText functions/CommonIsValuedObject
local v = common.CreateValuedText()
local obj = common.CreateValuedObject(v)
assert(apitype(v) == "ValuedText" and apitype(obj) == "ValuedObjectLua")
assert(common.IsValuedText(v) and not common.IsValuedText(obj))
assert(common.IsValuedObject(obj) and not common.IsValuedObject(v))
for _,x in ipairs({v, obj, userMods.ToWString("a"), 2, true, {}}) do
    assert(not isindexableudata(x), apitype(x))
end
assert(isindexableudata(mainForm))
for _,x in ipairs({1, true, {}, "a", function() end}) do
    assert(apitype(x) == type(x))
end

-- case common.compare default functions/CompareWString functions/CompareWStringEx functions/CommonIsSubstring functions/CommonIsSubstringEx functions/CommonIsEmptyWstring functions/CommonGetEmptyWstring functions/CommonGetShortString
local w = userMods.ToWString
assert(common.IsEmptyWString(common.GetEmptyWString()))
assert(not common.IsEmptyWString(w("foo")))
for _,compare in ipairs({common.CompareWString,common.CompareWStringEx}) do
    assert(compare(w("A"),w("Z")) == -1 and compare(w("Z"),w("A")) == 1)
    assert(compare(w("Z"),w("Z")) == 0 and compare(w("Z"),"Z") == -1)
    assert(compare({},false) == -1)
end
assert(common.CompareWString(w("Test"),w("test")) == -1)
assert(common.CompareWStringEx(w("Test"),w("test")) == 0)
assert(not common.IsSubstring(w("Text"),w("eXt")) and common.IsSubstringEx(w("Text"),w("eXt")))
assert(common.GetShortString(w("Long title")) == w("Lt"))
assert(common.GetShortString(w("")) == nil and select("#",common.GetShortString(w(""))) == 1)

-- case common.integer default functions/CommonFormatInt
local w = userMods.ToWString
assert(common.FormatInt(2,"%02d") == w("02"))
assert(common.FormatInt(10,"%+d") == w("+10"))
assert(common.FormatInt(-10,"%+d") == w("-10"))
assert(common.FormatInt(-1234567,"%d",",") == w("-1,234,567"))
assert(common.FormatInt(100000,"%dK5",",") == w("100K"))

-- case common.decimal default functions/CommonFormatFloat
local w = userMods.ToWString
assert(common.FormatFloat(1234.125,"%.2f",",") == w("1,234.12"))
assert(common.FormatFloat(1.15,"%.2f") == w("1.15"))
assert(common.FormatFloat(-1.159,"%.2f") == w("-1.15"))
assert(common.FormatFloat(12,"%.3f") == w("12.000"))
assert(common.FormatFloat(1.25,"%g") == w("1.25"))
assert(common.FormatFloat(12.3,"%f3") == w("12.3"))
assert(common.FormatFloat(123.75,"%<100?.2f:d") == w("124"))
assert(common.FormatFloat(-100000,"%f3K5",",") == w("-100K"))

-- case common.number default functions/CommonFormatNumber
local w = userMods.ToWString
for _,case in ipairs({{1234,".2A4","1.23K"},{1234,".2A5","1234"},{12345,"[3]A5","12.3K"},
    {0.123,"+.2","+0.12"},{-1.234,"+.2","-1.23"},{12.345,".2[3]","12.3"},
    {-123.45,".2[3]","-123"},{1.25,"+4,2","+0001,25"}}) do
    assert(common.FormatNumber(case[1],case[2]) == w(case[3]),case[3])
end

-- case strings.nested default functions/TextViewSetValuedText functions/TextViewGetValuedText functions/ValuedTextHasObjects functions/ValuedTextSetTextValues functions/UserModsFromValuedText
local label = mainForm:GetChildChecked("TextView", false)
local nested = {format='<html><rs class="red">nested<o id="42"/></rs></html>'}
local outer = common.CreateValuedText{format='<html><r name="x"/></html>', x=nested}
assert(outer:HasObjects())
label:SetValuedText(outer)
assert(userMods.FromValuedText(label:GetValuedText()) == userMods.FromValuedText(outer))
assert(label:GetValuedText():HasObjects())
label:SetVal("x", userMods.ToWString("plain"))
assert(not label:GetValuedText():HasObjects())
label:SetVal("x", common.CreateValuedText(nested))
assert(label:GetValuedText():HasObjects())
label:ClearValues()
assert(not label:GetValuedText():HasObjects())
local raw = common.CreateValuedText()
raw:SetPlainText(userMods.ToWString(" a  b "))
label:SetValuedText(raw)
assert(label:GetValuedText():ToWString() == raw:ToWString() and label:GetWString() == raw:ToWString())
assert(not common.CreateValuedText{format='<html><o name="item"/></html>'}:HasObjects())

-- case strings.budget default functions/CommonCreateValuedText functions/ValuedTextSetTextValues
local t = {}
for i=1,4096 do t[i] = true end
assert(common.CreateValuedText(t):IsEmpty())
t[4097] = true
assert(not pcall(common.CreateValuedText, t))
local shared = {}
for i=1,7 do shared = {a=shared, b=shared, c=shared, d=shared} end
local base = common.CreateValuedText{format='<html>stable</html>'}
assert(not pcall(base.SetTextValues, base, shared))
local big = {format='<html>'..string.rep('<r name="x"/>',256)..'</html>',
             x=userMods.ToWString(string.rep('a',8192))}
assert(not pcall(base.SetTextValues, base, big))
assert(base:ToWString() == userMods.ToWString('stable'))
