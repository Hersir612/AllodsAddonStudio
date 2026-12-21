# Vendored Qt Creator sources

Source: https://github.com/qt-creator/qt-creator
Commit: 5ec60064e15cd4bddbfee86828cf6aabc5f28022 (IDE version 20.0.82, fetched 2026-07-15)
License: **GPL-3.0-only WITH Qt-GPL-exception-1.0** — see [LICENSE.GPL3-EXCEPT](LICENSE.GPL3-EXCEPT).
(The upstream dual `LicenseRef-Qt-Commercial OR …` SPDX header does not apply here:
this project uses the code under the GPL alternative.)

> **Внимание / licensing note:** собственный код AOUIEditor-qt распространяется под MIT,
> но бинарные сборки, содержащие файлы из этого каталога, как единое произведение
> распространяются на условиях **GPL-3.0-only WITH Qt-GPL-exception-1.0**.
> См. `docs/THIRD_PARTY.md`.

## Files and local modifications

| File | Upstream path | Modifications |
| --- | --- | --- |
| `fuzzymatcher.{h,cpp}` | `src/libs/utils/fuzzymatcher.*` | dropped `utils_global.h` include and `QTCREATOR_UTILS_EXPORT` macro; provenance comment added |
| `highlightscrollbarcontroller.{h,cpp}` | `src/plugins/coreplugin/find/highlightscrollbarcontroller.*` | `Utils::Id` → `QString`, `Utils::Theme::Color` → `QRgb` (painted via `QColor::fromRgba`), namespace `Core` → `qtc`, dropped `core_global.h`/`CORE_EXPORT` and the logging category; provenance comment added |

Keep the upstream copyright and SPDX headers intact in every vendored file.
When adding files, extend the table above and `docs/THIRD_PARTY.md`.
