-- Обходчик стокового интерфейса живого клиента.
--
-- Ставится как обычный аддон (см. README.md рядом), один раз обходит формы
-- стоковых аддонов и пишет в лог клиента по строке на именованный виджет:
--
--     AOUIWALK<TAB>путь/до/виджета<TAB>класс
--
-- где класс -- то, что отвечает apitype() (PanelSafe, ButtonSafe, ...).
-- Дамп потом скармливается scripts/build-stock-interface.py четвёртым
-- аргументом: пути становятся деревом карты, классы -- её второй колонкой.
--
-- Обход НЕ трогает клиент: только GetNamedChildren и apitype, ни одного
-- Set*, ни одной реакции. Запускать стоит, открыв побольше окон (сумку,
-- лист персонажа, карту): форма, которой нет на экране, детей не покажет --
-- это то самое ограничение, из-за которого прошлый обход захватил 136 форм
-- из 179.

local MARK = "AOUIWALK"
local walked = 0

local function walk(widget, path)
	if not widget or not widget.IsValid or not widget:IsValid() then return end
	LogInfo(MARK .. "\t" .. path .. "\t" .. tostring(apitype(widget)))
	walked = walked + 1
	if not widget.GetNamedChildren then return end
	for _, child in ipairs(widget:GetNamedChildren()) do
		local name = userMods.FromWString(child:GetName())
		if name and name ~= "" then
			walk(child, path .. "/" .. name)
		end
	end
end

local function walkEverything()
	-- Реестр спрашивается у клиента, а не носится с собой: список аддонов --
	-- его, и обход чужого списка молча пропускал бы новые.
	local names = common.GetStateManagedAddons() or {}
	table.insert(names, "Main")
	for _, name in ipairs(names) do
		local form = common.GetAddonMainForm(name)
		if form and form ~= false then
			-- Путь начинается с ИМЕНИ ФОРМЫ, как в прошлой карте: у всех,
			-- кроме Main, оно совпадает с именем аддона.
			walk(form, userMods.FromWString(form:GetName()))
		end
	end
	LogInfo(MARK .. "-DONE\t" .. tostring(walked) .. " widget(s)")
end

-- Через пару секунд после загрузки, когда прелюдия клиента дорисовала формы.
common.DelayedCall(3000, walkEverything)
