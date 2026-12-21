В эмуляторе снова работают кнопки «Статус» и закрытия настроек ModernUI. Исправление распространяется на аддоны, которые проверяют `active` при обработке клика.

- При `ReactionOnUp=true` эмулятор отправляет одну реакцию при отпускании ЛКМ над той же кнопкой. Обработчик получает `active=true` и `count=0`, как в игровом клиенте.
- Исправлено значение `count` для одиночных кликов, в том числе при автоматической проверке кнопок.
- Добавлены [ReactionProbe](https://github.com/Hersir612/AllodsAddonStudio/tree/v0.50.1/examples/ReactionProbe) и [инструкция для проверки в игре](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.1/examples/ReactionProbe.md). Автотест проверяет нажатие, отпускание, перенос и отмену перетаскивания.

Для Windows x64 доступны установщик, портативный ZIP и подписанный пакет обновления. Карта символов пригодится при разборе сбоев. Для Linux x64 распакуйте архив и запустите `./aas`. Требуется glibc 2.44 или новее.

[Руководство](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.1/docs/USER_GUIDE.md) · [English guide](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.50.1/docs/USER_GUIDE.en.md)

### SHA-256

```text
d2792473ee33ada2351dfc231f37979565e77935807dfa9405c60d31859580bc  AllodsAddonStudio-0.50.1-linux-x64.tar.gz
ec987d2d17c784392bbb84ff27a9a70dc5e7c8f5436f3b6e01796abf2c7abab7  AllodsAddonStudio-0.50.1-win64.zip
2427f88f6185e74c9761c1c95a34533f99d083eb0af3132f091c3ea5a17c3756  AllodsAddonStudio-0.50.1-setup.exe
215f6001007b2f5b4d992431ef7d79b49e4c61f3f43881ddebf4e7bb1a3d74d6  AllodsAddonStudio-0.50.1-windows-x64.aouiupd
06f336939155a27f098c2158199484bedbd61c669537c2fb69f50245d16e547c  AllodsAddonStudio-0.50.1-symbols.map.gz
```
