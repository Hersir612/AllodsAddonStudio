# Seven-addon compatibility suite

Run on Linux with Bash, Git, bubblewrap, Python 3, LuaJIT, iconv, NumPy and Pillow.
The isolated builds use the programs under `/usr`. Enable unprivileged user namespaces
for bubblewrap. Downloading pinned Git revisions requires GitHub access. This suite is
separate from offline CTest.

```sh
QT_QPA_PLATFORM=offscreen tests/sbulatnikov/run.sh build/aas /path/to/SampleCommon
```

The optional second argument supplies common game scripts for the emulator.
Pass the installed game directory as a third argument to run the BestAutoAccept
test against the client's LFG form. Use `""` for the second argument to omit it.

```sh
QT_QPA_PLATFORM=offscreen tests/sbulatnikov/run.sh build/aas /path/to/SampleCommon /path/to/game
```

Each tag in `revisions.txt` must resolve to the pinned commit. The runner assembles both
release and debug addons in networkless namespaces, checks manifest bytes, runs
upstream tests and exercises startup in both modes. It checks each release package
and runs it at 1280×1024 and 1920×1080. The suite stops on the first failure.

Six addons also run the AOPanel matrix. For each of three panel names it covers
four startup orders and a load/unload cycle. A live AOPanelModFetish fixture
exercises slot visibility and replacement, for 16 checks per addon.

- RaidPartyLeader has no AOPanel handlers. Its card editor and raid placement
  scenario separates server application, polling and notification.
- StatsCopy runs a LibDnD drag and cancellation test, then checks the saved
  position in a fresh process. MyrrhAlert checks press, release and a drag.
- TrackLink receives chat messages including a Cyrillic domain. The test checks
  deduplication, eviction, paging, clearing and the DXT5 background in the PAK.
- BestAutoAccept receives two timed LFG votes. The first is cancelled while
  the addon waits. The second accepts exactly one delayed reply. With a game
  directory the test also checks that the outline follows the tank and healer
  icons and the vote popup closes while the activity list stays open.
- MyContacts records a targeted player's 3x3 and Shuffle standings, checks
  that the avatar's 6x6 score stays separate and reads the same contact again.
- MyLabs waits for a busy chest stack, selects coral and confirms the stack
  count only after the server removes the item. The test covers consumption
  and confirmation. It does not check the currency balance.

MyLabs 0.9.10 expects a table at `info.eventType`. The client 18.0
GetEventInfo card
specifies a string and separate `eventTypeInfo`. Offline tests check visit
events against this documented interface. A passing startup or upstream mock
test does not establish that the addon displays the visit count in the client.

When updating a row, review the upstream build and test scripts, resolve the tag
to its commit, update both values and rerun the suite.
