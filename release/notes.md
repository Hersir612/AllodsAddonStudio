Эмулятор в редакторе и CLI теперь обнаруживает две ошибки, из-за которых ModernDamageMeter прерывал работу в игровом клиенте.

- `SetBackgroundColor` требует собственного или унаследованного `BackLayer`. Прозрачный фон подходит. Слои состояний кнопки его не заменяют.
- `GetTexture` сообщает об отсутствующем ключе. Перед чтением необязательной текстуры используйте `HasTexture`.
- Если при запуске аддона ошибку вызывает метод API в другом скрипте аддона, отчёт показывает файл и строку вызова. Обновлены встроенный справочник и подсказки Lua.

Для Windows x64 доступны установщик, портативный ZIP и подписанный пакет обновления. Карта символов пригодится при разборе сбоев. Для Linux x64 распакуйте архив и запустите `./aas`. Требуется glibc 2.44 или новее.

[Руководство](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.2/docs/USER_GUIDE.md) · [English guide](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.2/docs/USER_GUIDE.en.md)

### SHA-256

```text
ab406db72ad02b1467b4020426f3f42da46ef2cac269024326855f0545c6d39c  AllodsAddonStudio-0.50.2-linux-x64.tar.gz
56e450570f4bea3c706118159a97658228877653c438176c707f92676559a895  AllodsAddonStudio-0.50.2-win64.zip
2fb7ee00aa0c1370f77f30c381aa7cee72c69de165c9ecb92558bc797d5ac17f  AllodsAddonStudio-0.50.2-setup.exe
95bd00a08f410b0c87aa9219e069bb7c086a76baf29c681e22e7995472e5aecc  AllodsAddonStudio-0.50.2-windows-x64.aouiupd
e1739ea97354d7b1b3e6790350f94b0846f356216e1c11e85525e9c71ebaeb9e  AllodsAddonStudio-0.50.2-symbols.map.gz
```
