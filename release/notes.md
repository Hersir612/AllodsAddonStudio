- Менеджер зависимостей Forge в редакторе и CLI устанавливает библиотеки из публичных репозиториев. Можно посмотреть план, зафиксировать ревизии, восстановить пакеты из кеша и отменить последнюю операцию. При установке oUF-Allods v1.1.1 редактор автоматически подключает LibAce-Allods v2.2.3.
- Живое дерево виджетов, экспорт JSON, поиск, фильтр сообщений по аддону и просмотр данных событий.
- Исправлены лимиты контейнеров и загрузка скриптов SampleCommon по явной ссылке. Поддержано нажатие средней кнопки мыши.
- Добавлены проверки семи проектов Alfa-ao, включая исходный `TestTextContainer/test.lua` и 45 примеров `var_dump/UnitTest.lua`, а также автономные тесты менеджера зависимостей.
- Исправлена отрисовка смешанных строк `WidgetTextContainer`. Эмулятор сохраняет оформление `ValuedText`, применяет шаблон отдельно к каждой `WString` и учитывает размеры шрифта при расчёте высоты.
- Исправлен вызов `avatar.GetRegaliaList(0)`. Число 0 и `ENUM_PLAYER_REGALIA_TITLE` теперь возвращают один и тот же список титулов.
- В эмуляторе появились `table.isempty` и внутренние панели `WidgetTextContainer`. Через `__Border` → `__Content` можно узнать полную высоту текста с учётом переносов и интервалов.

Для Windows x64 доступны установщик, портативный ZIP и подписанный пакет обновления. Карта символов пригодится при разборе сбоев. Для Linux x64 распакуйте архив и запустите `./aas`. Требуется glibc 2.44 или новее.

[Руководство](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.0/docs/USER_GUIDE.md) · [English guide](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.0/docs/USER_GUIDE.en.md)

### SHA-256

```text
02f5a4f6a39c92491f783f553b4879405da037615dcf560e3df0272fb89c450b  AllodsAddonStudio-0.50.0-linux-x64.tar.gz
e696a8aacbb7173dba99bbebe7d167c2acc0b0d321b1b8276e2fc9210504c00d  AllodsAddonStudio-0.50.0-win64.zip
74c1fe752c169b467b9e26339ad2a590337b98304a6b3f1930a40fb371690d6d  AllodsAddonStudio-0.50.0-setup.exe
aead014182fe964d3702e2d2bde0a37a84c67ab31bc7be118f96e318320f7d99  AllodsAddonStudio-0.50.0-windows-x64.aouiupd
a69cc1fcff1362fc4d79b74213141fea39bf5be8c39e97772ead0c506eed3c3c  AllodsAddonStudio-0.50.0-symbols.map.gz
```
