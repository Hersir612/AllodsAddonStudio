# FMOD Vorbis setup-header table

`fmod_setup_headers.zbin` — таблица «CRC32 → сырой Vorbis setup-пакет», которой
рантайм FMOD игры восстанавливает заголовки Vorbis-сэмплов FSB5-банков (банк
хранит только CRC32 сетапа). Нужна для **декодирования** банков, собранных не
нашей сборкой libvorbis (например, старым AOSoundConverter): их сетап нельзя
регенерировать нашим энкодером, но он лежит в этой таблице verbatim.

Происхождение: словарь `lookup` из
[python-fsb5](https://github.com/HearthSim/python-fsb5) (`fsb5/vorbis_headers.py`,
MIT — см. `LICENSE`), перепакованный в бинарный вид и сжатый zlib:

```
zlib( { u32le crc32, u32le len, byte[len] setupPacket }* )   # 161 записей, по возрастанию crc
```

Загружается лениво из Qt-ресурса `:/fmod/setup_headers.zbin`
(`src/io/fmod_headers.cpp`). Формат разобран в `docs/allods_sound_format.md`.
