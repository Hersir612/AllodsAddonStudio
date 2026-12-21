# Allods addon sound format (`.bsb` / `.bev`) — reverse-engineered

*Language: [Русский](allods_sound_format.md) · **English***

Reverse-engineered from a real game-accepted bank: `ModernBossMod/src/ModernBossMod/Sounds/mbm.bsb`
+ `mbm.bev` (built via FMOD Designer → AOSoundConverter). This is the spec the in-editor converter
targets so it can replace those two proprietary Windows tools.

The addon references a bank through **3 XML XDB descriptors** + **2 binary blobs**:

```
Sounds/<bank>.bsb                       zlib( [u32 fsbSize] + <FMOD FSB5 wave bank> )
Sounds/<bank>.bev                       zlib( [16-byte header] + <FMOD FEV event project> )
Sounds/<bank>.(FMODProject).xdb         -> fmodProject href=".bev", fmodBanks=[".bsb"], eventsInfo[]
Sounds/<group>.(UIRelatedSounds).xdb    -> Items[{ name, resource{ project href, name "<proj>/<event>" } }]
AddonDesc.(UIAddon).xdb <soundsGroups>  -> { groupName, sounds href="Sounds/<group>.(UIRelatedSounds).xdb" }
```

## Container (both files)

Standard **zlib** stream (`78 9C`, `compress2 Z_BEST_COMPRESSION` + adler32 — same family as the
texture `.bin` in `io/texture_loader.h` / `io/texture_import.h`).

- **`.bsb`** payload = `[u32 LE fsbSize] + rawFSB5`. Inflate, skip 4 bytes, rest is a raw FSB5 file.
- **`.bev`** payload = `[16-byte header] + rawFEV`:
  | off | bytes (mbm) | meaning |
  |----|----|----|
  | 0 | `10 16 25 45` | magic `0x45251610` (constant) |
  | 4 | `00 10 00 00` | `0x1000`=4096 — capacity; = FEV size (4088) rounded **up to 4096**. Likely `roundup(fevSize, 4096)` or a fixed decode-buffer hint |
  | 8 | `01 00 00 00` | constant `1` (version/count) |
  | 12 | `ab 9d 9f 39` | `0x399f9dab` — a hash of the FEV payload (algorithm TBD; not CRC32/adler32/SuperFastHash of the FEV; not embedded elsewhere). **Open item** — may be runtime-ignored |

## FSB5 wave bank (inside `.bsb`)

Standard FMOD FSB5, **version 1**, 60-byte header. Layout (see vgmstream `fsb5.c`):
```
0x00 char[4] "FSB5"
0x04 u32 version = 1
0x08 u32 numSamples
0x0C u32 sampleHeadersSize
0x10 u32 nameTableSize
0x14 u32 dataSize
0x18 u32 mode            // codec: 2=PCM16, 11=MPEG(MP3), 15=VORBIS
0x1C u8[8]  (flags/zero)
0x24 u8[16] GUID/hash    // mbm: a928524e932002114ca1541f290b660f (same GUID also appears in the FEV LGCY header)
0x34 u8[8]  dummy
0x3C  sample headers (sampleHeadersSize bytes) — packed bitfield per sample:
       u64: bit0 hasChunks, bits1-4 freq-enum(7=44100,8=48000,6=32000,...), bits5-6 channels,
            bits7-33 dataOffset(units of 32), bits34-63 numSamples ; then optional extra chunks
0x3C+sampleHeadersSize  name table: u32[numSamples] offsets, then null-terminated names
       (mbm names: Alarm, Alert, Info, 1, 2, 3, 4, 5, spell_on_you, spell_under_you)
+nameTableSize  sample data (each sample 16/32-byte aligned)
```
mbm uses **mode 15 (Vorbis)** — and it IS authorable (decoded 2026-07-02, see below). The
converter writes mode 15 by default; modes 11 (MPEG/MP3) and 2 (PCM16) remain options.

### Mode 15 (Vorbis) — fully decoded and authorable

FSB5 Vorbis is stripped Ogg Vorbis: the bank carries **no Vorbis headers at all**. Instead the
sample chunk stores the **CRC32 of the setup header**, and the FMOD runtime rebuilds the headers
from an internal table generated from stock libvorbis at its standard quality settings. Encoding
with stock libvorbis at a standard quality therefore yields a bank the game can decode.
**Proven against mbm.bsb**: our libvorbis 1.3.7 at q=0.45 (45/100 on the FMOD Designer scale)
produces setup headers with CRCs `0x6d1cdf90` (44100 Hz stereo) and `0xf2781a42` (48000 Hz
stereo) — exactly the values stored in the bank. (The setup header depends on the exact sample
rate through the lowpass, hence different CRCs for 44100 vs 48000 at the same quality; we only
encode at rates from the FSB frequency-enum list.) The libvorbis version is pinned by vendoring
it in `third_party/audio/libvorbis` — a version bump could change the headers and break the CRC
lookup (regression test `vorbisKnownSetupCrc`).

- **Sample chunk type 11 (VORBISDATA)**: `[u32 setup-header crc32][u32 seekTableByteSize]`
  followed by `{u32 granule, u32 byteOffset}` entries.
- **Seek table**: one entry per full second of audio `k*rate`; the entry names the packet `P`
  AFTER which the decode position is still `< k*rate` while the next packet crosses the
  boundary: `granule` = position after `P` (blocksize accounting: packet j contributes
  `(bs[j-1]+bs[j])/4` samples), `offset` = `P`'s byte offset within the sample stream.
  Verified byte-for-byte on all three mbm samples that carry entries ({43840,15099},
  {43968,13352}, {43712,13449}); samples shorter than 1 s have an empty table.
- **Data stream**: Vorbis packets prefixed with a `u16 LE` size, then a `u16 0` terminator,
  then zero padding to 32. Header `numSamples` = the source PCM frame count (the lapped tail's
  granules exceed it — that's expected).

**Decoding foreign banks — the FMOD table.** The quality CRC-scan only covers banks our own
libvorbis build produced. Banks from other builds (the old AOSoundConverter etc. — e.g. a
22050 Hz mono bank with CRC `0x6a5436bf`, reproducible by NO libvorbis 1.3.7 vbr quality on
the -0.100..1.000/0.001 grid) decode through a fallback: **FMOD's own header table** (161
setup packets, vendored from python-fsb5 into `third_party/fsb5_headers/`, MIT) supplies the
setup verbatim; the ident is synthesized with the fixed 256/2048 block sizes (as the runtime
and python-fsb5 do) and the comment is empty. Implementation: `io/fmod_headers.{h,cpp}` (lazy
Qt resource `:/fmod/setup_headers.zbin` = `zlib({u32 crc, u32 len, bytes}*)`), fallback in
`decodeVorbisStream`. Proven on a real third-party bank: 14/14 samples decode in full.

Implementation: `io/vorbis_encode.{h,cpp}` (encoder + CRC-scan decoder, mirroring the runtime),
`io/fsb5.h` (VORBISDATA chunk). Tests: `vorbisKnownSetupCrc`, `vorbisBankRoundTrip`,
`vorbisSeekTable`, `vorbisRealGameBank` (fixture `tests/data/mbm.bsb`),
`fmodHeaderTableFallback`.

## FEV event project (inside `.bev`)

RIFF, form `FEV `. Carries **no audio** — only the project/event/sounddef/waveform *metadata* graph.
```
RIFF 'FEV '
  FMT  (4 bytes: 00 00 45 00)
  LIST 'PROJ'
    OBCT  node/tree table:  u32 count + entries (ordinal, value) [see below]
    PROP  (8 bytes)         project props ("mbm")
    LGCY  event graph       [see below] — the bulk (mbm: 3199 bytes)
    EPRP  (4 bytes: 0)      event props
    STRR  string table      u32 count + u32 offsets[count] + string blob (null-terminated)
    LANG  languages         u32 count + entries ("default")
```
RIFF word-alignment: odd-sized chunks are padded to even (e.g. LGCY 3199 → +1 pad → EPRP).

### STRR (fully decoded)
`u32 count` then `u32 offset[count]` (offsets into the blob) then the blob. mbm's 23 strings:
`""`, project name, the event names, group name(s) (`countdown`), leaf names (`1`..`5`), and one
`"/__simpleevent_sounddef__/<Name>_<i>"` per event. Trivially rebuildable for any name set.

### LGCY event/waveform linkage (decoded 2026-07-01)
Event records reference by index, verified across all of mbm's full records:
- **`@15` (u32) = STRR string index of the event name** (e.g. 2=`Alarm`, 9=`2`).
- **`@183` (u32) = waveform index** (0-based into the LGCY waveform table). Verified:
  `Alarm→0, Alert→1, Info→2, Spell_on_you→3, Spell_under_you→4`, and countdown
  `2→6, 3→7, 4→8, 5→9` (wave table order = Alarm,Alert,Info,spon,spun,cd1..cd5).
- Full event records carry marker `0x10` at `@11`. mbm has **9 full (0x10) records +
  1 compact (`0x01`) record** + the `master` category def (`@52`, marker = float 1.0)
  — the compact record + the missing `countdown/1`/group are the *nested-group*
  complication. A **flat** bank (no sub-groups, the common addon case) would be N
  uniform `0x10` records → far simpler to generate than mbm.
- **OBCT is an internal index/hash structure, NOT a simple tree**: 32 entries of
  `(ordinal, value)`; `value` column holds hash-chain-like links (`56/70/146` exceed
  the object count) — no public FEV spec exists (checked). Deriving how OBCT + the
  LGCY header counts (240/320/256) scale with event count needs **≥2 sample .bev
  files with different event counts to diff** — impossible from mbm alone. Whether the
  FMOD Ex 4.44 *runtime* even reads OBCT (vs rebuilding it from LGCY) is unknown.

### LGCY (event graph — partially decoded; the hard part)
Starts with a header (project name len-prefixed, `numEvents`, the 16-byte project GUID = same as FSB5
GUID, master-category defs `master`/`music` with volume floats `0x3f800000`=1.0). Then:
- **Event records — fixed 245 bytes each.** Diffing consecutive records shows only **3 variable fields**;
  everything else is a constant property template (volumes, 3D params, `0xFFFFFFFF` sentinels, etc.):
  | off within record | field |
  |----|----|
  | 0..10 | inline len-prefixed category name `master` (`07 00 00 00 "master\0"`) |
  | 15 (u32) | node index (into OBCT) — sequential |
  | 19..34 | **random 128-bit GUID** (unique per event → byte-exact reproduction impossible) |
  | 183 (u32) | node/sounddef index — sequential |
- **Waveform table** (tail): `u32 count` then per-waveform records:
  `[u32 lenOrHash][u32 nodeIdx][u32 0][u32 1][u32 0][u32 100(quality)][u32 nameLen][name\0]` — the
  `name` is the **source** filename (`Alarm.ogg`, `countdown/1.ogg`), i.e. the FMOD Designer waveform
  path, NOT the stripped FSB sample name.

### OBCT (node table — partially decoded)
`u32 count(=33)` + 32 `(u32 ordinal, u32 value)` entries. `ordinal` = 0,1,2,… (position). `value`
encodes the project/category/event/sounddef/waveform **tree** (parent or type refs). Names come from
STRR by node order for the first block. Full semantics still being mapped.

## Consequence for the generator
Because event/sounddef/waveform GUIDs are **random**, byte-exact reproduction of `mbm.bev` is
impossible. The offline correctness proof is therefore **"regenerate mbm.bev and match byte-for-byte
except at the known GUID offsets" + "logical round-trip"** (parse generated FEV → event names,
sounddef refs, waveform names, categories match inputs). Generated GUIDs are made **deterministic**
(hash of project+event name) so tests are reproducible; the game looks up events by path (from the
XDBs), not by GUID, so any valid unique GUID is accepted.

## Open items
- BEV header hash algorithm (off 12) and whether the runtime validates it.
- FSB5 0x24 GUID / OBCT `value` full semantics / LGCY header + sounddef-record exact field map.
- **MPEG-mode game acceptance is unverified** (mbm is Vorbis; no MPEG FSB5 game sample). The
  Vorbis mode (default since 2026-07-02) settles the main path: it is the real bank's codec and
  quality with byte-identical CRCs. The PCM16 fallback remains for diagnostics.
- A Vorbis bank built at a quality other than 45: other qualities' CRCs are almost certainly in
  FMOD's table too (it was generated across the whole scale), but 45 is the only game-proven one.
