# Lua API coverage

18.0 reference and errata · `8f72c3eb56e7bbbee7a3ed99f638fc45de9603e5`

The inventory contains 2910 cards, 1573 Lua checks and 114 QtTest methods. Several cards can share a check.

| Section | Total | With a test¹ | No open findings | Client probe | Delivery only | Limitations | Index pages |
|---|---:|---:|---:|---:|---:|---:|---:|
| `functions` | 1815 | 1815 | 1792 | 11 | 0 | 12 | 0 |
| `events` | 820 | 330 | 321 | 0 | 490 | 9 | 0 |
| `enums` | 143 | 140 | 126 | 1 | 13 | 3 | 0 |
| `types` | 101 | 84 | 80 | 1 | 0 | 18 | 2 |
| `widgets` | 31 | 31 | 31 | 0 | 0 | 0 | 0 |

¹ The test column counts linked Lua scenarios and QtTest methods, including
tests of known limitations. It excludes the generic event delivery check.
The remaining columns partition all cards by review outcome. In the report, `passed` means the listed
checks passed. For 171 cards these cover only return types and selected
fields in a fixture. A failed scenario marks all its associated cards `failed`.
`needs-client-probe` points to a question for the 18.0 client.

All 819 named events go through the bus with synthetic data. Tests check
delivery, unsubscription, filter mismatch and transport of 966 simple fields,
including the shared damage and healing header. `deliveryPassed` reports that
check. Verifying a producer requires a world action and observation of the
callback. `sourceMentions` lists files for the 326 event names found as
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

```sh
export QT_QPA_PLATFORM=offscreen
python3 scripts/build-api-conformance.py --offline
python3 scripts/run-api-conformance.py --json > conformance.json
python3 scripts/run-api-conformance.py --subsystem group --subsystem raid
python3 scripts/run-api-conformance.py --card itemLib.GetBonus --json
python3 scripts/build-api-conformance.py ../allods-lua-api --check
```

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

```sh
shapes=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --shapes \
  | sed -n 's/^-- \([0-9]*\) of \([0-9]*\) checked.*/\1\/\2/p')
constant=$(QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --constant \
  | sed -n 's/^-- \([0-9]*\) of \([0-9]*\) functions.*/\1\/\2/p')
QT_QPA_PLATFORM=offscreen ./build/aas --api-coverage --json \
  | scripts/build-api-coverage-doc.py - --shapes "$shapes" --constant "$constant"
```


### How to read the measurements

The counter identifies a binding by its `lua_CFunction` address. A `real`
binding has a dedicated implementation. A `placeholder` uses a shared function
returning an empty table or no values. A `stub` logs the call once.

- `--shapes` found missing fields in **0/105** checked results. This check
  needs documented fields, suitable arguments and a table result. Argument
  types come from `resources/emu/api_params.txt`.
- `--constant` found **54/206** readers returning the same answer for all
  sampled objects, including creatures, items, the active ship and its
  devices. The cause may lie in the implementation or in a
  fixture where the relevant properties happen to be identical.

## Totals

| bindings | real | placeholder | stub | total |
|---|---|---|---|---|
| `Class methods` | 235 | 0 | 0 | 235 |
| `Library functions` | 1579 | 0 | 1 | 1580 |

## By library

| library | real | placeholder | stub | total |
|---|---|---|---|---|
| `astral` | 32 | 0 | 0 | 32 |
| `astralUnit` | 3 | 0 | 0 | 3 |
| `auction` | 18 | 0 | 0 | 18 |
| `avatar` | 336 | 0 | 0 | 336 |
| `battleground` | 9 | 0 | 0 | 9 |
| `binding` | 14 | 0 | 0 | 14 |
| `bulletinBoard` | 7 | 0 | 0 | 7 |
| `cartographer` | 26 | 0 | 0 | 26 |
| `changeRoom` | 21 | 0 | 0 | 21 |
| `checkroomLib` | 18 | 0 | 0 | 18 |
| `common` | 105 | 0 | 0 | 105 |
| `containerLib` | 20 | 0 | 0 | 20 |
| `craft` | 31 | 0 | 0 | 31 |
| `currencyExchange` | 7 | 0 | 0 | 7 |
| `customizationLib` | 4 | 0 | 0 | 4 |
| `device` | 25 | 0 | 0 | 25 |
| `dominationLib` | 2 | 0 | 0 | 2 |
| `dungeonChoice` | 6 | 0 | 0 | 6 |
| `enchant` | 10 | 0 | 0 | 10 |
| `family` | 5 | 0 | 0 | 5 |
| `group` | 27 | 0 | 0 | 27 |
| `guild` | 87 | 0 | 0 | 87 |
| `guildBossLib` | 11 | 0 | 0 | 11 |
| `guildHallLib` | 12 | 0 | 0 | 12 |
| `hangar` | 48 | 0 | 0 | 48 |
| `interaction` | 10 | 0 | 0 | 10 |
| `itemLib` | 107 | 0 | 1 | 108 |
| `lfgLib` | 21 | 0 | 0 | 21 |
| `loot` | 13 | 0 | 0 | 13 |
| `mailBox` | 14 | 0 | 0 | 14 |
| `matchMaking` | 33 | 0 | 0 | 33 |
| `medalsLib` | 6 | 0 | 0 | 6 |
| `mentor` | 12 | 0 | 0 | 12 |
| `mission` | 53 | 0 | 0 | 53 |
| `mount` | 29 | 0 | 0 | 29 |
| `mwar` | 11 | 0 | 0 | 11 |
| `object` | 63 | 0 | 0 | 63 |
| `objects` | 2 | 0 | 0 | 2 |
| `options` | 17 | 0 | 0 | 17 |
| `order` | 25 | 0 | 0 | 25 |
| `poweredLSWeaponsLib` | 8 | 0 | 0 | 8 |
| `premiumLib` | 4 | 0 | 0 | 4 |
| `proceduralDungeonLib` | 9 | 0 | 0 | 9 |
| `questionLib` | 4 | 0 | 0 | 4 |
| `raid` | 37 | 0 | 0 | 37 |
| `remort` | 12 | 0 | 0 | 12 |
| `remortCreation` | 26 | 0 | 0 | 26 |
| `rules` | 14 | 0 | 0 | 14 |
| `runeLib` | 4 | 0 | 0 | 4 |
| `social` | 24 | 0 | 0 | 24 |
| `soulProgressLib` | 11 | 0 | 0 | 11 |
| `spellLib` | 19 | 0 | 0 | 19 |
| `transport` | 12 | 0 | 0 | 12 |
| `tutorialLib` | 8 | 0 | 0 | 8 |
| `unit` | 73 | 0 | 0 | 73 |
| `userMods` | 11 | 0 | 0 | 11 |
| `wheelOfLoot` | 3 | 0 | 0 | 3 |

## By widget and value class

| class | real | placeholder | stub | total |
|---|---|---|---|---|
| `ButtonSafe` | 12 | 0 | 0 | 12 |
| `Control3DSafe` | 7 | 0 | 0 | 7 |
| `DiscreteSliderSafe` | 4 | 0 | 0 | 4 |
| `EditBoxSafe` | 3 | 0 | 0 | 3 |
| `EditLineSafe` | 15 | 0 | 0 | 15 |
| `FormSafe` | 3 | 0 | 0 | 3 |
| `RelatedSoundsLuaSafe` | 3 | 0 | 0 | 3 |
| `RelatedTextsLuaSafe` | 3 | 0 | 0 | 3 |
| `RelatedTexturesLuaSafe` | 3 | 0 | 0 | 3 |
| `RelatedWidgetsLuaSafe` | 3 | 0 | 0 | 3 |
| `ScrollableContainerSafe` | 21 | 0 | 0 | 21 |
| `Sound2DLuaSafe` | 9 | 0 | 0 | 9 |
| `TextContainerSafe` | 19 | 0 | 0 | 19 |
| `TextViewSafe` | 18 | 0 | 0 | 18 |
| `ValuedObjectSafe` | 5 | 0 | 0 | 5 |
| `ValuedTextSafe` | 11 | 0 | 0 | 11 |
| `WStringSafe` | 8 | 0 | 0 | 8 |
| `WidgetSafe` | 88 | 0 | 0 | 88 |
