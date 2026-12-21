# Третьесторонние компоненты и лицензирование

Собственный код Allods Addon Studio распространяется под лицензией **MIT** (см. [LICENSE](../LICENSE)).
Проект вендорит перечисленные ниже компоненты; их лицензии сохранены в соответствующих каталогах.

## Итоговая лицензия бинарных сборок

Начиная с версий, включающих код из `third_party/qtcreator/`, распространяемые **бинарные сборки**
(инсталлятор, zip, tar.gz, `.aouiupd`) как единое произведение подпадают под условия
**GPL-3.0-only WITH Qt-GPL-exception-1.0** — это следствие включения кода Qt Creator.
Исходный код проекта при этом остаётся доступен: собственные файлы — под MIT,
вендоренные — под их собственными лицензиями. Комбинация корректна, поскольку MIT
совместима с GPLv3.

## Реестр компонентов

| Компонент | Каталог | Лицензия | Назначение |
| --- | --- | --- | --- |
| Qt Creator (фрагменты) | `third_party/qtcreator/` | **GPL-3.0-only WITH Qt-GPL-exception-1.0** | FuzzyMatcher (нечёткий поиск локатора), HighlightScrollBarController (метки на скроллбаре) |
| KSyntaxHighlighting 6.22 | `third_party/syntax-highlighting/` | MIT | лексическая подсветка Lua, фолдинг, цветовые темы редактора скриптов (см. `README.aoui.md` там же) |
| LuaJIT 2.1 | `third_party/luajit/` | MIT | Lua-машина эмулятора аддонов; именно LuaJIT, а не ванильный Lua 5.1, потому что аддоны распространяются в виде дампов байткода LuaJIT |
| inspect.lua (Enrique García Cota) | `third_party/inspect/` | MIT | печать таблиц в консоли эмулятора с сортированными ключами (взято из поставки Qt Creator 20, `src/plugins/lua/scripts/`); живёт в реестре VM под `aoui.inspect`, аддону не видно |
| lua-async-await (ms-jpq) | `third_party/async-lua/` | MIT | корутинный `a.wait(...)` для плагинов редактора (тем же путём из поставки Qt Creator 20; кода Qt Company в нём нет); живёт в реестре VM под `aoui.async` |
| Qt Advanced Docking System | `third_party/Qt-Advanced-Docking-System/` | LGPL-2.1 | докинг-система главного окна |
| libvorbis 1.3.7 | `third_party/audio/libvorbis/` | BSD-3-Clause | кодек Vorbis для звуковых банков |
| libogg 1.3.6 | `third_party/audio/libogg/` | BSD-3-Clause | контейнер Ogg |
| dr_wav / dr_flac | `third_party/audio/` | MIT-0 / public domain | декодеры WAV/FLAC |
| minimp3 | `third_party/audio/` | CC0 | декодер MP3 |
| stb_vorbis | `third_party/audio/` | MIT / public domain | декодер Ogg Vorbis |
| shine | `third_party/audio/shine/` | LGPL-2.1 | кодер MP3 |
| FMOD setup headers | `third_party/fsb5_headers/` | см. каталог | таблица Vorbis-заголовков FMOD |
| Game.(WidgetCss).xdb (оригинальный AOUIEditor, Ootsutsuki22) | `resources/styles/` | MIT | таблица стилей самой игры (`header`, `tip_red`, `Neutral`…) — файл из `Docs/` оригинального редактора, без изменений; под ней рисуется текст любого аддона |
| Qt 6 | системная | LGPL-3.0 | GUI-фреймворк |

При добавлении нового вендоренного кода: сохраняй родные заголовки авторских прав и SPDX,
добавляй строку в таблицу выше и, для кода Qt Creator, в `third_party/qtcreator/README.md`.

## Отклонения от апстримных умолчаний в вендоренном коде

| Компонент | Отклонение | Когда включено | Почему |
| --- | --- | --- | --- |
| LuaJIT 2.1 | `-DLUAJIT_SECURITY_PRNG=0` через `XCFLAGS` | **только** при `-DAOUI_DETERMINISTIC_LUA=ON`; в поставляемых сборках выключено | Апстримное умолчание сеет PRNG из ОС на каждый процесс, а от него зависит сид строкового хеша (`lj_str.c`, `lj_str_init`) — значит `pairs()` по строковым ключам обходится в разном порядке, и прогон аддона не повторяется между процессами. Нужно тому, кто сверяет два прогона побайтово (корпусные оракулы, CI); в паре с `setarch -R`, потому что порознь ни одно не закрывает. Ослабление защиты от hash-flooding в такой сборке ничего не значит: её вход — собственный аддон пользователя. Проверка, что флаг доехал: `build/luajit/src/luajit -e 'print(jit.security("prng"))'` = 0. |

| lua-async-await | `local unpack = table.unpack or unpack` и его использование в `pong` | всегда | Апстрим написан под Lua 5.4, где распаковщик — `table.unpack`. Lua редактора — это LuaJIT, то есть 5.1: там распаковщик глобальный `unpack`, а `table.unpack` не существует вовсе без сборки LuaJIT с флагом 5.2-совместимости. Найдено прогоном, а не чтением: первый же `a.sync(f)()` умер с «attempt to call field 'unpack' (a nil value)». |

Отклонение обязано быть здесь, а не только в комментарии у флага: читатель, сверяющий
вендоренный код с апстримом, должен находить список расхождений в одном месте.
