# Allods Addon Studio — Руководство разработчика

*Язык: **Русский** · [English](DEVELOPER_GUIDE.en.md)*

Документ описывает архитектуру, сборку и внутренности Allods Addon Studio для тех, кто работает с
кодом. Пользовательская часть — в [Руководстве пользователя](USER_GUIDE.md).

---

## 1. Центральная идея

Оригинальный C#-редактор использовал **рантайм**-рефлексию (`System.ComponentModel` /
`TypeDescriptor` / `PropertyGrid`), чтобы из одних и тех же атрибутированных классов питать и
XDB-(де)сериализацию, и property-grid. Этот порт делает то же самое **компайл-тайм**
статической рефлексией (C++26, **P2996** + аннотации **P3394**): один набор аннотированных
*агрегат-структур* питает

- чтение/запись XDB,
- инспектор свойств,
- перечисление детей для дерева объектов,
- ребейз путей при Save-As,

**без единой строки кода на конкретный тип**. Добавь поле в модельную структуру — и оно
автоматически появляется в сериализаторе, инспекторе и дереве. Один рефлексивный движок
обходит члены любой структуры (`for_each_member`) и диспетчит по типу члена через
`if constexpr`.

Единственное место, где статической рефлексии не хватает, — *полиморфное создание по
корневому тегу* (`Type.GetType(tag) + Activator.CreateInstance` в C#). Это решает
рефлексивно-построенный реестр `tag → factory`, а не ручной switch.

---

## 2. Тулчейн и сборка

| Инструмент | Версия | Зачем |
|------------|--------|-------|
| **GCC** | ≥ 16 | Статическая рефлексия: `-freflection`, `<meta>`, оператор `^^`. Clang ≤ 22 **не** принимает `-freflection`. |
| **Qt** | ≥ 6.12 (проверяет CMake) | Widgets, Xml, Network, **Multimedia** (звуковой плеер), **GuiPrivate** (QRhi), **ShaderTools** (`qsb`), LinguistTools (переводы). |
| **zlib** | любая | Allods `.bin`-текстуры — raw-deflate. |
| **OpenSSL** | 3.x | Ed25519-подпись/проверка пакетов автообновления. |
| **CMake** | ≥ 3.21 | Сборка. |
| **Qt Advanced Docking System** | сабмодуль | Докинг; вендорен в `third_party/`. |

```sh
git clone --recursive https://github.com/Hersir612/AllodsAddonStudio.git     # ADS — сабмодуль
cd AllodsAddonStudio
CXX=g++ cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
QT_QPA_PLATFORM=offscreen ctest --test-dir build   # прогнать тесты
```

Флаги `-std=gnu++26 -freflection` заскоуплены на таргеты проекта (не на вендоренный ADS).
**Диагностики clangd в IDE на этом дереве — ложные** — clang не понимает
`-freflection`/`-mno-direct-extern-access`/`-Isrc`. Истина = сборка GCC.

---

## 3. Раскладка репозитория

```
src/
  main.cpp              вход и больше ничего: crash-ловушка, cli::runHeadless, иначе
                        QApplication (перевод, тема), окно, app::runStartupHooks, цикл событий
  cli/                  headless-режимы бинаря; стоит НАД app, включает его только main.cpp
    cli.h, dispatch.cpp   таблица режимов, --help / --version, отказ на неизвестный ключ;
                          runHeadless отвечает кодом выхода либо «это запуск редактора»
    modes.h               точки входа режимов
    common.{h,cpp}        ресурсы игры для прогона (--game-root), путь-аргумент
                          (описатель / папка / архив), FlagSpec + refuseUnknownFlags,
                          writeGenerated
    update_cli.cpp        --gen-update-key / --make-update / --verify-update
    convert_cli.cpp       --convert-texture / --export-texture / --convert-sounds
    addon_cli.cpp         --screenshot / --validate / --plugins-check
    emulate_cli.cpp       --emulate: ключи, один аддон, --corpus, --together, базлайны
    emulate_run.{h,cpp}   сам прогон: один аддон или набор в одном мире, отладчик в
                          терминале, профиль
    api_cli.cpp           --api-conformance / --api-coverage / --api-names / --lint-std / --api-stubs
  app/                  Qt-UI
    MainWindow.*          координатор: хостит доки, строит меню и тулбары, проводит
                          компоненты сигналами. Один класс, по файлам: MainWindow.cpp —
                          конструктор по шагам, загрузка аддона по фазам, выбор и
                          синхронизация видов; _docks — постройка и проводка доков;
                          _layout — раскладка и перспективы; _menus — меню, тулбары,
                          локатор; _files — открыть / сохранить / экспорт; _widgets —
                          правка виджетов; _insert — вставка; _search — поиск и замена;
                          _breakpoints, _run — точки останова и прогон на холсте;
                          _addon_state — память об аддоне в QSettings; _drafts —
                          автосохранение; _tools — подменю «Инструменты»; _validate,
                          _compare — проверки (сравнение ходит рефлексией и потому
                          единственное, чего в окне не видит tidy); _sounds, _agent;
                          _stress — сценарии самопроверки
    RecentFiles.*         «Открыть недавние»: список в QSettings и его меню
    OutputLog.*           что доходит до дока «Вывод»: счётчик непрочитанных ошибок на
                          вкладке и просьба выйти вперёд (output/popup)
    InlineTextOverlay.*   редактор текста поверх виджета на холсте (Enter / Esc / фокус)
    AddonFileWatch.*      слежение за файлами открытого аддона: один вопрос на пачку
                          изменений, свои записи не считаются
    AddonDocument.*       владелец графа аддона (io::Project/root/in-editor-объекты/
                          архив-дир) + буфер виджетов; чистые модельные ops
                          (load/saveTree/saveTreeAs/cloneTree/clipboard), без UI
    ObjectTreePanel.*     дерево объектов: QTreeWidget + фильтр + карты item↔object,
                          rebuild/select/filter/walk; сигнал objectSelected
    PlacementToolbar.*    тулбар размещения (Align/Sizing/Pos/Size/HighPos на ось);
                          сигнал placementCommitted (undo/canvas — на окне)
    TreeIcons.*           рисованные per-type иконки дерева (glyph + accent-цвет)
    RenderView.*          QRhiWidget-холст: пайплайны, draw, камера, pick, drag/resize,
                          снэппинг, мультивыделение, аиды
    EmulatorPanel*.cpp    док эмулятора, по файлам: EmulatorPanel.cpp — конструктор по рядам и
                          вкладкам, транспорт, реакции, отчёт, журнал; _world — мир, цель,
                          пулы, фикстура, набор, бой, DnD; _debugger, _profile, _console —
                          одноимённые вкладки; общие роли строк — emulator_panel_detail.h
    PropertyModel.*       QAbstractItemModel над рефлексивным PropertyNode-деревом
                          (edit/undo вкл. снапшоты списков, аннотация наследования,
                          мультивыделение: общие строки, «различается», правка всем
                          одним шагом отмены)
    PropertyDelegate.*    редакторы значений: enum/bool/ref-комбо, цвет, файл-браузер
    Dialogs.*             диалоги New Addon / Create Widget File / Generate AddonDesc
    TexturePreview.*      док предпросмотра текстур + экспорт PNG
    SoundPlayer.*         док плеера (io/audio_player как бэкенд)
    TextFileEditor.*      док редактора локализованных строк / формат-файлов
    UsagesView.*          док результатов «Найти использования» (файл/строка/контекст)
    SearchPanel.*         док «Поиск»: запрос, переключатели, маска, результаты по
                          файлам с галочками; сам не ищет — просит окно (у окна корень
                          аддона, буферы редактора и карточка прогресса)
    FindBar.*             полоска поиска/замены в редакторе скриптов: подсветка всех
                          совпадений, F3/Shift+F3, «заменить все» одним undo-шагом
    ReferencePanel.*      референс-аддон (read-only, свой io::Project) + Copy to Addon
    PinnedValue.*         приколотое значение: подсказка отладчика, которая осталась
                          у своей строки; перечитывается на каждой остановке, гаснет,
                          когда прогон пошёл дальше (родитель — viewport редактора)
    profile_notes.h       заметки к строкам профиля как текст для QSettings; ключ —
                          ЧЕМ строка является (функция/API/шов), а не где она стояла
    camel_case.h          навигация по хампам имени: чистые nextHump/prevHump над
                          текстом (автомат Qt Creator в индексной форме) — правило
                          читается и тестируется без курсора и без документа
    todo_scan.h           TODO/FIXME/… в скриптах: только внутри комментариев
                          (luaQuietMask отсеивает код, luaContextAt отделяет строку
                          от комментария); находки идут в «Проблемы» как Info
    play_keys.h           какие клавиши холста значат что-то для прогона: Enter,
                          Esc, Tab, Shift+Tab → ControlKey (Shift+Tab — это BackTab,
                          как бы Qt его ни назвал). Отдельно от RenderView, потому что
                          того в сьюту не собрать без QRhi, а решения здесь есть
    run_cursor.h          курсор прогона (common.SetCursor): RunCursors — кэш по
                          стему; файл клиента — GameResources::resolve по
                          clientCursorHref (россыпь, потом паки), иначе
                          fallbackShapeFor(alias); владеет им EmulatorSession
    perspectives.*        четыре раскладки окна по делам (Editing/Running/Stopped/
                          Profile) поверх ADS-перспектив: сидирование недостающих,
                          съёмка уходящей, «какое дело у этого состояния прогона»
    RulerBar.*            линейки холста (виртуальные координаты, маркер курсора)
    CanvasMinimap.*       навигатор: карта формы + рамка вьюпорта + ползунок масштаба,
                          плавающей панелью НАД холстом (ребёнок RenderView, как плашка
                          выделения); рисует чужие picks(), а не свою раскладку
    minimap_map.h         арифметика навигатора без единого виджета: посадка листа в
                          карту, обратный ход клика, рамка вьюпорта, лог-ползунок
    doc_stats.h           статистика документа: классы, глубина, безымянные, дубли
                          имён; ДВА обхода (объекты — collectChildren, раскладка —
                          effectiveChildren), и они намеренно могут разойтись
    validator.h           офлайн-валидация аддона (+ скрипты, мёртвые ресурсы, layout,
                          локали); движок CLI --validate
    references.h          find-usages (тонкая обёртка над io/text_search: одно
                          совпадение на СТРОКУ) + переименование в строковых
                          литералах Lua (движок Rename Widget)
    addon_export.h        план «живых файлов» + упаковка аддона в zip (File ▸ Export)
    addon_import.h        файловое замыкание виджета для копии из референса
    addon_context.h       contextFromAddon: CSS+строки+шрифты для рендереров
    addondesc_generator.h генератор AddonDesc по содержимому папки
    ascii_names.h, path_util.h   транслитерация имён; регистронезависимые расширения
    demo_scenes.*         сцены, которые редактор строит себе сам (AOUI_DEMO / AOUI_TEXDEMO /
                          AOUI_AIDDEMO)
    startup_hooks.*       runStartupHooks: хуки AOUI_* после показа окна (smoke-сьюты gui_*,
                          кадры документации); порядок хуков — часть их смысла
    bundled_fonts.h       встроенные шрифты — окну и --screenshot
  reflect/              рефлексивный спайн C++26: утилиты P2996, о модели не знают
    fixed_string.h        structural compile-time строка (payload аннотаций)
    annotations.h         SkipProperty / Browsable / ReadOnly / DisplayName / FileRef / XmlAttr / ColorRGBA
    meta.h                обёртки идиом std::meta (for_each_member, has_annotation, type_is_a, …)
    traits.h, scalar_text.h, enum_names.h   общие хелперы движков
  model/                портированные модельные структуры (весь C# ResourceSystem) и
                        движки, которые ходят по ним рефлексией (namespace aoui::reflect):
    xml.h                 generic XDB-(де)сериализатор + ребейз путей + макрос AOUI_XDB
    inspect.h             property-дерево + перечисление child-ref и TextRef для UI
    diff.h, graph_diff.h  сравнение объектов и графов по полям
    serialize_context.h   SaveCtx/LoadCtx-колбэки, протянутые сквозь (де)сериализацию
  io/project.h          load / save / Save-As по href-графу + диагностика загрузки
                        + objectToXml/objectFromXml (in-memory клонирование для copy/paste)
  io/game_resources.h   «/Mods/…» -> файл на этой машине: две раскладки корня (папка
                        данных игры / пакет сэмплов), регистронезависимый резолв,
                        отказ на «..»; автодетект корня от папки аддона
  app/game_root.h       политика поверх него: настройка resources/gameRoot, иначе
                        автодетект. Одна на канву, референс-панель и эмулятор
  io/game_texture_source.h  картинки игры для прогона: href «/Interface/Icons/…» ->
                        загруженная UITexture (через тот же GameResources + паки),
                        с кэшем; живёт весь прогон — на неё указывают TextureId
  io/cur.h              свой декодер Windows .cur (readCur → CurImage с hotspot или
                        CurError) + header-only kClientCursors/clientCursorStem/
                        clientCursorHref — эмулятору декодер не нужен (§6)
  io/archive_extract.h  распаковка аддона из архива; addonExtractionDir —
                        `<temp>/<стем архива>/`, одно определение на GUI и CLI
  io/lua_text.h         правила .lua как файла: автодетект UTF-8/cp1251, CRLF, BOM —
                        ОДИН экземпляр правил на редактор скриптов и на замену поиска
  io/text_search.{h,cpp}  поиск и замена по файлам аддона: три вида совпадения
                        (подстрока / целые слова / регулярка), маска, построчно;
                        каждый вид файла читается и пишется в своей кодировке,
                        замена перепроверяет совпадение по месту (устаревшие — счётчиком)
  io/dxt.h, dxt_encode.h   декод и энкод DXT1/3/5
  io/texture_loader.*   загрузчик Allods .bin (zlib) — формат файла, поэтому не в render
  io/texture_probe.*    геометрия текстуры, у которой нет описателя, — из её пикселей
  io/texture_import.h   изображение (JPEG/PNG/PSD) -> DXT .bin + (UITexture).xdb
  io/texture_source.h   сайдкары .aouisrc (исходник импортированной текстуры) + скан
                        устаревших (Reimport Changed Textures)
  io/archive_write.h/.cpp  писатель zip (libarchive) — экспорт аддона
  io/psd.h              минимальный PSD-ридер (8-бит RGB/RGBA, raw+RLE; bounds-checked)
  io/prototypes.h       каталог шаблонов виджетов (Prototypes.json, вшит ресурсом)
  io/audio_player.*     бэкенд плеера (QAudioSink)
  io/                   конвертер звука (аудио -> звуковой банк аддона):
    audio_decode.{h,cpp}   wav/mp3/ogg/flac -> PCM16 (dr_wav/dr_flac/minimp3/stb_vorbis)
    mp3_encode.{h,cpp}     PCM -> MP3-кадры (shine)
    vorbis_encode.{h,cpp}  PCM -> FSB5 Vorbis (закреплённый libvorbis; CRC setup-заголовка,
                           seek-таблица; декодер через CRC-скан — как рантайм FMOD)
    fsb5.h                 писатель/читатель FMOD FSB5 (Vorbis / MPEG / PCM16)
    fev.h + fev_templates.h  нативный генератор FMOD FEV (RE; см. docs/allods_fev_generation.md)
    sound_container.h      zlib-обёртки .bsb/.bev
    sound_import.h         оркестрация + XDB (FMODProject)/(UIRelatedSounds)
  mcp/                  MCP-эндпоинт, без единой строчки про этот редактор:
                        http_server.{h,cpp} — минимальный HTTP/1.1 поверх QTcpServer
                        (QtHttpServer нет ни в хостовом Qt, ни в mingw-кросс-Qt),
                        takeRequest — чистая функция над буфером, потому что кадр,
                        разорванный по границе пакета, — вопрос про байты;
                        jsonrpc.{h,cpp} — конверт 2.0 (батчи отклоняются вслух);
                        tool_catalog.{h,cpp} — каталог инструментов как ДАННЫЕ, один
                        список на tools/list, диспетчер, таблицу настроек и главу
                        руководства; server.{h,cpp} — initialize/ping/tools/*, ToolReply
                        копируемый ради отложенного ответа (debug_wait)
  plugin/               рантайм расширений редактора, без единой строчки про окно:
                        plugin_spec.{h,cpp} — форма spec-таблицы (Id равен имени папки:
                        тогда две папки не спорят за один id, а папка из сообщения
                        лежит на диске); plugin_scan.{h,cpp} — обход `<корень>/<имя>/
                        <имя>.lua` и порядок по зависимостям, метаданные читаются в
                        ОДНОРАЗОВОМ состоянии без единого хоста — оттого «spec-файл
                        только возвращает таблицу» правило, а не просьба;
                        plugin_host.{h,cpp} — состояние и QObject-страж на плагин
                        (эти два объекта И ЕСТЬ выгрузка), единственная дверь call()
                        со сторожем и счётом промахов, свой require в границах папки;
                        hook_registry.{h,cpp} — обход декларативной таблицы hooks,
                        подключение ДО setup; command_registry.{h,cpp} — каталог
                        скриптуемых команд как ДАННЫЕ, и **id команды есть её путь в
                        Lua**; command_api.{h,cpp} — биндинг, СГЕНЕРИРОВАННЫЙ из
                        каталога (рукописный был бы второй копией тех же имён);
                        macro.{h,cpp} — запись/воспроизведение/печать плагином;
                        capability.h — два гранта и три их состояния
  update/               автообновление: UpdateChecker (основной сервер и резервное зеркало GitHub) +
                        UpdatePackage (.aouiupd: zlib-блоб с Ed25519-подписью)
  updater/              standalone Win32-хелпер применения обновления (-municode, static)
  render/               чистая рендер-логика
    layout.h              CalculatePosition + fills/outlines/picks; математика move/resize
    container_arrange.h   поток элементов контейнера: направление и интервал, длина
                          контента, максимум прокрутки, минимальный сдвиг EnsureVisible —
                          чистая арифметика без единого прямоугольника
    inherit.h             prototype inheritance + Priority + Sizing (порт Item.cs)
    button_state.h        enum превью-состояния кнопки (общий для layout + text)
    text.h, stylesheet.h, font_alias*.h   резолв текста, CSS, шрифты
    game_stylesheet.*     таблица стилей самой игры (ресурс) — под таблицей аддона
    draw_pipes.h          словарь пайплайнов без QRhi: вид квада x режим смешивания
                          (Over/Additive/Multiply/Replace) = DrawPipe, blendModeFor,
                          DrawPipelines — набор, которым владеет каждый рендерер
    draw_common.h         общий словарь двух рендереров: упаковка вершин, пайплайны,
                          layer→texture, декод текстур, растеризация текста (с
                          пролётами <rs> — одним QTextLayout); appendTurnedQuad —
                          повёрнутый слой веером тех же 9-float вершин, поэтому он
                          склеивается в прогон своего пайплайна, как любой квад
    quad_geometry.h       повёрнутый текстурный квад без GPU: rotatedQuad (против
                          часовой стрелки КАК ВИДНО НА ЭКРАНЕ — y вниз), clippedPolygon
                          (Сазерленд–Ходжмен по окну, uv интерполируются в той же
                          пропорции, что и позиции; до восьми углов), boundsOf,
                          carriedQuad (квад, перенесённый поворотом поддерева)
    turn.h                поворот прогона как значение: TurnReach {Widget, Subtree},
                          Pivot, Turn {radians, reach, pivot}; Affine2 + turnAbout
                          (знак тот же, что у rotatedQuad), compose, apply —
                          поворот поддерева едет вниз по раскладке аффинной картой
    draw_runs.h           ОДНА последовательность отрисовки обоих рендереров: прогоны
                          вершин в порядке дерева (Layout::draws, класс DrawList — слой фона,
                          состояние кнопки, ТЕКСТ, передний слой, дети); соседние
                          квады одного пайплайна склеиваются в один draw. Раньше
                          рисовали проходами по пайплайнам, и каждый nine-slice ложился
                          поверх любой иконки и подписи
    offscreen.h           оконно-независимый offscreen QRhi-рендерер — ТЕКСТУРНЫЙ
                          (текстуры/nine-slice/бленды/текст; Export Canvas + --screenshot)
    (всё, что о виджетах знает только ПРОГОН, едет в раскладку ОДНИМ значением
     render::RunHooks (LayoutOptions::run): какой вариант показывает кнопка, каким
     цветом скрипт покрасил оба слоя и какую текстуру им поставил (или снял), что
     держит контейнер-список, во сколько раз масштабирован текст TextView и как
     повёрнут виджет — одни его текстуры или всё поддерево. Текст из SetVal и
     разметка из SetFormat — хуками TextContext; режет ли виджет содержимое по
     своим границам и ПОКАЗАН ли он вообще — две политики. Сколько реальных
     пикселей в виртуальной единице — не хук, а число LayoutOptions::pixelScale:
     это свойство ЭКРАНА, а не взятое у прогона. В редакторе хуки пусты, обе
     политики стоят в Ignore, а пиксель равен единице, так что канва рисует ровно
     то же, что и раньше; в прогоне видимость honoured, и скрытое окно не рисуется)
  emu/                  эмулятор аддонов: настоящие Lua-скрипты против копии графа
    lua_vm.*              LuaJIT-стейт: песочница клиента, страж глобалей, сторож,
                          загрузка байткода Аллодов (маркер версии 0xa1)
    graph_snapshot.h      копия ресурсов аддона; instantiate() строит дерево формы
                          и копии CreateChildByDesc. Каждый ребёнок прототипа и каждый
                          внутренний виджет — отдельный экземпляр со своими sizing-ссылками.
    widget_binding.*      виджеты как userdata с метатаблицей на класс + WidgetDesc
    widget_registry.h     родители, ВЛАДЕЛЕЦ, живость, активный вариант кнопки,
                          СПИСКИ ЭЛЕМЕНТОВ контейнеров и запрошенная прокрутка,
                          ревизия графа
    sandbox_layout.h      ленивый layout прогона: GetRealRect и пикинг ввода;
                          isShown — видимость ТРАНЗИТИВНО. У скрытого виджета
                          прямоугольник ЕСТЬ и здесь: это ГЕОМЕТРИЯ (скрипт
                          ставит окно до того, как показать его), а «рисовать
                          ли» решает канва своей VisibilityPolicy. pixelScale() —
                          реальные пиксели на единицу из ScreenGeometry: им
                          раскладка прогона меряет LOW_ABS. Раскладывается КЛОН
                          графа: rectOf(виджет документа) — nullopt (§11)
    profiler.*            ЧТО СТОИТ ПРОГОН. Три точки `lua_pcall` во всём src/emu
                          (чанк, обработчик события/кадра/DelayedCall, реакция)
                          покрывают КАЖДЫЙ вход в Lua аддона — RAII-скоуп на них
                          и есть весь замер. Два режима: Count (тики счётного
                          хука, вызовы, дельта кучи — функция входов, годится в
                          гейт) и Time (steady_clock; хук СНИМАЕТСЯ, иначе LuaJIT
                          не выходит из интерпретатора). CallDetail::Functions
                          добавляет хук на call/ret: личность Lua-функции — пара
                          (адрес имени чанка, linedefined), C-функции — по адресу,
                          НИКАКИХ обёрток (иначе счётчик покрытия, который узнаёт
                          заглушки по адресу, показал бы 100 %)
    perf_report.h         профиль как данные; ОТДЕЛЬНЫЙ документ от RunReport —
                          тот обязан быть функцией входов (два гейта), а
                          миллисекунды функция машины
    api_index.*           «адрес C-функции → документированное имя», сырым
                          обходом (lua_next/lua_rawget, НИКОГДА не метаметод:
                          стражи чтения живут на __index, и индексный доступ
                          доложил бы о собственном обходе инструмента).
                          Общий для профиля и отладчика: вторая копия обхода —
                          второй шанс разбудить стража. Строится ТОЛЬКО для
                          прогона, который попросил инструмент: обход
                          аллоцирует, а аллокации двигают адреса userdata
    debugger.*            остановка прогона: точки по строке / шву / вызову API /
                          ошибке, шаг внутрь-через-наружу, снимок кадров с
                          локалями и апвалами, условия, логпойнты, watch.
                          Глубина шага берётся lua_getstack, а НЕ теневым
                          стеком: у того измеренная асимметрия (CALL на
                          C-функцию есть, RET нет) и раскрутка после error()
                          без RET-хуков — правильность здесь дешевле экономии,
                          потому что шаг это операция человеческой скорости
    debug_report.h        сессия как данные; ОТДЕЛЬНЫЙ документ по той же
                          причине: где человек решил остановиться — функция
                          человека
    seam.h                ОДИН скоуп на шов (профиль + отладчик). Шесть швов на
                          всё дерево (script, event, reaction, delayed, frame,
                          console), и обоим инструментам нужны те же шесть;
                          вторая разметка тех же мест — второй шанс разойтись
    report_labels.h       имена швов для отчётов, одним определением на оба
    transforms.h          поворот и масштаб текста: состояние и тайминг — у прогона,
                          пиксели — у холста (RunHooks::turn / textScale). На
                          виджет хранится render::Turn: setRotation меняет угол,
                          не трогая охват; setReach(виджет, TurnReach,
                          optional<Point>) — охват и точку; turn(виджет) отдаёт
                          всё. Rotate и PlayRotationEffect крутят текстуры
                          BackLayer/FrontLayer вокруг центра виджета;
                          RotateWithChildren (wRotateWithChildren) запоминает
                          центр из layout().rectOf В МОМЕНТ ВЫЗОВА — в
                          РЕАЛЬНЫХ пикселях экрана (Turn::screenPivot, центр ×
                          pixelsPerUnit): карточка говорит о «точке на экране»,
                          и смена окна двигает виртуальную раскладку, а не её;
                          раскладка делит обратно на свой PixelScale. Эффект
                          WithChildren крутит поддерево вокруг живого центра.
                          Четыре PlayRotation* и дорожка ET_TEXTURE_ROTATION в
                          PlayEffectSequencePack — одни шаблоны
                          wPlayRotation<TurnReach> /
                          wPlayRotationSequence<TurnReach>. Текст TextView
                          масштабируется вокруг центра
    screen_geometry.h     окно игры по карточке GetPosConverterParams: референсный,
                          реальный и виртуальный размеры и правило между ними
                          («виртуальный размер никогда не меньше референсного»).
                          Прогон стартует 1:1 — ни один ответ аддону по умолчанию
                          не изменился; resizeScreen перекладывает граф и ТОЛЬКО
                          ПОТОМ шлёт EVENT_POS_CONVERTER_CHANGED (обработчик читает
                          новые числа); GetRealRect и курсор — в реальных пикселях
    addon_identity.h      userAddonSysName(addon) = "UserAddon/" + папка дескриптора
                          (граф в памяти — Name): имя, которым аддон знает клиент
    journal_setup.h       applyJournalHeader: заголовок журнала → RunOptions повтора
                          (мир, стартовое окно, папка CoreScripts) — одно место на
                          CLI и док (§8)
    resource_ids.*        ВСЁ семейство ResourceId (ItemId/SpellId/FactionId/...) ОДНИМ
                          userdata, параметризованным видом: у них общие GetInfo/
                          GetPath/GetInstanceId/IsEqual, а различается только имя
                          типа, которое и отдаёт apitype(). Интернирование по
                          (вид, ресурс) — аддон кладёт ресурсы в таблицу ключом
    world_items.*         сумки и гардероб: ItemId, четыре семейства енумов
                          (ITEM_CONT_/DRESS_SLOT_/ITEM_QUALITY_/ITEM_BINDING_),
                          контейнер = слот→предмет С ДЫРАМИ, размер — отдельный
                          факт (доки запрещают считать его по таблице)
    host_items.*          itemLib.*, containerLib.*, экипировка и EquipItemByIdToSlot;
                          ЗДЕСЬ ЖЕ объявляются те четыре семейства — отвечающий
                          значением обязан объявить его сам
    world_progress.*      таблицы талантов: клетка внутри объявленного диапазона
                          есть ВСЕГДА (опубликованный билд-менеджер читает
                          GetFieldTalentInfo(поле,4,3).ranks[1].name без проверок),
                          пометки хранятся КООРДИНАТАМИ, а не указателями
    host_talents.*        два размера (ТАБЛИЦАМИ, а не парой значений — так
                          отвечает клиент), клетки, StoreX/Apply/Clear, SetViewedBuild
    lua_string.*          простая Lua-строка ↔ текст в кодировке АДДОНА: cp1251, если
                          хоть один его исходник не UTF-8 (байткод не голосует), иначе
                          UTF-8; решается до первого чанка и хранится в реестре VM.
                          Через него ходят ToWString/FromWString, SetVal и все push
                          текста в Lua — иначе cp1251-литерал становился «◆?»
    valued_text.*         ValuedText как отдельный тип: формат + значения тегов,
                          не привязанные к виджету; подстановка идёт тем же
                          resolveFormatMarkup, что и текст виджета
    dnd.*                 drag&drop: 8 методов виджета, 7 состояний, 5 событий
                          EVENT_DND_*; движок НИЧЕГО не двигает — он спрашивает
                          разрешения (pick/drop подтверждают из обработчика), а
                          перемещает виджет сам аддон через SetPlacementPlain
    event_bus.*           виртуальные часы, frame-слот, DelayedCall, события;
                          ЗДЕСЬ ЖЕ гейт персональных событий (не доставлено —
                          строка в лог, один раз на пару). SendEvent аддона
                          (common.SendEvent / common.SendUserModsEvent)
                          НЕ доставляется на месте: событие кладётся в очередь и
                          приходит следующим шагом, как в клиенте — синхронная
                          доставка входит в отправителя повторно
    event_payload.*       поля события по докам: string/WString/ObjectId/список,
                          «or nil» = поля НЕТ (иначе фильтр всё равно не совпал бы),
                          и about() — о ком событие, для гейта заявок. ConstantRef —
                          константа енума ПО ИМЕНИ (interfacePriority баффа): число
                          читается из состояния, которому событие доставляется, —
                          стена нумерует константы сама
    personal_events.*     таблица заявок (событие : существо): закрытый список из
                          десяти, авто-заявка от фильтра, лимиты доков и БАЗА
                          СТОКОВОГО ИНТЕРФЕЙСА на аватара и его цель
    reaction_bus.*, reaction_map.h  реакции: резолв из XDB + диспетчер + тултип;
                          триггеры полей ввода ReactionEnter / ReactionEsc /
                          ReactionChanged / reactionFocusChanged (смена фокуса —
                          парой: false потерявшему, true получившему). Клавиши —
                          AddonRuntime::pressControlKey: Enter, Esc (не забрало
                          поле — менеджер Esc закрывает старший замок аддона,
                          EscSequenceHost::escape → SCRIPT_ESCSEQUENCE_CLOSE; не
                          ответил — бан до перезапуска), Tab/Shift+Tab по кругу
                          показанных и включённых виджетов с TabOrder > 0
    host_common.cpp       common.*/userMods.* + прелюд (math.wrap, GetAddonText, …);
                          в заголовке — виды строк лога (LogLine::Kind: UndocumentedEvent
                          — обработчик на EVENT_*, которого нет в доках, один раз на
                          имя; Remark — реплика самого эмулятора, а не слова аддона) и
                          UserAddonFacts — поля GetAddonInfo «только для
                          пользовательских аддонов» из дескриптора (пустое — пустая
                          строка или ноль, а не nil)
    host_chat.*           строка чата клиента: classifyChatLine — своя клиенту команда
                          (алиас из slashCommands фикстуры, без учёта регистра), чужая
                          (уходит аддону EVENT_UNKNOWN_SLASH_COMMAND с полем text, как
                          набрана) или просто текст; rememberSentChatLine — разбор и
                          история, как SetChatInputData у стокового чата
    host_world.*, world_fixture.*   мир из JSON-фикстуры (аватар/цель/группа/
                          рейд/мобы/питомцы/зона с СИСТЕМНЫМИ именами) + ручки дока
                          + боевые глаголы (урон, лечение, баффы, каст): каждый
                          сперва двигает мир, потом шлёт события клиента. Плюс
                          проверка готовности целиком (start/report/info + три
                          события, окно 30 с на виртуальных часах), инспект
                          (только игрок и только текущая цель; потеря цели =
                          EVENT_INSPECT_FINISHED), слоты портретов (0..3 / 0..15,
                          занятый слот вытесняет прежнего с
                          EVENT_MISSION_FREE_PORTRAIT_SLOT) и сцены персонажей.
                          Бафф, наложенный снова (тот же sysName от того же
                          источника, WorldRoster::sameBuff), — прежний экземпляр с
                          прежним id и новыми числами; EVENT_OBJECT_BUFF_CHANGED —
                          только если сменились стак, полная или оставшаяся
                          длительность, а не от хода обратного отсчёта
    world_roster.h        КТО в мире сейчас: слоты с устойчивыми id (не переиспользуются,
                          снятый отвечает «нет» до конца прогона), роли, подгруппы
                          рейда, владельцы питомцев, буфф-слоты
    world_ids.h           pushObjectId/pushUniqueId: один объект на личность за прогон —
                          иначе id не работает КЛЮЧОМ ТАБЛИЦЫ (Lua сравнивает
                          userdata-ключи по адресу, __eq тут не спрашивают)
    combat_script.*       бой как данные: разбор JSON, repeat разворачивается при
                          чтении, список amount крутится по повторам, незнакомый
                          глагол = отказ целиком
    combat_director.*     расписание боя на виртуальных часах; шагает ПЕРВЫМ в
                          AddonRuntime::step, до эффектов и кадрового обработчика
    api_stubs.*           стена заглушек из api_names.txt (`aas --api-names`)
    api_names_gen.*       сам api_names.txt из карточек api.json: порт бывшего
                          питоновского генератора с теми же правилами (тело файла
                          совпало байт-в-байт, прежде чем в нём что-то поменялось);
                          константы, которые его ALL-CAPS-шаблоны теряли (216 вида
                          ENUM_InterfaceToggle_Target_All), ДОПИСАНЫ хвостом в порядке
                          строк карточки: стена нумерует константу её местом в
                          списке, и вставка по алфавиту перенумеровала бы всё после
    lint_std.*            поверхность _G работающего окружения как luacheck std
                          (`--lint-std`) для гейта аддонов allods-lua-guidelines:
                          библиотеки с полями, поэтому опечатка в имени функции API —
                          W143 на гейте, а не nil в игре; coroutine выкинут по докам
    sandbox_surface.h     kBannedGlobals — ОДИН список на VM, которая эти имена
                          закрывает, и на тест, что std их не возвращает
    text_values.h, effects.*  SetVal-значения для рендера; эффекты по виртуальным
                          часам. EffectRunner::PlayOptions вместо позиционных флагов:
                          одиночный эффект или цепочка, show/hide, события конца и
                          шага, cycled, метка, startOffsetMs; EA_* — easedProgress.
                          Раннер говорит ЧТО объявить (Notice/Announcement), прогон
                          превращает это в EVENT_EFFECT_FINISHED / _SEQUENCE_FINISHED
                          / _SEQUENCE_STEP. У каждого запуска — Sequence::serial:
                          концовка, собранная в кадре шага, не прибьёт эффект, который
                          обработчик шага только что запустил на том же виджете.
                          kAllEffectKinds — для FinishAllEffects и DestroyWidget
    layer_colors.h        цвета, которые прогон поставил через SetBackgroundColor —
                          рантайм-состояние, как SetVal и SetVariant; в рендер уходит
                          хуком RunHooks::backgroundColor
    layer_textures.h      то же для SetBackgroundTexture: «нет записи» = текстура слоя,
                          записанный nullptr = прогон снял иконку
    text_formats.h        то же для TextViewSafe:SetFormat — разметка, отданная
                          НАПРЯМУЮ вместо формат-файла виджета; рендер спрашивает
                          её раньше, чем открывает файл (TextContext::runtimeFormat)
    texture_ids.*         TextureId как значение: группа текстур аддона выдаёт его,
                          SetBackgroundTexture его принимает — и картинка НАСТОЯЩАЯ,
                          она лежит в скопированном графе. Иконки игры (заклинание,
                          бафф, предмет) — pushGameTextureId по imageRef фикстуры
                          через RunOptions::gameTexture; имя id копируется в сам
                          userdata (временная строка висла бы). Id без картинки
                          считаются TextureTally по различным именам и различаются
                          в == по имени (раньше nullptr == nullptr равнял любые два)
    input_journal.*       что сделали с прогоном, по строке на действие + заголовок
                          с фикстурой И БОЕМ ВНУТРИ (версия 2; версия 1 читается);
                          из него делается повтор и «шаг назад». Глаголы chat, poke
                          (кнопки дока «Ударить/Вылечить/Бафф/Стак»), key (Enter/Esc/
                          Tab/Shift+Tab) и resize добавлены БЕЗ смены версии: новый
                          глагол — строка kVerbNames + ветки записи и разбора, а
                          static_assert на последний глагол не даёт таблице отстать
                          от enum. Заголовок при повторе ЧИТАЕТСЯ (journal_setup.h),
                          а AddonRuntime::replay переписывает каждую применённую
                          строку (и scenarioJson) в свой журнал — журнал,
                          сохранённый после повтора, равен повторённому
    run_report.h          итог прогона данными (скрипты, ошибки, пробелы, обход
                          реакций, обработчики на недокументированных событиях за
                          вычетом отправленных самим прогоном, число картинок-
                          пустышек, курсор — только если не "default") — то, что
                          читает --json и с чем сравнивают вехи
tests/                  147 наборов CTest (serialization / sound / text / inspector /
                        texture_preview / layout_pick / codeedit / lsp / locator /
                        emu_panel / docks / measure / script_check / lua_vm / emu_addon /
                        graph_snapshot / emu_widget / emu_container / emu_effects /
                        emu_journal / emu_reaction / emu_world_wall / emu_world_roster /
                        emu_world_character / emu_world_quests / emu_world_items /
                        emu_world_social / emu_coverage / emu_items / emu_talents /
                        emu_combat / emu_dnd / emu_runtime / cp1251 / narrow_number /
                        form_fix / search / search_panel / find_bar /
                        audio_player / offscreen / cursor / prototypes / template_create /
                        addon_document / xml_patch / xml_patch_corpus / widget_ops /
                        arrange / diff / pak /
                        texture_probe / pak_browser / pak_resources / addon_export /
                        addon_import / texture_source / references / game_resources /
                        validator / contract_fires / plugins / plugin_ui /
                        lint_std / apigen / gui_boot / gui_emulate / gui_mcp / gui_pins /
                        gui_run_cursor / cli_emulate / cli_emulate_json /
                        cli_emulate_scenario / cli_emulate_deterministic /
                        cli_emulate_replay / cli_emulate_replay_fixture /
                        cli_emulate_replay_foreign_fixture)
shaders/                GLSL 450-шейдеры, компилируются в .qsb через qt6_add_shaders
resources/              вшитые шрифты + каталог шаблонов виджетов + .qrc
translations/           aouieditor_ru.ts (lupdate/lrelease, вшивается на /i18n)
scripts/                deploy-linux/windows, make-installer, make-update (релизный пайплайн)
third_party/Qt-Advanced-Docking-System/   сабмодуль
third_party/audio/      вендоренные dr_wav/dr_flac/minimp3/stb_vorbis, MP3-энкодер shine,
                        закреплённые libogg 1.3.6 + libvorbis 1.3.7 (-> aoui_audio; версию
                        libvorbis НЕ поднимать бездумно — CRC setup-заголовков должны
                        совпадать с таблицей FMOD игры, тест vorbisKnownSetupCrc)
```

---

## 4. Рефлексивный спайн (`reflect/`)

Утилиты P2996 лежат в `reflect/` и о модели не знают. Движки, которым нужны `Ref`,
`TextRef` и `XdbObject` по именам, — `xml.h`, `inspect.h`, `diff.h`, `graph_diff.h`,
`serialize_context.h` — лежат в `model/`; namespace у них прежний, `aoui::reflect`
(каталог задаёт слой, namespace — семейство; таблица слоёв — в `conventions.md`).

### 4.1 Аннотации (P3394)

Аннотации заменяют C#-`[Attribute]`-ы. Цепляются к члену через `[[=Ann{}]]` и запрашиваются
компайл-тайм. Определены в `annotations.h`:

| Аннотация | Эффект |
|-----------|--------|
| `SkipProperty` | Исключён из **и** сериализации, **и** инспектора. |
| `Browsable{}` | Скрыт из инспектора, но **сериализуется** (важно само присутствие аннотации). |
| `ReadOnly` | Показан, но не редактируется (тоже presence-only). |
| `DisplayName{"…"}` | Переопределение лейбла в инспекторе. |
| `FileRef` | Строка, читаемая/пишемая как атрибут `href` (напр. `UITexture.binaryFile`). |
| `XmlAttr` | Сериализовать члены агрегата как XML-атрибуты (напр. `WidgetVector2 → <pos x=".." y=".."/>`). |
| `ColorRGBA` | Упакованная строка `0xaarrggbb`, которую инспектор распаковывает в редактируемые байты A/R/G/B. |

> Payload аннотации обязан быть **structural type**, так что `std::string_view`/`std::string`
> нельзя — отсюда `fixed_string<N>` (публичный `char[N]`).

### 4.2 `meta.h` — идиомы, которые реально компилятся на GCC 16

Эти обёртки кодируют выстраданные правила P2996:

- `data_members<T>()` → `nonstatic_data_members_of(^^T, access_context::current())`,
  поднятый в статическое хранилище через `std::define_static_array` (его `vector`-хранилище
  не живёт в `constexpr`-переменной).
- `for_each_member(obj, f)` — спайн, по которому ходят сериализатор/инспектор. Рекурсия по
  `bases_of` **base-first** (так что `Header` из `XdbObject` выходит первым), потом члены
  самого типа, вызывая `f.template operator()<Mem>(obj.[:mem:])`. **Рефлексия не может пройти
  границу аргумента функции как константа**, поэтому рефлексия-член едет как NTTP `Mem`, а её
  значение — обычной ссылкой.
- `has_annotation<A, Mem>()` — тип значения аннотации **const-квалифицирован**, поэтому
  сравнение делается `remove_const(type_of(a)) == ^^A` (забыть это — тихо сломать фильтр).
- `type_is_a<T>(name)` — рантайм-проверка «T (или его база) называется `name`?», обход
  `bases_of`. Используется для фильтра кандидатов `Ref<T>`, где `T` стёрт.
- Имена типов — через `display_string_of` (а не `identifier_of`, который кидает на шаблонных
  типах).

### 4.3 `model/xml.h` — (де)сериализатор и макрос `AOUI_XDB`

`writeAggregate`/`readAggregate` — generic XDB-движок. Один обход `for_each_member` с
`if constexpr`-диспетчем обрабатывает: скаляры, `bool` (lower-case), `float`
(locale-invariant через `std::format`), enum'ы (рефлексивный name↔value через `enum_names`),
`std::optional<T>` (пишется iff `has_value`), `std::vector<T>` (дети `<Item>`),
`model::Ref<T>` (`href=`), `model::TextRef`, `[[=FileRef]]`-строки (`href=`),
`[[=XmlAttr]]`-агрегаты (атрибуты, two-pass) и вложенные агрегаты (гейт `hasAnyValue`).
Протягивает nullable `SaveCtx`/`LoadCtx` для href-графа (null ⇒ verbatim in-memory
round-trip).

Каждый конкретный `XdbObject`-тип привязывает рантайм-vtable к компайл-тайм-рефлексии
*своего самого-производного типа* макросом **`AOUI_XDB(Self)`**, который генерит шесть
override'ов: `xdbType`, `isA`, `writeBody`, `readBody`, `propertyNodes`, `collectChildren`,
`rebasePaths`.

> Почему макрос, а не CRTP? CRTP с наследованием **срезал** бы поля наследника (base-CRTP
> видит только базу). Самый-производный тип обязан сам отдать движку свою рефлексию — ровно
> то, что делал `this->GetType()` в C#. Это единственное осознанное исключение из «избегайте
> макросов» (ES.30): шаблонной формулировки без срезки нет.

`writeDocument` даёт точный игровой формат: `<?xml version="1.0" encoding="utf-8"?>\n`,
отступы **табами** (`setAutoFormattingIndent(-1)`), пустые элементы с пробелом
(`<X .../>`), LF, UTF-8 **без BOM**. Round-trip (write → read → write) — байт-в-байт
fixpoint (под тестом).

Рефлексивно-построенный **реестр** (`model::registry()` / `createByTag`) — это map
`tag → factory`, собранный variadic-fold'ом по type-list, с ключами `type_identifier<T>()` —
замена `Type.GetType + Activator.CreateInstance`.

### 4.4 `model/inspect.h` — UI-сторона

Тот же обход `for_each_member` строит дерево `PropertyNode` (`buildProperties<T>`) для
инспектора и перечисляет детей-ссылки (`collectChildRefs<T>`) для дерева объектов.
`PropertyNode` несёт label/value/type, редактируемость, рефлексивный `setter`,
мутаторы ref/vector, цветовые компоненты-дети и «пустоту» для фильтра *Hide Empty*
(`pruneEmpty`). `DisplayName`→лейбл, `ReadOnly`→не-редактируемый,
`SkipProperty`/`Browsable`→скрыт.

---

## 5. Модель данных (`model/`)

- **`XdbObject`** — полиморфная база каждого XDB-ресурса. Несёт под-объект `(Header)`,
  (не-сериализуемое) местоположение `file`/`directory`/`isIngame`, `shouldSave()` и
  чистые virtual'ы, которые реализует макрос `AOUI_XDB`.
- **`Ref<T>`** — **невладеющая** href-сериализуемая ссылка. `target` стёрт до `XdbObject*`,
  так что forward-декларации `T` хватает для объявления члена `Ref<T>` (это рвёт
  include-циклы в widget-заголовках). `T` — фантом, документирующий ожидаемый тип; вернуть его
  — `dynamic_cast<T*>(ref.target)`. **Объектами владеет граф (в `io::Project`), не реф.**
- **`TextRef`** — типеless href на `.txt`/`.lua` (порт C# `TextObject`), пишется обратно
  только как href.
- **`XdbHeader`** — `isPrototype` (optional bool, персистится только когда true) + реф
  `Prototype`.
- Иерархия виджетов (`widget.h`, `widget_types.h`), value-типы (`value_types.h`), enum'ы
  (`widget_enums.h`, `widget_align.h`), слои, текстуры, звуки, `UIRelated*`, `UIAddon`.

**Добавление модельного типа или поля — workflow:**

1. Добавь поле в структуру (или новую структуру с `AOUI_XDB(Self)`, если это корневой тип).
   Аннотируй по необходимости.
2. На этом для сериализации, инспектора и дерева всё — они рефлексивные.
3. Если это новый **корневой** тип — добавь его в список `makeRegistry<…>` в `registry.h`.
4. Если нужен особый рендер — обработай в `render/layout.h` / `render/inherit.h`.

---

## 6. I/O (`io/project.h`)

`Project` — слой href-графа (порт C# `Project` + `XdbObject.loadedObjects`). На app-слое им
владеет `app/AddonDocument` (§8), который и вызывает `load`/`saveTree`/`saveTreeAs`/
`objectToXml`/`objectFromXml`; `MainWindow` ходит в граф только через него.

- **`load(path)`** — читает файл и, транзитивно, всё, на что он ссылается. Кэш по
  нормализованному пути гарантирует *один файл ⇒ один объект* (и резолвит циклы, вставляя
  объект до чтения тела). Сбои пишутся как категоризованные `Diagnostic`-и
  (missing/parse/unknown-type/type-mismatch), дедуплицируются, тегаются файлом-referrer'ом.
- **Резолв Windows-href** — `resolveCaseInsensitive` матчит href, компоненты пути которого
  отличаются только ASCII-регистром (покомпонентно, от самого глубокого существующего предка); `clearHref` (в `model/serialize_context.h`) меняет `\` → `/`. Реальные
  аддоны, авторённые на Windows, грузятся на case-sensitive ФС так же, как в игре.
- **`saveTree(root, scope)`** — обходит каждый достижимый `shouldSave()`-объект и пишет его в
  свой файл с game-ready относительными href; отвечает `[[nodiscard]] io::SaveResult`
  (`io/save_result.h`: записано / оставлено / ошибок), а каждая неудача — ещё и `SaveError` в
  `diagnostics()`.
  - **Что считается изменённым.** Проект, созданный с `LoadedDocuments::Remember` (так его
    создаёт только `AddonDocument`), после чтения тела каждого объекта запоминает байты, в
    которые тот сериализуется (`loadedAs_`, ключ тот же, что у `loaded_`). При
    `SaveScope::Changed` (умолчание) объект, чьи байты равны запомненным и чей файл на месте,
    не пишется: файл на диске уже и есть этот объект, в авторском написании. После удачной
    записи запоминаются новые байты. Команды undo про это ничего не знают — отменённая
    правка сама возвращает объекту прежние байты.
  - **Цена** — одна сериализация на загруженный файл: на PetsSearch2 (797 файлов) 79 → 137 мс
    загрузки в Release. Поэтому читатели (валидация, эмулятор, снимок, корпус) создают
    проект с умолчанием `Forget`: памяти нет, и их сохранение пишет всё, как раньше.
    `SaveScope::Everything` — то же самое по требованию (новый аддон, новый файл виджета,
    тесты фикспойнта).
  - **Изменённый файл правится, а не переписывается** (`io/xml_patch.h`, `io/xml_cst.h`).
    Сериализатор пишет документ из одной модели, и всё, для чего в модели нет поля, —
    комментарии, чужие теги, отступы, порядок полей, написание значений — в его выводе
    отсутствует. Поэтому под `Remember` + `Changed` файл собирается из трёх текстов: *основа*
    (файл с диска в момент записи; `Project::spellingOf`), *«как прочитан»* (что сериализатор
    пишет для объекта, в который основа читается; `Project::reading`) и *цель* (что он пишет
    для объекта сейчас). Две сериализации различаются ровно там, где менялся объект, и
    каждое различие называет место в основе по правилам самого читателя: поле — первый
    ребёнок с таким именем, список — его `Item` по порядку. `planPatch` выдаёт правки
    основы (`Splice`), `keepSpelling` применяет их.
    - `xml_cst.h` хранит **позиции, а не текст**: что не тронуто, возвращается байт в байт
      по построению. Байты не декодируются (вся разметка XML — ASCII).
    - Всё вставляемое — **сырые куски цели или самой основы**, уже экранированные тем, кто
      их писал; своего экранирования в правщике нет.
    - Новое поле встаёт после ближайшего предыдущего (в порядке сериализатора) поля,
      которое в файле есть, иначе перед ближайшим следующим, иначе последним; отступ и
      перевод строки берутся у соседа, а у элемента, делящего строку с другими, вставка
      идёт встык. Список выравнивается по сырым байтам `Item` (общие голова и хвост + LCS):
      оставшийся `Item` не трогается, изменённый на месте правится рекурсивно,
      переставленный переезжает собственным текстом. Если `Item` в файле не столько,
      сколько увидел читатель (пустой `Item` читается в ничто), или середина слишком велика
      для таблицы LCS (больше миллиона ячеек), список пишется целиком —
      `PatchPlan::listsRespelled`, в результате сохранения — `WhyRespelled::ListOnly`.
    - **Страховка — чтение обратно.** `keepSpelling` читает результат так, как прочёл бы
      загрузчик, и требует, чтобы он сериализовался в цель (или в то, во что читается сама
      цель: ссылка без объекта держит фрагмент `#xpointer` до первого чтения). Иначе —
      отказ, и файл пишется целиком, как раньше; `SaveResult::rewritten` и `respelled`
      называют каждый такой файл с причиной, окно печатает их предупреждениями. То же при
      не-UTF-8, `<!DOCTYPE>`, починенной разметке. `Project::reading` — чтение, а не
      загрузка: ссылка разрешается только в объект, который проект уже держит, с диска
      ничего не читается и в граф ничего не попадает.
    - `SaveResult::patched` — сколько записанных файлов сохранили авторский текст. Файл,
      который и так читается как объект (проект без памяти о нём, сохранение без правок),
      не пишется вовсе.
    - **Копия берёт текст взаймы.** У клона (`AddonDocument::cloneTree`, вставка из буфера)
      файла ещё нет; `Project::lendSpelling` даёт ему текст файла-оригинала, и первая
      запись правит его. Ключ — сам объект, а не путь: копию переименовывают и переносят
      до записи. Буфер запоминает текст в момент копирования (`m_clipAuthored`).
    - **Генератор AddonDesc** читает существующий описатель в `UIAddon`, заменяет свои поля
      и сохраняет через одноразовый проект с `Remember`: памяти у того нет, и файл судится
      чтением.
    - **Оракул** — `xml_patch_corpus`: каждый `.xdb` корпуса, правки объектов в памяти
      (значение, удаление `Item`, перестановка), ноль потерянных комментариев и ноль
      переписанных файлов; плюс мутационный контроль самой страховки (план с одной
      выброшенной правкой обязан быть отвергнут).
  - **Запись атомарна**: `QSaveFile` с `setDirectWriteFallback(true)`, отказ `commit()` —
    это `SaveError` со словами файловой системы, старый файл цел. Перед записью память о
    файле стирается и возвращается только после успеха: на запасном прямом пути оборванная
    запись файл всё же рвёт, и отменённая правка не должна сойти за «не изменён». Замер: 797 файлов 75 → 133 мс (fsync на файл), а
    обычное сохранение пишет единицы. Переименование рвёт жёсткие ссылки и меняет
    владельца — сказано в руководстве пользователя. Гейт сбоя — `addon_document::
    aSaveThatCannotFinishLeavesTheFileThatWasThere` (`RLIMIT_FSIZE`, только Linux).
- **`saveTreeAs(root, newRoot)`** — bulk-копирует дерево, рефлексивно ребейзит `directory`
  каждого объекта и `TextRef` (virtual `rebasePaths`) — включая переданные `unsaved`, то
  есть созданные в редакторе и ещё не записанные, — переводит на новые пути ключи обеих
  карт (`moveGraph`) и записывает XDB изменённых объектов. Отвечает
  `std::expected<SaveResult, SaveAsRefusal>`; значение всегда `ok()`. При любом отказе
  проект там же, где был: если копия сделана, а изменённый файл в неё не записался
  (`WriteFailed`), граф переводится ОБРАТНО и память о файлах источника возвращается.
- **`snapshotTree(root, mirrorRoot)`** — записать то, что записал бы `saveTree`, в другое
  место, **не трогая граф**. Это не Save As: тот — переезд (копирует дерево, ребейзит
  каталоги, уводит туда сам проект), а черновик обязан писаться из-под ног пользователя и не
  оставлять следов в том, что он правит. Зеркало всегда целое (`SaveScope::Everything`) и
  пишется прямым `QFile` с проверкой `flush()`: fsync на каждый файл по таймеру в потоке
  интерфейса черновику не нужен. Меняется только МЕСТО файла: он ложится по тому же
  пути относительно зеркала, что имеет относительно `location()`, а относительные href
  (их по-прежнему считает `emitRef` от собственного каталога объекта) внутри зеркала остаются
  верными. Объект вне `location()` считается и пропускается, а не пишется в угаданное место.
  Единственный потребитель — `app/autosave.h` (§8).
- Движок развязан с ФС через колбэки `SaveCtx`/`LoadCtx`
  (`emitRef`/`resolveRef`/`onTypeMismatch`). In-game (`/`-префикс) href → null.
- **`io::GameResources`** резолвит in-game href (`/…`) относительно корня игры. Ниже него
  — **`ResourceFallback`**, слой последней надежды: клиент держит бо́льшую часть интерфейса
  в `.pak`, поэтому `/Interface/…` не отвечает ни один файл на диске. Реализация
  (`io/pak_resources.h`) материализует запись пака в файл пользовательского кэша и, для
  текстуры, **синтезирует выброшенный компилятором дескриптор** вокруг геометрии, которую
  восстанавливает `io::probeTextureGeometry`. Тип возврата `resolve()` при этом не
  расширяется до байтов сознательно: ниже него всё — загрузчик, рендерер, читатель скриптов
  эмулятора, планировщик экспорта — открывает `fs::path`, да и сам граф файловый
  (`XdbObject::directory` + `file`, href через `fs::relative`). Слой ставится через
  `app::setIngameFallbackProvider` (`app/game_root.h`), а не включением, иначе 45-мегабайтный
  индекс паков линковался бы в каждый тест, который просто грузит аддон.
- **`io::PakArchive` / `io::PakIndex`** (`io/pak.h`, `io/pak_index.h`) — свой читатель zip
  вместо LibArchive: пак нужен с произвольным доступом по имени, а `extractArchive` читает
  файл целиком в память (крупнейший пак клиента — 1.8 ГБ) и идёт по записям линейно. Индекс
  держит имена одним блобом и одну перестановку, отсортированную регистронезависимо: она же
  даёт срез папки для ленивого дерева и бинарный поиск точного пути.
- **`io/cur.h`** — курсоры клиента. `readCur(std::span<const char>)` →
  `std::expected<CurImage{hotspotX, hotspotY, image}, CurError>`: СВОЙ декодер Windows `.cur`
  (ICONDIR типа 2; DIB 1/4/8/24/32 бит с AND-маской — 32-битный берёт свою альфу, если она не
  вся нулевая; PNG внутри — через `QImage`). Декодер нужен, потому что
  читатель `.ico/.cur` из Qt теряет hotspot — точку, на которую указывает курсор. Вход недоверенный (паки игры):
  каждая длина сверяется с байтами ДО чтения, отказ — значением (`Truncated` / `NotACursor` /
  `NoImage` / `UnsupportedImage`). `kClientCursors` (22 стема `Interface/System/Cursors/*.cur`
  из `Interface.Mini.pak`), `clientCursorStem(alias)` (без учёта регистра) и
  `clientCursorHref(stem)` — header-only, чтобы эмулятору, которому надо знать лишь, ЕСТЬ ли
  у клиента курсор с таким именем, не тянуть декодер. Что алиас скрипта — это стем файла,
  вывод, а не факт доков, и записан как вывод.


---

## 7. Рендеринг (`render/`)

`render/` — чистый, header-only и (в основном) независимый от Qt-виджета, чтобы юнит-тестить.

- **`layout.h`** — порт `MonoControl.CalculatePosition`: превращает поддерево виджета в
  прямоугольники виртуального пространства. По оси `Align` (LOW/HIGH/BOTH/CENTER/LOW_ABS)
  мапит `Pos`/`Size`/`HighPos` в позицию+размер (флип отрицательного размера). Даёт `Layout`
  из `fills` (квады слоёв цветные-или-текстурные, с blend-режимом), `outlines` (вайрфрейм
  редактора — рисуется только при правке и только при включённом «Вид ▸ Рамки виджетов»,
  `render::Wireframe`; прогон и `--screenshot` его не рисуют никогда, но сами прямоугольники
  в раскладке остаются: по ним считается камера вписывания), `texts`, `picks` (границы для хит-теста) и `selected`/`selectedParent`. Плюс
  обратная математика `moveAxis`/`resizeLowEdge`/`resizeHighEdge` для правки на холсте.
  **`WIDGET_ALIGN_LOW_ABS` меряется в реальных пикселях:** `render::PixelScale{pixelsPerUnit}`
  в `LayoutOptions::pixelScale` — сколько реальных пикселей в виртуальной единице, и у такой
  оси `Pos` И `Size` раскладываются как пиксель / ppu («местоположений и размеров» —
  `GetPosConverterParams`). Масштаб принимают `calcAxis(p, start, end, PixelScale = {})`
  (на объявлении `AOUI_PRE(ppu > 0)`), `containerViewport`, `elementExtent`, `elementRect`,
  `rebaseAxis`, `smartAxis` и `smartPlacement`. Деление на 1 точное, поэтому редактор и прогон
  в стартовом окне побайтово одинаковы (offscreen-снимки совпадают по `cmp`). Это число, а
  не хук `RunHooks`: оно — свойство ЭКРАНА, а не взятое у прогона, и едет вместе с
  виртуальным размером, которому принадлежит (`RenderView::setRunScreen`, §8;
  `SandboxLayout::pixelScale()` из `ScreenGeometry`).
- **`inherit.h`** — порт `Editor/Item.cs`: резолвит **prototype inheritance** (виджет
  наследует любое null-поле — компоненты `Placement`, `BackLayer`, `FrontLayer`, `Priority`,
  слои-состояния кнопки — вверх по цепочке `Header.Prototype`), **Priority**-порядок
  (стабильный по возрастанию), **WidgetSizing** (`INTERNAL` → 45×15; `CHILDREN` → по
  `sizingWidget`-ам) и **effective children** (свои + под-объекты вроде рамки контейнера /
  кнопок скроллбара / кнопки слайдера + унаследованные дети). `layout.h` это потребляет, так
  что превью совпадает с игрой для прототип-аддонов. Каждый резолвер идёт вверх по цепочке
  через один cycle-guarded range `prototypeChain(w)` (гард `kMaxPrototypeDepth` в одном месте).
- **`io/dxt.h` + `io/texture_loader.h`** (формат файла, поэтому в `io/`) — декод DXT1/3/5 в `0xAARRGGBB` и Allods `.bin`-формат
  (2-байтный zlib-заголовок + **raw-deflate** от `[8-байтный mip-заголовок + DXT-блоки]`,
  инфлейт через `inflateInit2(-MAX_WBITS)`).
- **`text.h` / `stylesheet.h` / `font_alias*.h`** — резолвят text/button/container-виджет в
  строку + стиль: читают UTF-16 формат-файл, парсят XHTML, подставляют плейсхолдеры
  `<r name>` из локальных `TextValues` или `textsGroups` аддона, применяют CSS-`class`, потом
  inline-атрибуты, и мапят имена шрифтов через таблицу `WidgetFontAlias` на вшитые TTF.
  (Рендер текста — **сверх** оригинала, который текст не рисует.)
  **Таблица стилей игры** (`game_stylesheet.h`, ресурс `resources/styles/Game.(WidgetCss).xdb`
  — тот, что оригинальный редактор кладёт в `Docs/`) лежит ПОД таблицей аддона:
  `contextFromAddon` строит `buildStyleSheet(css, gameStyleSheet())`. Формат-файлы зовут её
  классы ИМЕНАМИ ЭЛЕМЕНТОВ: корень `<header>` / `<button>` / `<body>` — самый широкий класс
  (под `class` и под атрибутами), вложенный `<tip_red>` / `<Neutral>` — пролёт в стиле класса,
  неизвестное имя прозрачно. Каждый текст начинается с класса `default`. Голый
  `TextContext{}` таблицы не знает и рисует как раньше — на этом стоят сьюты.
  **Пробелы разметки — как в HTML:** серия пробелов, табов и концов строк в тексте формата
  — один пробел, в начале строки — ни одного; строку рвёт только `<br/>`. Подставленное
  значение `<r>` — данные, его не трогают. (Строка UniverseMeter `<r name="Index"/>. ⏎⇥<r
  name="Name"/>` в игре — «1. Имя» в одну линию.)
  **Девятисегментный слой без середины** (`Layout.MiddleX`/`MiddleY` = 0 при ненулевых
  краях) — это два края из одной картинки: игра рисует края и ничего между ними
  (`nineSliceWindows`, `quad_geometry.h`). Кнопка списка UniverseMeter (8 + 0 + 24 на ширине
  90) иначе закрашивает подпись под собой швом текстуры.
  **Незаданная подпись** кнопки/контейнера (`TextContext::caption`): при правке — сам тег
  (подсказка автору), в прогоне — пусто, как в игре.
  **Стиль `<rs class>` — по пролёту, а не на весь виджет:** `ResolvedText::spans`
  (`TextSpan{start, length, style}`) несёт пролёты, только когда стили вдоль текста
  РАЗНЫЕ. Нет пролётов, пролёт без класса или один стиль на весь текст — это стиль
  виджета, `spans` пусто, и текст рисуется прежним `drawText` ни на пиксель иначе; иначе
  `rasterizeTextImage` строит один `QTextLayout` с `FormatRange` на пролёт. Символы берут
  своё (шрифт, размер, цвет, жирность, курсив), текст вне пролётов — корневой стиль, а
  блочное (выравнивание, перенос, обводка, тень) — от первого классового пролёта.
  Вложенный `<rs>` начинается со стиля вокруг себя; `SetClassVal` перекрашивает один
  пролёт.
- **`RunHooks`** (`layout.h`) — всё, что прогон отвечает холсту, ОДНИМ значением:
  `buttonVariant`, `backgroundColor`/`foregroundColor`, `backgroundTexture`/
  `foregroundTexture`, `containerState`, `textScale`, `turn` (было `rotation`: теперь
  `std::function<Turn(const Widget&)>` — угол, охват и точка, `render/turn.h`). Лежит в
  `LayoutOptions::run`, собирается `AddonRuntime::canvasHooks()`, ставится единственным
  сеттером `RenderView::setRunHooks` и снимается `{}`. Каждый хук захватывает прогон,
  поэтому наполовину очистить набор нельзя — см. §11. Масштаб пикселя в набор не входит
  (см. `layout.h` выше).
- **Поворот** (`Rotate` / `PlayRotationEffect`) — `ColoredRect::rotation`, радианы против
  часовой стрелки вокруг центра виджета (даже если текстура его не заполняет).
  Поворачиваются только `WidgetLayerSimpleTexture`, зато все слои виджета — BackLayer,
  FrontLayer и лицо кнопки в её состоянии (`addButtonState` принимает тот же `LayerDraw`;
  карточка `Rotate`: «поворот текстур на всех слоях»). Девятислойки, анимированные, текст и
  дети — прямо; детей уносит только поворот поддерева ниже. Повёрнутая
  текстура режется своей рамкой при любой политике, которая вообще режет, если виджет
  не сказал `clipContent=false`; окно предков — как обычно. Геометрия — в
  `quad_geometry.h` (проверяется арифметикой, без GPU), веер вершин — `appendTurnedQuad`.
  `addLayerPtr` принимает `detail::LayerDraw` — именованные поля вместо семи позиционных
  (два float и четыре optional переставлялись бы молча). Угол 0 — прежняя геометрия
  побайтово. Путь собственного поворота не тронут и закреплён побитово:
  `test_layout_pick::anOwnTurnKeepsItsVertexFloats` держит hex-float'ы вершин, записанные
  v0.30.0 (негативный контроль: `rotatedQuad`, переписанный в аффинной форме `c*x+s*y+t`,
  его роняет, а 32 теста с допуском проходят).
  **Поворот поддерева** (`RotateWithChildren` / `PlayRotationWithChildrenEffect`, «со всеми
  его дочерними виджетами») — `Turn::reach == TurnReach::Subtree`. `layoutNode`/`layoutInto`
  несут поворот предка вниз как `clip` (`std::optional<Affine2> carried`); поворот поддерева
  на самом виджете компонуется под ним вокруг своей точки (запомненной `RotateWithChildren`
  или живого центра). Несут его `ColoredRect::carried` и `LayerDraw::carried`;
  `turnedQuad(r, pivotBox, radians, carried, …)` (`render/quad_geometry.h`) применяет сперва
  свой поворот, потом перенос (`carriedQuad`); по нему рисует `appendTurnedQuad` в обоих
  рендерерах и по его охвату отбраковывает `addLayerPtr` — одна цепочка, так что отбраковка
  не выкинет видимый квад. Переносятся все `WidgetLayerSimpleTexture` виджета, лицо кнопки
  тоже («вращается лишь геометрия layer-ов»; «проверен лишь на panel и button»): девятислойки
  (у них нет одного квада) и текст стоят прямо, пики сохраняют исходные прямоугольники. Повёрнутый или перенесённый слой режется своей (неповёрнутой) рамкой,
  если `clipContent ≠ false` и политика не `Ignore` (карточка: «да и у дочерних»), —
  ребёнок, вынесенный за свою рамку, исчезает. **Почему аффинная карта:** два поворота
  вокруг разных точек дают поворот вокруг третьей, а при взаимно гасящихся углах — чистый
  сдвиг; замкнуто под этим только аффинное отображение.
- **Масштаб текста** (`SetTextScale` / `PlayTextScaleEffect`) — `TextItem::scale`, 1.0 у
  всего, кроме TextView (хук не спрашивается ни у кнопки, ни у поля ввода).
  `render::textQuad` масштабирует прямоугольник текста вокруг центра виджета: карточка
  поддерживает только строго центрированный текст, и для него это ровно место глифов.
  Растр один и растягивается квадом — то «размыливание», о котором предупреждает
  карточка. Масштаб 0 (и отрицательный), NaN или бесконечность — квада нет.
- **`offscreen.h`** — `OffscreenRenderer` рендерит color-quad-вид `Layout` в `QImage` чистым
  offscreen-QRhi (`beginOffscreenFrame` + texture render target + `readBackTexture`), без
  окна/swapchain. Backend-агностичен; `valid()` = false, когда бэкенда/контекста QRhi нет
  (см. [Тестирование](#9-тестирование-и-headless)).

---

## 8. App-слой (`app/`)

App-слой разложен на компоненты: `MainWindow` — **координатор** (хостит доки, строит
меню/тулбары, проводит компоненты сигналами), а состояние и когезивные куски вынесены в
отдельные классы, общающиеся с окном через сигналы. Так окно свелось к оркестрации, а не к
2000-строчному god-объекту.

Что выносится классом, а что — соседним файлом. Кусок, который живёт своим состоянием и
говорит с окном парой сигналов (`RecentFiles`, `OutputLog`, `InlineTextOverlay`,
`AddonFileWatch`), — класс: его можно проверить отдельно, и окно теряет поля. Кусок,
который в основном дёргает само окно — черновики, поиск, точки останова, память об аддоне,
раскладка, — остаётся методами `MainWindow` в своём `MainWindow_*.cpp`: класс с «дверью» в
окно унёс бы поля, но связность оставил бы прежней. Длинное построение (конструктор, меню,
локатор, загрузка аддона) — оглавление из именованных шагов; порядок шагов — часть
поведения, и резать его нужно дословно (`conventions.md`, «Длина функции»).

- **`AddonDocument`** (`QObject`) — **владелец графа** открытого аддона: `io::Project`, его
  корень, созданные в редакторе объекты и архив-дир, плюс буфер обмена виджетов. Выполняет
  чистые модельные операции (`load` / `saveTree` / `saveTreeAs`, `cloneTree` глубокого
  копирования поддерева, сериализация/материализация буфера, `own`) и **не содержит UI**.
  `MainWindow` рулит им и после каждой правки обновляет виды одним `refreshViews()`
  (дерево + корень инспектора) плюс `resetCanvas()` только при загрузке другого аддона —
  так in-place-правка больше не ре-фитит холст, а «забыть обновить вид» становится нечем.
- **`autosave.h` / `DraftStore`** — черновик несохранённого. Стоит на
  `Project::snapshotTree` (§6) и хранит его в своей папке под ключом `sha256(location)` —
  той же конвенцией «по аддону», что guides/treeFlags/breakpoints/watches/session, только
  каталогом, а не ключом `QSettings`. **Два вида черновика возвращаются по-разному, и
  асимметрия настоящая:** текст скрипта отдаётся в буфер (`ScriptEditor::restoreDraftText`)
  и не трогает ни одного файла, а граф — дерево файлов, подложить его некуда, поэтому
  восстановление ПИШЕТ, сняв перед этим резервную копию, и окно тут же предлагает откат.
  Замерено: снимок ModernUI (332 файла) — 56 мс, ровно цена Ctrl+S.
- **`CorpusPanel`** (`QWidget`) — корпус аддонов, гоняемый **подпроцессами**: собственный
  бинарь редактора с теми же ключами, что у `cli_emulate_corpus`. Не ради изящества:
  эмулятор крутится в потоке GUI и паркует остановку во вложенном `QEventLoop`, так что
  прогон набора внутри процесса заморозил бы окно и умер бы с первым упавшим аддоном.
  Панель не владеет документом — «Отладить это» уходит сигналом
  (`debugRequested`) в окно, которое открывает аддон и взводит точку останова на ошибке.
  Сравнение с базлайном — тот же header-only `emu::compareToBaseline`, что у CLI. Мир
  прохода (`CorpusPanel::World`) — ровно два мира корпусных гейтов: обычный и рейд с боссом
  на 2400 тиков (встроенные `world_raid` и `scenario_raidboss` по пути ресурса `:/emu/…`);
  `argumentsFor` вынесен, чтобы сьюта держала аргументы рейдового прохода теми же, что у
  `cli_emulate_corpus_raid` (из окна рейдовый гейт раньше не воспроизводился вовсе).
- **`io/text_diff.h`** — построчный диффер (Myers с потолком на число правок). Один на три
  вопроса: что потеряю при закрытии, что переписал инструмент на диске, что в черновике
  такого, чего нет в файле. **NB читать `.lua` для сравнения только через
  `io::readLuaText`:** половина корпуса пишет скрипты в cp1251, и `fromUtf8` объявил бы
  изменённой каждую строку с кириллицей.
- **`graph_commands.h`** — структурный undo: `AttachWidgetCommand` / `DetachWidgetCommand`
  (снапшот всего `Children` родителя, паттерн `ReparentCommand`). Модель: **граф в памяти —
  истина, диск пишется на Ctrl+S**; quick-add/клоны получают имена файлов при рождении
  (реестр занятых имён `AddonDocument::fileTaken`/`claimFile` — `fs::exists`-пробы одни не
  работают при отложенной записи), а `PropertyModel::switchObject` двигает инспектор, не
  стирая стек. Инвариант безопасности указателей: всякий `loadProject` чистит стек, поэтому
  операции, оставшиеся на save+reload (createWidgetFile, extract, rename, import-reference),
  автоматически отсекают устаревшие команды. Чистота стека = индикатор несохранённого
  (`[*]` в заголовке, промпт при закрытии).
- **`ObjectTreePanel`** (`QWidget`) — дерево объектов: `QTreeWidget` + фильтр + карты
  item↔object; строит эффективных детей (`render::effectiveChildren` для виджетов — так
  видны унаследованные + под-объект-дети с прототип-стилизацией) и превращает выбор в сигнал
  `objectSelected(XdbObject*)`; `MainWindow` разводит его по инспектору/канвасу/докам.
- **`PlacementToolbar`** (`QToolBar`) — Align/Sizing/Pos/Size/HighPos на ось для выбранного
  виджета; знает только как прочитать placement в контролы и собрать обратно, а на правке
  эмитит `placementCommitted(w, before, after)` — окно делает из этого один undo-шаг.
- **`perspectives.{h,cpp}`** — раскладка окна **на каждое дело**, а не одна на сессию:
  `enum class Perspective {Editing, Running, Stopped, Profile}` поверх ADS-перспектив
  (`CDockManager::addPerspective/openPerspective/save|loadPerspectives`). Три решения,
  которые не видны из кода: **ключи латиницей и не через `tr()`** (раскладку, сохранённую
  под русским интерфейсом, надо открыть под английским — та же грабля, что была у трёх доков
  с объектным именем из переведённого заголовка); **`switchPerspective` сперва фотографирует
  уходящую** (`addPerspective` = «сохранить текущее состояние под этим именем») — без этого
  ADS честно возвращает то, что засидировали мы, и теряет всё, что пользователь сделал сам
  (негативный контроль на это есть в `test_docks`); **сидирование строит только недостающие**
  и возвращает экран как было, потому что построить перспективу = разложить настоящее окно и
  сфотографировать его, другого API у ADS нет. `openPerspective` — это `restoreState`, а
  значит панель, появившаяся позже сохранённой раскладки, остаётся **без док-области** —
  поэтому окно после каждого переключения зовёт `rehomeUnassignedDocks()` (`dock_util.h`
  объясняет, чем грозит бездомный док). Следование за прогоном (`ui/perspectiveFollow`) и
  видимость тулбара `debuggerToolbar` — на стороне `MainWindow`; принятое упрощение — тулбары
  по перспективе, БЕЗ per-perspective `QMainWindow::saveState`.
- **`TreeIcons`** — рисованные per-type иконки дерева (glyph + accent-цвет, кэш по имени типа).
- **`RenderView`** — это **`QRhiWidget`**. Переопределяет `initialize(cb)` (строит
  пайплайны/буферы, под гардом `if (m_rhi != rhi())`), `render(cb)` (строит вершины каждый
  кадр из живого `Layout`, рисует) и **`releaseResources()`** (освобождает все QRhi-ресурсы
  до подмены инстанса QRhi — что происходит, когда ADS-док отстёгивают/пристёгивают между
  top-level окнами). Включён 4× MSAA (`setSampleCount(4)`); каждый пайплайн берёт sample
  count из `renderTarget()->sampleCount()`. Сам `render()` — оглавление кадра: фазы
  (`beginFrame` → `layOutFrame` → `foldRepeatGhosts` → `settleCamera` → `appendContent` →
  оверлеи → `appendLabels` → `submitFrame` → `finishFrame`) — приватные методы, а кадр едет
  между ними в `FrameBuild`. `settleCamera` стоит раньше всего, что читает `m_zoom`.
  Геометрия оверлеев редактора (шахматка, усы привязок, снап-линии, рамка, сетка,
  направляющие, замер по Alt) — чистые функции в `render/overlay_geometry.h` со своей
  сьютой `overlay_geometry`; холст решает только, когда их рисовать.
  - **Оговорка GL-бэкенда:** OpenGL-бэкенд QRhi **не** доставляет fragment-stage uniform-
    буферы (binding ≥ 1). Поэтому nine-slice tiled-шейдер передаёт параметры **per-vertex
    атрибутами** (расширенная 19-float вершина) с `flat`-varyings, а не fragment-UBO. Так же
    едет и флаг слоя `Grayed` — последним float'ом КАЖДОЙ вершины (плоской 9-float и
    tiled), поэтому обесцвеченный квад склеивается в прогон с соседями.
    Режимы смешивания (`BlendMode`, `makeBlend`) на premultiplied-цвете: ALPHABLND —
    One/OneMinusSrcAlpha; ADD/HIGHLIGHT — One/One; MULTIPLY — DstColor/OneMinusSrcAlpha;
    REPLACE — One/Zero. Каждый вид квада в каждом режиме — свой пайплайн (`DrawPipe`, 12
    штук), оба рендерера строят их одной `makeDrawPipelines`.
  - Взаимодействие мышью — в **device-пикселях** (`× devicePixelRatioF()`): pick, drag-move,
    восемь resize-хэндлов и live hover/pushed-превью кнопки. Hover непрерывно следит за
    курсором (`setMouseTracking(true)` — как оригинал перерисовывает hover каждый кадр).
  - **Прогон на холсте.** `setRunHooks` — единственный сеттер всего, что прогон отвечает
    холсту (`render::RunHooks`, §7): `MainWindow::attachCanvasToRun` ставит
    `run.canvasHooks()`, `resetCanvas` снимает `{}`. `setRunScreen(std::optional<RunScreen>)`
    — экран ПРОГОНА, пока тот на холсте, одним значением `RunScreen{virtualSize, scale}`:
    раскладывать граф в собственном разрешении холста нельзя — прогон раскладывает и ищет
    цель клика в своём (1920×1080 по умолчанию), и окно, привязанное к правому или нижнему
    краю, рисовалось не там, куда попадал его клик; а `scale` (`render::PixelScale`, §7) —
    чтобы LOW_ABS холста стоял там же, где у прогона. Значение строит ОДНА
    `runScreenOf(const emu::AddonRuntime&)` (`app/mainwindow_detail.h`) для обоих мест вызова
    — привязки к прогону и `EmulatorSession::screenResized` после ресайза. Пока экран прогона
    стоит, «вписать» берёт весь экран (`render::fitFrame(…, FitFrame::WholeScreen)`), а не
    `contentBounds`, и `m_fitFollowsViewport` перевписывает при смене размера холста, пока
    камеру не тронули руками (Ctrl+колесо, пан, `setZoom`, `centerOn`, скроллбары; простое
    колесо в Play уходит аддону и камеру не трогает). `setRunCursor(
    std::optional<QCursor>)` — курсор прогона; носится только в Play (`applyCursor` на смене
    режима), в правке — стрелка редактора. Ключ кэша растров
    текста включает пролёты `<rs>` (границы, шрифт, размер, цвет, жирность, курсив):
    `SetClassVal`, перекрасивший один пролёт, иначе оставил бы старую текстуру. В режиме
    Play Enter, Esc, Tab и Shift+Tab уходят прогону сигналом `playControlKey`
    (`app/play_keys.h`): `focusNextPrevChild` не отдаёт Tab цепочке фокуса Qt,
    `ShortcutOverride` не отдаёт Esc/Enter горячим клавишам окна, а Enter, когда
    клавиатуру не держит ни одно поле, открывает строку «Чат:» дока — как Enter в клиенте.
- **`PropertyModel`** — `QAbstractItemModel` над рефлексивным деревом `PropertyNode`. Правки
  идут через `setter` каждой ноды; `QUndoStack` пишет `SetPropertyCommand` / `SetRefCommand`.
  Указатели объектов едут через `QVariant` по зарегистрированному метатипу
  (`Q_DECLARE_OPAQUE_POINTER`/`METATYPE`), не `reinterpret_cast`.
  - **Мультивыделение.** `setPeers(objects)` даёт модели объекты, выделенные на холсте
    ПОМИМО инспектируемого. Тогда дерево строк подрезается до путей, которые есть у всех
    (`pruneToCommonRows`), расхождения помечаются полем `differsAcrossSelection` узла —
    один раз на пересборку, а не на перерисовку, — и правка пишется командой
    `SetPropertyOnManyCommand` через `applyValuesOn`. Именно через неё, а НЕ макросом из
    N обычных команд: те ходят через `applyValueAt`, который ретаргетит инспектор на
    названный объект, и N подряд оставили бы его на последнем peer'е. Ref и коллекции над
    мультивыделением намеренно не редактируются (href разрешается относительно каталога
    одного объекта, откат вектора — снимок одного объекта).
- **`PropertyDelegate`** даёт редакторы (enum/bool-комбо, ref-комбо + browse-load, файл-
  браузер, цветовые компоненты).
- **`Dialogs`** — `NewAddonDialog`, `NewWidgetDialog`, `UnsavedDialog`, `DiffTextDialog`,
  `DocumentStatsDialog`. **Заголовок не включает `app/doc_stats.h`** — тот тянет полные
  заголовки модели, и moc, увидев их, инстанцирует `QMetaTypeId<XdbObject*>` до
  `Q_DECLARE_METATYPE` из `PropertyModel.h` (та же ловушка, что описана в
  `ObjectTreePanel.h`); тип объявлен вперёд.
- **`CanvasMinimap`** — навигатор. Живёт ребёнком `RenderView`, а не соседом в сетке
  холста: плашка выделения уже доказала, что обычный QWidget оттуда компонуется поверх
  QRhi-поверхности. Рисует `RenderView::picks()` последнего кадра, а не собственную
  раскладку, — своя разошлась бы с холстом на всём, что холст учитывает («глаз»/«замок»
  дерева, изоляция, состояние кнопки, контейнеры прогона). Перерисовывается по сигнатуре
  (число пиков + габариты + камера), потому что сигнал `contentPainted()` приходит на
  КАЖДЫЙ кадр, а форма с анимированным слоем рисуется без остановки. Геометрия
  сохраняется, только если её кто-то выбрал: `hide()` в конструкторе шлёт `QHideEvent`,
  и безусловное сохранение записывало бы «родильные» 0,0 ДО первого чтения настроек.
- **Ввод игрока в прогоне** — всегда через `AddonRuntime` и потому всегда в журнале.
  Строка «Чат:» дока → `EmulatorSession::sendChatLine`, «Окно:» (Авто,
  `EmulatorSession::kWindowPresets`, «Другое…») и меню «Эмулятор ▸ Игровое окно» →
  `EmulatorSession::chooseStartWindow` (`setStartWindow` и, если прогон идёт,
  `resizeScreen`); обе — всем участникам набора (окно у них одно).
  Стартовое окно — настройка сессии (`emu/startWindow`, «ШxВ» или нет ключа = Авто;
  пишет `MainWindow::saveEmulatorState`): `launch()` без журнала и `startTogether()` зовут
  `applyStartWindow()` после загрузки — ресайз, как у `--screen`, поэтому он в журнале.
  «Авто» — `emu::ScreenGeometry::startWindowFor(монитор)`, монитор даёт
  `MainWindow::monitorPixels()` (физические пиксели) перед каждым стартом; меню
  «Эмулятор ▸ Игровое окно» строится на `aboutToShow` из того же состояния сессии. Кнопки «Ударить», «Вылечить», «Бафф» и новая «Стак»
  зовут `AddonRuntime::poke`, кнопка события — `AddonRuntime::fireEvent`: раньше они били
  мимо журнала, и прогон, в который тыкали, повторялся как прогон, в который не тыкал
  никто. В CLI `--screen WxH` — ресайз на нулевой секунде, записанный в журнал (повтору
  флаг не нужен); справка `--emulate` — константа рядом с таблицей флагов, и
  `static_assert(namesEveryFlag(…))` роняет сборку, если принятый флаг в ней не назван
  (`--game-root`, `--baseline` и `--write-baseline` принимались релизами, а справка о них
  молчала). В MCP — `run_chat` (строка от лица игрока, ответ прогона из транскрипта) и
  `run_resize` (отвечает тем, что аддон теперь прочтёт из `GetPosConverterParams`).
- **Системное имя аддона** — `emu/addon_identity.h`: `userAddonSysName(addon)` =
  `"UserAddon/"` + папка дескриптора (у графа в памяти папки нет — тогда `Name`), по
  карточке `GetAddonSysName` («для пользовательских вычисляется как "UserAddon/" +
  FOLDER_NAME»). Им говорят `GetAddonSysName`, `ADDON_NAME`, `widget:GetAddonName`,
  `GetDebugInfo`, `GetAddonInfo` (спрашивается по системному имени; `rawSysName` — имя
  дескриптора), `SCRIPT_ESCSEQUENCE_CLOSE {addonName}` и соседи в `AddonSet`
  (`Member::sysName`, `GetAddonMainForm`); имя дескриптора оставлено только
  `common.GetAddonName`. Наружу — `AddonRuntime::addonSysName()` и
  `AddonRuntime::heldEscLocks()`. **План вехи говорил обратное** — что `ADDON_NAME` и
  `widget:GetAddonName` остаются голыми; опроверг его живой корпус (QuickTeleport, Analyzer,
  TargetMountHP падали в WidgetCore), доказательство записано: SampleCommon
  `AddonBase.lua:144` — `Global("ADDON_NAME", common.GetAddonSysName())`, а
  `WidgetCoreUserMods.lua:112` — `assert(widget:GetAddonName() == ADDON_NAME)`. Раз имя —
  папка, архив распаковывается в `<temp>/<стем архива>/` (`io::addonExtractionDir`, одно
  определение на GUI и CLI), а не в случайную временную папку.
- **Повтор журнала стоит там, где стоял записанный прогон.** Заголовок журнала раньше
  писался и не читался никем: и CLI, и док повторяли в том, что было настроено у них, и
  журнал рейда повторялся в мире по умолчанию как ДРУГОЙ прогон под тем же именем.
  `emu/journal_setup.h`: `applyJournalHeader(header, RunOptions&, ReplayGiven{fixture,
  common})` → `std::expected<std::vector<QString> /*реплики*/, QString /*отказ*/>`, где
  `Given {ByJournal, ByCaller}` — кто назвал. Правила: мир — из заголовка (пусто —
  встроенный; не читается — отказ; мир, названный вызывающим, не равен журнальному — отказ
  «different world»: повтор в другом мире не повтор); стартовое окно (0×0 — не записано;
  размер, которого у окна быть не может, — отказ); папка CoreScripts — названная вызывающим
  выигрывает (это путь на ЭТОЙ машине), иначе заголовка, если она здесь есть, иначе
  настроенная плюс реплика; пустой заголовок — никакой. CLI читает `--replay` вместе с
  флагами; `--scenario`, `--screen` или чужой `--fixture` при `--replay` — код 2. В GUI
  `EmulatorSession::launch(addon, const emu::InputJournal*)` под `start` и `startReplay`
  применяет заголовок ДО создания рантайма, и отказ доходит до лога окна.
  `AddonRuntime::replay` копирует каждую применённую строку (и `scenarioJson`) в свой
  журнал — журнал, сохранённый после повтора, равен повторённому (раньше он был пуст);
  `note()` во время повтора по-прежнему выключен, так что удвоения нет. Попутный дефект:
  `startReplay` ставил паузу через `pause()`, а та пишет в журнал уход курсора с холста —
  теперь таймер останавливается и состояние ставится в Paused без этой записи.
- **Курсор прогона** (`common.SetCursor`). Эмулятор хранит алиас (`emu::cursorAlias`), а
  картинку ему знать незачем: `hostSetCursor` даёт реплику StandIn только на алиас, которого
  у клиента нет (`clientCursorStem`, §6), — и один раз. `app/run_cursor.h`: `RunCursors`
  (кэш по стему; `GameResources::resolve(clientCursorHref)` — россыпь, потом паки; нет игры
  или файла — `fallbackShapeFor(alias)`), принадлежит `EmulatorSession` (`runCursor()`).
  `MainWindow::syncRunCursor()` зовётся после каждого кадра и каждого ввода и трогает холст,
  только когда алиас сменился; `resetCanvas` курсор снимает. `RunReport::cursor` попадает в
  JSON, только если он не `"default"`: `compareToBaseline` считает односторонний ключ
  изменением, и иначе разошлись бы все прежние базлайны.

### 8.1 Стек редактора скриптов и LSP

- **`ScriptEditor`** (док «Скрипты») — координатор: список файлов, кодировки
  (байт-сохраняющие сохранения), проверка имён виджетов, и вся проводка LSP-функций в UI.
  Конструктор — именованные шаги в порядке вызова (`buildToolbarAndViews`, `wire*`); виджеты,
  буфер и список файлов — в `ScriptEditor.cpp`, проводка lua-language-server (`wireLsp*`,
  `wireQuickFixBulb`) — в `ScriptEditor_lsp.cpp`; с ней там же, в прежнем порядке, стоят три
  мелочи, стоявшие среди неё в конструкторе: таймер обхода Ctrl+Tab, память зума основного вида
  и позиция последней правки.
  Сплит — второй `CodeEdit` на **тот же `QTextDocument`** (undo/сохранение общие).
- **`CodeEdit`** — сам редактор: жёлоб (номера/фолдинг/закладки/полоски валидатора/полосы
  изменённых строк/лампочка), автопары, автоотступ, мультикурсор (у каждой точки своё
  выделение; блочных выделений нет), операции со строками, camel-case,
  сниппет-сессии, метки скроллбара (вендоренный контроллер Qt Creator). Про LSP не знает —
  только эмитит сигналы-контексты (`completionTriggered`, `definitionRequested`, …).
  Операции со строками работают по СТРОЧНЫМ ПРОЛЁТАМ (`cursorLineSpans()`), а не по
  курсорам, и `moveLines` переносит соседнюю строку, а не выделенную: так текст выделения
  не переписывается и метки, которые за ним едут (точки останова), остаются на месте.
  Ctrl+D перехватывается в `event(ShortcutOverride)`: у окна на тех же клавишах
  «Дублировать виджет», а Qt при двух совпавших шорткатах не стреляет ни одним.
- **`app/snippets.h`** — определения сниппетов (встроенные + пользовательские в QSettings)
  и **парсер плейсхолдеров** (`$n`/`${n:default}`/`$0`, экранирование) с группировкой
  стопов; движок сессии живёт в `CodeEdit::insertSnippet` (зеркала = мультикурсор).
  LSP-дополнения с `insertTextFormat=Snippet` идут через тот же парсер.
- **`app/LspClient`** — минимальный LSP-клиент поверх stdio (Content-Length, кап 64 МБ):
  **мультидокумент** (didOpen всех скриптов фоном, активный указатель для позиционных
  запросов, версии и shadow-текст на uri), **инкрементальный sync** (префикс/суффикс-дифф,
  суррогатно-безопасный — `LspClient::diffChange`, юнит-тесты), completion/hover/definition/
  references/documentSymbol/signatureHelp/rename/codeAction/executeCommand/formatting/
  semanticTokens/documentHighlight/inlayHint, `workspace/applyEdit` от сервера,
  `$/progress`, и жизненный цикл `Off/Starting/Ready/Failed` с авторестартом (бэкофф,
  до 3 попыток; документы переоткрывает обработчик `serverReady`). Все входные данные
  сервера клампятся на границе доверия.
- **`io/lsp_stubs.h` + `aas --api-stubs`** — LuaCATS-стабы всего Allods API:
  `io/lua_type` читает написания типов в карточках, `io/api_card` — одну карточку
  (владелец; арность из объявления или из заголовка, если тот называет больше
  документированных параметров; параметры; возвраты и поля возвращаемых таблиц;
  страница-шаблон у карточек эффектов), `io/luacats_stubs` собирает
  `resources/apidocs/allods_api.lua` (`---@meta`; коммитится, детерминирован) с алиасом
  `EventName`, которым типизированы параметры-события. Рантайм распаковывает файл в
  app-data по хэшу и передаёт в `Lua.workspace.library`; гейт аддонов
  (allods-lua-guidelines) вендорит те же байты. После правок `build-api-db.py`:
  `aas --api-stubs resources/apidocs/allods_api.lua --report` — отчёт перечисляет
  оставшиеся нетипизированными параметры и написания типов, которые не читает ни одно
  правило (`test_apigen` держит число нетипизированных в бюджете).
- **`app/completion_icons.h`** — иконки-глифы по `CompletionItemKind` для попапа.
- **Применение WorkspaceEdit** — `ScriptEditor::applyWorkspaceEdit`: правки последними
  вперёд; текущий буфер — одним undo-блоком, прочие файлы — `QSaveFile` (не-UTF-8
  пропускаются: сервер видел не их байты) с пере-синхронизацией серверной копии.
- **Тесты**: `tests/data/fake_lsp.py` — детерминированный фейк-сервер (все методы выше,
  маркер `+range` доказывает инкрементальный путь, `pkill` в тесте — рестарт после краха);
  `ctest lsp` гоняет клиент против него без настоящего `lua-language-server`.

---

### Фоновые задачи редактора

Вызовите `schedule(owner, Task{…})` из потока интерфейса. `app/tasks.cpp` запускает
работу через Qt Concurrent в двух пулах. Доступны три параллельных чтения и одна
операция с документом. Для повторных запросов одной панели укажите одинаковый
`key`. Новый запрос отменит прежний. Обработчики `ready` и `aborted` вызываются
в потоке интерфейса, пока жив `owner`. CLI продолжает вызывать функции ввода-вывода
синхронно.

Передавайте в `work` значения или `io::ProjectSnapshot`. Копия сохраняет связи
между объектами, в том числе циклы. Виджеты Qt, QRhi и запущенный Lua остаются
в потоке интерфейса. В длинных циклах проверяйте `job.canceled()` и обновляйте
`job.report`. Карточка читает последнее значение каждые 50 мс после первых 200 мс.

Для F5 рабочий поток собирает граф аддона и экземпляры окон клиента в
`emu::PreparedSandbox`. При запуске среда исполнения забирает граф целиком.
Повторная загрузка формы всегда создаёт новый экземпляр. В тесте `gui_async`
таймер с периодом 16 мс измеряет интервалы между вызовами в потоке интерфейса.
Самый длинный интервал попадает в журнал теста.

Для пакетных изменений подготовьте файлы через `FileBatch`. Вызовите `commit()`
один раз для всего набора. При ошибке или отмене до `Job::seal()` замены
откатываются в обратном порядке. Состояние открытого документа обновляйте в
`ready`. Откат рассчитан на работающий процесс и не защищает от отключения питания.
Тесты `tasks`, `addon_document` и `gui_async` проверяют отмену, копирование графа
и цепочку открытия, сохранения и запуска.

### Зависимости и совместимость

GUI и `--deps` используют общий план изменений. Разбор читает `files` или
`ScriptFileRefs`, учитывает порядок при равных приоритетах и собирает дерево
`require`. Ключи `aas.sources` сопоставляют проект с хостом. Установка берёт
ZIP по SHA, читает только объявленные ресурсы и записывает SHA-256 файлов в
`aasHashes`. `execute.unpack` перечисляет файлы. Сценарии установки не запускаются.
`FileBatch` проверяет исходное содержимое и откатывает пакет при ошибке.
Тест `cli_dependencies` работает без сети. Последняя команда ниже требует
GitHub и установленного клиента. Она запускает исходный `TestTextContainer/test.lua`
и каждый из 45 закомментированных примеров `var_dump/UnitTest.lua` в отдельной
Lua-машине. Высоту контейнера, `table.isempty` и доступ к титулам по индексу 0
также проверяют автономные тесты `emu_widget`, `emu_world_wall` и `emu_world_roster`. [Описание корпуса](../tests/alfa_ao/README.md).

Для проверки смешанных строк `emu_widget` передаёт значения из Lua через
`TextContext::runtimeLines` и проверяет цвета пикселей. Тест `text` сравнивает
границы и высоту после переноса и обрезки.

```sh
ctest --test-dir build -R cli_dependencies --output-on-failure
ctest --test-dir build -R '^(text|emu_widget)$' --output-on-failure
python3 tests/check_dependencies.py build/aas ../LibAce-Allods ../oUF-Allods
tests/alfa_ao/run.sh build/aas "$GAME_ROOT/data/Mods/SampleCommon" "$GAME_ROOT"
```

## 9. Тестирование и headless

QTest-сьюты (`tests/`, гоняются `ctest`):

**Живые аддоны в сьютах — из CMake, а не из памяти.** Двадцать два приёмочных кейса
`test_emu_addon` гоняют ОПУБЛИКОВАННЫЕ аддоны, которых нет в репозитории, поэтому каждый
начинается с `qgetenv` + `QSKIP`. Переменные выставляет сборка из трёх путей:

```sh
cmake -S . -B build -DAOUI_EMU_CORPUS_DIR=/путь/к/корпусу \
      -DAOUI_EMU_COMMON_DIR=/путь/SampleCommon -DAOUI_EMU_SAMPLES_DIR=/путь/SampleAddons
```

На машине с обычным чекаутом они подхватываются сами; строка `Acceptance ladder: …` в выводе
configure говорит, что именно нашлось. Без них лестница пропускается — но пропуск теперь
решение, а не молчание: до этого ни один `AOUI_EMU_*` не выставлял никто, и эти кейсы не
бежали НИКОГДА. Так же, кэш-переменной `AOUI_PAK_DIR` (папка `data/Packs` клиента), доходит
до `pak_resources` кейс «каждая иконка мира есть в клиенте» — он читал переменную только из
окружения и потому пропускался всегда; той же переменной `test_cursor` читает все 22 курсора
клиента. Два значения — списки папок (`AOUI_EMU_ADDON`,
`AOUI_EMU_UNIVERSE`), и разделитель в них `|`, а не `;`: экранированный `\;` не переживает
`ENV ${aoui_emu_env}` (без кавычек это снова разделитель списка), и до v0.30.0 ctest получал
только первую папку каждого списка — UniverseMeter, ModernBossMod и ModernDamageMeter в гейте
не бежали ни разу. Сьюта режет по обоим символам, так что `;`, выставленный руками, читается
так же. Там же включаются ДВА корпусных гейта:
`cli_emulate_corpus` (обычный прогон против `tests/emu_corpus_baseline.json`) и
`cli_emulate_corpus_raid` (рейдовая фикстура + сценарий босса, 2400 тиков, против
`tests/emu_corpus_baseline_raid.json`) — у рейда своя поверхность ошибок, и до второго
гейта она не была записана нигде. Оба перезаписываются осознанно, ключом
`--write-baseline`, коммитом, который говорит, что сдвинулось и почему; машинные корни
корпуса и `--common` маскируются в `<corpus>`/`<common>` до сравнения.

Эталоны от 23.12.2026 рассчитаны на 43 аддона. К снимку от 22.11.2026 добавлены
11 аддонов OLDodin для 18.0 и обновлены Universe, UniverseMeter и StatManager.
[Подготовка корпуса и проверки OLDodin](../tests/oldodin/README.md) описывают
закреплённые пакеты и прогон тех же примеров на исходниках. До исправлений
эмулятора обычный и рейдовый отчёты совпадали на AAS 0.50.1 и 0.50.2.
Текущие эталоны требуют, чтобы TargetHighlighter и EffectSwitchBG проходили
оба сценария без ошибок. Здоровье корабля проверяет отдельный тест TargetShipInfo.
В эталонах остаются известные ошибки, включая отсутствие SpellCondition.lua
у AstralTargeter. Теперь аддон видит корабль и получает пустые списки бафов.
В обычном прогоне он обновляет 12 виджетов вместо 9. Для проверки старых версий
сохраните исходный снимок и используйте эталоны из тега v0.50.2.

Рейдовый мир подключает настройки из `world_default.json` через
`"options": { "useDefaultPages": true }`. Если в мире явно задать `options.pages`,
используется этот список, даже когда он пуст. Начальные 100% прозрачности
эффектов противников в тесте выбраны для проверки переключения на 30% и обратно.

В новом корпусе сохранены ревизии ModernUI `ce48cd8fc4ca`, ModernDamageMeter
`207b742e7897` (включая DetailsFramework), ModernScrollingBattleText `1a5609e60c03`
и ModernBossMod `1770ab1d7d4f`.

Исправление экземпляров виджетов тоже меняет оба отчёта. У ArcHUD при старте по-прежнему
54 виджета, после обхода реакций — 87 вместо 117: дескриптор `GroupPanel` создаёт четыре
именованных виджета, а не копирует добавленные в уже работающую панель настройки. У AucSwipe,
BagList, Mount, PostList и QuickTeleport записи в унаследованные дочерние виджеты считаются
отдельно для каждого экземпляра. У BagList меньше реакций вне экрана, а прежняя ошибка
`items` в PetsSearch2 возникает девять раз вместо тринадцати.

**Гейт — на закреплённом корпусе.** Свежее дерево сборки берёт `../emu-corpus-pinned`
(уже сконфигурированное держит папку из своего кэша, пока она есть, — переводится ключом
`-DAOUI_EMU_CORPUS_DIR=…`):
обычную папку, куда `tools/pin-corpus.sh <живой корпус> <новая папка>` скопировал каждый аддон —
git-аддоны с их выпущенной ветки (`main`, иначе `master`; игнорируемое git, но завендоренное
сборкой аддона, — из рабочей копии, только если она на той же ревизии), остальные как есть —
и записал, откуда что, в `REVISIONS.txt`. Живая ферма симлинков (`../emu-corpus`)
остаётся второй догадкой и для прогонов руками (`-DAOUI_EMU_CORPUS_DIR=…`): на ней гейт краснел
каждый раз, когда рабочая копия аддона уходила на фиче-ветку, хотя эмулятор не менялся (с
12.10 по 26.10 так стояли красными три сьюты). Перезакрепление — осознанный шаг: закрепить в новую папку, подменить ею
фиксированное имя (старую — в сторону: дерево, чья папка из кэша исчезла, молча падает на живую
ферму), перезаписать базлайны `--write-baseline` коммитом, который называет ревизии, и доказать,
что сдвиг — от аддонов: тот же корпус прогоняется бинарём прошлого релиза, и его отчёт обязан
совпасть с отчётом текущей сборки (кроме полей `_unstable`). Скрипт отказывается закреплять
аддон, рабочая копия которого не на выпущенной ревизии, если тому нужны игнорируемые git
файлы его сборки (вендоренная библиотека): пропустить их молча значило бы закрепить аддон без них.

**Чужой дрейф — своим коммитом.** Перезакрепление, которое сдвигает базлайн, — отдельный коммит,
называющий источник сдвига, а не часть вехи эмулятора: так история отличает «аддон изменился»
от «эмулятор изменился». (До закреплённого корпуса так же делали посреди вехи, снимая её базлайны
на временной копии с аддоном, закреплённым до сдвига: в v0.30.0 так
ушли `scriptsRun` 45 → 46 и `personalClaims` 2 → 11 (рейд: 2 → 7) у
ModernScrollingBattleText. `ModernUI.dndRegistrations` при этом не перезаписывают вовсе:
он в `_unstable` обоих базлайнов (расходится на несколько единиц между сборками и даже между
двумя прогонами одного бинаря — порядок обхода userdata по адресам, см. `_unstableWhy` и §11).
Сам список при перезаписи переносится: из файла, который перезаписывают, а если в нём списка
нет (запись в новый путь) — из файла, названного ключом `--baseline`. Что перенесено,
`--write-baseline` печатает строкой `unstable carried: …`; `none` там, где список был, —
повод остановиться, а не коммитить.

| Таргет | Покрывает |
|--------|-----------|
| `test_serialization` | Round-trip fixpoint, фиделити игрового формата, реестр, enum'ы, обход наследования, XML-атрибуты, файловый граф, Save-As ребейз, математику layout, prototype inheritance / Priority / Sizing, состояния кнопок, blend-режимы, isolate, декод DXT, диагностику (вкл. type-mismatch и резолв Windows-href), `addonExtractionDir` (архив ложится в папку своего стема). |
| `test_sound` | Полный конвейер звука: decode → Vorbis/MP3 → FSB5 → .bsb round-trip; **побайтовое** совпадение FEV с эталоном FMOD Designer; CRC/seek-таблицы Vorbis против реального игрового банка (`tests/data/mbm.bsb`). |
| `test_text` | Резолв формат-файлов, классы stylesheet, локализованные строки, outline/shadow, шрифты. Пролёты `<rs>`: пролёт вокруг всего текста — стиль виджета и пустые `spans`; разные пролёты держат свой цвет и размер, текст вне их — корневой, блок (выравнивание) — от первого пролёта; вложенный наследует внешний, обрезка пробелов сдвигает пролёты, `SetClassVal` перекрашивает один. Разметка как в игре: пробелы, табы и концы строк формата — один пробел (`markupWhiteSpaceIsOneSpace`), строку рвёт только `<br/>`; класс-элемент красит свой пролёт, имя корня — класс, текст начинается с `default`, таблица игры лежит под таблицей аддона; незаданная подпись в прогоне пуста. |
| `test_inspector` | Правку property-модели, undo/redo, enum/ref-кандидатов, редактирование массивов, hide-empty, цвет A/R/G/B, флаг file-ref, collection add-from-file. |
| `test_validator` | Семантические проверки валидатора (Variants, слои edit-виджетов, дубли, имена). |
| `test_prototypes` / `test_template_create` | Каталог шаблонов: parse, байт-точная установка, создание из шаблона. |
| `test_texture_preview` | Цепочку резолва объект → UITexture для дока предпросмотра. |
| `test_layout_pick` | Хит-тест канвы: TransparentInput / PickChildrenOnly / Visible. Геометрия хуков прогона без GPU: масштаб текста доходит только до TextView, `textQuad` сохраняет центр, 0 / отрицательный / NaN / бесконечность — квада нет; четверть оборота переносит левый верхний угол в левый нижний (против часовой на экране), квадрат на 1/8 оборота, срезанный рамкой, — восьмиугольник, каждый угол которого сэмплирует свой texel; поворачивается только простая текстура, режет свой прямоугольник, `clipContent=false` — не режет. LOW_ABS меряется в реальных пикселях (`lowAbsIsMeasuredInRealPixels`); поворот поддерева уносит потомков вокруг центра корня (`aSubtreeTurnCarriesDescendantsAboutTheRootsCentre`), собственный поворот внутри него компонуется (`anOwnTurnInsideASubtreeTurnComposes`), а вершины собственного поворота побитово те же, что у v0.30.0 (`anOwnTurnKeepsItsVertexFloats`, hex-float'ы). Девятисегментный слой без середины (`MiddleX` 0) — только края: `aNineSliceWithNoMiddleDrawsItsCapsOnly`. |
| `test_audio_player` | Гарды входных данных плеера (без реального аудиоустройства). |
| `test_offscreen` | Рендерит layout offscreen-QRhi и ассертит цвета пикселей; **`QSKIP`** где нет бэкенда. В пикселях (под Xvfb): текст при масштабе 2.0 вдвое шире и выше с тем же центром, при 0 — ни пикселя; текстура после четверти оборота — красный верх ушёл влево, ребёнок не повернулся, на 1/8 кончик за рамкой срезан, а с `clipContent=false` виден, угол 0 — та же картинка, что без хука; «WW» красным пролётом и «WW» синим — оба цвета; поворот поддерева уносит ребёнка вокруг центра корня (`aSubtreeTurnCarriesTheChildAboutTheRootsCentre`). Каркас рисуется только по просьбе: без него пустая панель не даёт ни пикселя (`theWireframeIsDrawnOnlyWhenAsked`). |
| `test_cursor` | Свой декодер `.cur` и курсор холста: синтетический CUR 4×2 8 бит — hotspot, строки снизу вверх, прозрачность по маске; hotspot зажимается в картинку; 32-битный берёт свою альфу; отказы значением, в том числе 32-битный курсор без маски, который заявляет 8 пикселей, а несёт 2; запасные формы без игры; файл клиента через `GameResources` с hotspot'ом; по `AOUI_PAK_DIR` — все 22 курсора клиента читаются, `Drag` 32×32 с hotspot (0,0). |
| `test_emu_dnd` | Drag&drop: полный цикл состояний, неподтверждённый pick (перетаскивания не было) против неподтверждённого drop (`EVENT_DND_DRAG_CANCELLED`), `DRAG_OVER` парой «вышли/вошли», `NOT_READY` у остальных, обрыв при скрытии предка, `DNDUnregister` бросает и обрывает, `isDragOnly`, повтор жеста из журнала. **Приёмка:** ModernDamageMeter своей вендоренной `LibDnD` двигает своё окно ровно на пройденное курсором. |
| `test_emu_combat` | Бой как данные: отказ на незнакомом глаголе, разворот `repeat`, цикл значений `amount`, порядок «мир двигается раньше события», поля лечения (не урон со знаком), летальный удар один раз, баффы и их id, каст моба против каста аватара, ход боя ТОЛЬКО по часам. Бафф, наложенный снова, — один `EVENT_OBJECT_BUFF_CHANGED` и один экземпляр (новый стак — событие; те же числа и обратный отсчёт — тишина), `interfacePriority` — константа `ENUM_UIBuffPriority`. Шаг `combat` с `target` вводит в бой и противника-моба: его `EVENT_OBJECT_COMBAT_STATUS_CHANGED` приходит, `object.IsInCombat` отвечает «да», повтор того же состояния события не даёт, выход из боя — даёт. |
| `test_emu_world_wall` / `_roster` / `_character` / `_quests` / `_items` / `_social` | Мир, который видит аддон, шестью доменными сьютами: стена заглушек, ростер, лист персонажа, квесты, предметы, соцсписки. Раньше это была одна сьюта `test_emu_world` на 6.4k строк — она расщеплена. |
| `test_emu_items` / `test_emu_talents` / `test_emu_runtime` / … | Остальные грани прогона: сумка и экипировка, обе сетки талантов, загрузка и тик. В `test_emu_runtime` — системное имя `"UserAddon/"` + папка у `GetAddonSysName`, `ADDON_NAME`, `mainForm:GetAddonName` и `GetAddonInfo`, а `GetAddonName` и `rawSysName` — имя дескриптора (граф в памяти — `UserAddon/<Name>`); LOW_ABS-виджет после ресайза стоит в тех же реальных пикселях; курсор, который есть у клиента, хранится без StandIn, а незнакомый алиас назван один раз. Всего сьют `emu_*` — **двадцать пять**. |
| `test_emu_addon` | Приёмочная лестница: двадцать два кейса на опубликованных аддонах, каждый за переменной `AOUI_EMU_*`. Среди них **таймер UniverseMeter** (`aMeterTimerTicksOnACycledSequence`: проба слушает `EVENT_EFFECT_SEQUENCE_STEP` так же, как `OnTimer` метра, — 4–5 тиков за секунду, было 0), **слэш-команда** (`aSlashCommandReachesTheAddonThatOwnsIt`: `/mui lock` через строку чата доходит до AceConsole живого ModernUI, а своя клиенту `/группа` — нет) и **Esc по собственному окну** (`escClosesModernUIsOwnWindowWithoutABan`, `AOUI_EMU_MODERNUI`: системное имя `UserAddon/ModernUI`, `/mui` берёт замок, Esc его снимает без бана). |
| `test_emu_effects` | Эффекты по виртуальным часам. Цепочки: алгоритм формирует ногу (flash возвращается к началу, accelerated — четверть пути к половине времени, следующая нога после flash стартует с его начала); цепочка говорит своими событиями с меткой (числовая приходит строкой), шаг — кроме последнего, без флагов — молчит; зацикленная объявляет каждый круг, в том числе два круга за один длинный кадр; обработчик шага может заменить цепочку, не получив её концовку; `startOffsetMs` по модулю; `needEvent` в цепочке — одна реплика и ни одного события; `FinishAllEffects` и `DestroyWidget` достают поворот и масштаб текста. `Rotate` ставит угол, NaN/inf не принимает, −1e300 насыщается. `RotateWithChildren` запоминает центр корня в момент вызова (`rotateWithChildrenPinsTheRootsCentreAtTheCall`), эффект WithChildren крутит поддерево вокруг живого центра (`theWithChildrenEffectTurnsTheSubtreeAboutTheLiveCentre`), а простой поворот после поддеревного снова крутит только виджет (`aPlainRotationAfterASubtreeOneTurnsOnlyTheWidget`). |
| `test_emu_reaction` / `test_emu_world_social` / `test_emu_world_character` / `test_emu_journal` / `test_emu_runtime` | **Ввод игрока.** Tab по кругу `TabOrder` пропускает скрытое поле, каждый переход — пара `reactionFocusChanged`; клик даёт фокус, набор шлёт `ReactionChanged`, ход каретки и `SetText` скрипта — нет; Enter строки и Esc — её реакции, Enter в многострочном поле — перевод строки. Esc закрывает старший замок (`SCRIPT_ESCSEQUENCE_CLOSE`), неотвеченный — бан с репликой, после бана менеджер молчит; `addonName` в CLOSE — то же имя, что отдаёт `GetAddonSysName` (`theEscCloseNamesTheAddonAsGetAddonSysNameDoes`). Чужая клиенту команда доходит до аддона строкой как набрана, своя (регистр не важен) и простой текст — нет. Окно 1280×1024 — виртуальный экран 1920×1536, `EVENT_POS_CONVERTER_CHANGED` после перекладки, размер 0×1080 отклонён и в журнал не попал. Строка чата, событие дока, кнопки дока, клавиши и ресайз записываются, читаются и повторяются; номер клавиши из будущей сборки при повторе пропускается. Заголовок журнала при повторе: журнал, сохранённый после повтора, равен повторённому (`aJournalSavedAfterAReplayIsTheJournalReplayed`); повтор идёт в мире заголовка (`aReplayRunsInTheWorldItsHeaderCarries`); чужая фикстура противоречит журналу (`aForeignFixtureContradictsTheJournal`); экран, которого у окна быть не может, — отказ (`aScreenNoWindowCanBeIsRefused`); папка CoreScripts, которой на этой машине нет, заменяется настроенной с репликой (`aCommonFolderThisMachineLacksFallsBackWithARemark`). |
| `test_emu_coverage` | **Измерение покрытия и его собственная честность:** каждая документированная функция учтена ровно один раз; ни одна библиотека не падает ниже своего порога (`tests/emu_coverage_floor.inc`, генерится `--api-coverage --floor`); ни один класс не остался неизмеренным; три состояния счётчика различаются **по адресу**, а не по примеру; ответы несут поля своих карточек (аудит формы, теперь и для функций с аргументами); и **константный храповик держит в обе стороны** — новый константный ответ роняет сборку, а имя из `tests/emu_constant_answers.inc`, переставшее быть находкой, роняет её тоже, пока список не пересдадут (`--api-coverage --constant --floor`); поверх — рукописный `tests/emu_constant_exempt.inc`: имя + ПРИЧИНА, почему константа верна, и протухшая причина — провал. Проба спрашивает смешанный пул субъектов — существа И предметы аватара (слоты по индексу, не `lua_next`: у сумки дыры) — потому что 48 «констант» были предметными читателями, которым скармливали существ. Обе пробы отказываются работать вхолостую: `checked > 0`, два разных существа, и мир, сверенный с собой после обхода. Плюс структурный страж по исходникам (`AOUI_EMU_SOURCE_DIR`): ни одна функция `src/emu` не принимает безымянный `lua_State*`, кроме `answerNothing` — пустышку, которую счётчик считал бы настоящей, видно по сигнатуре. |
| `test_lint_std` / `test_apigen` | **То, чем гейт аддонов (allods-lua-guidelines) отличает API от опечатки.** `test_lint_std`: std для luacheck (`--lint-std`) называет весь API эмулятора и mixed-case константы из карточек, не возвращает ничего из закрытого песочницей и детерминирован; встроенный `api_names.txt` байт в байт равен тому, что `--api-names` рисует из встроенных карточек (устаревший после обновления доков список — провал с командой, которая его чинит); в настоящем прогоне каждая константа карточки енума — объявленный глобал, внутри енума значения попарно различны, `ENUM_UIBuffPriority` строго растёт от Low к Absolute. `test_apigen`: заглушки LuaCATS (`--api-stubs`) — написания типов из карточек («Number(int) or nil», «массив number», «FormSafe or false or nil»), владелец метода по стему файла, арность из объявления (или из заголовка, если тот называет больше документированных параметров), карточка-шаблон эффектов, «nil, если…» перед таблицей как одно необязательное значение, `EventName` с протоколом Esc; настоящие доки компилируются `luaL_loadbuffer`, нетипизированных параметров — не больше бюджета, два прогона дают одни байты. |
| `test_emu_world_clock` | Часы мира: кольцо баффа доезжает до нуля и истекает С СОБЫТИЕМ ровно один раз (id читается ЕЩЁ во время снятия), постоянная аура (durationMs 0) не тикает никогда, КД спелла доезжает до нуля и `CanRunAvatar` ПЕРЕВОРАЧИВАЕТСЯ, глобальный/контекстные/псионика/kick/adventure/рейт-бусты/менторские КД/коллапс острова убывают тихо и встают на нуле, письмо с сроком уходит из ящика с `EVENT_MAILBOX_CHANGED_ON_SERVER` (одно уведомление на сколько угодно истёкших; письмо без срока живёт вечно), SOS и трек завершаются своими документированными событиями с id ДО удаления, розыгрыш добычи завершается с учётом пропущенных ответов, и негативный контроль всего тика: без `step` не движется ничто. |
| `test_xml_repair` | Одна разновидность авторской поломки XDB, которую клиент терпит и мы обязаны: закрывающий тег, чьё имя не открыто нигде на стеке (`<Name>BuildNameEdit</Text>` у StatManager), доспеллится в вершину стека; пересечение тегов, сирота-клоузер и обрыв остаются ParseError; загрузчик читает починенный файл и говорит об этом диагностикой `RepairedMarkup` (warning, не error), а настоящий мусор отвергает по-прежнему. |
| `test_xml_patch` / `test_xml_patch_corpus` | **Сохранение, которое правит текст файла, а не переписывает его.** `test_xml_patch` — чистые функции: разбор с позициями (комментарий, CDATA и PI — не элементы; обрыв, перекрёст, `<!DOCTYPE>`, глубина — отказ), пустой план возвращает файл байт в байт, правка значения, вставка поля в отступах и переводах строк файла (и встык для элемента на одной строке), удаление со строкой и с дубликатами, атрибуты, нетронутый href хранит `#xpointer`, списки (комментарии между `Item` и внутри изменённого на месте, переезд собственным текстом, список с пустым `Item` пишется целиком), экранирование приходит от сериализатора, не-UTF-8 не правится; страховка чтением отвергает не тот файл и повреждённый план. `test_xml_patch_corpus` — то же обещание на каждом `.xdb` корпуса аддонов (только чтение; без `AOUI_EMU_CORPUS_DIR` — пропуск с кодом 77): объект меняется в памяти (три значения, удаление `Item`, перестановка), и текст, который записало бы сохранение, обязан сохранить авторский во всех случаях, не потерять ни одного комментария и изменить или добавить одну строку там, где сериализация изменилась на одну; каждый седьмой план проверяется с выброшенной правкой — страховка обязана отвергнуть все. |
| `test_emu_stock` | Стоковый интерфейс клиента: реестр 179+27 аддонов с приоритетами и правилом имени формы; сверка реестра с наблюдением в игре (`Castbar`/`Buffs`/`Minimap` управляемы, `Player`/`Group` — нет); форма отдаёт детей клиентской формы; `strict` отказывает на ребёнке, которого у клиента нет; `off` возвращает прежнее «минтим что угодно»; форма без обойденного дерева остаётся НЕИЗВЕСТНОЙ, а не пустой; загрузка и выгрузка управляемых аддонов; **стоковая форма — стенд-ин со всей стеной** (метод, которого мы не моделируем, — говорящий стаб, а не nil; свой виджет аддона стену НЕ получает; apitype формы честен — FormSafe); **колонка класса опциональна по строке** (`StockInterface::fromRows` + `classOf`; `standInModelFor` строит замапленный тип, опечатка/WidgetSafe остаются панелью-догадкой). С установленным клиентом проверяются панель BossPlate, смена цели и перетаскивание, а также запуск ReadyCheck с портрета, ответы, тайм-аут, отметки на фреймах, чат и повтор журнала. Тест меню участников проверяет передачу лидерства и прав, сохранение цели, обмен местами в рейде, перенос в пустую группу и отмену при смене лидера. `test_emu_world_roster` проверяет порядок участников, ограничения и поля событий Lua без установленного клиента. |
| `test_emu_together` | Несколько аддонов в одном мире: событие переходит с полями; в одиночку его не слышит никто, кроме отправителя; оба слышат в ОДИН тик независимо от порядка набора; payload — копия, а не та же таблица; payload, который отверг бы клиент (цикл, функция), не переходит и жалуется на отправителя; мир один (что сделал один, видит другой); бой играется один раз на всех; форма соседа существует — и находится по системному имени `UserAddon/<папка>`, а не по имени дескриптора. |
| `test_emu_panel` | Док эмулятора: список событий и подсказки к нему; журнал туда-обратно; вкладка отчёта; настройки дока читаются с сессии, а не навязываются ей; **журнал несёт свою фикстуру** (иначе повтор идёт против чужого мира), и повтор из дока идёт в мире, который несёт журнал, что бы док ни выбрал с тех пор, а журнал повторённого прогона — повторённый, а не пустой (`aReplayRunsInTheWorldTheJournalCarries`); **набор из сессии** — один клок на всех, канва показывает одного участника, журнал для набора пуст; **приёмка на опубликованных аддонах** — рукопожатие LibGS из ModernUI доходит до соседа. Строка «Чат:» доводит слэш-команду до аддона и очищается; «Окно:» меняет экран прогона и сообщает `screenResized`; клавиши Qt переводятся в клавиши прогона (Shift+Tab — BackTab, Return и Enter цифровой клавиатуры — одна клавиша). |
| `test_emu_report` | Отчёт как данные: восемьдесят повторов одной ошибки — одна находка с числом, порядок первого появления и первый трейсбек сохраняются; сравнение с базлайном называет поле с обеими сторонами, уважает список нестабильных полей (и только для своего аддона), сообщает про пришедший и ушедший аддон поимённо, а машинные пути прячет до сравнения — И корень корпуса, И корень `--common` (обрезок пути SampleCommon однажды долетел до закоммиченного базлайна через ТЕКСТ сообщения об ошибке; теперь имя чанка доспеллится из загруженного, а корень маскируется в `<common>`). Две находки, которых прогон раньше не видел: обработчик на `EVENT_*`, которого нет в доках, назван, если такое событие не отправил сам прогон, и не назван иначе (префикс не `EVENT_` — не находка); картинки-пустышки считаются по имени и различаются в `==`. Поле `cursor` — только когда курсор не `"default"`, и отчёт без него совпадает с базлайном без него. |
| `test_pak` / `test_pak_browser` / `test_pak_resources` / `test_texture_probe` | Клиентские `.pak`: чтение центрального каталога, индекс всех архивов, паки как источник стоковых ссылок, восстановление геометрии текстуры по пикселям (корпус против живого клиента: top-1 87.3 %, top-3 98.4 %). |
| `test_inflate` | Один zlib-inflate (`io/zlib_inflate.h`), на котором стоят читатели паков, текстур и звуковых банков: оба обрамления целиком, вход и выход кусками, обрезанный поток (`Truncated`), чужой заголовок и битый adler32 (`Corrupt`), потолок впритык и на байт меньше (`TooLarge`); zlib-бомба из 64 МиБ + 1 нулей в звуковом банке отвергается, а не растёт до конца памяти. |
| `test_addon_file_watch` | Наблюдение за файлами аддона называет исчезнувшие файлы — и только те, что удалили снаружи: удаление, сделанное самим редактором (в окне эха его записи), и удаления аддона, который уже не наблюдается, в следующее уведомление не попадают. Раньше оба вида копились и всплывали в уведомлении о чём-то другом. |
| `test_standard_keys` | «Файл ▸ Сохранить как» и «Выход» несут сочетания, обещанные руководством (Ctrl+Shift+S, Ctrl+Q), на любой платформе, после собственных сочетаний платформы и без дублей. Схема клавиш Windows в Qt не связывает с `QKeySequence::Quit` ничего (проверено под Wine против Windows-сборки; offscreen-платформа берёт ту же схему, так что ctest видит то же); у `SaveAs` там Ctrl+Shift+S уже есть. Лог теста называет, что дала платформа. «Вернуть» так не дополняется: сочетание, которое платформа не считает Redo, текстовое поле не перехватит, и окно повторило бы правку графа, пока человек печатает скрипт. |
| `test_mcp` / `gui_mcp` | Всё, что НИЖЕ сокета, и сам сокет. Разбор HTTP — на том, чем он ошибается вживую: кадр, разорванный по границе пакета (в голове и в теле), два кадра в одном, заголовок без двоеточия, `Content-Length` словом / отрицательный / за потолком, chunked, голова, которая не кончается, keep-alive по версии и по заголовку. Конверт JSON-RPC — батч, битый JSON, `params` массивом, и главное: **id едет с отказом** (ответ без id клиент не сопоставит со своим вопросом и будет ждать вечно). Каталог как инвариант: имена уникальны, описания непусты, схема говорит ровно то, что говорят поля. Гейт скрывает инструмент И из `tools/list`, И из `tools/call` — **проба на разрушение**: без сверки гейта в `callTool` кейс падает. Отложенный ответ: обработчик держит `ToolReply`, отпускает вызов, отвечает позже, второй ответ до провода не доходит. `gui_mcp` — то, чего сьюта не достанет: слушатель поднят, токен требуется, запрос обслужен ИЗ ТОГО ЖЕ цикла событий (клиент поэтому прокачивает цикл, а не блокируется на сокете — `waitForReadyRead` остановил бы поток сервера). Он же проходит через сокет сценарий отладки так, как его ведёт агент: `break_add` → `run_start {debugging}` → на остановке `debug_wait` / `debug_stack` / `debug_evaluate` / `run_status` (с полем `stop`) → `debug_resume` → `debug_wait` отвечает концом прогона, а не таймаутом → `break_remove`. Вопросы на остановке задаются из таймера: остановка — вложенный цикл событий внутри ожидания ответа `run_start`, и следующий запрос настоящего агента обслуживается именно оттуда. Для этого гейт запускается с `AOUI_DEMO` рядом с `AOUI_MCP` и ждёт в выводе `debug 1`. |
| `test_docks` (перспективы) / `gui_perspectives` | Раскладка на каждое дело: имена перспектив ходят туда-обратно и не прощают ни пробела, ни регистра; состояние прогона выбирает дело (конец прогона — в «Профиль» только когда профиль есть); сидирование строит ТОЛЬКО недостающие и не оставляет свою черновую работу на экране; **уходя, перспектива фотографируется** — панель, открытую руками, возвращает следующий заход, и негативный контроль рядом показывает, что голый `openPerspective` её теряет; перспектива, сохранённая до появления панели, оставляет ту без док-области (контракт, ради которого окно зовёт re-home). На живом окне с девятнадцатью доками: четыре перспективы на месте, тулбар отладчика приходит и уходит вместе с делом, бездомных доков ноль. |
| `test_docks` / `test_emu_panel` | Раскладка доков (в том числе плавающих, у которых на Linux не было крестика) и ряды дока эмулятора: раскрытие таблицы в «Переменных» (одна ссылка читается один раз, а после резюме честно отвечает пустотой), редактор точки останова на все четыре вида, галка «Вкл.» над `Breakpoint::armed` и round-trip взведённого набора через текст настроек. Вторая волна: таблица переходов состояний запрещает Broken→Stopped; условие и пропуск правятся в ячейке и доезжают до взведённого набора (не-число — ноль), тултип кладёт запрошенное рядом с полученным; подряд идущие C-кадры сворачиваются в одну строку стека; форматы значений (`0xff`, `"a\nb"`, `61 0a 62`); hover отвечает из снимка кадра, не касаясь прогона, а путь через точку — вычислением; профиль переживает Стоп до следующего запуска; `formatCost` в трёх чтениях. Консоль: незавершённый кусок копится, пока парсер прогона не скажет «целый» (Esc сбрасывает); ↑/↓ ходят по истории, повтор подряд — одна запись, Ctrl+R запускает последний; команда отладчика ложится в обе панели консоли, а строки прогона — только в правую. Хвосты (`test_emu_panel`): стоящий прогон не принимает ввод — `inputRuntime()` отвечает ничем, а путь, который спросить забыл, отвергает сам прогон; строка консоли на остановке спрашивается в выбранном кадре, а не теряется; логпойнт читается в журнале прогона; галка «Отлаживать прогон» следует за выключателем сессии. |
| `test_output` / `gui_goto_panel` | Док «Вывод»: ссылки `путь:строка` из текста лога (трейсбеки, Windows- и относительные пути; время и разрешение — не ссылки), фильтр с контекстом и скрытыми категориями, невалидный regex ничего не фильтрует, ограничение документа с подписью, серый старый прогон, новые строки под фильтром; и клавиши Alt+1…9 на живом окне — панель показана → в фокусе → скрыта, девять шорткатов без дублей (двойная привязка в Qt не стреляет вовсе). |
| `test_measure` / `test_script_check` / `test_form_fix` / `test_cp1251` | Мерная линейка Alt, сканер Lua-имён виджетов, починка формы, кодек Windows-1251. |
| `test_narrow_number` | Сужения недоверенного числа (`base/narrow_number.h`): `saturateToInteger` насыщает вместо заворота, NaN — ноль, сами границы переживают; `addSaturating`; `saturateToFloat` насыщает конечное за диапазоном float до крайнего float своего знака, бесконечности и NaN пропускает как есть, в диапазоне равна приведению; ответы доступны в `constexpr`. |
| `contract_fires` | Канарейка контрактов C++26: нарушение обязано СРАБОТАТЬ. Оракул — grep-обёртка, потому что SIGABRT для ctest это FAIL при любом `PASS_REGULAR_EXPRESSION`. |
| `sanitizer_fires` | Канарейка санитайзерной полосы (есть только в сборке с `AOUI_SANITIZE`, содержащим `undefined`): сырой `static_cast<std::int64_t>(1e300)` обязан дать отчёт UBSan. GCC не включает `float-cast-overflow` в `undefined`, и полоса без него была слепа ровно к тому UB, ради которого на Lua-границе стоят насыщающие читатели; `cmake/AouiOptions.cmake` добавляет проверку сам, а канарейка краснеет, если добавка потеряется. |
| `gui_boot` / `gui_emulate` / `cli_emulate` / `cli_emulate_json` / `cli_emulate_scenario` | Смоуки самого бинаря: поднять всё окно со всеми доками и выйти; прогнать демо-аддон в эмуляторе из GUI и из CLI; прочитать сценарий боя и доиграть его до конца. |
| `cli_lua_encoding` / `cli_bindcast` | Проверяют кодировку каждой виртуальной машины, совместный запуск, повтор журнала, прямой бинд и вызов через кнопку в обоих режимах. |
| `cli_help` / `cli_unknown_option` | Список режимов печатается и называет `--emulate`; ключ, который не называет ни один режим, отвергается кодом 2, а не открывает редактор (раньше `--help` печатал пустоту и поднимал окно — худший из ответов для безголового вызывающего). |
| `cli_screenshot_usage` / `cli_screenshot_no_display` | `--screenshot` без дисплея (у теста сняты `DISPLAY`, `WAYLAND_DISPLAY` и `QT_QPA_PLATFORM`) отвечает словами: короткая командная строка — справкой, полная — «no display to render on». Раньше `QGuiApplication` строился до любой проверки, и ответом на любой такой вызов был qFatal — abort и дамп ядра в рабочем каталоге. |
| `gui_edit_guard` | Правка во время прогона отвергается: дерево показывает граф прогона, а тот умирает на Стопе — до стража Ctrl+] записывал `ReparentCommand` против него. |
| `gui_run_cursor` / `gui_run_cursor_client` | Курсор прогона на живом окне: `common.SetCursor('drag')` надевает его на холст в Play, `'default'` сменяет, в правке курсор снят и в Play надет снова, после Стопа снят. КАКИМ он должен быть, говорит вызывающий, а не прогон: `AOUI_RUNCURSOR=system` — без игры, закрытая ладонь; `AOUI_RUNCURSOR=client` — битмап `Drag.cur` клиента (вторая сьюта; регистрируется, когда известен `AOUI_PAK_DIR`, и пишет себе конфиг с корнем игры). Раньше самотест принимал любой из двух и не отличал один от другого. |
| `gui_watch_config` / `gui_watch` | «Вид ▸ Автоперезагрузка при внешних изменениях» — это настройка: окно, стартовавшее с выключенной (`ui/watchFiles=false` кладёт фикстура перед каждым прогоном), показывает пункт без галки и ничего не наблюдает; включение со страницы «Параметры» ставит галку и сразу наблюдает открытый аддон; выключение из меню пишет настройку. Раньше галка стояла всегда, а включение из «Параметров» не трогало ни меню, ни наблюдения. |
| `gui_script_save` | Отказ записи скрипта ничего не теряет: в cp1251-скрипт демо вписана стрелка, у которой нет байта в Windows-1251. Ответ «Сохранить» на вопросе закрытия оставляет окно открытым, тот же ответ при переходе на другой скрипт оставляет буфер на месте с правкой, и только «Не сохранять» её отпускает. Раньше окно закрывалось (и черновик удалялся), а переход затирал буфер файлом с диска. |
| `gui_script_bookmarks` | Закладки скрипта принадлежат этому скрипту: первый скрипт другого аддона, вставший на то же место списка, их не получает, а закладка находится снова, когда её аддон возвращается. Раньше закладки хранились по номеру в списке и переезжали на чужой файл. |
| `gui_canvas_gesture` | Перетаскивание на холсте, прерванное запуском прогона («Эмулятор ▸ Запустить» под зажатой кнопкой), не оставляет правки: виджет возвращается туда, где его взяли, ДО того, как прогон скопирует документ, и отпускание после остановки прогона тоже ничего не пишет. Offscreen-прогон кадров не рисует, поэтому сцену раскладывает тестовый помощник `RenderView::layOutForTest` — CPU-половина кадра. Раньше виджет оставался сдвинутым мимо стека отмены. |
| `test_emu_perf` | Профиль прогона: каждый шов заряжается своим subject'ом, дорогой обработчик встаёт первым (и переворачивается, когда циклы меняют местами), профиль в режиме Count — функция входов, вызовы API считаются точно, сторож по-прежнему срабатывает под профилем, а форма отчёта следует режиму. Плюс два инварианта теневого стека, добытые ЗАМЕРОМ: функция, зовущая API две тысячи раз, удерживает все свои тики (LuaJIT шлёт CALL-хук на C-функцию, а RET — нет), и после пятисот хвостовых вызовов сумма собственных тиков функций по-прежнему РАВНА тому, чем заряжен шов. Вторая волна: inclusive покрывает вызываемых, а self — нет; гистограмма «тиков на вызов» точна в Count и повторяется между прогонами; рекурсия заряжается один раз внешнему экземпляру (inclusive == self); рёбра называют вызывающего и вызываемого (у C-callee — только вызовы) и **слиты по именам** — иначе порядок адресов ломал детерминизм JSON; старые ключи JSON целы, рёбра обрезаются вместе со списком функций. |
| `cli_emulate_profile` | То же между ПРОЦЕССАМИ, плюс главное обещание вехи: отчёт прогона с профилем побайтово равен отчёту без него. Инструмент, который меняет измеряемое, — не инструмент. |
| `test_emu_debug` | Отладчик: раскрытая таблица отдаёт свои записи и **не считается вмешательством** (`touchedTheRun` остаётся ложным — в отличие от watch-выражения, и это контроль в том же кейсе), **строка консоли — считается**, с отладчиком и без, и повтор журнала выходит помеченным так же (флаг — у прогона: `AddonRuntime::touchedTheRun`), точка срабатывает на своей строке и только на ней, кадр называет свои локали и апвалы, шаг внутрь заходит в вызов, а шаг через — нет, шаг наружу возвращается к вызывающему, ложное условие не останавливает, а **сломанное** условие ведёт себя как ложное и жалуется РОВНО ОДИН раз, логпойнт не останавливает никогда, остановка на ошибке приходится на строку падения (а не на шов), «Стоп» с остановки раскручивает прогон средствами Lua. Плюс два факта, добытых замером: бюджет сторожа НЕ тает на остановке (LuaJIT не входит в хук повторно), и точка по строке в стриппнутом чанке **отвергается вслух**. Вторая волна: run-to срабатывает один раз и забывается, а более ранняя остановка его отменяет; выход из ВНЕШНЕГО кадра возвращает на два кадра выше; «получено» у точки — чанк, к которому привязался суффикс (по объявлению загрузчика или по попаданию); число несёт значение, строка — байты, записи таблицы различают индекс и имя; незавершённый чанк консоли распознаётся без исполнения; таблица в консоли печатается `inspect` с сортированными ключами, а сам `inspect` аддону не виден (`rawget(_G, …) == nil`). Хвосты: таблица, обрезанная на 200 записях, оставляет стек Lua там, где он был (обход, оборванный на середине, держит на стеке свой последний ключ); условие точки на шве **спрашивается** — в глобалах, кадра у обработчика ещё нет; условие и логпойнт точки на API читают локали вызвавшего Lua-кадра, а условие точки на ошибке — локали кадра, где она возникла; пропуск первых N попаданий считает каждое, а останавливают только следующие; «Стоп» на шве не даёт его обработчику начаться, а «Стоп» на ошибке — запуститься следующим; условие на локали не ломает повтор журнала (`probe` повтором не исполняется). |
| `cli_emulate_debug` | Взведённая, но не сработавшая точка оставляет отчёт прогона побайтово тем же, и две отлаженные сессии одинаковы между процессами. |
| `cli_emulate_debug_break` | Контроль к предыдущему: точка, которая ДОЛЖНА сработать, останавливает там, где поставлена. Без него первый гейт прошёл бы на отладчике, который не останавливается вовсе. |
| `cli_emulate_debug_attached` | То, что командная строка прицепила к точке, исполняется, и прицеплено к нужной: точка на шве останавливает; она же под ложным условием — попадание без остановки (раньше условие принималось и не спрашивалось); текст логпойнта, похожий на флаг (`--log-point '--break-error'`), остаётся текстом, а не второй точкой. |
| `cli_emulate_deterministic` / `cli_emulate_replay` | Отчёт прогона — функция входов, а не процесса: два прогона одного входа совпадают побайтово, и журнал, записанный одним процессом, воспроизводит тот же отчёт в другом. Гейт про НАШ вывод (адреса, порядок неупорядоченных контейнеров); про произвольный аддон он ничего не обещает — см. §11. |
| `cli_emulate_replay_fixture` / `cli_emulate_replay_foreign_fixture` | Мир повтора — из заголовка журнала: записанный с `--fixture world_raid.json` журнал повторяется без флага, журнал повтора побайтово равен записанному (`cmp`), отчёты равны; чужой `--fixture` при `--replay` — код 2 и «different world». |

### Проверка ContextSocial

Окно, открываемое по команде `ToggleSocial`, меню участников и Lua API `social` работают
с общими списками `friends` и `ignored` из описания тестового мира. С установленным клиентом
`emu_stock` проверяет сортировку, фильтр, переход между страницами, шёпот, побратимов и повтор
журнала. Отдельная проверка подтверждает, что удаление по имени работает, даже если Lua
изменит список во время подтверждения.

`emu_world_social` работает без клиента. При успешном добавлении или удалении записи
соответствующее событие `EVENT_AVATAR_FRIEND_*` или `EVENT_AVATAR_IGNORE_*` передаёт поле
`name` (WString). Только `EVENT_AVATAR_IGNORE_ADDED` дополнительно передаёт `id` записи (ObjectId).
Затем приходит `EVENT_AVATAR_FRIEND_LIST_CHANGED` или `EVENT_AVATAR_IGNORE_LIST_CHANGED` без полей.
Для совместимости со старыми скриптами и записями эмулятор следом отправляет
`EVENT_FRIEND_LIST_CHANGED` или `EVENT_IGNORE_LIST_CHANGED`.

Для запуска обеих проверок укажите путь к каталогу `data` клиента.

```bash
QT_QPA_PLATFORM=offscreen AOUI_TEST_CLIENT_ROOT=/path/to/Allods/data \
  ctest --test-dir build -R '^(emu_stock|emu_world_social)$' --output-on-failure
```

### Проверка ContextGuild

В клиенте 18.0.00.20 сборки 630 команда `ToggleGuild` открывает форму `ContextGuild`.
`client_guild.cpp` сортирует идентификаторы участников и заполняет копии `MemberPlate`.
Идентификаторы в меню и редакторе заметки остаются прежними при перестановке строк.
`GuildWorld` проверяет права и ограничивает длину текста по параметрам мира. Ранг 0
принадлежит главе. Менять можно только ранги подчинённых, и новый ранг тоже должен
быть ниже собственного. Команда Lua `guild.ChangeRank` принимает целевой ранг.

`WorldHost` отправляет `EVENT_GUILD_MESSAGE_CHANGED` и `EVENT_GUILD_DESCRIPTION_CHANGED`
без полей. При изменении заметки приходит `EVENT_GUILD_MEMBER_CHANGED`, при смене ранга
сначала `EVENT_GUILD_MEMBER_RANK_CHANGED`, затем `EVENT_GUILD_MEMBER_CHANGED`.
Оба события участника содержат его `id`, имя `name` в формате WString и `playerId`,
если игрок виден в мире. Для совместимости после изменения описания дополнительно
приходит `EVENT_GUILD_INFO_CHANGED`. Отказ и повтор того же значения событий не вызывают.

Запустите команду выше с фильтром `^(emu_stock|emu_world_social|emu_journal|emu_together)$`.
Первая проверка использует установленный клиент для ввода, повтора повышения Тихомира,
прокрутки и перезагрузки формы. Остальные проверяют в том числе права, события и
общий мир двух аддонов без клиента. В режиме карты команда окна не регистрируется.
Банк, хранилище, таланты, оплот, приглашения, исключение и передача лидерства в окне
пока недоступны.

### Проверка ContextStable

В сборке 630 клиента 18.0.00.20 окно `ContextStable` открывается по `ToggleStable` (**J**).
Код `client_stable.cpp` хранит выбор для просмотра отдельно от `MountWorld`.
У животного в `stable.mounts[]` и у окраса в его списке `skins[]` можно указать
`imageRef` с путём к текстуре, например `/Interface/Icons/Mounts/KaniaHorse.(UITexture).xdb`.
Если у окраса нет иконки, в предпросмотре используется иконка животного.
В режиме интерфейса установленного клиента `mount.GetInfo` и `mount.GetSkinInfo` возвращают
идентификатор текстуры в поле `image`, если задан `imageRef`. В режиме карты виджетов
этого поля нет. Панель хранит типы
`Mount`, `MountSkin` и `Metamorph` в обычном формате билда.

В консоли выполните `mount.Ride(mount.GetMountSkins(mount.GetExoMount())[0])`.
Через 1499 мс в стандартном мире активен конь, через 1500 мс — экзоскелет.
`WorldHost` применяет смену только при завершении `CastAction`. Нулевая длительность
даёт мгновенный призыв. Смерть, другое действие и `avatar.StopCasting()` отменяют призыв.
Идентификатор животного в `mount.Ride` игнорируется. `mount.SetSkin` выдаёт ошибку
при повторном, чужом или недоступном окрасе. У метаморфа отдельный выбор облика.

`EVENT_ACTIVE_MOUNT_CHANGED`, `EVENT_ACTIVE_MOUNT_SKIN_CHANGED` и `EVENT_STABLE_FOOD_CHANGED`
приходят без полей. Кормление также вызывает `EVENT_STABLE_MOUNT_CHANGED` с полем `id`.
`EVENT_STABLE_MOUNTS_CHANGED` относится только к изменению списка.
Проверено по справочнику и уточнениям 18.0
на ревизии `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

Для проверки используйте фильтр CTest `^(emu_stock|emu_world_social|emu_world_character|emu_reaction|emu_together|emu_journal)$`.
Режим карты виджетов не добавляет клавишу. Предпросмотр использует увеличенную иконку.
Редактор талантов экзоскелета, покупка мест, платные облики и отсчёт срока жизни не реализованы.

### Определение раскладки штатного интерфейса

`ClientDatabase` отображает распакованную базу в память и индексирует типы объектов,
релокации и файловые ссылки. Первые восемь байт задают схему базы. Следующие четыре
задают метку сборки и должны совпадать с началом таблицы строк. У локализованной базы
должны совпасть оба значения. Массив её объектов находится по типу `LocalizedResources`.

`ClientUiProfile` определяет группы полей по типам ссылок, строкам, повторяющимся
записям и ограничениям обеих осей размещения. Относительные позиции внутри группы
задаёт исходная раскладка. На сборках 630, 633, 635 и CTS 44 вариант кнопки занимает 416 байт.
Новый формат контейнера, изменение смысла полей или неразличимые варианты раскладки
могут потребовать доработки импортёра. В журнале видны изменившиеся смещения и поле,
которое не удалось определить. Эмулятор отдельно сообщает об отсутствующих элементах формы.

Результаты анализа хранятся в `stock-interface/<отпечаток>/profile.json`. При изменении
алгоритма увеличьте `kAlgorithm`. При чтении проверяются отпечаток, версия, контрольная
сумма и ограничения полей. Повреждённый профиль вычисляется заново. У каждой
распакованной базы есть контрольная сумма SHA-256, привязанная к записи архива
и отпечатку. При загрузке из кэша импортёр сверяет сумму и при несовпадении
распаковывает базу заново.

Основная и локализованная базы нумеруют архивы независимо. Каждая ссылка на текстуру
должна указывать на двоичный файл с безопасным именем в соответствующем архиве.
В сборке 635 за пределами `Interface.Mini.pak` находятся 285 текстур, включая 168
локализованных. Отпечаток в новых журналах учитывает и эти записи. Для старых
журналов сохраняется прежний набор проверяемых ресурсов. Обновление алгоритма
анализа само по себе не мешает воспроизведению.

Для каждой установки выполните
`AOUI_TEST_CLIENT_ROOT="$GAME_ROOT" ctest --test-dir build -R '^emu_stock$' --output-on-failure`.
Тесты с синтетическими базами и подменой форм работают и без клиента.

### Проверка талантов, эмоций и услуг NPC

Для проверки ввода и журнала в `emu_stock` укажите в `AOUI_TEST_CLIENT_ROOT` путь
к установленному клиенту. Состояние мира без установленного интерфейса
проверяют `emu_talents`, `emu_world_items`, `emu_world_social` и `emu_together`.
Режим карты виджетов не регистрирует `ToggleTalents` и `Interact`.

- `ContextTalents` сопоставляет каждой видимой ячейке координаты из фикстуры.
  Для больших таблиц страницы умений вмещают 10 × 6 ячеек, страницы вех — 9 × 9.
  Сгенерированные ранги используют для примера иконки воина. Поле `imageRef`
  у ранга или эмоции задаёт текстуру клиента. `ContextEmotions`, команды чата и
  панель действий используют один индекс эмоции. Событие `EVENT_UNIT_MOOD_CHANGED`
  приходит только при изменении настроения.
- `NpcTalk` хранит разговор отдельно от выбранной услуги. У Ждана заданы
  `isMailBox` и `auctions: ["Новоград"]`. Вне разговора флаг `atMailBox` в корне
  фикстуры по-прежнему даёт доступ к почте. `ContextVendorTrade` и Lua используют
  общие проверки покупки и размещения стопок. Содержимое сумки, остатки товара
  и баланс обновляются до первого вызова обработчика Lua.
- `MailBox` принимает описания вложений в `mail[].items[]` в формате предметов
  инвентаря. Один флаг `hasItems` не создаёт предмет для получения. Идентификатор
  письма сохраняется при удалении других строк. Индексы запрошенной страницы
  начинаются с нуля, а списка ID для групповой операции — с единицы. При отказе
  деньги и вложения остаются в письме.
- `ContextAuction` показывает восемь строк из десяти на странице Lua. Запросы
  завершаются на следующем шаге общих виртуальных часов. При
  `auctionPropertiesFailures` равном 1 повторный запрос параметров пройдёт через
  десять секунд. После смены аукциона старые ответы теряют силу. Резервирование
  предметов, расчёты и доставка по почте не моделируются.

Проверено по справочнику Lua и уточнениям по версиям клиента
на ревизии `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Добыча и контекстные действия в сборке 630

Полный пример дают `world_raid.json` и `scenario_raidboss.json`. Необязательное
поле `loot.source` задаёт уникальное имя моба. Его смерть один раз загружает добычу
и запускает `loot.rolls`. Для ручного открытия задайте `open` равным false.
Без источника добыча загружается сразу. Каждый элемент `filled` содержит `slot`
с отсчётом от нуля и `item`. Деньги указываются в медных монетах. Инвентарь есть
только у аватара. При победе другого игрока приходит
`EVENT_AVATAR_ITEM_TAKEN_BY_GROUPMATE` с предметом в `ValuedObject`.

Формы и Lua вызывают общие операции `WorldHost`. Для каждого розыгрыша задайте
`greedNeed`, `remainingMs`, `looters` и параллельный массив `choices`. Пустая строка
означает ожидание ответа. Генератор мира выдаёт числа от 1 до 100 в порядке
участников в фикстуре. При равенстве побеждает первый. Индексы
`EVENT_GREED_NEED_ROLLS.results` начинаются с нуля. При всеобщем отказе исходная
стопка становится свободной добычей. В группе добычу назначает лидер, в рейде
его заменяет назначенный заведующий. Истечение времени мастерского розыгрыша
завершает его без выдачи. При полной сумке выдача откладывается до следующего
шага часов со свободной ячейкой.

`ContextActions` сортирует ячейки по убыванию приоритета. В Lua список ID сохраняет
порядок фикстуры и начинается с единицы. Действие сбора добычи добавляется в конец.
`mission_actions/context_01` и `Interface/Interact` задают одну и ту же клавишу.
Время и события Lua проверяют `emu_world_clock`, `emu_world_items`,
`emu_world_character` и `emu_together`. Для проверок форм, перезагрузки и повтора
в `emu_stock` задайте `AOUI_TEST_CLIENT_ROOT`.

### Обмен и операции со стопками в сборке 630

`WorldHost` хранит один обмен для всех Lua VM. В фикстуре задайте `exchangePartner`
(уникальное имя игрока) и `exchangeIncoming: true` для приглашения на первом шаге.
`inExchange: true` сразу открывает сделку и имеет приоритет. При пустом имени
используется первый доступный дружественный игрок. `exchangeAutoAccept: false`
задаёт отказ на исходящее приглашение. Ручной вызов из дока сохраняется в журнале
как `poke` с идентификатором участника. Автоматический вызов повторяется из фикстуры.

`exchangeItems` задаёт начальные стопки из сумки по `slot` и `sysName`.
`exchangePartnerItems` использует формат `loot.filled` с номерами от 0 до 4,
`exchangePartnerMoney` задаётся в меди. Встречное предложение общее для прогона
и расходуется при первой успешной сделке. Каждый полученный предмет сохраняет
свой ObjectId и занимает отдельную ячейку. Учитываются освобождаемые ячейки.
Инвентарь моделируется только у аватара. Ответы партнёра приходят на следующем
шаге мира. Продолжительность отсчёта финального подтверждения в API не указана.

`ContextDragNDrop/Split` передаёт количество тому же обработчику, что и
`containerLib.MoveSlotItem`. Для покупки у NPC используется
`ContextSplitstack/BuyItemsStack` и общий с `avatar.Buy` путь проверки и оплаты.
Для неограниченного запаса верхняя граница диалога составляет 10 000 единиц.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Боевой текст и воскрешение в сборке 630

Встроенные `world_purgatory.json` и `scenario_purgatory.json` проверяют
API 18.0 с уточнениями по версиям клиента.
Для `--emulate` укажите `--fixture purgatory --scenario purgatory`.

| Шаг сценария | Поля и действие |
|---|---|
| `resurrect-offer` | Имя целителя в `source`, срок ответа в `durationMs` (целое положительное число). Предложение приходит после смерти до перехода в Чистилище. |
| `spark-cost` | Новая цена в `amount` (целое неотрицательное число). При повторе можно перебрать массив цен. |
| `points-announce` | Непустой `text` передаётся как WString в `EVENT_CLIENT_MESSAGE` с `sysId` равным `ENUM_POINTS_ANNOUNCE`. По умолчанию `source` указывает на аватара. |

В фикстуре задайте `classMechanics.sparkCost`, `classMechanics.sparkReturnDelayMs`
и валюту с `sysName` равным `myrrh` в массиве `currencies`. Таймер запускается
при вызове `avatar.Respawn()`. В зоне `DeathRealm` исходная карта и метки скрыты.
Успешный `avatar.CallSpark()` списывает мирру один раз. После возвращения искры
`avatar.FinallyRespawn()` учитывает точку для карт-исключений в корне фикстуры
`"respawnPoint":{"posX":10,"posY":20,"posZ":3}` (Z по умолчанию равен нулю).
Если точка не задана, выбирается ближайший `VENDOR_MYRRH` на исходной карте,
а при его отсутствии сохраняются координаты смерти. У торговцев на других
картах укажите `zonesMap`. Команда `resurrect` по-прежнему воскрешает юнита сразу.

`ContextDamageVisualization` показывает по пять строк для аватара, активного
питомца и цели в течение 2250 мс. `ScrollingCombatText` показывает до 20 объявлений
на 1200 мс. Обе формы используют виртуальные часы и экранные точки привязки,
поскольку трёхмерной камеры в эмуляторе нет. Панель опыта скрыта до реализации
событий прогресса. Аддоны вроде ModernScrollingBattleText могут выгрузить
каждую форму отдельно.

### Классовые механики в сборке 630

В архиве клиента `BaseLocall.pak` находятся `Bin/pack.bin` и `Bin/pack.rus.bin`.
Второй файл описывает заполненный и пустой сегменты жреца и третье срабатывание
храмовника. Импортёр разрешает локализованные ссылки через таблицу объектов и
список пакетов этой базы. Без языковой базы эти текстуры недоступны.

Данные миров лежат в `resources/emu/class_mechanics.json`. Три записи `effects`
относятся к ячейкам 0–2. Значения `classDelta` подобраны для проверки эмулятора.
Серверные формулы неизвестны. Для заклинания с `needsTarget` цель проверяется
при запуске и завершении. Мгновенное заклинание меняет ресурс при успешном запуске,
длительное — один раз при завершении. Отмена и отказ сохраняют ресурс.

Явные границы в `sheet.variables` имеют приоритет над указанными в таблице.
Событие переменной сообщает фактическую разницу после ограничения диапазона.
Очки команд питомца задают поля `pet.druidCommandPoints` и `pet.druidCommandPointsMax`.

| Алиас | Диапазон |
|---|---|
| `WarriorCombatAdvantage` | 0…100 |
| `LightCanon` | 0…3 |
| `PurityCanon` | 0…3 |
| `MageFireInstability` | 0…3 |
| `MageIceInstability` | 0…3 |
| `MageEnergyInstability` | 0…3 |
| `Drive` | 0…7 |
| `PriestFaith` | 0…7 |
| `PriestZeal` | 0…2 |
| `BloodPool` | 0…10 |
| `EngineerOverheating` | -200…200 |
| `MaterielEnergyType` | 0…20 |
| `StressManaType` | 0…100 |
| `DemonRage` | 0…100 |

Шаги сценария в массиве `steps` используют виртуальное время мира.

- `variable` задаёт абсолютное значение `amount` для `sysName`, включая `druidCommandPoints`.
- `barrier` принимает `id`, урон в `amount` и время `durationMs`. У храмовника номера
  от 1 до 4, у разведчика каждая рана имеет постоянный ID. Для отображения эмулятор
  группирует раны по пяти интервалам и предупреждает за четыре и две секунды.
  У воина последнее поле задаёт предел отложенного урона. Ноль снимает барьер.
- У мистика `contact` принимает `sysName` (`PSIONIC_CONTACT_NORMAL` или `PSIONIC_CONTACT_CRUDE`),
  `target` и `durationMs`. Нулевая длительность снимает контакт.
- Для `buff-add` укажите в `groups` группу `Proc_PanelNN_NoStack` (01–05 или A01)
  или `Proc_PanelNN_Stack` (01, 02, 03 или 05). В `gainSpells` перечислите системные
  имена умений. При появлении должно оставаться больше 500 мс. Панель занимает
  последний принятый экземпляр до снятия или истечения. Последние 500 мс эффект
  затухает. Используются доступные части до десятой включительно. Если при обновлении
  пропустить поле `groups` или `gainSpells`, сохранится его прежнее значение.

В режиме `--stock-ui map` сохранён старый реестр аддонов. Для проверки форм и
текстур нужен установленный клиент. Вместо портретов питомцев используются штатные
иконки умений. Для контакта без портрета используется стандартное изображение клиента.

### Мастерская в сборке 630

Параметры CLI для форм `CraftV22` и `AlchemyV2` — `--stock-ui client --game-root "$GAME_ROOT"
--fixture :/emu/world_workshop.json`. Команды эмулятора `Interface.ToggleCraft`
и `Interface.ToggleAlchemy` открывают одну профессию за раз.
В окне ремёсел четыре ячейки материалов. Нужен именно указанный в рецепте предмет,
замены джокером в «Мастерской» нет. Алхимия поддерживает до пяти барабанов.

- `craft.samples` содержит образцы предметов в формате предметов сумки. Они получают
  собственные ObjectId вне сумки. `craft.skill` задаёт навык, `craft.tool` и `alchemy.tool`
  указывают на инструменты по sysName. В старых мирах без каталога сохранена
  работа Lua с ресурсами и заданными совпадениями `alchemy.matches`.
- В `craft.diceRecipes` порядок компонентов определяет ячейки. Заполнение последней
  ячейки через Lua запускает игру. В окне для этого есть отдельная кнопка.
  Броски идут из генератора прогона по порядку ячеек. Если все кости показывают
  нужную грань, действует соответствующее правило `results`. За оставшиеся перебросы
  один раз добавляется `bonusQuantity`. Иначе действует `defaultItem`.
  Эмулятор учитывает расход вдохновения. Справочник не задаёт его влияние на бросок.
- `alchemy.recipeDetails` связывает рецепты из `alchemy.recipes` с упорядоченными
  свойствами `components` и продуктом `result`. В барабане свойства предмета
  `craft.components` читаются по кругу со смещением `position + correction + line`.
  Для строк −1, 0 и 1 точное совпадение имеет приоритет перед перестановкой.
  Модель эмулятора даёт `defaultResultCount + perComponentBonus × число компонентов`.
  За точный порядок добавляются `perfectBonus` и целая часть произведения
  `unusedRollsBonus` на число оставшихся доворотов.
- При выдаче повторно проверяются выбранные стопки, лимит владения и места с учётом
  расхода. При отказе партия сохраняется. Обработчики `EVENT_INVENTORY_CHANGED`
  видят уже обновлённые сумку и профессию. Защищённые действия доступны через HUD.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### Контрольные точки и табло «Яра» в сборке 630

Для проверки форм `BattleGrounds` и `MatchMakingScoreBoard` укажите каталог
установленного клиента. Пример запуска из корня проекта с аддоном в `./MyAddon`:

```sh
build/aas --emulate ./MyAddon --game-root "$GAME_ROOT" --stock-ui client \
  --fixture :/emu/world_yar.json --scenario :/emu/scenario_yar.json --ticks 1820
```

В `resources/emu/world_yar.json` поле `queues.currentBattle` ссылается на
`queues.events[].sysName`. Мир хранит участников и показатели команд в
`queues.battle`, а точки и метку аватара в `battle`. Параметр
`waitForScenario` в `queues.battle` откладывает запуск часов боя до сценария
с действиями PvP. Для других миров по умолчанию часы идут с запуска.
Участник с `unit` получает ObjectId по уникальному имени в мире или по псевдониму
`avatar`. В достижениях участников и команд `sysName` и `description`
необязательны. Старые записи сопоставляются по `name`. В счёт команды входит
сумма произведений `value` на `finalWeight`. Флаг `showInTable` управляет
видимостью столбца, в том числе при ненулевом весе.

| Действие | Поля и результат |
|---|---|
| `checkpoint` | `sysName`, полное имя состояния `state` из `ENUM_RecapturablePlayerSpawnPlaceState_…`, команда `owner`. Можно задать `captureDurationMs`, остаток `capturedTimeMs`, `attackersCount`, `defendersCount` и `gain`. При `AssaultFrozen` остаток сохраняется до продолжения атаки. |
| `battle-score` | Укажите `team` (метку) или `member` (имя), `achievement` и абсолютное значение `amount`. В повторе можно циклически перебирать массив значений. |
| `battle-finish` | Фиксирует длительность и необязательную метку победителя `winnerMark`. Без победителя табло показывает ничью. Момент завершения задаёт сценарий. |

Набор `emu_together` сравнивает события двух аддонов при шагах 137 и 60 000 мс.
В `emu_stock` проверяются жесты, повтор журнала, перезагрузка форм и граничные
значения таймеров. Панель вмещает до 18 точек, связанная пара занимает одно место.
Подбор соперников, выдача наград, футбол, рейтинговая арена и Доминион в этот
сценарий не входят.

### Поиск группы и календарь в сборке 630

Проверяйте `LFG` и `EventCalendar` с источником Stock UI «Клиент».
В `emu_stock` сценарии `clientLfgAndReplay` и `clientCalendarAndReplay` повторяют
журнал действий. `clientActivitiesScrollRebindAndReload` проверяет прокрутку,
смену клавиши, выгрузку форм и повторную загрузку в том же мире.

Форма `LFG` и Lua вызывают одни методы `WorldHost`. В `queues.destinations`
указывайте уникальный непустой `sysName`. Для поиска проверяются `lfgAvailable`
и `available`, для отправления — `lfgAvailable` и `departAvailable`.
Начальные цель и роли задают `queues.currentDestination` и `queues.roles`.
Например, пустой `builds` у `queues.roleAvailability.ENUM_LFGRole_Healer`
делает роль лекаря недоступной. Если у роли нет записи, ограничений по билду нет.

При смене цели поиска приходит `EVENT_LFG_DESTINATION_CHANGED`, затем
`EVENT_LFG_JOIN` с `destination` и списком `roles` от единицы.
Вызов `lfgLib.Leave()` из обработчика ждёт, пока остальные аддоны получат
уведомление. Остановка поиска вызывает `EVENT_LFG_LEAVE`, ошибочный запрос —
`EVENT_LFG_ACTION_FAIL`. Сохранено уведомление эмулятора `EVENT_LFG_STATE_CHANGED`.
Отправление запоминает цель и завершает поиск. Подбор участников, голосование,
загрузка инстанса и выдача наград требуют сервера.

Чтобы проверить ответ аддона на голосование, передайте через
`EventBus::postWithResponse` событие `EVENT_LFG_VOTE` и пустую таблицу ответа.
Во время обработки события первый допустимый вызов `lfgLib.VoteYes` или
`lfgLib.VoteNo` запишет в неё `accepted` и, если роли переданы, их копию
`roles`. Это таблица тестового стенда. Серверное голосование
в эмуляторе не запускается. Ответ сохраняет роли текущего поиска.

Вкладка PvP показывает записи `queues.events` с `pve: false`, даже если Lua
не подписан на список. Подписку `matchMaking.ListenEvents(true)` форма не меняет.
Укажите начальные очереди по `sysName` в `queues.joined`. При `leaderOnly`
выйти из очереди может лидер. Выход из выбранной очереди вызывает
`EVENT_MATCH_MAKING_EVENT_QUEUE_REMOVED` с `eventId`, затем
`EVENT_MATCH_MAKING_AVATAR_QUEUE_CHANGED`. Для совместимости с прежними
сценариями эмулятора `matchMaking.GetEvents()` и `matchMaking.GetMembersRoles()`
по-прежнему нумеруют элементы от нуля.

Календарь читает `rules.events`, пропускает `hidden` и берёт признак `active`
из мира независимо от просматриваемой даты. Отсчёт времени идёт от `epochMs`
в UTC. В `intervals` январю соответствует месяц 0, понедельнику — день 1.
Положительная `durationMs` отсчитывается от `start`, у `monthly_reverse` —
назад от `finish`. Шкала объединяет пересечения и обрезает интервалы по границам
дня. Если их больше 31, она показывает занятые часы. В режиме месяца отметка
означает, что событие занимает хотя бы часть дня. У `cyclic` известен только
первый интервал, период повторения API не сообщает.

Allods Lua API · api-errata.md · `edb95025c0cebb9582c54294f16f4e5bffdfd309`.

### 9.1 Покрытие Lua API и как его перепроверить

Проверки ресурсов в 0.50.2 учитывают уточнения клиента.
`SetBackgroundColor` ищет ссылку по цепочке прототипов, поэтому объявленный
игровой слой доступен и без установленного клиента. Группы текстур аддона
и состояния выдают ошибку для неизвестного ключа. Для объявленного элемента
они возвращают `TextureId`, даже если само изображение недоступно.

Эмулятор измеряет сам себя. Счётчик различает **три** состояния (`api_coverage.h`), и третье
существует ровно затем, чтобы регистрация общих пустышек не читалась как прогресс:
двухсостоятельный счётчик обыгрывается регистрацией `answerNothing` под каждым именем.
Состояние опознаётся по адресу `lua_CFunction` — поэтому привязки шаблонные: таблица
`{имя, offsetof}` через одну общую функцию-читателя дала бы всем привязкам ОДИН адрес.

```sh
python3 scripts/build-api-conformance.py --offline
export AOUI_TEST_SAMPLE_COMMON=/path/to/SampleCommon
python3 scripts/run-api-conformance.py --json > conformance.json
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage            # таблица
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes   # «Real» ≠ «правильно»
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --missing  # что ещё на стене
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --floor > tests/emu_coverage_floor.inc
```

Для полного отчёта соберите также тестовые программы. Скрипт ищет их рядом с
редактором. Для другого дерева сборки передайте `--editor build-rel/aas`.
Укажите путь к SampleCommon из примеров клиента 18.0. Без него внешние проверки
помечаются `external-required`. Для проверки одной карточки достаточно выполнить

```sh
python3 scripts/run-api-conformance.py --card containerLib.MoveItem --json
```

В отчёте 0.48.0 со всеми зависимостями 1 573 сценария Lua и 114 проверок QtTest.
При сравнении двух прогонов сверяйте `revision`, `errata` и `registrySha256`.
Проверьте также статусы в `totals`. Код выхода 0 допускает открытые вопросы
и пропуск внешних проверок.

Порог — **таблица по библиотекам**, а не одно число: глобальный порог позволил бы уронить
`avatar`, подняв `guild`, и остаться зелёным.

Реестр `resources/emu/api_conformance.json` связывает каждую карточку справочника
с проверками. В [руководстве по покрытию](API_COVERAGE.md) описаны статусы,
пробы на клиенте и добавление сценариев. Доставка события и его генерация
действием в мире учитываются отдельно. Для разбора одной карточки передайте
в `--card` имя или путь вида `functions/GroupIsLeader.md`.

Для `--shapes` скрипт `scripts/build-emu-api-shapes.py` извлекает поля ответа
из `api.json` и записывает их в `resources/emu/api_shapes.txt`. Генератор
распознаёт также поля без отступа в описаниях таблиц. Раздел для разработчиков
клиента завершает список обязательных полей. Фикстура по умолчанию содержит
лимиты и бонусы опыта. Если у класса нет локализованных названий, `unit.GetClass`
возвращает в полях `greatName` и `raceClassName` пустые строки типа `WString`.

Документ [`API_COVERAGE.md`](API_COVERAGE.md) генерируется этим же измерением и **не
набирается руками** — иначе он разойдётся с кодом ровно тогда, когда станет интересен:

```sh
SHAPES=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes \
  | tail -1 | sed -E 's/^-- ([0-9]+) of ([0-9]+).*/\1\/\2/')
CONSTANT=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --constant \
  | sed -n 's/^-- \([0-9]*\) of \([0-9]*\) functions.*/\1\/\2/p')
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --json \
  | scripts/build-api-coverage-doc.py - --shapes "$SHAPES" --constant "$CONSTANT"
```

Без `--constant` скрипт пишет в документ строку константной пробы как `0/0` — не ошибка
измерения, а пропущенный вход (так было в v0.31.0 на первом прогоне).

Источник карточек 18.0 — allods-lua-api, ревизия edb9502.
Соберите `api.json` из `docs/api` этого репозитория через `scripts/build-api-db.py`.
Из той же базы обновите `api_params.txt` и `api_shapes.txt`.

Встроенный LuaJIT от 19 августа 2026 года поддерживает синтаксис
[бэкпорта 2.1](https://github.com/LuaJIT/LuaJIT/issues/1476).
`test_lua_vm` проверяет его запуск через Lua-среду эмулятора.

**Три генератора из встроенных карточек — режимы бинаря, а не скрипты.** Каждый пишет
файл целиком или никак (общий хвост `writeGenerated` в `cli/common.cpp`, `QSaveFile`), без пути —
в stdout. После обновления `api.json` (`build-api-db.py`) перегенерируйте первые два:

```sh
QT_QPA_PLATFORM=offscreen ./build/aas --api-names resources/emu/api_names.txt  # стена эмулятора
QT_QPA_PLATFORM=offscreen ./build/aas --api-stubs resources/apidocs/allods_api.lua --report
QT_QPA_PLATFORM=offscreen ./build/aas --lint-std <out.lua>   # luacheck std для гейта аддонов
```

`api_names.txt` держит свежим `test_lint_std` (устаревший список — провал с этой самой
командой), `allods_api.lua` — `test_apigen`. Имена, которых генератор в карточках не
находит, — в рукописном `resources/emu/api_names_extra.txt`, строка с причиной. Так на
стену лёг `WidgetSafe:RotateWithChildren`: карточка есть, но её заголовок опечатан как
«RotateWithChildrenChildren( self, angle )» без владельца, а метод называют строка
«семантика» и пример той же карточки. Состав библиотеки показывает команда
`--api-stubs <out.lua> --report`. Файл std хранится в проекте проверки аддонов
(allods-lua-guidelines) под именем `luacheck/allods_runtime.lua`. Питоновские
`build-emu-api-names.py` и `build-api-stubs.py` удалены: генераторы теперь на C++
(`emu/api_names_gen`, `io/luacats_stubs`, `emu/lint_std`).

**Headless-хуки** (в `app/startup_hooks.cpp`) для скриптовых прогонов/скриншотов:
`AOUI_SELFTEST` (чистый выход + эхо лога в stderr), `AOUI_OPEN=<file>`,
`AOUI_DEMO` / `AOUI_TEXDEMO` / `AOUI_AIDDEMO` (встроенные сцены), `AOUI_SHOT=<png>` (grab),
`AOUI_OFFSCREEN_SHOT=<png>` (offscreen-рендер), и тогглы аидов `AOUI_XRAY` /
`AOUI_BUTTONSTATE=<state>` / `AOUI_RES=<WxH>` / `AOUI_RHI=<backend>`, `AOUI_NAVIGATOR=1`
(показать навигатор для кадра, НЕ записывая выбор в настройки — иначе кадр включил бы его
во все последующие) и `AOUI_DOCSTATS=1` + `AOUI_SHOT_WINDOW=dialog` (снять отдельное
верхнеуровневое окно: `window.grab()` рисует дерево ТОЛЬКО главного окна). Самотесты окна —
`AOUI_GOTOPANEL=1`, `AOUI_PERSPECTIVES=1`, `AOUI_PINS=1` (приколотые значения: два пина
стоят у своих строк внутри вьюпорта, гаснут вместе и снимаются вместе) и
`AOUI_MULTISELECT=1` (одна правка на всё мультивыделение одним шагом отмены — с негативным
контролем: сняв extras, та же правка доходит только до главного) и
`AOUI_RUNCURSOR=client|system` (курсор прогона — только в Play и именно тот, что назван,
см. `gui_run_cursor`); каждый выходит кодом 1, если инвариант не сошёлся, и пишет свою
строку `… — ok` в лог. Так же теперь ведут себя стресс-хуки `AOUI_EDITSTRESS` и
`AOUI_INSERTPROTO`: их провал раньше писался в лог, но до кода выхода не доходил.
Для кадров эмулятора рядом с `AOUI_EMULATE=N` есть `AOUI_EMUSCENARIO=<бой.json>`: бой
играется поверх прогона с первого кадра, как по кнопке «Играть» дока, и лог говорит
«fight … plays over the run». Файл читается и разбирается самим хуком ДО того, как попасть
в док: выбор боя в доке отвечает на плохой файл окном сообщения, а закрыть его в
безголовом прогоне некому (плохой файл — строка с причиной и код 1).

**Графический контекст.** Загрузке, правке и сохранению GPU не нужен. **Рендеру — нужен.**
На этом классе headless-машин для Qt *нет* GPU/дисплей-контекста: OpenGL-RHI не может создать
контекст под QPA-плагинами `offscreen`/`minimal`, и хотя софтовый Vulkan-ICD (lavapipe)
работает на сыром уровне, `QVulkanInstance::create()` падает под этими QPA (они не дают
`QPlatformVulkanInstance`). Так что **скриншоты рендера и offscreen-тест требуют дисплея** —
гоняйте под `xvfb-run` с софт-GL:

```sh
xvfb-run -a -s "-screen 0 1440x900x24" \
  env QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 AOUI_RHI=gl \
  AOUI_OPEN="<AddonDesc.(UIAddon).xdb>" AOUI_SHOT=out.png ./build/aas
```

Offscreen-рендерер backend-агностичен и *пошёл* бы truly-headless на хосте, чей QPA даёт
vulkan-instance integration (или с реальным GPU/DRM).

### Проверка поведения в клиенте 18.0

[AOUICompatibilityProbe](../scripts/compatibility-probe/README.md) пишет одинаково
размеченные записи в журнал клиента и в вывод `--emulate`. Проба фиксирует
число и тип возвращаемых значений, порядок событий и состояние в обработчике.
Подбор обычных аргументов в `--shapes` и `--constant` ограничен содержимым
базового мира. Например, инвентарный ObjectId для корабельного устройства,
число вместо контейнера экипировки и существо вместо узла каталога дают
результат вне предметной области проверяемой функции. Для таких интерфейсов
используются сценарии с подходящими объектами.

В эмуляторе аукцион завершает запросы на следующем шаге общих виртуальных часов.
В JSON мира для адресного лота можно задать `auction` с именем аукциона из списка
NPC, `itemType` для сортировки и `timeLeftSeconds` для срока. Фикстура
`auctionPropertiesFailures` задаёт число ошибок получения параметров перед
успешным ответом. Сценарий боя принимает `owner` у шага `spawn` с ролью
`follower`. Карточка `patron` у юнита задаёт данные для `unit.GetFairyInfo`.

Для проверки в 18.0 остаются фактический тип результата
`itemLib.GetCategorySysName`, события питомца в рейде и поле `lastType` при
смене питомца аватара. Для аукциона нужны замеры типа предмета в лоте,
сигналов при открытии и закрытии, правил списания и возврата средств,
перемещения товара и ответа на устаревшую версию лота. Сценарии эмулятора
фиксируют наблюдаемое поведение на виртуальном мире, а лог клиента фиксирует
контракт конкретной сборки игры.

При сравнении с игровым клиентом учитывайте, какие данные заданы в мире.

- При покупке у NPC эмулятор проверяет остаток товара, баланс и место в сумке.
  Обработчик первого события уже видит новые остатки и купленные предметы.
- Для осмотра задайте имя владельца в `equipment[].owner` и вызовите
  `avatar.StartInspect`. См. `inspectedEquipmentUsesWearerBuffs` в
  [тестах инвентаря](../tests/test_emu_world_items.cpp). Активный ритуальный
  набор хранится только для аватара. Для другого игрока
  `unit.GetRitualActivePreset` возвращает 0.
- Первые четыре записи `paladinBarriers` задают урон и время срабатывания
  барьеров в миллисекундах. Для чтения герба через `guild.GetTexture`
  в мире должна быть гильдия с заданным полем `texture`. См.
  [пример мира](../resources/emu/world_queue.json).

---

### Совместные формы и задержки сервера в 0.48.0

Реестр виджетов принадлежит `AddonSet`. Другая Lua VM получает дескриптор,
а поиск детей и проверку видимости выполняет владелец виджета. На шаге
совместного запуска проверяются время жизни и счётчик подписок, затем
уведомления ставятся в очередь наблюдателя. Это проверяет `emu_together`.
[Внешний прогон совместимости](../tests/sbulatnikov/README.md) отделён от офлайн-тестов.

`WorldHost::advanceCombat` упорядочивает перестановки, использование предметов
и завершение голосований по виртуальному времени. Извлекайте операцию из очереди
до вызова Lua, повторно проверяйте идентификаторы, места и права в момент
исполнения. После изменений запускайте `emu_combat`, `emu_world_social`,
`emu_world_items`, `emu_stock`, `cli_frame_test` и `cli_addon_workflow`.
Задержки задаются в фикстурах как параметры эксперимента.

## 10. Позиция по C++ Core Guidelines

**Норма живёт в [`docs/conventions.md`](conventions.md), отступления — пунктами реестра
в [`docs/guideline-exceptions.md`](guideline-exceptions.md).** Этот раздел — обзор.

Соответствие проверяется, а не декларируется:

| Гейт | Чем | Состояние |
|---|---|---|
| Предупреждения | `aoui_warnings` (`-Wall -Wextra -Werror` + строгие конверсии) | ноль, бинарный |
| clang-tidy | `tools/run_tidy.sh` (`.clang-tidy`, `WarningsAsErrors: '*'`); кросс-полоса — `tools/run_tidy.sh build-win --built-only` | бинарный, ноль диагностик на обеих полосах |
| Правила написания | `tools/check_conventions.sh` (в ctest — сьюта `conventions`): запрет `lua_tointeger` и сырого каста числа Lua, `QPair`, ссылка на реестр у каждого NOLINT, страж `namesCoverEnum` у таблицы имён рядом со своим enum, таблица слоёв и include от `src/`, исходник слоя-библиотеки назван в `CMakeLists.txt` ровно один раз, заголовок с `tr()` назван для `lupdate`, тело функции не длиннее 150 строк (списки долгов только сокращаются) | бинарный; слепые пятна названы в шапке скрипта |
| Санитайзеры | `-DAOUI_SANITIZE=address,undefined` в отдельном дереве (к `undefined` добавляется `float-cast-overflow`, которого у GCC там нет) | перед релизом, на сьютах эмулятора |
| Форматирование | `.clang-format`, **только** `git-clang-format` по изменённым строкам | — |
| Контракты C++26 | `src/base/contracts.h`, канарейка `contract_fires` в ctest | dev=enforce, Release=ignore |
| Байт-точность XDB | `test_serialization` (write→read→write) | священна |

Ключевое по содержанию: владение на RAII (`std::unique_ptr` + Qt parent-ownership;
голый `new` только под родителя, реестр #3); `Ref<T>` — задокументированный невладеющий
указатель; только именованные касты, каждый `reinterpret_cast`/`const_cast` с
обоснованием; `[[nodiscard]]` на чистых и фалибельных, намеренный discard —
`static_cast<void>` с причиной; `enum class` вместо bool и в параметрах, и в аргументах
шаблонов; T.10-концепты с негативными `static_assert`; сужения на Lua-границе только
через `indexArgument`/`intArgument`/`intFromStack`, а `double` → `float` (числа эффектов,
`SetTextScale`, `Rotate`) — через `base::saturateToFloat`; недоверенный вход (файлы игры, Lua)
отвечает значениями, а не контрактами и не исключениями.

Bounds-профиль ES.42 закрывается лестницей форм (убрать индекс → `.at()` там, где
исключение законно → инкапсуляция с `AOUI_PRE` → адресный NOLINT с доказательством),
подробности и три запрета — в `conventions.md`.

Границы, оформленные пунктами реестра: `const_cast` render→app (#5), `AOUI_XDB` как
единственный function-like макрос (#4, см. §4.3), публичные поля сериализуемых
агрегатов (#8), рефлексивные TU вне tidy-гейта (#9), `dynamic_cast` на Lua-границе
(#11), доказанный индекс в GUI и на Lua-границе (#13).

---

### 9.2 Достоверность прогона: триаж корпуса

Пятнадцать различных ошибок корпуса стали десятью, и у каждой оставшейся есть класс и
решение. Таблица — чтобы следующий триаж не начинался с нуля:

| Ошибка | Класс | Решение |
|--------|-------|---------|
| ArcHUD `script not found` ×1, ClassAddonPro ×2 | упаковка аддона | скриптов нет в архиве; записано в базлайн |
| InspectWidgets `WidgetFactory.lua:97: Assertion failed` | assert КЛИЕНТСКОГО скрипта | путь спеллится `<common>/…`; сам assert — вопрос к фабрике клиента |
| ArcHUD `entries nil`, HelpAura `spellState nil` | артефакт `--exercise` | обходчик жмёт кнопку, которую клиент прячет (у HelpAura — до находки ауры; без `--exercise` ошибок 0); достижимость НЕ моделируем — это сломало бы ценность обходчика |
| PetsSearch2 `items nil` ×13 | аукционная подсистема | сознательная пустота; `auction.Search` в списке известных пробелов |
| TargetMountHP `wtHungry nil` | карта стока без классов | ждёт классов из обхода walker-addon |
| Universe «5-я группа» (рейд) | ограничение аддона | `for i = 1, 4` в самом аддоне, воспроизводится в игре |
| ShipControlZ `no child named '2:14:1'` | нужна декомпиляция | имя — тройка side:slot/type:index; «14» не существует ни в фикстуре, ни среди 40+ авторских имён |
| DepositeBoxList `ItemFilter` | нужна декомпиляция | доказано пробами: ItemFilter жив ДО его же скрипта; скрипт разбирает его на desc (~20 клонов ItemText) и снова спрашивает имя; в клиенте после того же кто-то его носит |
| PetsSearch2 `no child named 'Name'` ×17 | нужна декомпиляция | walk доходит до обёртки элемента; `.luac.x64` стрипнут, шаблонов MyPetsCount в архиве нет |

Устранены полностью: StatManager (кривой XDB — теперь `xml_repair.h`),
Healer «widget is destroyed» ×18/×94 (мёртвые хендлы: методы исчезают, гард
`if widget.IsVisible` наконец срабатывает; ретирование покрывает и виджет,
умерший до доставки события) и Healer `GetElementCount` ×4 (клиентская цепочка
родителей элемента).

### 9.3 Проверено и оставлено как есть

Хвосты, которые при разборе оказались не дефектами или не имеют данных, — чтобы их не
открывали заново:

- **LOW_ABS и рамки на холсте.** В режиме правки холст раскладывает с `PixelScale` 1
  (масштаб берётся только из экрана прогона), а правка графа прогона отклоняется. Поэтому
  рамки, ручки и перетаскивание LOW_ABS-виджета не могут разойтись с тем, что нарисовано.
- **`HighPos` у LOW_ABS.** Карточка `WidgetPlacementLua`: «При WIDGET_ALIGN_LOW /
  WIDGET_ALIGN_LOW_ABS / WIDGET_ALIGN_CENTER — highPosX / highPosY» недействительны, сеттеры
  их игнорируют. `calcAxis` его и не читает.
- **Иконки без картинки.** 31 место в `src/emu/host_*.cpp` отдаёт `TextureId` с именем, но
  без картинки (`pushTextureId(nullptr, …)`): звёзды астрала, точки битв, знаки предметов и
  существ, метки карты, ордена, квесты, крафт, каталоги, корабли, гильдия, отдых, NPC.
  Связи «сущность → иконка» в данных клиента нет (она в нераскрытом `pack.bin`), а у фикстуры
  для этих сущностей нет `imageRef`. Отчёт считает их в `texturesWithoutPicture`.
- **Бой в прогоне «Вместе».** Бой набора принадлежит НАБОРУ (один режиссёр над общим миром),
  а у рантайма-участника своего нет. Кнопка «Играть» дока спрашивала участника — и не играла
  ничего молча; теперь бой идёт через `EmulatorSession::playScenario`, а
  `AddonRuntime::playScenario` / `AddonSet::playScenario` отвечают `bool`.

## 11. Грабли

- IDE покажет **ошибки clangd везде** — clang не принимает `-freflection`. Доверяйте сборке
  GCC / `ctest`.
- `resolveCaseInsensitive` чинит регистр **каждого компонента пути** (идёт от самого глубокого
  существующего предка и матчит по одному компоненту).
- Save строго in-place; **Save-As** — путь, который ребейзит файлы в новое дерево.
- Дескрипторы текстур сохраняются (C#-оригинал там был reference-only), но слой без `.bin` на
  диске рендерится своим сплошным цветом. Исключение — слой **самой игры** без текстуры и без
  `Color`: это рантайм-слот, который скрипт красит через `SetBackgroundColor`, и рисовать его
  белым (как сделал бы движок до прихода скрипта) значило бы залить 176 виджетов корпуса.
- **Ссылка на ресурс игры пишется обратно дословно.** `SaveCtx::emitRef` получает href, с
  которым ссылка была прочитана, и для «/…» возвращает его как есть — решение принимается по
  строке, до того как что-либо зависит от объекта. Поэтому `isIngame`-объект свободен
  говорить, где он лежит на ЭТОЙ машине (`directory`/`file` — реальный путь, оттуда рендер
  читает `.bin`), а сохранение всё равно воспроизводит имя игры. Гейт — `test_serialization`
  (`ingameHrefRoundTrip`), плюс опциональный `realAddonSurvivesLoadAndSave` на реальном аддоне.
- **Элемент контейнера — это настоящий `Children`.** Только ребёнок раскладывается,
  рисуется и попадает в пики, поэтому `pushElement` подвешивает виджет к контейнеру, а
  отдельный вектор в реестре говорит лишь, *какие* из детей — элементы и *в каком порядке*.
  НО цепочка `GetParent` у элемента — клиентская: элемент → слот → область → контейнер,
  две обёртки глубиной (Healer лезет `getParent` четыре раза от кнопки строки до контейнера
  и работает в игре). Обёртки — настоящие принятые панели, связанные ТОЛЬКО через записи
  реестра (`linkParent`): не в `Children`, значит не в раскладке, не в отрисовке и не в
  поиске детей; поиск детей смотрит СКВОЗЬ них (`wrappedElements`), слот освобождённого
  элемента молчит. См. `elementParentChain` в `widget_binding.h`.
  Обратная сторона: всякий путь, которым виджет покидает дерево (`AddChild`, `destroy`),
  обязан вычеркнуть его из списка — иначе `At(i)` вернёт чужой или мёртвый виджет. Оба
  вычеркивания живут в самом реестре, потому что только он видит эти события.
- **Порядок элементов и порядок отрисовки — разные вещи.** `effectiveChildren` стабильно
  сортирует по `Priority` и подмешивает `border`/`scrollBar`; `At(i)` обязан читать список
  реестра и **никогда** — `childrenOf()`. Ошибка проходит все простые проверки и всплывает
  только там, где приоритеты не совпадают с порядком добавления (кейс
  `theListOrderIsNotThePriorityOrder`).
- **Обрезка считается раскладкой, а не рендером.** `layoutNode` несёт окно видимости
  вниз по рекурсии (как `visible`/`locked`), кладёт его в `ColoredRect`/`TextItem`/`Pick`, и
  режут квад уже оба рендерера через общий `draw_common.h`. Ножницами (scissor) сделать
  нельзя: оба рендерера сваливают все бесцветные квады в ОДИН draw call, а scissor —
  свойство draw call'а. У девятислойки при резке `tgtSize` остаётся ПОЛНЫМ (шейдер считает
  от него углы и повтор), ужимаются только геометрия и доля uv.
- **Эффект пишет в граф песочницы, а не в отдельное состояние.** Поэтому `GetRealRect` и
  канва физически не могут разойтись о том, где виджет: они обе читают `layoutWidget` по
  тому же графу. Прецедент — fade, который так делал с самого начала.
- **На прогоне граф песочницы только читается.** Инспектор и дерево показывают его, но
  не правят: undo-стек принадлежит документу, его команды держат сырые указатели, и
  команда, записанная против арены прогона, после Stop смотрела бы в освобождённую память.
- **Хуки прогона — одно значение, и это не эстетика.** Каждый хук `render::RunHooks`
  захватывает прогон, который его сделал. Пока их было шесть отдельных полей
  `LayoutOptions` и шесть сеттеров `RenderView`, `resetCanvas` однажды забыл один — текстуру
  переднего слоя, — хук пережил свой прогон, и следующая перерисовка читала освобождённый
  рантайм. Теперь набор ставится и снимается целиком (`setRunHooks(run.canvasHooks())` /
  `setRunHooks({})`), и новый хук (так легли `textScale` и `turn`, бывший `rotation`) — поле
  этой структуры, а не седьмой сеттер. Масштаб пикселя в набор НЕ вошёл намеренно: он
  ничего не берёт у прогона, это свойство экрана, и едет вместе с его виртуальным размером
  (`RenderView::RunScreen`).
- **`WIDGET_ALIGN_LOW_ABS` после ресайза посреди прогона** стоит там, где его поставил бы
  клиент: `Pos` и `Size` такой оси — реальные пиксели, раскладка делит их на
  `PixelScale::pixelsPerUnit` (§7), и после `resizeScreen` (док «Окно:», `--screen`,
  `run_resize`) виджет остаётся в тех же пикселях, то есть в других виртуальных единицах.
  **Расхождение с аддоном, записанное намеренно:** `LibDnD.lua` ModernUI читает `sizeX`
  LOW_ABS-виджета как виртуальные единицы; эмулятор следует карточке, а не библиотеке.
- **Машиночитаемая часть лога не переводится.** `LogLine::Kind` и `subject` — то, что
  читают CLI, отчёт и сьюты; русский собирается на границе показа, в окне. Обратный
  порядок (`tr()` в библиотеке) ломает и грепы, и `PASS_REGULAR_EXPRESSION`.
- **Раскладка элементов не мутирует модель.** Она считается в `layoutNode` из хука
  `RunHooks::containerState` (`LayoutOptions::run`), поэтому редактор без прогона ведёт
  себя ровно как C#-оригинал, который `widgetsArrangement` не читал вовсе. Штамповать
  посчитанные позиции в `Placement` нельзя: аддон пишет туда размер элемента ПОСЛЕ пуша и
  ждёт, что там останется его размер.
- **Поле, которого нет в модели, при сохранении исчезает молча** — читатель идёт по членам
  структуры, писатель выводит только их. Происходит это только с файлом, чей объект изменён:
  нетронутый файл редактор не переписывает вовсе. Прежде чем «чинить» такую потерю, проверьте по
  докам и по C#-оригиналу, что поле вообще есть в схеме этого типа: у реальных аддонов
  встречаются написанные вручную поля не от того виджета (`pickObjectsOnly` у панели,
  `ReactionRightClick` вне варианта кнопки), и выбрасывать их — правильно. Список таких
  находок печатает `realAddonSurvivesLoadAndSave`.
- **Ошибку Lua нельзя атрибутировать чанку, который её не поднимал**: сообщение общих скриптов
  клиента приносит СВОЙ `file:line`, и брать оттуда номер строки для чанка аддона — значит
  показывать не тот файл. `splitLocation` берёт строку, только если локация называет текущий
  чанк (по суффиксу: LuaJIT усекает длинные пути), иначе строки нет, а место называет стек.
- **Прогон аддона воспроизводим между процессами только под ДВУМЯ рычагами сразу.**
  Порядков обхода два, и у каждого свой источник случайности: `pairs()` по строковым
  ключам гуляет, потому что LuaJIT сеет строковый хеш из ОС на процесс (`lj_str_init`),
  а `pairs()` по ключам-объектам — потому что userdata хешируется по указателю, а
  виджеты приходят в Lua именно как userdata. Первое снимает сборка с
  `-DAOUI_DETERMINISTIC_LUA=ON`, второе — запуск под `setarch -R`. **По отдельности не
  помогает ни одно**: с каждым выборка из восьми прогонов ModernUI даёт 34/35/36
  (расходится только `dndRegistrations`, всё остальное побайтово стабильно всегда).
  С обоими — 34 восемь раз из восьми и побайтово равный корпус, обычный и боевой.
  **Две методические ошибки, стоившие этой вехе больше, чем сама находка.** Первая:
  контроль по ТРИ прогона в клетке — все три совпали, и это выглядело доказательством,
  пока восемь не показали обратное. **Три совпавших прогона детерминизма не доказывают.**
  Вторая: я проверил, что флаг стоит в сгенерированном makefile, и счёл это проверкой
  того, что он подействовал. Проверять надо инструмент, а не намерение —
  `build/luajit/src/luajit -e 'print(jit.security("prng"))'` отвечает 0 или 1 за одну
  команду и сразу закрывает вопрос.
  То, за что отвечаем мы, гейтится независимо: `cli_emulate_deterministic` и
  `cli_emulate_replay` требуют, чтобы НАШ отчёт был функцией входов.
- **Профилировщик попадает в тот же класс — и это измерено, а не предположено.** На
  детерминированной сборке под `setarch -R` отчёт по всему корпусу (32 аддона) побайтово
  одинаков с профилем и без него, кроме ОДНОГО поля: `dndRegistrations` у ModernUI читается
  38 без профиля, **34** под `--profile count`, **36** с `--profile-functions` и снова **38**
  под `--profile time`. Причина та же, что выше: `pairs()` по ключам-userdata идёт по адресам,
  а собственные аллокации профилировщика их двигают — чем больше профилировщик аллоцирует, тем
  сильнее сдвиг (режим Time почти ничего не аллоцирует и не двигает ничего). Вывод для гейтов:
  сравнивать профилированный прогон с непрофилированным можно только на том, что следует из
  входов; `cli_emulate_profile` делает это на демо-аддоне, где равенство точное. Сами профили
  при этом воспроизводимы: два процесса на всём корпусе дают побайтово равные и отчёт, и
  профиль.
- **Пока прогон остановлен отладчиком, КАНВА ОТПУСКАЕТ его граф — и это не косметика.**
  Остановка приходится на середину вызова Lua, а вызов, в котором чаще всего стоят, — это
  тот, который граф и строит: половина окна, контейнер, которому ещё дописывают детей.
  Рисовать такое бессмысленно, а по замеру — это сегфолт: трасса из core легла в
  `layoutNode` → хук передней текстуры, на виджете, который прогон не успел доделать.
  Поэтому `MainWindow` на переходе в `State::Broken` делает `m_render->setRoot(nullptr)` и
  возвращает граф на выходе из остановки. Сам прогон при этом не трогается.
  **Найдено съёмкой документации, а не тестом** — headless-кадр вкладки отладчика падал
  стабильно, а под gdb не воспроизводился ни разу (другой тайминг). Урок: если падение не
  ловится под отладчиком, смотреть core, а не менять условия.
- **Отладочный хук съёмки фотографирует ЖИВУЮ остановку.** Это стоило одной развилки в
  `app/startup_hooks.cpp`: кадры `AOUI_EMULATE` по умолчанию крутятся ДО входа в цикл событий (именно это
  делает счётчик кадров `gui_emulate` детерминированным), но когда рядом стоят `AOUI_SHOT` и
  `AOUI_EMUDEBUG`, они уезжают в `QTimer::singleShot(0, …)` — то есть внутрь цикла. Тогда
  таймер снимка уже взведён, когда первая остановка крутит свой ВЛОЖЕННЫЙ цикл, а хук держит
  первую остановку 4 с (`kHoldFirstStopMs`) — с запасом к 2500 мс задержки съёмки. Остальные
  остановки хук отвечает мгновенно: без этого процесс не завершился бы, потому что
  `QApplication::quit()` из вложенного цикла не выходит. В отложенной ветке `return 1`
  невыразим, поэтому отказ — `QCoreApplication::exit(1)`.
  **На кадре канва пуста, и это правда об остановке, а не дефект съёмки** — см. пункт выше.
  Точка останова съёмки не попадает в сохранённый набор: `saveBreakpoints()` отказывается
  писать, пока выставлен `AOUI_EMUDEBUG` (та же сделка, что у направляющих с `AOUI_GUIDES`).
- **У входа в Lua аддона одна дверь, и отказ спрашивается в ней.** Каждый шов входит в Lua
  через `callWithHandler` (`lua_vm.cpp`), и она до вызова спрашивает
  `Debugger::entryRefusal()`: прогон, которому сказали «Стоп», и прогон, стоящий на остановке,
  новый обработчик **не начинают** — шов получает `ScriptError` с причиной. Счётный хук,
  который чтит `pending()`, срабатывает раз в десять тысяч инструкций, и короткий обработчик
  до него не доживал: «Стоп» на шве или на ошибке давал следующему обработчику выполниться
  целиком. А обработчик, запущенный на стоящем прогоне, лёг бы поверх остановленных кадров.
- **Ввод GUI берёт `EmulatorSession::inputRuntime()`, а не `runtime()`.** Первый на остановке
  отвечает `nullptr`, второй — только смотреть. Раньше каждый, кто действовал через
  `runtime()`, должен был сам помнить про `busy()`, и большинство не помнило: канва в Play
  продолжала слать клики и клавиши, а кнопки дока — события. У дока та же пара —
  `inputWorld()` рядом с `worldHost()`. Дверь из пункта выше — страж на случай, когда путь
  ввода спросить забыл.
- **Выражение отладчика пишется в журнал глаголом `Probe`, и повтор его НЕ исполняет.**
  Условие, наблюдение, скобки логпойнта и строка консоли на остановке читают локали
  остановленного кадра. Записанные как `Eval`, они исполнялись повтором как строка консоли —
  там, где такой локали нет: строка падала или, если случайно компилировалась против глобалей,
  печатала то, чего в записанном прогоне не было. `Probe` говорит, что в прогон заглядывали,
  и только; повтор под теми же точками спросит выражения сам. `Eval` остался за строкой
  консоли в идущем прогоне.
- **Контроль целится туда, где проверка — ЕДИНСТВЕННЫЙ страж.** Снятую проверку длины
  цветовых строк CUR поймал только 32-битный курсор без маски: у палитровых её прикрывает
  проверка маски ниже по течению, и контроль на них прошёл бы зелёным.
- **Негативный контроль, который не скомпилировался, проверяет СТАРЫЙ бинарь.** Правка
  контроля падает на `-Werror` (unused-function), сборка не доходит до линковки, а ctest
  послушно гоняет прежние бинари и отвечает «зелено». Сперва код выхода сборки, потом
  результаты контроля.
- **Прогон работает на КЛОНЕ графа.** `run.layout().rectOf(виджетДокумента)` — `nullopt`:
  в раскладке прогона лежат копии; виджеты для вопросов к ней брать из `sandboxForm()`.
- **`grep --include=*.lua` по cp1251-файлам SampleCommon молча промахивается** — так был
  пропущен `AddonBase.lua:144` (`Global("ADDON_NAME", common.GetAddonSysName())`) — та самая
  строка, что решает, каким именем говорит `ADDON_NAME` (§8). Искать по клиентским скриптам —
  `grep -rna`.
- **`kMethods` в `widget_binding.cpp` — `std::array` фиксированного размера**: новый метод
  виджета — это ещё и N+1 в его типе.
