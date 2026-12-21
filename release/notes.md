Редактор получил новое имя **Allods Addon Studio**. Команда запуска в Windows — `aas.exe`, в Linux — `./aas`. Старые команды продолжают работать.

- При первом запуске редактор переносит настройки, темы, плагины, макросы и автосохранения. Уже созданные файлы нового профиля сохраняются.
- В Windows можно обновить установленную версию через меню «Справка». Если основной сервер недоступен, редактор проверяет [зеркало на GitHub](https://github.com/Hersir612/AllodsAddonStudio/releases). Пакет с неверной подписью или версией отклоняется.
- Исправлен сбой при закрытии редактора во время проверки набора аддонов.
- Для Windows x64 доступны установщик, портативный ZIP и подписанный пакет обновления. Карта символов нужна только при разборе сбоев. Для Linux x64 распакуйте архив и запустите `./aas`. Требуется glibc 2.44 или новее.

[Руководство](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.49.0/docs/USER_GUIDE.md) · [English guide](https://github.com/Hersir612/AllodsAddonStudio/blob/v0.49.0/docs/USER_GUIDE.en.md)

### SHA-256

```text
64b7d22934aa770e2760c96aacb0f11908b7d265043796066830efd97a8501c6  AllodsAddonStudio-0.49.0-linux-x64.tar.gz
68bea35382e602b5565e1b4cd2716ee8ff3de63daff73c37f92255f8c4e72cd8  AllodsAddonStudio-0.49.0-win64.zip
28ae35352a46f3c6735398bebd82569852c0a72b907f13a116a9ced384a34fd8  AllodsAddonStudio-0.49.0-setup.exe
7e1d062c96caea31dd08f98a9d939b6ebd120ea46b53ae6db63443ac36d3edf7  AllodsAddonStudio-0.49.0-windows-x64.aouiupd
3caa980753bd428663bef0e31778f86758aa8afa51fc7b5696acaea14021f0da  AllodsAddonStudio-0.49.0-symbols.map.gz
```
