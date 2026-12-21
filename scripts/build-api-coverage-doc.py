#!/usr/bin/env python3
"""Generate the Russian and English coverage guides from a CLI measurement.

Read card and scenario counts from the versioned conformance registry.
Pass the two optional measurements from the same build as the CLI JSON.

    scripts/build-api-coverage-doc.py <coverage.json | -> [docs_dir] [--shapes N/M] [--constant N/M]
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

# Use the same state names as the CLI in both languages.
STATES = ("real", "placeholder", "stub")


def contracts(russian: bool) -> str:
    root = Path(__file__).resolve().parents[1]
    data = json.loads((root / "resources/emu/api_conformance.json").read_text(encoding="utf-8"))
    revision = data["revision"]
    rows = data["cards"]
    title = "# Покрытие Lua API" if russian else "# Lua API coverage"
    source = "Справочник 18.0 и уточнения" if russian else "18.0 reference and errata"
    native = {test for card in rows for test in card.get("native", [])}
    overview = (f"В реестре {len(rows)} карточек. Проверок Lua — {len(data['cases'])}, "
                f"методов QtTest — {len(native)}. Один сценарий может проверять несколько карточек." if russian else
                f"The inventory contains {len(rows)} cards, {len(data['cases'])} Lua checks "
                f"and {len(native)} QtTest methods. Several cards can share a check.")
    head = ("| Раздел | Всего | С тестом¹ | Без открытых замечаний | Нужна проба | Только доставка | Ограничения | Указатели |" if russian else
            "| Section | Total | With a test¹ | No open findings | Client probe | Delivery only | Limitations | Index pages |")
    output = [title, "", f"{source} · `{revision}`", "",
              overview, "", head, "|---|---:|---:|---:|---:|---:|---:|---:|"]
    for kind in ("functions", "events", "enums", "types", "widgets"):
        cards = [c for c in rows if c["path"].startswith(kind + "/")]
        tested = sum(bool(c["tests"] or c.get("native")) for c in cards)
        counts = [sum(c['status'] in states for c in cards) for states in (
            {'native-required', 'pending'}, {'needs-client-probe'},
            {'delivery-only', 'no-producer-found'}, {'partial', 'unsupported'}, {'reference-only'})]
        assert sum(counts) == len(cards)
        output.append(f"| `{kind}` | {len(cards)} | {tested} | " + " | ".join(map(str, counts)) + " |")
    deliveries = [case for case in data["cases"].values() if "event" in case]
    readers = sum(all(t.startswith("reader.") for t in c["tests"]) for c in rows if c["tests"] and not c.get("native"))
    events = len(deliveries)
    fields = sum(len(c["fields"]) for c in deliveries)
    mentioned = sum(bool(c.get("sourceMentions")) for c in rows)
    if russian:
        output.append(f"""
¹ Столбец «С тестом» учитывает привязанные Lua-сценарии и методы QtTest,
включая тесты известных ограничений. Общая проверка доставки событий сюда
не входит. Остальные столбцы разбивают все карточки по результатам разбора.
Статус `passed` в отчёте означает, что прошли перечисленные проверки.
Число карточек, где проверены только тип результата и отдельные поля, — {readers}. `failed` отмечает все карточки
провалившегося сценария. `needs-client-probe` указывает на вопрос к клиенту 18.0.

Все {events} именованных событий проходят через шину с синтетическими данными.
Проверяются вызов обработчика, отписка, несовпадение фильтра и перенос {fields}
простых полей, включая общие поля урона и лечения. `deliveryPassed` относится
к этому тесту. Для подтверждения источника нужен отдельный сценарий с действием
в мире и наблюдением за обработчиком. В `sourceMentions` приведены файлы для
{mentioned} имён, найденных как строковые литералы в `src/emu`.
Поиск может пропустить имена, составленные из частей.

- `no-producer-found` означает, что при разборе модели источник не найден и в коде нет такого литерала.
- `delivery-only` проверяет передачу события или значений строкового перечисления.
- `partial` отмечает проверенную часть контракта с известным ограничением.
- `unsupported` отмечает отсутствие требуемой операции или данных.
- `reference-only` относится к двум указателям разделов без самостоятельных требований.

Объяснения по карточкам собраны в [findings.tsv](../tests/api/findings.tsv) и в поле `reason`.
Встроенный режим `--api-conformance` выполняет проверки Lua. Для карточек
`native-required` скрипт ниже запускает методы из [native.txt](../tests/api/native.txt)
и проверяет отчёт QtTest. Для проверки внешних CoreScripts задайте
`AOUI_TEST_SAMPLE_COMMON` с путём к каталогу SampleCommon из примеров клиента.
Без него эти карточки получают статус `external-required`.

### Что нужно проверить на клиенте 18.0

В тестовом аддоне после входа в мир запустите [скрипт чтения](../tests/api/probes/read_only.lua)
с включённым фильтром лога `common`. Для двух проверок нужны предмет в сумке и
видимый союзник в группе. Сохраните строки `API18` вместе с номером сборки и
типом клиента. Скрипт не выводит сами идентификаторы и пути ресурсов.

- Сравните типы результатов `itemLib.GetCategorySysName` и `itemLib.GetCategory`.
  Тип первого остаётся открытым вопросом в уточнениях. В эмуляторе это заглушка.
- Сверьте типы `unit.GetSysRace` и `ENUM_CreatureRace_HUMANOID`, результат
  `avatar.GetBuildSwitchSpell`, доступность `ResourceId:GetPath` и точное
  здоровье союзника. У `UniqueId:GetInstanceId()` важна форма строки. Аддон
  MyContacts ищет шестнадцатеричную запись, эмулятор выдаёт число.
- Для `%dK5` и `%f3K5` карточки показывают 13K при входе 129876.
  Модель округляет до тысяч и получает 130K.
- Отдельного взаимодействия в клиенте требуют подсказка `TOOLTIP_ITEM`,
  экипировка из реакции мыши, использование надеваемого предмета и
  последовательные перестановки с `compact`. Скрипт таких действий не выполняет.

### Где поведение зависит от модели

Фикстура показывает устройства активного корабля. У истории гильдии есть
системное имя предмета, но нет снимка его характеристик в момент операции.
Для выброшенного задания модель допускает повторное получение. У заклинаний
проверены отдельные условия и события, остаются ограничения по правилам PvP,
предметам и эффектам. Лимит времени исполнения обработчика кадра в клиенте
здесь не моделируется. Для `FactoryCacheSafe` сравнение одной Lua-переменной
с собой обходит метаметод. После исправления `GetResourcePersistentId`
значения ключей ресурсов могут отличаться от сохранённых старым эмулятором.

У эмулятора есть собственные ограничения. Одна операция `ValuedText` допускает
до 4 096 посещений ключей и суммарно до 1 048 576 кодовых единиц UTF-16
при обработке текста. Обработчики смены группы или активного корабля могут
запросить следующее изменение. Эмулятор завершает текущую рассылку до
выполнения вложенной команды и обрабатывает до 128 команд за цепочку.
Выдача предметов при создании вещей и объединении рун допускает до 4 096
новых стопок за операцию.

### Как повторить аудит
""")
    else:
        output.append(f"""
¹ The test column counts linked Lua scenarios and QtTest methods, including
tests of known limitations. It excludes the generic event delivery check.
The remaining columns partition all cards by review outcome. In the report, `passed` means the listed
checks passed. For {readers} cards these cover only return types and selected
fields in a fixture. A failed scenario marks all its associated cards `failed`.
`needs-client-probe` points to a question for the 18.0 client.

All {events} named events go through the bus with synthetic data. Tests check
delivery, unsubscription, filter mismatch and transport of {fields} simple fields,
including the shared damage and healing header. `deliveryPassed` reports that
check. Verifying a producer requires a world action and observation of the
callback. `sourceMentions` lists files for the {mentioned} event names found as
string literals in `src/emu`. Dynamically assembled names may escape the scan.

- `no-producer-found` indicates that review found no producer and the name is absent from the source scan.
- `delivery-only` covers transport of an event or text enumeration values.
- `partial` marks a tested contract with a known limitation.
- `unsupported` identifies an operation or data missing from the emulator.
- `reference-only` identifies the two index pages without independent requirements.

See [findings.tsv](../tests/api/findings.tsv) and the `reason` field for details.
The embedded `--api-conformance` mode runs the Lua checks. For `native-required`
cards the script below runs methods from [native.txt](../tests/api/native.txt)
and inspects QtTest results. Set `AOUI_TEST_SAMPLE_COMMON` to the SampleCommon
directory from the client samples to test external CoreScripts. Without it
those cards are reported as `external-required`.

### Checks for an 18.0 client

Run the [read-only script](../tests/api/probes/read_only.lua) from a test addon
after entering the world, with the `common` log filter enabled. Have an item
in the bag and a nearby party member for the corresponding checks. Record the
`API18` lines with the build number and client type. The script omits actual
identifiers and resource paths.

- Compare the return types of `itemLib.GetCategorySysName` and `itemLib.GetCategory`.
  The errata leave the former open. It remains a stub.
- Check `unit.GetSysRace` against `ENUM_CreatureRace_HUMANOID`, the result of
  `avatar.GetBuildSwitchSpell`, availability of `ResourceId:GetPath` and exact
  party member health. MyContacts expects hexadecimal text from
  `UniqueId:GetInstanceId()`. The emulator returns a number.
- For `%dK5` and `%f3K5` the reference gives 13K for 129876.
  The model rounds to thousands and gives 130K.
- The stock `TOOLTIP_ITEM` tooltip, equipping from a mouse reaction, using
  equipment and repeated rearrangement with `compact` require interactive
  checks. The script leaves these actions to the tester.

### Model limitations

The fixture lists devices on the active ship. Guild history keeps an item's
system name but lacks a snapshot of its past attributes. Abandoned quests
can be picked up again in this model. Spell tests cover selected conditions
and events. PvP rules, item and buff requirements remain partial. The client
frame-handler time limit is outside this simulation. Lua bypasses the
`FactoryCacheSafe` equality metamethod for a variable compared with itself.
After the `GetResourcePersistentId` correction, resource keys can differ from
those saved by an earlier emulator.

The emulator limits each `ValuedText` operation to 4,096 key visits and
a cumulative text budget of 1,048,576 UTF-16 code units. Party and active
ship commands requested by a handler run after the current notifications
finish, with up to 128 commands in one chain. Crafting and combining runes
can create up to 4,096 new stacks per operation.

### Reproducing the audit
""")
    output.append("""```sh
export QT_QPA_PLATFORM=offscreen
python3 scripts/build-api-conformance.py --offline
python3 scripts/run-api-conformance.py --json > conformance.json
python3 scripts/run-api-conformance.py --subsystem group --subsystem raid
python3 scripts/run-api-conformance.py --card itemLib.GetBonus --json
python3 scripts/build-api-conformance.py ../allods-lua-api --check
```""")
    if russian:
        output.append("""
Последняя команда сверяет базу с чистой локальной веткой `main` справочника.
Для нового сценария добавьте блок `-- case имя фикстура раздел/карточка ...`
в [tests/api](../tests/api), повторите команду без `--check` и пересоберите
редактор. Каждый сценарий получает отдельную Lua VM. Каждый шаг вызывает `AouiAfterStep()`.
`+step` продвигает время на 1 мс, `+step500` на 500 мс. Действия `+pressW`, `+reaction`,
`+hit`, `+heal`, `+stack`, `+buff` и `+resize` можно объединять в последовательности. Генератор запрещает потерю последнего
теста карточки из `covered.txt`. Для ручных сценариев `cases` в JSON указывает файл
и начальную строку.

## Привязки в эмуляторе

Таблицы ниже учитывают все измеряемые привязки, включая расширения эмулятора.
Глобальные функции, шаблоны обработчиков и методы ResourceId учитываются
отдельно в реестре карточек. Состояние `real` означает выделенную реализацию
и само по себе не подтверждает её поведение. Для обновления документа выполните команды ниже.
""")
    else:
        output.append("""
The last command checks a clean local `main` checkout of the reference. To add
a scenario, put a `-- case name fixture section/card ...` block in
[tests/api](../tests/api), repeat the command without `--check`, and rebuild.
Each scenario gets its own Lua VM. Each step calls `AouiAfterStep()`. Use `+step` for
1 ms or `+step500` for 500 ms. Chain `+pressW`, `+reaction`, `+hit`, `+heal`,
`+stack`, `+buff` and `+resize` to exercise host actions. In JSON, `cases` gives the file and first line
of each hand-written scenario.
The generator guards the last test for each card listed in `covered.txt`.

## Emulator bindings

These tables cover measured bindings, including emulator extensions. The card
inventory separately tracks globals, callback templates and ResourceId methods.
A `real` binding has a dedicated implementation. Behaviour requires a separate
check. Regenerate this document with the commands below.
""")
    return "\n".join(output)


REGENERATE = """```sh
shapes=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes \\
  | sed -n 's/^-- \\([0-9]*\\) of \\([0-9]*\\) checked.*/\\1\\/\\2/p')
constant=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --constant \\
  | sed -n 's/^-- \\([0-9]*\\) of \\([0-9]*\\) functions.*/\\1\\/\\2/p')
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --json \\
  | scripts/build-api-coverage-doc.py - --shapes "$shapes" --constant "$constant"
```

"""


def table(rows: dict[str, dict[str, int]], header: tuple[str, str]) -> str:
    """One markdown table, sorted by name so two measurements can be diffed."""
    what, total = header
    out = [f"| {what} | " + " | ".join(STATES) + f" | {total} |"]
    out.append("|---|" + "---|" * (len(STATES) + 1))
    for name in sorted(rows):
        row = rows[name]
        cells = " | ".join(str(row.get(key, 0)) for key in STATES)
        out.append(f"| `{name}` | {cells} | {row.get('documented', 0)} |")
    return "\n".join(out)


def render(data: dict, russian: bool, shapes: str, constant: str) -> str:
    out = [contracts(russian), REGENERATE]
    if russian:
        out.append(f"""### Что измеряют команды

Счётчик определяет тип привязки по адресу `lua_CFunction`. У `real` есть
выделенная реализация. Для `placeholder` зарегистрирована общая функция,
возвращающая пустую таблицу или ничего. В случае `stub` вызов перехватывает
заглушка и один раз записывает его в журнал.

- `--shapes` обнаружил пропуски полей в **{shapes}** проверенных ответов.
  Для этой проверки нужны описание полей в карточке, подходящие аргументы
  и таблица в ответе. Типы аргументов берутся из `resources/emu/api_params.txt`.
- `--constant` получил одинаковые ответы для всех опрошенных объектов мира у
  **{constant}** проверенных функций чтения. Причиной может быть как
  реализация функции, так и отсутствие нужных различий между объектами. Выборка включает
  существ, предметы, активный корабль и его устройства.

## Итог
""")
        names = ("Функции библиотек", "Методы классов")
        header = ("привязки", "всего")
    else:
        out.append(f"""### How to read the measurements

The counter identifies a binding by its `lua_CFunction` address. A `real`
binding has a dedicated implementation. A `placeholder` uses a shared function
returning an empty table or no values. A `stub` logs the call once.

- `--shapes` found missing fields in **{shapes}** checked results. This check
  needs documented fields, suitable arguments and a table result. Argument
  types come from `resources/emu/api_params.txt`.
- `--constant` found **{constant}** readers returning the same answer for all
  sampled objects, including creatures, items, the active ship and its
  devices. The cause may lie in the implementation or in a
  fixture where the relevant properties happen to be identical.

## Totals
""")
        names = ("Library functions", "Class methods")
        header = ("bindings", "total")
    out.append(table(dict(zip(names, (data["functions"], data["methods"]))), header))
    if unmeasured := data.get("unmeasuredClasses", []):
        out.append("Классы вне подсчёта" if russian else "Classes excluded from totals")
        out.append(", ".join(f"`{name}`" for name in unmeasured))
    out.append("\n## По библиотекам\n" if russian else "\n## By library\n")
    out.append(table(data["byLibrary"], ("библиотека" if russian else "library", header[1])))
    out.append("\n## По классам виджетов и значений\n" if russian else "\n## By widget and value class\n")
    out.append(table(data["byWidgetClass"], ("класс" if russian else "class", header[1])))
    return "\n".join(out) + "\n"


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    args = sys.argv[1:]

    def take(flag: str, fallback: str) -> str:
        if flag not in args:
            return fallback
        at = args.index(flag)
        value = args[at + 1] if at + 1 < len(args) else fallback
        del args[at:at + 2]
        return value

    shapes = take("--shapes", "0/0")
    constant = take("--constant", "0/0")
    source = args[0]
    data = json.load(sys.stdin if source == "-" else open(source, encoding="utf-8"))
    docs = Path(args[1] if len(args) > 1 else "docs")
    for path, russian in ((docs / "API_COVERAGE.md", True),
                          (docs / "API_COVERAGE.en.md", False)):
        path.write_text(render(data, russian, shapes, constant), encoding="utf-8")
        print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
